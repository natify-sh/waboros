/* Stores, instantiation, linking and calls (S0017 steps 2 and 3a, Linux), after
 * targets/jit/common/instance.py (the oracle): `_StoreStacks`, `Instance`, `JitInstance.__init__`
 * and its libcalls, `Instance.call`, `native_budget`, `Memory`, `Table`, runtime/link.py's import
 * checks and runtime/store.py's one-thread rule. Host functions: step 3b; the GC heap: step 5. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

#define KIB ((uint64_t)1 << 10)
#define GUARD ((uint64_t)1 << 25)                   /* 32 MiB (guard.GUARD) */
#define RESERVATION (((uint64_t)1 << 32) + GUARD)   /* every i32 memory (guard.RESERVATION) */
#define RESERVATION64 ((uint64_t)1 << 32)
#define GROWTH64 ((uint64_t)2 << 30)
#define TAIL64 GUARD
#define MAX_PAGES ((uint64_t)1 << 16)
#define MAX_PAGES64 (((uint64_t)1 << 48) - 1)
#define DEFAULT_BUDGET (512 * KIB)
#define UNKNOWN_STACK_BUDGET (128 * KIB)
#define PLAUSIBLE_STACK ((uint64_t)1 << 30)
#define VSTACK_BYTES ((uint64_t)1 << 20)
#define TABLE_LIMIT 10000000u
#define M32 0xFFFFFFFFu
#define V128 0x7B
#define S_INTERRUPT 12
#define S_HOST 13
#define S_EXCEPTION 14

static int fail(waboros_error *e, int code, const char *msg) {
	e->code = code;
	waboros_cpy(e->msg, sizeof e->msg, msg);
	return code;
}
static uint64_t addr(const void *p) { return (uint64_t)(uintptr_t)p; }

/* guard.LOST with the reason of a broken chain, into `out` (200 bytes: the reason gets 60 and a cut
 * one keeps the closing parenthesis); 0 when the chain is intact */
static int lost(char *out) {
	static const char P[] = "the guard-page fault handler no longer receives SIGSEGV: guard-mode code cannot run "
	                        "(S0006 Q1); compile with WABOROS_JIT_BOUNDS=explicit (";
	size_t k = sizeof P - 1;
	if (!os_guard_broken(out + k, 200 - k - 1)) return 0;
	memcpy(out, P, k);
	k += strlen(out + k);
	out[k] = ')';
	out[k + 1] = 0;
	return 1;
}

/* ---------------------------------------------------------------- the one-thread rule (store.py) */
static int claim(waboros_store *s, int *took) {
	uint64_t me = os_thread_id();
	int ok = 1;
	*took = 0;
	os_lock(s->eng->lock); /* the first claim is atomic */
	if (!s->has_owner) {
		s->owner = me;
		s->has_owner = *took = 1;
	} else if (s->owner != me) {
		ok = 0;
	}
	os_unlock(s->eng->lock);
	return ok;
}
static void release(waboros_store *s, int took) { /* a claim outside an entry ends with it */
	if (took && !s->entered) {
		os_lock(s->eng->lock);
		s->has_owner = 0;
		os_unlock(s->eng->lock);
	}
}

/* ---------------------------------------------------------------- the store */
int waboros_store_new(waboros_engine *g, const waboros_store_config *c, waboros_store **out, waboros_error *e) {
	waboros_store *s = (waboros_store *)calloc(1, sizeof *s);
	memset(e, 0, sizeof *e);
	*out = NULL;
	if (!s) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	s->eng = g;
	s->max_wasm_stack = c && c->max_wasm_stack ? c->max_wasm_stack : DEFAULT_BUDGET;
	s->vbytes = c && c->vstack_bytes ? c->vstack_bytes : VSTACK_BYTES;
	s->lock = os_lock_new();
	s->vstack = (uint8_t *)os_reserve(s->vbytes);
	if (!s->lock || !s->vstack || os_commit(s->vstack, s->vbytes)) {
		waboros_store_free(s);
		return fail(e, WABOROS_E_RESOURCE, "out of memory (the value stack)");
	}
	s->vtop = addr(s->vstack) + s->vbytes;
	s->vsp = addr(s->vstack);
	*out = s;
	return WABOROS_OK;
}

static void inst_free(waboros_instance *in) {
	waboros_module *m = in->mod;
	uint32_t i;
	for (i = m->nmimp; in->mems && i < m->nmems; i++)
		if (in->mems[i]) {
			if (in->mems[i]->gslot) os_guard_remove(1, in->mems[i]->gslot - 1); /* before the unmap */
			if (in->mems[i]->base) os_unmap(in->mems[i]->base, in->mems[i]->res);
			free(in->mems[i]->users.u);
			free(in->mems[i]);
		}
	for (i = m->ntimp; in->tabs && i < m->ntables; i++)
		if (in->tabs[i]) {
			free(in->tabs[i]->buf);
			free(in->tabs[i]->users.u);
			free(in->tabs[i]);
		}
	for (i = 0; in->items && i < m->nelems; i++) free(in->items[i]);
	free(in->mems);
	free(in->tabs);
	free(in->gaddr);
	free(in->fimp);
	free(in->items);
	free(in->nitems);
	free(in->ddrop);
	os_lock(m->eng->lock);
	waboros_module_unref(m);
	os_unlock(m->eng->lock);
	free(in);
}

void waboros_store_free(waboros_store *s) {
	size_t i;
	if (!s) return;
	for (i = 0; i < s->ninst; i++) inst_free(s->inst[i]);
	if (s->coll) inst_free(s->coll);
	gc_heap_free(s); /* after every user of its memory */
	free(s->hw);
	free(s->hk);
	free(s->hmap);
	free(s->hfree);
	free(s->xmap);
	free(s->xfree);
	free(s->wvsp);
	free(s->pay);
	free(s->inst);
	free(s->hosts);
	for (i = 0; i < s->nhfn; i++) free(s->hfn[i].v);
	free(s->hfn);
	os_unmap(s->vstack, s->vbytes);
	os_lock_free(s->lock);
	free(s);
}

void waboros_store_interrupt(waboros_store *s) { /* any thread: an aligned 64-bit store */
	size_t i;
	os_lock(s->lock);
	for (i = 0; i < s->ninst; i++) ((volatile uint64_t *)s->inst[i]->ctx)[W_INTERRUPT] = 1;
	os_unlock(s->lock);
}

/* ---------------------------------------------------------------- ids (per engine, from 1) */
/* `type_id`: equal for equivalent types of every module of the engine; its declared supertype's id
 * is kept for `func_subtype` (0: out of memory) */
uint64_t waboros_type_id(waboros_module *m, uint32_t ti) {
	waboros_engine *g = m->eng;
	const uint8_t *k = m->b + m->keys_at + 32 * (uint64_t)ti;
	uint64_t id = 0, sup = 0;
	size_t i;
	if (m->ty[ti].super >= 0 && !(sup = waboros_type_id(m, (uint32_t)m->ty[ti].super))) return 0;
	os_lock(g->lock);
	for (i = 0; i < g->nkeys && !id; i++)
		if (!memcmp(g->keys[i], k, 32)) id = i + 1;
	if (!id) {
		if (g->nkeys == g->capkeys) {
			size_t cap = g->capkeys ? 2 * g->capkeys : 64;
			uint8_t(*q)[32] = (uint8_t(*)[32])realloc(g->keys, cap * 32);
			uint64_t *u = q ? (uint64_t *)realloc(g->supers, cap * 8) : NULL;
			if (q) g->keys = q;
			if (!u) {
				os_unlock(g->lock);
				return 0;
			}
			g->supers = u;
			g->capkeys = cap;
		}
		g->supers[g->nkeys] = sup;
		memcpy(g->keys[g->nkeys++], k, 32);
		id = g->nkeys;
	}
	os_unlock(g->lock);
	return id;
}

/* ---------------------------------------------------------------- the module's index spaces */
static uint32_t slots_of(const VT *v, uint32_t n) {
	uint32_t i, k = 0;
	for (i = 0; i < n; i++) k += v[i].k == V128 ? 2 : 1;
	return k;
}
uint32_t waboros_func_offset(const waboros_module *m, uint32_t f) { /* its C entry in .text */
	return waboros_ld32(m->b + m->funcs_at + 8 * (uint64_t)(f - m->nfimp) + 4);
}
static int64_t record_of(const waboros_module *m, uint32_t f) { /* its position in `records`, -1 */
	uint32_t lo = 0, hi = m->nrecs;
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2, v = waboros_ld32(m->b + m->recs_at + 4 * (uint64_t)mid);
		if (v == f) return mid;
		if (v < f) lo = mid + 1;
		else hi = mid;
	}
	return -1;
}

/* ---------------------------------------------------------------- constant expressions */
/* JitInstance._const: the operations in order over a stack of 128-bit values; the reader checked
 * them. A status: an allocation (`_gc_op`, gc.c) never collects, and may trap or run out of memory. */
