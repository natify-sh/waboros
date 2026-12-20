/* The platform layer on Linux and macOS (S0017 "Executable memory", "C99 rules": locks; steps 2, 7a):
 * memory with W^X, reservations, locks, the thread id and the stack bounds, after execmem.py and
 * instance.py's `_stack_bounds` (the oracle). On aarch64 Linux (step 6a) code pages get PROT_BTI where
 * the CPU has BTI and the instruction cache is flushed after the read-execute flip, as execmem.py. On
 * macOS arm64 (step 7a, Decision 13 (2)) code is MAP_JIT read-write-execute, written only between
 * pthread_jit_write_protect_np(0) and (1), then sys_icache_invalidate; never mprotect'ed. macOS x86-64
 * keeps read-write -> read-execute, as execmem.py. Elsewhere the stack bounds are unknown (the
 * budget's fallback). */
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
#if defined(__APPLE__) && defined(__aarch64__)
#define APPLE_JIT 1
#include <libkern/OSCacheControl.h>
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
#ifndef APPLE_JIT
static int exec_prot(void) {
#if defined(__linux__) && defined(__aarch64__)
	return PROT_READ | PROT_EXEC | ((getauxval(AT_HWCAP2) & (1UL << 17)) ? PROT_BTI : 0);
#else
	return PROT_READ | PROT_EXEC;
#endif
}
#endif

/* [p, p + size) read-write -> read-execute (never both), then the first n bytes made coherent for
 * instruction fetch: on aarch64 the instruction cache is not coherent with data writes (S0004). The
 * flush is resolved at link time (libgcc.a's __aarch64_sync_cache_range or compiler-rt's
 * __clear_cache), never looked up at run time (LESSONS 163; S0017 A10). After the flip, as
 * ExecMem.seal. ctest loader_entry rewrites a page through it (code written twice). macOS arm64: the
 * flush alone, the page stays MAP_JIT (execmem.py's `_protect` is a no-op there) */
int os_exec_seal(uint8_t *p, uint64_t size, uint64_t n) {
#ifdef APPLE_JIT
	(void)size;
	sys_icache_invalidate(p, (size_t)n);
#else
	if (mprotect(p, (size_t)size, exec_prot())) return -1;
#if defined(__aarch64__)
	__builtin___clear_cache((char *)p, (char *)p + n);
#else
	(void)n;
#endif
#endif
	return 0;
}

/* the one function that maps code: the runtime's entry, the trampoline copies, a module's .text */
uint8_t *os_exec_map(const uint8_t *code, uint64_t n, uint64_t *mapped) {
	uint64_t size = round_page(n ? n : 1);
#ifdef APPLE_JIT /* writable for this thread only while the copy runs (execmem.write_toggled) */
	uint8_t *p = (uint8_t *)map(size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_JIT);
	if (!p) return NULL;
	pthread_jit_write_protect_np(0);
	memcpy(p, code, (size_t)n);
	pthread_jit_write_protect_np(1);
#else
	uint8_t *p = (uint8_t *)map(size, PROT_READ | PROT_WRITE, 0);
	if (!p) return NULL;
	memcpy(p, code, (size_t)n);
#endif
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
#if defined(__linux__)
	return (uint64_t)syscall(SYS_gettid);
#elif defined(__APPLE__)
	uint64_t id = 0; /* system-wide, never reused (a pthread_t address is, by the next thread) */
	pthread_threadid_np(NULL, &id);
	return id;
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
#elif defined(__APPLE__)
	/* instance.py `_stack_bounds` on darwin: the top and size of pthread_get_stack*_np; on the main
	 * thread the size may exceed its rlimit, so the smaller; one page above the guard page unusable */
	pthread_t me = pthread_self();
	uint64_t top = (uint64_t)(uintptr_t)pthread_get_stackaddr_np(me), size = (uint64_t)pthread_get_stacksize_np(me);
	*lo = *hi = 0;
	if (!top) return 0;
	if (pthread_main_np()) {
		struct rlimit rl;
		if (!getrlimit(RLIMIT_STACK, &rl) && rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 0 && (uint64_t)rl.rlim_cur < size)
			size = (uint64_t)rl.rlim_cur;
	}
	*hi = top;
	*lo = top - size + os_page();
	return 1;
#else
	*lo = *hi = 0;
	return 0;
#endif
}

