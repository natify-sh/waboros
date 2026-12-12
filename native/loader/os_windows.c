/* The platform layer on Windows x64 and ARM64 (S0017 Decision 12, step 8a): memory with W^X,
 * reservations, locks, the thread id and the stack bounds, after execmem.py's Windows branch and
 * instance.py `_stack_bounds` (the oracle); the vectored fault handler (step 8b, WABOROS_GUARD), whose
 * registry is guard.c's. Built without WABOROS_GUARD, guard files are refused at step 5 and explicit
 * files run, as os_posix.c without it. */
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

int os_guard_install(char *why, size_t n) {
	int r = 0;
	os_lock(NULL);
	if (!VEH_LOAD()) {
		PVOID h = NULL;
		if (guard_init()) {
			say(why, n, "out of memory (the guard registry)");
			r = -1;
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
