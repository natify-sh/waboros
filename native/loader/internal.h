/* What the loader's files share (S0017): the engine, the read module, the platform layer (os_*.c)
 * and the runtime's `entry` (entry.c). Not part of the API. */
#ifndef WABOROS_INTERNAL_H
#define WABOROS_INTERNAL_H

#include "compiler.h"
#include "waboros.h"

/* ---------------------------------------------------------------- the platform layer (os_posix.c, os_windows.c) */
typedef struct os_mutex os_mutex;
os_mutex *os_lock_new(void); /* NULL: out of memory */
void os_lock_free(os_mutex *);
void os_lock(os_mutex *);    /* NULL: the process lock */
void os_unlock(os_mutex *);
uint64_t os_page(void);
/* code: mapped read-write, `n` bytes copied, then read-execute (W^X); NULL on failure */
uint8_t *os_exec_map(const uint8_t *code, uint64_t n, uint64_t *mapped);
int os_exec_seal(uint8_t *p, uint64_t size, uint64_t n); /* read-write -> read-execute, then the I-cache flush */
void os_unmap(void *p, uint64_t n);
void *os_reserve(uint64_t n);                 /* no access; NULL on failure */
int os_commit(void *p, uint64_t n);           /* read-write; 0 on success */
uint64_t os_thread_id(void);
int os_stack_bounds(uint64_t *lo, uint64_t *hi); /* 0: unknown */
/* the guard handler (S0017 "The guard handler"; Linux glibc x86-64 and aarch64 and macOS x86-64 and arm64
 * (step 7b) in os_posix.c, Windows x64 and ARM64 in os_windows.c (step 8b), elsewhere these refuse): install
 * once per process, 0 on success; broken: 0 intact, else the reason in `why`. The registry (guard.c, shared): add: kind 0 a
 * code area {lo, hi, fault map of `count` u32 pairs}, kind 1 a reservation {lo, hi}; the slot, or -1
 * (out of memory) or -2 (Windows x64: the resume addresses refused as CET continuation targets, step
 * 8c); remove before the area is unmapped */
#if defined(WABOROS_GUARD) && ((defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)) && defined(__GLIBC__)) || \
                               (defined(__APPLE__) && (defined(__x86_64__) || defined(__aarch64__))) || \
                               (defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__) || defined(_M_ARM64) || defined(__aarch64__))))
#define WABOROS_HANDLER 1 /* this build has the handler for this host */
#endif
/* the handler and what it calls: never ASan-instrumented (on Windows ASan's own vectored handler,
 * behind ours, commits shadow memory on demand) */
#if defined(_MSC_VER) && !defined(__clang__)
#if defined(__SANITIZE_ADDRESS__)
#define WB_NO_ASAN __declspec(no_sanitize_address)
#else
#define WB_NO_ASAN
#endif
#else
#define WB_NO_ASAN __attribute__((no_sanitize_address))
#endif
int os_guard_install(char *why, size_t n);
int os_guard_broken(char *why, size_t n);
int64_t os_guard_add(uint32_t kind, uint64_t lo, uint64_t hi, const uint8_t *map, uint64_t count);
void os_guard_remove(uint32_t kind, int64_t slot);
int guard_init(void);                             /* the registry's tables, under the process lock; -1: out of memory */
uint64_t guard_claim(uint64_t pc, uint64_t addr); /* the resume address when ours, else 0 (no lock, no allocation) */
#if defined(WABOROS_HANDLER) && defined(_WIN32)
/* os_windows.c (step 8c): add (1) or remove (0) a code area's resume addresses as EH continuation
 * targets where user shadow stacks validate them, under the process lock; 0, -1 out of memory, -2
 * refused (an add is rolled back) */
int os_eh_targets(uint64_t lo, const uint8_t *map, uint64_t count, int add);
#endif

