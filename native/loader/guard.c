/* The guard registry (S0017 "The guard handler", Decision 12 (1); step 8b: moved here from os_posix.c,
 * shared by os_posix.c and os_windows.c, which keep the handler and its installation). S0006's
 * registry in C, after common/guard.py (the oracle): per kind (0 code {lo, hi, map, count}, 1
 * reservation {lo, hi}) a table [capacity, entries...] of 64-bit words, published through one head
 * word; a full table is replaced by a doubled copy and the old one kept (never freed: a handler may
 * still be reading it). Writers hold the process lock; an entry is written with `hi` last (a release
 * store) and removed with `hi` zeroed first, in every copy, before its area is unmapped; the handler
 * reads the head and `hi` with acquire loads, takes no lock and allocates nothing. Atomics: GCC/Clang
 * `__atomic` builtins, MSVC winnt.h's ReadAcquire64/WriteRelease64/MemoryBarrier (plain moves on
 * x64, the barriers ARM64 needs; C11 atomics wait for D58). */
#include <stdlib.h>
#include <string.h>

#include "internal.h"

#ifdef WABOROS_HANDLER
#if defined(__GNUC__) || defined(__clang__)
#define LD_ACQ(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define LD(p) __atomic_load_n((p), __ATOMIC_RELAXED)
#define ST_REL(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define ST(p, v) __atomic_store_n((p), (v), __ATOMIC_RELAXED)
#define FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#elif defined(_MSC_VER)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define LD_ACQ(p) ((uint64_t)ReadAcquire64((const volatile LONG64 *)(p)))
#define LD(p) ((uint64_t)ReadNoFence64((const volatile LONG64 *)(p)))
#define ST_REL(p, v) WriteRelease64((volatile LONG64 *)(p), (LONG64)(v))
#define ST(p, v) WriteNoFence64((volatile LONG64 *)(p), (LONG64)(v))
#define FENCE() MemoryBarrier()
#else
#error "the guard registry needs GCC/Clang atomics or MSVC's winnt.h"
#endif

typedef struct Tbl {
	struct Tbl *older; /* kept: reachable, never freed */
	uint64_t w[];
} Tbl;
static const uint32_t WIDTH[2] = {4, 2};
static Tbl *tables[2];    /* the newest first */
static uint64_t heads[2]; /* what the handler reads: the newest table's `w` as a word */

/* the resume address when pc is a fault point of a registered code area and addr lies in a
 * registered reservation; 0 otherwise (a PC inside our code that is not a fault point is a crash, not
 * a trap). An entry is skipped when its `lo` is 0: a reader racing a removal and a reuse may pair a
 * freed `lo` with a new `hi`; and the scan goes on after a failed search, so such a pairing never
 * hides the real area (4a review). The fault map is read byte by byte (no helper: nothing called from
 * here is instrumented) */
WB_NO_ASAN uint64_t guard_claim(uint64_t pc, uint64_t addr) {
	const uint64_t *t = (const uint64_t *)(uintptr_t)LD_ACQ(&heads[0]);
	uint64_t n, i, to = 0;
	if (!t) return 0;
	for (n = t[0], i = 0; i < n && !to; i++) {
		const uint64_t *e = t + 1 + 4 * i;
		uint64_t hi = LD_ACQ(&e[1]), lo = LD(&e[0]), a = 0, b, off = pc - lo;
		const uint8_t *map = (const uint8_t *)(uintptr_t)LD(&e[2]);
		if (!hi || !lo || pc < lo || pc >= hi) continue;
		b = LD(&e[3]);
		while (a < b) { /* sorted by fault offset (the reader checked it) */
			uint64_t mid = a + (b - a) / 2;
			const uint8_t *m = map + 8 * mid;
			uint64_t f = (uint64_t)m[0] | (uint64_t)m[1] << 8 | (uint64_t)m[2] << 16 | (uint64_t)m[3] << 24;
			if (f == off) {
				to = lo + ((uint64_t)m[4] | (uint64_t)m[5] << 8 | (uint64_t)m[6] << 16 | (uint64_t)m[7] << 24);
				break;
			}
			if (f < off) a = mid + 1;
			else b = mid;
		}
	}
	if (!to) return 0;
	t = (const uint64_t *)(uintptr_t)LD_ACQ(&heads[1]);
	if (!t) return 0;
	for (n = t[0], i = 0; i < n; i++) {
		uint64_t hi = LD_ACQ(&t[2 + 2 * i]), lo = LD(&t[1 + 2 * i]);
		if (hi && lo && addr >= lo && addr < hi) return to;
	}
	return 0;
}

