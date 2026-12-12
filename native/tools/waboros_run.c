/* waboros_run (S0017): the program over the loader. Step 1: --version, --dump FILE and
 * --check FILE... (the reader only). Step 6b (A1): the run mode, `waboros_run FILE.wbo EXPORT [ARGS...]
 * [--wiring] [--collector F.wbo] [--expect-trap N] [--guard]`; on Windows since step 8a. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 199309L /* clock_gettime under -std=c99 */
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> /* QueryPerformanceCounter */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <float.h>
#include <time.h>

#include "waboros.h"

static uint8_t *slurp(const char *path, size_t *n) {
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	size_t cap = 0;
	*n = 0;
	if (!f) return NULL;
	for (;;) {
		uint8_t *q;
		size_t got;
		if (*n == cap) {
			cap = cap ? cap * 2 : 1 << 16;
			if (!(q = (uint8_t *)realloc(b, cap))) { free(b); fclose(f); return NULL; }
			b = q;
		}
		got = fread(b + *n, 1, cap - *n, f);
		*n += got;
		if (got == 0) break;
	}
	if (ferror(f)) { free(b); fclose(f); return NULL; }
	fclose(f);
	return b;
}

/* load one file: 0 = accepted, 1 = refused (a clean verdict), 2 = unreadable or an internal failure */
static int load(waboros_engine *g, const char *path, int dump) {
	size_t n, dn = 0;
	uint8_t *b = slurp(path, &n);
	waboros_module *m = NULL;
	waboros_error e;
	int st;
	if (!b) {
		fprintf(stderr, "%s: cannot read\n", path);
		return 2;
	}
	st = waboros_module_load(g, b, n, &m, &e);
	free(b);
	if (st == WABOROS_OK) {
		if (dump) {
			char *t;
			waboros_module_dump(m, NULL, &dn);
			t = (char *)malloc(dn + 1);
			dn++;
			if (!t || waboros_module_dump(m, t, &dn) != WABOROS_OK) {
				fprintf(stderr, "%s: cannot print the dump\n", path);
				free(t);
				waboros_module_free(m);
				return 2;
			}
			fwrite(t, 1, dn, stdout);
			free(t);
		} else {
			printf("%s: accepted\n", path);
		}
		waboros_module_free(m);
		return 0;
	}
	printf("%s: %s check=%s section=%s: %s\n", path, st == WABOROS_E_NEEDS_COMPILER ? "needs a compiler" : "refused",
	       e.check, e.section, e.msg);
	return st == WABOROS_E_INTERNAL || st == WABOROS_E_RESOURCE ? 2 : 1;
}

/* ---------------------------------------------------------------- the run mode (A1) */
typedef struct {
	waboros_store *store;
	waboros_extern mem; /* the exported "memory", once instantiated */
	int have_mem;
} Wiring;

static uint64_t now_ms(void) {
#ifdef _WIN32
	LARGE_INTEGER c, f; /* never fail on Windows XP and later; f is fixed at boot */
	uint64_t t, hz;
	QueryPerformanceCounter(&c);
	QueryPerformanceFrequency(&f);
	t = (uint64_t)c.QuadPart;
	hz = (uint64_t)f.QuadPart;
	return t / hz * 1000u + t % hz * 1000u / hz;
#else
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
#endif
}

static int32_t host_millis(void *env, uint64_t *slots) {
	(void)env;
	slots[0] = (uint32_t)now_ms();
	return 0;
}

static int32_t host_print(void *env, uint64_t *slots) {
	Wiring *w = (Wiring *)env;
	uint8_t *base;
	uint64_t size, p = (uint32_t)slots[0], n = (uint32_t)slots[1];
	if (!w->have_mem || waboros_memory_data(w->store, &w->mem, &base, &size) != WABOROS_OK || p + n > size) return 2;
	fwrite(base + p, 1, (size_t)n, stdout);
	return 0;
}

