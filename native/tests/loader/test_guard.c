/* S0017 step 4a: the guard handler (os_posix.c) on hand-assembled guard code, no Python, no file:
 * a fault point that traps, faults that are not ours and behave as without us (a fault outside the
 * reservations, at a PC that is not a fault point, in C code; a sent SIGSEGV), foreign handlers
 * before and after ours, `broken`, a second copy of the loader (the shared library, dlopen'd with
 * RTLD_LOCAL: its own registry and handler) in both install orders, another thread, removed
 * entries, a previous SA_RESETHAND handler that returns (Linux: the fault must end the process, not
 * loop; Darwin: the flag reads back absent, LESSONS 179), and `si_code` deciding (the handler called directly with a crafted siginfo). Each case
 * runs in a forked child: the handler stays for the process's lifetime. Not tested: the zeroing of
 * a removed entry in the older table copies (only a reader still holding an old head sees them).
 * Linux glibc x86-64 and aarch64 (step 6a: `bti c` pads, the PC in uc_mcontext.pc); macOS x86-64 and
 * arm64 (step 7b): pages of os_page() (16 KiB on arm64), the foreign handlers on SIGSEGV and SIGBUS, a
 * fault on a PROT_NONE page ends with SIGBUS (WANT's Darwin table), case 6 skipped (LESSONS 57), case 17
 * checks that xnu hides SA_RESETHAND (LESSONS 179); case 19
 * resets SIGBUS alone. argv[1] is the shared library or "-". */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef __APPLE__
#include <ucontext.h> /* Darwin: ucontext_t comes with <signal.h>; <ucontext.h> wants _XOPEN_SOURCE */
#endif

#include "internal.h"

#if !(defined(__x86_64__) || defined(__aarch64__)) || !(defined(__GLIBC__) || defined(__APPLE__))
int main(void) { return 77; } /* no handler on this host yet (S0017 "Rows") */
#else

#if defined(__x86_64__)
/* f(p) at 0 and g(p) at 7 load [p]; the load of f (offset 4) is a fault point resuming at 14,
 * which returns 2; the load of g (offset 11) is not one */
static const uint8_t CODE[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x8b, 0x07, 0xc3,
                               0xf3, 0x0f, 0x1e, 0xfa, 0x8b, 0x07, 0xc3,
                               0xb8, 0x02, 0, 0, 0, 0xc3};
#define G_AT 7
#define RESUME 14
#else
/* the same in A64: f at 0 and g at 12 are `bti c; ldr w0, [x0]; ret`; f's load (offset 4) resumes at
 * 24, `mov w0, #2; ret` (checked with aarch64-linux-gnu-objdump) */
#define W(x) (uint8_t)((x) & 0xff), (uint8_t)((x) >> 8 & 0xff), (uint8_t)((x) >> 16 & 0xff), (uint8_t)((x) >> 24)
static const uint8_t CODE[] = {W(0xd503245fu), W(0xb9400000u), W(0xd65f03c0u),
                               W(0xd503245fu), W(0xb9400000u), W(0xd65f03c0u),
                               W(0x52800040u), W(0xd65f03c0u)};
#define G_AT 12
#define RESUME 24
#endif
#ifdef __APPLE__ /* the PC behind the uc_mcontext pointer. SENT: an si_code <= 0 that the filter must pass
                  * on; xnu itself delivers a sent SIGSEGV/SIGBUS with si_code > 0 (LESSONS 57), so on Darwin
                  * this checks the filter, not what xnu sends */
#define DARWIN 1
#define SENT 0
#ifdef __x86_64__
#define PC(uc) ((uc).uc_mcontext->__ss.__rip)
#else
#define PC(uc) ((uc).uc_mcontext->__ss.__pc)
#endif
typedef uint64_t pc_t;
static const int SIGS[] = {SIGSEGV, SIGBUS};
#else
#define DARWIN 0
#define SENT SI_USER
#ifdef __x86_64__
#define PC(uc) ((uc).uc_mcontext.gregs[REG_RIP])
typedef greg_t pc_t;
#else
#define PC(uc) ((uc).uc_mcontext.pc)
typedef unsigned long long pc_t;
#endif
static const int SIGS[] = {SIGSEGV};
#endif
#define NSIGS (int)(sizeof SIGS / sizeof SIGS[0])
static const uint8_t MAP[8] = {4, 0, 0, 0, RESUME, 0, 0, 0};
#define RES ((uint64_t)1 << 20)