static int cexpr(waboros_instance *in, uint64_t at, V *out, waboros_error *e) {
	waboros_module *m = in->mod;
	const uint8_t *p = m->b + at + 4, *end = p + waboros_ld32(m->b + at);
	V *st = (V *)malloc(((size_t)(end - p) / 2 + 1) * sizeof(V));
	size_t sp = 0;
	if (!st) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	while (p < end) {
		uint32_t op = (uint32_t)p[0] | (uint32_t)p[1] << 8;
		V v = {0, 0};
		p += 2;
		if (op == 0x41 || op == 0x43) {
			v.lo = waboros_ld32(p);
			p += 4;
		} else if (op == 0x42 || op == 0x44) {
			v.lo = waboros_ld64(p);
			p += 8;
		} else if (op == 0xFD0C) {
			v.lo = waboros_ld64(p);
			v.hi = waboros_ld64(p + 8);
			p += 16;
		} else if (op == 0x23) {
			uint32_t g = waboros_ld32(p);
			p += 4;
			v.lo = in->gaddr[g][0];
			if (m->gtype[g].k == V128) v.hi = in->gaddr[g][1];
		} else if (op == 0xD2) {
			int64_t r = record_of(m, waboros_ld32(p));
			p += 4;
			v.lo = addr(&in->ctx[in->w_rec + RECORD * (uint64_t)r]);
		} else if (op == 0xD0) {
			/* null: 0 */
		} else if ((op >= 0x6A && op <= 0x6C) || (op >= 0x7C && op <= 0x7E)) {
			uint64_t y = st[--sp].lo, x = st[--sp].lo, k = op < 0x70 ? op - 0x6A : op - 0x7C;
			v.lo = k == 0 ? x + y : k == 1 ? x - y : x * y;
			if (op < 0x70) v.lo &= M32;
		} else if (op == 0xFB1C) { /* ref.i31 */
			v.lo = (st[--sp].lo << 1 | 1) & M32;
		} else if (op == 0xFB1A || op == 0xFB1B) { /* the conversions keep the word */
			v = st[--sp];
		} else { /* struct.new(_default), array.new(_default, _fixed): the reader allowed no other */
			uint32_t ti = waboros_ld32(p), n;
			int code;
			p += 4;
			if (op == 0xFB08) {
				n = waboros_ld32(p);
				p += 4;
			} else {
				n = op == 0xFB00 ? m->ty[ti].np : op == 0xFB06 ? 2 : op == 0xFB07 ? 1 : 0;
			}
			sp -= n;
			if ((code = gc_cexpr(in, op, ti, st + sp, n, &v.lo, e)) != 0) {
				free(st);
				return code;
			}
		}
		st[sp++] = v;
	}
	*out = st[0];
	free(st);
	return 0;
}

/* ---------------------------------------------------------------- calls */
/* instance.py `native_budget`: never more than half the stack left below sp; 128 KiB when the
 * bounds are unknown or implausible */
static uint64_t native_budget(waboros_store *s, uint64_t sp) {
	uint64_t b = s->max_wasm_stack;
	if (!s->bounds_read) { /* the owner is fixed from the first entry on: its thread's bounds */
		s->bounds_ok = os_stack_bounds(&s->stack_lo, &s->stack_hi);
		s->bounds_read = 1;
	}
	if (!s->bounds_ok || !(sp > s->stack_lo && sp - s->stack_lo <= PLAUSIBLE_STACK))
		return b < UNKNOWN_STACK_BUDGET ? b : UNKNOWN_STACK_BUDGET;
	return b < (sp - s->stack_lo) / 2 ? b : (sp - s->stack_lo) / 2;
}

static int status_error(waboros_store *s, waboros_instance *in, int32_t st, waboros_error *e) {
	uint32_t u = (uint32_t)st;
	if (u == S_HOST) { /* A8: the text is handed out and cleared */
		fail(e, WABOROS_E_HOST, s->msg[0] ? s->msg : "host function returned status 13");
		s->msg[0] = 0;
		return WABOROS_E_HOST;
	}
	if (u == S_INTERRUPT) {
		if (in && s->active == 1) { /* the outermost JIT entry consumes every request made so far; a
		                               host function called directly (`in` NULL) never does */
			size_t i;
			os_lock(s->lock);
			for (i = 0; i < s->ninst; i++) ((volatile uint64_t *)s->inst[i]->ctx)[W_INTERRUPT] = 0;
			os_unlock(s->lock);
		}
		return fail(e, WABOROS_E_INTERRUPT, "interrupt");
	}
	if (u == S_EXCEPTION) return gc_uncaught(s, e); /* read at once, before any wasm runs (C2) */
	if ((u >= 1 && u <= 10) || (u >= 16 && u <= 18)) { /* the oracle's TrapCode: no 11, no 15 */
		e->trap = u;
		return fail(e, WABOROS_E_TRAP, "trap");
	}
	(void)in;
	{
		char t[48];
		snprintf(t, sizeof t, "JIT code returned status %lu", (unsigned long)u);
		return fail(e, WABOROS_E_INTERNAL, t);
	}
}

/* Instance.call: claim, at the outermost entry the stack limit from sp_stub, the value stack, entry */
static int call_func(waboros_store *s, waboros_instance *in, uint32_t f, uint64_t *slots, size_t nslots, waboros_error *e) {
	waboros_module *m = in->mod;
	const Ty *t = &m->ty[m->ftidx[f]];
	uint32_t np = slots_of(t->v, t->np), nr = slots_of(t->w, t->nr), n = np > nr ? np : nr;
	const waboros_runtime *rt = waboros_runtime_get();
	uint32_t active = s->active, depth = s->depth;
	uint64_t frame;
	int32_t st;
	int took, code = WABOROS_OK;
	if (nslots < n) return fail(e, WABOROS_E_ARG, "fewer slots than the arguments or the results");
	if (!rt) return fail(e, WABOROS_E_INTERNAL, "no runtime entry for this host (S0017 steps 6-8)");
	if (!claim(s, &took)) return fail(e, WABOROS_E_THREAD, "a store is used from one thread only");
	s->entered = 1;
	s->depth++;
	if (s->guard && lost(e->msg)) { /* any entry may reach guard code; after `entered`, as Instance.call */
		code = e->code = WABOROS_E_GUARD;
		goto out;
	}
	if (s->active == 0) { /* no JIT frame below, whatever the store's depth */
		uint64_t sp, lim;
		size_t i;
		s->vsp = addr(s->vstack);
		if (waboros_enter(rt->entry, in->ctx, (uint64_t *)(uintptr_t)s->vsp, rt->sp_stub)) {
			code = fail(e, WABOROS_E_INTERNAL, "stack-pointer stub failed");
			goto out;
		}
		sp = *(uint64_t *)(uintptr_t)s->vsp;
		lim = sp - native_budget(s, sp);
		if (lim != s->nlimit) { /* every context: call_indirect switches between them */
			s->nlimit = lim;
			for (i = 0; i < s->ninst; i++) s->inst[i]->ctx[W_NSTACK_LIMIT] = lim;
			if (s->coll) s->coll->ctx[W_NSTACK_LIMIT] = lim; /* is_subtype runs on its own context */
		}
	}
	s->active++;
	frame = s->vsp;
	if (8 * (uint64_t)n > s->vtop - frame) {
		e->trap = 5;
		code = fail(e, WABOROS_E_TRAP, "call stack exhausted");
		goto out;
	}
	memcpy((void *)(uintptr_t)frame, slots, 8 * (size_t)np);
	st = waboros_enter(rt->entry, in->ctx, (uint64_t *)(uintptr_t)frame, addr(in->mod->code) + waboros_func_offset(m, f));
	if (st) code = status_error(s, in, st, e);
	else memcpy(slots, (void *)(uintptr_t)frame, 8 * (size_t)nr);
out:
	s->active = active;
	s->depth = depth;
	(void)took;
	return code;
}

/* the collector's calls (gc.c): a nested entry, no lost-store check (`Instance.call`) */
int waboros_call_inst(waboros_store *s, waboros_instance *in, uint32_t f, uint64_t *slots, size_t nslots, waboros_error *e) {
	return call_func(s, in, f, slots, nslots, e);
}

/* a function import's origin (resolved at instantiation: one step) */
static Fn origin(waboros_instance *in, uint32_t f) {
	Fn o;
	o.in = in;
	o.f = f;
	if (f < in->mod->nfimp) o = in->fimp[f];
	return o;
}

/* ---------------------------------------------------------------- references at the API */
/* both under the one-thread rule: another thread gets 0 / NULL and changes nothing */
/* ---------------------------------------------------------------- host values (`_host_word`) */
/* the min-heap of free slots, shared by the host values and gc.c's handles (`heapq`) */
void waboros_minheap_push(size_t *h, size_t *n, size_t v) {
	size_t k = (*n)++;
	while (k && h[(k - 1) / 2] > v) {
		h[k] = h[(k - 1) / 2];
		k = (k - 1) / 2;
	}
	h[k] = v;
}
size_t waboros_minheap_pop(size_t *h, size_t *n) {
	size_t top = h[0], last = h[--*n], k = 0;
	for (;;) {
		size_t c = 2 * k + 1;
		if (c >= *n) break;
		if (c + 1 < *n && h[c + 1] < h[c]) c++;
		if (h[c] >= last) break;
		h[k] = h[c];
		k = c;
	}
	if (*n) h[k] = last;
	return top;
}

/* the pointer -> number map, the shape of gc.c's handle map: u32 slots (number, 0 empty), linear
 * probing, at most half full, backward-shift deletion */
#define MIX 0x9E3779B97F4A7C15u
static size_t xslot(const void *p, size_t cap) { return (size_t)(((uint64_t)(uintptr_t)p * MIX) >> 32) & (cap - 1); }
static size_t xfind(const waboros_store *s, const void *p) {
	size_t i = xslot(p, s->xcap);
	while (s->xmap[i] && s->hosts[s->xmap[i] - 1] != p) i = (i + 1) & (s->xcap - 1);
	return i;
}
static int xrehash(waboros_store *s, size_t cap) {
	uint32_t *q = (uint32_t *)calloc(cap, 4);
	size_t i;
	if (!q) return -1;
	free(s->xmap);
	s->xmap = q;
	s->xcap = cap;
	for (i = 0; i < s->nhosts; i++)
		if (s->hosts[i]) s->xmap[xfind(s, s->hosts[i])] = (uint32_t)(i + 1);
	return 0;
}
void waboros_host_release(waboros_store *s, size_t k) {
	size_t i = xfind(s, s->hosts[k]), j, m = s->xcap - 1;
	s->xmap[i] = 0;
	for (j = (i + 1) & m; s->xmap[j]; j = (j + 1) & m) {
		size_t h = xslot(s->hosts[s->xmap[j] - 1], s->xcap); /* its home: moved back unless in (i, j] */
		if (i <= j ? (h <= i || h > j) : (h <= i && h > j)) {
			s->xmap[i] = s->xmap[j];
			s->xmap[j] = 0;
			i = j;
		}
	}
	s->hosts[k] = NULL;
	waboros_minheap_push(s->xfree, &s->nxfree, k);
}

