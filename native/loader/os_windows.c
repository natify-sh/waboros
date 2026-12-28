/* The platform layer on Windows x64 and ARM64 (S0017 Decision 12, step 8a): memory with W^X,
 * reservations, locks, the thread id and the stack bounds, after execmem.py's Windows branch and
 * instance.py `_stack_bounds` (the oracle); the vectored fault handler (step 8b, WABOROS_GUARD), whose
 * registry is guard.c's, with its CET continuation targets on x64 (step 8c). Built without
 * WABOROS_GUARD, guard files are refused at step 5 and explicit files run, as os_posix.c without it. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602 /* GetCurrentThreadStackLimits: Windows 8 */
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

struct os_mutex {
	SRWLOCK m;
};
static os_mutex process_lock = {SRWLOCK_INIT};

os_mutex *os_lock_new(void) {
	os_mutex *l = (os_mutex *)malloc(sizeof *l);
	if (l) InitializeSRWLock(&l->m);
	return l;
}
void os_lock_free(os_mutex *l) { free(l); } /* an SRWLOCK needs no destruction */
void os_lock(os_mutex *l) { AcquireSRWLockExclusive(&(l ? l : &process_lock)->m); }
void os_unlock(os_mutex *l) { ReleaseSRWLockExclusive(&(l ? l : &process_lock)->m); }

uint64_t os_page(void) {
	SYSTEM_INFO si;
	GetSystemInfo(&si);
	return si.dwPageSize ? (uint64_t)si.dwPageSize : 4096;
}

static uint64_t round_page(uint64_t n) {
	uint64_t p = os_page();
	return (n + p - 1) / p * p;
}

/* [p, p + size) read-write -> read-execute (never both), then FlushInstructionCache over the first
 * n bytes: required on ARM64 (the instruction cache is not coherent with data writes, S0004) and
 * documented for any code a process writes, so on x64 too (execmem.py flushes on ARM64) */
int os_exec_seal(uint8_t *p, uint64_t size, uint64_t n) {
	DWORD old;
	if (!VirtualProtect(p, (SIZE_T)size, PAGE_EXECUTE_READ, &old)) return -1;
	return FlushInstructionCache(GetCurrentProcess(), p, (SIZE_T)n) ? 0 : -1;
}

