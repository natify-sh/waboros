---
title: The micro-compiler - our JIT core in C over sljit, built to wasm and natively
kind: spec
id: S0020
status: approved
superseded_by:
related: [D17, D23, D26, D35, D36, D39, D48, D54, D59, D60, D66, D67, D68, D70, D71, D73, D74, D75, R3, R4, S0011, S0014, S0015, S0016, S0017, S0019]
owner: maintainer
updated: 2026-12-02
---

# S0020 The micro-compiler: our JIT core in C over sljit, built to wasm and natively

## Summary
ROADMAP "Next" (6), condition (c): the compiler the C loader embeds. It is the one-pass JIT core
of the Python package (`src/waboros/targets/jit/common/`) and the frontend it reads, rewritten in
C99, generating code through a thin C backend interface (the C counterpart of D39) whose main
implementation is sljit. It takes wasm bytes and returns a thin v1 artifact file
([S0014](S0014-artifact-format.md), [S0015](S0015-boundary-convention.md),
[ARTIFACT.md](../ARTIFACT.md)). `jit-sljit` ([S0016](S0016-sljit-on-the-boundary.md), D74) is the
same design with the core still in Python: the micro-compiler is that core moved to C.

This draft records what is already fixed and lays out what is not. Nothing here is approved; the
open questions are the maintainer's ("Next" (6) (c): "discussed with the maintainer when it is
reached, not planned now"). The final freeze of v1 waits on this spec (D73 markers of 2026-11-24).