uint64_t waboros_extern_word(waboros_store *s, void *host) { /* `_host_word`: one number per value */
	size_t i, live;
	uint64_t w = 0;
	int took;
	if (!host || !claim(s, &took)) return 0;
	live = s->nhosts - s->nxfree;
	if (s->xcap && (i = s->xmap[xfind(s, host)]) != 0) {
		w = (uint64_t)i << 2 | 2;
	} else if (2 * (live + 1) > s->xcap && xrehash(s, s->xcap ? 2 * s->xcap : 64)) {
		/* no memory: 0 */
	} else if (s->nxfree) { /* the lowest freed number first */
		i = waboros_minheap_pop(s->xfree, &s->nxfree);
		s->hosts[i] = host;
		s->xmap[xfind(s, host)] = (uint32_t)(i + 1);
		w = (uint64_t)(i + 1) << 2 | 2;
	} else if (s->nhosts < ((size_t)1 << 30) - 1) { /* a host word fits a 4-byte field */
		if (s->nhosts == s->caphosts) { /* the values and the free heap grow together */
			size_t cap = s->caphosts ? 2 * s->caphosts : 16;
			void **q = (void **)realloc(s->hosts, cap * sizeof *q);
			size_t *f;
			if (q) s->hosts = q;
			f = q ? (size_t *)realloc(s->xfree, cap * sizeof *f) : NULL;
			if (f) {
				s->xfree = f;
				s->caphosts = cap;
			}
		}
		if (s->nhosts < s->caphosts) {
			s->hosts[s->nhosts++] = host;
			s->xmap[xfind(s, host)] = (uint32_t)s->nhosts;
			w = (uint64_t)s->nhosts << 2 | 2;
		}
	}
	release(s, took);
	return w;
}

static void *host_of(waboros_store *s, uint64_t w) { /* the owner's thread */
	uint64_t h = w >> 2;
	return (w & 3) == 2 && h >= 1 && h <= s->nhosts ? s->hosts[h - 1] : NULL;
}

void *waboros_extern_host(waboros_store *s, uint64_t w) {
	void *p;
	int took;
	if (!claim(s, &took)) return NULL;
	p = host_of(s, w);
	release(s, took);
	return p;
}

static int is_record(waboros_store *s, uint64_t v) { /* a function record of an instance of the store */
	size_t i;
	for (i = 0; i < s->ninst; i++) {
		waboros_instance *in = s->inst[i];
		uint64_t lo = addr(&in->ctx[in->w_rec]), n = RECORD * 8 * (uint64_t)in->mod->nrecs;
		if (v >= lo && v - lo < n && (v - lo) % (RECORD * 8) == 0) return 1;
	}
	return 0;
}

static int func_subtype(waboros_engine *g, uint64_t q, uint64_t t) { /* instance.py `func_subtype` */
	int ok = 0;
	os_lock(g->lock);
	while (q && q <= g->nkeys && !ok) {
		ok = q == t;
		q = g->supers[q - 1];
	}
	os_unlock(g->lock);
	return ok;
}

/* types.top: the hierarchy of heap type `heap` of m (H_FUNC, H_EXTERN, H_EXN or H_ANY) */
int waboros_top(const waboros_module *m, int32_t heap) {
	if (heap >= 0) return m->ty[heap].kind == 0 ? H_FUNC : H_ANY;
	if (heap == H_FUNC || heap == H_NOFUNC) return H_FUNC;
	if (heap == H_EXTERN || heap == H_NOEXTERN) return H_EXTERN;
	if (heap == H_EXN || heap == H_NOEXN) return H_EXN;
	return H_ANY;
}

/* `_StoreStacks.to_raw`: reference value `v` at the API for type `t` of module `m` (NULL: a host
 * function's type, func or extern) -> its word in `*w`: 1; 0 when it does not match; -1 when the
 * check needed a type record that could not be written. A handle (n << 2, step 5) gives its
 * object's word. */
static int ref_in(waboros_store *s, waboros_module *m, VT t, uint64_t v, uint64_t *w) {
	int32_t h = t.heap;
	int hier = m ? waboros_top(m, h) : h == H_FUNC ? H_FUNC : H_EXTERN;
	*w = v;
	if (!v) return t.nullable;
	if (h == H_NOFUNC || h == H_NOEXTERN || h == H_NONE || h == H_NOEXN) return 0;
	if (hier == H_FUNC) {
		if (!is_record(s, v)) return 0;
		return h < 0 || func_subtype(m->eng, ((const uint64_t *)(uintptr_t)v)[1], waboros_type_id(m, (uint32_t)h));
	}
	if ((v & 3) == 2) return hier != H_EXN && (hier == H_EXTERN || h == H_ANY) && host_of(s, v) != NULL;
	if (v & 1) return hier == H_ANY && (h == H_ANY || h == H_EQ || h == H_I31) && v <= M32;
	if (!m) { /* a host function's externref: a handle of a GC value too (C7) */
		int k = s->heap ? waboros_ref_kind(s, v) : -1;
		return k >= 0 && k != WABOROS_REF_EXN;
	}
	return s->heap ? gc_from_handle(s, m, h, v, w) : 0;
}

/* the reference results of a wasm function or the arguments of a host import: words -> their API
 * form (`from_raw`: handles); a status, as `waboros_call` returns it */
static int refs_out(waboros_store *s, const waboros_module *m, const VT *t, uint32_t n, uint64_t *slots, waboros_error *e) {
	uint32_t i, k = 0;
	for (i = 0; i < n; k += t[i].k == V128 ? 2 : 1, i++) {
		int r;
		if (t[i].k != 0 || !slots[k]) continue;
		if ((r = gc_to_api(s, waboros_top(m, t[i].heap), slots[k], &slots[k])) == -1)
			return fail(e, WABOROS_E_INTERNAL, "JIT code returned a word that is no reference of this store");
		if (r) return fail(e, WABOROS_E_RESOURCE, "out of memory (a handle)");
	}
	return WABOROS_OK;
}

/* A host function's call ("Host calls (D75)" steps 3-5, A8, A11): the text cleared, f called, on
 * status 0 each reference result checked as `to_raw` (and, for wasm, `m` not NULL, made its word)
 * and i32/f32 results masked (slots stay zero-extended); a status outside 0, 1-10, 12, 13, 16-18
 * becomes 13. `h` is a copy: f may add host functions to the store. `m`: the module of `rs` (an
 * importer's type), NULL for the host's own (a direct call: the results stay in their API form). */
static int32_t host_run(waboros_store *s, Host h, waboros_module *m, const VT *rs, uint32_t nr, uint64_t *slots) {
	uint32_t i, k = 0;
	int32_t st;
	char t[64];
	s->msg[0] = 0;
	st = h.fn(h.env, slots);
	if (st == 0) {
		for (i = 0; i < nr; k += rs[i].k == V128 ? 2 : 1, i++) {
			int r = rs[i].k == 0 ? ref_in(s, m, rs[i], slots[k], m ? &slots[k] : &(uint64_t){0}) : 1;
			if (r <= 0) {
				waboros_cpy(s->msg, sizeof s->msg, r ? "out of memory (a GC type record)" : "a host function's reference result does not match its type");
				return S_HOST;
			}
			if (rs[i].k == 0x7F || rs[i].k == 0x7D) slots[k] &= M32;
		}
		return 0;
	}
	if ((st >= 1 && st <= 10) || st == S_INTERRUPT || st == S_HOST || (st >= 16 && st <= 18)) return st;
	snprintf(t, sizeof t, "host function returned status %ld", (long)st);
	waboros_cpy(s->msg, sizeof s->msg, t);
	return S_HOST;
}

/* an exported host import, or a host extern, called by the host: the function itself, as
 * `JitInstance.call` (claimed by the caller) */
static int call_host(waboros_store *s, uint32_t hi, uint64_t *slots, size_t nslots, waboros_error *e) {
	Host h = s->hfn[hi];
	uint32_t np = slots_of(h.v, h.np), nr = slots_of(h.v + h.np, h.nr), depth = s->depth;
	int32_t st;
	if (nslots < (np > nr ? np : nr)) return fail(e, WABOROS_E_ARG, "fewer slots than the arguments or the results");
	s->entered = 1;
	s->depth++;
	st = host_run(s, h, NULL, h.v + h.np, h.nr, slots);
	s->depth = depth;
	if (!st) return WABOROS_OK;
	return status_error(s, NULL, st, e);
}