/* ---------------------------------------------------------------- the runtime's entry (entry.c) */
typedef struct {
	uintptr_t entry, sp_stub;
	uintptr_t entry_ret;  /* the return point of entry's call: the walk's entry point */
	uint64_t entry_saved; /* the saved block {sp, pc, frame of the exit record, frame}, from sp at that call */
} waboros_runtime;
const waboros_runtime *waboros_runtime_get(void); /* NULL: none for this host (or no memory) */
int32_t waboros_enter(uintptr_t entry, uint64_t *ctx, uint64_t *frame, uintptr_t c_entry);
/* The host's convention at the boundary: `entry` is called in it and `dispatch` is called in it by a
 * file's bridge. The Win64 test build (S0017 "CMake", A6; tests only) runs Win64 on Linux x86-64. */
#if defined(WABOROS_TEST_WIN64)
#if !defined(__x86_64__) || defined(_WIN32) || !defined(__GNUC__)
#error "WABOROS_TEST_WIN64 is the Linux x86-64 test build (GCC or Clang)"
#endif
#define WABOROS_HOSTCALL __attribute__((ms_abi))
#else
#define WABOROS_HOSTCALL
#endif

/* ---------------------------------------------------------------- the reader's results (read.c) */
typedef struct {
	uint8_t k, nullable, mut;
	int32_t heap;
} VT;
typedef struct { /* a type: kind 0 func (v params, w results), 1 struct (v fields), 2 array (v[0]) */
	uint8_t kind, final;
	int32_t super;
	uint32_t gs, ge, np, nr, depth;
	VT *v, *w;
} Ty;
typedef struct Blk {
	struct Blk *next;
	uint64_t align;
} Blk;
typedef struct { /* the copy of a compiler string's running-convention blob (S0014 "One copy per store") */
	char *str;
	size_t n;
	uint32_t size, rel[3];
	uint16_t ret_at, up;
	uint8_t *blob;  /* the bytes, for the compare with later files */
	uint8_t *exec;  /* the executable copy (W^X), mapped at adoption */
	uint64_t exec_n;
} Copy;
struct waboros_engine {
	waboros_compiler comp;
	int has_comp;
	uint16_t machine; /* the loader's own */
	Copy **copies;    /* pointers: an instance keeps its copy */
	size_t ncopies;
	os_mutex *lock;    /* copies, type and tag ids, the store claim, module code */
	uint8_t (*keys)[32]; /* canonical function type keys: id = index + 1 */
	uint64_t *supers;    /* per id: its declared supertype's id, 0 for none (func_subtype) */
	size_t nkeys, capkeys;
	uint64_t next_tag;
	waboros_module *collector; /* collector.wasm compiled through the seam (path 1) or supplied (5c) */
	uint8_t walk_check, gc_stress, gc_poison; /* WABOROS_JIT_WALK_CHECK, _GC_STRESS, _GC_POISON */
	uint8_t collector_used; /* a store has taken the collector: it is never replaced (R1) */
};
typedef struct {
	uint8_t mode, items; /* mode 0 active, 1 passive, 2 declarative; items 0 indices, 1 exprs */
	uint32_t table, n;
	VT type;                   /* the segment's element type (roots, 5b) */
	uint64_t off_at, items_at; /* file offsets: the offset expression, the first item */
} Elem;
typedef struct {
	uint8_t mode;
	uint32_t mem, len;
	uint64_t off_at, at;
} Data;
typedef struct {
	uint64_t min, max; /* max ~0 when none: has_max tells a declared 2^64 - 1 apart */
	uint8_t a64, has_max;
} Lim;
struct waboros_module {
	char *dump;
	size_t dump_n;
	/* kept for instantiation: the file's bytes (a copy) and what the reader found */
	waboros_engine *eng;
	uint8_t *b;
	Blk *pool; /* the reader's arrays */
	Copy *copy;
	uint64_t text_at, code_n, funcs_at, exports_at, recs_at, sigs_at, keys_at, thunks_at;
	Ty *ty;
	uint32_t nty, nfuncs, nfimp, ntables, ntimp, nmems, nmimp, nglobals, ngimp, ntags;
	uint32_t *ftidx, *tagty; /* imports first */
	uint8_t *ikind;          /* per import: WABOROS_EXTERN_* */
	uint64_t *iat;           /* per import: the file offset of its module name (u32 length, bytes, then the same for the name) */
	VT *ttype, *gtype;
	Lim *tlim, *mlim;
	uint64_t *tinit_at, *ginit_at; /* 0: none */
	uint32_t nimports, nexports, nrecs, nsigs, nelems, ndatas, start, data_start;
	Elem *elems;
	Data *datas;
	uint8_t heap;
	uint32_t flags;             /* the header's: bit 0 BOUNDS_GUARD */
	uint8_t subtype;            /* .waboros.context: the code calls IS_SUBTYPE */
	uint32_t nrtts, nthrown;    /* .waboros.context: RTT types, thrown tags (u32 lists at rtts_at, thrown_at) */
	uint64_t rtts_at, thrown_at, smaps_at, smaps_n; /* file offsets; the stack-map payload (the walk, 5b) */
	uint64_t traps_at, ntraps; /* the fault map: ntraps u32 pairs at b + traps_at */
	uint64_t *smap_at;          /* the walk: map k (from 1) of the stack-map pool at b + smap_at[k - 1] */
	/* the code, mapped at the first instantiation; freed with the last user */
	uint8_t *code;
	uint64_t code_mapped;
	int64_t gslot; /* the code area's guard registry slot + 1; 0: none */
	uint32_t users; /* the handle and each instance */
};
uint64_t waboros_ld64(const uint8_t *p);
uint32_t waboros_ld32(const uint8_t *p);
void waboros_cpy(char *dst, size_t cap, const char *s);
void waboros_module_unref(waboros_module *m); /* under the engine lock */
int waboros_heap_sub(const Ty *ta, const uint8_t *ka, int32_t a, const Ty *tb, const uint8_t *kb, int32_t b);

