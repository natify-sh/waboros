/* S0017 step 3b: host functions through `dispatch` (D75), no Python. The committed
 * v1-d75-host-x86_64-explicit-thin.wbo (tests/artifact/data/v1-host.wat) imports env.h (i32 -> i32)
 * and env.k (i64 -> i64); C host functions serve them. Checked: each import reaches its own
 * function and `env`, an i32 result is masked to 32 bits, the paths through the import's record
 * (`f`), a table element (`ind`, the thunk), `return_call` (`tail`) and the memory.grow libcall,
 * the statuses a host returns (3, 11, 14, a private one, 13 with and without a text), a type that is
 * not exactly the import's (A3), a nested call from a host function, and an interrupt. x86-64 SysV,
 * AAPCS64, and (ctest loader_link_win64, S0017 step 6c, A6) x86-64 Win64 on Linux: the loader built
 * with WABOROS_TEST_WIN64 calls the Win64 `entry` and the file's `win64` bridge calls an ms_abi `dispatch`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "waboros.h"
#ifdef WABOROS_TEST_WIN64
#include "internal.h"
#endif

static int bad;
#define CHECK(c)                                                                 \
	do {                                                                         \
		if (!(c)) {                                                              \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);              \
			bad = 1;                                                             \
		}                                                                        \
	} while (0)

typedef struct {
	waboros_store *s;
	waboros_extern g; /* for the nested call */
	int32_t status;   /* what h returns */
	int mode;         /* 0 plain, 1 nested call, 2 interrupt, 3 a text with 13, 4 nested 13 then 13 */
	int calls;
} H;

static int32_t h(void *env, uint64_t *slots) { /* i32 -> i32: x + 1, garbage in the upper half */
	H *e = (H *)env;
	e->calls++;
	if (e->mode == 1 || e->mode == 4) { /* re-enter wasm: k through g, nested */
		uint64_t v[1] = {slots[0]};
		waboros_error err;
		if (waboros_call(e->s, &e->g, v, 1, &err)) return 13; /* no text of its own (A8) */
		slots[0] = v[0];
	} else if (e->mode == 2) {
		waboros_store_interrupt(e->s);
	} else if (e->mode == 3) {
		waboros_host_message(e->s, "boom");
	}
	slots[0] = 0xDEADBEEF00000000ull | (uint32_t)(slots[0] + 1);
	return e->status;
}

static waboros_store *kfail; /* set: k returns 13 with the text "inner" */
static int32_t k(void *env, uint64_t *slots) { /* i64 -> i64: 2x */
	++*(int *)env;
	slots[0] *= 2;
	if (!kfail) return 0;
	waboros_host_message(kfail, "inner");
	return 13;
}

static uint8_t *slurp(const char *path, size_t *n) {
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	long len;
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
	    (b = (uint8_t *)malloc((size_t)len)) && fread(b, 1, (size_t)len, f) == (size_t)len)
		*n = (size_t)len;
	fclose(f);
	return b;
}

static int call(waboros_store *s, waboros_instance *in, const char *name, uint64_t arg, uint64_t *out, waboros_error *e) {
	waboros_extern x;
	uint64_t v[1];
	v[0] = arg;
	if (waboros_export(in, name, strlen(name), &x)) return -1;
	if (waboros_call(s, &x, v, 1, e)) return e->code;
	*out = v[0];
	return 0;
}

