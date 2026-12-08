/* The platform layer on Linux (S0017 "Executable memory", "C99 rules": locks; step 2): memory with
 * W^X, reservations, locks, the thread id and the stack bounds, after execmem.py and instance.py's
 * `_stack_bounds` (the oracle). On aarch64 Linux (step 6a) code pages get PROT_BTI where the CPU
 * has BTI and the instruction cache is flushed after the read-execute flip, as execmem.py. macOS
 * (step 7) comes later: off Linux the stack bounds are unknown (the budget's fallback). */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#if defined(__linux__) && defined(__aarch64__)
#include <sys/auxv.h>
#ifndef PROT_BTI
#define PROT_BTI 0x10
#endif
#endif

#include "internal.h"

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
#define PLAUSIBLE_STACK ((uint64_t)1 << 30)

struct os_mutex {
	pthread_mutex_t m;
};
static os_mutex process_lock = {PTHREAD_MUTEX_INITIALIZER};

os_mutex *os_lock_new(void) {
	os_mutex *l = (os_mutex *)malloc(sizeof *l);
	if (l && pthread_mutex_init(&l->m, NULL)) {
		free(l);
		l = NULL;
	}
	return l;
}
void os_lock_free(os_mutex *l) {
	if (!l) return;
	pthread_mutex_destroy(&l->m);
	free(l);
}
void os_lock(os_mutex *l) { pthread_mutex_lock(&(l ? l : &process_lock)->m); }
void os_unlock(os_mutex *l) { pthread_mutex_unlock(&(l ? l : &process_lock)->m); }

uint64_t os_page(void) {
	long p = sysconf(_SC_PAGESIZE);
	return p > 0 ? (uint64_t)p : 4096;
}

static uint64_t round_page(uint64_t n) {
	uint64_t p = os_page();
	return (n + p - 1) / p * p;
}

static void *map(uint64_t n, int prot, int flags) {
	void *p;
	if (n > (uint64_t)(size_t)-1) return NULL;
	p = mmap(NULL, (size_t)n, prot, MAP_PRIVATE | MAP_ANONYMOUS | flags, -1, 0);
	return p == MAP_FAILED ? NULL : p;
}

/* PROT_BTI where the CPU reports BTI (AT_HWCAP2 bit 17), as execmem._prot_bti: landing pads are
 * then enforced in every code page we map (the kernel refuses the flag elsewhere) */
static int exec_prot(void) {
#if defined(__linux__) && defined(__aarch64__)
	return PROT_READ | PROT_EXEC | ((getauxval(AT_HWCAP2) & (1UL << 17)) ? PROT_BTI : 0);
#else
	return PROT_READ | PROT_EXEC;
#endif
}

/* [p, p + size) read-write -> read-execute (never both), then the first n bytes made coherent for
 * instruction fetch: on aarch64 the instruction cache is not coherent with data writes (S0004). The
 * flush is resolved at link time (libgcc.a's __aarch64_sync_cache_range or compiler-rt's
 * __clear_cache), never looked up at run time (LESSONS 163; S0017 A10). After the flip, as
 * ExecMem.seal. ctest loader_entry rewrites a page through it (code written twice) */
int os_exec_seal(uint8_t *p, uint64_t size, uint64_t n) {
	if (mprotect(p, (size_t)size, exec_prot())) return -1;
#if defined(__aarch64__)
	__builtin___clear_cache((char *)p, (char *)p + n);
#else
	(void)n;
#endif
	return 0;
}

/* the one function that maps code: the runtime's entry, the trampoline copies, a module's .text */
uint8_t *os_exec_map(const uint8_t *code, uint64_t n, uint64_t *mapped) {
	uint64_t size = round_page(n ? n : 1);
	uint8_t *p = (uint8_t *)map(size, PROT_READ | PROT_WRITE, 0);
	if (!p) return NULL;
	memcpy(p, code, (size_t)n);
	if (os_exec_seal(p, size, n)) {
		munmap(p, (size_t)size);
		return NULL;
	}
	*mapped = size;
	return p;
}

