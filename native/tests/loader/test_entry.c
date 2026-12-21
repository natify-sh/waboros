/* S0017 steps 2 and 6a: the runtime's `entry` and `sp_stub` (entry.c) on hand-assembled C entries, no
 * Python: an add over frame slots, a trap with garbage in the upper half of the result register, the
 * exit record put back, and sp_stub's stack pointer (x86-64 SysV: 8 mod 16 at a C entry; AAPCS64: 16
 * aligned; inside the thread's stack). Code run, then written again at the same address, runs its
 * second version (os_exec_seal's flush, A10; only hardware without DIC/IDC can show a missing one). On aarch64 every C entry starts with `bti jc`; where the CPU has BTI
 * (QEMU -cpu max) a C entry without the pad dies of SIGILL in a child, run after the padded ones
 * passed (LESSONS 37; Linux only). Portable through the loader's os functions: Windows x64 (Win64)
 * and ARM64 run it too (step 8a), and macOS x86-64 and arm64 (step 7a; on arm64 the rewrite goes
 * through the MAP_JIT write toggle, never mprotect: Decision 13 (2)). */
#include <stdio.h>
#include <string.h>
#if defined(__aarch64__) && defined(__linux__)
#define BTI_CHILD 1
#include <signal.h>
#include <sys/auxv.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__APPLE__) && defined(__aarch64__)
#define APPLE_JIT 1
#endif
#ifdef __APPLE__
#include <pthread.h>
#include <sys/resource.h>
#endif

#include "internal.h"

static int bad;
#define CHECK(c)                                                                 \
	do {                                                                         \
		if (!(c)) {                                                              \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);              \
			bad = 1;                                                             \
		}                                                                        \
	} while (0)

#if defined(__x86_64__) || defined(_M_X64)
static const uint8_t ADD[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x48, 0x8b, 0x06, 0x48, 0x03, 0x46, 0x08,
                              0x48, 0x89, 0x06, 0x31, 0xc0, 0xc3}; /* frame[0] += frame[1]; 0 */
static const uint8_t TRAP[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x48, 0xb8, 0x05, 0, 0, 0,
                               0xef, 0xbe, 0xad, 0xde, 0xc3}; /* rax = 0xdeadbeef00000005 */
static const uint8_t CLOBBER[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x48, 0x8b, 0x47, 0x70, 0x48, 0xc7, 0x00, 0, 0, 0, 0,
                                  0x31, 0xc0, 0xc3}; /* the exit record's sp = 0 */
static const uint8_t ONE[] = {0xf3, 0x0f, 0x1e, 0xfa, 0xb8, 0x01, 0, 0, 0, 0xc3}; /* 1 */
#define SP_MOD 8
#else
/* AAPCS64 words, little-endian (checked with aarch64-linux-gnu-objdump) */
#define W(x) (uint8_t)((x) & 0xff), (uint8_t)((x) >> 8 & 0xff), (uint8_t)((x) >> 16 & 0xff), (uint8_t)((x) >> 24)
#define BTI_JC W(0xd50324dfu)
#define RET W(0xd65f03c0u)
#define ZERO W(0x52800000u) /* mov w0, #0 */
#define ADD_BODY W(0xa9402829u), W(0x8b0a0129u), W(0xf9000029u), ZERO, RET /* ldp x9, x10, [x1]; add; str x9, [x1] */
static const uint8_t ADD[] = {BTI_JC, ADD_BODY};
#ifdef BTI_CHILD
static const uint8_t NOPAD[] = {ADD_BODY};
#endif
static const uint8_t TRAP[] = {BTI_JC, W(0xd28000a0u), W(0xf2d7dde0u), W(0xf2fbd5a0u), RET}; /* x0 = 0xdeadbeef00000005 */
static const uint8_t CLOBBER[] = {BTI_JC, W(0xf9403809u), W(0xf900013fu), ZERO, RET}; /* ldr x9, [x0, #112]; str xzr, [x9] */
static const uint8_t ONE[] = {BTI_JC, W(0x52800020u), RET}; /* mov w0, #1 */
#define SP_MOD 0
#endif

