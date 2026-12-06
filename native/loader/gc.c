/* The GC heap of a store (S0017 step 5, after targets/jit/common/heap.py, gc.py's layouts and
 * instance.py's GC services, `_uncaught` and handles): an i32 memory bound into every instance that
 * needs it, after its declared memories; type-info records, the tid map and the objects in regions
 * committed apart (D69); the seven services behind `dispatch`; exceptions in the heap (D63); the
 * handle table that gives the host one handle per object. Offsets are ARTIFACT.md part 3's and
 * collector.wat's. Step 5a: the heap only grows (no collection until 5b). */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

#define PAGE ((uint64_t)1 << 16)
#define S0 ((uint64_t)1 << 20)    /* the first semispace size (D61) */
#define HALVES (2 * PAGE)         /* the object space is a multiple of this */
#define RESERVATION (((uint64_t)1 << 32) + ((uint64_t)1 << 25))
#define CURSOR 8
#define LIMIT 12
#define TYPES ((uint64_t)64 << 10)
#define TID_MAP ((uint64_t)60 << 20)
#define OBJ ((uint64_t)64 << 20)
#define TIDS ((uint64_t)1 << 20)
#define CAP_MAX (((uint64_t)1 << 32) - OBJ - ((uint64_t)128 << 10))
#define ARRAY_LEN 8
#define ARRAY_DATA 16
#define KIND_STRUCT 1
#define KIND_ARRAY 2
#define KIND_FUNC 3
#define S_HOST 13
#define NOMEM "GC heap out of memory"
#define EXHAUSTED "GC type area exhausted"

static int fail(waboros_error *e, int code, const char *msg) {
	e->code = code;
	waboros_cpy(e->msg, sizeof e->msg, msg);
	return code;
}
static uint32_t rd32(const Heap *h, uint64_t off) {
	uint32_t v;
	memcpy(&v, h->mem->base + off, 4);
	return v;
}
static void wr32(Heap *h, uint64_t off, uint32_t v) { memcpy(h->mem->base + off, &v, 4); }
/* the low n (<= 16) bytes of v at `at`, little-endian */
static void put(Heap *h, uint64_t at, uint32_t n, V v) {
	uint8_t b[16];
	uint32_t i;
	for (i = 0; i < 16; i++) b[i] = (uint8_t)((i < 8 ? v.lo >> 8 * i : v.hi >> 8 * (i - 8)) & 0xFF);
	memcpy(h->mem->base + at, b, n);
}
static V get(const Heap *h, uint64_t at, uint32_t n) {
	uint8_t b[16];
	uint32_t i;
	V v = {0, 0};
	memset(b, 0, sizeof b);
	memcpy(b, h->mem->base + at, n);
	for (i = 0; i < 16; i++) {
		if (i < 8) v.lo |= (uint64_t)b[i] << 8 * i;
		else v.hi |= (uint64_t)b[i] << 8 * (i - 8);
	}
	return v;
}

/* ---------------------------------------------------------------- types (gc.py) */
static int root(const waboros_module *m, VT t) { /* validate._root */
	int h;
	if (t.k != 0) return 0;
	h = waboros_top(m, t.heap);
	return h == H_ANY || h == H_EXTERN || h == H_EXN;
}
static uint32_t storage(const waboros_module *m, VT t) { /* gc.storage_size */
	switch (t.k) {
	case 0x78: return 1;
	case 0x77: return 2;
	case 0x7F: case 0x7D: return 4;
	case 0x7E: case 0x7C: return 8;
	case 0x7B: return 16;
	default: return root(m, t) ? 4 : 8;
	}
}
static uint64_t limit_of(VT t) { /* gc.limit: Wasmtime's bound by element size, every reference 4 */
	switch (t.k) {
	case 0x78: return 4294967251u;
	case 0x77: return 2147483625u;
	case 0x7E: case 0x7C: return 536870905u;
	case 0x7B: return 268435452u;
	default: return 1073741812u;
	}
}
/* gc.struct_layout (exn: gc.exn_layout, the u64 tag identity at 8 first): the fields' offsets in
 * `offs` and the size, a multiple of 8 and at least 8 */
static uint64_t layout(const waboros_module *m, const VT *f, uint32_t n, int exn, uint32_t *offs) {
	uint64_t at = exn ? 16 : 8;
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint32_t z = storage(m, f[i]);
		at = (at + z - 1) / z * z;
		offs[i] = (uint32_t)at;
		at += z;
	}
	return (at + 7) / 8 * 8;
}

/* ---------------------------------------------------------------- open-addressing maps */
/* Two maps of u32 slots (an index + 1, 0 empty), linear probing, a power-of-two capacity at most half
 * full: the records by (exn, canonical key), `heap.records`; the handles by word, `gcrefs` (C2,
 * S0017 "C API"), which also deletes (backward shift, no tombstones) and is rebuilt from the
 * handle table when the words move (`handles_rehash`, a collection in 5b). */