## Fixed already (not reopened here)
| fact | source |
|---|---|
| Language C (C99, as sljit), build CMake alone (3.21), no Python needed to build | D60; ROADMAP "Next" (6), 2026-11-23; S0017 "CMake" |
| The micro-compilers are our core in C with code generation through sljit, no hand-written port of `jit-x86_64` / `jit-aarch64` | D68 |
| Oracle: behaviour across compilers (spec suite, `spec_diff` both ways, walk check and poison, CoreMark's self check); D35 byte identity within one compiler | D68, D60 marker, D64 item 4 |
| Code generation through our own thin backend interface (C counterpart of D39), `static inline`, so LTO inlining stays; sljit its main implementation; hand-written backends for ISAs sljit lacks (Thumb-1, Xtensa) | D68 marker (maintainer, 2026-11-24); MICRO-COMPILERS.md |
| One set of C sources, built two ways: to wasm (bootstrap, precompiling, cross-compiling on any wasm runtime) and natively, statically embedded in the C loader for its own architecture (x86-64 and aarch64 for now; no compiler `.wbo` for the C loader) | MICRO-COMPILERS.md "The C variant"; ROADMAP "Next" (6) |
| The embedded compiler plugs into the loader through `compiler.h`; its output is a file read by the same strict reader | S0017 "The compiler seam", `native/loader/compiler.h` |
| A loader built without the compiler runs AOT files cross-compiled by the wasm build; the GC collector is compiled like any module or supplied as an AOT file | S0017 "The GC collector: three builds" |
| The Python package stays pure Python (`py3-none-any`) and may carry micro-compilers only as `.wasm` / `.wbo` data | ROADMAP "Next" (6), 2026-11-23 |
| The wasm build: no runtime, no GC, no WASI; MVP + Wasm 2.0 features only; deterministic; reproducible; `compile(in_ptr, in_len) -> (out_ptr, out_len)` plus an allocator | MICRO-COMPILERS.md "Requirements" 1-5 |
| Statically linked by default (one build of core + sljit); sljit not forked, a small patch set over a pinned upstream, upstream proposals first | SLJIT-BACKEND.md "How the micro-compiler is built"; D74 |
| One LIR vocabulary: the IntEnum families of `common/lir.py` become C enums with the same names and values; SIMD selectors stay the wasm opcodes | S0019 "Interface", "C form" |
| D67's pre-pass (frame needs given to `func_begin`) is implemented with the C core, not before | D67, D68 marker |
| Shipped compilers use explicit bounds checks; a host with guard pages may compile a guard variant | MICRO-COMPILERS-SHIPPING.md "Bounds-check mode" |
| An i32 in a frame slot and in a result is zero-extended on every architecture (riscv64 adds `MOV_U32`) | D73 marker of 2026-11-24 |

## Goals / Non-goals
* Goals:
  * `native/micro/`: the core, the frontend and the sljit backend in C99, one library target
    built by CMake for x86-64 and aarch64;
  * the native build behind S0017's `WABOROS_WITH_COMPILER=ON`, through `compiler.h`, so the C
    loader compiles and runs modules with no Python;
  * the wasm build (`x86_64.wasm`, `aarch64.wasm`, or the form Open question 1 chooses) that
    runs on Wasmtime, on our JITs and on `pyc`, and writes files for either architecture from
    any host;
  * both builds of the same sources give identical files for the same input and options (D35
    within one compiler);
  * spec parity with `jit-sljit-<arch>` through files, in both bounds modes, and CoreMark within
    a bound agreed at approval;
  * the D73 final-freeze condition as a command: the loader with the native compiler compiles
    and runs the spec suite; the loader without it runs the wasm build's cross-compiled files and
    the committed files.
* Non-goals:
  * replacing the Python JITs in the package (JIT-AS-WASM.md; D68: "The Python backends stay");
  * riscv64, 32-bit and microcontroller ISAs (D48 amendment of 2026-11-25: riscv64 next, then
    i686/armv7 through sljit, MCUs in v2); the interface keeps room for them;
  * hand-written backends (Thumb-1, Xtensa): the interface allows them, none is written;
  * the Python side's use of the compiler (loading `.wasm`, the cache): a step of its own after
    Open question 1;
  * threads, statically linked AOT (D62), `isa_level` above 1, fuel and epochs;
  * a stable C API beyond the seam (S0017 Decision 1).

## Inventory: what is ported
`wc -l` on branch `gc`, 2026-12-02 (blank lines and docstrings included).

| Python source | lines | goes to | note |
|---|---|---|---|
| `frontend/binary.py` | 615 | core | reader and body decoder |
| `frontend/validate.py` | 906 | core | the compiler validates the wasm itself (S0017 seam) |
| `frontend/types.py` | 228 | core | rec groups, subtyping, the canonical type key (SHA-256, D73) |
| `frontend/simd.py` | 212 | core | v128 operator table |
| `jit/common/compiler.py` | 1 095 | core | the one-pass core (D26) |
| `jit/common/gc.py` | 715 | core | GC lowering and stack maps (D56) |
| `jit/common/simd.py` | 202 | core | v128 stack effects |
| `jit/common/lower.py` | 167 | core | wasm memory semantics over `ll_*` (S0011) |
| `jit/common/liveness.py` | 104 | core | reference liveness at sites (D65) |
| `jit/common/context.py` | 106 | header | context word numbers, shared with the loader's `internal.h` |
| `jit/common/lir.py` | 142 | header | the C enums (S0019) |
| `jit/common/backend.py` | 213 | header | the interface, as `static inline` declarations |
| `jit/common/artifact.py`, writer half | ~300 of 1 245 | core | `_u` … `write`; the reader half is the loader's `read.c` |
| **core, architecture-neutral** | **~5 000** | | |
| `tests/sljit/backend.py` | 1 759 | backend | both architectures: operators, frames, stubs, centry, xcall/ccall, bridge, `tail_switch`, `ll_*` |
| `jit/x86_64/simd.py` + `encoder.py` | 605 + 380 | backend, x86-64 | `jit-sljit` emits v128 through them as custom bytes |
| `jit/aarch64/simd.py` + `encoder.py` | 491 + 425 | backend, aarch64 | the same on aarch64 |
| `native/sljit/waboros_sljit.c` | 131 | backend | frame numbers, CPU features (already C) |
| **backend, both architectures** | **~3 800** | | |

Stays in the host (the C loader has or gets it, S0017): `instance.py`, `execmem.py`, `guard.py`,
`heap.py`, `collect.py`, `walk.py`, `target.py`, the reader half of `artifact.py`; `gcverify.py`
is a test tool.

**Per architecture** inside the backend: the frame helper (`waboros_sljit_frame`), stubs and
centry layout (16 bytes x86-64, 12 aarch64), the register pools (S3-S5 + R3-R6 on x86-64, S3-S9
on aarch64), xcall (x86-64 only), the bridge's host-call bytes (`sysv`, `win64`, AAPCS64),
custom words (`endbr64`, `bti`, `sqrt`, rounding, v128), the aarch64 one-instruction fault
point rule. Everything else is shared sljit calls.

**Size estimate for C (an estimate, not a measurement).** The one measured ratio: S0017 step 1
wrote the artifact reader as about 1 480 lines of `read.c` for about 790 lines of Python's
reader half, 1.9x. Python's tables and tuples are denser than C's, so 1.5-2x: core 7.5-10k,
backend 5-7.5k (the SIMD encoders port nearly line for line), together **12-17k lines of C**.
MICRO-COMPILERS.md's 4-4.3k predates exceptions, GC, memory64, the boundary and the frontend's
growth, and is superseded by this count.

## Interface (sketch, for discussion)
### Layout under `native/`
```
native/micro/
  lir.h            enum lir_cond, lir_fcond, lir_binop, lir_divop, lir_unop, lir_fbinop,
                   lir_funop, lir_conv, lir_wideop (+ _COUNT); SWAP, NEGATE, CONV tables
  backend.h        the D39 methods as `static inline` prototypes over `struct be`
  be_sljit.h       their sljit implementation (#include'd once per architecture)
  be_sljit_x86_64.h, be_sljit_aarch64.h   the per-ISA parts listed above
  decode.c validate.c types.c   the frontend
  core.c gc.c lower.c liveness.c simd.c  the core (one translation unit with the backend)
  write.c          the S0014 writer
  micro.h          the entry point
  seam.c           `waboros_compiler` for the loader (native build)
  wasm_export.c    `compile`, `alloc`, `free` (wasm build)
```
`lir.h` is tied to `lir.py` by a test (S0019 "C form": names and values equal), and
`context.py`'s word numbers to the loader's `internal.h` by another.

### The backend interface
```c
struct be;                                   /* backend state: sljit compiler, labels, sites */
typedef struct { uint8_t kind; uint8_t reg; int32_t k; int64_t imm; } be_opnd; /* D39 kinds */
static inline void be_func_begin(struct be *, const struct be_hints *);   /* D67 */
static inline void be_binop(struct be *, enum lir_binop, int w64,
                            be_opnd dst, be_opnd a, be_opnd b);
static inline void be_cmp_branch(struct be *, enum lir_cond, int w64,
                                 be_opnd a, be_opnd b, be_label);
static inline void be_ll_jcmp(struct be *, enum lir_cond, ...);          /* the S0011 low layer */
/* ... one function per D39 method and per `ll_*` operation, the same names minus the prefix */
```
One backend per translation unit, selected by `#include`, never by a function pointer, so each
call inlines into the core (D68 marker). A hand-written backend provides the same header.

### The entry point
```c
typedef struct {
    uint16_t e_machine;     /* EM_X86_64 or EM_AARCH64; the wasm build picks its backend by it */
    uint8_t  convention;    /* sysv, win64, aapcs64 (D23: blobs per convention) */
    uint8_t  bounds;        /* explicit or guard (S0006) */
    uint8_t  isa_level;     /* 1 in v1 */
} waboros_micro_opts;
int waboros_micro_compile(const uint8_t *wasm, size_t n, const waboros_micro_opts *,
                          uint8_t **out, size_t *out_n, waboros_micro_error *);
```
`seam.c` adapts it to `compiler.h`'s `compile` (the loader's own `e_machine`; `flags` carries the
bounds mode). `wasm_export.c` adapts it to the wasm contract of MICRO-COMPILERS.md requirement 1.
The error carries a step and a message, as S0017's `waboros_error`.