typedef struct { /* one copy of the loader's guard functions */
	int (*install)(char *, size_t);
	int (*broken)(char *, size_t);
	int64_t (*add)(uint32_t, uint64_t, uint64_t, const uint8_t *, uint64_t);
	void (*remove)(uint32_t, int64_t);
	int (*nonchaining)(const void *, const char *);
	uint8_t *code, *res; /* its code area and its reservation (the first page committed) */
	int64_t cslot;
} Copy2;
static Copy2 A, B;
static int haveB;
static uint8_t *stray; /* a reservation nobody registers */
static uint64_t PG;     /* os_page() */

typedef int32_t (*load_fn)(volatile const void *);
#if defined(__clang__)
__attribute__((no_sanitize("function")))
#endif
static int32_t run(const uint8_t *code, int which, const void *p) {
	load_fn f;
	const uint8_t *at = code + (which ? G_AT : 0);
	memcpy(&f, &at, sizeof f);
	return f(p);
}

static void setup(Copy2 *c) {
	uint64_t n;
	char why[120];
	if (c->install(why, sizeof why)) {
		fprintf(stderr, "install: %s\n", why);
		_exit(90);
	}
	c->code = os_exec_map(CODE, sizeof CODE, &n);
	c->res = (uint8_t *)os_reserve(RES);
	if (!c->code || !c->res || os_commit(c->res, PG)) _exit(91);
	c->res[0] = 7;
	c->cslot = c->add(0, (uint64_t)(uintptr_t)c->code, (uint64_t)(uintptr_t)c->code + sizeof CODE, MAP, 1);
	if (c->cslot < 0 || c->add(1, (uint64_t)(uintptr_t)c->res, (uint64_t)(uintptr_t)c->res + RES, NULL, 0) < 0) _exit(92);
}

static int traps(const Copy2 *c) { /* the committed page reads, the next one traps */
	return run(c->code, 0, c->res) == 7 && run(c->code, 0, c->res + PG) == 2 && run(c->code, 0, c->res + RES - 1) == 2;
}

static struct sigaction foreign_prev[32]; /* by signal number */
static void foreign_info(int sig, siginfo_t *si, void *uc) {
	(void)sig, (void)uc;
	_exit(si->si_addr == (void *)stray ? 42 : 44);
}
static void foreign_plain(int sig) { _exit(sig == SIGSEGV ? 43 : sig == SIGBUS ? 46 : 45); }
static void foreign_return(int sig) { (void)sig; } /* returns: under SA_RESETHAND the fault recurs under SIG_DFL */
static volatile int marked;
static void foreign_mark(int sig, siginfo_t *si, void *uc) { (void)sig, (void)si, (void)uc; marked++; }

/* the installed handler of `sig` called directly with a crafted siginfo: a fault point and an address
 * in the reservation, `code` as si_code; returns the PC it leaves and counts the chained calls */
static uint64_t direct(int sig, int code, const Copy2 *c) {
	struct sigaction cur;
	siginfo_t si;
	ucontext_t uc;
#ifdef __APPLE__
	struct __darwin_mcontext64 mc;
	memset(&mc, 0, sizeof mc);
#endif
	memset(&si, 0, sizeof si);
	memset(&uc, 0, sizeof uc);
#ifdef __APPLE__
	uc.uc_mcontext = &mc;
#endif
	si.si_signo = sig;
	si.si_code = code;
	si.si_addr = c->res + PG;
	PC(uc) = (pc_t)(uintptr_t)(c->code + 4);
	sigaction(sig, NULL, &cur);
	cur.sa_sigaction(sig, &si, &uc);
	return (uint64_t)PC(uc);
}
static void foreign_chain(int sig, siginfo_t *si, void *uc) { /* passes everything on */
	if (foreign_prev[sig].sa_flags & SA_SIGINFO) foreign_prev[sig].sa_sigaction(sig, si, uc);
}
static void set(int flags, void (*info)(int, siginfo_t *, void *), void (*plain)(int)) { /* on every signal ours takes */
	struct sigaction a;
	int i;
	memset(&a, 0, sizeof a);
	sigemptyset(&a.sa_mask);
	a.sa_flags = flags;
	if (info) a.sa_sigaction = info;
	else a.sa_handler = plain;
	for (i = 0; i < NSIGS; i++) sigaction(SIGS[i], &a, &foreign_prev[SIGS[i]]);
}
static void touch(const void *p) { (void)*(volatile const uint8_t *)p; }

static void *thread_main(void *arg) { return (void *)(uintptr_t)traps((const Copy2 *)arg); }