void os_unmap(void *p, uint64_t n) {
	if (p && n) munmap(p, (size_t)n);
}

void *os_reserve(uint64_t n) { return map(n ? n : os_page(), PROT_NONE, MAP_NORESERVE); }

int os_commit(void *p, uint64_t n) {
	n = round_page(n);
	return n ? mprotect(p, (size_t)n, PROT_READ | PROT_WRITE) : 0;
}

uint64_t os_thread_id(void) {
#ifdef __linux__
	return (uint64_t)syscall(SYS_gettid);
#else
	pthread_t t = pthread_self();
	uint64_t id = 0;
	memcpy(&id, &t, sizeof t < sizeof id ? sizeof t : sizeof id);
	return id;
#endif
}

#ifdef __linux__
/* the end of the `[stack]` mapping: RLIMIT_STACK counts from there, above the arguments and the
 * environment, so it is higher than the top pthread_getattr_np reports (`_linux_stack_vma_top`) */
static uint64_t stack_vma_top(void) {
	FILE *f = fopen("/proc/self/maps", "r");
	char line[512];
	uint64_t top = 0;
	if (!f) return 0;
	while (fgets(line, sizeof line, f)) {
		size_t n = strlen(line);
		while (n && (line[n - 1] == '\n' || line[n - 1] == ' ')) line[--n] = 0;
		if (n >= 7 && !strcmp(line + n - 7, "[stack]")) {
			char *dash = strchr(line, '-');
			if (dash) top = strtoull(dash + 1, NULL, 16);
			break;
		}
	}
	fclose(f);
	return top;
}
#endif

/* instance.py `_stack_bounds` on Linux: pthread_getattr_np; on the main thread the top of `[stack]`
 * minus RLIMIT_STACK (at most 1 GiB) plus one page, unknown when the limit is unlimited */
int os_stack_bounds(uint64_t *lo, uint64_t *hi) {
#ifdef __linux__
	pthread_attr_t a;
	void *addr = NULL;
	size_t size = 0;
	*lo = *hi = 0;
	if (pthread_getattr_np(pthread_self(), &a)) return 0;
	pthread_attr_getstack(&a, &addr, &size);
	pthread_attr_destroy(&a);
	if ((uint64_t)syscall(SYS_gettid) == (uint64_t)getpid()) {
		struct rlimit rl;
		uint64_t top = stack_vma_top(), soft;
		if (!top) top = (uint64_t)(uintptr_t)addr + size;
		*hi = top;
		if (getrlimit(RLIMIT_STACK, &rl) || rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur == 0) return 0;
		soft = (uint64_t)rl.rlim_cur;
		*lo = top - (soft < PLAUSIBLE_STACK ? soft : PLAUSIBLE_STACK) + os_page();
		return 1;
	}
	*lo = (uint64_t)(uintptr_t)addr;
	*hi = *lo + size;
	return addr != NULL;
#else
	*lo = *hi = 0;
	return 0;
#endif
}

/* ---------------------------------------------------------------- the guard handler (S0017 step 4a)
 * S0006's contract in C, after common/guard.py and x86_64/abi.py `fault_handler` (the oracle). The
 * registry: per kind (0 code {lo, hi, map, count}, 1 reservation {lo, hi}) a table
 * [capacity, entries...] of 64-bit words, published through one pointer word; a full table is
 * replaced by a doubled copy and the old one kept (never freed: a handler may still be reading
 * it). Writers hold the process lock; an entry is written with `hi` last (a release store) and
 * removed with `hi` zeroed first, in every copy, before its area is unmapped; the handler reads the
 * head and `hi` with acquire loads (GCC/Clang `__atomic` builtins: plain moves on x86-64, the
 * barriers aarch64 needs; C11 atomics wait for D58). The handler takes no lock, allocates nothing
 * and calls only the previous handler, `sigaction`, `pthread_sigmask` and `raise`
 * (async-signal-safe). Linux glibc x86-64 (step 4a) and aarch64 (step 6a: the PC is
 * `uc_mcontext.pc`, as aarch64/abi.py `fault_handler`; the fault address `si_addr` on both). */
