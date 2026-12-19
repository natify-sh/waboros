/* The GC heap of a store (S0017 step 5, after targets/jit/common/heap.py, gc.py's layouts and
 * instance.py's GC services, `_uncaught` and handles): an i32 memory bound into every instance that
 * needs it, after its declared memories; type-info records, the tid map and the objects in regions
 * committed apart (D69); the seven services behind `dispatch`; exceptions in the heap (D63); the
 * handle table that gives the host one handle per object. Offsets are ARTIFACT.md part 3's and
 * collector.wat's. Step 5b: the walk (walk.py), the roots and a collection through the collector
 * module (collect.py), the host values freed after it, the test switches. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "sha256.h"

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
#define POISON 0xA5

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
	if (!at && end > h->low) h->low = end;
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
	h->low = PAGE;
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

/* heap._grow: move the boundary up so r bytes fit past the cursor in the lower half; objects stay
 * where they are (lo too); new object space poisoned under the switch */
static int grow(waboros_store *s, uint64_t r) {
	Heap *h = s->heap;
	uint64_t cur = rd32(h, CURSOR), cap = 2 * h->cap, old = OBJ + h->cap;
	if (cap < 2 * S0) cap = 2 * S0;
	if (cap < 4 * (cur - h->lo + r)) cap = 4 * (cur - h->lo + r);
	if (cap < 2 * (cur - OBJ + r)) cap = 2 * (cur - OBJ + r);
	cap = (cap + HALVES - 1) / HALVES * HALVES;
	if (cap > CAP_MAX) cap = CAP_MAX;
	if (cur + r > OBJ + cap / 2 || commit(h, old, OBJ + cap)) return -1;
	if (s->eng->gc_poison && OBJ + cap > old) memset(h->mem->base + old, POISON, (size_t)(OBJ + cap - old));
	h->cap = cap;
	h->end = OBJ + cap / 2;
	return 0;
}

static int32_t collect(waboros_store *s, const char **msg);

/* heap.room: room for r bytes past the cursor, or a status (13 with *msg, or a trap): ALLOC's
 * retry never spins (B7). `may`: a service asks (it may collect, D1); else (instantiation, constant
 * expressions) the heap only grows. The first allocation grows (D2); after a collection that leaves
 * more than half live, the heap grows, collecting first when the upper half is active (D3). */
static int32_t room(waboros_store *s, int may, uint64_t r, const char **msg) {
	Heap *h = s->heap;
	uint64_t cur;
	int32_t st;
	*msg = NOMEM;
	if (!h->cap) {
		if (grow(s, r)) return S_HOST;
	} else if (may && (s->eng->gc_stress || rd32(h, CURSOR) + r > h->end)) {
		if ((st = collect(s, msg)) != 0) return st;
		if (2 * (rd32(h, CURSOR) - h->lo + r) > h->cap / 2) {
			if (h->end > OBJ + h->cap / 2 && (st = collect(s, msg)) != 0) return st;
			*msg = NOMEM;
			if (grow(s, r)) return S_HOST;
		}
	} else if (rd32(h, CURSOR) + r > h->end) {
		if (grow(s, r)) return S_HOST;
	}
	*msg = NOMEM;
	cur = rd32(h, CURSOR);
	if (cur + r > h->end) return S_HOST;
	wr32(h, LIMIT, (uint32_t)(s->eng->gc_stress ? cur + r : h->end)); /* stress: the next one is slow */
	return 0;
}

/* heap.alloc: `size` new bytes (a multiple of 8) at *o, as the code's fast path bumps them; a
 * status when they do not fit (`may`: room may collect) */