int waboros_call(waboros_store *s, const waboros_extern *fn, uint64_t *slots, size_t nslots, waboros_error *e) {
	Fn o;
	const VT *ps;
	uint32_t i, k = 0, np;
	waboros_module *pm;
	int took, code = WABOROS_OK;
	memset(e, 0, sizeof *e);
	if (!fn || fn->kind != WABOROS_EXTERN_FUNC || (fn->inst && (fn->inst->store != s || fn->index >= fn->inst->mod->nfuncs)))
		return fail(e, WABOROS_E_ARG, "not a function of this store");
	if (!claim(s, &took)) return fail(e, WABOROS_E_THREAD, "a store is used from one thread only");
	if (s->gc_lost) { /* D61: nothing runs on a half-moved heap */
		release(s, took);
		return fail(e, WABOROS_E_LOST, GC_LOST);
	}
	o.in = NULL; /* the checks read the store: after the claim */
	o.f = fn->index;
	if (fn->inst) o = origin(fn->inst, fn->index);
	if (!o.in && o.f >= s->nhfn) {
		release(s, took);
		return fail(e, WABOROS_E_ARG, "not a function of this store");
	}
	pm = o.in ? o.in->mod : NULL;
	ps = o.in ? pm->ty[pm->ftidx[o.f]].v : s->hfn[o.f].v;
	np = o.in ? pm->ty[pm->ftidx[o.f]].np : s->hfn[o.f].np;
	s->has_pay = 0; /* the last exception's values are kept until the next call */
	if (nslots < slots_of(ps, np)) code = fail(e, WABOROS_E_ARG, "fewer slots than the arguments or the results");
	for (i = 0; i < np && !code; k += ps[i].k == V128 ? 2 : 1, i++) { /* every reference before anything runs */
		uint64_t w;
		int r = ps[i].k == 0 ? ref_in(s, pm, ps[i], slots[k], &w) : 1;
		if (r < 0) code = fail(e, WABOROS_E_RESOURCE, "out of memory (a GC type record)");
		else if (!r) code = fail(e, WABOROS_E_TYPE, "a reference argument does not match its parameter's type");
	}
	for (i = 0, k = 0; i < np && !code && o.in; k += ps[i].k == V128 ? 2 : 1, i++) /* then their words */
		if (ps[i].k == 0) ref_in(s, pm, ps[i], slots[k], &slots[k]);
	if (!code) code = o.in ? call_func(s, o.in, o.f, slots, nslots, e) : call_host(s, o.f, slots, nslots, e);
	if (!code && o.in) {
		const Ty *t = &pm->ty[pm->ftidx[o.f]];
		code = refs_out(s, pm, t->w, t->nr, slots, e);
	}
	release(s, took); /* no effect once an entry has recorded the owner */
	return code;
}

/* ---------------------------------------------------------------- memories and tables */
int waboros_users_add(Users *u, waboros_instance *in, uint32_t word) {
	if (u->n == u->cap) {
		size_t cap = u->cap ? 2 * u->cap : 4;
		User *q = (User *)realloc(u->u, cap * sizeof *q);
		if (!q) return -1;
		u->u = q;
		u->cap = cap;
	}
	u->u[u->n].in = in;
	u->u[u->n++].word = word;
	return 0;
}
void waboros_mem_words(Mem *me) { /* the base first: no context keeps a stale base under a larger size */
	size_t i;
	for (i = 0; i < me->users.n; i++) {
		uint64_t *c = me->users.u[i].in->ctx + me->users.u[i].word;
		c[0] = addr(me->base);
		c[1] = me->pages << 16;
	}
}
static void tab_words(Tab *t) {
	size_t i;
	for (i = 0; i < t->users.n; i++) {
		uint64_t *c = t->users.u[i].in->ctx + t->users.u[i].word;
		c[0] = addr(t->buf);
		c[1] = t->size;
	}
}
static int is_zero(const uint8_t *p, uint64_t n) {
	uint64_t i;
	for (i = 0; i < n; i++)
		if (p[i]) return 0;
	return 1;
}

/* `Memory.grow`: the old size in pages or ~0; an i64 memory moves when the grow does not fit its
 * reservation (`_move`: a new reservation, the written pages copied, every context rewritten) */
static uint64_t mem_grow(Mem *me, uint64_t delta) {
	uint64_t old = me->pages, nb, size, p;
	uint8_t *base;
	if (old > me->max || delta > me->max - old) return (uint64_t)-1;
	nb = (old + delta) << 16;
	if (!me->a64 || nb <= me->res - TAIL64) {
		if (os_commit(me->base, nb)) return (uint64_t)-1;
		me->pages = old + delta;
		waboros_mem_words(me);
		return old;
	}
	if (nb > (uint64_t)-1 - GROWTH64 - TAIL64) return (uint64_t)-1;
	size = nb + GROWTH64 + TAIL64;
	base = (uint8_t *)os_reserve(size);
	if (!base) return (uint64_t)-1;
	if (os_commit(base, nb)) {
		os_unmap(base, size);
		return (uint64_t)-1;
	}
	for (p = 0; p < old << 16; p += 1 << 16) /* a never-written page costs no memory here */
		if (!is_zero(me->base + p, 1 << 16)) memcpy(base + p, me->base + p, 1 << 16);
	{ /* every context names the new reservation before the old one goes (`_move`) */
		uint8_t *prev = me->base;
		uint64_t prev_n = me->res;
		me->base = base;
		me->res = size;
		me->pages = old + delta;
		waboros_mem_words(me);
		os_unmap(prev, prev_n);
	}
	return old;
}

/* `Table.grow`: the old size or the mask (-1 at the table's width); `*oom` when the elements cannot
 * be reallocated (a host error, as Python's MemoryError) */
static uint64_t tab_grow(Tab *t, uint64_t delta, uint64_t init, int *oom) {
	uint64_t old = t->size, k, *prev = NULL;
	if (old > t->max || delta > t->max - old) return t->mask;
	if (old + delta > t->cap) {
		uint64_t cap = old + delta > 2 * t->cap ? old + delta : 2 * t->cap;
		uint64_t *b = (uint64_t *)calloc((size_t)cap, 8);
		if (!b) {
			*oom = 1;
			return 0;
		}
		memcpy(b, t->buf, 8 * (size_t)old);
		prev = t->buf;
		t->buf = b;
		t->cap = cap;
	}
	for (k = old; k < old + delta; k++) t->buf[k] = init;
	t->size = old + delta;
	tab_words(t); /* every context names the new elements before the old ones go */
	free(prev);
	return old;
}

/* ---------------------------------------------------------------- the libcalls (D72) */
/* The runtime services in the slots as the compiler wrote them, immediates after the operands
 * (ARTIFACT.md part 3): JitInstance's _table_grow ... _data_drop. The status: 0 or a trap code. */
static int32_t libcall(waboros_instance *in, uint32_t j, uint64_t *a) {
	waboros_module *m = in->mod;
	waboros_store *s = in->store;
	int many = m->nmems > 1, oom = 0;
	if (j == 0 || j == 4) { /* memory.grow [delta, mem], memory.init [d, s, n, seg, mem] */
		uint64_t mi = j == 0 ? (many ? a[1] : 0) : (many ? a[4] : 0);
		Mem *me;
		if (mi >= m->nmems || (j == 4 && a[3] >= m->ndatas)) goto bad;
		me = in->mems[mi];
		if (j == 0) {
			uint64_t r = mem_grow(me, a[0]);
			a[0] = me->a64 ? r : r & M32;
		} else {
			const Data *d = &m->datas[a[3]];
			uint64_t len = in->ddrop[a[3]] ? 0 : d->len, size = me->pages << 16;
			if (a[2] > len || a[1] > len - a[2] || a[2] > size || a[0] > size - a[2]) return 2;
			memcpy(me->base + a[0], m->b + d->at + a[1], (size_t)a[2]);
		}
		return 0;
	}
	if (j == 1 || j == 2) { /* table.grow [init, delta, t], table.init [d, s, n, seg, t] */
		uint64_t ti = j == 1 ? a[2] : a[4];
		Tab *t;
		if (ti >= m->ntables || (j == 2 && a[3] >= m->nelems)) goto bad;
		t = in->tabs[ti];
		if (j == 1) {
			a[0] = tab_grow(t, a[1], a[0], &oom);
			if (oom) {
				waboros_cpy(s->msg, sizeof s->msg, "out of memory (table.grow)");
				return S_HOST;
			}
		} else {
			uint64_t len = in->nitems[a[3]];
			if (a[2] > len || a[1] > len - a[2] || a[2] > t->size || a[0] > t->size - a[2]) return 9;
			memcpy(t->buf + a[0], in->items[a[3]] + a[1], 8 * (size_t)a[2]);
		}
		return 0;
	}
	if (j == 3 && a[0] < m->nelems) { /* elem.drop [seg] */
		in->nitems[a[0]] = 0;
		return 0;
	}
	if (j == 5 && a[0] < m->ndatas) { /* data.drop [seg] */
		in->ddrop[a[0]] = 1;
		return 0;
	}
bad:
	waboros_cpy(s->msg, sizeof s->msg, "JIT code called a runtime service this instance does not provide");
	return S_HOST;
}

/* ---------------------------------------------------------------- host calls (D75) */
/* Every import and libcall word holds this function ("Host calls (D75)"). The nested-entry rule:
 * an entry during the call starts above its slots. The status is written last (D34). An import
 * word is reached only through the module's host thunk, which the import's record names only for
 * a host function: an import from another instance has the origin's record and is called through
 * it (D32), so its word is never called; reached anyway, it gets "invalid word". */
static int push_frame(waboros_store *s, uint64_t v) { /* check mode: `walk_vsp.append` */
	if (s->nwvsp == s->capwvsp) {
		size_t cap = s->capwvsp ? 2 * s->capwvsp : 16;
		uint64_t *q = (uint64_t *)realloc(s->wvsp, cap * 8);
		if (!q) return -1;
		s->wvsp = q;
		s->capwvsp = cap;
	}
	s->wvsp[s->nwvsp++] = v;
	return 0;
}

