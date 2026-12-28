---
title: Roadmap
kind: reference
status: current
updated: 2026-12-09
---

# Roadmap

Phases in order; each ends with tests green for what it claims. Numbers are measured, never estimated
(BENCHMARKS.md). Phase order (maintainer, 2026-12-08): architectures (now phase 7) before the `mpy`
target (now phase 8).

## Where to start

The first goal is not a feature but a **measurement**: every later change should move a number.

1. **Skeleton** (phase 0): the repository under natify-sh with the working name `waboros` (renaming later is
   cheap); `pyproject.toml` with no runtime dependencies and a development group — `wasmtime` (the
   oracle), `pytest`, `wabt-package` (for `wast2json`); CI on CPython 3.11–3.15, 3.15t and PyPy 3.11, on
   Linux x86-64. Minimum Python 3.11 (D19).
2. **The spec-suite runner** (phase 1, the most important step): convert `WebAssembly/spec` at a pinned
   commit with `wast2json`; a runner for the commands (`module`, `assert_return`, `assert_trap`,
   `assert_invalid`, …) over a **tiny internal engine interface** — load a module, instantiate, call an
   export, read a global — not over a wasmtime-like public API (that is phase 6).
   **Run it against wasmtime first**: this tests the runner itself, and the oracle should pass nearly
   everything.
3. **Port the PoC front end** into `frontend/` unchanged (reader and decoder from `poc/w2py.py`), connect
   the PoC's `pyc` code generator as it is, and record the **first number**: how many spec commands
   pass. The per-target expected-failures file (TESTING.md) is the task list from then on.
4. **Loop**: take the largest group of failures, fix it, watch the number grow. The validator, block
   parameters, tables, trap conversion come in the order the failures dictate.

Why this order: the spec suite plus the oracle give an objective metric from day one; `pyc` is the
simplest target and the one every other must match, so semantics are pinned there; the JIT (phases
3–5) then only reproduces checked semantics faster, and the same runner shows at once where it
deviates. The JIT comes **before** the public runtime API (phase 6): the compiler is the point, the API
only wraps it. Inside the JIT the backend interface is fixed on **two** architectures (phases 3–4)
before the opcode set is widened (phase 5): an interface proved on x86-64 alone is an x86-64 interface.
The open questions below do not block this start — the name, the WASI host and parallelism are needed
only in phases 2 and 6.

## Scope and order of the wasm features

**The target is WebAssembly Core Specification 3.0** (TESTING.md): besides 2.0 (mutable globals,
sign-extension, non-trapping float-to-int, multi-value, bulk memory, reference types, fixed-width SIMD)
it contains GC, typed function references, exception handling (`exnref`), tail calls, memory64,
multi-memory, relaxed SIMD and extended constant expressions. Not in 3.0, and so tracked as separate
proposals: threads, wide arithmetic, custom page sizes (Wasmtime Tier 2), stack switching and the
other Tier 3 ones.

The order below is **staging, not scope**: it follows what the modules that exist in practice need
(what clang, rustc and zig emit by default comes first) and what fused WASI 0.2 needs. Everything in
3.0 is in scope; the stages say only what is implemented, and measured against the spec tests, first.

1. **MVP + the 2.0 features** — what toolchains emit by default.
2. **multi-memory** — without it there is no fused WASI 0.2. Part of 3.0.
3. The runtime API and **WASI 0.1**, then **fused WASI 0.2**.
4. **memory64**, **tail calls**, **extended-const**.
5. **exception handling**.
6. **function references** and **GC** — needed by Kotlin, Dart, OCaml, Java-to-wasm; less by C/Rust.
7. **relaxed SIMD**.
8. Outside 3.0: **wide arithmetic**, **threads** (shared memory, atomics), **custom page sizes**.
   For threads: JIT atomics on aarch64 need `ldaxr`/`stlxr` loops at the ARMv8.0 baseline (LSE is an
   ISA variant above it, D42); a shared memory must never move on `grow` (the guard-page reservation
   of 4 GiB + 32 MiB gives that, to be checked with shared memories); CLAUDE.md's "one thread per
   store" rule has to be revisited, since several threads use one shared memory.

Tier 3 proposals (branch-hinting, stack-switching, compact-imports) after all of these. Sources and
counters: TESTING.md, "Sources of truth and the completeness counters".

**Staging must not narrow the design.** The 3.0 features change the shapes that every layer shares, and
those are expensive to retrofit: so the front end, the validator and HIR are designed for all of 3.0
from phase 1 even where a target does not implement a feature yet — a memory index on every memory
operation (multi-memory), 64-bit addresses and limits (memory64), the full value-type lattice with
subtyping and reference types (GC, function references), tags and `try_table` as structured control
(exceptions), `return_call*` as terminators (tail calls), multi-value block parameters. A target that
lacks a feature reports it through `Target.supports` and the module runs on another target.

## Exit criteria in numbers

| phase | counters (TESTING.md) |
|---|---|
| 1 | `assert_invalid` / `assert_malformed` of the pinned spec suite pass (the validator) |
| 2 | the `core` group (`test/core/*.wast`, the 2.0 features plus typed function references and tail calls) passes on `pyc` (CPython and PyPy), plus the `bulk-memory` directory; the rest are listed expected failures (`pyc`: 20532 pass in `core`, 66 expected failures) |
| 3 | the `core` group passes on `jit-x86_64` exactly as on `pyc` (met: the same 20509 pass and the same 89 expected failures on 2026-11-01, 20532 and 66 since exceptions; the scope went past the integer core, D25); the backend interface is written down and the PoC's x86-64 code is split into the shared core and the backend (S0002, S0003; step 6 review done); CoreMark not worse than the PoC (met: 17 526 vs `w2jit2` 17 662 it/s, 99.2 %, BENCHMARKS.md) |
| 4 | the same integer-core spec commands pass on the second architecture (aarch64 on native arm64 CI runners); the size of its backend is recorded; the interface is changed where it leaked x86-64 and then frozen |
| 5 | the same spec commands pass on every JIT target as on `pyc` for the stages it claims (`simd/` is claimed by `pyc` since 5b; the JITs claim it at 5d3 and 5e2, S0005); every divergence found by the nightly differential fuzzing is triaged: fixed, or recorded as a known deviation (maintainer, 2026-11-04) |
| 6 | the public API is covered by tests of its own plus differential runs against wasmtime (its API used as the oracle, not as a goal); the WASI testsuite (p1) passes; the CLI runs the commands of API.md |
| later | each new proposal enters with its spec tests green on every target that claims it |

## Phase 0 — repository from the PoC
*Status: done (branch `phase0-skeleton`, merged to `main` on 2026-11-02 with phases 1-4 and SIMD; 0.0.0 published).*

* Package layout of ARCHITECTURE.md; move the PoC's reader, decoder and stack-to-tree builder out of
  `w2py.py` into `frontend/` and `ir/`; the code generators become `targets/pyc` and `targets/jit/x86_64`.
* `pyproject.toml` with **no** runtime dependencies and a development group (wasmtime pinned as the
  oracle, pywasm, pytest; wabt / wasm-tools / meld as external tools).
* CI skeleton: CPython 3.11–3.15 + 3.15t + PyPy 3.11 on Linux x86-64.

## Phase 1 — frontend complete
*Status: done: strict binary reader, validator, spec-suite runner, HIR.*

* Full binary reader for every proposal Wasmtime supports (FEATURES.md); the validator (type checking
  of function bodies); constant expressions (extended const).
* Spec-suite harness over the tiny internal engine interface (TESTING.md) running `assert_invalid` / `assert_malformed`.
* HIR (ARCHITECTURE.md, "The IR"): trees, structured control, the analyses (bounds/wrap, local
  weights, effect order, trap points, call graph); documented in code.