#if defined(WABOROS_GUARD) && defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)) && \
	defined(__GLIBC__)
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <ucontext.h>

#define NONCHAINING 8
#ifdef __x86_64__
#define PC(uc) ((uc)->uc_mcontext.gregs[REG_RIP])
typedef greg_t pc_t;
#else
#define PC(uc) ((uc)->uc_mcontext.pc)
typedef unsigned long long pc_t;
#endif
#define LD(p) __atomic_load_n((p), __ATOMIC_RELAXED)
#define ST(p, v) __atomic_store_n((p), (v), __ATOMIC_RELAXED)
typedef struct Tbl {
	struct Tbl *older; /* kept: reachable, never freed */
	uint64_t w[];
} Tbl;
static const uint32_t WIDTH[2] = {4, 2};
static Tbl *tables[2];      /* the newest first */
static uint64_t *heads[2];  /* what the handler reads */
static struct sigaction prev; /* written before ours is installed, then only read */
static int installed;
static struct {
	uintptr_t base;
	const char *reason; /* the caller's, or NULL: C's own text */
} images[NONCHAINING];
static size_t nimages;

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the resume address when pc is a fault point of a registered code area; 0 otherwise (a PC inside
 * our code that is not a fault point is a crash, not a trap). An entry is skipped when its `lo` is
 * 0: a reader racing a removal and a reuse may pair a freed `lo` with a new `hi`; and the scan goes
 * on after a failed search, so such a pairing never hides the real area (4a review) */
static uint64_t resume_of(uint64_t pc) {
	const uint64_t *t = __atomic_load_n(&heads[0], __ATOMIC_ACQUIRE);
	uint64_t n = t[0], i;
	for (i = 0; i < n; i++) {
		const uint64_t *e = t + 1 + 4 * i;
		uint64_t hi = __atomic_load_n(&e[1], __ATOMIC_ACQUIRE), lo = LD(&e[0]), a = 0, b, off = pc - lo;
		const uint8_t *map = (const uint8_t *)(uintptr_t)LD(&e[2]);
		if (!hi || !lo || pc < lo || pc >= hi) continue;
		b = LD(&e[3]);
		while (a < b) { /* sorted by fault offset (the reader checked it) */
			uint64_t mid = a + (b - a) / 2, f = le32(map + 8 * mid);
			if (f == off) return lo + le32(map + 8 * mid + 4);
			if (f < off) a = mid + 1;
			else b = mid;
		}
	}
	return 0;
}

static int reserved(uint64_t addr) {
	const uint64_t *t = __atomic_load_n(&heads[1], __ATOMIC_ACQUIRE);
	uint64_t n = t[0], i;
	for (i = 0; i < n; i++) {
		uint64_t hi = __atomic_load_n(&t[2 + 2 * i], __ATOMIC_ACQUIRE), lo = LD(&t[1 + 2 * i]);
		if (hi && lo && addr >= lo && addr < hi) return 1;
	}
	return 0;
}

/* not ours: as if we were absent (S0006). The kernel would have applied the previous action's
 * flags at delivery, so they are applied here: SA_RESETHAND puts SIG_DFL back before its handler
 * runs (else a handler that returns makes the fault loop forever, 4a review), and its sa_mask is
 * blocked and the signal unblocked under SA_NODEFER while it runs. The previous handler may be
 * machine code with no type signature (the Python runtime's), which -fsanitize=function would
 * read before */