static int32_t WABOROS_HOSTCALL dispatch(uint64_t *ctx, uint64_t *slots, uint32_t word) {
	static const uint8_t N[LIBCALLS] = {1, 3, 5, 1, 4, 1};             /* max(arguments, results) */
	static const uint8_t G[GC_SERVICES - 1] = {1, 4, 4, 4, 6, 6, 6}; /* the same, the GC group */
	waboros_instance *in = (waboros_instance *)(void *)((uint8_t *)ctx - offsetof(waboros_instance, ctx));
	waboros_store *s = in->store;
	waboros_module *m = in->mod;
	uint64_t saved = s->vsp;
	size_t depth = s->nwvsp;
	int32_t st = S_HOST;
	uint32_t kind = 0, j = 0, n = 0; /* 1 a libcall, 2 a GC service, 3 a host import */
	const Ty *t = NULL;
	waboros_error e;
	int mine = word < in->nwords && ctx[word] == (uint64_t)(uintptr_t)dispatch; /* a corrupt word reads nothing */
	if (mine && word >= in->w_lib && word < in->w_lib + LIBCALLS) {
		kind = 1, j = word - in->w_lib;
		n = N[j] + (uint32_t)((j == 0 || j == 4) && m->nmems > 1);
	} else if (mine && in->w_svc && word >= in->w_svc && word < in->w_svc + GC_SERVICES - 1) {
		kind = 2, j = word - in->w_svc, n = G[j];
	} else if (mine && word >= in->w_imp && word < in->w_imp + m->nfimp && !in->fimp[word - in->w_imp].in) {
		uint32_t np, nr; /* a host import, through the importer's type (`_host`, `_ref_host`) */
		kind = 3, j = word - in->w_imp;
		t = &m->ty[m->ftidx[j]];
		np = slots_of(t->v, t->np), nr = slots_of(t->w, t->nr);
		n = np > nr ? np : nr;
	}
	if (!kind) {
		waboros_cpy(s->msg, sizeof s->msg, "host call with an invalid word");
	} else if (s->eng->walk_check && gc_walk_check(s, addr(slots))) {
		/* check mode (`_checked`): 13 with the walk's reason, in s->msg */
	} else if (s->eng->walk_check && push_frame(s, addr(slots) + 8 * (uint64_t)n)) { /* a nested entry's frame */
		waboros_cpy(s->msg, sizeof s->msg, "out of memory (the walk check)");
	} else {
		s->vsp = addr(slots) + 8 * (uint64_t)n;
		if (kind == 1) {
			st = libcall(in, j, slots);
		} else if (kind == 2) {
			st = gc_service(in, j, slots);
		} else if (refs_out(s, m, t->v, t->np, slots, &e)) { /* the reference arguments in their API form (C7) */
			waboros_cpy(s->msg, sizeof s->msg, e.msg);
		} else {
			st = host_run(s, s->hfn[in->fimp[j].f], m, t->w, t->nr, slots);
		}
	}
	s->nwvsp = depth;
	if (st == 0 && s->guard && lost(s->msg)) st = S_HOST; /* back into guard code (B4) */
	if (st == 0 && s->gc_lost) { /* a host caught a failed collection: wasm must not resume (D61, step 7) */
		waboros_cpy(s->msg, sizeof s->msg, GC_LOST);
		st = S_HOST;
	}
	s->vsp = saved;
	ctx[W_HOST_ERROR] = (uint64_t)(uint32_t)st; /* the last action (D34) */
	return 0;
}

/* ---------------------------------------------------------------- linking (runtime/link.py) */
static const uint8_t *keys(const waboros_module *m) { return m->b + m->keys_at; }
static int vt_eq(const waboros_module *a, VT x, const waboros_module *b, VT y) { /* valtype_key */
	if (x.k != y.k) return 0;
	if (x.k) return 1;
	if (x.nullable != y.nullable) return 0;
	if (x.heap < 0 || y.heap < 0) return x.heap == y.heap;
	return !memcmp(keys(a) + 32 * (uint64_t)x.heap, keys(b) + 32 * (uint64_t)y.heap, 32);
}
static int vt_fits(const waboros_module *a, VT x, const waboros_module *b, VT y) { /* types.match */
	if (x.k || y.k) return x.k == y.k;
	if (x.nullable && !y.nullable) return 0;
	return waboros_heap_sub(a->ty, keys(a), x.heap, b->ty, keys(b), y.heap);
}
/* imports in order: the kind, the store, then the exporter's declared type against the import's
 * (a function: a subtype; a global: covariant when immutable, equal when mutable; a table: equal),
 * the address type, and the origin's current size and declared maximum against the limits */
static int link(waboros_store *s, waboros_module *m, const waboros_extern *im, waboros_error *e) {
	uint32_t i, n[5] = {0, 0, 0, 0, 0};
	for (i = 0; i < m->nimports; i++) {
		uint32_t k = m->ikind[i], j = n[k]++, xi = im[i].index;
		waboros_instance *src = im[i].inst;
		const waboros_module *sm;
		const Lim *l;
		uint32_t count[5];
		int ok;
		if (!src) { /* a host function of this store: its type exactly the import's (A3) */
			const Host *h = im[i].kind == WABOROS_EXTERN_FUNC && k == WABOROS_EXTERN_FUNC && xi < s->nhfn ? &s->hfn[xi] : NULL;
			const Ty *t = h ? &m->ty[m->ftidx[j]] : NULL; /* j counts function imports only here */
			uint32_t q;
			ok = h && h->np == t->np && h->nr == t->nr;
			for (q = 0; ok && q < t->np + t->nr; q++) {
				VT a = q < t->np ? t->v[q] : t->w[q - t->np], b = h->v[q];
				ok = a.k == b.k && (a.k || (a.nullable == b.nullable && a.heap == b.heap));
			}
			if (!ok) return fail(e, WABOROS_E_LINK, "incompatible import type");
			continue;
		}
		if (src->store != s) return fail(e, WABOROS_E_LINK, "an import of another store");
		sm = src->mod;
		count[0] = sm->nfuncs, count[1] = sm->ntables, count[2] = sm->nmems, count[3] = sm->nglobals, count[4] = sm->ntags;
		if (im[i].kind != k || xi >= count[k]) return fail(e, WABOROS_E_LINK, "incompatible import type");
		if (k == WABOROS_EXTERN_FUNC) {
			ok = waboros_heap_sub(sm->ty, keys(sm), (int32_t)sm->ftidx[xi], m->ty, keys(m), (int32_t)m->ftidx[j]);
		} else if (k == WABOROS_EXTERN_TABLE) {
			const Tab *t = src->tabs[xi];
			l = &m->tlim[j];
			ok = vt_eq(sm, sm->ttype[xi], m, m->ttype[j]) && sm->tlim[xi].a64 == l->a64 && t->size >= l->min &&
			     (!l->has_max || (t->has_max && t->declared <= l->max));
		} else if (k == WABOROS_EXTERN_MEMORY) {
			const Mem *me = src->mems[xi];
			l = &m->mlim[j];
			ok = sm->mlim[xi].a64 == l->a64 && me->pages >= l->min &&
			     (!l->has_max || (me->has_max && me->declared <= l->max));
		} else if (k == WABOROS_EXTERN_GLOBAL) {
			VT g = sm->gtype[xi], w = m->gtype[j];
			ok = g.mut == w.mut && (g.mut ? vt_eq(sm, g, m, w) : vt_fits(sm, g, m, w));
		} else {
			ok = !memcmp(keys(sm) + 32 * (uint64_t)sm->tagty[xi], keys(m) + 32 * (uint64_t)m->tagty[j], 32);
		}
		if (!ok) return fail(e, WABOROS_E_LINK, "incompatible import type");
	}
	return WABOROS_OK;
}

/* ---------------------------------------------------------------- instantiation */
/* hi * 2^64 + lo in decimal: Python's numbers in a resource message never wrap (A12) */
static void dec128(char *out, uint64_t hi, uint64_t lo) {
	uint32_t w[4];
	char d[48];
	int n = 0, i;
	w[0] = (uint32_t)(hi >> 32), w[1] = (uint32_t)hi, w[2] = (uint32_t)(lo >> 32), w[3] = (uint32_t)lo;
	do { /* divide the four 32-bit limbs by 10, high first */
		uint64_t r = 0;
		for (i = 0; i < 4; i++) {
			uint64_t x = r << 32 | w[i];
			w[i] = (uint32_t)(x / 10);
			r = x % 10;
		}
		d[n++] = (char)('0' + r);
	} while (w[0] | w[1] | w[2] | w[3]);
	for (i = 0; i < n; i++) out[i] = d[n - 1 - i];
	out[n] = 0;
}

static int mem_new(Mem **out, const Lim *l, waboros_error *e) {
	Mem *me = (Mem *)calloc(1, sizeof *me);
	uint64_t size, hi = 0;
	char t[96], num[48];
	*out = me;
	if (!me) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	me->pages = l->min;
	me->a64 = l->a64;
	me->declared = l->max;
	me->has_max = l->has_max;
	if (!l->a64) {
		size = RESERVATION;
		me->max = l->max < MAX_PAGES ? l->max : MAX_PAGES;
	} else {
		uint64_t b = l->min << 16;
		if (l->min > MAX_PAGES64) {
			snprintf(t, sizeof t, "memory minimum size of %llu pages exceeds memory limits", (unsigned long long)l->min);
			return fail(e, WABOROS_E_RESOURCE, t);
		}
		size = (b <= RESERVATION64 ? RESERVATION64 : b + GROWTH64) + TAIL64; /* wraps near 2^48 pages */
		hi = b > RESERVATION64 && b > (uint64_t)-1 - GROWTH64 - TAIL64;
		me->max = l->max < MAX_PAGES64 ? l->max : MAX_PAGES64;
	}
	me->base = hi ? NULL : (uint8_t *)os_reserve(size);
	if (me->base) me->res = size;
	if (!me->base || os_commit(me->base, l->min << 16)) {
		dec128(num, hi, size);
		snprintf(t, sizeof t, "failed to reserve %s bytes", num);
		return fail(e, WABOROS_E_RESOURCE, t);
	}
	return 0;
}