## Phase 2 — `pyc` target complete
*Status: done for the core group (spec core: `pyc` 20532 pass, 66 expected failures, same as `jit-x86_64`; the `bulk-memory` directory 7483 of 7485 also passes on `pyc`, 2 expected failures); frozen for new features except the proposals that land on `pyc` and the JITs together (multi-memory, D37; SIMD, S0005; relaxed SIMD and wide arithmetic, S0008; memory64, S0009), correctness fixes only; one exception for speed: S0010, the `_br` ladders (maintainer, 2026-11-04; step 0 done 2026-11-05: the experiment's pass gives CoreMark +11-13 % on CPython 3.11 and 3.13, +7 % on 3.14, none on PyPy, the switch VM ×2.2-2.5 on CPython, sink carrying the CoreMark gain; spec, corpus and fuzz unchanged; BENCHMARKS.md, "`pyc`: `_br` ladders (S0010 step 0)"; implemented 2026-11-05: sink at emission, CoreMark +9-10 % on 3.11/3.13, +6 % on 3.14, switch VM ×2.5).*

* All core features of FEATURES.md, SIMD correct before fast (done in phase 5, step 5b, S0005); NaN rules settled against the oracle.
* Trap conversion at the boundary; stack-depth counter and `STACK_OVERFLOW`; re-entrancy.
* Long calls: yield points + interrupt word (measure the cost); one-thread-per-store guard.
* Fuel and epochs (compiled in on demand).
* The compilation cache (DECISIONS.md D9); the public `Module.serialize`/`deserialize` and thin/fat
  files (D18) wait for phase 6.
* No embedded runtime: generated code uses the package's runtime (D18); the PoC's emitted `RUNTIME`
  goes away. Regeneration from the wasm on
  any mismatch.
* Exit criterion: the spec suite passes on CPython and PyPy.

## Phase 3 — `jit-x86_64`: integer core and the backend interface
*Status: done (2026-11-01; S0002 and S0003 implemented). Done: 3a ABI, 3b integer core, 3c SSE2 floats and `memory.grow`, 3d tables, `call_indirect`, reference types, bulk memory, 3e tail calls, typed function references and tags (validator), 3f function imports through records (D32), step 4 fallback to `pyc` with `JitUnavailableWarning` (D31), step 5 ISA gate in CI and the CoreMark checkpoint (17 526 it/s vs `w2jit2` 17 662, 99.2 %). Spec core: 20509 pass, the same expected failures as `pyc`; `auto` selects the JIT. After phase 3: multi-memory on both targets (912/912, D37). Step 6: the final review, with its fixes (forged references, code areas unmapped, host-call status in context word 7, D34). The scope went beyond the integer core (floats, tables) because the goal is completeness (D25).*

**Done in phase 3 beyond the original list below:** floats, `call_indirect` and tables, `memory.grow` on a 4 GiB reservation committed on grow, bulk memory, reference types, multi-value, tail calls, typed function references.

* **Order of work (2026-10-30):** `pyc` has closed the core group and is frozen at that feature set
  (plus typed function references and tail calls); it only gets correctness fixes until the JIT catches up. **Multi-memory is the first proposal after that, on both
  targets together** (done 2026-11-01, D37: fused WASI 0.2 needs it, D7). S0003's context already
  indexed memories; the `memory.grow`/`memory.init` libcalls gained a memory-index immediate for
  modules with several memories (an amendment of context ABI v1, D37). New
  proposals (SIMD, GC, exceptions, memory64, threads) land on `pyc`
  and the JIT together, on the JIT first, or (SIMD, the maintainer's order in S0005) on `pyc` first, so the gap between their expected-failure files stays
  small and is reported per directory on every run (D25).
* **Decided (D26): one pass over the validated body driving a backend interface.** The options were: LIR with
  virtual registers and an allocator (Cranelift style), or one pass over HIR driving a small
  `MacroAssembler`-like backend interface (Winch style; closest to what `w2jit2` already does with its
  lazy value stack, pinned locals and fused compare+branch). Judge by compile time in Python
  (BENCHMARKS.md, "Compile time") as well as by code speed.
* Split `w2jit2` along ARCHITECTURE.md / TARGETS.md: shared core (executable memory, entry and host
  call bridge, value-stack frames, labels and fixups, trap stubs, interrupt and fuel polling, nested
  entries) and the x86-64 backend (encoder, ABI, register pools, instruction selection). Two axes
  stay separate from the start: the ISA and the OS ABI (System V now, Win64 later).
* Stage 1 of TARGETS.md was the plan: i32/i64, locals, globals, control flow, calls, memory with **explicit**
  bounds checks, traps (done, then widened as the status line says). Guard pages are an optional capability of a backend and come in phase 5 (D29).
* Mechanisms every architecture will need are built and tested here, not later: traps unwound by
  returning through frames (CET-safe, RISKS.md R2), re-entrant entry, host exceptions across the
  boundary, interrupt word, stack limits, the executable-memory probe and the engine-level fallback to `pyc` when the probe fails (D25).
* Runtime services (`memory.grow`, `table.grow`, segment initialisation) are called through the host
  bridge, as Wasmtime's libcalls; computation is never handed to a Python helper (D25): what a backend
  cannot compile yet is `unsupported`, and the xfail difference to `pyc` measures completeness.
* The encoder is checked in CI against an external assembler (`llvm-mc` / `objdump`) for every
  instruction form it can emit.
* **Baseline only** (D24): x86-64-v1 code; `f64.trunc`/`f32.trunc` get the SSE2 sequence, with the
  PoC's `roundsd` kept as an optional x86-64-v2 variant behind its declared level; later
  `clz`/`ctz`/`popcnt`, `floor`/`ceil`/`nearest` start as baseline sequences too (`bsr`/`bsf` with the
  zero case, SSE2 rounding). CI disassembles generated code and fails on any instruction above the
  declared level.

## Phase 4 — the second architecture (integer core) proves the interface
*Status: done. 4a encoder, trampolines and executable memory; 4b integer-core backend; 4c ISA gate, spec, cross-compilation check and CI on arm64; 4d review and the interface freeze (D39); 4e parity: `jit-aarch64` fails exactly what `pyc` and `jit-x86_64` fail (28903 pass) and `auto` selects it on arm64; CoreMark passes its self-check (speed from the arm64 runners in BENCHMARKS.md).*

* `jit-aarch64`, tested natively on GitHub's arm64 runners (Linux, macOS arm64 with `MAP_JIT`, Windows on Arm), first the integer
  core (then parity, step 4e): the same stage 1, the same spec commands as phase 3. QEMU user-mode is only for
  architectures without native runners (riscv64 and later ones).
* Record the size of the new backend and what in the shared core or the interface had to change; fix the
  places where x86-64 leaked (flags, two-operand forms, fixed registers for division and shifts) and
  **freeze the interface**. Nothing in phase 5 starts before this.
* Cross-compilation check (D35): the aarch64 code of the spec modules and CoreMark compiled on the
  x86-64 runner is byte-identical to the code compiled on the arm64 runner, and runs there.
* After it, decide how further architectures are written, with numbers: a backend in Python,
  copy-and-patch, or a micro-compiler in wasm (open question 14; the maintainer's candidate for the
  third architecture).
* aarch64 on macOS (`MAP_JIT` + `pthread_jit_write_protect_np` via ctypes) and Windows on ARM are in
  this phase too (maintainer's decision, S0004).
* After step 4e (maintainer, 2026-11-01): macOS arm64 coverage — (1) the spec suite in the
  `macos-latest` CI job, not only `tests/jit`; (2) a CI check with the python.org macOS installer,
  whose hardened runtime may forbid `MAP_JIT` without the JIT entitlement: either the JIT runs there
  or `auto` falls back to `pyc` with the D31 warning and the reason is recorded (RISKS R2).
  Status: done. (1) The macOS arm64 job runs the spec suite and `auto` (4e). (2) The python.org
  3.13.17 CPython runs the JIT: its hardened runtime carries `disable-executable-page-protection`
  (the former CI job `macos-pythonorg`, RISKS R2; now the macOS cells of `platforms.yml`).

## Phase 5 — JIT completion
*Status: in progress (2026-11-05). Done: SIMD (5a-5f) and the rename to `waboros` (D40); guard pages (S0006 complete); platform tests through cibuildwheel; the `pyc` bits mode (D46); S0007 (implemented: steps 1 and 3, step 2 reverted); S0008 (relaxed SIMD and wide arithmetic, implemented); the reconnaissance (3b below: done, unify through [S0011](specs/S0011-jit-low-layer.md)); S0011 (implemented 2026-11-05, D53: the JIT memory semantics written once over a per-architecture low layer); S0010 (`pyc`, implemented 2026-11-05: sink at emission; CoreMark +9-10 % on 3.11/3.13, +6 % on 3.14; switch VM x2.5); memory64 is done (S0009 implemented: `pyc` and both JITs claim `memory64`); exceptions with `exnref` (S0012, implemented 2026-11-05, D52: `pyc` and both JITs claim `exceptions/`, then 100 pass / 8 expected failures that needed GC types, 108 pass since S0013; the fuzz findings triaged and fixed). GC (S0013, implemented 2026-11-17; every target claims `gc`). Open: threads, and the freeze of the artifact format and the C reference loader (below).*

* **SIMD** ([S0005](specs/S0005-simd.md), approved, D41), done: 5a front end (decode and validate v128); 5b `pyc` runs every operator and claims `simd/` (25 990 commands, 0 failures); 5c1 v128 in the JIT core (two slots per v128, `Layout.wide`, the `simd` method: the D39 amendment) and 5c2 every data-movement operator, on both JITs; 5d1-5d3 `jit-x86_64` compiles all 236 operators with SSE2 only and claims `simd/` at parity with `pyc` (the claimed run: 54 385 pass, 91 expected failures); 5e1-5e2 `jit-aarch64` compiles all 236 in ARMv8.0-A NEON and claims `simd/` at parity (QEMU run: the same numbers); the SIMD benchmark (BENCHMARKS.md); the speed fix of 2026-11-02 (the D39 amendment `move_v128`: v128 locals, constants, `select` and splats move as one 16-byte access, so store-to-load forwarding works; `jit-x86_64` matmul 12.10 -> 2.17 µs, scan 3.81 -> 0.64); 5f, the review of 5c-5e, found no correctness defect.
* **Guard pages** ([S0006](specs/S0006-guard-pages.md), D44, D45), complete: steps 1-5 and 7 done, step 6 (the artifact) moved to the artifact-format spec. `auto` gives guard pages on Linux glibc x86-64 and aarch64, Linux musl x86-64, macOS x86-64 and arm64, Windows x64 and arm64 and Android x86-64 (verified by CI runs 41610392553, 41633456821, 41640149866 and 41708608127); explicit checks elsewhere (Linux musl aarch64, no handler; Android arm64, where `guard` is opt-in and unverified); `WABOROS_JIT_BOUNDS=explicit` opts out. Stores rely on guard pages as in Wasmtime (D45: a store split by an emulator may tear; checking them was measured and rejected). CoreMark, guard against explicit checks: x86-64 +9.35 %, native aarch64 +11.4 % (BENCHMARKS.md). Per-OS work grows by exception only (D47).
* **Platform tests through cibuildwheel**, done (below): `platforms.yml` and `ci/harness/` test the installed wheel on every platform of the map in TARGETS.md that is on; `ci.yml` keeps what needs a source checkout.
* **`pyc` bits mode** (D46), done (below): f32/f64 as int bit patterns, the default on 32-bit x86; i686 CPython 3.13 has 0 spec failures.
* **Scalar code generation** ([S0007](specs/S0007-scalar-codegen.md), implemented 2026-11-04): step 1 done (results straight to slots 0..m on return; calls benchmark `fib` -19 %, `leaf` -4 to -6 %, within the run spread); step 2 (add/sub as one `lea` on x86-64) reverted on 2026-11-04: under the placement control it gave no kernel gain once step 3 was in, and CoreMark's +1.3 % was within the spread (BENCHMARKS.md); step 3 kept (`local + const` as one operand on both JITs; scalar `addsat` -18 %, `scan` -9 %, `nearest` -11 %; CoreMark +0.9 %, within the spread, so its acceptance item is missed: kept on the kernels' gain by the orchestrator). Step 1b (a block that ends the function writes its results to slots 0..m) was measured and dropped (correct, but `fib` not faster beyond code placement, BENCHMARKS.md); steps 5 and 7 were measured and dropped (BENCHMARKS.md); steps 4 and 6 are not done (maintainer's decision); step 8, the review, found no correctness defect.
* **Memory of dropped stores** (maintainer, 2026-11-19; LESSONS 135): a dropped JIT store is a
  reference cycle whose committed memory (66 MiB per GC heap until item (b), 2.1 MiB since) waits for the cyclic GC, which a
  free-threaded build runs too rarely. Three items, in this order: (a) **done 2026-11-19** (`execmem._retry`, LESSONS 135), was: before S0014 step 3:
  when a reservation or a commit fails, `gc.collect()` and retry once (`execmem.py`, `heap.py`; a
  test that provokes the failure); (b) **done 2026-11-20** (S0014 step 4.2, D69): the GC heap's
  regions are committed apart (the header page with ROOTS, the type area as records are written,
  the whole tid map with the first function-type record, the semispaces), layout and
  `collector.wat` unchanged; a store with one struct commits 2.1 MiB instead of 66 MiB
  (BENCHMARKS.md, "GC heap: committed bytes"); (c) **phase 6**: `Store.close()` and a
  context manager for deterministic release (public API, below). Open (maintainer, 2026-11-20):
  a failed GC-heap commit escapes as `OSError` ("executable memory: Cannot allocate memory");
  it should be `MemoryError`, as a failed reservation of a linear memory is.
* **Next** (maintainer, 2026-11-03), in this order: (1) S0007 to the end, done (step 5, once-used parameters: measured and dropped, BENCHMARKS.md; step 7, R: measured and dropped, BENCHMARKS.md; step 2, L: reverted after re-measurement; steps 6 and 4 (Z): not done, maintainer's decision; step 8, the review: no defect); (2) relaxed SIMD and wide arithmetic as one small parity step, done ([S0008](specs/S0008-relaxed-simd-wide-arithmetic.md), implemented 2026-11-04, D49; `pyc` and both JITs claim both; the step-4 review found no correctness defect); (3) memory64 (with `table64`), before exceptions ([S0009](specs/S0009-memory64.md): step 1 done 2026-11-04, `pyc` claims `memory64`; JIT steps 2a, 2b and 3 done, both JITs claim `memory64`; step 4, `spectest.table64`, done: implemented, 8 658 pass / 2 xfail (GC) on each); (3b) a reconnaissance before exceptions (maintainer, 2026-11-04): a low per-architecture layer under the D39 semantics for one group (memory: loads, stores, bounds checks) on x86-64 and aarch64; if speed holds, the wasm semantics move into one shared layer before exceptions and GC are written, else the backends stay as they are and the numbers are recorded (LESSONS 76). Done 2026-11-04: a scratch prototype (the bounds checks once, about ten low-layer operations per architecture) gave byte-identical CoreMark code on both architectures in both bounds modes, 4 of 5 979 modules different (`address64.0-3`), spec parity, compile time +3-4 % (BENCHMARKS.md, "JIT low layer"); identical bytes were accepted as the speed evidence, so no timed run. Decision (maintainer, 2026-11-04): unify, as its own step under a new contract, [S0011](specs/S0011-jit-low-layer.md) "JIT low layer" (approved 2026-11-05; implemented 2026-11-05: steps 1-4; step 4 removed the switch and the per-backend bodies and moved the bulk operators' operand rules into the shared layer, in aarch64's order per operator, so aarch64 code is unchanged and x86-64 changes by a reorder in the 70 `memory.copy` modules): the memory bounds checks plus the bulk-memory and table end checks (`_end_check`) and the element check (`_element`); compile-time bound +5 %; the four `address64` differences accepted; the `thin` variant not measured. The decision is D53; (4) exceptions, which may start in parallel with S0011 (per backend, as today; [S0012](specs/S0012-exceptions.md), approved 2026-11-05: status propagation as for traps, no handler tables; steps 0-4 done 2026-11-05: the runner, the front end and validator, `pyc`, `jit-x86_64` (D52: objects bumped from a store arena in code, about 12 ns per throw caught one frame up) and `jit-aarch64`, each claiming `exceptions/` at 100 pass / 8 xfail; step 5, the review, done and the fuzz findings triaged; implemented 2026-11-05); (5) GC ([S0013](specs/S0013-gc.md), draft 2026-11-05: a per-store GC heap as a hidden i32 memory with u32 references, lowered once in the shared core over D39 methods, a copying (Cheney) collector with precise roots from stack maps (maintainer, 2026-11-06), `pyc` on Python objects; approved 2026-11-10, every open question decided; steps 0, 1a, 1b and 2 done 2026-11-11 (`pyc` runs GC); step 3a done 2026-11-11 (safepoints, stack maps and the frame walk for every module on both JITs, code unchanged, D56); step 3b done 2026-11-15 (`jit-x86_64` runs and claims GC on a heap that is not collected yet, D57); step 4 done 2026-11-15 (`jit-aarch64` claims GC, no backend change beyond its opcode set); step 4b done 2026-11-15 (a GC program in the corpus); step 5 done 2026-11-16 (the copying collector in wasm, D61; Cheney kept over depth-first by measurement, BENCHMARKS.md); step 6 done 2026-11-16 (exceptions in the GC heap, D63; the throw measured, BENCHMARKS.md); step 7 done 2026-11-17 (liveness: the maps null dead reference locals, D65; measured, BENCHMARKS.md); step 8 done 2026-11-17 (the review: a `pyc` typed-`select` defect and two limits fixed, no JIT finding; the fuzz run with `--refs` triaged); implemented 2026-11-17); (6) the artifact format (container: ELF64, D59; [S0014](specs/S0014-artifact-format.md) steps 0-6 and [S0015](specs/S0015-boundary-convention.md), the boundary convention of D70, are implemented (2026-11-23; the answers are D73): the writer and the strict reader, instantiation from a file, the loader's rules, the committed v1 files, trampolines in every file, file identity across six CI rows and the independent readers; S0014 step 8, the review without the implementers' reasoning, done 2026-11-23 and its findings closed; S0014 implemented. Since then the **working freeze of v1** (maintainer, 2026-11-23): the format of S0014 and the context ABI with S0015's boundary are the project's working ABI, not a release. Nothing in them changes silently: a change goes through a spec or a decision and updates the documents and the tests, without a version bump. The numbers in the file stay `format_version` 1 and `ctx_abi_version` 1 (0 in `EI_ABIVERSION` is what any ELF carries and is refused), so v1 is the current version. **The final freeze of v1** comes before the merge to `main`, once the micro-compiler from our C sources (D68) is built to wasm and natively, the C reference loader (D36) with the native compiler embedded (x86-64, aarch64) compiles and runs modules, and the same loader built without the compiler runs files cross-compiled by the wasm build and the committed files (maintainer, 2026-11-24; S0016's `jit-sljit` is a step towards it); the order after it (maintainer, 2026-11-23): (a) the sljit backend of the PoC (`poc/sljit/sljit-be`, `jit-sljit` under our Python core, spec parity and CoreMark parity, D68) moved onto the S0015 boundary, as the first real second compiler: a store mixing `jit-x86_64` and `jit-sljit` modules, sljit's own bridge and `tail_switch` (form 2b; the "none" value of word 9 left v1, S0016) and sljit's own trampolines in its files ([S0016](specs/S0016-sljit-on-the-boundary.md): steps 0-6 done, docs in step 7: `jit-sljit-x86_64` and `jit-sljit-aarch64` at spec parity in-process and through files, the store's sets of trampolines, mixed stores both ways, the depth of the Python JIT of each architecture, CoreMark at 0.98 (x86-64) and 0.95 (aarch64) of the Python JIT's, BENCHMARKS.md; D74; condition (a) is met: S0016's final review is closed (step 8), and the remaining conditions are (b) and (c) above); (b) the C reference loader (D36) in its own spec, written from the contract with the Python loader as its oracle (the spec suite through files on both loaders and the refusal corpus of S0014 step 8, both to agree), loading the files of both compilers; (riscv64, maintainer, 2026-11-24: the research under QEMU, S0016 "Toward the other sljit architectures", found no change to the v1 contract, all of it is additive (`e_machine` 243, convention id `lp64d`, `isa_level` numbering); riscv64 can go in parallel with or after the C loader and is not a prerequisite of the final freeze; about 500-550 lines of code and 150 of documents); (c) the micro-compiler the C loader embeds (D68: our core in C over sljit, generating code through our own thin backend interface, the C counterpart of D39, as static inline functions so LTO inlining stays; sljit is its main implementation, hand-written backends serve ISAs sljit lacks, maintainer, 2026-11-24) is specified by [S0020](specs/S0020-c-micro-compiler.md) (approved by the maintainer 2026-12-02, D78: the core reads wasm directly, one entry point wasm in, `.wbo` out; target `jit-micro-<arch>`; steps 0-10 all before the final freeze, riscv64 after); the two options that were on the table (maintainer, 2026-11-23): loaded as wasm (`<arch>.wasm` of MICRO-COMPILERS.md, or several modules, e.g. a shared core with a backend per architecture; run on an interpreter or as its own precompiled `.wbo`, D60) or compiled into the loader natively for the architecture the loader is built for; decided: natively for the C loader (2026-11-24), and on the Python side delivery (a) (maintainer, 2026-12-02, S0020 Q1): `.wasm` in the wheel, `.wbo` only as the local cache (a shipped `.wbo` is tied to the compiler string and the context ABI it was built for). Fixed already (maintainer, 2026-11-23): the Python package stays pure Python, never a binary wheel; it may carry micro-compilers only as `.wasm` or `.wbo` data; a C loader can be built by anyone from the repository's C sources with a C99 toolchain and CMake alone (C99 as sljit; CMake so other projects can embed it through `FetchContent_MakeAvailable`), no Python, with written instructions. So the repository builds two things: one universal pure-Python wheel (`py3-none-any`) that carries the universal binaries, the micro-compilers as `.wasm`/`.wbo` (architecture-dependent, OS-independent, D23); and the native C variant, the loader with its compiler, without Python, for any other host). The C variant (maintainer, 2026-11-24). One set of C sources (our core over sljit) builds two ways: to wasm, for bootstrap, precompiling and cross-compiling on any wasm runtime; and natively, statically embedded in the C loader for the architecture the loader is built for (x86-64 and aarch64 for now; no compiler `.wbo` for the C loader). The C loader has a build option without the compiler, for small memory (microcontrollers, microservices): it then runs only AOT files cross-compiled for it on a PC by the wasm build of the same compiler. The GC collector stays a wasm module and takes the same path as any module: compiled on first need by the embedded compiler, or, without the compiler, supplied as one more AOT file (or its `.wbo` linked into the binary as data); a build option without GC leaves the collector and the GC heap out for devices whose modules use no GC. When this works, a tool or written instructions help build a C loader without the compiler together with a wasm module's AOT file and the GC collector to embed., right after GC because it freezes the kernel boundary that runtime modules rest on (ARCHITECTURE.md, "The kernel and runtime modules"; the instantiation work and the segment libcalls stay host code, a C host implements them in C (D72, maintainer 2026-11-22; RUNTIME-MODULES.md); when it is fixed, revisit the environment variables that change code bytes, `WABOROS_JIT_PAD`, `WABOROS_JIT_LOOP_ALIGN` and `WABOROS_PYC_BR`: they also change artifacts and any cache of them, D35; maintainer, 2026-11-10: they stay until then), one LIR vocabulary and the C loader, then `aarch64.wasm`; (7) threads (after the format, as an amendment inside space the format reserves for them: D58), then the flag-only proposals; statically linked AOT artifacts (user modules compiled ahead of time and linked into a native binary with the system linker, for platforms without executable memory at run time, such as an iOS app) come after threads, or after WASI, as an amendment of v1: the format spec keeps three rules for them now (a loader ignores `sh_flags` of `.waboros.*` sections; it finds entries through a payload, never by a global symbol's name, so names can take a per-artifact prefix later; unknown sections are skipped), maintainer, 2026-11-16 (D62, [STATIC-BUILDS.md](STATIC-BUILDS.md)) (WASM-PROPOSALS.md). In parallel: the corpus. Differential fuzzing (maintainer, 2026-11-04): a nightly scheduled CI job, outside `ci` and `platforms` and never blocking, runs `tools/fuzz.py` (it exists since S0010 step 0, comparing `pyc` with `pyc` + `bropt.py`, TESTING.md; since 2026-11-05 its mode `--targets pyc,jit,wasmtime` compares `pyc`, `jit-x86_64` in guard and explicit mode and Wasmtime, and the job is `fuzz-nightly.yml`) for 1-2 hours; a divergent module is not fixed at once but kept as a run artifact with a short description (which targets differ, on which export), and the findings are triaged before each large spec closes (exceptions, GC) and before phase 5 ends. The project-wide campaign with WASI stays in phase 6.
* **The micro-compiler in the Python package** (maintainer, 2026-11-24; after (c) above, before the
  final freeze at least as a prototype that shows the v1 contract does not block it; MICRO-COMPILERS.md,
  "The main use"; its own spec). Pieces, none planned as a step yet:
  * the wheel carries `<arch>.wasm` as data (or a `.wbo`, item (c)); on first use the Python JIT
    compiles it once to a native `.wbo` and caches it; later modules go through it;
  * the loader accepts the micro-compiler's files by the architecture rule (architecture,
    `format_version`, `ctx_abi_version`, the GC-related `features_required` bits) instead of the exact
    compiler string, and runs its bridge and `tail_switch` from its file (phase 6's deferred items
    of S0015, moved here);
  * a runtime service that runs the micro-compiler as a wasm instance and takes the `.wbo` it emits;
  * whether it replaces the Python JITs as the default on x86-64/aarch64 ([JIT-AS-WASM.md](JIT-AS-WASM.md)).
  * **Where the cache lives** (open; a proposal, not a decision, maintainer 2026-11-24): the first
    usable place of (1) `WABOROS_CACHE_DIR` (`off`: in memory only); (2) the virtual environment,
    `<venv>/.waboros-cache`, when `sys.prefix != sys.base_prefix` and it is writable (one waboros
    version per venv, removed with it, can be warmed when an image is built); (3) the user's cache
    directory (`$XDG_CACHE_HOME/waboros`, `~/Library/Caches/waboros`, `%LOCALAPPDATA%\waboros`,
    computed with the standard library only); (4) the process's memory (the micro-compiler is compiled
    on every start). Every place passes RISKS.md R1's checks (owner and permissions, checksum,
    versions, ISA) before anything is mapped executable, so a read-only or shared venv falls through
    to (3). The same chain may serve phase 6's module cache, with `compilers/` (never evicted) and
    `modules/` (LRU) beside each other. A cache directory that waboros creates gets a `.gitignore`
    containing `*` at creation (maintainer, 2026-11-25; as pytest's and ruff's caches do), so a
    `<venv>` or `WABOROS_CACHE_DIR` inside a repository is never committed; a directory that
    already exists is left as it is. Still to decide: the key (waboros version, architecture, ISA
    level, `format_version`, `ctx_abi_version`, GC `features_required` bits), two processes compiling
    the micro-compiler at once (accept the duplicate or lock), and whether caching is on by default.