static Tbl *tbl_new(uint32_t kind, uint64_t cap) { /* under the process lock */
	Tbl *t = (Tbl *)calloc(1, sizeof(Tbl) + 8 * (size_t)(1 + WIDTH[kind] * cap));
	if (!t) return NULL;
	t->w[0] = cap;
	if (tables[kind]) memcpy(t->w + 1, tables[kind]->w + 1, 8 * (size_t)(WIDTH[kind] * tables[kind]->w[0]));
	t->older = tables[kind];
	tables[kind] = t;
	ST_REL(&heads[kind], (uint64_t)(uintptr_t)t->w); /* after the copy and the capacity */
	return t;
}

int guard_init(void) {
	return (!tables[0] && !tbl_new(0, 16)) || (!tables[1] && !tbl_new(1, 16)) ? -1 : 0;
}

#ifndef _WIN32
static int os_eh_targets(uint64_t lo, const uint8_t *map, uint64_t count, int add) { /* no CET targets here */
	(void)lo, (void)map, (void)count, (void)add;
	return 0;
}
#endif

/* A code area's CET continuation targets (S0017 step 8c, Windows x64; a no-op elsewhere) are added
 * before its entry and removed after it, as common/guard.py `add_code`/`_forget_code` */
int64_t os_guard_add(uint32_t kind, uint64_t lo, uint64_t hi, const uint8_t *map, uint64_t count) {
	Tbl *t;
	uint64_t i, cap, *e;
	int r;
	os_lock(NULL);
	t = tables[kind];
	cap = t ? t->w[0] : 0;
	for (i = 0; i < cap && t->w[2 + WIDTH[kind] * i]; i++) {} /* the first free entry (hi 0) */
	if (i == cap && !(t = tbl_new(kind, cap ? 2 * cap : 16))) {
		os_unlock(NULL);
		return -1;
	}
	if (kind == 0 && (r = os_eh_targets(lo, map, count, 1)) != 0) { /* rolled back by it; nothing added here */
		os_unlock(NULL);
		return r;
	}
	e = t->w + 1 + WIDTH[kind] * i;
	ST(&e[0], lo);
	if (kind == 0) {
		ST(&e[2], (uint64_t)(uintptr_t)map);
		ST(&e[3], count);
	}
	ST_REL(&e[1], hi); /* last: the entry is live from here */
	os_unlock(NULL);
	return (int64_t)i;
}

void os_guard_remove(uint32_t kind, int64_t slot) {
	Tbl *t;
	uint32_t k;
	uint64_t lo = 0, map = 0, count = 0;
	os_lock(NULL);
	if (kind == 0 && tables[0] && (uint64_t)slot < tables[0]->w[0]) { /* the newest copy holds the entry */
		const uint64_t *e = tables[0]->w + 1 + 4 * (uint64_t)slot;
		lo = e[0], map = e[2], count = e[3];
	}
	for (t = tables[kind]; t; t = t->older) /* every copy: a handler may be reading an older one */
		if ((uint64_t)slot < t->w[0]) {
			uint64_t *e = t->w + 1 + WIDTH[kind] * (uint64_t)slot;
			/* hi first. Its release store orders the stores before it, not the relaxed stores of lo,
			 * map and count after it, which other cores may see in any order. What keeps a reader
			 * safe: it skips an entry whose hi or lo reads 0, and map points into the file's bytes,
			 * which are freed only after the area is unmapped */
			ST_REL(&e[1], 0);
			for (k = 0; k < WIDTH[kind]; k++) ST(&e[k], 0);
		}
	/* a full barrier before the caller unmaps the area (S0017 A11): the zeroed words are visible to
	 * every core before the address can be reused (dmb ish on aarch64; on x86-64 an mfence under
	 * GCC/Clang, a locked operation under MSVC, MemoryBarrier = __faststorefence). It cannot
	 * stop a handler that has already loaded hi; such a handler compares numbers only and reads map
	 * from bytes that are still alive */
	FENCE();
	if (lo) /* before the caller unmaps the area; a failure only leaves stale targets behind */
		(void)os_eh_targets(lo, (const uint8_t *)(uintptr_t)map, count, 0);
	os_unlock(NULL);
}
#else
int guard_init(void) { return -1; }
uint64_t guard_claim(uint64_t pc, uint64_t addr) {
	(void)pc, (void)addr;
	return 0;
}
int64_t os_guard_add(uint32_t kind, uint64_t lo, uint64_t hi, const uint8_t *map, uint64_t count) {
	(void)kind, (void)lo, (void)hi, (void)map, (void)count;
	return -1;
}
void os_guard_remove(uint32_t kind, int64_t slot) { (void)kind, (void)slot; }
#endif