static const char *tname(uint8_t t) {
	return t == 0x7F ? "i32" : t == 0x7E ? "i64" : t == 0x7D ? "f32" : t == 0x7C ? "f64" : t == 0x7B ? "v128"
	       : t == 0x70 ? "funcref" : "externref";
}

static int bad_status(int st) { /* 2: internal or usage; 1: a verdict on the file or the call */
	return st == WABOROS_E_INTERNAL || st == WABOROS_E_RESOURCE || st == WABOROS_E_ARG ? 2 : 1;
}

/* strict numbers: the whole string, no leading space, in range (an i32 may be spelled signed or unsigned) */
static int parse_int(const char *s, int is32, uint64_t *out) {
	char *end;
	if (!*s || *s == ' ' || (*s >= '\t' && *s <= '\r')) return 0;
	errno = 0;
	if (*s == '-') {
		long long v = strtoll(s, &end, 10);
		if (errno || *end || (is32 && v < -2147483648LL)) return 0;
		*out = (uint64_t)v;
	} else {
		unsigned long long v = strtoull(s, &end, 10);
		if (errno || *end || (is32 && v > 0xFFFFFFFFull)) return 0;
		*out = v;
	}
	if (is32) *out = (uint32_t)*out;
	return 1;
}

static int parse_float(const char *s, int is32, uint64_t *out) {
	char *end;
	if (!*s || *s == ' ' || (*s >= '\t' && *s <= '\r')) return 0;
	errno = 0;
	if (is32) {
		float f = strtof(s, &end);
		uint32_t u;
		if (*end || (errno == ERANGE && (f > FLT_MAX || f < -FLT_MAX))) return 0;
		memcpy(&u, &f, 4);
		*out = u;
	} else {
		double d = strtod(s, &end);
		if (*end || (errno == ERANGE && (d > DBL_MAX || d < -DBL_MAX))) return 0;
		memcpy(out, &d, 8);
	}
	return 1;
}