Order (maintainer, 2026-11-01): SIMD (S0005) -> the rename to `waboros` with the packaging for publishing (LICENSE,
setuptools + setuptools-scm, coverage/publish workflows, dependabot; D40)
as its own step (D40, done 2026-11-02) -> guard pages (D29; done 2026-11-03) -> the rest below.

* What remains of the opcode set, in stages (TARGETS.md), on **every** JIT target in step:
  SIMD (done, S0005), memory64 (done, S0009), relaxed SIMD (done, S0008), exceptions (done, S0012), GC; then, extending the list
  (maintainer, 2026-11-03; [WASM-PROPOSALS.md](WASM-PROPOSALS.md): the goal is parity with Wasmtime's
  defaults, then its flags): **wide arithmetic** (done, S0008) and **threads** (both on by default in Wasmtime 50),
  then the flag-only proposals, each behind an option of ours: custom page sizes, compact imports,
  stack switching, shared-everything threads. What a backend lacks is
  `unsupported` until it is written (D25). Floats, tables, `memory.grow`, bulk memory, reference types,
  multi-value and tail calls were done in phase 3.
  For the GC spec: at every call the operand stack is in slots (values are flushed before calls, as before; S0007 added no temporaries), but pinned locals stay in pool registers across calls; either
  reference-typed locals are never pinned, or stack maps cover the pinned registers.