#define MIX 0x9E3779B97F4A7C15u
static size_t rslot(const uint8_t *key, int exn, size_t cap) {
	uint64_t x = 0;
	int i;
	for (i = 0; i < 8; i++) x |= (uint64_t)key[i] << 8 * i;
	return (size_t)(((x ^ (uint64_t)exn) * MIX) >> 32) & (cap - 1);
}
static size_t rfind(const Heap *h, const uint8_t *key, int exn) { /* its slot, or the empty one */
	size_t i = rslot(key, exn, h->rcap);
	while (h->rmap[i] && (h->recs[h->rmap[i] - 1].exn != exn || memcmp(h->recs[h->rmap[i] - 1].key, key, 32)))
		i = (i + 1) & (h->rcap - 1);
	return i;
}
static int rgrow(Heap *h) { /* room for one more record: at most half full */
	size_t cap = h->rcap ? 2 * h->rcap : 64, r;
	uint32_t *q;
	if (2 * (h->nrecs + 1) <= h->rcap) return 0;
	if (!(q = (uint32_t *)calloc(cap, 4))) return -1;
	free(h->rmap);
	h->rmap = q;
	h->rcap = cap;
	for (r = 0; r < h->nrecs; r++) h->rmap[rfind(h, h->recs[r].key, h->recs[r].exn)] = (uint32_t)(r + 1);
	return 0;
}

/* ---------------------------------------------------------------- the heap (heap.py) */
/* commit [at, end) (end rounded up to 64 KiB; at 0: the low region from 0) and publish the highest
 * committed end to every context, after the commit; it never shrinks */
static int commit(Heap *h, uint64_t at, uint64_t end) {
	end = (end + PAGE - 1) / PAGE * PAGE;
	if (end > at && os_commit(h->mem->base + at, end - at)) return -1;
	if (end > h->mem->pages * PAGE) {
		h->mem->pages = end / PAGE;
		waboros_mem_words(h->mem);
	}
	return 0;
}

int gc_heap_new(waboros_store *s, waboros_error *e) {
	Heap *h = (Heap *)calloc(1, sizeof *h);
	Mem *me = (Mem *)calloc(1, sizeof *me);
	if (!h || !me || !(me->base = (uint8_t *)os_reserve(RESERVATION)) || os_commit(me->base, PAGE)) {
		if (me && me->base) os_unmap(me->base, RESERVATION);
		free(me);
		free(h);
		return fail(e, WABOROS_E_RESOURCE, "out of memory (the GC heap)");
	}
	me->res = RESERVATION;
	me->pages = 1; /* the header page: null, the cursor and the limit */
	h->mem = me;
	h->types = TYPES;
	h->lo = h->end = OBJ;
	wr32(h, CURSOR, (uint32_t)OBJ); /* empty: the first allocation commits the first chunk */
	wr32(h, LIMIT, (uint32_t)OBJ);
	s->heap = h;
	return WABOROS_OK;
}

void gc_heap_free(waboros_store *s) {
	Heap *h = s->heap;
	if (!h) return;
	if (h->mem->gslot) os_guard_remove(1, h->mem->gslot - 1); /* before the unmap */
	os_unmap(h->mem->base, h->mem->res);
	free(h->mem->users.u);
	free(h->mem);
	free(h->recs);
	free(h->rmap);
	free(h->objs);
	free(h);
	s->heap = NULL;
}

/* heap.rtt: the offset of the type-info record of type ti of m, written on first use, its supertype
 * first; with exn, the exception record of tag type ti (kind 1, final, depth 0, exn_layout). -1:
 * the type area is exhausted or no memory, the text in msg (a MemoryError in Python). */