/* ---------------------------------------------------------------- the guard handler (S0017 steps 4a, 7b)
 * S0006's contract in C, after common/guard.py and x86_64/abi.py `fault_handler` (the oracle). The
 * registry it reads is guard.c's (shared with os_windows.c since step 8b). The handler takes no lock,
 * allocates nothing and calls only guard_claim, the previous handler, `sigaction`, `pthread_sigmask`
 * and `raise` (async-signal-safe). Linux glibc x86-64 (step 4a) and aarch64 (step 6a: the PC is
 * `uc_mcontext.pc`, as aarch64/abi.py `fault_handler`) take SIGSEGV. macOS x86-64 and arm64 (step 7b,
 * Decision 13 (5)) take SIGSEGV and SIGBUS, both or neither: xnu turns a fault on a PROT_NONE page (the
 * guard) into SIGBUS (bsd/uxkern/ux_exception.c; guard.py `SIGNALS`); the PC is behind the
 * `uc_mcontext` pointer, `__ss.__rip` or `arm_thread_state64_get_pc`/`_set_pc_fptr`
 * (<mach/arm/thread_status.h>), as the abi.py handlers with `darwin`. The fault address is `si_addr`. */
#if defined(WABOROS_HANDLER) && (defined(__linux__) || defined(__APPLE__))
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>

#define NONCHAINING 8
#ifdef __APPLE__
#if defined(__aarch64__)
#include <mach/arm/thread_status.h>
#endif
static const int SIGS[] = {SIGSEGV, SIGBUS};
#else
#include <ucontext.h>
static const int SIGS[] = {SIGSEGV};
#endif
#define NSIGS (sizeof SIGS / sizeof SIGS[0])
#if defined(__APPLE__) && defined(__x86_64__)
static uint64_t get_pc(const ucontext_t *uc) { return (uint64_t)uc->uc_mcontext->__ss.__rip; }
static void set_pc(ucontext_t *uc, uint64_t to) { uc->uc_mcontext->__ss.__rip = to; }
#elif defined(__APPLE__) /* an arm64 (not arm64e) process: the pc is unsigned (aarch64/abi.py) */
static uint64_t get_pc(const ucontext_t *uc) { return (uint64_t)arm_thread_state64_get_pc(uc->uc_mcontext->__ss); }
static void set_pc(ucontext_t *uc, uint64_t to) {
	arm_thread_state64_set_pc_fptr(uc->uc_mcontext->__ss, (void (*)(void))(uintptr_t)to);
}
#elif defined(__x86_64__)
static uint64_t get_pc(const ucontext_t *uc) { return (uint64_t)uc->uc_mcontext.gregs[REG_RIP]; }
static void set_pc(ucontext_t *uc, uint64_t to) { uc->uc_mcontext.gregs[REG_RIP] = (greg_t)to; }
#else
static uint64_t get_pc(const ucontext_t *uc) { return (uint64_t)uc->uc_mcontext.pc; }
static void set_pc(ucontext_t *uc, uint64_t to) { uc->uc_mcontext.pc = to; }
#endif
static struct sigaction prev[NSIGS]; /* per signal of SIGS: written before ours is installed, then only read */
static int installed;
static struct {
	uintptr_t base;
	const char *reason; /* the caller's, or NULL: C's own text */
} images[NONCHAINING];
static size_t nimages;

/* not ours: as if we were absent (S0006). The kernel would have applied the previous action's
 * flags at delivery, so they are applied here: SA_RESETHAND puts SIG_DFL back before its handler
 * runs (else a handler that returns makes the fault loop forever, 4a review), and its sa_mask is
 * blocked and the signal unblocked under SA_NODEFER while it runs. The previous handler may be
 * machine code with no type signature (the Python runtime's), which -fsanitize=function would
 * read before */