* **Platform tests through cibuildwheel** (maintainer, 2026-11-03; before S0006 step 5, Android):
  waboros is one pure wheel, but cibuildwheel runs a test command on every platform of the map in
  TARGETS.md (Android emulator x86_64, iOS simulator, musllinux, the QEMU architectures i686, armv7,
  ppc64le, s390x, riscv64, Pyodide). It refuses a pure wheel, so a small test-only harness package
  with an empty C extension that depends on waboros is built per platform and runs our tests (the
  pattern of py-wasmext's coremark example). Publishing does not use cibuildwheel (maintainer): the
  one `py3-none-any` wheel is still built by `uv build` in `publish.yml`. The waboros wheel under
  test is built from the repository root by cibuildwheel's `before-build` hook and found by the
  test environment through `PIP_FIND_LINKS` (as py-wasmext does for Android and Pyodide), so
  waboros's own packaging is not touched. Per-platform test commands carry pytest flags and
  environment (`WABOROS_JIT_BOUNDS=guard|explicit`, `WABOROS_JIT_REQUIRE=1`, `-k` subsets), so most of
  the CI test matrix moves there, not only the platform jobs (the spec cache and WAT-compiled modules
  are prepared on the host and shipped with the tests where a sandbox has no network or wasmtime).
  The aim is one matrix over every target the project supports: the Python versions (cp311 to
  cp315, the free-threaded builds, PyPy if cibuildwheel still builds it), every OS and architecture
  of the map, and every JIT variant (`jit-x86_64`, `jit-aarch64`, each in guard and explicit mode;
  `pyc` where there is no JIT); a platform is supported when its cell is green.
  Done (2026-11-03): the harness in `ci/harness/` and `.github/workflows/platforms.yml`, run on every push and
  pull request like `ci`; it is the only place where macOS, Windows and Android are tested, and it also runs
  the spec suite on the JIT platforms (`ci/harness/spec.py`). The `os`, `macos-pythonorg` and `android` jobs and the
  macOS and Windows legs of `arm64` left `ci.yml`.
  Principle (maintainer, 2026-11-03): the matrix is as narrow as it can be without losing a
  behaviour difference that matters now; ppc64le, riscv64, s390x and iOS are off (armv7l joined the arm job natively later) (the same
  `pyc`; riscv64 gets a micro-compiler later, the others never, D48). A platform is added deliberately, and its own issues are
  dealt with then, not by fixing micro-bugs on every target now. The jobs are grouped by runner
  (cibuildwheel runs several architectures and Python versions per job); the exotic architectures
  stay reachable as optional jobs (armv7l native on the arm runner; ppc64le, s390x, riscv64 one
  QEMU runner each), run on request and non-blocking. Later (maintainer, 2026-11-03): once Wasm 3.0
  is covered on `pyc` and both JITs and the context ABI and the artifact format are frozen, the work
  splits into parallel tracks (one agent on WASI, another on a compiler for a further platform),
  and a platform taken on that way makes its job (QEMU or other) mandatory. Which Python versions and
  platforms `pyc` needs is decided by a measurement of where its behaviour actually differs.
  cibuildwheel itself is a dev dependency (`uv add --dev cibuildwheel`: its version is pinned in
  `uv.lock`, CI runs `uv run cibuildwheel`, dependabot updates it).
  It replaced the hand-made Android, macOS and Windows jobs and added the pyc-only platforms; the jobs that need our own tools or emulator flags stay (QEMU `qemu64`
  without SSE3+, QEMU with BTI enforced, D35 dumps, MDWE, the objdump/llvm-mc ISA gates, native
  CoreMark). Where wasmtime has no wheel (Android, Pyodide, Linux i686 and armv7l) the WAT of the tests is read
  from a cache filled on the host (`tests/watcache.py`, TESTING.md); tests that need the oracle skip.
* **`pyc`: host-dependent results** (maintainer, 2026-11-03). Measured over CPython 3.11-3.15(t), PyPy,
  i686, armv7, aarch64 and s390x ([PYC-PLATFORMS.md](PYC-PLATFORMS.md)). Done: `f32.demote_f64` and
  `sqrt` of a signalling NaN give a quiet NaN on every host (3.14, PyPy: 0 failures), and `OverflowError`
  is mapped to the out-of-bounds trap (i686: 244 -> 88 failures). Done (D46): a `pyc` generation mode
  that carries f32/f64 as int bit patterns, chosen at import by a probe on 32-bit x86 (x87 quiets
  signalling NaNs in any Python float); i686 CPython 3.13: 0 failures, 64-bit output unchanged.
* **Guard pages with a JIT-emitted signal handler** (`poc/w2jit_guard.py`: +20–25 % on CoreMark, the gap
  to Cranelift was mostly the bounds checks), per OS and architecture (Linux `sigaction` +
  `ucontext` offsets, macOS also SIGBUS, Windows a vectored exception handler), `sigaltstack` per thread
  for stack overflow; the default where verified (D44, which supersedes D43's opt-in), explicit checks the
  only mode of a new architecture; the steps in S0006 (done: Linux glibc x86-64 and aarch64, Linux musl x86-64, macOS, Windows x64 and arm64, Android x86_64; the artifact step moved to the artifact-format spec);
  bounds-check elimination where guard pages are not available.
* **Code placement** (after S0007, done; LESSONS 51): a loop's speed moves by up to ±10 % when
  code before it changes size (S0007 step 1, `swizzle`, on a Xeon). Two hypotheses were tested apart:
  (1) loop-header alignment to 16 or 32 bytes with NOPs; (2) Intel's JCC erratum (a branch that
  crosses or ends on a 32-byte boundary is not cached in the decoded-µop cache). **x86-64: done
  (2026-11-05), not implemented** (BENCHMARKS.md, "Code placement on x86-64"; LESSONS 85): on the dev
  VM's Xeon (Emerald Rapids, not in the erratum's list) both are refuted as stated; speed follows the
  hot loop's offset mod 64. Inner-loop headers aligned to 64 gave CoreMark +5.3 % but `swizzle` 18 % slower
  and the corpus geomean −0.9 %, for +10 % code, so it fails the rule (a gain over CoreMark, the kernels and
  the corpus beyond the spread; maintainer, 2026-11-05). Alignment to 32 (CoreMark about +4 % in two
  sessions) only if revisited. **aarch64: measured** natively on the CI arm runner (Neoverse-N2,
  2026-11-09; BENCHMARKS.md, "Code placement on aarch64"): pads move CoreMark by about 3 % and `swizzle` by
  about 12 %; alignment to 32 gives CoreMark +1.2…1.4 % but `dot` or `nearest` lose in one bounds mode each,
  for +4.5…6 % code, so it fails the rule as on x86-64. Decision (maintainer, 2026-11-10): **not implemented, closed for
  aarch64**. The knobs `WABOROS_JIT_PAD` and `WABOROS_JIT_LOOP_ALIGN` stay, off by default (see item (6)); `placement-arm.yml` reruns the
  sweep by hand.