/* the cases: the child's exit code, or 128 + the signal that ended it */
static int child(int k) {
	char why[160];
	switch (k) {
	case 0: setup(&A); return traps(&A) ? 0 : 1;                       /* a trap, and the instance goes on */
	case 1: setup(&A); run(A.code, 0, stray); return 1;                /* a fault point, outside every reservation */
	case 16: setup(&A); touch(stray); return 1;                        /* in C code: SIGSEGV, as without us */
	case 17: /* SIGSEGV, not a loop. Darwin: xnu's sigaction does not report SA_RESETHAND, so ours cannot
	          * apply it and the fault loops (LESSONS 179); this checks that the flag reads back absent */
		set((int)SA_RESETHAND, NULL, foreign_return);
		if (DARWIN) {
			struct sigaction r;
			int i;
			for (i = 0; i < NSIGS; i++)
				if (sigaction(SIGS[i], NULL, &r) || ((unsigned)r.sa_flags & (unsigned)SA_RESETHAND)) return 1;
			return 0;
		}
		setup(&A);
		touch(stray);
		return 1;
	case 18: /* si_code decides: a sent signal (si_code <= 0) at a fault point is not ours, a fault is */
		set(SA_SIGINFO, foreign_mark, NULL);
		setup(&A);
		if (direct(SIGSEGV, SENT, &A) != (uint64_t)(uintptr_t)(A.code + 4) || marked != 1) return 1;
		if (DARWIN && direct(SIGBUS, BUS_ADRERR, &A) != (uint64_t)(uintptr_t)(A.code + RESUME)) return 1;
		return direct(SIGSEGV, SEGV_ACCERR, &A) == (uint64_t)(uintptr_t)(A.code + RESUME) && marked == 1 ? 0 : 1;
	case 19: { /* SIGBUS alone reset after ours: broken where ours takes it (Darwin), else not ours to judge */
		struct sigaction d;
		setup(&A);
		memset(&d, 0, sizeof d);
		sigemptyset(&d.sa_mask);
		d.sa_handler = SIG_DFL;
		sigaction(SIGBUS, &d, NULL);
		if (!DARWIN) return A.broken(why, sizeof why) ? 1 : 0;
		return A.broken(why, sizeof why) && strstr(why, "SIGBUS") ? 0 : 1;
	}
	case 20: set((int)SA_RESETHAND, NULL, foreign_return); touch(stray); return 1; /* case 17 without us: the control */
	case 2: setup(&A); run(A.code, 1, A.res + PG); return 1;          /* not a fault point: SIGSEGV */
	case 3: setup(&A); raise(SIGSEGV); return 1;                       /* sent, SIG_DFL before us: SIGSEGV */
	case 4: setup(&A); kill(getpid(), SIGSEGV); return 1;
	case 5: set(0, NULL, SIG_IGN); setup(&A); if (!traps(&A)) return 1; raise(SIGSEGV); return 0; /* ignored, as without us */
	case 6: set(0, NULL, SIG_IGN); setup(&A); touch(stray); return 1;   /* a fault is not ignorable: SIGSEGV */
	case 7: set(SA_SIGINFO, foreign_info, NULL); setup(&A); if (!traps(&A)) return 1; touch(stray); return 1; /* 42 */
	case 8: set(0, NULL, foreign_plain); setup(&A); if (!traps(&A)) return 1; touch(stray); return 1;          /* 43 */
	case 9: /* a foreign chaining handler after ours: still ours; broken only once its image is declared */
		setup(&A);
		set(SA_SIGINFO, foreign_chain, NULL);
		if (!traps(&A) || A.broken(why, sizeof why) || A.nonchaining((const void *)&child, NULL)) return 1;
		if (!A.broken(why, sizeof why) || !strstr(why, "non-chaining")) return 1;
		if (A.nonchaining((const void *)&child, "the test's handler") || !A.broken(why, sizeof why) ||
		    strcmp(why, "the test's handler")) return 1;
		touch(stray); /* through it and ours to SIG_DFL: SIGSEGV */
		return 1;
	case 10: /* SIG_DFL or SIG_IGN after ours: broken */
		setup(&A);
		if (A.broken(why, sizeof why)) return 1;
		set(0, NULL, SIG_DFL);
		if (!A.broken(why, sizeof why) || !strstr(why, "SIG_DFL")) return 1;
		set(0, NULL, SIG_IGN);
		return A.broken(why, sizeof why) ? 0 : 1;
	case 11: case 12: /* two copies, A then B and B then A: each claims its own faults only */
		setup(k == 11 ? &A : &B);
		setup(k == 11 ? &B : &A);
		if (!traps(&A) || !traps(&B) || A.broken(why, sizeof why) || B.broken(why, sizeof why)) return 1;
		touch(stray); /* through both to SIG_DFL: SIGSEGV */
		return 1;
	case 13: { /* another thread */
		pthread_t t;
		void *ok = NULL;
		setup(&A);
		if (pthread_create(&t, NULL, thread_main, &A) || pthread_join(t, &ok)) return 1;
		return ok ? 0 : 1;
	}
	case 14: setup(&A); A.remove(0, A.cslot); run(A.code, 0, A.res + PG); return 1; /* removed: SIGSEGV */
	case 15: /* the registry grows past its first table, and a removed slot is reused */
		setup(&A);
		for (int i = 0; i < 40; i++)
			if (A.add(1, 16 + 16 * (uint64_t)i, 24 + 16 * (uint64_t)i, NULL, 0) < 0) return 1;
		A.remove(1, 3);
		return A.add(1, 8, 9, NULL, 0) == 3 && traps(&A) ? 0 : 1;
	}
	return 1;
}