static int run(int argc, char **argv) {
	const char *file = argv[1], *name = argv[2], *collector = NULL;
	const char *args[64];
	int nargs = 0, wiring = 0, guard = 0, expect = -1, i, rc = 2, called = 0;
	size_t n, nimp = 0, nslots, k;
	uint8_t types[256];
	uint8_t *b;
	uint64_t *slots = NULL;
	waboros_engine *g = NULL;
	waboros_module *m = NULL;
	waboros_store *s = NULL;
	waboros_instance *inst = NULL;
	waboros_extern *imps = NULL, fn;
	waboros_functype ft, xt;
	uint8_t tys[3];
	Wiring w;
	waboros_error e;
	int st;

	for (i = 3; i < argc; i++) {
		if (!strcmp(argv[i], "--wiring")) wiring = 1;
		else if (!strcmp(argv[i], "--guard")) guard = 1;
		else if (!strcmp(argv[i], "--collector") && i + 1 < argc) collector = argv[++i];
		else if (!strcmp(argv[i], "--expect-trap") && i + 1 < argc) {
			char *end;
			long v;
			i++;
			errno = 0;
			v = *argv[i] >= '0' && *argv[i] <= '9' ? strtol(argv[i], &end, 10) : 0;
			if (errno || v < 1 || v > 18 || *end) { fprintf(stderr, "waboros_run: --expect-trap takes 1..18\n"); return 2; }
			expect = (int)v;
		}
		else if (nargs < 64) args[nargs++] = argv[i];
		else { fprintf(stderr, "waboros_run: too many arguments\n"); return 2; }
	}
	memset(&w, 0, sizeof w);
	if (waboros_engine_new(NULL, &g, &e) != WABOROS_OK) {
		fprintf(stderr, "waboros_run: no engine: %s\n", e.msg);
		return 2;
	}
	if (collector) {
		if (!(b = slurp(collector, &n))) { fprintf(stderr, "%s: cannot read\n", collector); goto out; }
		st = waboros_engine_set_collector(g, b, n, &e);
		free(b);
		if (st != WABOROS_OK) {
			fprintf(stderr, "%s: status %d: %s\n", collector, st, e.msg);
			rc = bad_status(st);
			goto out;
		}
	}
	if (!(b = slurp(file, &n))) { fprintf(stderr, "%s: cannot read\n", file); goto out; }
	st = waboros_module_load(g, b, n, &m, &e);
	free(b);
	if (st != WABOROS_OK) {
		fprintf(stderr, "%s: status %d check=%s: %s\n", file, st, e.check, e.msg);
		rc = guard ? 2 : bad_status(st);
		goto out;
	}
	if (guard && !(waboros_module_flags(m) & WABOROS_MODULE_BOUNDS_GUARD)) {
		fprintf(stderr, "%s: --guard: not a BOUNDS_GUARD file\n", file);
		goto out;
	}
	if (waboros_module_export_func(m, name, &xt, types, sizeof types, &e) != WABOROS_OK) {
		fprintf(stderr, "%s: no function export \"%s\": %s\n", file, name, e.msg);
		goto out;
	}
	/* the arguments, before anything runs: a usage error is 2 whatever the module does */
	nslots = 2 * ((size_t)xt.nparams + xt.nresults + 2);
	if (!(slots = (uint64_t *)calloc(nslots, sizeof *slots))) goto out;
	for (k = 0, i = 0; i < (int)xt.nparams; i++) {
		uint8_t t = types[i];
		int ok;
		if (i >= nargs) { fprintf(stderr, "waboros_run: %s takes more arguments\n", name); goto out; }
		if (t == 0x7F || t == 0x7E) ok = parse_int(args[i], t == 0x7F, &slots[k]);
		else if (t == 0x7D || t == 0x7C) ok = parse_float(args[i], t == 0x7D, &slots[k]);
		else { fprintf(stderr, "waboros_run: a %s argument is not supported\n", tname(t)); goto out; }
		if (!ok) { fprintf(stderr, "waboros_run: bad %s argument: %s\n", tname(t), args[i]); goto out; }
		k++;
	}
	if (i != nargs) { fprintf(stderr, "waboros_run: %s takes %d arguments\n", name, i); goto out; }
	nimp = waboros_module_import_count(m);
	if (nimp && !wiring) { fprintf(stderr, "waboros_run: the module has imports: only --wiring supplies any\n"); goto out; }
	if (waboros_store_new(g, NULL, &s, &e) != WABOROS_OK) { fprintf(stderr, "store: %s\n", e.msg); goto out; }
	w.store = s;
	if (nimp) {
		imps = (waboros_extern *)calloc(nimp, sizeof *imps);
		if (!imps) goto out;
		for (k = 0; k < nimp; k++) {
			const char *im, *in;
			size_t iml, inl;
			uint32_t kind;
			if (waboros_module_import(m, k, &im, &iml, &in, &inl, &kind, &e) != WABOROS_OK) goto out;
			if (kind == WABOROS_EXTERN_FUNC && iml == 6 && !memcmp(im, "wiring", 6) && inl == 6 && !memcmp(in, "millis", 6)) {
				tys[0] = 0x7F;
				ft.nparams = 0; ft.nresults = 1; ft.types = tys;
				st = waboros_host_func(s, host_millis, NULL, &ft, &imps[k], &e);
			} else if (kind == WABOROS_EXTERN_FUNC && iml == 6 && !memcmp(im, "wiring", 6) && inl == 5 && !memcmp(in, "print", 5)) {
				tys[0] = tys[1] = 0x7F;
				ft.nparams = 2; ft.nresults = 0; ft.types = tys;
				st = waboros_host_func(s, host_print, &w, &ft, &imps[k], &e);
			} else {
				fprintf(stderr, "waboros_run: --wiring has no import for: import %zu \"%.*s\" \"%.*s\"\n", k, (int)iml, im,
				        (int)inl, in);
				goto out;
			}
			if (st != WABOROS_OK) { fprintf(stderr, "host func: %s\n", e.msg); goto out; }
		}
	}
	st = waboros_instantiate(s, m, imps, nimp, &inst, &e);
	if (st != WABOROS_OK) goto failed;
	if (waboros_export(inst, "memory", 6, &w.mem) == WABOROS_OK && w.mem.kind == WABOROS_EXTERN_MEMORY) w.have_mem = 1;
	if (waboros_export(inst, name, strlen(name), &fn) != WABOROS_OK || fn.kind != WABOROS_EXTERN_FUNC) {
		fprintf(stderr, "%s: no function export \"%s\"\n", file, name);
		goto out;
	}
	called = 1;
	st = waboros_call(s, &fn, slots, nslots, &e);
failed:
	if (st != WABOROS_OK) {
		fprintf(stderr, "%s: status %d trap=%u: %s\n", file, st, st == WABOROS_E_TRAP ? e.trap : 0u, e.msg);
		if (st == WABOROS_E_INTERNAL || st == WABOROS_E_RESOURCE) rc = 2;
		else if (expect >= 0) rc = called && st == WABOROS_E_TRAP && (int)e.trap == expect ? 0 : 1; /* the call trapped */
		else rc = bad_status(st);
		goto out;
	}
	if (expect >= 0) { fprintf(stderr, "%s: expected trap %d, none\n", file, expect); rc = 1; goto out; }
	for (k = 0, i = 0; i < (int)xt.nresults; i++, k++) {
		uint8_t t = types[xt.nparams + (uint32_t)i];
		if (t == 0x7F) printf("i32 %d\n", (int)(int32_t)slots[k]);
		else if (t == 0x7E) printf("i64 %lld\n", (long long)slots[k]);
		else if (t == 0x7D) {
			uint32_t u = (uint32_t)slots[k];
			float f;
			memcpy(&f, &u, 4);
			printf("f32 %.9g\n", (double)f);
		} else if (t == 0x7C) {
			double d;
			memcpy(&d, &slots[k], 8);
			printf("f64 %.17g\n", d);
		} else if (t == 0x7B) {
			printf("v128 0x%016llx%016llx\n", (unsigned long long)slots[k + 1], (unsigned long long)slots[k]);
			k++;
		} else {
			printf("%s 0x%llx\n", tname(t), (unsigned long long)slots[k]);
		}
	}
	rc = 0;
out:
	free(slots);
	free(imps);
	if (s) waboros_store_free(s);
	if (m) waboros_module_free(m);
	waboros_engine_free(g);
	fflush(stdout);
	return rc;
}

int main(int argc, char **argv) {
	waboros_engine *g;
	waboros_error e;
	int i, bad = 0;
	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		printf("%s\n", waboros_version());
		return 0;
	}
	if (argc >= 3 && (!strcmp(argv[1], "--dump") || !strcmp(argv[1], "--check"))) {
		if (waboros_engine_new(NULL, &g, &e) != WABOROS_OK) {
			fprintf(stderr, "waboros_run: no engine: %s\n", e.msg);
			return 2;
		}
		/* one engine for every file: a later file of a compiler string meets the copy of the first */
		for (i = 2; i < argc; i++) {
			int r = load(g, argv[i], argv[1][2] == 'd');
			if (r == 2 || (r == 1 && argv[1][2] == 'd' && bad == 0)) bad = r; /* keep the larger status */
		}
		waboros_engine_free(g);
		return bad;
	}
	if (argc >= 3 && strncmp(argv[1], "--", 2) != 0) return run(argc, argv);
	fprintf(stderr, "usage: waboros_run --version | --dump FILE | --check FILE...\n"
	                "       waboros_run FILE.wbo EXPORT [ARGS...] [--wiring] [--collector F.wbo] [--expect-trap N] [--guard]\n");
	return 2;
}