/* ---------------------------------------------------------------- stores and instances (instance.c, gc.c) */
/* A memory or a table is shared by the instances that import it: a grow rewrites the words of
 * every context bound to it (`Memory.users`, `Table.users`). Its defining instance owns it. */
typedef struct {
	waboros_instance *in;
	uint32_t word;
} User;
typedef struct {
	User *u;
	size_t n, cap;
} Users;
typedef struct {
	uint8_t *base;
	uint64_t res, pages, max, declared; /* declared: the type's maximum (import checks), if has_max */
	uint8_t a64, has_max;
	int64_t gslot; /* the reservation's guard registry slot + 1; 0: none */
	Users users;
} Mem;
typedef struct {
	uint64_t *buf;
	uint64_t size, cap, max, declared, mask;
	uint8_t has_max;
	uint8_t refs; /* any-, extern- or exn-hierarchy elements: roots of a collection (5b) */
	Users users;
} Tab;
typedef struct { /* a function import's origin: a defined function of another instance, or (in
                   NULL) host function f of the store */
	waboros_instance *in;
	uint32_t f;
} Fn;
typedef struct { /* a host function (waboros_host_func): its type as value types, params first */
	waboros_host_fn fn;
	void *env;
	uint32_t np, nr;
	VT *v;
} Host;