* Trap frames, fuel and epoch checks (the interrupt word is polled already, phase 3); Ctrl+C via the
  waiting main thread.
* **Entry bookkeeping without a restore in a `finally`** (D51): on PyPy a `KeyboardInterrupt` at a
  JIT entry or exit can leave the store's depth and `active` raised; derive them instead (for
  example reset when the outermost entry finds no JIT frame below), then drop the PyPy skip of D34's
  stochastic test.
* **The JIT compilers as AOT-compiled wasm modules** ([JIT-AS-WASM.md](JIT-AS-WASM.md), draft,
  maintainer 2026-11-05): port, then replace the Python backends; a decision point (Dn) once the
  artifact format below is fixed; criterion byte identity and portability to non-Python hosts.
* **Micro-compilers on sljit: decided** (maintainer, 2026-11-17, D68): no hand-written port; the
  micro-compilers are our core in C over sljit. History of the question (maintainer, 2026-11-16): The x86-64 experiment `poc/sljit/sljit-be/` (our core over sljit, D56
  site records and SIMD through `sljit_emit_op_custom`) passes every directory `jit-x86_64` claims, exceptions and memory64 included (third update,
  2026-11-16: 64 228 commands on `jit-x86_64`, `jit-sljit` x86-64, `jit-aarch64` and `jit-sljit`
  aarch64 under QEMU, `spec_diff` 0 both ways), at CoreMark parity (99-101 %), with no process
  address in the code. If the micro-compilers are our core in C over sljit, the
  oracle becomes behaviour (spec suite, `spec_diff`) instead of bytes. The choice no longer blocks
  freezing part 3: a Store uses one compiler and each compiler has its own register table (D64; *amended by D70: one boundary ABI per architecture, compilers mix in a store from phase 6, the internal register tables stay each compiler's*).
  Deferred until the same
  check on aarch64: done under QEMU 2026-11-16 (parity with `jit-aarch64` in both bounds modes,
  `poc/sljit/sljit-be/`); left: native arm64 timings, BTI landing pads, and the per-function frame size (*settled for `jit-sljit` by S0016: CoreMark 0.946 of `jit-aarch64` on the arm64 runner, `bti jc` / `bti c` custom words, 16 bytes a level without a pre-pass through `xcall` / `ccall`; D67's pre-pass stays with the C core*; sljit fixes the
  local size at `sljit_emit_enter`: 96 bytes per frame against 32, so the depth under the default
  budget is about 5 400 against 16 400; the fix is decided: a pre-pass over the body tells `func_begin` what the function needs, D67;
  it is implemented with the C core). Then D48,
  MICRO-COMPILERS.md and JIT-AS-WASM.md are amended.
* **One LIR vocabulary** before porting to the micro-compilers (MICRO-COMPILERS.md; maintainer,
  2026-11-25: a planned step right before the micro-compiler's spec (c), checked by identical
  `jit_dump` lists): the operation names that are strings today in several places become one enumerated list, defined once,
  together with fixing the artifact format in this phase; in C (D60) they become enums anyway, so
  one list is ported instead of several naming schemes. *[S0019](specs/S0019-lir-vocabulary.md),
  step 1 done 2026-11-30: `jit/common/lir.py`, every consumer on it, code identical on the three
  JITs in both bounds modes; reviewed. Q4 done 2026-12-01: `jit-sljit` implements the low layer
  (`ll_*`), so the bounds, end and element checks exist once (D53).*
* The contract of ARTIFACT.md (format v1, context ABI v1, baseline-ISA sequences, CPU feature
  detection) is **fixed here**, after two architectures have shaped it, together with artifact
  serialization; the C reference loader runs in CI and the runtime services are specified (D36). The
  container is ELF64 (D59, [ARTIFACT-CONTAINER.md](ARTIFACT-CONTAINER.md)) and the format is written
  and read by the package ([S0014](specs/S0014-artifact-format.md), steps 0-6 done); open: the review
  (step 8), the freeze, the C reference loader. `Module.serialize`, the cache and `waboros compile`
  stay in phase 6.
* Win64 hardening (the second entry trampoline and `VirtualAlloc` exist; `platforms.yml` runs the tests and the spec suite on
  Windows x64 and ARM64 and macOS x86-64 and arm64, TARGETS.md; Windows ACG is open, RISKS R2);
  macOS arm64 and Windows on ARM are done in phase 4.
* Differential fuzzing against wasmtime (`wasm-smith`): the nightly non-blocking job `fuzz-nightly.yml` runs it (`tools/fuzz.py --targets`; TESTING.md; findings triaged, not fixed at once). With a corpus
  of real programs, the scalar-gap investigation and WASI through fusedwasi, all of which can run
  beside phase 5: [REAL-PROGRAMS.md](REAL-PROGRAMS.md) (maintainer's note, draft).

## Phase 6 — runtime API, WASI, CLI
*Status: started (maintainer, 2026-11-25): the public Python runtime API, [S0018](specs/S0018-python-public-api.md) approved (D77), in parallel with the C loader (S0017); WASI and the CLI get their own specs later.*

* `Engine`, `Config`, `Store`, `Module`, `Linker`, `Instance`, externs, `Caller`, `Trap`/`TrapCode`,
  limits, in the shape of wasmtime-py (not a drop-in), over the internal engine interface the spec
  runner has used since phase 1.
* Choose the WASI host (open question 2), and with it whether WASI's computing part becomes a runtime module (RUNTIME-MODULES.md, item 8); WASI 0.1 and fused 0.2 through it (needs multi-memory, planned right after
  phase 3 on both targets).
* `Module.serialize`/`deserialize` and the thin/fat files (D18) on top of the cache of phase 2 and the
  artifacts of phase 5.
* CLI: `run`, `compile`, `wast`, `settings`/`targets`, `cache`.
* Differential tests against wasmtime on real programs.
* **`Store.close()` and a context manager** (maintainer, 2026-11-19, ROADMAP "Memory of dropped
  stores" (c)): release a store's memories, GC heap, code and contexts at once, not when the cyclic
  GC finds the cycle (LESSONS 135); after `close`, every use of the store or its instances raises.
* **GC handles released by the host** (maintainer, 2026-11-10, with S0013 Q10; amended
  2026-11-25 by S0017 Decision 11: the Python runtime already releases a handle when the host drops
  it, through a weak entry whose finalizer marks the slot for release at a safe point, and the C
  loader has `waboros_ref_release`; what stays here is scopes and the public API). One contract for every host
  (Python, MicroPython, a C loader, the runtime as wasm), Wasmtime's model: root scopes released
  together when they close, explicit long-lived roots released by `unroot`, generation-checked
  handles. Host conveniences on top (Python: `with store.scope():`, optionally a finalizer that
  marks the entry for release at a safe point), never the mechanism itself.
* **S0015's deferred items** (D70, [S0015](specs/S0015-boundary-convention.md), "Compatibility"):
  the per-architecture compatibility rule in the loader (architecture, `format_version`,
  `ctx_abi_version` instead of the exact `compiler` string; thin files of other compiler versions);
  executing a foreign compiler's blob (executable memory, W^X, instruction cache);
  the trampoline compare moved from `read` to store attach. *(Done in-process by S0016 step 2:
  mixed stores of several compilers of one architecture, the walk's sets of entry and restore
  points, one compiler per bridge address checked at instantiation; the real-second-compiler test
  is S0016 step 3, with `jit-sljit`, done on both architectures in step 5.)* The flags that must agree within a store
  (S0015 Q4) are decided there too, together with what the shared GC heap and collector need (maintainer, 2026-11-24): every module of a store agrees on `ctx_abi_version` (the heap layout, the GC and RTT words, `IS_SUBTYPE` and the stack-map format are part of it) and on every `features_required` bit that touches the GC heap or the collector; a file compatible on its own is refused in a store whose heap it does not match. Also deferred from S0015's review (step 6):
  * before a foreign C entry runs in a store, a C entry that takes a private hop status from its
    body must be sure the status came from its own body (M5: true today by construction);
  * D71's precondition: a blob copy is never shared between compiler strings, enforced at store
    attach (in-process: at instantiation since S0016 step 2; a foreign blob's copy in phase 6);
  * a CET/GCS test under Intel SDE or on enforcing hardware (no runner has either);
  * the hex bytes of each reference listing of `entry` (ARTIFACT.md part 3);
  * the cost of the Win64 `entry`'s xmm saves (not measured).
* **JIT code visible to debuggers and profilers** (maintainer, 2026-11-10, with S0013 Q3): the GC's
  frame walk uses return addresses and site tables, not a frame-pointer chain, so `perf`, `gdb` and
  native profilers cannot unwind through JIT frames or name them. Options to weigh then: a perf map /
  jitdump file (names and code ranges), GDB's JIT interface, unwind info registered for the code, or
  frame pointers as a `Config` switch (measured first: Wasmtime always keeps them).

## Phase 7 — more architectures
*Status: not started.*

* **Pointer (S0016, maintainer, 2026-11-24):** [S0016](specs/S0016-sljit-on-the-boundary.md),
  "Toward the other sljit architectures", lists per architecture what `jit-sljit` and the C
  micro-compiler would need, riscv64 first; the size of riscv64 there (about 500-550 lines of code
  and 150 of documents, measured under QEMU) replaces the earlier 300.

* **riscv64 only** (D48): as a micro-compiler on the proven core after `aarch64.wasm`
  (MICRO-COMPILERS.md); CI under QEMU user-mode. It is added by a micro-compiler, the encoder test
  and the integer-core spec commands; the shared core does not change. s390x, armv7, mips32el,
  ppc64le, loongarch64, i686 and the rest stay on `pyc` (s390x was excluded by the maintainer; the
  reasons are in D48).
* **Order (D48 amendment, maintainer, 2026-11-25):** riscv64; then the 32-bit PC targets i686 and
  armv7 through sljit; then the 32-bit microcontrollers (v2). LoongArch64 is not a target; s390x,
  ppc64le and MIPS are not a priority (a sljit backend on request only, later); Pyodide/wasm32 is
  not a JIT priority, its CI cell stays as a cheap `pyc` check.
* **Later, not a first priority (D48 amendment): the sljit track.** One D39 backend on sljit's API
  under the ported core, shipped as `sljit-<arch>.wasm`, may give those architectures a JIT,
  verified against `pyc` under QEMU ([SLJIT-BACKEND.md](SLJIT-BACKEND.md), `poc/sljit/`). Its first
  step (the sljit backend for x86-64 under our core) was done as a proof of concept on 2026-11-04:
  spec parity and about 100 % of our backend on CoreMark (SLJIT-BACKEND.md). With it, the D25
  question of instruction polyfills as runtime modules (RUNTIME-MODULES.md, item 7).
* **32-bit and microcontroller targets** (maintainer, 2026-11-24; they may come only in ABI v2, and
  v1 must not block them; the provisions are in ARTIFACT.md part 3 and the S0014/S0015 Changes).
  Many MCU ISAs (Thumb-1 such as RP2040, Xtensa such as ESP32) are not supported by sljit and get
  hand-written backends behind the C core's backend interface (D68). Open points:
  * big-endian 32-bit ISAs (MIPS BE, PPC32) are accepted as v2;
  * epochs (`EPOCH_DEADLINE`) must use a 32-bit-readable counter when they are designed;
  * mark-compact for small memories ([GC-SMALL-MEMORY.md](GC-SMALL-MEMORY.md));
  * a cap on the runtime's tag identities (today `range(1, 1 << 63)`, `targets/jit/common/instance.py`)
    so that they stay below 2³², and on canonical type ids;
  * a test switch that moves an i32 memory on every grow (explicit mode) and the GC heap at every
    `ALLOC`, run over the spec `gc/` and `exceptions/` directories, to prove that code reloads the
    base (code, later).
* **Guard pages on musl aarch64** (maintainer, 2026-11-25: a v2 candidate): a fault handler on
  this row for the Python runtime and the C loader together, so that the two loaders keep
  agreeing (S0017 Decision 10); until then both run explicit files there (the JIT itself runs
  there since our own I-cache flush, S0004). Android arm64 moved earlier: the handler exists,
  opt-in (`WABOROS_JIT_BOUNDS=guard`), and a device or arm64 emulator run would make it
  `verified`.
* **`pyc`: fold a constant expression chain** (2026-12-08): a pure constant chain (`i32.add` of
  constants) still becomes one Python statement per operator, so 300 000 of them take ~1.5 GB in
  CPython's `compile()` (LESSONS 175); folding it at translation time (`pure_const` exists in
  `pyc/codegen.py`) is a codegen step of its own, with a measurement.
* **`pyc` code shapes for CPython's JIT** (maintainer, 2026-12-09: not now): with CPython 3.15's JIT
  on, `pyc` CoreMark moves +2.6 % (noise); short loop shapes run 10-30 % faster, word loads do not,
  and loop bodies over ~30 statement pairs run 1.4-1.9 times slower (BENCHMARKS, "CPython 3.15 JIT on
  `pyc`'s code shapes"). Shorter loop bodies or compact-int arithmetic would be a `pyc` speed
  exception with its own spec, measured on CoreMark on CPython 3.11-3.15 with the JIT on and off and
  on PyPy, slowing none of them.
* **sljit patches upstream** (maintainer, 2026-12-02, S0020 Q2): the patch set the micro-compiler
  carries over the sljit pin so sljit generates for the target architecture inside wasm (the
  word type, no `cpuid`, no-op flush and W^X, pinned feature macros) is proposed to sljit later,
  when the maintainer can make the contribution; until then it stays our patch.
* **ISA extensions above the baseline** (maintainer, 2026-11-24: after v1, in this backlog): a
  compatible addition under v1 (an artifact already declares `isa_level`/`isa_features`), each
  variant with its own spec and a measurement (D24, D33, D42); the candidates per level are in
  [ISA-LEVELS.md](ISA-LEVELS.md). For `jit-sljit` a level sets sljit's `cpu_feature_list` from the
  declared level, never from the running CPU.

## Phase 8 — `mpy` target
*Status: not started.*

* `.mpy` ahead of time and on-device source; `@native` where it helps; avoid the `mpy-cross` large
  function bug (LESSONS.md 17).
* Research: lower HIR to `@micropython.viper` code (machine-word ints, `ptr8/16/32` memory) so that
  MicroPython's own emitters become native back ends on every MCU architecture its ports support
  (Thumb, Xtensa, RISC-V, …) without an encoder of ours; inline assemblers (`asm_thumb`, `asm_xtensa`)
  for the hottest functions (TARGETS.md, "MicroPython's own native emitters as JIT back ends").
* Port the translator to run on MicroPython if on-device compilation is wanted.
* **`pyc` output on MicroPython** (maintainer, 2026-11-27): not now. `pyc` stays as it is for
  CPython and PyPy; running wasm as Python code on MicroPython is this phase's `mpy` question. What
  breaks today and why a module dict is not enough is LESSONS 169; the probe is
  `poc/mpy_pyc_probe.py` (CoreMark and 17 spec files pass on MicroPython 1.29 with its patches). The
  design to evaluate first: functions in tables, exports and imports as small objects with
  `__slots__` (type key, tail body, function), so the key travels with the function and nothing
  leaks; measured against today's attributes on CPython and PyPy.
* **A `.wbo` loader as a MicroPython module** (maintainer, 2026-11-26; a goal, no spec yet): the C
  loader built without the compiler (S0017, `WABOROS_WITH_COMPILER=OFF`, and without GC or guard
  where the device needs neither), as a user C module of the firmware or a dynamic native module
  (natmod `.mpy`), so that MicroPython loads wasm compiled on a PC as machine code at run time,
  swapped without reflashing, with host imports as MicroPython callables through D75's single
  `host(ctx, slots, word)`; code copied into executable RAM (IRAM on ESP32; ARTIFACT's copy rule).
  Why (the maintainer's experience on microcontrollers): wasm3 barely fits and is slow there, while
  wasm2c is fast but needs the firmware rebuilt per module; a small loader plus `.wbo` keeps
  compiled speed and dynamic loading. Needs the 32-bit format (v2), the Thumb/Xtensa backends behind
  D68, explicit bounds; the loader's size per build comes from S0017's measurement step 6.1.

## Open questions
1. **Minimum Python.** Resolved by D19: 3.11 (the PoC's 3.8 and 3.4 `--legacy` measurements stay as
   history).
2. **The WASI host.** fusedwasi's Python twin (candidate; 0.1.0b1-b3 released 2026-11-05, D8, with the limits of a preopen on Windows; 0.1.0a1 was runtime-independent and ran on
   wasmtime, wasm3 and wasmext, D8; not tried with waboros yet),
   an own implementation, or another; and what WASI means on MicroPython (open question 6).
3. **Parallelism of `pyc` guests**: yield points only, or also subinterpreters (3.12+/3.14),
   free-threaded builds, a process with shared memory (ARCHITECTURE.md, "Long calls and the GIL")?
4. **Wasmtime options with no meaning here** (`cranelift_*`, `profiler`, `signals_based_traps`, …):
   accept and ignore, or reject?
5. **NaN payloads in `pyc`**: settled by D46: a mode that carries f32/f64 as int bit patterns, the default
   only where the host's floats quiet a signalling NaN (32-bit x86); elsewhere Python floats stay.
6. **WASI on MicroPython**: a slim twin, or fusedwasi compiled to wasm and translated by waboros itself
   (then each language/target needs only a thin layer of OS primitives)?
7. **Pyodide**: `pyc` runs there today; a separate track later (maintainer), not a JIT target (D48). The experiment in
   [PYODIDE.md](PYODIDE.md): the guest rewritten into an Emscripten side module and loaded with
   `ctypes.CDLL` runs CoreMark at 92–95 % of direct `WebAssembly` in Node, sharing Pyodide's heap;
   open: isolation (bounds checks), traps, grow, tables, D25 parity, browsers.
8. **Free-threaded CPython (no GIL)**: shared memories and atomics in `pyc` need real synchronisation. Plan (maintainer, 2026-11-04): the threads spec ("Next", item 7) carries a free-threaded section: an audit of all process-wide mutable state (registries, caches, counters, the store claim) for races without the GIL, the synchronisation of shared memories and atomics in `pyc`, and a stress test on 3.15t (several stores in parallel; a shared memory with atomics).
9. **Name** — settled by D40: the project is `waboros`; the rename was done on 2026-11-02.
10. **Version skew** — settled by D18: no embedded runtime, exact match or regenerate; fat files carry
   the wasm. Left: the known-bad compiler list (where it lives, how it is updated).
11. **Components on the fly**: accept a component and fuse it at load time (then compile and cache the
   core module by the component's hash) by running **meld compiled to wasm on waboros itself**, shipped
   as a data file in the wheel (Apache-2.0): no native dependency and no second fuser to keep in sync.
   **Checked (meld 0.66.0, BENCHMARKS.md):** meld builds without patches for `wasm32-wasip1` (CLI,
   2.7 MB, 16 WASI p1 imports), `wasm32-wasip2` (component, 2.9 MB) and — best for this use —
   **meld-core alone for `wasm32-unknown-unknown`** behind a ~40-line wrapper (1.7 MB, **no imports at
   all**: `meld_alloc` / `meld_fuse` / `meld_out_ptr` / `meld_out_len`; attestation set to
   `reproducible`, there is no wall clock without WASI). It uses only MVP + sign-ext + `memory.copy` /
   `memory.fill` (no SIMD, no multi-value, no `trunc_sat`), and **the PoC's `pyc` already runs it**:
   meld fusing its own p2 build gives output byte-identical to the same run on wasmtime, in 44 s on
   PyPy and 253 s on CPython (wasmtime 1.05 s) — acceptable once per component with the cache, and the
   JIT will cut it. Still open: its coverage (resources, string transcoding, p3 async). Exports remain
   core functions; Python values need our own canonical-ABI lift at the boundary.
   Alternative without fusion (a component front end of our own as a wasm module, Wasmtime/jco model):
   [COMPONENTS.md](COMPONENTS.md) (draft); meld stays the plan.
12. **Targets in one Store**: one shared representation of memories, tables and globals with
   per-module fallback, or one target per Store (ARCHITECTURE.md, "State shared across targets")?
   Settled by D25: one target per engine and store. Left: `pyc` on a reserved `mmap` against a
   `bytearray`, to be decided by a measurement.
13. **Lazy compilation**: compile each function on its first call (JIT: a stub that compiles and
   patches; `pyc`: translate and `exec` per function) so the first load costs what is used, not the
   whole module (QuickJS: ~1.5 s JIT / ~5.7 s `pyc` for everything; BENCHMARKS.md, "Compile time on
   large modules"). Costs: a patchable call path, compilation in the middle of a call (re-entrancy,
   the GIL, executable-memory growth). Compare with eager compilation + cache before deciding.
14. **A self-hosting compiler in wasm, one module per architecture (research, after phases 4–6).**
   Shipping them pre-compiled: [MICRO-COMPILERS-SHIPPING.md](MICRO-COMPILERS-SHIPPING.md) (draft).
   The full note is [MICRO-COMPILERS.md](MICRO-COMPILERS.md) (maintainer).
   The maintainer's idea: our own compiler written in a language that compiles to wasm, shipped as one
   module per architecture — `x86_64.wasm`, `aarch64.wasm`, … (or a shared `core.wasm` plus a backend
   module per architecture, linked by imports). Each runs on any wasm runtime (`pyc` first), compiles
   itself into a native artifact for its architecture, then compiles everything else natively; run on
   another architecture it is a cross-compiler (D35). It emits our context ABI directly (S0003,
   D30–D37), stays small (the core and one backend), and a host in another language needs only a
   loader and the runtime services to compile as well as run (D36). Our Python JIT stays the
   reference: the wasm compiler's output must be byte-identical to the Python compiler's on every spec
   module and CoreMark, a strong and cheap correctness check. Timing: after phase 4 freezes the
   backend interface (a stable design to port, not a moving one), with a fixed artifact format
   (phase 5); WASI (phase 6) only if the compiler needs it. **First micro-compiler (maintainer,
   2026-11-02): `aarch64.wasm`**, a port of the existing aarch64 backend (the smaller one): the Python
   `jit-aarch64` is a ready oracle, so every spec module and CoreMark is checked byte for byte, which
   validates the ported core and the toolchain before anything new is written. **Then the third
   architecture**: riscv64 (phase 7) as a micro-compiler on the proven core instead of a third Python
   backend, checked by the spec suite under QEMU against `pyc` and Wasmtime (no byte oracle there).
   **How a micro-compiler starts on a machine** (`pyc` runs it; it never compiles): (1) bootstrap, once
   per machine: `pyc` runs `riscv64.wasm` as an ordinary wasm program and feeds it its own wasm; it
   emits a native artifact of itself — slow (`pyc` is ~150× slower than native code) but done once;
   (2) cache: that artifact is kept like any cached artifact, keyed by waboros version, architecture and
   ISA level; (3) from then on the runtime loads the native micro-compiler, which compiles every other
   module in milliseconds. Short path where a Python backend exists (x86-64, aarch64): our JIT compiles
   `x86_64.wasm` to native directly, no `pyc` step; the long path is only for architectures without a
   Python backend. Cross variant (D35): on an x86-64 machine our JIT runs `riscv64.wasm` and emits a
   native riscv64 artifact of the compiler, so a slow device can receive a ready compiler and skip
   the bootstrap. **The native micro-compiler is itself an ordinary JIT artifact**, so by D36 a host
   in another language loads it with its loader and runtime services and compiles any wasm with no
   Python and no bootstrap; the bootstrap is only how the artifact is first obtained or checked (a
   shipped one is verified byte-identical with a self-built one, D35). Needs: the fixed artifact format
   (phase 5); a small versioned contract of the compiler module itself (e.g. `compile(in_ptr, in_len)`
   returning the artifact in its memory: no WASI, no file system); one compiler artifact per
   architecture and ISA level. Cost: the compiler written again in Rust,
   Zig or C, and harder debugging than Python. waboros stays a compiler in Python (CLAUDE.md, BRIEF.md):
   it remains the bootstrap, the reference and the path for MicroPython and small devices.
   Alternative considered, also open: run an existing compiler built for `wasm32-wasi` (Winch or
   Cranelift) on waboros — an optimising tier without writing one, but several MB, its output has to be
   adapted to our ABI, and it needs WASI. Experiments: for either, the module size, the first run on
   `pyc`, the self-compilation time, memory, and code quality on CoreMark against the Python JIT. A
   shipped pre-compiled compiler artifact needs a reproducible build (byte-identical with a self-built
   one, D35) to keep the package auditable.