/* the one function that maps code: the runtime's entry, the trampoline copies, a module's .text */
uint8_t *os_exec_map(const uint8_t *code, uint64_t n, uint64_t *mapped) {
	uint64_t size = round_page(n ? n : 1);
	uint8_t *p;
	if (size > (uint64_t)(SIZE_T)-1) return NULL;
	p = (uint8_t *)VirtualAlloc(NULL, (SIZE_T)size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (!p) return NULL;
	memcpy(p, code, (size_t)n);
	if (os_exec_seal(p, size, n)) {
		VirtualFree(p, 0, MEM_RELEASE);
		return NULL;
	}
	*mapped = size;
	return p;
}

/* every caller frees a whole mapping (os_exec_map's or os_reserve's): MEM_RELEASE takes size 0 */
void os_unmap(void *p, uint64_t n) {
	if (p && n) VirtualFree(p, 0, MEM_RELEASE);
}

void *os_reserve(uint64_t n) {
	if (!n) n = os_page();
	if (n > (uint64_t)(SIZE_T)-1) return NULL;
	return VirtualAlloc(NULL, (SIZE_T)n, MEM_RESERVE, PAGE_NOACCESS);
}

/* read-write, as mprotect does on POSIX: commit (a no-op on pages already committed), then
 * VirtualProtect, so pages already committed with another protection (a sealed code page, which
 * ctest loader_entry rewrites) become read-write without relying on VirtualAlloc to change it */
int os_commit(void *p, uint64_t n) {
	DWORD old;
	n = round_page(n);
	if (!n) return 0;
	if (!VirtualAlloc(p, (SIZE_T)n, MEM_COMMIT, PAGE_READWRITE)) return -1;
	return VirtualProtect(p, (SIZE_T)n, PAGE_READWRITE, &old) ? 0 : -1;
}

uint64_t os_thread_id(void) { return (uint64_t)GetCurrentThreadId(); }

/* instance.py `_stack_bounds` on Windows: GetCurrentThreadStackLimits' raw values, the guard region
 * included (Decision 12 (11)) */
int os_stack_bounds(uint64_t *lo, uint64_t *hi) {
	ULONG_PTR l = 0, h = 0;
	GetCurrentThreadStackLimits(&l, &h);
	*lo = (uint64_t)l;
	*hi = (uint64_t)h;
	return l != 0 && h > l;
}

/* ---------------------------------------------------------------- the guard handler (S0017 step 8b)
 * A vectored exception handler, after common/guard.py `_install_vectored` and the `windows` branch of
 * x86_64/abi.py and aarch64/abi.py `fault_handler` (the oracle; Wasmtime's vectored_exceptions.rs
 * does the same): first in the list (`AddVectoredExceptionHandler(1, h)`), once per process, never
 * removed. Ours only for EXCEPTION_ACCESS_VIOLATION (with its two parameters) whose PC (`Rip`, `Pc`)
 * is a fault point and whose ExceptionInformation[1] lies in a reservation (guard.c); then the PC
 * becomes the resume address, nothing else changes, and execution continues. Everything else goes on
 * down the list (EXCEPTION_CONTINUE_SEARCH): the OS walks it, so nothing is chained. */
#ifdef WABOROS_HANDLER
static PVOID veh; /* the handle: set once under the process lock with a release store, read with an acquire load */
#if defined(__GNUC__) || defined(__clang__)
#define VEH_LOAD() __atomic_load_n(&veh, __ATOMIC_ACQUIRE)
#define VEH_STORE(v) __atomic_store_n(&veh, (v), __ATOMIC_RELEASE)
#else
#define VEH_LOAD() ReadPointerAcquire(&veh)
#define VEH_STORE(v) WritePointerRelease(&veh, (v))
#endif

WB_NO_ASAN static LONG CALLBACK handler(PEXCEPTION_POINTERS ep) {
	const EXCEPTION_RECORD *er = ep->ExceptionRecord;
	CONTEXT *c = ep->ContextRecord;
	uint64_t to;
	if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
#if defined(_M_X64) || defined(__x86_64__)
	to = guard_claim((uint64_t)c->Rip, (uint64_t)er->ExceptionInformation[1]);
	if (!to) return EXCEPTION_CONTINUE_SEARCH;
	c->Rip = (DWORD64)to;
#else
	to = guard_claim((uint64_t)c->Pc, (uint64_t)er->ExceptionInformation[1]);
	if (!to) return EXCEPTION_CONTINUE_SEARCH;
	c->Pc = (DWORD64)to;
#endif
	return EXCEPTION_CONTINUE_EXECUTION;
}

static void say(char *why, size_t n, const char *s) {
	if (why && n) snprintf(why, n, "%s", s);
}

/* CET continuation targets (S0017 step 8c). Under user shadow stacks with context-IP validation, the
 * Rip the handler writes must be a registered EH continuation target, or continuing ends the process
 * with 0xC0000409 (LESSONS 61). The policy is common/guard.py `_eh_policy`'s, read once at install,
 * and the calls are `_eh_targets`'. The SDK's names (winnt.h, Windows SDK 10.0.19041; mingw-w64 has
 * none) are mirrored under our own names, so no header needs them. */
typedef struct {
	ULONG_PTR addr, flags; /* PROCESS_DYNAMIC_EH_CONTINUATION_TARGET {TargetAddress, Flags} */
} EhTarget;
#define EH_ADD 1u       /* DYNAMIC_EH_CONTINUATION_TARGET_ADD (0: remove) */
#define EH_PROCESSED 2u /* DYNAMIC_EH_CONTINUATION_TARGET_PROCESSED, set by the call */
typedef BOOL(WINAPI *EhSet)(HANDLE, USHORT, EhTarget *); /* SetProcessDynamicEHContinuationTargets */
static EhSet eh_set; /* under the process lock; NULL: nothing to register (always on ARM64: no CET) */

static int eh_cmp(const void *a, const void *b) {
	ULONG_PTR x = ((const EhTarget *)a)->addr, y = ((const EhTarget *)b)->addr;
	return x < y ? -1 : x > y;
}

/* t[0, n) in calls of at most 65 535 (a USHORT count); 0 when every entry came back PROCESSED */
static int eh_pass(EhTarget *t, uint64_t n, ULONG_PTR flags) {
	uint64_t at, i;
	for (at = 0; at < n; at += 0xFFFF) {
		USHORT k = (USHORT)(n - at < 0xFFFF ? n - at : 0xFFFF);
		BOOL ok;
		for (i = 0; i < k; i++) t[at + i].flags = flags;
		ok = eh_set(GetCurrentProcess(), k, t + at);
		for (i = 0; i < k; i++)
			if (!(t[at + i].flags & EH_PROCESSED)) ok = FALSE;
		if (!ok) return -1;
	}
	return 0;
}

int os_eh_targets(uint64_t lo, const uint8_t *map, uint64_t count, int add) {
	EhTarget *t;
	uint64_t i, n = 0, m = 0;
	int r = 0;
	if (!eh_set || !count) return 0;
	if (count > (uint64_t)(SIZE_MAX / sizeof *t) || !(t = (EhTarget *)calloc((size_t)count, sizeof *t))) return -1;
	for (i = 0; i < count; i++) { /* the resume offset: the second u32 of each pair */
		const uint8_t *p = map + 8 * i + 4;
		t[i].addr = (ULONG_PTR)(lo + ((uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 24));
	}
	qsort(t, (size_t)count, sizeof *t, eh_cmp);
	for (i = 0; i < count; i++) /* each address once */
		if (!n || t[i].addr != t[n - 1].addr) t[n++].addr = t[i].addr;
	if (eh_pass(t, n, add ? EH_ADD : 0)) {
		r = -2;
		for (i = 0; add && i < n; i++) /* nothing stays registered for code that will not run */
			if (t[i].flags & EH_PROCESSED) t[m++].addr = t[i].addr;
		if (m) (void)eh_pass(t, m, 0);
	}
	free(t);
	return r;
}

#if defined(_M_X64) || defined(__x86_64__)
/* `_eh_policy`: PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY (winnt.h) bit 0 EnableUserShadowStack,
 * bit 2 SetContextIpValidation, bit 8 CetDynamicApisOutOfProcOnly. 0: nothing validated (eh_set
 * stays NULL) or the setter found; -1 with the reason where registration is impossible */
static int eh_policy(char *why, size_t n) {
	DWORD f = 0;
	HMODULE k;
	FARPROC p = NULL;
	/* ProcessUserShadowStackPolicy is 15 (winnt.h); FALSE before Windows 10 2004: nothing validated */
	if (!GetProcessMitigationPolicy(GetCurrentProcess(), (PROCESS_MITIGATION_POLICY)15, &f, sizeof f)) f = 0;
	if (!(f & 1) || !(f & 4)) return 0;
	if ((k = GetModuleHandleW(L"kernelbase.dll")) != NULL) p = GetProcAddress(k, "SetProcessDynamicEHContinuationTargets");
	if (!p && (k = GetModuleHandleW(L"kernel32.dll")) != NULL) p = GetProcAddress(k, "SetProcessDynamicEHContinuationTargets");
	if ((f & 0x100) || !p) {
		if (why && n)
			snprintf(why, n, "user shadow stacks validate the resume address and this process cannot register it (shadow-stack policy 0x%lx; S0006)",
			         (unsigned long)f);
		return -1;
	}
	eh_set = (EhSet)(void (*)(void))p;
	return 0;
}
#endif

int os_guard_install(char *why, size_t n) {
	int r = 0;
	os_lock(NULL);
	if (!VEH_LOAD()) {
		PVOID h = NULL;
		if (guard_init()) {
			say(why, n, "out of memory (the guard registry)");
			r = -1;
#if defined(_M_X64) || defined(__x86_64__)
		} else if (eh_policy(why, n)) { /* refused at load check 5 with its reason */
			r = -1;
#endif
		} else if (!(h = AddVectoredExceptionHandler(1, handler))) {
			say(why, n, "AddVectoredExceptionHandler failed");
			r = -1;
		}
		VEH_STORE(h);
	}
	os_unlock(NULL);
	return r;
}

/* a vectored handler cannot be removed or displaced by others: never broken once installed. No lock:
 * this runs at every entry and after every host call */
int os_guard_broken(char *why, size_t n) {
	if (VEH_LOAD()) return 0;
	say(why, n, "not installed");
	return 1;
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
#endif
/* a no-op on Windows: a vectored handler cannot be displaced (Decision 12 (9)) */
int waboros_guard_nonchaining(const void *addr, const char *reason) {
	(void)addr, (void)reason;
	return WABOROS_OK;
}