static int64_t rtt(waboros_store *s, waboros_module *m, uint32_t ti, int exn, const char **msg) {
	Heap *h = s->heap;
	const uint8_t *key = m->b + m->keys_at + 32 * (uint64_t)ti;
	const Ty *t = &m->ty[ti];
	int64_t sup = -1;
	uint32_t kind, final, size = 0, nrefs = 0, depth = 0, tid = 0, i, nw, *w, *offs;
	uint64_t off, n;
	size_t r;
	if (h->rcap && (r = h->rmap[rfind(h, key, exn)]) != 0) return h->recs[r - 1].off;
	*msg = "out of memory";
	if (!exn && t->super >= 0 && (sup = rtt(s, m, (uint32_t)t->super, 0, msg)) < 0) return -1;
	final = exn ? 1u : t->final;
	offs = (uint32_t *)calloc((size_t)t->np + 1, 4);
	if (!offs) return -1;
	if (exn || t->kind == 1) {
		kind = KIND_STRUCT;
		size = (uint32_t)layout(m, t->v, t->np, exn, offs);
		for (i = 0; i < t->np; i++)
			if (root(m, t->v[i])) offs[nrefs++] = offs[i];
	} else if (t->kind == 2) {
		kind = KIND_ARRAY;
		size = storage(m, t->v[0]);
		nrefs = (uint32_t)root(m, t->v[0]);
	} else {
		kind = KIND_FUNC;
		uint64_t id = waboros_type_id(m, ti);
		if (!id) {
			free(offs);
			return -1;
		}
		*msg = EXHAUSTED;
		if (id >= TIDS) {
			free(offs);
			return -1;
		}
		tid = (uint32_t)id;
	}
	if (sup >= 0) depth = rd32(h, (uint64_t)sup + 4) + 1;
	nw = 4 + depth + 1 + (kind == KIND_STRUCT ? nrefs : 0);
	*msg = "out of memory";
	if (!(w = (uint32_t *)calloc(nw, 4))) {
		free(offs);
		return -1;
	}
	w[0] = kind | final << 8;
	w[1] = depth;
	w[2] = size;
	w[3] = nrefs;
	for (i = 0; i < depth; i++) w[4 + i] = rd32(h, (uint64_t)sup + 16 + 4 * (uint64_t)i);
	off = h->types;
	w[4 + depth] = (uint32_t)off; /* the display's last entry: its own */
	for (i = 0; kind == KIND_STRUCT && i < nrefs; i++) w[5 + depth + i] = offs[i];
	free(offs);
	n = (4 * (uint64_t)nw + 7) / 8 * 8;
	*msg = EXHAUSTED;
	if (off + n > TID_MAP) {
		free(w);
		return -1;
	}
	*msg = "out of memory";
	if (h->nrecs == h->caprecs) { /* room in the tables first: nothing half-written */
		size_t c = h->caprecs ? 2 * h->caprecs : 32;
		GcRec *q = (GcRec *)realloc(h->recs, c * sizeof *q);
		if (!q) {
			free(w);
			return -1;
		}
		h->recs = q;
		h->caprecs = c;
	}
	if (rgrow(h)) {
		free(w);
		return -1;
	}
	if (!tid && h->nobjs == h->capobjs) {
		size_t c = h->capobjs ? 2 * h->capobjs : 32;
		uint32_t *q = (uint32_t *)realloc(h->objs, c * 4);
		if (!q) {
			free(w);
			return -1;
		}
		h->objs = q;
		h->capobjs = c;
	}
	/* the record's own page first (LESSONS 137); the whole tid map with the first function type */
	if (commit(h, 0, off + n) || (tid && !h->tid_map && commit(h, TID_MAP, OBJ))) {
		free(w);
		return -1;
	}
	if (tid) h->tid_map = 1;
	memcpy(h->mem->base + off, w, 4 * (size_t)nw);
	free(w);
	h->types += n;
	h->recs[h->nrecs].exn = (uint8_t)exn;
	memcpy(h->recs[h->nrecs].key, key, 32);
	h->recs[h->nrecs].off = (uint32_t)off;
	h->rmap[rfind(h, key, exn)] = (uint32_t)++h->nrecs;
	if (tid) wr32(h, TID_MAP + 4 * (uint64_t)tid, (uint32_t)off);
	else h->objs[h->nobjs++] = (uint32_t)off;
	return (int64_t)off;
}

/* heap._grow: move the boundary up so r bytes fit past the cursor in the lower half; objects stay */
static int grow(Heap *h, uint64_t r) {
	uint64_t cur = rd32(h, CURSOR), cap = 2 * h->cap, old = OBJ + h->cap;
	if (cap < 2 * S0) cap = 2 * S0;
	if (cap < 4 * (cur - h->lo + r)) cap = 4 * (cur - h->lo + r);
	if (cap < 2 * (cur - OBJ + r)) cap = 2 * (cur - OBJ + r);
	cap = (cap + HALVES - 1) / HALVES * HALVES;
	if (cap > CAP_MAX) cap = CAP_MAX;
	if (cur + r > OBJ + cap / 2 || commit(h, old, OBJ + cap)) return -1;
	h->cap = cap;
	h->end = OBJ + cap / 2;
	return 0;
}

/* heap.room: room for r bytes past the cursor. Step 5a: the heap only grows (no collection until
 * 5b), for a service as for instantiation. */
static int room(Heap *h, uint64_t r) {
	uint64_t cur;
	if (!h->cap || rd32(h, CURSOR) + r > h->end)
		if (grow(h, r)) return -1;
	cur = rd32(h, CURSOR);
	if (cur + r > h->end) return -1;
	wr32(h, LIMIT, (uint32_t)h->end);
	return 0;
}