struct waboros_store {
	waboros_engine *eng;
	os_mutex *lock;  /* the instance array against waboros_store_interrupt; clearing the words */
	uint64_t max_wasm_stack;
	uint8_t *vstack; /* the value stack (committed) */
	uint64_t vbytes, vtop, vsp, nlimit;
	uint32_t active, depth;
	uint64_t owner; /* under the engine lock */
	int has_owner, entered;
	uint64_t exit[3], exn; /* the exit record {sp, pc, frame}; the pending-exception word */
	int bounds_read, bounds_ok;
	int guard; /* guard-mode code in the store: the chain is checked at every entry (`StoreState.guard`) */
	uint64_t stack_lo, stack_hi;
	waboros_instance **inst;
	size_t ninst, capinst;
	void **hosts; /* host values: word (h << 2) | 2 is hosts[h - 1] (`_host_word`); NULL: freed */
	uint32_t *xmap; /* host pointer -> its number (open addressing, as the handles'); xcap a power of two */
	size_t xcap;
	size_t *xfree;  /* the freed numbers - 1, a min-heap of nxfree: the lowest reused first */
	size_t nxfree;
	size_t nhosts, caphosts;
	Host *hfn; /* host functions: extern {FUNC, i, NULL} is hfn[i] */
	size_t nhfn, caphfn;
	char msg[200]; /* the text of the last status 13 */
	/* GC (gc.c, S0017 step 5): the heap, made with the first instance that needs it; the collector
	 * instance, never in `inst`; the handle table (handle n is hw[n - 1], hk its WABOROS_REF_*,
	 * hw 0: free, reused lowest first); the payload of the last failing entry's exception */
	struct Heap *heap;
	waboros_instance *coll;
	uint64_t *hw;
	uint8_t *hk;
	size_t nh, caph;
	uint32_t *hmap; /* word -> handle (open addressing, gc.c); hcap a power of two */
	size_t hcap;
	size_t *hfree;  /* the free slots, a min-heap of nfree */
	size_t nfree;
	uint64_t *pay;
	size_t npay, cappay;
	int has_pay;
	int gc_lost;       /* a collection did not complete: every call refused (D61) */
	uint64_t *wvsp;    /* check mode: the frames of the nested entries, outermost first (`walk_vsp`) */
	size_t nwvsp, capwvsp;
	uint64_t collections, roots_calls, roots_words, roots_last; /* counts (waboros_debug) */
};

struct waboros_instance {
	waboros_store *store;
	waboros_module *mod;
	Mem **mems; /* imports first; owned from nmimp on */
	Tab **tabs;
	uint64_t **gaddr;
	Fn *fimp;
	uint64_t **items, *nitems; /* each element segment's items (`self.elems`); dropped: 0 */
	uint8_t *ddrop;            /* a data segment dropped (`self.datas[i] = b""`) */
	uint32_t w_tab, w_glob, w_imp, w_lib, w_sig, w_rec, w_tag, w_svc, w_rtt, w_sub, nwords; /* w_svc: 0 without the heap */
	uint64_t ctx[]; /* the context, last: dispatch finds its instance by offsetof */
};

typedef struct {
	uint64_t lo, hi;
} V;
#define WB_MSG(s, t) waboros_cpy((s)->msg, sizeof (s)->msg, (t))
/* instance.c, shared with gc.c */
void waboros_mem_words(Mem *me);
int waboros_users_add(Users *u, waboros_instance *in, uint32_t word);
uint64_t waboros_type_id(waboros_module *m, uint32_t ti); /* 0: out of memory */
int waboros_mod_export(const waboros_module *m, const char *name, size_t len, uint32_t *kind, uint32_t *idx);
int waboros_top(const waboros_module *m, int32_t heap); /* the hierarchy: H_FUNC, H_EXTERN, H_EXN or H_ANY */
/* a min-heap of slot indices (`heapq`): the handles' and the host values' free slots */
void waboros_minheap_push(size_t *h, size_t *n, size_t v);
size_t waboros_minheap_pop(size_t *h, size_t *n);
void waboros_host_release(waboros_store *s, size_t k); /* host value k + 1 freed (a collection, D61) */
/* the collector's calls: a nested entry (gc.c) */
int waboros_call_inst(waboros_store *s, waboros_instance *in, uint32_t f, uint64_t *slots, size_t nslots, waboros_error *e);
int waboros_inst_make(waboros_store *s, waboros_module *m, const waboros_extern *im, int hidden,
                      waboros_instance **out, waboros_error *e);
uint32_t waboros_func_offset(const waboros_module *m, uint32_t f);
enum { H_NOEXN = -12, H_NOFUNC = -13, H_NOEXTERN = -14, H_NONE = -15, H_FUNC = -16, H_EXTERN = -17, H_ANY = -18,
       H_EQ = -19, H_I31 = -20, H_STRUCT = -21, H_ARRAY = -22, H_EXN = -23 };