static int tab_new(Tab **out, const Lim *l, uint64_t init, waboros_error *e) {
	Tab *t = (Tab *)calloc(1, sizeof *t);
	uint64_t k;
	char m[96], num[48];
	*out = t;
	if (!t) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	t->size = l->min;
	t->declared = l->max;
	t->has_max = l->has_max;
	t->max = l->has_max ? l->max : M32;
	if (t->max > TABLE_LIMIT) t->max = TABLE_LIMIT;
	t->mask = l->a64 ? (uint64_t)-1 : M32;
	t->cap = l->min ? l->min : 1;
	t->buf = l->min <= ((uint64_t)-1 >> 4) ? (uint64_t *)calloc((size_t)t->cap, 8) : NULL;
	if (!t->buf) { /* Python's text, which test_huge_table_minimum_is_out_of_memory compares (A12) */
		dec128(num, l->min >> 61, l->min << 3); /* 8 * min */
		snprintf(m, sizeof m, "out of memory (failed to allocate %s bytes)", num);
		return fail(e, WABOROS_E_RESOURCE, m);
	}
	for (k = 0; init && k < l->min; k++) t->buf[k] = init;
	return 0;
}

/* JitInstance.__init__'s order: imports, memories, records, signatures, tags, globals, tables,
 * every element segment's items, active elements, active data, the start function */