int main(void) {
	const waboros_runtime *rt = waboros_runtime_get();
	uint64_t ctx[32], frame[4], exitrec[3] = {1, 2, 3}, n, lo, hi;
	uint8_t *add = os_exec_map(ADD, sizeof ADD, &n), *trap = os_exec_map(TRAP, sizeof TRAP, &n),
	        *clob = os_exec_map(CLOBBER, sizeof CLOBBER, &n);
	CHECK(rt && add && trap && clob);
	if (bad) return 1;
	memset(ctx, 0, sizeof ctx);
	ctx[W_EXIT_RECORD] = (uint64_t)(uintptr_t)exitrec;
	frame[0] = 40;
	frame[1] = 2;
	CHECK(waboros_enter(rt->entry, ctx, frame, (uintptr_t)add) == 0);
	CHECK(frame[0] == 42 && ctx[W_TRAP_CODE] == 0);
	CHECK(waboros_enter(rt->entry, ctx, frame, (uintptr_t)trap) == 5);
	CHECK(ctx[W_TRAP_CODE] == 5);
	CHECK(waboros_enter(rt->entry, ctx, frame, (uintptr_t)clob) == 0);
	CHECK(exitrec[0] == 1 && exitrec[1] == 2 && exitrec[2] == 3);
	frame[0] = 0;
	CHECK(waboros_enter(rt->entry, ctx, frame, rt->sp_stub) == 0);
	CHECK(frame[0] % 16 == SP_MOD);
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
	CHECK(os_stack_bounds(&lo, &hi) && lo < frame[0] && frame[0] < hi);
#ifdef __APPLE__ /* the main thread's bounds for CI's log (S0017 step 7a: the rlimit against the reported size) */
	{
		struct rlimit rl;
		CHECK(!getrlimit(RLIMIT_STACK, &rl));
		printf("stack: lo=0x%llx hi=0x%llx (%llu KiB) RLIMIT_STACK=%lld pthread_get_stacksize_np=%llu main=%d\n",
		       (unsigned long long)lo, (unsigned long long)hi, (unsigned long long)((hi - lo) >> 10),
		       rl.rlim_cur == RLIM_INFINITY ? -1LL : (long long)rl.rlim_cur,
		       (unsigned long long)pthread_get_stacksize_np(pthread_self()), pthread_main_np());
	}
#endif
#else
	(void)lo;
	(void)hi;
#endif
	{ /* code written twice at one address runs its second version: the first version runs (so its lines
	   * may sit in the instruction cache), then the page is rewritten read-write and sealed again by
	   * os_exec_seal. A missing flush fails this on hardware whose CTR_EL0 lacks DIC/IDC; QEMU keeps
	   * its translations coherent with writes, so it cannot show one (S0017 A10) */
		uint64_t m;
		uint8_t *p = os_exec_map(ADD, sizeof ADD, &m);
		CHECK(p != NULL);
		if (p) {
			frame[0] = 40;
			frame[1] = 2;
			CHECK(waboros_enter(rt->entry, ctx, frame, (uintptr_t)p) == 0 && frame[0] == 42);
		}
#ifdef APPLE_JIT /* MAP_JIT: writable for this thread between the toggles, as os_exec_map */
		if (p) {
			pthread_jit_write_protect_np(0);
			memcpy(p, ONE, sizeof ONE);
			pthread_jit_write_protect_np(1);
#else
		CHECK(p && !os_commit(p, m)); /* read-write again (W^X) */
		if (p) {
			memcpy(p, ONE, sizeof ONE);
#endif
			CHECK(!os_exec_seal(p, m, sizeof ONE));
			CHECK(waboros_enter(rt->entry, ctx, frame, (uintptr_t)p) == 1 && frame[0] == 42); /* ONE: 1, frame untouched */
			os_unmap(p, m);
		}
	}
#ifdef BTI_CHILD
	if (getauxval(AT_HWCAP2) & (1UL << 17)) { /* BTI: a C entry without its pad is reached by blr */
		uint64_t m;
		uint8_t *p = os_exec_map(NOPAD, sizeof NOPAD, &m);
		int st = 0;
		pid_t c;
		CHECK(p != NULL);
		fflush(stdout);
		c = fork();
		if (c == 0) {
			waboros_enter(rt->entry, ctx, frame, (uintptr_t)p);
			_exit(0);
		}
		CHECK(c > 0 && waitpid(c, &st, 0) == c && WIFSIGNALED(st) && WTERMSIG(st) == SIGILL);
		printf("bti: a pad-less C entry %s\n", WIFSIGNALED(st) ? strsignal(WTERMSIG(st)) : "returned");
		os_unmap(p, m);
	} else {
		printf("bti: not on this CPU (PROT_BTI not used)\n");
	}
#endif
	os_unmap(add, n);
	os_unmap(trap, n);
	os_unmap(clob, n);
	if (!bad) printf("entry: ok\n");
	return bad;
}