/* heap.alloc: the offset of `size` new bytes (a multiple of 8), 0 when they do not fit */
static uint64_t alloc(Heap *h, uint64_t size) {
	uint64_t cur;
	if (rd32(h, CURSOR) + size > rd32(h, LIMIT) && room(h, size)) return 0;
	cur = rd32(h, CURSOR);
	wr32(h, CURSOR, (uint32_t)(cur + size));
	return cur;
}

/* n elements of es bytes from `at`, each v: one written, then doubled */
static void fill(Heap *h, uint64_t at, uint32_t es, V v, uint64_t n) {
	uint64_t done = 1;
	if (n) put(h, at, es, v);
	while (done < n) {
		uint64_t k = done < n - done ? done : n - done;
		memmove(h->mem->base + at + done * es, h->mem->base + at, (size_t)(k * es));
		done += k;
	}
}

/* heap.new_array with nothing written (the caller writes the elements): the object, or 0 with a
 * status in *st (18 past Wasmtime's bound, 13 out of memory, msg set) */
static uint64_t new_array(waboros_store *s, waboros_module *m, uint32_t ti, uint64_t n, int32_t *st, const char **msg) {
	Heap *h = s->heap;
	VT et = m->ty[ti].v[0];
	uint64_t es = storage(m, et), o;
	int64_t rec;
	if (n > limit_of(et)) {
		*st = 18;
		*msg = "allocation size too large";
		return 0;
	}
	*st = S_HOST;
	/* the record before the allocation, unlike heap.new_array (deliberate): it is written before
	 * anything that may collect (5b), so no object exists without its header; when both fail, the
	 * error reported is the record's ("GC type area exhausted"), not Python's "out of memory" */
	if ((rec = rtt(s, m, ti, 0, msg)) < 0) return 0;
	*msg = NOMEM;
	if (!(o = alloc(h, (ARRAY_DATA + n * es + 7) / 8 * 8))) return 0;
	wr32(h, o, (uint32_t)rec);
	wr32(h, o + 4, 0);
	wr32(h, o + ARRAY_LEN, (uint32_t)n);
	*st = 0;
	return o;
}

/* ---------------------------------------------------------------- instantiation */
static int collector(waboros_store *s, waboros_error *e);

int gc_instance(waboros_instance *in, waboros_error *e) {
	waboros_store *s = in->store;
	waboros_module *m = in->mod;
	uint32_t k, ti;
	int64_t r;
	const char *msg = "";
	if (!m->heap) return WABOROS_OK;
	for (k = 0; k < m->nrtts; k++) { /* type-info records before any code runs (S0013 3b) */
		if ((r = rtt(s, m, waboros_ld32(m->b + m->rtts_at + 4 * (uint64_t)k), 0, &msg)) < 0) goto nomem;
		in->ctx[in->w_rtt + k] = (uint64_t)r;
	}
	for (k = 0; k < m->nthrown; k++) { /* exception records (S0013 step 6) */
		uint32_t t = waboros_ld32(m->b + m->thrown_at + 4 * (uint64_t)k);
		if ((r = rtt(s, m, m->tagty[t], 1, &msg)) < 0) goto nomem;
		in->ctx[in->w_rtt + m->nrtts + k] = (uint64_t)r;
	}
	for (ti = 0; ti < m->nty; ti++) /* function types a subtype test may meet, with the tid map */
		if (m->ty[ti].kind == 0 && (m->ty[ti].super >= 0 || !m->ty[ti].final) && rtt(s, m, ti, 0, &msg) < 0) goto nomem;
	if (m->subtype) { /* IS_SUBTYPE: the collector's is_subtype, {C entry, 0, context} */
		waboros_extern x;
		uint64_t *c = &in->ctx[in->w_sub];
		if (collector(s, e)) return e->code;
		if (waboros_export(s->coll, "is_subtype", 10, &x) || x.kind != WABOROS_EXTERN_FUNC || x.index < s->coll->mod->nfimp)
			return fail(e, WABOROS_E_INTERNAL, "the GC collector has no is_subtype");
		c[0] = (uint64_t)(uintptr_t)s->coll->mod->code + waboros_func_offset(s->coll->mod, x.index);
		c[1] = 0;
		c[2] = (uint64_t)(uintptr_t)s->coll->ctx;
	}
	return WABOROS_OK;
nomem:
	return fail(e, WABOROS_E_RESOURCE, msg);
}

/* collect._collector: the store's collector instance, made at the first need. Path 1 (C3): the
 * engine's compiler compiles collector_wasm.c's bytes once per engine. */
