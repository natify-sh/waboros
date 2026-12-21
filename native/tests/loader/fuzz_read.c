/* S0017 item 9 (step 6c, A7): libFuzzer over `waboros_module_load`, a fresh engine per input so no
 * state (the compiler strings' copies) carries from one input to the next. Seeds: the corpus files
 * tests/cloader/test_corpus.py writes to build/cloader-seeds. Built with -DWABOROS_FUZZ=ON and Clang,
 * CMAKE_C_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all"; guard files register their code with
 * the handler, so run with ASAN_OPTIONS=handle_segv=0. */
#include <stddef.h>
#include <stdint.h>

#include "waboros.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	waboros_engine *g;
	waboros_module *m = NULL;
	waboros_error e;
	if (waboros_engine_new(NULL, &g, &e) != WABOROS_OK) return 0;
	if (waboros_module_load(g, data, size, &m, &e) == WABOROS_OK) waboros_module_free(m);
	waboros_engine_free(g);
	return 0;
}
