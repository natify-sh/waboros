/* S0017 step 8b: the vectored guard handler (os_windows.c) on hand-assembled guard code, no Python, no
 * file, as test_guard.c on POSIX: a trap, and the instance goes on (also on another thread); faults
 * that are not ours go on down the list as without us (a fault point outside the reservations, a load
 * that is not a fault point, a fault in C code, a removed entry): to a later vectored handler, to a
 * frame's __except (MSVC), or, with nothing behind, the process ends with 0xC0000005; a second copy of
 * the loader (the DLL through LoadLibrary: its own registry and handler) in both install orders. Each
 * case runs in a child process (this program with the case number): a vectored handler stays for the
 * process's lifetime. argv[1] is the DLL or "-"; argv[2] the case (the child). The summary line names
 * the cases that ran ("cases 0-9 ran, two copies" with the DLL; CI checks it). Windows x64 and ARM64. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

#if defined(_M_X64) || defined(__x86_64__)
/* f(p) at 0 and g(p) at 7 load [rcx] (Win64); the load of f (offset 4) is a fault point resuming at
 * 14, which returns 2; the load of g (offset 11) is not one */
static const uint8_t CODE[] = {0xf3, 0x0f, 0x1e, 0xfa, 0x8b, 0x01, 0xc3,
                               0xf3, 0x0f, 0x1e, 0xfa, 0x8b, 0x01, 0xc3,
                               0xb8, 0x02, 0, 0, 0, 0xc3};
#define G_AT 7
#define RESUME 14
#else
/* the A64 code of test_guard.c: `bti c; ldr w0, [x0]; ret` at 0 and 12, f's load resumes at 24 */
#define W(x) (uint8_t)((x) & 0xff), (uint8_t)((x) >> 8 & 0xff), (uint8_t)((x) >> 16 & 0xff), (uint8_t)((x) >> 24)
static const uint8_t CODE[] = {W(0xd503245fu), W(0xb9400000u), W(0xd65f03c0u),
                               W(0xd503245fu), W(0xb9400000u), W(0xd65f03c0u),
                               W(0x52800040u), W(0xd65f03c0u)};
#define G_AT 12
#define RESUME 24
#endif
static const uint8_t MAP[8] = {4, 0, 0, 0, RESUME, 0, 0, 0};
#define RES ((uint64_t)1 << 20)
#define AV 0xC0000005u

typedef struct { /* one copy of the loader's guard functions */
	int (*install)(char *, size_t);
	int (*broken)(char *, size_t);
	int64_t (*add)(uint32_t, uint64_t, uint64_t, const uint8_t *, uint64_t);
	void (*remove)(uint32_t, int64_t);
	uint8_t *code, *res;
	int64_t cslot;
} Copy2;
static Copy2 A, B;
static uint8_t *stray; /* a reservation nobody registers */
static volatile LONG later; /* calls of the later vectored handler */

typedef int32_t (*load_fn)(volatile const void *);
static int32_t run(const uint8_t *code, int which, const void *p) {
	load_fn f;
	const uint8_t *at = code + (which ? G_AT : 0);
	memcpy(&f, &at, sizeof f);
	return f(p);
}

static void setup(Copy2 *c) {
	uint64_t n;
	char why[120];
	if (c->install(why, sizeof why) || c->broken(why, sizeof why)) {
		fprintf(stderr, "install: %s\n", why);
		ExitProcess(90);
	}
	c->code = os_exec_map(CODE, sizeof CODE, &n);
	c->res = (uint8_t *)os_reserve(RES);
	if (!c->code || !c->res || os_commit(c->res, 4096)) ExitProcess(91);
	c->res[0] = 7;
	c->cslot = c->add(0, (uint64_t)(uintptr_t)c->code, (uint64_t)(uintptr_t)c->code + sizeof CODE, MAP, 1);
	if (c->cslot < 0 || c->add(1, (uint64_t)(uintptr_t)c->res, (uint64_t)(uintptr_t)c->res + RES, NULL, 0) < 0)
		ExitProcess(92);
}

static int traps(const Copy2 *c) { /* the committed page reads, the next one traps */
	return run(c->code, 0, c->res) == 7 && run(c->code, 0, c->res + 4096) == 2 && run(c->code, 0, c->res + RES - 1) == 2;
}

static LONG CALLBACK later_handler(PEXCEPTION_POINTERS ep) { /* last in the list: a foreign AV ends here */
	const EXCEPTION_RECORD *er = ep->ExceptionRecord;
	InterlockedIncrement(&later);
	if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2 &&
	    er->ExceptionInformation[1] == (ULONG_PTR)stray)
		ExitProcess(42);
	return EXCEPTION_CONTINUE_SEARCH;
}

static void touch(const void *p) { (void)*(volatile const uint8_t *)p; }
static DWORD WINAPI thread_main(LPVOID arg) { return (DWORD)traps((const Copy2 *)arg); }