static int collector(waboros_store *s, waboros_error *e) {
	waboros_engine *g = s->eng;
	waboros_module *mod;
	if (s->coll) return WABOROS_OK;
	os_lock(g->lock);
	mod = g->collector;
	os_unlock(g->lock);
	if (!mod) {
		uint8_t *out = NULL;
		size_t n = 0;
		int code;
		if (!g->has_comp)
			return fail(e, WABOROS_E_NO_COLLECTOR,
			            "module needs the GC collector: none supplied (build without a compiler: supply its AOT file)");
		code = g->comp.compile(g->comp.self, waboros_collector_wasm, waboros_collector_wasm_n, 0, &out, &n, e);
		if (!code) {
			code = waboros_module_load(g, out, n, &mod, e);
			if (g->comp.release) g->comp.release(g->comp.self, out);
		}
		if (code) {
			char t[200];
			waboros_cpy(t, sizeof t, "the GC collector: ");
			waboros_cpy(t + strlen(t), sizeof t - strlen(t), e->msg);
			return fail(e, code, t);
		}
		os_lock(g->lock);
		if (g->collector) { /* another store's thread was first: keep one */
			waboros_module_unref(mod);
			mod = g->collector;
		} else {
			g->collector = mod;
		}
		os_unlock(g->lock);
	}
	return waboros_inst_make(s, mod, NULL, 1, &s->coll, e);
}

/* ---------------------------------------------------------------- constant expressions */
int gc_cexpr(waboros_instance *in, uint32_t op, uint32_t ti, const V *a, uint32_t n, uint64_t *out, waboros_error *e) {
	waboros_store *s = in->store;
	waboros_module *m = in->mod;
	Heap *h = s->heap;
	const Ty *t = &m->ty[ti];
	const char *msg = NOMEM;
	int32_t st = 0;
	uint64_t o;
	uint32_t i;
	if (op == 0xFB00 || op == 0xFB01) { /* heap.new_struct: every field written (the collector never zeroes) */
		uint32_t *offs = (uint32_t *)calloc((size_t)t->np + 1, 4);
		uint64_t size;
		int64_t rec;
		if (!offs) return fail(e, WABOROS_E_RESOURCE, "out of memory");
		size = layout(m, t->v, t->np, 0, offs);
		/* as heap.new_struct: when the record fails after the allocation, the object stays below the
		 * cursor with no header (instantiation fails; the space is garbage). Nothing walks the heap
		 * linearly: 5b's verification starts from the roots, never from OBJ. */
		if (!(o = alloc(h, size)) || (rec = rtt(s, m, ti, 0, &msg)) < 0) {
			free(offs);
			return fail(e, WABOROS_E_RESOURCE, msg);
		}
		wr32(h, o, (uint32_t)rec);
		wr32(h, o + 4, 0);
		for (i = 0; i < t->np; i++) {
			V z = {0, 0};
			put(h, o + offs[i], storage(m, t->v[i]), op == 0xFB00 ? a[i] : z);
		}
		free(offs);
	} else { /* array.new (value, n), array.new_default (n), array.new_fixed (values) */
		uint32_t es = storage(m, t->v[0]);
		uint64_t cnt = op == 0xFB08 ? n : a[n - 1].lo & 0xFFFFFFFFu;
		V z = {0, 0};
		if (!(o = new_array(s, m, ti, cnt, &st, &msg))) {
			if (st == 18) {
				e->trap = 18;
				return fail(e, WABOROS_E_TRAP, msg);
			}
			return fail(e, WABOROS_E_RESOURCE, msg);
		}
		if (op == 0xFB08)
			for (i = 0; i < n; i++) put(h, o + ARRAY_DATA + (uint64_t)i * es, es, a[i]);
		else
			fill(h, o + ARRAY_DATA, es, op == 0xFB06 ? a[0] : z, cnt);
	}
	*out = o;
	return WABOROS_OK;
}

/* ---------------------------------------------------------------- the GC group's services */
/* the services in the slots as the compiler wrote them (ARTIFACT.md part 3), JitInstance's _alloc
 * ... _init_elem. The slots are live: an operand that is a reference is read after the allocation
 * (B2, B3), so a collection (5b) that rewrote it is seen. The status: 0, a trap code or 13. */
static int32_t range(Heap *h, uint64_t r, uint64_t i, uint64_t n) { /* the null check, then the range */
	if (!r) return 10;
	if (i + n > rd32(h, r + ARRAY_LEN)) return 16;
	return 0;
}