### The compiler string and target name
The file header names its compiler (S0014; `artifact.compiler_string`: `waboros <version>
<target> <target version>`). The micro-compiler is a compiler of its own: proposed target
`jit-micro-<arch>`, distinct from `jit-sljit-<arch>` (Python core) and from the Python JITs, and
the same string from the native and the wasm build of the same sources (they are one compiler,
D35). How a C build forms `<version>` without setuptools-scm (a version from CMake plus a digest
of `native/micro/` and the sljit pin) is part of Open question 6.

## Semantics
* **Behaviour equals `jit-sljit-<arch>`**, which equals the Python JIT of the architecture on
  the spec suite (S0016). Traps, statuses, NaN bits, stack maps, site records, the S0015
  boundary (C entries, D71's three record-call paths, form 2b `tail_switch`, D75's bridge word)
  are those of `jit-sljit`; this spec adds no rule of its own.
* **Deterministic and host-independent**: the output depends only on the wasm bytes and the
  options. No address of the compiling process in the code (SLJIT-BACKEND.md check 3), no
  absolute jump forms (check 2: `executable_offset` gives a high nominal address; a check after
  generation refuses an absolute form), no host CPU query.
* **Invalid input** is refused with a step and a message, never a crash: the wasm build traps
  only on a compiler bug; the native build returns an error through the seam. Allocation
  failure is an error, not an abort.