/* ---------------------------------------------------------------- the GC heap (gc.c, S0017 step 5) */
typedef struct {
	uint8_t exn, key[32];
	uint32_t off;
} GcRec;
typedef struct Heap {
	Mem *mem;                     /* the hidden i32 memory (4 GiB + 32 MiB reserved, never moves) */
	uint64_t types, cap, lo, end; /* the type area's next byte; both halves; the active space [lo, end) */
	uint64_t low;                 /* the low region's committed end (header and type area) */
	int tid_map;                  /* [TID_MAP, OBJ) committed */
	GcRec *recs;                  /* type-info records by (exn, canonical key) */
	size_t nrecs, caprecs;
	uint32_t *rmap;               /* (exn, key) -> record index + 1 (open addressing, gc.c) */
	size_t rcap;
	uint32_t *objs;               /* the object records' offsets, rising (written in that order) */
	size_t nobjs, capobjs;
} Heap;
extern const uint8_t waboros_collector_wasm[]; /* collector_wasm.c */
extern const size_t waboros_collector_wasm_n;
extern const uint8_t waboros_collector_wbo[]; /* WABOROS_COLLECTOR_WBO: generated by CMake */
extern const size_t waboros_collector_wbo_n;
int gc_heap_new(waboros_store *s, waboros_error *e);
void gc_heap_free(waboros_store *s);
/* JitInstance.__init__'s GC part: RTT words, exception records, function-type records, IS_SUBTYPE */
int gc_instance(waboros_instance *in, waboros_error *e);
/* constant-expression allocations (never collect): struct.new(_default), array.new(_default, _fixed);
 * `a` the operands (n of them), the object in `out`; a status: 0, a trap (e->trap) or an error */
int gc_cexpr(waboros_instance *in, uint32_t op, uint32_t ti, const V *a, uint32_t n, uint64_t *out, waboros_error *e);
int32_t gc_service(waboros_instance *in, uint32_t j, uint64_t *a); /* the GC group's service j */
int gc_uncaught(waboros_store *s, waboros_error *e);                 /* status 14 at an entry */
/* check mode (`walk.check`), at a host call or libcall with the given slots: 0, else 13's text in msg */
int gc_walk_check(waboros_store *s, uint64_t slots);
#define GC_LOST "GC heap lost: a collection did not complete"
/* tests only (S0017 C1): not API, exported from the shared library */
typedef struct {
	uint8_t *heap; /* the GC heap's base; NULL: no heap */
	uint64_t cap, lo, end, cursor, limit;
	uint64_t committed; /* the low region's committed end only (header, type area), as Python's res.committed */
	uint64_t collections, roots_calls, roots_words; /* counts since the store was made */
	uint64_t roots_last;                            /* the words of the last `roots` call */
	uint64_t exit_record, vstack;                   /* addresses: {sp, pc, frame}; the value stack's base */
	uint64_t entry_ret, entry_saved;                /* the runtime entry's return point; its saved block from sp */
	uint64_t code;                                  /* the instance's module code (0 when `inst` is NULL) */
	uint64_t host_bridge; /* the instance's context word 8, HOST_BRIDGE: its compiler string's copy (D71; 0 when `inst` is NULL) */
	int lost;
} waboros_debug;
int waboros_debug_get(waboros_store *, const waboros_instance *inst, waboros_debug *);
/* a word -> its API form (0, a handle, or as it is); -1 not a reference of the store, -2 no memory */
int gc_to_api(waboros_store *s, int hier, uint64_t w, uint64_t *v);
/* handle `v` for heap type `heap` of `m` (hierarchy any, extern or exn) -> its word: 1; 0: no match;
 * -1: the type's record could not be written (out of memory, the type area exhausted) */
int gc_from_handle(waboros_store *s, const waboros_module *m, int32_t heap, uint64_t v, uint64_t *w);

/* ---------------------------------------------------------------- the context (ARTIFACT.md part 3) */
enum { W_TRAP_CODE = 1, W_INTERRUPT = 2, W_VSTACK_LIMIT = 5, W_NSTACK_LIMIT = 6, W_HOST_ERROR = 7,
       W_HOST_BRIDGE = 8, W_TAIL_SWITCH = 9, W_EXCEPTION = 10, W_EXIT_RECORD = 14, W_FIRST_VAR = 16,
       LIBCALLS = 6, LIBCALL_WORDS = 10, RECORD = 3, GC_SERVICES = 8 };

#endif