int32_t gc_service(waboros_instance *in, uint32_t j, uint64_t *a) {
	waboros_store *s = in->store;
	waboros_module *m = in->mod;
	Heap *h = s->heap;
	const char *msg = NOMEM;
	int32_t st = 0;
	uint64_t r, es = 0, ti, seg, len;
	const uint8_t *data;
	if (j == 0) { /* ALLOC [bytes]: room past the cursor; the code bumps it when it retries */
		if (room(h, a[0])) goto host;
		return 0;
	}
	ti = j == 1 ? a[3] : j <= 3 ? a[2] : j == 4 ? a[5] : a[4];
	if (j >= GC_SERVICES - 1 || ti >= m->nty || m->ty[ti].kind != 2) goto bad;
	es = storage(m, m->ty[ti].v[0]);
	seg = j <= 3 ? a[3] : a[5];
	if (((j == 2 || j == 5) && seg >= m->ndatas) || ((j == 3 || j == 6) && seg >= m->nelems)) goto bad;
	data = m->b + (j == 2 || j == 5 ? m->datas[seg].at : 0);
	len = j == 2 || j == 5 ? (in->ddrop[seg] ? 0 : m->datas[seg].len) : j == 3 || j == 6 ? in->nitems[seg] : 0;
	switch (j) {
	case 1: { /* ARRAY_NEW [value low, high, n, type] -> object */
		V v;
		if (!(r = new_array(s, m, (uint32_t)ti, a[2], &st, &msg))) goto status;
		v.lo = a[0]; /* the value, read after the allocation */
		v.hi = a[1];
		fill(h, r + ARRAY_DATA, (uint32_t)es, v, a[2]);
		a[0] = r;
		return 0;
	}
	case 2: /* ARRAY_NEW_DATA [offset, n, type, segment]: the segment's bounds first (LESSONS 102) */
		if (a[0] + a[1] * es > len) return 2;
		if (!(r = new_array(s, m, (uint32_t)ti, a[1], &st, &msg))) goto status;
		memcpy(h->mem->base + r + ARRAY_DATA, data + a[0], (size_t)(a[1] * es));
		a[0] = r;
		return 0;
	case 3: { /* ARRAY_NEW_ELEM [offset, n, type, segment] */
		uint64_t k, o, n;
		if (a[0] + a[1] > len) return 9;
		o = a[0];
		n = a[1];
		if (!(r = new_array(s, m, (uint32_t)ti, n, &st, &msg))) goto status;
		for (k = 0; k < n; k++) { /* the items after the allocation (B3) */
			V v;
			v.lo = in->items[seg][o + k];
			v.hi = 0;
			put(h, r + ARRAY_DATA + k * es, (uint32_t)es, v);
		}
		a[0] = r;
		return 0;
	}
	case 4: { /* ARRAY_FILL [array, i, value low, high, n, type] */
		V v;
		if ((st = range(h, a[0], a[1], a[4])) != 0) return st;
		v.lo = a[2];
		v.hi = a[3];
		fill(h, a[0] + ARRAY_DATA + a[1] * es, (uint32_t)es, v, a[4]);
		return 0;
	}
	case 5: /* ARRAY_INIT_DATA [array, d, s, n, type, segment]: the array's checks, then the segment's */
		if ((st = range(h, a[0], a[1], a[3])) != 0) return st;
		if (a[2] + a[3] * es > len) return 2;
		memcpy(h->mem->base + a[0] + ARRAY_DATA + a[1] * es, data + a[2], (size_t)(a[3] * es));
		return 0;
	default: { /* 6, ARRAY_INIT_ELEM [array, d, s, n, type, segment] */
		uint64_t k;
		if ((st = range(h, a[0], a[1], a[3])) != 0) return st;
		if (a[2] + a[3] > len) return 9;
		for (k = 0; k < a[3]; k++) {
			V v;
			v.lo = in->items[seg][a[2] + k];
			v.hi = 0;
			put(h, a[0] + ARRAY_DATA + (a[1] + k) * es, (uint32_t)es, v);
		}
		return 0;
	}
	}
status:
	if (st != S_HOST) return st;
host:
	WB_MSG(s, msg);
	return S_HOST;
bad:
	WB_MSG(s, "JIT code called a runtime service this instance does not provide");
	return S_HOST;
}

/* ---------------------------------------------------------------- references at the API */
static int is_object(const Heap *h, uint64_t w) { /* heap.is_object */
	size_t lo = 0, hi;
	uint32_t rec;
	if (!h || w < h->lo || w >= rd32(h, CURSOR) || (w & 7)) return 0;
	rec = rd32(h, w);
	hi = h->nobjs;
	while (lo < hi) { /* the record offsets rise */
		size_t mid = lo + (hi - lo) / 2;
		if (h->objs[mid] == rec) return 1;
		if (h->objs[mid] < rec) lo = mid + 1;
		else hi = mid;
	}
	return 0;
}
static int kind_of(const Heap *h, uint64_t w) {
	return (rd32(h, rd32(h, w)) & 0xFF) == KIND_STRUCT ? WABOROS_REF_STRUCT : WABOROS_REF_ARRAY;
}

/* the handle map's slot of word w, or the empty slot where it would go */
static size_t hslot(uint64_t w, size_t cap) { return (size_t)((w * MIX) >> 32) & (cap - 1); }
static size_t hfind(const waboros_store *s, uint64_t w) {
	size_t i = hslot(w, s->hcap);
	while (s->hmap[i] && s->hw[s->hmap[i] - 1] != w) i = (i + 1) & (s->hcap - 1);
	return i;
}
/* the map rebuilt from the handle table at capacity cap (a power of two, more than twice the live
 * handles): when it fills, and in 5b after a collection has rewritten the words */