* **D67's pre-pass**: on in the micro-compiler from the step that adds it, measured (frame size,
  depth); before that step the frames equal `jit-sljit`'s.

## Test plan (outline; the exact commands come with the approved step plan)
1. `ctest`: `lir.h` against `lir.py`, context words against `context.py`, a function compiled
   and run natively per step.
2. A new development engine `micro-<arch>` in `tests/spec/run` (as `cloader-*` engines, S0017):
   the spec suite through files, both bounds modes, `--xfail` per step, against
   `jit-sljit-<arch>`'s results with `tools/spec_diff.py` both ways.
3. The oracle question (Open question 5): identical files to `jit-sljit-<arch>` where possible,
   behaviour otherwise.
4. The two builds agree: `tools/jit_dump.py`-style sha256 lists of every spec module from the
   native build and from the wasm build run on Wasmtime and on `jit-x86_64` are identical; on
   `pyc` a subset (time).
5. Cross: the x86-64 host's wasm build writes aarch64 files that the aarch64 loader (native arm64
   CI row) runs, and the reverse.
6. The walk check and poison (`WABOROS_JIT_WALK_CHECK=1`), CoreMark's self check, the corpus
   (`tools/run_corpus.py`), a fuzz run (`tools/fuzz.py`) with the micro-compiler as a target.
7. Invalid modules: the spec suite's `assert_invalid` / `assert_malformed` refused, and a fuzz of
   truncated and flipped bytes that never crashes the native build (sanitizers in `ctest`). The
   validator then exists in Python and in C for good (JIT-AS-WASM.md "The shared core"), so the
   nightly fuzz also compares their accept/reject decisions.

