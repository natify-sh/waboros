/* waboros C reference loader (S0017): the internal C API. Step 1: the reader; step 2: stores,
 * instantiation, calls (Linux); step 3a: linking, the libcalls, references at the API; step 5: GC. Decision 1: a test tool; no stability
 * promise. */
#ifndef WABOROS_H
#define WABOROS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct waboros_engine waboros_engine; /* the trampoline copies, the compiler seam */
typedef struct waboros_module waboros_module; /* a read artifact */
typedef struct waboros_compiler waboros_compiler; /* compiler.h */
typedef struct waboros_store waboros_store;       /* one thread at a time */
typedef struct waboros_instance waboros_instance; /* owned by its store */

enum waboros_code { /* never a trap number: the trap is in `trap` */
	WABOROS_OK, WABOROS_E_NOT_OURS, WABOROS_E_REFUSED, WABOROS_E_NEEDS_COMPILER,
	WABOROS_E_NO_GC_BUILD, WABOROS_E_NO_COLLECTOR, WABOROS_E_LINK, WABOROS_E_TYPE,
	WABOROS_E_ARG, WABOROS_E_THREAD, WABOROS_E_TRAP, WABOROS_E_INTERRUPT, WABOROS_E_EXCEPTION,
	WABOROS_E_HOST, WABOROS_E_LOST, WABOROS_E_RESOURCE, WABOROS_E_INTERNAL,
	WABOROS_E_GUARD /* 17: a call into guard code while the fault handler's chain is broken */
};

typedef struct {
	int32_t code;     /* enum waboros_code */
	char check[4];    /* E_NOT_OURS, E_REFUSED, E_NEEDS_COMPILER: the S0014 step as Python's
	                     ArtifactError.step: "1", "1b", "2" ... "6" */
	char section[24]; /* step 6: the payload's section name */
	uint32_t trap;    /* E_TRAP: the trap code 1-18 */
	uint64_t tag;     /* E_EXCEPTION: the tag identity */
	uint32_t npayload; /* E_EXCEPTION: payload slots, kept in the store until the next call */
	char msg[200];
} waboros_error;

/* The loader's version as "major.minor.patch"; a static string. */
const char *waboros_version(void);

/* `c`: the compiler seam (compiler.h) or NULL: a fat file that fails steps 2-6 then gets
 * WABOROS_E_NEEDS_COMPILER. The engine holds one copy of the trampolines per compiler string. */
int waboros_engine_new(const waboros_compiler *c, waboros_engine **out, waboros_error *e);
void waboros_engine_free(waboros_engine *);

/* S0014 steps 1-6 on the bytes (kept by no one: the module copies what it keeps). A fat file that
 * fails steps 2-6 is compiled by the engine's compiler, and the output is read the same way. */
int waboros_module_load(waboros_engine *, const uint8_t *b, size_t n, waboros_module **out,
                        waboros_error *e);
void waboros_module_free(waboros_module *);

/* The inventory dump (S0017, "The inventory dump"): UTF-8 text, `\n` after each line. Writes it and
 * a NUL when `*n` bytes are enough; sets `*n` to its length (NUL not counted). WABOROS_E_ARG when
 * `buf` is too small (or NULL): `*n` is then the length needed. */
int waboros_module_dump(const waboros_module *, char *buf, size_t *n);

/* ---------------------------------------------------------------- stores, instances, calls (step 2) */
typedef struct {
	uint64_t max_wasm_stack; /* native stack wasm may use; 0: 512 KiB (DEFAULT_BUDGET) */
	uint64_t vstack_bytes;   /* the value stack; 0: 1 MiB (VSTACK_BYTES) */
} waboros_store_config;

enum { WABOROS_EXTERN_FUNC, WABOROS_EXTERN_TABLE, WABOROS_EXTERN_MEMORY, WABOROS_EXTERN_GLOBAL,
       WABOROS_EXTERN_TAG };
typedef struct {
	uint32_t kind;  /* WABOROS_EXTERN_* */
	uint32_t index; /* in the instance's index space of that kind (imports first) */
	waboros_instance *inst;
} waboros_extern;

/* The engine outlives its stores, and a store its instances (freed with it). */
int waboros_store_new(waboros_engine *, const waboros_store_config *, waboros_store **, waboros_error *);
void waboros_store_free(waboros_store *);
/* S0014 step 7: `imports` in the module's import order, each an export of an instance of this store
 * or a host function of it, checked as runtime/link.py (WABOROS_E_LINK). A trap in a segment or the
 * start function: WABOROS_E_TRAP, the instance stays in the store and is not returned. */
int waboros_instantiate(waboros_store *, waboros_module *, const waboros_extern *imports, size_t n,
                        waboros_instance **, waboros_error *);
int waboros_export(waboros_instance *, const char *name, size_t len, waboros_extern *);
/* Arguments in slots[0..n), results over them (an i32 zero-extended, a v128 in two slots);
 * nslots >= max(arguments, results) in slots, else WABOROS_E_ARG. */
int waboros_call(waboros_store *, const waboros_extern *func, uint64_t *slots, size_t nslots, waboros_error *);
int waboros_global_get(waboros_store *, const waboros_extern *, uint64_t *v /* 1 or 2 slots */);
void waboros_store_interrupt(waboros_store *); /* any thread */
/* References at the API (S0017 "C API"): a funcref is its record's address; a host value is the
 * word (h << 2) | 2, one per `host` pointer, made here (0: NULL or no room, 2^30 - 1 per store);
 * waboros_extern_host: the pointer of a live host word, else NULL. */