static int32_t alloc(waboros_store *s, int may, uint64_t size, uint64_t *o, const char **msg) {
	Heap *h = s->heap;
	int32_t st;
	if (rd32(h, CURSOR) + size > rd32(h, LIMIT) && (st = room(s, may, size, msg)) != 0) return st;
	*o = rd32(h, CURSOR); /* after a collection: in the new space */
	wr32(h, CURSOR, (uint32_t)(*o + size));
	return 0;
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
 * status in *st (18 past Wasmtime's bound, 13 with msg, a trap of a collection); `may`: a service's
 * allocation, which may collect */
static uint64_t new_array(waboros_store *s, int may, waboros_module *m, uint32_t ti, uint64_t n, int32_t *st,
                          const char **msg) {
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
	if ((*st = alloc(s, may, (ARRAY_DATA + n * es + 7) / 8 * 8, &o, msg)) != 0) return 0;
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
	if (mod) g->collector_used = 1; /* read and marked as one step: never replaced while used (R1) */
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
		if (g->collector) { /* another store's thread or a supplied file was first: keep one */
			waboros_module_unref(mod);
			mod = g->collector;
		} else {
			g->collector = mod;
		}
		g->collector_used = 1;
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
		if (alloc(s, 0, size, &o, &msg) || (rec = rtt(s, m, ti, 0, &msg)) < 0) {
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
		if (!(o = new_array(s, 0, m, ti, cnt, &st, &msg))) {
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
		st = room(s, 1, a[0], &msg);
		goto status;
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
		if (!(r = new_array(s, 1, m, (uint32_t)ti, a[2], &st, &msg))) goto status;
		v.lo = a[0]; /* the value, read after the allocation */
		v.hi = a[1];
		fill(h, r + ARRAY_DATA, (uint32_t)es, v, a[2]);
		a[0] = r;
		return 0;
	}
	case 2: /* ARRAY_NEW_DATA [offset, n, type, segment]: the segment's bounds first (LESSONS 102) */
		if (a[0] + a[1] * es > len) return 2;
		if (!(r = new_array(s, 1, m, (uint32_t)ti, a[1], &st, &msg))) goto status;
		memcpy(h->mem->base + r + ARRAY_DATA, data + a[0], (size_t)(a[1] * es));
		a[0] = r;
		return 0;
	case 3: { /* ARRAY_NEW_ELEM [offset, n, type, segment] */
		uint64_t k, o, n;
		if (a[0] + a[1] > len) return 9;
		o = a[0];
		n = a[1];
		if (!(r = new_array(s, 1, m, (uint32_t)ti, n, &st, &msg))) goto status;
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
	if (st != S_HOST) return st; /* 0, or a trap: 18, or 5 before a collection moved anything */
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
/* `from_raw`'s handle: one per word, the lowest free slot reused; API value n << 2 */
static int handle(waboros_store *s, uint64_t w, int kind, uint64_t *v) {
	size_t i, live = s->nh - s->nfree;
	if (s->hcap && s->hmap[i = hfind(s, w)]) {
		*v = (uint64_t)s->hmap[i] << 2;
		return 0;
	}
	if (2 * (live + 1) > s->hcap && handles_rehash(s, s->hcap ? 2 * s->hcap : 64)) return -2;
	if (s->nfree) {
		i = waboros_minheap_pop(s->hfree, &s->nfree);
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
	waboros_minheap_push(s->hfree, &s->nfree, (size_t)(v >> 2) - 1);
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

/* ---------------------------------------------------------------- the walk (walk.py) */
/* From the exit record frame by frame through each site's ret_at, up and shift, across the entry's
 * return point (its saved block) and every compiler's restore frame. Errors are texts in `why`
 * (an internal error, never a guess): `walk.walk`'s checks. A frame is passed to `visit` with its
 * site (16 bytes: ret, shift, ret_at, up, map), its module and its frame base. */
typedef int (*visit_fn)(waboros_store *s, void *arg, const waboros_module *m, const uint8_t *site, uint64_t base,
                        char *why);
#define WHY 200
static int say(char *why, const char *fmt, uint64_t a, uint64_t b) {
	snprintf(why, WHY, fmt, (unsigned long long)a, (unsigned long long)b);
	return -1;
}
/* the module whose code holds pc and the site whose return address it is (`_site`) */
static int site_of(waboros_store *s, uint64_t pc, waboros_module **mm, const uint8_t **site, char *why) {
	size_t i;
	for (i = 0; i < s->ninst; i++) {
		waboros_module *m = s->inst[i]->mod;
		uint64_t code = (uint64_t)(uintptr_t)m->code, rel, lo = 0, hi;
		const uint8_t *t;
		if (!m->code || pc < code || pc - code >= m->code_n) continue;
		rel = pc - code;
		t = m->b + m->smaps_at;
		hi = waboros_ld32(t);
		while (lo < hi) { /* the sites rise by return offset (the reader checked it) */
			uint64_t mid = lo + (hi - lo) / 2, r = waboros_ld32(t + 4 + 16 * mid);
			if (r == rel) {
				*mm = m;
				*site = t + 4 + 16 * mid;
				return 0;
			}
			if (r < rel) lo = mid + 1;
			else hi = mid;
		}
		return say(why, "JIT walk: return address %#llx is not a call site", pc, 0);
	}
	return say(why, "JIT walk: return address %#llx is in no code of the store", pc, 0);
}
/* a restore point of a compiler-string copy the store's instances use: its frame's numbers */
static int restore_of(waboros_store *s, uint64_t pc, uint64_t *ret_at, uint64_t *up) {
	size_t i;
	for (i = 0; i < s->ninst; i++) {
		const Copy *c = s->inst[i]->mod->copy;
		if (pc == (uint64_t)(uintptr_t)c->exec + c->rel[2]) {
			*ret_at = c->ret_at;
			*up = c->up;
			return 1;
		}
	}
	return 0;
}
static uint16_t ld16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* `walk.walk`: the segments' frame bases in seg (innermost first, room for active + 1) */
static int walk(waboros_store *s, visit_fn visit, void *arg, uint64_t *seg, size_t *nseg, char *why) {
	const waboros_runtime *rt = waboros_runtime_get();
	uint64_t lo = s->nlimit - 4096, hi = s->stack_hi, sp = s->exit[0], pc = s->exit[1], base = s->exit[2];
	const uint8_t *site;
	waboros_module *m;
#define READ(a, out)                                                                                               \
	do {                                                                                                       \
		uint64_t a_ = (a);                                                                                 \
		if (a_ < lo || hi < 8 || a_ > hi - 8)                                                              \
			return say(why, "JIT walk: stack address %#llx outside the stack's bounds (%#llx)", a_, lo); \
		memcpy(&(out), (const void *)(uintptr_t)a_, 8);                                                     \
	} while (0)
	*nseg = 0;
	if (!s->bounds_ok || !rt) return say(why, "JIT walk: the thread's stack bounds are unknown", 0, 0);
	if (!sp) return 0;
	if (site_of(s, pc, &m, &site, why)) return -1;
	for (;;) {
		uint64_t nsp, ra, ru, b;
		if (visit && visit(s, arg, m, site, base, why)) return -1;
		READ(sp + ld16(site + 8), pc);
		nsp = sp + ld16(site + 10);
		if (restore_of(s, pc, &ra, &ru)) { /* one restore frame at most; the tail-called frame keeps the base */
			READ(nsp + ra, pc);
			nsp += ru;
			if (restore_of(s, pc, &ra, &ru)) return say(why, "JIT walk: a restore frame returns to another", 0, 0);
		}
		if (nsp <= sp) return say(why, "JIT walk: stack pointer %#llx not above %#llx", nsp, sp);
		if (pc == rt->entry_ret) {
			uint64_t saved = nsp + rt->entry_saved;
			READ(saved + 24, b);
			if (b != base) return say(why, "JIT walk: frame base %#llx is not its entry's", base, 0);
			seg[(*nseg)++] = base;
			if (*nseg > s->active) return say(why, "JIT walk: more segments than active entries", 0, 0);
			READ(saved, sp);
			READ(saved + 8, pc);
			READ(saved + 16, base);
			if (!sp) return 0;
			if (sp <= saved) return say(why, "JIT walk: saved stack pointer %#llx not above %#llx", sp, saved);
			if (site_of(s, pc, &m, &site, why)) return -1;
			continue;
		}
		if (site_of(s, pc, &m, &site, why)) return -1;
		sp = nsp;
		base -= 8 * (uint64_t)waboros_ld32(site + 4);
	}
#undef READ
}

/* a frame's map: its slot count and the refs and live words (NULL: no reference slot) */
static const uint8_t *map_of(const waboros_module *m, const uint8_t *site, uint32_t *n) {
	uint32_t k = waboros_ld32(site + 12);
	const uint8_t *p;
	if (!k) return NULL;
	p = m->b + m->smap_at[k - 1];
	*n = waboros_ld32(p);
	return p + 4;
}
static int bit(const uint8_t *words, uint32_t k) { return (int)(waboros_ld32(words + 4 * (uint64_t)(k / 32)) >> (k % 32) & 1); }

/* `walk.valid`: a reference word of the any, extern or exn hierarchy of the store */
static int valid(waboros_store *s, uint64_t w) {
	uint64_t h;
	if (!w) return 1;
	if ((w & 3) == 2) {
		h = w >> 2;
		return h >= 1 && h <= s->nhosts && s->hosts[h - 1];
	}
	return s->heap && w < ((uint64_t)1 << 32) && ((w & 1) || is_object(s->heap, w));
}

/* the frame checks of `walk.check` and of `_gather`: a base with references lies in the value stack;
 * the dead slots (refs, not live) are nulled (D65); in check mode each reference slot is valid */
static int frame_check(waboros_store *s, void *arg, const waboros_module *m, const uint8_t *site, uint64_t base,
                       char *why) {
	uint32_t n = 0, k, w;
	const uint8_t *refs = map_of(m, site, &n), *live;
	uint64_t *slot = (uint64_t *)(uintptr_t)base;
	if (!refs) return 0;
	w = (n + 31) / 32;
	live = refs + 4 * (uint64_t)w;
	if (base < (uint64_t)(uintptr_t)s->vstack || base > s->vtop - 8 * (uint64_t)n)
		return say(why, "JIT walk: frame base %#llx outside the value stack", base, 0);
	for (k = 0; k < n; k++) {
		if (bit(refs, k) && !bit(live, k)) slot[k] = 0;
		if (arg && bit(refs, k) && !valid(s, slot[k]))
			return say(why, "JIT walk check: a slot of %#llx is not a reference (%#llx)", base, slot[k]);
	}
	return 0;
}

int gc_walk_check(waboros_store *s, uint64_t slots) {
	char *why = s->msg;
	uint64_t *seg = (uint64_t *)malloc(((size_t)s->active + 1) * 8);
	size_t n = 0, i;
	int r;
	if (!s->exit[0] || s->exit[2] > slots) {
		free(seg);
		return say(why, "JIT walk check: exit record not written (%#llx, %#llx)", s->exit[0], s->exit[2]);
	}
	if (!seg) return say(why, "JIT walk check: out of memory", 0, 0);
	r = walk(s, frame_check, s, seg, &n, why);
	if (!r && n != s->nwvsp + 1) r = say(why, "JIT walk check: %llu segments, %llu entries", n, s->nwvsp + 1);
	for (i = 0; !r && i < n; i++) { /* outermost first: the value stack's base, then the nested entries' */
		uint64_t want = i ? s->wvsp[i - 1] : (uint64_t)(uintptr_t)s->vstack;
		if (seg[n - 1 - i] != want) r = say(why, "JIT walk check: segment at %#llx, entry at %#llx", seg[n - 1 - i], want);
	}
	free(seg);
	return r;
}

/* ---------------------------------------------------------------- a collection (collect.py) */
#define REPORT 0x800
#define OVERFLOW 16
#define ROOTS 0x1000
#define NROOTS 7680
#define HANDLES 16384
#define VSTACK_RESERVE ((uint64_t)4 << 10)
typedef struct {
	uint64_t *p, n;
	int skip;
} Run;
typedef struct {
	Run *r;
	size_t n, cap;
	int oom;
} Runs;
static void add(Runs *rs, uint64_t *p, uint64_t n) {
	if (rs->oom || !n) return;
	if (rs->n == rs->cap) {
		size_t c = rs->cap ? 2 * rs->cap : 64;
		Run *q = (Run *)realloc(rs->r, c * sizeof *q);
		if (!q) {
			rs->oom = 1;
			return;
		}
		rs->r = q;
		rs->cap = c;
	}
	rs->r[rs->n].p = p;
	rs->r[rs->n].n = n;
	rs->r[rs->n++].skip = 0;
}
/* a frame's live slots as runs, dead ones nulled (`_ones`) */
static int frame_roots(waboros_store *s, void *arg, const waboros_module *m, const uint8_t *site, uint64_t base,
                       char *why) {
	uint32_t n = 0, k = 0, w;
	const uint8_t *refs = map_of(m, site, &n), *live;
	if (!refs) return 0;
	if (frame_check(s, NULL, m, site, base, why)) return -1;
	w = (n + 31) / 32;
	live = refs + 4 * (uint64_t)w;
	while (k < n) {
		uint32_t j = k;
		if (!bit(live, k)) {
			k++;
			continue;
		}
		while (j < n && bit(live, j)) j++;
		add((Runs *)arg, (uint64_t *)(uintptr_t)base + k, j - k);
		k = j;
	}
	return 0;
}
typedef struct {
	uint64_t *p;
	size_t i;
} Dup;
static int dup_cmp(const void *a, const void *b) {
	const Dup *x = (const Dup *)a, *y = (const Dup *)b;
	if (x->p != y->p) return (uintptr_t)x->p < (uintptr_t)y->p ? -1 : 1;
	return x->i < y->i ? -1 : x->i > y->i;
}

/* `_gather`: every root as runs of u64 words in place, in Python's order: the frames, then per
 * instance its globals (each word once, by address: an imported global is its owner's word), its
 * tables (once each), its passive not-dropped segments, then the handle table and the pending word */
static int gather(waboros_store *s, Runs *rs, char *why) {
	uint64_t *seg = (uint64_t *)malloc(((size_t)s->active + 1) * 8);
	size_t n, i, first, nd = 0;
	Dup *d;
	if (!seg) return say(why, "out of memory (a collection)", 0, 0);
	if (walk(s, frame_roots, rs, seg, &n, why)) {
		free(seg);
		return -1;
	}
	free(seg);
	first = rs->n;
	for (i = 0; i < s->ninst; i++) {
		waboros_instance *in = s->inst[i];
		const waboros_module *m = in->mod;
		uint32_t k;
		/* only what exists: an instantiation that failed (B6) leaves its later globals and tables
		 * unmade (NULL), its earlier ones roots, as Python iterates only what it created */
		for (k = 0; k < m->nglobals; k++)
			if (in->gaddr[k] && root(m, m->gtype[k])) add(rs, in->gaddr[k], 1);
		for (k = 0; k < m->ntables; k++)
			if (in->tabs[k] && in->tabs[k]->refs) add(rs, in->tabs[k]->buf, in->tabs[k]->size);
		for (k = 0; k < m->nelems; k++)
			if (in->nitems[k] && root(m, m->elems[k].type)) add(rs, in->items[k], in->nitems[k]);
	}
	if (!rs->oom && rs->n > first && (d = (Dup *)malloc((rs->n - first) * sizeof *d)) != NULL) {
		for (i = first; i < rs->n; i++, nd++) d[nd].p = rs->r[i].p, d[nd].i = i;
		qsort(d, nd, sizeof *d, dup_cmp); /* a later run at the same address is the same word or table */
		for (i = 1; i < nd; i++)
			if (d[i].p == d[i - 1].p) rs->r[d[i].i].skip = 1;
		free(d);
	} else if (rs->n > first) {
		rs->oom = 1;
	}
	add(rs, s->hw, s->nh);
	add(rs, &s->exn, 1);
	return rs->oom ? say(why, "out of memory (a collection)", 0, 0) : 0;
}

/* the collector's export `name`, called as a nested entry above the service's slots (B1) */
static int ccall(waboros_store *s, const char *name, uint64_t *slots, size_t n) {
	waboros_extern x;
	waboros_error e;
	memset(&e, 0, sizeof e);
	if (waboros_export(s->coll, name, strlen(name), &x) || x.kind != WABOROS_EXTERN_FUNC) {
		snprintf(s->msg, sizeof s->msg, "%s: the collector has no %s", GC_LOST, name);
		return -1;
	}
	if (waboros_call_inst(s, s->coll, x.index, slots, n, &e)) {
		snprintf(s->msg, sizeof s->msg, "%s: the collector trapped (%.120s)", GC_LOST, e.msg);
		return -1;
	}
	return 0;
}

/* `_free`: the host values no root or live object holds, unless the report overflowed */
static void free_hosts(waboros_store *s) {
	Heap *h = s->heap;
	size_t k;
	if (rd32(h, OVERFLOW)) return;
	for (k = 1; k <= s->nhosts; k++)
		if (s->hosts[k - 1] && (k >= HANDLES || !(h->mem->base[REPORT + (k >> 3)] >> (k & 7) & 1)))
			waboros_host_release(s, k - 1);
}

/* `collect.collect` from a service: the active space into the other half. 0, or a status: 5 before
 * anything moves, 13 with the text in s->msg (*msg points there) */
static int32_t collect(waboros_store *s, const char **msg) {
	Heap *h = s->heap;
	Runs rs;
	waboros_error e;
	uint64_t half = h->cap / 2, lo = h->lo, cur = rd32(h, CURSOR), to, a[4], *buf, nw;
	size_t i, used = 0, np = 0;
	struct Piece {
		uint64_t *p;
		size_t at, k;
	} *pc;
	*msg = s->msg;
	if (s->gc_lost) {
		waboros_cpy(s->msg, sizeof s->msg, GC_LOST);
		return S_HOST;
	}
	if (!(s->exit[0] && s->vsp > s->exit[2])) {
		waboros_cpy(s->msg, sizeof s->msg, "a collection outside a host call that set the frame base (B1)");
		return S_HOST;
	}
	memset(&e, 0, sizeof e);
	if (!s->coll && collector(s, &e)) {
		waboros_cpy(s->msg, sizeof s->msg, e.msg);
		return S_HOST;
	}
	if (s->vsp + VSTACK_RESERVE > s->vtop) return 5; /* before anything moves */
	s->coll->ctx[W_NSTACK_LIMIT] = s->bounds_ok ? s->stack_lo + ((uint64_t)64 << 10)
	                                            : s->nlimit > ((uint64_t)256 << 10) ? s->nlimit - ((uint64_t)256 << 10) : 0;
	s->coll->ctx[W_VSTACK_LIMIT] = s->vtop;
	s->coll->ctx[W_INTERRUPT] = 0; /* an interrupt() is never the collector's: its polls never fire */
	memset(&rs, 0, sizeof rs);
	pc = (struct Piece *)malloc(NROOTS * sizeof *pc);
	if (!pc || gather(s, &rs, s->msg)) {
		if (!pc) waboros_cpy(s->msg, sizeof s->msg, "out of memory (a collection)");
		free(pc);
		free(rs.r);
		return S_HOST;
	}
	to = h->end <= OBJ + half ? OBJ + half : OBJ;
	buf = (uint64_t *)(void *)(h->mem->base + ROOTS);
	s->gc_lost = 1; /* until the heap's words are consistent again */
	a[0] = lo, a[1] = cur, a[2] = to, a[3] = to + half;
	if (ccall(s, "begin", a, 4)) goto lost;
	for (i = 0; i < rs.n; i++) { /* in batches of at most NROOTS words, each piece moved back after */
		uint64_t *p = rs.r[i].p, n = rs.r[i].skip ? 0 : rs.r[i].n;
		while (n) {
			size_t k = (size_t)(n < NROOTS - used ? n : NROOTS - used), q;
			memcpy(buf + used, p, 8 * k);
			pc[np].p = p, pc[np].at = used, pc[np++].k = k;
			p += k, n -= k, used += k;
			if (used == NROOTS) {
				a[0] = used;
				s->roots_calls++;
				s->roots_words += used;
				s->roots_last = used;
				if (ccall(s, "roots", a, 1)) goto lost;
				for (q = 0; q < np; q++) memcpy(pc[q].p, buf + pc[q].at, 8 * pc[q].k);
				used = np = 0;
			}
		}
	}
	if (used) {
		size_t q;
		a[0] = used;
		s->roots_calls++;
		s->roots_words += used;
		s->roots_last = used;
		if (ccall(s, "roots", a, 1)) goto lost;
		for (q = 0; q < np; q++) memcpy(pc[q].p, buf + pc[q].at, 8 * pc[q].k);
	}
	if (ccall(s, "finish", a, 1)) goto lost;
	nw = a[0] & 0xFFFFFFFFu;
	free(pc);
	free(rs.r);
	h->lo = to;
	h->end = to + half;
	wr32(h, CURSOR, (uint32_t)nw);
	wr32(h, LIMIT, (uint32_t)h->end);
	if (s->hcap && handles_rehash(s, s->hcap)) { /* B5: the words moved; the map follows */
		waboros_cpy(s->msg, sizeof s->msg, GC_LOST ": out of memory (the handle map)");
		return S_HOST; /* lost: the map no longer finds the handles */
	}
	free_hosts(s);
	if (s->eng->gc_poison) {
		memset(h->mem->base + lo, POISON, (size_t)(cur - lo));
		memset(h->mem->base + nw, POISON, (size_t)(h->end - nw));
	}
	s->collections++;
	s->gc_lost = 0;
	return 0;
lost:
	free(pc);
	free(rs.r);
	return S_HOST;
}

/* ---------------------------------------------------------------- tests only (C1) */
int waboros_debug_get(waboros_store *s, const waboros_instance *in, waboros_debug *d) {
	const waboros_runtime *rt = waboros_runtime_get();
	memset(d, 0, sizeof *d);
	if (s->heap) {
		Heap *h = s->heap;
		d->heap = h->mem->base;
		d->cap = h->cap, d->lo = h->lo, d->end = h->end;
		d->cursor = rd32(h, CURSOR), d->limit = rd32(h, LIMIT);
		d->committed = h->low;
	}
	d->collections = s->collections, d->roots_calls = s->roots_calls, d->roots_words = s->roots_words;
	d->roots_last = s->roots_last;
	d->exit_record = (uint64_t)(uintptr_t)s->exit;
	d->vstack = (uint64_t)(uintptr_t)s->vstack;
	d->entry_ret = rt ? rt->entry_ret : 0;
	d->entry_saved = rt ? rt->entry_saved : 0;
	d->code = in ? (uint64_t)(uintptr_t)in->mod->code : 0;
	d->host_bridge = in ? in->ctx[W_HOST_BRIDGE] : 0;
	d->lost = s->gc_lost;
	return WABOROS_OK;
}

/* ---------------------------------------------------------------- path 2: a supplied collector (C4) */
static int collector_refused(waboros_module *m, waboros_error *e, const char *msg) {
	waboros_module_free(m);
	memset(e, 0, sizeof *e);
	return fail(e, WABOROS_E_REFUSED, msg);
}

int waboros_engine_set_collector(waboros_engine *g, const uint8_t *wbo, size_t n, waboros_error *e) {
	static const struct {
		const char *name;
		uint32_t np, nr;
		uint8_t t[4];
	} X[4] = {{"begin", 4, 0, {0x7F, 0x7F, 0x7F, 0x7F}}, {"roots", 1, 0, {0x7F}}, {"finish", 0, 1, {0x7F}},
	          {"is_subtype", 2, 1, {0x7E, 0x7E, 0x7F}}};
	static const char HEAP[] = "\nimport 0 \"gc\" \"heap\" memory min=";
	waboros_module *m, *old;
	waboros_sha256 h;
	uint8_t d[32];
	char hex[65];
	const char *imp, *end;
	uint32_t k, i;
	int code;
	memset(e, 0, sizeof *e);
	os_lock(g->lock);
	k = g->collector_used;
	os_unlock(g->lock);
	if (k) return fail(e, WABOROS_E_ARG, "the engine's GC collector is in use: supply it before any store needs it");
	if ((code = waboros_module_load(g, wbo, n, &m, e)) != 0) return code;
	waboros_sha256_init(&h); /* the dump's first line: "header <module_sha256> ..." */
	waboros_sha256_update(&h, waboros_collector_wasm, waboros_collector_wasm_n);
	waboros_sha256_final(&h, d);
	for (k = 0; k < 32; k++) snprintf(hex + 2 * k, 3, "%02x", d[k]);
	if (strncmp(m->dump, "header ", 7) || strncmp(m->dump + 7, hex, 64))
		return collector_refused(m, e, "not the GC collector: module_sha256 differs");
	if (m->heap || m->subtype) /* collector.wasm uses neither: it must never need a collector itself (B2) */
		return collector_refused(m, e, "not the GC collector: it uses the GC heap or a subtype site");
	for (k = 0; k < 4; k++) {
		uint32_t kind, f;
		const Ty *t;
		int ok = !waboros_mod_export(m, X[k].name, strlen(X[k].name), &kind, &f) && kind == WABOROS_EXTERN_FUNC;
		t = ok ? &m->ty[m->ftidx[f]] : NULL;
		ok = ok && t->np == X[k].np && t->nr == X[k].nr;
		for (i = 0; ok && i < X[k].np + X[k].nr; i++) ok = (i < t->np ? t->v[i] : t->w[i - t->np]).k == X[k].t[i];
		if (!ok) {
			char msg[64];
			snprintf(msg, sizeof msg, "not the GC collector: the export %s", X[k].name);
			return collector_refused(m, e, msg);
		}
	}
	imp = strstr(m->dump, HEAP); /* one import, gc.heap, an unshared i32 memory: its dump line */
	end = imp ? strchr(imp + 1, '\n') : NULL;
	if (m->nimports != 1 || !end || end - imp < 16 || strncmp(end - 15, " a64=0 shared=0", 15))
		return collector_refused(m, e, "not the GC collector: its import is not gc.heap, an i32 memory");
	os_lock(g->lock);
	if (g->collector_used) { /* a store took the collector meanwhile */
		waboros_module_unref(m);
		os_unlock(g->lock);
		return fail(e, WABOROS_E_ARG, "the engine's GC collector is in use: supply it before any store needs it");
	}
	old = g->collector;
	g->collector = m;
	if (old) waboros_module_unref(old);
	os_unlock(g->lock);
	return WABOROS_OK;
}