#if defined(__clang__)
__attribute__((no_sanitize("function")))
#endif
static void chain(int sig, siginfo_t *si, void *uc, const struct sigaction *p) {
	int e = errno;
	if (p->sa_handler == SIG_DFL || p->sa_handler == SIG_IGN) {
		sigaction(sig, p, NULL); /* a fault recurs under it; a sent signal does not (LESSONS 46) */
#ifdef __APPLE__
		(void)si;
		raise(sig); /* si_code does not tell a sent signal (LESSONS 57): always; a fault ends from it */
#else
		if (si->si_code <= 0) raise(sig);
#endif
	} else {
		sigset_t old, add = p->sa_mask, me;
		sigemptyset(&me);
		sigaddset(&me, sig);
		if ((unsigned)p->sa_flags & (unsigned)SA_RESETHAND) { /* 0x80000000: an int flag in an unsigned constant */
			struct sigaction dfl;
			memset(&dfl, 0, sizeof dfl);
			sigemptyset(&dfl.sa_mask);
			dfl.sa_handler = SIG_DFL;
			sigaction(sig, &dfl, NULL);
		}
		pthread_sigmask(SIG_BLOCK, &add, &old);
		if (p->sa_flags & SA_NODEFER) pthread_sigmask(SIG_UNBLOCK, &me, NULL);
		errno = e;
		if (p->sa_flags & SA_SIGINFO) p->sa_sigaction(sig, si, uc);
		else p->sa_handler(sig);
		e = errno;
		pthread_sigmask(SIG_SETMASK, &old, NULL);
#ifdef __APPLE__
		/* SIG_DFL is back and the handler returned: on Linux a fault recurs and ends under it; on the Macs
		 * loader_guard case 17 instead ran to its alarm (cause not settled, LESSONS 179). End it from the
		 * pending signal, as the SIG_DFL path does (LESSONS 57), unless the handler changed the action.
		 * A sent signal, or a fault the handler repaired, then ends too: si_code cannot tell (S0017) */
		if ((unsigned)p->sa_flags & (unsigned)SA_RESETHAND) {
			struct sigaction cur;
			if (sigaction(sig, NULL, &cur) == 0 && !(cur.sa_flags & SA_SIGINFO) && cur.sa_handler == SIG_DFL) raise(sig);
		}
#endif
	}
	errno = e;
}

static void handler(int sig, siginfo_t *si, void *ctx) {
	ucontext_t *uc = (ucontext_t *)ctx;
	size_t i;
	if (si->si_code > 0) { /* kernel-generated on Linux: a kill/raise is never ours (Darwin: always > 0) */
		uint64_t to = guard_claim(get_pc(uc), (uint64_t)(uintptr_t)si->si_addr);
		if (to) {
			set_pc(uc, to); /* nothing else changes */
			return;
		}
	}
	for (i = 0; i + 1 < NSIGS && SIGS[i] != sig; i++) {}
	chain(sig, si, ctx, &prev[i]);
}

static void say(char *why, size_t n, const char *s) {
	if (why && n) snprintf(why, n, "%s", s);
}

/* every previous action read, then ours set on each signal; nothing half-installed (a retry would
 * chain to itself), as guard.py's install */
static int set_all(const struct sigaction *act) {
	size_t i, k;
	for (i = 0; i < NSIGS; i++)
		if (sigaction(SIGS[i], NULL, &prev[i])) return -1;
	for (i = 0; i < NSIGS; i++)
		if (sigaction(SIGS[i], act, NULL)) {
			for (k = 0; k < i; k++) sigaction(SIGS[k], &prev[k], NULL);
			return -1;
		}
	return 0;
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
		if (guard_init()) {
			say(why, n, "out of memory (the guard registry)");
			r = -1;
		} else if (set_all(&act)) {
			say(why, n, "sigaction failed");
			r = -1;
		} else {
			installed = 1;
		}
	}
	os_unlock(NULL);
	return r;
}

static int broken_on(int sig, char *why, size_t n) {
	struct sigaction cur;
	Dl_info di;
	void (*h)(int, siginfo_t *, void *);
	void *p;
	size_t i;
	int r = 0;
	const char *reason = NULL;
	if (sigaction(sig, NULL, &cur)) {
		say(why, n, "sigaction failed");
		return 1;
	}
	if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == handler) return 0;
	if (cur.sa_handler == SIG_DFL || cur.sa_handler == SIG_IGN) {
		say(why, n, sig == SIGSEGV ? "SIGSEGV reset to SIG_DFL/SIG_IGN" : "SIGBUS reset to SIG_DFL/SIG_IGN");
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

/* each signal ours takes (S0017 "The guard handler", `broken`; Darwin: either signal breaks it) */
int os_guard_broken(char *why, size_t n) {
	size_t i;
	if (!installed) {
		say(why, n, "not installed");
		return 1;
	}
	for (i = 0; i < NSIGS; i++)
		if (broken_on(SIGS[i], why, n)) return 1;
	return 0;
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
#endif