#ifdef __APPLE__ /* a fault on a PROT_NONE page is SIGBUS (F); case 6 is skipped below */
#define F (128 + SIGBUS)
static const int WANT[] = {0, F, F, 128 + SIGSEGV, 128 + SIGSEGV, 0, -1, 42, 46, F, 0, F, F, 0, F, 0, F, 0, 0, 0, -2};
#undef F
#else
static const int WANT[] = {0, 128 + SIGSEGV, 128 + SIGSEGV, 128 + SIGSEGV, 128 + SIGSEGV, 0, 128 + SIGSEGV, 42, 43,
                           128 + SIGSEGV, 0, 128 + SIGSEGV, 128 + SIGSEGV, 0, 128 + SIGSEGV, 0, 128 + SIGSEGV,
                           128 + SIGSEGV, 0, 0, 128 + SIGSEGV};
#endif

int main(int argc, char **argv) {
	int k, bad = 0;
	A.install = os_guard_install;
	A.broken = os_guard_broken;
	A.add = os_guard_add;
	A.remove = os_guard_remove;
	A.nonchaining = waboros_guard_nonchaining;
	if (argc > 1 && strcmp(argv[1], "-")) {
		void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		if (!h) {
			fprintf(stderr, "dlopen: %s\n", dlerror());
			return 1;
		}
		void *s[5] = {dlsym(h, "os_guard_install"), dlsym(h, "os_guard_broken"), dlsym(h, "os_guard_add"),
		              dlsym(h, "os_guard_remove"), dlsym(h, "waboros_guard_nonchaining")};
		memcpy(&B.install, &s[0], sizeof s[0]); /* POSIX: an object pointer from dlsym is the function */
		memcpy(&B.broken, &s[1], sizeof s[1]);
		memcpy(&B.add, &s[2], sizeof s[2]);
		memcpy(&B.remove, &s[3], sizeof s[3]);
		memcpy(&B.nonchaining, &s[4], sizeof s[4]);
		haveB = s[0] && s[1] && s[2] && s[3] && s[4] && B.install != os_guard_install;
		if (!haveB) {
			fprintf(stderr, "the second copy is not a copy\n");
			return 1;
		}
	}
	PG = os_page();
	stray = (uint8_t *)os_reserve(PG);
	for (k = 0; k < (int)(sizeof WANT / sizeof WANT[0]); k++) {
		int st = 0, got;
		pid_t p;
		if ((k == 11 || k == 12) && !haveB) continue; /* no shared library built */
		if (k == 6 && DARWIN) { /* xnu drops an ignored fault and the access repeats forever, as without us */
			printf("case 6 skipped: a fault under SIG_IGN loops on Darwin (LESSONS 57)\n");
			continue;
		}
		fflush(NULL);
		p = fork();
		if (p == 0) {
			alarm(20); /* a fault that loops ends as SIGALRM, not a hung test */
			_exit(child(k));
		}
		if (p < 0 || waitpid(p, &st, 0) != p) return 1;
		got = WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1;
		if (WANT[k] == -2) { /* reported, not checked: what xnu does with case 17 when ours is absent */
			printf("case %d (control, no handler of ours): got %d\n", k, got);
			continue;
		}
		if (got != WANT[k]) {
			fprintf(stderr, "case %d: got %d, want %d\n", k, got, WANT[k]);
			bad = 1;
		}
	}
	printf("%d cases%s\n", k, haveB ? ", two copies" : "");
	return bad;
}
#endif