uint64_t waboros_extern_word(waboros_store *, void *host);
void *waboros_extern_host(waboros_store *, uint64_t word);

/* ---------------------------------------------------------------- host functions (step 3b, D75) */
/* A host function: arguments in slots[0..n), results written over them; returns its status: 0, a
 * trap code (1-10, 12, 16-18) or 13 with a text from waboros_host_message. Any other status becomes
 * 13 ("host function returned status N"); a reference result is checked as a waboros_call argument. */
typedef int32_t (*waboros_host_fn)(void *env, uint64_t *slots);
/* params, then results: 0x7F i32, 0x7E i64, 0x7D f32, 0x7C f64, 0x7B v128, 0x70 funcref, 0x6F
 * externref; an import takes the function only if its type is exactly this (A3) */
typedef struct {
	uint32_t nparams, nresults;
	const uint8_t *types;
} waboros_functype;
/* The loaded module's header flags (S0017 step 6b; a recompiled fat file's are the compiled file's): bit 0 is BOUNDS_GUARD, bits 8-15 guard_log2. */
enum { WABOROS_MODULE_BOUNDS_GUARD = 1 };
uint32_t waboros_module_flags(const waboros_module *);
/* The type of the function export `name` (NUL-terminated; a function, imported or defined): `ft` gets the counts and
 * `ft->types = types`, which receives the params then the results as the bytes above (a v128 is 0x7B,
 * 0x70 funcref, 0x6F externref). WABOROS_E_ARG: no function export of that name, or `cap` < nparams +
 * nresults (the counts are set); WABOROS_E_TYPE: a type that has no such byte (a GC reference). */
int waboros_module_export_func(const waboros_module *, const char *name, waboros_functype *ft, uint8_t *types,
                               size_t cap, waboros_error *e);
/* The module's imports in order: their number, and import `i`'s module name, name (not NUL-ended, pointing into
 * the module, valid while it lives) and kind (WABOROS_EXTERN_*). WABOROS_E_ARG: `i` out of range. */
size_t waboros_module_import_count(const waboros_module *);
int waboros_module_import(const waboros_module *, size_t i, const char **module, size_t *module_len, const char **name,
                          size_t *name_len, uint32_t *kind, waboros_error *e);
/* a host-made extern: `inst` NULL, `index` the store's host function number (A4) */
int waboros_host_func(waboros_store *, waboros_host_fn, void *env, const waboros_functype *, waboros_extern *,
                      waboros_error *);
void waboros_host_message(waboros_store *, const char *msg); /* in a host function: its 13's text */
/* host-side operations under the one-thread rule (WABOROS_E_THREAD); `old`: ~0 (i32: 0xFFFFFFFF)
 * when the grow fails, as memory.grow and table.grow do */
int waboros_memory_grow(waboros_store *, const waboros_extern *, uint64_t delta, uint64_t *old, waboros_error *);
int waboros_table_grow(waboros_store *, const waboros_extern *, uint64_t delta, uint64_t init, uint64_t *old,
                       waboros_error *);
int waboros_memory_data(waboros_store *, const waboros_extern *, uint8_t **base, uint64_t *size);

/* ---------------------------------------------------------------- GC references and exceptions (step 5) */
/* A struct, an array or an exception reaching the host (results, globals, a host import's
 * arguments, an exception's payload), and an i31 seen as an externref, is a handle n << 2 (n from 1):
 * one per object, kept until released (S0017 Decision 11); its slot is then reused, lowest first. */
enum { WABOROS_REF_STRUCT, WABOROS_REF_ARRAY, WABOROS_REF_I31, WABOROS_REF_EXN };
uint64_t waboros_rooted(waboros_store *, uint64_t handle);        /* its object's current word; 0: none */
int waboros_ref_kind(waboros_store *, uint64_t handle);           /* WABOROS_REF_*; -1: none */
void waboros_ref_release(waboros_store *, uint64_t handle);       /* an unknown handle: no effect */
/* Path 2 of the GC collector (C4): a collector .wbo for this engine's architecture, loaded at once and
 * checked: its module_sha256 is collector.wasm's, its exports and import are the collector's, and it
 * uses neither the GC heap nor a subtype site, else WABOROS_E_REFUSED. A module with the heap then needs
 * no compiler. Supply it before any store needs a collector: after that, WABOROS_E_ARG (the collector
 * is never replaced while stores use it). WABOROS_E_NO_GC_BUILD without GC. */
int waboros_engine_set_collector(waboros_engine *, const uint8_t *wbo, size_t n, waboros_error *e);
/* After WABOROS_E_EXCEPTION (`tag`, `npayload` in the error): the payload's slots, kept until the
 * next waboros_call; WABOROS_E_ARG with none kept or n < npayload (C2). */
int waboros_exception_payload(waboros_store *, uint64_t *slots, size_t n);

/* ---------------------------------------------------------------- the guard handler (step 4a) */
/* Process-wide: the image holding `addr` never chains, so its handler above ours breaks the chain
 * (the shim declares the Python interpreter's). `reason` (kept, not copied; NULL: the loader's own
 * text with the image's path) is what a broken chain then reports. WABOROS_E_ARG: no image;
 * WABOROS_E_RESOURCE: full. */
int waboros_guard_nonchaining(const void *addr, const char *reason);

#ifdef __cplusplus
}
#endif

#endif