#if defined(__clang__)
__attribute__((no_sanitize("function")))
#endif
static void chain(int sig, siginfo_t *si, void *uc) {
	int e = errno;
	if (prev.sa_handler == SIG_DFL || prev.sa_handler == SIG_IGN) {
		sigaction(sig, &prev, NULL); /* a fault recurs under it; a sent signal does not (LESSONS 46) */
		if (si->si_code <= 0) raise(sig);
	} else {
		sigset_t old, add = prev.sa_mask, me;
		sigemptyset(&me);
		sigaddset(&me, sig);
		if ((unsigned)prev.sa_flags & (unsigned)SA_RESETHAND) { /* 0x80000000: an int flag in an unsigned constant */
			struct sigaction dfl;
			memset(&dfl, 0, sizeof dfl);
			sigemptyset(&dfl.sa_mask);
			dfl.sa_handler = SIG_DFL;
			sigaction(sig, &dfl, NULL);
		}
		pthread_sigmask(SIG_BLOCK, &add, &old);
		if (prev.sa_flags & SA_NODEFER) pthread_sigmask(SIG_UNBLOCK, &me, NULL);
		errno = e;
		if (prev.sa_flags & SA_SIGINFO) prev.sa_sigaction(sig, si, uc);
		else prev.sa_handler(sig);
		e = errno;
		pthread_sigmask(SIG_SETMASK, &old, NULL);
	}
	errno = e;
}

static void handler(int sig, siginfo_t *si, void *ctx) {
	ucontext_t *uc = (ucontext_t *)ctx;
	if (si->si_code > 0) { /* kernel-generated: a kill/raise is never ours */
		uint64_t to = resume_of((uint64_t)PC(uc));
		if (to && reserved((uint64_t)(uintptr_t)si->si_addr)) {
			PC(uc) = (pc_t)to; /* nothing else changes */
			return;
		}
	}
	chain(sig, si, ctx);
}

static Tbl *tbl_new(uint32_t kind, uint64_t cap) { /* under the process lock */
	Tbl *t = (Tbl *)calloc(1, sizeof(Tbl) + 8 * (size_t)(1 + WIDTH[kind] * cap));
	if (!t) return NULL;
	t->w[0] = cap;
	if (tables[kind]) memcpy(t->w + 1, tables[kind]->w + 1, 8 * (size_t)(WIDTH[kind] * tables[kind]->w[0]));
	t->older = tables[kind];
	tables[kind] = t;
	__atomic_store_n(&heads[kind], t->w, __ATOMIC_RELEASE); /* after the copy and the capacity */
	return t;
}

static void say(char *why, size_t n, const char *s) {
	if (why && n) snprintf(why, n, "%s", s);
}

int os_guard_install(char *why, size_t n) {
	int r = 0;
	os_lock(NULL);
	if (!installed) {
		struct sigaction act;
		memset(&act, 0, sizeof act);
		sigemptyset(&act.sa_mask);
		act.sa_sigaction = handler;
		act.sa_flags = SA_SIGINFO | SA_ONSTACK; /* no SA_NODEFER: a fault inside the handler ends the process */
		if ((!tables[0] && !tbl_new(0, 16)) || (!tables[1] && !tbl_new(1, 16))) {
			say(why, n, "out of memory (the guard registry)");
			r = -1;
		} else if (sigaction(SIGSEGV, NULL, &prev) || sigaction(SIGSEGV, &act, NULL)) {
			say(why, n, "sigaction failed");
			r = -1;
		} else {
			installed = 1;
		}
	}
	os_unlock(NULL);
	return r;
}

int os_guard_broken(char *why, size_t n) {
	struct sigaction cur;
	Dl_info di;
	void (*h)(int, siginfo_t *, void *);
	void *p;
	size_t i;
	int r = 0;
	const char *reason = NULL;
	if (!installed) {
		say(why, n, "not installed");
		return 1;
	}
	if (sigaction(SIGSEGV, NULL, &cur)) {
		say(why, n, "sigaction failed");
		return 1;
	}
	if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == handler) return 0;
	if (cur.sa_handler == SIG_DFL || cur.sa_handler == SIG_IGN) {
		say(why, n, "SIGSEGV reset to SIG_DFL/SIG_IGN");
		return 1;
	}
	h = cur.sa_sigaction; /* the same word as sa_handler */
	memcpy(&p, &h, sizeof p);
	memset(&di, 0, sizeof di);
	if (!dladdr(p, &di) || !di.dli_fbase) return 0; /* anonymous code: assumed to chain */
	os_lock(NULL);
	for (i = 0; i < nimages; i++)
		if (images[i].base == (uintptr_t)di.dli_fbase) {
			r = 1;
			reason = images[i].reason;
		}
	os_unlock(NULL);
	if (r && why && n) { /* the image's path last: a long one is cut, not the text */
		if (reason) say(why, n, reason);
		else snprintf(why, n, "a handler of a non-chaining image above ours: %s", di.dli_fname ? di.dli_fname : "?");
	}
	return r;
}