static int handles_rehash(waboros_store *s, size_t cap) {
	uint32_t *q = (uint32_t *)calloc(cap, 4);
	size_t i;
	if (!q) return -1;
	free(s->hmap);
	s->hmap = q;
	s->hcap = cap;
	for (i = 0; i < s->nh; i++)
		if (s->hw[i]) s->hmap[hfind(s, s->hw[i])] = (uint32_t)(i + 1);
	return 0;
}
/* the free slots, a min-heap: the lowest is reused first (`free_handles`, heapq) */
static void free_push(waboros_store *s, size_t i) {
	size_t k = s->nfree++;
	while (k && s->hfree[(k - 1) / 2] > i) {
		s->hfree[k] = s->hfree[(k - 1) / 2];
		k = (k - 1) / 2;
	}
	s->hfree[k] = i;
}
static size_t free_pop(waboros_store *s) {
	size_t top = s->hfree[0], last = s->hfree[--s->nfree], k = 0;
	for (;;) {
		size_t c = 2 * k + 1;
		if (c >= s->nfree) break;
		if (c + 1 < s->nfree && s->hfree[c + 1] < s->hfree[c]) c++;
		if (s->hfree[c] >= last) break;
		s->hfree[k] = s->hfree[c];
		k = c;
	}
	if (s->nfree) s->hfree[k] = last;
	return top;
}

/* `from_raw`'s handle: one per word, the lowest free slot reused; API value n << 2 */
static int handle(waboros_store *s, uint64_t w, int kind, uint64_t *v) {
	size_t i, live = s->nh - s->nfree;
	if (s->hcap && s->hmap[i = hfind(s, w)]) {
		*v = (uint64_t)s->hmap[i] << 2;
		return 0;
	}
	if (2 * (live + 1) > s->hcap && handles_rehash(s, s->hcap ? 2 * s->hcap : 64)) return -2;
	if (s->nfree) {
		i = free_pop(s);
	} else {
		if (s->nh == s->caph) { /* the table and the free heap grow together: a push never fails */
			size_t cap = s->caph ? 2 * s->caph : 16;
			uint64_t *q = (uint64_t *)realloc(s->hw, cap * 8);
			uint8_t *k;
			size_t *f;
			if (!q) return -2;
			s->hw = q;
			if (!(k = (uint8_t *)realloc(s->hk, cap))) return -2;
			s->hk = k;
			if (!(f = (size_t *)realloc(s->hfree, cap * sizeof *f))) return -2;
			s->hfree = f;
			s->caph = cap;
		}
		i = s->nh++;
	}
	s->hw[i] = w;
	s->hk[i] = (uint8_t)kind;
	s->hmap[hfind(s, w)] = (uint32_t)(i + 1);
	*v = (uint64_t)(i + 1) << 2;
	return 0;
}

int gc_to_api(waboros_store *s, int hier, uint64_t w, uint64_t *v) {
	*v = w;
	if (!w || hier == H_FUNC) return 0;
	if (hier != H_EXN && (w & 3) == 2) return 0;   /* a host word */
	if (hier == H_ANY && (w & 1)) return 0;        /* an i31 of the any hierarchy: its word */
	if (hier == H_EXTERN && (w & 1) && w <= 0xFFFFFFFFu) return handle(s, w, WABOROS_REF_I31, v);
	if (!is_object(s->heap, w)) return -1;
	return handle(s, w, hier == H_EXN ? WABOROS_REF_EXN : kind_of(s->heap, w), v);
}

static int live(waboros_store *s, uint64_t v) { /* a live handle: its index + 1, else 0 */
	uint64_t n = v >> 2;
	return v && !(v & 3) && n <= s->nh && s->hw[n - 1];
}

/* `_fits`: the any-hierarchy word w (an i31 or an object) is of heap type ht of m; -1 when the
 * target's record cannot be written (a resource error, not a mismatch) */
static int fits(waboros_store *s, const waboros_module *m, uint64_t w, int32_t ht) {
	Heap *h = s->heap;
	uint32_t rec, d;
	int64_t t;
	const char *msg;
	if (w & 1) return ht == H_ANY || ht == H_EQ || ht == H_I31;
	if (ht == H_ANY || ht == H_EQ) return 1;
	if (ht < 0) return ht == (kind_of(h, w) == WABOROS_REF_STRUCT ? H_STRUCT : H_ARRAY);
	if ((t = rtt(s, (waboros_module *)(uintptr_t)m, (uint32_t)ht, 0, &msg)) < 0) return -1;
	d = rd32(h, (uint64_t)t + 4); /* the display of the object's type at the target's depth */
	rec = rd32(h, w);
	return rd32(h, (uint64_t)rec + 4) >= d && rd32(h, (uint64_t)rec + 16 + 4 * (uint64_t)d) == (uint32_t)t;
}