static int child(int k) {
	char why[80];
	switch (k) {
	case 0: /* a trap, and the instance goes on; `broken` 0, the non-chaining declaration a no-op */
		setup(&A);
		return traps(&A) && !A.broken(why, sizeof why) && waboros_guard_nonchaining(&A, NULL) == WABOROS_OK ? 0 : 1;
	case 1: /* a fault point outside every reservation: on to a later handler, which ours never reaches */
		setup(&A);
		AddVectoredExceptionHandler(0, later_handler);
		if (!traps(&A) || later) return 1;
		run(A.code, 0, stray);
		return 1;
	case 2: setup(&A); AddVectoredExceptionHandler(0, later_handler); touch(stray); return 1; /* C code: 42 */
	case 3: /* a frame's __except sees a foreign fault (MSVC; elsewhere case 2 covers "on down the list") */
		setup(&A);
#ifdef _MSC_VER
		__try {
			touch(stray);
		} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
			return traps(&A) ? 0 : 1;
		}
		return 1;
#else
		return traps(&A) ? 0 : 1;
#endif
	case 4: case 5: /* two copies, A then B and B then A: each claims its own faults; a foreign one through both */
		setup(k == 4 ? &A : &B);
		setup(k == 4 ? &B : &A);
		if (!traps(&A) || !traps(&B) || A.broken(why, sizeof why) || B.broken(why, sizeof why)) return 1;
		touch(stray);
		return 1;
	case 6: setup(&A); touch(stray); return 1;                         /* nothing behind: 0xC0000005 */
	case 7: setup(&A); run(A.code, 1, A.res + 4096); return 1;         /* not a fault point */
	case 8: setup(&A); A.remove(0, A.cslot); run(A.code, 0, A.res + 4096); return 1; /* removed */
	case 9: { /* another thread */
		DWORD ok = 0;
		HANDLE t;
		setup(&A);
		t = CreateThread(NULL, 0, thread_main, &A, 0, NULL);
		if (!t || WaitForSingleObject(t, 20000) != WAIT_OBJECT_0 || !GetExitCodeThread(t, &ok)) return 1;
		CloseHandle(t);
		return ok == 1 ? 0 : 1;
	}
	}
	return 1;
}

static const DWORD WANT[] = {0, 42, 42, 0, AV, AV, AV, AV, AV, 0};

int main(int argc, char **argv) {
	char exe[MAX_PATH], cmd[2 * MAX_PATH + 64], path[MAX_PATH], *q;
	const char *dll = argc > 1 ? argv[1] : "-";
	int k, bad = 0, ran = 0, two = strcmp(dll, "-") != 0;
	A.install = os_guard_install;
	A.broken = os_guard_broken;
	A.add = os_guard_add;
	A.remove = os_guard_remove;
	if (two) {
		HMODULE h;
		FARPROC s[4];
		snprintf(path, sizeof path, "%s", dll);
		for (q = path; *q; q++) /* CMake gives `/`; LoadLibrary wants `\` */
			if (*q == '/') *q = '\\';
		h = LoadLibraryA(path);
		if (!h) {
			fprintf(stderr, "LoadLibrary %s: %lu\n", dll, (unsigned long)GetLastError());
			return 1;
		}
		s[0] = GetProcAddress(h, "os_guard_install");
		s[1] = GetProcAddress(h, "os_guard_broken");
		s[2] = GetProcAddress(h, "os_guard_add");
		s[3] = GetProcAddress(h, "os_guard_remove");
		if (!s[0] || !s[1] || !s[2] || !s[3]) {
			fprintf(stderr, "the second copy lacks the guard functions\n");
			return 1;
		}
		memcpy(&B.install, &s[0], sizeof s[0]); /* FARPROC to the function's own type */
		memcpy(&B.broken, &s[1], sizeof s[1]);
		memcpy(&B.add, &s[2], sizeof s[2]);
		memcpy(&B.remove, &s[3], sizeof s[3]);
	}
	stray = (uint8_t *)os_reserve(4096);
	if (argc > 2) {
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); /* no WER dialog for case 6 */
		ExitProcess((UINT)child(atoi(argv[2])));
	}
	if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return 1;
	for (k = 0; k < (int)(sizeof WANT / sizeof WANT[0]); k++) {
		STARTUPINFOA si;
		PROCESS_INFORMATION pi;
		DWORD got = 0;
		if ((k == 4 || k == 5) && !two) continue; /* no DLL built */
		memset(&si, 0, sizeof si);
		si.cb = sizeof si;
		si.dwFlags = STARTF_USESTDHANDLES; /* the child's stderr reaches ctest's log */
		si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
		si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
		snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" %d", exe, dll, k);
		fflush(NULL);
		if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) return 1;
		ran++;
		if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) { /* a fault that loops */
			TerminateProcess(pi.hProcess, 99);
			WaitForSingleObject(pi.hProcess, INFINITE);
		}
		GetExitCodeProcess(pi.hProcess, &got);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		if (got != WANT[k]) {
			fprintf(stderr, "case %d: got 0x%lx, want 0x%lx\n", k, (unsigned long)got, (unsigned long)WANT[k]);
			bad = 1;
		}
	}
	if (ran == k) printf("cases 0-%d ran%s\n", k - 1, two ? ", two copies" : "");
	else printf("%d of %d cases ran (no DLL: not cases 4 and 5)\n", ran, k);
	return bad;
}