int waboros_guard_nonchaining(const void *addr, const char *reason) {
	Dl_info di;
	size_t i;
	int r = WABOROS_OK;
	memset(&di, 0, sizeof di);
	if (!dladdr(addr, &di) || !di.dli_fbase) return WABOROS_E_ARG;
	os_lock(NULL);
	for (i = 0; i < nimages && images[i].base != (uintptr_t)di.dli_fbase; i++) {}
	if (i < nimages) images[i].reason = reason;
	else if (nimages < NONCHAINING) {
		images[nimages].base = (uintptr_t)di.dli_fbase;
		images[nimages++].reason = reason;
	} else {
		r = WABOROS_E_RESOURCE;
	}
	os_unlock(NULL);
	return r;
}

int64_t os_guard_add(uint32_t kind, uint64_t lo, uint64_t hi, const uint8_t *map, uint64_t count) {
	Tbl *t;
	uint64_t i, cap, *e;
	os_lock(NULL);
	t = tables[kind];
	cap = t ? t->w[0] : 0;
	for (i = 0; i < cap && t->w[2 + WIDTH[kind] * i]; i++) {} /* the first free entry (hi 0) */
	if (i == cap && !(t = tbl_new(kind, cap ? 2 * cap : 16))) {
		os_unlock(NULL);
		return -1;
	}
	e = t->w + 1 + WIDTH[kind] * i;
	ST(&e[0], lo);
	if (kind == 0) {
		ST(&e[2], (uint64_t)(uintptr_t)map);
		ST(&e[3], count);
	}
	__atomic_store_n(&e[1], hi, __ATOMIC_RELEASE); /* last: the entry is live from here */
	os_unlock(NULL);
	return (int64_t)i;
}

void os_guard_remove(uint32_t kind, int64_t slot) {
	Tbl *t;
	uint32_t k;
	os_lock(NULL);
	for (t = tables[kind]; t; t = t->older) /* every copy: a handler may be reading an older one */
		if ((uint64_t)slot < t->w[0]) {
			uint64_t *e = t->w + 1 + WIDTH[kind] * (uint64_t)slot;
			/* hi first. Its release store orders the stores before it, not the relaxed stores of lo,
			 * map and count after it, which other cores may see in any order. What keeps a reader
			 * safe: it skips an entry whose hi or lo reads 0, and map points into the file's bytes,
			 * which are freed only after the area is unmapped */
			__atomic_store_n(&e[1], 0, __ATOMIC_RELEASE);
			for (k = 0; k < WIDTH[kind]; k++) ST(&e[k], 0);
		}
	/* a full barrier before the caller unmaps the area (S0017 A11): the zeroed words are visible to
	 * every core before the address can be reused (dmb ish on aarch64, mfence on x86-64). It cannot
	 * stop a handler that has already loaded hi; such a handler compares numbers only and reads map
	 * from bytes that are still alive */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	os_unlock(NULL);
}
#else
int os_guard_install(char *why, size_t n) {
	if (why && n) snprintf(why, n, "this build has no fault handler for this host (S0017 \"Rows\")");
	return -1;
}
int os_guard_broken(char *why, size_t n) {
	if (why && n) snprintf(why, n, "not installed");
	return 1;
}
int waboros_guard_nonchaining(const void *addr, const char *reason) {
	(void)addr, (void)reason;
	return WABOROS_OK;
}
int64_t os_guard_add(uint32_t kind, uint64_t lo, uint64_t hi, const uint8_t *map, uint64_t count) {
	(void)kind, (void)lo, (void)hi, (void)map, (void)count;
	return -1;
}
void os_guard_remove(uint32_t kind, int64_t slot) { (void)kind, (void)slot; }
#endif