## Plan of steps (proposal; Open question 7)
| step | content | acceptance (sketch) |
|---|---|---|
| 0 | skeleton: `native/micro/`, CMake target, `lir.h` + its test, a decoder of the type, function and code sections, one `i32.add` function through sljit, the writer for one function, through the seam | the loader runs `(func (result i32) i32.const 1 i32.const 2 i32.add)` |
| 1 | frontend: full reader and validator | `assert_invalid`/`assert_malformed` agree with Python's |
| 2 | integer and float core, control flow, locals, the lazy stack | `i32`, `i64`, `f32`, `f64`, `br_table`, … spec directories |
| 3 | memory and tables over the low layer (`lower`, `ll_*`), both bounds modes, bulk ops | `memory*`, `address*`, `table*`, memory64 |
| 4 | calls: direct, record (D71 three paths), indirect, host (D75), tail calls, the boundary blobs | `call*`, `return_call*`, mixed stores with `jit-x86_64` |
| 5 | SIMD (custom words from the ported encoders), relaxed SIMD, wide arithmetic | `simd_*`, `relaxed_simd` |
| 6 | GC: stack maps, liveness, the GC lowering; exceptions in the heap | `gc/`, `exceptions/`, walk check |
| 7 | D67's pre-pass, measured | depth and CoreMark rows in BENCHMARKS.md |
| 8 | the wasm build: patches, exports, size; both builds identical | test plan item 4 |
| 9 | aarch64 native (arm64 row) and cross both ways | test plan item 5 |
| 10 | the D73 condition: loader with and without the compiler; review (`reviewer`, JIT and artifact) | the final-freeze command |

Each step: the `jit-engineer` for the core and backend, `implementer` for the frontend and the
tests, a `reviewer` after steps 4, 6 and 10.

## Measurements to take
* The C line count per step against the estimate above.
* Compile throughput (KB of wasm a second) of the native build, of the wasm build on
  `jit-x86_64`, Wasmtime and `pyc`, against the Python JIT's 600-840 KB/s (BENCHMARKS.md,
  "Compile time on large modules"), on CoreMark and one large module.
* CoreMark it/s of the generated code against `jit-sljit-<arch>` and the Python JIT, before and
  after D67's pre-pass; recursion depth at the default budget.