int main(int argc, char **argv) {
	static const uint8_t TH[] = {0x7F, 0x7F}, TK[] = {0x7E, 0x7E}, TWRONG[] = {0x7F, 0x7F};
	waboros_functype fth = {1, 1, TH}, ftk = {1, 1, TK}, ftw = {1, 1, TWRONG};
	waboros_engine *g;
	waboros_module *m;
	waboros_store *s;
	waboros_instance *in = NULL;
	waboros_extern im[2], mem;
	waboros_error e;
	H he;
	int kc = 0;
	uint64_t r = 0, size = 0;
	uint8_t *b, *base = NULL;
	size_t n = 0;
	if (argc != 2 || !(b = slurp(argv[1], &n))) {
		fprintf(stderr, "usage: waboros_test_link v1-d75-host-x86_64-explicit-thin.wbo\n");
		return 2;
	}
	CHECK(waboros_engine_new(NULL, &g, &e) == WABOROS_OK);
	CHECK(waboros_module_load(g, b, n, &m, &e) == WABOROS_OK);
	CHECK(waboros_store_new(g, NULL, &s, &e) == WABOROS_OK);
	if (bad) return 1;
	memset(&he, 0, sizeof he);
	he.s = s;
	CHECK(waboros_host_func(s, h, &he, &fth, &im[0], &e) == WABOROS_OK && im[0].inst == NULL);
	CHECK(waboros_host_func(s, k, &kc, &ftw, &im[1], &e) == WABOROS_OK);
	CHECK(waboros_instantiate(s, m, im, 2, &in, &e) == WABOROS_E_LINK); /* env.k is i64 -> i64 (A3) */
	CHECK(waboros_host_func(s, k, &kc, &ftk, &im[1], &e) == WABOROS_OK);
	CHECK(waboros_instantiate(s, m, im, 2, &in, &e) == WABOROS_OK);
#ifdef WABOROS_TEST_WIN64 /* not the SysV build by mistake: endbr64; push rbx; push rsi; push rdi */
	CHECK(waboros_runtime_get() && !memcmp((const void *)waboros_runtime_get()->entry, "\xf3\x0f\x1e\xfa\x53\x56\x57", 7));
#endif
	if (bad || !in) return 1;
	CHECK(call(s, in, "f", 5, &r, &e) == 0 && r == 6 && he.calls == 1); /* masked: the upper half is 0 */
	CHECK(call(s, in, "g", 21, &r, &e) == 0 && r == 42 && kc == 1);
	CHECK(call(s, in, "ind", 6, &r, &e) == 0 && r == 7 && he.calls == 2);  /* the record -> the thunk */
	CHECK(call(s, in, "tail", 7, &r, &e) == 0 && r == 8 && he.calls == 3); /* return_call of a host import */
	CHECK(call(s, in, "grow", 2, &r, &e) == 0 && r == 1);                  /* the memory.grow libcall */
	CHECK(waboros_export(in, "mem", 3, &mem) == WABOROS_OK && waboros_memory_data(s, &mem, &base, &size) == WABOROS_OK);
	CHECK(base && size == 3 << 16);
	CHECK(waboros_memory_grow(s, &mem, 1, &r, &e) == WABOROS_OK && r == 3);
	he.status = 3;
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_TRAP && e.trap == 3);
	he.status = 11; /* no trap of the oracle's TrapCode: 13 */
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "host function returned status 11"));
	he.status = 14; /* a host never throws (S0015) */
	CHECK(call(s, in, "ind", 1, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "host function returned status 14"));
	he.status = 0x10000; /* the private range */
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "host function returned status 65536"));
	he.status = 13;
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "host function returned status 13"));
	he.mode = 3;
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "boom"));
	he.status = 0;
	he.mode = 0;
	CHECK(call(s, in, "f", 1, &r, &e) == 0 && r == 2);
	he.mode = 1; /* h calls g (wasm -> host -> wasm -> host k) and adds 1 */
	CHECK(waboros_export(in, "g", 1, &he.g) == WABOROS_OK);
	CHECK(call(s, in, "f", 10, &r, &e) == 0 && r == 21 && kc == 2);
	he.mode = 4; /* A8: the inner 13's text is handed out once; the outer 13 without one is the default */
	kfail = s;
	CHECK(call(s, in, "f", 10, &r, &e) == WABOROS_E_HOST && !strcmp(e.msg, "host function returned status 13"));
	kfail = NULL;
	he.mode = 2; /* an interrupt made during a host call: `f` has no poll after it, the next call stops */
	CHECK(call(s, in, "f", 1, &r, &e) == 0 && r == 2);
	he.mode = 0;
	CHECK(call(s, in, "f", 1, &r, &e) == WABOROS_E_INTERRUPT);
	CHECK(call(s, in, "f", 1, &r, &e) == 0 && r == 2); /* consumed at the outermost entry */
	waboros_store_free(s);
	waboros_module_free(m);
	waboros_engine_free(g);
	free(b);
	if (!bad) printf("ok\n");
	return bad;
}