int gc_from_handle(waboros_store *s, const waboros_module *m, int32_t heap, uint64_t v, uint64_t *w) {
	int hier = waboros_top(m, heap);
	uint64_t i = (v >> 2) - 1;
	if (!live(s, v)) return 0;
	if ((hier == H_EXN) != (s->hk[i] == WABOROS_REF_EXN)) return 0;
	if (hier != H_EXN && hier != H_ANY && hier != H_EXTERN) return 0;
	if (hier == H_ANY) {
		int f = fits(s, m, s->hw[i], heap);
		if (f <= 0) return f;
	}
	*w = s->hw[i];
	return 1;
}

uint64_t waboros_rooted(waboros_store *s, uint64_t v) { return live(s, v) ? s->hw[(v >> 2) - 1] : 0; }
int waboros_ref_kind(waboros_store *s, uint64_t v) { return live(s, v) ? s->hk[(v >> 2) - 1] : -1; }
void waboros_ref_release(waboros_store *s, uint64_t v) { /* Decision 11: the slot holds 0, reused */
	size_t i, j, m;
	if (!live(s, v)) return;
	i = hfind(s, s->hw[(v >> 2) - 1]); /* out of the map: backward-shift deletion */
	m = s->hcap - 1;
	s->hmap[i] = 0;
	for (j = (i + 1) & m; s->hmap[j]; j = (j + 1) & m) {
		size_t k = hslot(s->hw[s->hmap[j] - 1], s->hcap); /* its home: moved back unless it lies in (i, j] */
		if (i <= j ? (k <= i || k > j) : (k <= i && k > j)) {
			s->hmap[i] = s->hmap[j];
			s->hmap[j] = 0;
			i = j;
		}
	}
	s->hw[(v >> 2) - 1] = 0;
	free_push(s, (size_t)(v >> 2) - 1);
}

/* ---------------------------------------------------------------- exceptions (D63) */
/* `_uncaught`: status 14 at an entry, read from the pending object before any wasm runs: the tag
 * identity at 8, then the payload by exn_layout; references become handles (C2) */
int gc_uncaught(waboros_store *s, waboros_error *e) {
	Heap *h = s->heap;
	uint64_t off = s->exn, tag, k = 0;
	waboros_module *m = NULL;
	uint32_t ti = 0, i, *offs;
	size_t q;
	const Ty *t;
	s->has_pay = 0; /* nothing of an older exception mixes with a half-read one */
	if (!off || !h || off >= h->end) return fail(e, WABOROS_E_INTERNAL, "JIT code returned status 14 without an exception");
	tag = get(h, off + 8, 8).lo;
	for (q = 0; q < s->ninst && !m; q++) { /* the tag's type, from an instance that has it */
		waboros_instance *x = s->inst[q];
		for (i = 0; i < x->mod->ntags && !m; i++)
			if (x->ctx[x->w_tag + i] == tag) m = x->mod, ti = x->mod->tagty[i];
	}
	if (!m) return fail(e, WABOROS_E_INTERNAL, "JIT code returned status 14 without an exception");
	t = &m->ty[ti];
	if (!(offs = (uint32_t *)calloc((size_t)t->np + 1, 4))) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	layout(m, t->v, t->np, 1, offs);
	if (s->cappay < 2 * (size_t)t->np) {
		uint64_t *p = (uint64_t *)realloc(s->pay, (2 * (size_t)t->np + 1) * 8);
		if (!p) {
			free(offs);
			return fail(e, WABOROS_E_RESOURCE, "out of memory");
		}
		s->pay = p;
		s->cappay = 2 * (size_t)t->np + 1;
	}
	for (i = 0; i < t->np; i++) {
		VT p = t->v[i];
		V v = get(h, off + offs[i], p.k == 0x7B ? 16 : storage(m, p));
		if (p.k == 0 && gc_to_api(s, waboros_top(m, p.heap), v.lo, &v.lo)) {
			free(offs);
			return fail(e, WABOROS_E_RESOURCE, "out of memory (a handle)");
		}
		s->pay[k++] = v.lo;
		if (p.k == 0x7B) s->pay[k++] = v.hi;
	}
	free(offs);
	s->npay = (size_t)k;
	s->has_pay = 1;
	e->tag = tag;
	e->npayload = (uint32_t)k;
	return fail(e, WABOROS_E_EXCEPTION, "thrown Wasm exception");
}

int waboros_exception_payload(waboros_store *s, uint64_t *slots, size_t n) {
	if (!s->has_pay || n < s->npay) return WABOROS_E_ARG;
	if (s->npay) memcpy(slots, s->pay, 8 * s->npay);
	return WABOROS_OK;
}