* Size: the `.wasm` per architecture (`-Os`, `-O2`, gzip), the native object in the loader, and
  its `.wbo` (MICRO-COMPILERS-SHIPPING.md "Size"; SLJIT-BACKEND.md's sljit-only 37-48 KB).
* First-use time in the Python package: the Python JIT compiling the `.wasm` to a `.wbo`
  (MICRO-COMPILERS.md expects about a second).

## Risks
* **Size of the port** (12-17k lines, estimated) against the "IR stays thin" and budget rules:
  every step stops and reports past its budget (CLAUDE.md).
* **Two cores drift**: every core change lands in Python first (MICRO-COMPILERS.md "Roles");
  until the Python core is retired the spec suite and test plan item 3 catch the drift.
* **Host leaks into output** (R4, D35): compile-time macros of the build compiler change sljit's
  code (`__ARM_FEATURE_ATOMICS` is set by Apple Clang's arm64 default and changes sljit's atomics,
  S0017 Changes 2026-11-26; `__riscv_*`, `_CALL_ELF`); every `SLJIT_CONFIG_*` build pins them,
  and test plan item 4 catches the rest.
* **A 32-bit `sljit_sw` compiles silently**: an unpatched sljit built for wasm32 with a 64-bit
  target builds with only `-Wshift-count-overflow` warnings (checked 2026-12-02, below); the
  build treats them as errors.
* **sljit internals** read for frame numbers (`waboros_sljit_frame`), tied to the pin and checked
  by ctest (D74), and sljit's assert on a `sljit_emit_const` after a jump on aarch64.
* **Safety of C parsing untrusted wasm** (R3): sanitizers and a fuzz target from step 1.

## Alternatives considered
* **Keep only the Python core** (jit-sljit as it is): no compiler for the C loader or for
  other-language hosts, and the D73 freeze condition is not met. Rejected by the condition.
* **Hand-written C ports of `jit-x86_64` and `jit-aarch64`** with a byte oracle: the earlier
  MICRO-COMPILERS.md plan; superseded by D68 (one generator for three ISAs, riscv64 for free).
* **Zig or Rust**: rejected by D60 (C embeds anywhere and is sljit's language).
* **Copy-and-patch** (D39's open list, RISKS.md R3 table, TARGETS.md): stencils compiled by clang
  in CI, stitched at run time. Never measured here; sljit already reached parity (D68), and
  stencils would need relocations D59 keeps as a last resort. Not opened.
* **The C loader runs the compiler as wasm** (an interpreter in the loader, or the compiler's own
  precompiled `.wbo` embedded as data, D60's "Shipping" bullet): the 2026-11-23 option; the
  maintainer chose the native build for the C loader on 2026-11-24 ("no compiler `.wbo` for the C
  loader"). It stays the path of other-language hosts.
* **wasm -> C -> `cc`** (the `zig1.wasm` route, MICRO-COMPILERS.md "Bootstrap paths" 4): build the
  `.wasm`, translate it with a `wasm2c`, compile that into the loader. The two builds would be one
  program by construction (test plan item 4 for free), but the code is slower than the C compiled
  directly and needs a `wasm2c` in the build, against "C99 + CMake alone". Not chosen; item 4
  checks the identity instead.
* **Linking the compiler's artifact into the loader** with the system linker: rejected by D60.

## Open questions
1. **Delivery form on the Python side.** (a) `.wasm` in the wheel, `.wbo` only as the local
   cache; (b) a shipped `.wbo`; (c) several modules, a shared core plus a backend per
   architecture (`wasm-merge`).
   * Costs: (a) a first-use compile of about a second (estimate) and the cache's keying
     (MICRO-COMPILERS-SHIPPING.md Q3); (b) no first-use cost, but the file is tied to the exact
     compiler string and to the context ABI and GC bits it was built for, and is refused when the
     runtime moves on (MICRO-COMPILERS.md, 2026-11-24), plus a reproducible-build check per
     release; (c) saves the core's bytes per architecture but needs one imported memory and
     allocator, a hand-made ABI between modules and loses LTO inlining across the core-backend
     boundary until `wasm-opt` re-inlines (SLJIT-BACKEND.md "How the micro-compiler is built"),
     and contradicts `static inline` (D68 marker).
   * Recommendation: (a), one `.wasm` per architecture, statically linked; revisit (c) only when
     riscv64 makes a third copy of the core measurable.
   * **Answer (maintainer, 2026-12-02): (a).**
2. **sljit generating for a non-host architecture, inside wasm.** Found in the pinned sljit
   (`native/third_party/sljit`, 39c508d): the target is a build-time macro, `SLJIT_CONFIG_<ARCH>`
   (`sljitConfigCPU.h`); set explicitly instead of `SLJIT_CONFIG_AUTO` it is independent of the
   host. `SLJIT_GENERATE_CODE_BUFFER` (`sljitLir.h`, `struct sljit_generate_code_buffer` with
   `executable_offset`) generates into a caller's buffer at a nominal address, so no executable
   memory is needed. `SLJIT_CONFIG_STATIC` makes the API `static`, so one translation unit per
   target can coexist. What assumes host = target: the word type (`sljitConfigInternal.h`: a 64-bit
   target on a non-Windows host uses `long`, 32 bits on wasm32), x86's `cpuid` by inline assembly
   (`sljitNativeX86_common.c`), `getauxval` on LoongArch and s390x, `csrr` for the RISC-V vector
   length, `SLJIT_CACHE_FLUSH`/`SLJIT_UPDATE_WX_FLAGS` after generation, and compile-time feature
   macros. Checked here on 2026-12-02 (scratch, not committed): gcc on x86-64 built sljit for
   `ARM_64` and `RISCV_64` unpatched, and a small function generated into a buffer disassembles
   correctly with `llvm-objdump` for both; clang wasm32 with `poc/sljit`'s shims and patch
   rebuilds the PoC kernels for `X86_64`, `ARM_64`, `RISCV_64` at 21.6 / 27.1 / 36.9 KB (as
   SLJIT-BACKEND.md); without the patch it builds with shift-overflow warnings only.
   SLJIT-BACKEND.md evidence 1 showed the wasm build's output identical on three engines.
   * Options: (a) our patch set over the pin (word type, no `cpuid` on wasm with features from
     the options, no-op flush and W^X in our TU, pinned feature macros), as `poc/sljit` does;
     (b) upstream proposals first (D74), with (a) until they land; (c) defines only, no patch:
     not enough, the word type is an unconditional `typedef`.
   * Recommendation: (b) with (a) as the bridge; the patch is small (about 10 lines today, plus
     the CPU-features constant SLJIT-BACKEND.md estimates at about 80).
   * **Answer (maintainer, 2026-12-02): (b), with the upstream proposal deferred.** The patch set
     (a) is carried over the pin for now; proposing it upstream waits until the maintainer can
     make the contribution (recorded so it is not lost: ROADMAP, backlog after v1).
3. **How the compiler is fed.** (a) The core reads wasm directly: a C decoder and validator
   produce per-function instruction arrays, as `binary.py` / `validate.py` give the Python core
   today (ARCHITECTURE.md: the JIT core builds no HIR; its lazy stack is "HIR-lite"); (b) a HIR in
   C, built once and consumed by the core.
   * Costs: (a) is a port of what exists; (b) adds a layer the IR rule forbids without a
     measurement (CLAUDE.md, "The IR stays thin"; ARCHITECTURE.md "a real HIR, if a measurement
     ever …").
   * Recommendation: (a), decoding each function body on the fly into a small arena, the
     validator's annotations (block arities, `_root` types) kept as side arrays.
   * **Answer (maintainer, 2026-12-02): (a).** The core reads wasm directly; the one entry point
     takes wasm bytes and returns `.wbo` bytes, the same for the Python runtime (through the wasm
     build's export, bytes in its linear memory) and the C loader (through `compiler.h`).
4. **The size budget.** Options: none until measured; or a ceiling per `.wasm` (for example
   300 KB at `-Os`, sljit's 37-48 KB included) and per native object in the loader.
   * Recommendation: record sizes from step 0 on, set the ceiling after step 6 when the whole core
     exists; S0017's Open question 1 (no-compiler build) takes the native number.
   * **Answer (maintainer, 2026-12-02): as recommended;** no ceiling until step 6.
5. **The test oracle.** (a) Identical files to `jit-sljit-<arch>` (the same sljit calls in the
   same order give the same bytes); (b) behaviour only (D68), spec parity through files.
   * Costs: (a) is the strongest check and finds a port bug at its first differing function, but
     binds the C core to Python's emission order and must be dropped from step 7 (D67's pre-pass
     changes frames on purpose) unless the Python side gets the pre-pass too; (b) is what D68
     requires and survives any change, but localises a bug only to a spec command.
   * Recommendation: (a) for steps 0-6 as the per-step gate on the `jit_dump.py` lists, with the
     compiler string excluded; (b) from step 7 and as the final acceptance.
   * **Answer (maintainer, 2026-12-02): as recommended.**
6. **The compiler string and target name** (not in the brief's list; needed by step 0):
   `jit-micro-<arch>` or another token, and how a C build writes `<version>`. Recommendation: the
   token above, a CMake-supplied version plus a digest over `native/micro/` and the sljit pin, as
   the Python `compiler_string` folds `digest_sources()` (S0016).
   * **Answer (maintainer, 2026-12-02): as recommended.**
7. **The step plan** above: its order, and whether SIMD (step 5) and GC (step 6) are needed for
   the final freeze. The freeze needs the committed files and the spec suite through files to run,
   and those include SIMD and GC modules. Recommendation: the order above, all steps before the
   freeze; riscv64 after step 10.
   * **Answer (maintainer, 2026-12-02): as recommended.**

## Docs this changes (on approval)
ROADMAP.md "Next" (6) (c); DECISIONS.md (a decision recording the answers); MICRO-COMPILERS.md
(the estimate, the delivery form); MICRO-COMPILERS-SHIPPING.md (its open questions); S0017
(`WABOROS_WITH_COMPILER`, the seam's first real implementation); TESTING.md (the `micro-*` engine);
BENCHMARKS.md (the measurements above).

## Changes
* 2026-12-02: created (draft).
* 2026-12-02: Q1-Q7 answered by the maintainer (under "Open questions"); approved.