static int instantiate(waboros_store *s, waboros_module *m, waboros_instance *in, const waboros_extern *im, int hidden,
                       waboros_error *e) {
	const Copy *cp = m->copy;
	uint64_t *ctx = in->ctx, w;
	uint32_t i, r, n[5] = {0, 0, 0, 0, 0};
	V v;
	ctx[W_HOST_BRIDGE] = addr(cp->exec) + cp->rel[0];
	ctx[W_TAIL_SWITCH] = addr(cp->exec) + cp->rel[1];
	ctx[W_EXCEPTION] = addr(&s->exn);
	ctx[W_EXIT_RECORD] = addr(s->exit);
	ctx[W_NSTACK_LIMIT] = s->nlimit;
	ctx[W_VSTACK_LIMIT] = s->vtop;
	if (hidden) in->mems[0] = s->heap->mem; /* the collector: its one import is the heap (gc.heap) */
	for (i = 0; i < m->nimports && !hidden; i++) { /* the exporters' objects (link checked them) */
		uint32_t k = m->ikind[i], j = n[k]++, xi = im[i].index;
		waboros_instance *src = im[i].inst;
		if (k == WABOROS_EXTERN_FUNC) {
			in->fimp[j].in = NULL; /* a host function */
			in->fimp[j].f = xi;
			if (src) in->fimp[j] = origin(src, xi);
		}
		else if (k == WABOROS_EXTERN_TABLE) in->tabs[j] = src->tabs[xi];
		else if (k == WABOROS_EXTERN_MEMORY) in->mems[j] = src->mems[xi];
		else if (k == WABOROS_EXTERN_GLOBAL) in->gaddr[j] = src->gaddr[xi];
		else ctx[in->w_tag + j] = src->ctx[src->w_tag + xi]; /* the exporter's identity */
	}
	for (i = 0; i < m->nfimp; i++) ctx[in->w_imp + i] = (uint64_t)(uintptr_t)dispatch;
	for (i = 0; i < LIBCALLS; i++) ctx[in->w_lib + i] = (uint64_t)(uintptr_t)dispatch; /* 6-9 stay 0 (D58) */
	for (i = 0; in->w_svc && i < GC_SERVICES - 1; i++) ctx[in->w_svc + i] = (uint64_t)(uintptr_t)dispatch; /* 7 stays 0 */
	for (i = m->nmimp; i < m->nmems; i++)
		if (mem_new(&in->mems[i], &m->mlim[i], e)) return e->code;
	for (i = 0; i < m->nmems; i++) {
		ctx[W_FIRST_VAR + 2 * i] = addr(in->mems[i]->base);
		ctx[W_FIRST_VAR + 2 * i + 1] = in->mems[i]->pages << 16;
		if (waboros_users_add(&in->mems[i]->users, in, W_FIRST_VAR + 2 * i)) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	if (m->heap) { /* the store's GC heap, as the memory after the declared ones (S0013) */
		uint32_t hw = W_FIRST_VAR + 2 * m->nmems;
		if (!s->heap && gc_heap_new(s, e)) return e->code;
		ctx[hw] = addr(s->heap->mem->base);
		ctx[hw + 1] = s->heap->mem->pages << 16;
		if (waboros_users_add(&s->heap->mem->users, in, hw)) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	if (m->flags & 1) { /* before any of its code can run (S0006): its i32 memories, imported ones too */
		for (i = 0; i <= m->nmems; i++) { /* the heap's reservation last (B3) */
			Mem *me = i < m->nmems ? in->mems[i] : m->heap ? s->heap->mem : NULL;
			if (!me) continue;
			int64_t slot;
			if (me->a64 || me->gslot) continue; /* an i64 memory has no fault point and may move (S0009) */
			if ((slot = os_guard_add(1, addr(me->base), addr(me->base) + me->res, NULL, 0)) < 0)
				return fail(e, WABOROS_E_RESOURCE, "out of memory (the guard registry)");
			me->gslot = slot + 1;
		}
		s->guard = 1;
	}
	if (gc_instance(in, e)) return e->code; /* RTT words, records, IS_SUBTYPE: before any code runs */
	for (r = 0; r < m->nrecs; r++) { /* {C entry, type id, context}; an import's: its origin's (D32) */
		uint32_t f = waboros_ld32(m->b + m->recs_at + 4 * (uint64_t)r);
		Fn o = origin(in, f);
		uint64_t *x = &ctx[in->w_rec + RECORD * (uint64_t)r];
		if (o.in) {
			x[0] = addr(o.in->mod->code) + waboros_func_offset(o.in->mod, o.f);
			x[1] = waboros_type_id(o.in->mod, o.in->mod->ftidx[o.f]);
			x[2] = addr(o.in->ctx);
		} else { /* a host function: the module's thunk calls its import word through the bridge */
			x[0] = addr(m->code) + waboros_ld32(m->b + m->thunks_at + 4 * (uint64_t)f);
			x[1] = waboros_type_id(m, m->ftidx[f]);
			x[2] = addr(ctx);
		}
		if (!x[1]) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	for (i = 0; i < m->nsigs; i++)
		if (!(ctx[in->w_sig + i] = waboros_type_id(m, waboros_ld32(m->b + m->sigs_at + 4 * (uint64_t)i))))
			return fail(e, WABOROS_E_RESOURCE, "out of memory");
	os_lock(m->eng->lock);
	for (i = n[WABOROS_EXTERN_TAG]; i < m->ntags; i++) ctx[in->w_tag + i] = ++m->eng->next_tag;
	os_unlock(m->eng->lock);
	for (i = 0, w = in->w_glob; i < m->nglobals; i++) { /* an imported one: the address of its word */
		if (i < m->ngimp) {
			ctx[w++] = addr(in->gaddr[i]);
			continue;
		}
		in->gaddr[i] = &ctx[w];
		if (cexpr(in, m->ginit_at[i], &v, e)) return e->code;
		ctx[w] = m->gtype[i].k == 0x7F || m->gtype[i].k == 0x7D ? v.lo & M32 : v.lo;
		if (m->gtype[i].k == V128) ctx[++w] = v.hi;
		w++;
	}
	for (i = m->ntimp; i < m->ntables; i++) {
		V init = {0, 0};
		if (m->tinit_at[i] && cexpr(in, m->tinit_at[i], &init, e)) return e->code;
		if (tab_new(&in->tabs[i], &m->tlim[i], init.lo, e)) return e->code;
		in->tabs[i]->refs = m->ttype[i].k == 0 && waboros_top(m, m->ttype[i].heap) != H_FUNC;
	}
	for (i = 0; i < m->ntables; i++) {
		ctx[in->w_tab + 2 * i] = addr(in->tabs[i]->buf);
		ctx[in->w_tab + 2 * i + 1] = in->tabs[i]->size;
		if (waboros_users_add(&in->tabs[i]->users, in, in->w_tab + 2 * i)) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	for (i = 0; i < m->nelems; i++) { /* every segment's items, as table.init sees them */
		const Elem *el = &m->elems[i];
		uint64_t k, p = el->items_at;
		if (!(in->items[i] = (uint64_t *)malloc(8 * ((size_t)el->n + 1)))) return fail(e, WABOROS_E_RESOURCE, "out of memory");
		for (k = 0; k < el->n; k++) {
			if (el->items == 0) { /* a function index: its record */
				int64_t rr = record_of(m, waboros_ld32(m->b + p));
				in->items[i][k] = addr(&ctx[in->w_rec + RECORD * (uint64_t)rr]);
				p += 4;
			} else {
				if (cexpr(in, p, &v, e)) return e->code;
				in->items[i][k] = v.lo;
				p += 4 + (uint64_t)waboros_ld32(m->b + p);
			}
		}
		in->nitems[i] = el->n;
	}
	for (i = 0; i < m->nelems; i++) { /* active segments in order: bounds, then the writes */
		const Elem *el = &m->elems[i];
		if (el->mode == 0) {
			Tab *t = in->tabs[el->table];
			uint64_t at;
			if (cexpr(in, el->off_at, &v, e)) return e->code;
			at = v.lo & t->mask;
			if (at > t->size || el->n > t->size - at) {
				e->trap = 9;
				return fail(e, WABOROS_E_TRAP, "out of bounds table access");
			}
			memcpy(t->buf + at, in->items[i], 8 * (size_t)el->n);
		}
		if (el->mode != 1) in->nitems[i] = 0; /* active and declarative ones are dropped */
	}
	for (i = 0; i < m->ndatas; i++) { /* active data in order; earlier writes stay */
		const Data *d = &m->datas[i];
		Mem *me;
		uint64_t size;
		if (d->mode != 0) continue;
		me = in->mems[d->mem];
		size = me->pages << 16;
		if (cexpr(in, d->off_at, &v, e)) return e->code;
		if (v.lo > size || d->len > size - v.lo) {
			e->trap = 2;
			return fail(e, WABOROS_E_TRAP, "out of bounds memory access");
		}
		memcpy(me->base + v.lo, m->b + d->at, d->len);
		in->ddrop[i] = 1;
	}
	if (m->start != 0xFFFFFFFFu) {
		uint64_t none[1];
		Fn o = origin(in, m->start);
		return o.in ? call_func(s, o.in, o.f, none, 0, e) : call_host(s, o.f, none, 0, e);
	}
	return WABOROS_OK;
}

int waboros_instantiate(waboros_store *s, waboros_module *m, const waboros_extern *imports, size_t n,
                        waboros_instance **out, waboros_error *e) {
	memset(e, 0, sizeof *e);
	*out = NULL;
	if (n != m->nimports || (n && !imports)) return fail(e, WABOROS_E_LINK, "wrong number of imports");
	if (m->eng != s->eng) return fail(e, WABOROS_E_ARG, "a module of another engine");
	if (s->gc_lost) return fail(e, WABOROS_E_LOST, GC_LOST);
	if (m->heap && !s->eng->has_comp && !s->eng->collector) /* before anything of it is in the store */
		return fail(e, WABOROS_E_NO_COLLECTOR,
		            "module needs the GC collector: none supplied (build without a compiler: supply its AOT file)");
	return waboros_inst_make(s, m, imports, 0, out, e);
}

/* an instance in the store; `hidden`: the collector's (collect._collector), not in the store's
 * array, linked to the heap without a check, its caller already holding the claim */
int waboros_inst_make(waboros_store *s, waboros_module *m, const waboros_extern *imports, int hidden,
                      waboros_instance **out, waboros_error *e) {
	waboros_instance *in;
	uint32_t i, nwide = 0, words;
	uint64_t w_tab, w_glob, w_imp, w_lib, w_sig, w_rec, w_tag, w_svc, w_rtt, w_sub, w_end;
	int took, code, cet = 0;
	*out = NULL;
	if (!waboros_runtime_get()) return fail(e, WABOROS_E_INTERNAL, "no runtime entry for this host (S0017 steps 6-8)");
	if (!claim(s, &took)) return fail(e, WABOROS_E_THREAD, "a store is used from one thread only");
	if (!hidden && link(s, m, imports, e)) {
		release(s, took);
		return e->code;
	}
	/* the layout (context.Layout); `wide`: the defined v128 globals; the heap's two words after
	 * the memories; the GC group after the tags: services, RTT words, the IS_SUBTYPE record */
	for (i = m->ngimp; i < m->nglobals; i++) nwide += m->gtype[i].k == V128;
	/* in 64 bits: each count is below 2^32, so no sum wraps; a context past 2^28 words is refused */
	w_tab = W_FIRST_VAR + 2 * ((uint64_t)m->nmems + m->heap);
	w_glob = w_tab + 2 * (uint64_t)m->ntables;
	w_imp = w_glob + m->nglobals + nwide;
	w_lib = w_imp + m->nfimp;
	w_sig = w_lib + LIBCALL_WORDS;
	w_rec = w_sig + m->nsigs;
	w_tag = w_rec + RECORD * (uint64_t)m->nrecs;
	w_svc = w_tag + m->ntags;
	w_rtt = w_svc + (m->heap ? GC_SERVICES : 0);
	w_sub = w_rtt + (uint64_t)m->nrtts + m->nthrown;
	w_end = w_sub + (m->heap ? RECORD : 0);
	if (w_end > ((uint64_t)1 << 28)) {
		release(s, took);
		return fail(e, WABOROS_E_RESOURCE, "the context is too large");
	}
	words = (uint32_t)(w_end < W_FIRST_VAR + 2 ? W_FIRST_VAR + 2 : w_end);
	in = (waboros_instance *)calloc(1, sizeof *in + 8 * (size_t)words);
	if (!in) {
		release(s, took);
		return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	in->w_tab = (uint32_t)w_tab;
	in->w_glob = (uint32_t)w_glob;
	in->w_imp = (uint32_t)w_imp;
	in->w_lib = (uint32_t)w_lib;
	in->w_sig = (uint32_t)w_sig;
	in->w_rec = (uint32_t)w_rec;
	in->w_tag = (uint32_t)w_tag;
	in->w_svc = m->heap ? (uint32_t)w_svc : 0;
	in->w_rtt = (uint32_t)w_rtt;
	in->w_sub = (uint32_t)w_sub;
	in->nwords = words;
	in->store = s;
	in->mod = m;
	in->mems = (Mem **)calloc(m->nmems + 1, sizeof(Mem *));
	in->tabs = (Tab **)calloc(m->ntables + 1, sizeof(Tab *));
	in->gaddr = (uint64_t **)calloc(m->nglobals + 1, sizeof(uint64_t *));
	in->fimp = (Fn *)calloc(m->nfimp + 1, sizeof(Fn));
	in->items = (uint64_t **)calloc(m->nelems + 1, sizeof(uint64_t *));
	in->nitems = (uint64_t *)calloc(m->nelems + 1, sizeof(uint64_t));
	in->ddrop = (uint8_t *)calloc(m->ndatas + 1, 1);
	os_lock(m->eng->lock); /* the module's code: mapped at its first instantiation, shared */
	if (!m->code) m->code = os_exec_map(m->b + m->text_at, m->code_n, &m->code_mapped);
	if (m->code && (m->flags & 1) && !m->gslot) { /* its fault map, before any of it runs */
		int64_t slot = os_guard_add(0, addr(m->code), addr(m->code) + m->code_n, m->b + m->traps_at, m->ntraps);
		if (slot < 0) {
			os_unmap(m->code, m->code_mapped);
			m->code = NULL;
			cet = slot == -2; /* Decision 12 (5): its own error, not "out of memory" */
		} else {
			m->gslot = slot + 1;
		}
	}
	m->users++;
	code = !m->code;
	os_unlock(m->eng->lock);
	os_lock(s->lock);
	if (hidden) {
		/* the collector is never in the array: no interrupt or walk reaches it */
	} else if (s->ninst == s->capinst) {
		size_t cap = s->capinst ? 2 * s->capinst : 8;
		waboros_instance **q = (waboros_instance **)realloc(s->inst, cap * sizeof *q);
		if (q) {
			s->inst = q;
			s->capinst = cap;
		}
	}
	if (hidden) {
	} else if (s->ninst < s->capinst) {
		s->inst[s->ninst++] = in; /* in the store before any of it runs */
	} else {
		code = 1;
	}
	os_unlock(s->lock);
	if (code || !in->mems || !in->tabs || !in->gaddr || !in->fimp || !in->items || !in->nitems || !in->ddrop) {
		os_lock(s->lock); /* out of the array before it is freed: waboros_store_interrupt walks it */
		if (s->ninst && s->inst[s->ninst - 1] == in) s->ninst--;
		os_unlock(s->lock);
		inst_free(in);
		release(s, took);
		return fail(e, WABOROS_E_RESOURCE, cet ? "SetProcessDynamicEHContinuationTargets refused the resume addresses" : "out of memory");
	}
	code = instantiate(s, m, in, imports, hidden, e);
	if (code && hidden) { /* not in the array: out of the heap's users, then freed */
		Users *u = &s->heap->mem->users;
		size_t k, j = 0;
		for (k = 0; k < u->n; k++)
			if (u->u[k].in != in) u->u[j++] = u->u[k];
		u->n = j;
		inst_free(in);
	}
	release(s, took);
	if (code == WABOROS_OK) *out = in;
	return code;
}

int waboros_mod_export(const waboros_module *m, const char *name, size_t len, uint32_t *kind, uint32_t *idx) {
	const uint8_t *p = m->b + m->exports_at;
	uint32_t i;
	for (i = 0; i < m->nexports; i++) {
		uint32_t n = waboros_ld32(p);
		if (n == len && !memcmp(p + 4, name, len)) {
			*kind = p[4 + n];
			*idx = waboros_ld32(p + 5 + n);
			return WABOROS_OK;
		}
		p += 9 + (uint64_t)n;
	}
	return WABOROS_E_ARG;
}

uint32_t waboros_module_flags(const waboros_module *m) { return m->flags; }

size_t waboros_module_import_count(const waboros_module *m) { return m->nimports; }

int waboros_module_import(const waboros_module *m, size_t i, const char **module, size_t *module_len, const char **name,
                          size_t *name_len, uint32_t *kind, waboros_error *e) {
	const uint8_t *p;
	uint32_t ml;
	memset(e, 0, sizeof *e);
	if (i >= m->nimports) return fail(e, WABOROS_E_ARG, "no such import");
	p = m->b + m->iat[i];
	ml = waboros_ld32(p);
	*module = (const char *)p + 4;
	*module_len = ml;
	*name_len = waboros_ld32(p + 4 + ml);
	*name = (const char *)p + 8 + ml;
	*kind = m->ikind[i];
	return WABOROS_OK;
}

int waboros_module_export_func(const waboros_module *m, const char *name, waboros_functype *ft, uint8_t *types,
                               size_t cap, waboros_error *e) {
	uint32_t kind, f, i;
	const Ty *t;
	memset(e, 0, sizeof *e);
	if (waboros_mod_export(m, name, strlen(name), &kind, &f) || kind != WABOROS_EXTERN_FUNC || f >= m->nfuncs)
		return fail(e, WABOROS_E_ARG, "no function export of that name");
	t = &m->ty[m->ftidx[f]];
	ft->nparams = t->np;
	ft->nresults = t->nr;
	ft->types = types;
	if (cap < (uint64_t)t->np + t->nr) return fail(e, WABOROS_E_ARG, "the function type has more values than `cap` holds");
	for (i = 0; i < t->np + t->nr; i++) {
		const VT *v = i < t->np ? &t->v[i] : &t->w[i - t->np];
		int top = v->k ? 0 : waboros_top(m, v->heap);
		if (v->k) types[i] = v->k;
		else if (top == H_FUNC) types[i] = 0x70;
		else if (top == H_EXTERN) types[i] = 0x6F;
		else return fail(e, WABOROS_E_TYPE, "a value type outside the host type bytes");
	}
	return WABOROS_OK;
}

int waboros_export(waboros_instance *in, const char *name, size_t len, waboros_extern *x) {
	if (waboros_mod_export(in->mod, name, len, &x->kind, &x->index)) return WABOROS_E_ARG;
	x->inst = in;
	return WABOROS_OK;
}

int waboros_global_get(waboros_store *s, const waboros_extern *x, uint64_t *v) {
	waboros_instance *in = x->inst;
	if (x->kind != WABOROS_EXTERN_GLOBAL || !in || in->store != s || x->index >= in->mod->nglobals) return WABOROS_E_ARG;
	if (s->gc_lost) return WABOROS_E_LOST;
	v[0] = in->gaddr[x->index][0];
	if (in->mod->gtype[x->index].k == V128) v[1] = in->gaddr[x->index][1];
	if (in->mod->gtype[x->index].k == 0 && v[0]) { /* a reference: its API form (a handle) */
		int r = gc_to_api(s, waboros_top(in->mod, in->mod->gtype[x->index].heap), v[0], &v[0]);
		if (r) return r == -1 ? WABOROS_E_INTERNAL : WABOROS_E_RESOURCE;
	}
	return WABOROS_OK;
}

/* ---------------------------------------------------------------- host functions and host-side operations */
static int host_vt(uint8_t b, VT *v) {
	memset(v, 0, sizeof *v);
	if (b == 0x7F || b == 0x7E || b == 0x7D || b == 0x7C || b == V128) {
		v->k = b;
		return 1;
	}
	v->nullable = 1;
	v->heap = b == 0x70 ? H_FUNC : H_EXTERN;
	return b == 0x70 || b == 0x6F;
}

int waboros_host_func(waboros_store *s, waboros_host_fn fn, void *env, const waboros_functype *ft, waboros_extern *x,
                      waboros_error *e) {
	uint32_t i, n;
	VT *v;
	int took;
	memset(e, 0, sizeof *e);
	if (!fn || !ft || !x || (ft->nparams + (uint64_t)ft->nresults && !ft->types) || ft->nparams > 1000000 || ft->nresults > 1000000)
		return fail(e, WABOROS_E_ARG, "no function or a bad type");
	n = ft->nparams + ft->nresults;
	if (!(v = (VT *)calloc(n + 1, sizeof *v))) return fail(e, WABOROS_E_RESOURCE, "out of memory");
	for (i = 0; i < n; i++)
		if (!host_vt(ft->types[i], &v[i])) {
			free(v);
			return fail(e, WABOROS_E_ARG, "a type byte that is no number type, funcref or externref");
		}
	if (!claim(s, &took)) {
		free(v);
		return fail(e, WABOROS_E_THREAD, "a store is used from one thread only");
	}
	if (s->nhfn == s->caphfn) {
		size_t cap = s->caphfn ? 2 * s->caphfn : 8;
		Host *q = (Host *)realloc(s->hfn, cap * sizeof *q);
		if (q) {
			s->hfn = q;
			s->caphfn = cap;
		}
	}
	if (s->nhfn == s->caphfn) {
		release(s, took);
		free(v);
		return fail(e, WABOROS_E_RESOURCE, "out of memory");
	}
	s->hfn[s->nhfn].fn = fn;
	s->hfn[s->nhfn].env = env;
	s->hfn[s->nhfn].np = ft->nparams;
	s->hfn[s->nhfn].nr = ft->nresults;
	s->hfn[s->nhfn].v = v;
	x->kind = WABOROS_EXTERN_FUNC;
	x->index = (uint32_t)s->nhfn++;
	x->inst = NULL;
	release(s, took);
	return WABOROS_OK;
}

/* only the store's owner thread (a host function runs there); another thread's call is ignored */
void waboros_host_message(waboros_store *s, const char *msg) {
	int mine;
	os_lock(s->eng->lock);
	mine = s->has_owner && s->owner == os_thread_id();
	os_unlock(s->eng->lock);
	if (mine) waboros_cpy(s->msg, sizeof s->msg, msg);
}

static int host_op(waboros_store *s, const waboros_extern *x, uint32_t kind, int *took, waboros_error *e) {
	uint32_t n;
	memset(e, 0, sizeof *e);
	if (!x || x->kind != kind || !x->inst || x->inst->store != s) return fail(e, WABOROS_E_ARG, "not an extern of this store");
	n = kind == WABOROS_EXTERN_MEMORY ? x->inst->mod->nmems : x->inst->mod->ntables;
	if (x->index >= n) return fail(e, WABOROS_E_ARG, "not an extern of this store");
	if (!claim(s, took)) return fail(e, WABOROS_E_THREAD, "a store is used from one thread only");
	return WABOROS_OK;
}

int waboros_memory_grow(waboros_store *s, const waboros_extern *x, uint64_t delta, uint64_t *old, waboros_error *e) {
	int took, code = host_op(s, x, WABOROS_EXTERN_MEMORY, &took, e);
	Mem *me;
	uint64_t r;
	if (code) return code;
	me = x->inst->mems[x->index];
	r = mem_grow(me, delta);
	*old = me->a64 ? r : r & M32;
	release(s, took);
	return WABOROS_OK;
}

int waboros_table_grow(waboros_store *s, const waboros_extern *x, uint64_t delta, uint64_t init, uint64_t *old,
                       waboros_error *e) {
	int took, oom = 0, r, code = host_op(s, x, WABOROS_EXTERN_TABLE, &took, e);
	if (code) return code;
	if (s->gc_lost) {
		release(s, took);
		return fail(e, WABOROS_E_LOST, GC_LOST);
	}
	r = ref_in(s, x->inst->mod, x->inst->mod->ttype[x->index], init, &init);
	if (r < 0)
		code = fail(e, WABOROS_E_RESOURCE, "out of memory (a GC type record)");
	else if (!r)
		code = fail(e, WABOROS_E_TYPE, "the initial value does not match the table's type");
	else
		*old = tab_grow(x->inst->tabs[x->index], delta, init, &oom);
	if (oom) code = fail(e, WABOROS_E_RESOURCE, "out of memory (table.grow)");
	release(s, took);
	return code;
}

int waboros_memory_data(waboros_store *s, const waboros_extern *x, uint8_t **base, uint64_t *size) {
	waboros_error e;
	int took, code = host_op(s, x, WABOROS_EXTERN_MEMORY, &took, &e);
	if (code) return code;
	*base = x->inst->mems[x->index]->base;
	*size = x->inst->mems[x->index]->pages << 16;
	release(s, took);
	return WABOROS_OK;
}

#if !WABOROS_WITH_GC
/* ---------------------------------------------------------------- a build without GC (gc.c absent) */
/* No file with the heap loads (C5), so no instance has the heap, a GC service word, an object or an
 * exception object; the API answers "none" (C6). The walk lives in gc.c: WABOROS_JIT_WALK_CHECK
 * checks nothing here. */
int gc_heap_new(waboros_store *s, waboros_error *e) {
	(void)s;
	return fail(e, WABOROS_E_NO_GC_BUILD, "built without GC");
}
void gc_heap_free(waboros_store *s) { (void)s; }
int gc_instance(waboros_instance *in, waboros_error *e) {
	(void)in, (void)e;
	return WABOROS_OK;
}
int gc_cexpr(waboros_instance *in, uint32_t op, uint32_t ti, const V *a, uint32_t n, uint64_t *out, waboros_error *e) {
	(void)in, (void)op, (void)ti, (void)a, (void)n, (void)out;
	return fail(e, WABOROS_E_NO_GC_BUILD, "built without GC");
}
int32_t gc_service(waboros_instance *in, uint32_t j, uint64_t *a) {
	(void)j, (void)a;
	WB_MSG(in->store, "built without GC");
	return S_HOST;
}
int gc_uncaught(waboros_store *s, waboros_error *e) {
	(void)s;
	return fail(e, WABOROS_E_INTERNAL, "JIT code returned status 14 without an exception");
}
int gc_to_api(waboros_store *s, int hier, uint64_t w, uint64_t *v) { /* a host word or a record */
	(void)s, (void)hier;
	*v = w;
	return 0;
}
int gc_from_handle(waboros_store *s, const waboros_module *m, int32_t heap, uint64_t v, uint64_t *w) {
	(void)s, (void)m, (void)heap, (void)v, (void)w;
	return 0;
}
int gc_walk_check(waboros_store *s, uint64_t slots) {
	(void)s, (void)slots;
	return 0;
}
uint64_t waboros_rooted(waboros_store *s, uint64_t v) { return (void)s, (void)v, 0; }
int waboros_ref_kind(waboros_store *s, uint64_t v) { return (void)s, (void)v, -1; }
void waboros_ref_release(waboros_store *s, uint64_t v) { (void)s, (void)v; }
int waboros_exception_payload(waboros_store *s, uint64_t *slots, size_t n) {
	(void)s, (void)slots, (void)n;
	return WABOROS_E_ARG;
}
int waboros_engine_set_collector(waboros_engine *g, const uint8_t *wbo, size_t n, waboros_error *e) {
	(void)g, (void)wbo, (void)n;
	memset(e, 0, sizeof *e);
	return fail(e, WABOROS_E_NO_GC_BUILD, "built without GC");
}
int waboros_debug_get(waboros_store *s, const waboros_instance *in, waboros_debug *d) {
	memset(d, 0, sizeof *d);
	d->exit_record = addr(s->exit);
	d->vstack = addr(s->vstack);
	d->code = in ? addr(in->mod->code) : 0;
	d->host_bridge = in ? in->ctx[W_HOST_BRIDGE] : 0;
	return WABOROS_OK;
}
#endif
