---
title: The C reference loader
kind: spec
id: S0017
status: approved
superseded_by:
related: [D18, D23, D32, D34, D36, D47, D50, D54, D56, D58, D60, D61, D62, D64, D65, D66, D68, D69, D70, D71, D72, D73, D74, D75, D79, R2, R3, R6, S0001, S0003, S0006, S0013, S0014, S0015, S0016]
owner: maintainer
updated: 2026-12-21
---

# S0017 The C reference loader

## Summary
A loader and runtime for JIT artifacts written in C99 and built with CMake alone (D36, D60;
ROADMAP.md "Next" (6)(b)). It reads format v1 ([S0014](S0014-artifact-format.md)) with the same
checks as the Python reader, and instantiates a module from the file alone. It runs the module
under context ABI v1 with the boundary of [S0015](S0015-boundary-convention.md): its own
`entry`, host functions behind each compiler's bridge (with D75's word argument), traps,
interrupts, stack limits, the frame walk, the GC heap with the collector module, exceptions, and
stores that hold code of several compilers.

The Python loader is the oracle: `targets/jit/common/artifact.py`, `instance.py` and the runtime
services.

There are two builds: one embeds a compiler for its own architecture, the other has none and runs
only AOT files. This spec defines the loader and the **seam** where a compiler plugs in. It does
not define the compiler: D68's micro-compiler does not exist yet (ROADMAP "Next" (6)(c)). The C
loader is the second condition of the final freeze (ARTIFACT.md, Status; D73's amendments).

The maintainer fixed the following before this spec (2026-11-23 and 2026-11-24; ROADMAP "Next"
(6), [MICRO-COMPILERS.md](../MICRO-COMPILERS.md) "The C variant", D72), and it does not reopen
them: C99 and CMake only, no Python to build, under `native/` with S0016's CMake contract; two
builds, with and without an embedded compiler; the GC collector stays a wasm module, and a build
option leaves GC out; instantiation and the segment libcalls in C from the specification (D72);
artifacts architecture-dependent and OS-independent (D23), with nothing blocking 32-bit or MCU
targets; the oracle: the spec suite through files and the refusal corpus agree on both loaders, and
files of both compilers load.

## Decisions
Taken by the maintainer on 2026-11-24 on this draft's questions. The options and their costs are
in "Alternatives considered"; the dates are in "Changes".
1. **What it is**: a test tool for now, with an internal C API: no stability promise, no
   `find_package`, no install. The same sources become the C variant and the product by a later
   decision (D36's marker).
2. **Rows**: Linux glibc, macOS and Windows, on x86-64 and aarch64 (macOS x86-64 and arm64,
   Windows x64 and ARM64), all before the final freeze; Linux musl and Android join by Decision 8. The D47 exception for each is in "Rows".
3. **Harness**: the spec suite and the refusal corpus drive the C loader in-process through a thin
   ctypes shim (the S0001 engines `cloader-<target>`); `waboros_run` (load a file, call an export)
   runs CoreMark and the committed files under ASan/UBSan with no Python in the process; a C wast
   runner comes later, with the embedded compiler.
4. **Host calls** (D75): the bridge passes the context-word index, so host functions are called
   as `host(ctx, slots, word)`. The C loader has one static dispatcher, and the embedder's host
   function is `int32_t f(void *env, uint64_t *slots)`. D75 is implemented first (prerequisite
   P1).
5. **Data in the build**: `collector.wasm` as a committed `.c` array tied to the `.wasm` by a
   test; a collector `.wbo` through CMake's `file(READ … HEX)`; run-time supply stays; S0016's "no
   generated sources" reads "no generator outside CMake".
6. **Refusal agreement**: per corpus file, accept or refuse; for a refused file the S0014 step
   (1-6; for step 6 also the section); for an accepted file the inventory dump. The exceptions are the ones listed in "Designed exceptions to Decision 6". No corpus file may
   be refused through the Python loader's internal-exception path (`cannot load: …` in
   `artifact.load`). The step is carried by `ArtifactError.step` and `.section` in Python
   (prerequisite P2), and by `waboros_error.check` and `.section` in C.

Taken on 2026-11-25 on the revised draft's questions:
7. **Pre-D75 files** (former Open question 1, option (a')): no format bit. The only pre-D75 files
   are our own (the committed fixtures and per-run temporaries; no release and no cache wrote
   any). P1 regenerates the committed v1 set with `tools/make_v1_artifacts.py` (x86-64 and
   aarch64, guard and explicit, thin and fat) and adds a module with a host import that pins the
   D75 bridge. One or two pre-D75 files stay only for the Python loader's refusal of the old
   bridge bytes. The C loader requires files written after D75.
8. **Linux musl and Android are rows** (former Open question 2): musl on x86-64 and aarch64 under
   D47 (c), through `os_posix.c` and a container step; Android on x86-64 and arm64, with bionic's
   `libsigchain` for the handler beside ART and an emulator cell, as the Python runtime's S0006
   rows ("Rows").
9. **The fat-file SHA-256 check is S0014's step 1b** (former Open question 4, (a)): as the code
   does, a docs change in P2.
10. **No guard handler on musl aarch64; an opt-in one on Android arm64** (maintainer,
    2026-11-25; amended the same day, option A): the C loader mirrors the oracle's `guard_rows`
    and `verified` of `jit-aarch64`. On Android arm64 the Python runtime has the handler
    (bionic's `struct sigaction`, through libsigchain as on x86-64), selected only by
    `WABOROS_JIT_BOUNDS=guard`: the row is in `guard_rows`, not in `verified` (no device or
    emulator runs it, D47 rule 3), so `auto` gives explicit there and the C loader's step 9 has
    the handler with `WABOROS_GUARD` OFF by default. On musl aarch64 neither loader has one: the C
    loader refuses guard files there at step 5 and runs explicit files; a handler there is a v2
    candidate for both loaders (ROADMAP "Phase 7"), not a C-only exception.
11. **Handles given to the host are released** (maintainer, 2026-11-25; replaces S0013 Q10's
    "until phase 6" for both loaders): the Python runtime frees a handle when its `GcRef` or
    `ExnRef` is no longer referenced (a weak entry and a finalizer, the slot reused after the
    next safe point), and the C loader by an explicit `waboros_ref_release(store, handle)`. A
    released object is collected unless something else roots it; a held handle keeps its identity.
    Scoped handles (Wasmtime's `RootScope`) stay in phase 6. Implemented first in the Python
    runtime (its own step, before P1), then here. *(Amended 2026-11-25 by S0018 Decision 4: every
    handle slot carries a generation checked on each use, and explicit `root`/`unroot` handles
    exist besides release-on-drop; the C loader adopts the same model when its C API is public.)*
12. **Windows (step 8)** (maintainer, 2026-12-11, the step-8 plan's eleven answers):
    (1) the guard registry moves from `os_posix.c` to a shared `guard.c` (Windows is its second
    use); `os_*.c` keep only the handler and its installation. (2) The Windows runs are in `ci.yml`
    job `cloader` (`windows-latest`, `windows-11-arm`), not `platforms.yml`, which tests the
    installed wheel. (3) faulthandler in front of ours stays as written ("Risks"): pytest on
    Windows runs with `-p no:faulthandler`, no C API to move our handler to the front. (4) The CET
    test is a pytest reusing `tests/jit/test_guard.py`'s process launch (moved into a shared
    helper, its second use). (5) A refused CET registration is its own error with the Python
    loader's text, not "out of memory". (6) MSVC `/fsanitize=address` is required on x64; on ARM64
    it is tried once and the result recorded (it passed; required there too since 2026-12-16). (7) The shim finds the DLL in `build/native/Release`
    (the Visual Studio generator) or at `WABOROS_LOADER_LIB`. (8) `WABOROS_GUARD` is OFF on
    Windows until item 3 in guard mode passes on both Windows rows, then ON in its own commit
    naming the runs (as A8). (9) `waboros_guard_nonchaining` is a no-op returning OK on Windows (a
    vectored handler cannot be displaced). (10) Acceptance on Windows is fail 0 and an empty
    `spec_diff` against the Python loader through files on the same runner, not Linux's pass and
    skip counts; CoreMark times from a Windows runner may go to BENCHMARKS.md but are not required.
    (11) Stack bounds are `GetCurrentThreadStackLimits`' raw values, the guard region included, as
    the Python runtime. No Windows host runs here (wine fails in this container): before a push,
    the loader and `os_windows.c` are compiled with mingw-w64 (x64, linked) and with
    `clang --target=aarch64-w64-mingw32` (compile only); every run is in CI.
13. **macOS (step 7)** (maintainer, 2026-12-19, the step-7 plan's thirteen answers): (1) signals,
    not Mach exception ports, as the Python runtime and the oracle (S0006). (2) Code memory as
    `execmem.py`: `MAP_JIT` RWX on Apple arm64, written only by `os_exec_map`'s one copy between
    `pthread_jit_write_protect_np(0)` and `(1)`, then `sys_icache_invalidate`; a `MAP_JIT` area is
    never `mprotect`ed (`test_entry.c`'s rewrite takes the toggle path there). (3) `entry.c`'s
    AAPCS64 bytes run on macOS arm64 as they are (no x18, a frame record, sp 16-aligned, `bti jc` a
    NOP); an arm64e host (`ptrauth_calls`) is refused by `#error` (RISKS R6). (4) Stack bounds as
    `instance.py`: `hi = pthread_get_stackaddr_np`, `size = pthread_get_stacksize_np`, on the main
    thread `min(size, RLIMIT_STACK)` unless unlimited, `lo = hi - size + page`. (5) The handler on
    SIGSEGV and SIGBUS on both architectures, the `si_code > 0` filter kept, `raise` after restoring
    the previous action (LESSONS 57); `loader_guard` case 6 (a fault under `SIG_IGN`) is skipped on
    Darwin with its reason. (6) Chaining and `broken` as on Linux, on either signal, except a previous `SA_RESETHAND`,
    which xnu hides (LESSONS 179; the C handler cannot apply it); pytest keeps
    faulthandler on macOS. (7) The macOS runs are in `ci.yml` job `cloader` (`macos-26`,
    `macos-26-intel`), in their own step, not `platforms.yml`. (8) Both macOS rows are required; a
    re-run of the failed jobs on the same head counts as evidence (run id and attempt in "Changes");
    `timeout-minutes: 60`; after three attempts in a day with no runner the orchestrator asks
    whether to move the row to another pool. (9) Apple Clang `address,undefined` (item 8) is step 7d,
    required on both Macs, ctest and `waboros_run` only, with `handle_sigbus=0`; `function` tried
    once, and required since that try passed on both Macs (run 52186792443, maintainer 2026-12-28). (10) `WABOROS_GUARD` is OFF on Apple through 7b (CI's guard build with
    `WABOROS_CLOADER_GUARD=1`), then ON in its own commit naming both macOS runs (7c: run
    50890449947, both Macs; the guard build and the variable are gone). (11)
    Acceptance as Decision 12 (10): fail 0 and an empty `spec_diff` against the Python loader on the
    same runner; CoreMark `--check` required, its times not. (12) Before a push, the loader is
    compiled and linked for `aarch64-macos` and `x86_64-macos` with `uvx --from ziglang python -m
    ziglang cc` (not Apple Clang; nothing runs). (13) A hardened app that embeds the loader needs
    `com.apple.security.cs.allow-jit`: documented, not tested.

## Goals / Non-goals
* Goals:
  * the static library `waboros_loader` and the program `waboros_run`, built from the
    repository's C sources with a C99 compiler and CMake 3.21, as a top-level project or a
    subproject, on every row of "Rows";
  * a strict reader that accepts and refuses what `artifact.load` does, at the same S0014 step,
    apart from the designed exceptions;
  * instantiation, calls, host functions, traps, interrupts, stack limits, GC and exceptions that
    agree with the Python runtime on the spec suite through files:
    * `jit-x86_64` and `jit-aarch64` files on every row;
    * `jit-sljit-*` files and mixed stores on Linux glibc (D74: the sljit targets' only row);
  * the runtime scenarios of "Runtime tests" and the committed files ("Test plan", item 5);
  * the compiler seam, specified so that D68's micro-compiler plugs in without a change to the
    loader.
* What "reference" means: correctness and clarity before speed. Each rule cites the S0014, S0015
  or ARTIFACT.md section it implements. There is no fast path without a measurement (CLAUDE.md,
  "Measure, do not estimate").
* Non-goals:
  * a product: a stable C ABI, packaging, install, `find_package` (Decision 1);
  * the public API of phase 6;
  * host functions that no module imports (Wasmtime's `Func::new`): phase 6, through D75's shim
    module, which a build without a compiler gets as one more AOT file;
  * WASI, and any host-function library beyond what the tests need;
  * the compiler (D68), the compiler `.wasm`, cross-compilation, a C wast runner;
  * static builds (D62, [STATIC-BUILDS.md](../STATIC-BUILDS.md));
  * threads: words 6-9 of the libcall block stay zero (D58), and a shared memory is refused;
  * fuel and epochs: words 3 and 4 stay 0, since v1 has no flag for them;
  * `isa_level` above 1 (as the Python loader, S0014 "Known limitations of v1");
  * 32-bit hosts and MCUs: nothing here blocks them ("C99 rules"), but none is built.

### Rows (D47)
Per-OS code here means executable memory and W^X, address-space reservations, stack bounds, locks,
and the fault handler. The first row is Linux glibc x86-64.
* **Executable memory, reservations, stack bounds and locks** on every other OS come under
  **exception (a)**: without them the loader cannot run there at all.
* **The guard handler** on macOS and Windows comes under **exception (d)**: the maintainer's
  Decision 2 asks for these rows, for parity with the Python runtime's verified guard rows
  (S0006). Without the handler, guard files are refused and explicit files run: there is no crash,
  so (a) does not apply.
* **Guard rows are per architecture, as the oracle's `guard_rows`**: `jit-x86_64` has linux-glibc,
  linux-musl, darwin, win32 and android; `jit-aarch64` has linux-glibc, darwin, win32 and android
  (opt-in, not verified: Decision 10). On Linux musl aarch64 the C loader has no handler and
  refuses guard files at step 5.
  On a listed row the handler is ON only once item 3 in guard mode has passed in CI on that row
  (D47 rule 3); until then `WABOROS_GUARD` defaults to OFF there.
* **Where the handler code exists** (B8): in step 4 only under `__linux__ && __x86_64__ &&
  __GLIBC__`; aarch64 joins in step 6, macOS in step 7, Windows in step 8, Linux musl and Android
  in step 9, each when item 3 in guard mode passes in CI on that row. `WABOROS_GUARD` defaults to
  ON on Linux glibc x86-64 and aarch64 (A8) and on Windows x64 and ARM64 (Decision 12 (8)).
  Elsewhere it has no effect yet, and guard files are refused at step 5
  while explicit files run.
* **Linux glibc aarch64** (A8, step 6a): the handler's code exists under `__linux__ &&
  (__x86_64__ || __aarch64__) && __GLIBC__` from step 6a, and ctest and the guard-mode runs
  exercise it. `WABOROS_GUARD` stayed OFF by default on aarch64 in step 6a; a separate commit turned
  it ON once CI job `arm64` had passed item 3 in guard mode (run 48118746342; D47 rule 3; maintainer,
  2026-12-08), and added aarch64 to `shim.guard_row()`, so a build without the handler then fails the
  guard tests under `WABOROS_JIT_REQUIRE=1` instead of skipping them. In the meantime, with the
  default (no handler), the `cloader-*-aarch64` engines compile explicit code in `auto` mode
  (`tests/cloader/engine.py`), while `WABOROS_JIT_BOUNDS=guard` still fails at step 5. The same
  gate (`__aarch64__ && __linux__`) also builds the code on Linux musl aarch64 and Android arm64.
  Those are step 9's rows and are untested now.
* **Windows x64 and ARM64** (step 8b, Decision 12 (8)): the vectored handler's code exists under
  `_WIN32` on both architectures from step 8b; `WABOROS_GUARD` stayed OFF by default there until CI
  job `cloader` had passed item 3 in guard mode on both Windows rows (run 48989061643, head 711aa7c),
  then a separate commit turned it ON and added Windows to `shim.guard_row()`. CI's Windows step runs
  the default build since then (no second `-DWABOROS_GUARD=ON` build).
* The DECISIONS.md record that D47 (d) asks for ("the decision record says so") is D76, written at
  approval.
* **Linux musl** comes under **exception (c)**: it reuses `os_posix.c` with no line of its own
  beyond the libc's headers, needs no new CI infrastructure (the `python:3.13-alpine` container of
  the `jit` job gains a step; an Alpine container on the `arm64` runner), and adds no interaction
  class. S0006's musl step is the evidence for the handler (the same `sigaction` path, musl 1.2.6).
* **Android** comes under **exception (d)** (Decision 8): the same `os_posix.c`, but the handler
  must be installed through libc's `sigaction` inside an app, where ART's libsigchain interposes
  it, and it needs the NDK build and the Android cell.
* aarch64 is not a D47 row; its differences are per architecture: cache flush, BTI, the PC field.

| row | per-OS code | exception | CI |
|---|---|---|---|
| Linux glibc x86-64 | `os_posix.c`: `mmap`/`mprotect`, `pthread_mutex`, `pthread_getattr_np`, `sigaction(SIGSEGV)`; on the main thread of every Linux row, the top of `[stack]` in `/proc/self/maps` minus `RLIMIT_STACK` (`_stack_bounds`) | the first row | `ci.yml` `cloader` (new), `ubuntu-latest` |
| Linux glibc aarch64 | the same file; `__builtin___clear_cache`, `PROT_BTI` when `AT_HWCAP2` has BTI, the PC from `uc_mcontext.pc` | per architecture | `ci.yml` `arm64` native; `arm64-bti` (QEMU `-cpu max`, BTI enforced) |
| macOS x86-64 | `os_posix.c` (Apple parts): stack bounds from `pthread_get_stackaddr_np`/`_stacksize_np` and the main thread's rlimit; the handler on `SIGSEGV` and `SIGBUS` | (a) for memory and stack bounds (`pthread_getattr_np` does not exist); (d) for the handler | `ci.yml` `cloader` `macos-26-intel` (Decision 13 (7)) |
| macOS arm64 | as above, plus `MAP_JIT` with `pthread_jit_write_protect_np` around every code write, `sys_icache_invalidate`, the PC by `arm_thread_state64_get_pc` | (a): Apple silicon refuses executable pages without `MAP_JIT` (R2); (d) for the handler | `ci.yml` `cloader` `macos-26` (Decision 13 (7)) |
| Windows x64 | `os_windows.c`: `VirtualAlloc`/`VirtualProtect`/`VirtualFree`, `SRWLOCK`, `GetCurrentThreadStackLimits`, the Win64 `entry`; the vectored handler with CET continuation targets | (a) for memory, locks, stack bounds and `entry` (no `mmap`; a Windows host calls in Win64); (d) for the handler | `ci.yml` `cloader` `windows-latest` (Decision 12) |
| Windows ARM64 | the same file, `FlushInstructionCache`, the PC from `ContextRecord->Pc` | as Windows x64 | `ci.yml` `cloader` `windows-11-arm` (Decision 12) |
| Linux musl x86-64 | `os_posix.c` unchanged; the Linux main-thread stack rule matters here too: musl's `pthread_getattr_np` reports only the mapped part of the main stack | (c) | `ci.yml` `jit`, `python:3.13-alpine` container (`apk add build-base cmake`) |
| Linux musl aarch64 | the same; the instruction-cache flush is `__builtin___clear_cache`, which the toolchain resolves at **link time** (libgcc's or compiler-rt's `__clear_cache`, linked statically into the program). S0006's musl aarch64 limit was a **run-time** lookup by the Python runtime in an image without `libgcc_s`; a ctest checks that the flush is present and that code written twice runs the second version. No handler (not an oracle guard row): explicit files only | (c) | `ci.yml` `arm64`, an Alpine container |
| Android x86-64 | `os_posix.c` with bionic: the handler installed through libc's `sigaction` (never a raw syscall), so in an app process libsigchain makes it a user handler called after ART's (S0006 step 5); `broken` also covers the child-process reset that S0006 documents (a `vfork` child sets the handled signals to `SIG_DFL`) | (d) | `platforms.yml` Android cell, x86_64 emulator |
| Android arm64 | the same, with `__builtin___clear_cache`; the handler as on Android x86-64, OFF by default (the oracle's row is in `guard_rows`, not `verified`: Decision 10) | (d) | built in the Android cell (NDK cross build); run on an arm64 emulator where the cell's runner has one, else build-only until a runner does: step 9 reports which |

* macOS uses signals, as the Python runtime does (S0006 step 3), not Mach exception ports.
* **What is new on Windows.** The code that ARTIFACT.md's Win64 listing matches already runs on
  the Windows runners in-process: it is the Python runtime's `entry`. So are the bytes of the
  `win64` bridge blob: the runtime assembles its own copy. Three things are new: a copy of a
  file's blob executed as found in the file, the C `entry` bytes, and the dispatcher's call in
  Win64.
* Before step 8, the Win64 `entry` bytes and a file's `win64` bridge with `dispatch` run on Linux
  through an `ms_abi` C function, as `tests/sljit/test_win64_bridge.py` does for the sljit blob
  ("Runtime tests").

## Interface

### Where it lives
```
native/
  CMakeLists.txt          restructured (step 0) + the loader's options and targets
  loader/
    waboros.h             the only public header: the internal C API
    read.c                ELF container and payloads, S0014 steps 1-6, cexpr parse and types,
                          the frozen lookup, the inventory dump
    sha256.c              module_sha256 of a fat file and of the collector file
    instance.c            context layout, linking, instantiation, calls, `dispatch`, services
    gc.c                  heap, type-info and function-type records, GC services, the walk, roots,
                          the collector's driver (absent with WABOROS_WITH_GC=OFF)
    collector_wasm.c      collector.wasm as a committed byte array (Decision 5)
    entry.c               the runtime's `entry` and `sp_stub` per architecture and convention as
                          byte arrays, tied to `entry.py` by a test
    guard.c               the guard registry and guard_claim (the handlers' lookup), shared by both
                          os files (Decision 12 (1); step 8b)
    os_posix.c            Linux and macOS: memory, locks, stack bounds, the signal handler
    os_windows.c          Windows: memory, locks, stack bounds, the vectored handler
    compiler.h            the seam
    internal.h            what the loader's files share (not API): the engine and module structs,
                          the os_* and entry prototypes, the context word numbers (step 2)
  tools/waboros_run.c     the program: run an export, --dump, --check
  tests/loader/           ctest self-tests (C, no Python) and the libFuzzer target
tests/cloader/            the Python side (tests only): the shim, the engines, the corpus, the
                          Python dumper, `make_files.py`
```
The loader does not depend on sljit. A build without a compiler compiles no sljit source.

### CMake
**Step 0 restructures `native/CMakeLists.txt`.** Today a missing submodule is a `FATAL_ERROR`
whatever is built, and `WABOROS_BUILD_TESTS` requires `WABOROS_SLJIT_SHARED`. After step 0, the
sljit part and its tests are behind `WABOROS_SLJIT`. S0016's contract holds:
* CMake 3.21;
* embedding by `FetchContent_Declare` + `FetchContent_MakeAvailable` (`SOURCE_SUBDIR native`) or
  by `add_subdirectory`, never `FetchContent_Populate`;
* `target_*` properties only; `WABOROS_*` options; `waboros_*` targets with `waboros::` aliases;
* tests only when `PROJECT_IS_TOP_LEVEL` or `WABOROS_BUILD_TESTS`.

| option | default | meaning |
|---|---|---|
| `WABOROS_LOADER` | ON | `waboros_loader` (`waboros::loader`, static) and `waboros_run` |
| `WABOROS_LOADER_SHARED` | `PROJECT_IS_TOP_LEVEL` | `waboros_loader_shared` for the shim (tests; `WINDOWS_EXPORT_ALL_SYMBOLS` on Windows) |
| `WABOROS_WITH_COMPILER` | OFF until D68's compiler exists | link the embedded compiler through the seam |
| `WABOROS_WITH_GC` | ON | the heap, the GC services, the collector's driver; OFF: `heap` 1 files refused at load |
| `WABOROS_GUARD` | ON on the guard rows verified in CI ("Rows") | the fault handler; OFF: `BOUNDS_GUARD` files refused at step 5 |
| `WABOROS_COLLECTOR_WBO` | empty | a collector `.wbo` embedded with `file(READ … HEX)` |
| `WABOROS_SLJIT` | `WABOROS_WITH_COMPILER` or a top-level build | S0016's `waboros_sljit` and its tests |
| `WABOROS_FUZZ` | OFF | the libFuzzer target `waboros_fuzz_read` (item 9; A7), linked with `-fsanitize=fuzzer` |

* Sanitizer and fuzzing flags come from the top-level command line (`CMAKE_C_FLAGS`). For the
  fuzzer this is `-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all` (Clang): libFuzzer's `main` is
  linked into `waboros_fuzz_read` alone, never into the other programs (A7).
* **The Win64 test build** (A6, step 6c; Linux x86-64, GCC or Clang, tests only): a static library
  `waboros_loader_win64`, the loader's sources compiled with `WABOROS_TEST_WIN64`. It runs the
  `win64` convention on Linux: `entry.c` maps the Win64 `entry` bytes (tied to
  `x86_64.runtime("win64")` by `test_entry_bytes.py`), `waboros_enter` calls them through an
  `__attribute__((ms_abi))` pointer, the reader takes the `win64` record as the running one (as
  on Windows x64), and `dispatch` is `ms_abi`. The ctest `loader_link_win64` runs
  `tests/loader/test_link.c` against it on the committed host file. It is what step 8 runs on
  Windows, before step 8.
* Compilers: GCC and Clang on Linux (musl: Alpine's GCC), Apple Clang, MSVC on Windows (the
  runners' defaults), and the NDK's Clang through CMake's Android toolchain file (step 9).
  Step 0 confirms that CMake accepts `C_STANDARD 99` with MSVC, with clang-cl as the fallback.

### C99 rules
* `C_STANDARD 99`, `C_EXTENSIONS OFF`, `_DEFAULT_SOURCE`, as S0016. `os_posix.c` alone defines
  `_GNU_SOURCE` before its first include, for `Dl_info`/`dladdr`, `pthread_getattr_np` and
  `REG_RIP`. Warnings are `PRIVATE`:
  `-Wall -Wextra -Wconversion -Wvla` (GNU, Clang) and `/W4` (MSVC).
* No VLAs and no `alloca`: native stack belongs to wasm code (the headroom rule, S0015).
* Every payload field is assembled from bytes (`rd_u32(p)`), never read by casting a file pointer,
  so alignment and strict aliasing cannot break the reader, and it runs on any host.
* Sizes and offsets are `uint64_t`. Every count is checked against the bytes left before use
  (S0014, "Conventions"), and every sum before it is formed. There is no signed overflow, no
  shift by the width, and no `long` (32 bits on Windows).
* Memory shared with code (the context, value stack, memories, tables, heap) is accessed as
  `uint64_t` arrays or with `memcpy`.
* The context is the instance's last member, a flexible array `uint64_t ctx[]`, so `dispatch`
  finds its instance by subtracting `offsetof`.
* One implementation-defined step: an executable address becomes a function pointer by a cast from
  `uintptr_t`. POSIX and Windows define it.
* **Locks** (`os_*.c`: `pthread_mutex_t` or `SRWLOCK`, behind three functions):
  * one per process: the handler's installation, the non-chaining images, and the guard
    registry's writers, since one handler and its registry serve every engine. The handler reads
    the registry with no lock: an entry is published after it is written, and retired with `hi`
    zeroed first (S0006, "Registry");
  * one per engine: the type-id and tag-id registries and the trampoline copies;
  * one per store, as Python's `interrupt_lock`. `waboros_store_interrupt` takes it to walk the
    instance array (which instantiation grows under the same lock), and the outermost entry takes
    it to clear the word.
* **One thread per store** (Python's `StoreState.enter`/`claim`):
  * the owner's thread id is recorded on the first entry, under the engine lock (the claim is
    atomic);
  * an entry, a host-side grow or table operation (`waboros_memory_grow`, `waboros_table_*`) or
    an instantiation from another thread returns `WABOROS_E_THREAD` before anything changes;
  * nesting is allowed;
  * a claim outside an entry (instantiation, a host-side grow) is released, so a store built on
    one thread may run on another.
* `INTERRUPT` (any thread) is an aligned `volatile uint64_t` store, single-copy atomic on x86-64
  and aarch64. C11 atomics wait for D58.
* Every call returns a status and fills a `waboros_error`. Nothing aborts and nothing prints. A
  malformed file, a trap, a wrong value or a failed allocation is a status, never a crash of the
  host process.

### C API (internal; Decision 1)
The API serves the tests and `waboros_run` and changes with them. It is shaped so that a product
can add to it without removing anything.
```c
typedef struct waboros_engine waboros_engine;   /* registries, trampoline copies, handler, locks */
typedef struct waboros_store  waboros_store;    /* one thread at a time */
typedef struct waboros_module waboros_module;   /* a read artifact */
typedef struct waboros_instance waboros_instance;
typedef int32_t (*waboros_host_fn)(void *env, uint64_t *slots);
enum waboros_code {        /* never a trap number: the trap is in `trap` */
  WABOROS_OK, WABOROS_E_NOT_OURS, WABOROS_E_REFUSED, WABOROS_E_NEEDS_COMPILER,
  WABOROS_E_NO_GC_BUILD, WABOROS_E_NO_COLLECTOR, WABOROS_E_LINK, WABOROS_E_TYPE,
  WABOROS_E_ARG, WABOROS_E_THREAD, WABOROS_E_TRAP, WABOROS_E_INTERRUPT, WABOROS_E_EXCEPTION,
  WABOROS_E_HOST, WABOROS_E_LOST, WABOROS_E_RESOURCE, WABOROS_E_INTERNAL,
  WABOROS_E_GUARD };       /* 17, last: no number moves (B1) */
typedef struct {
  int32_t code;            /* enum waboros_code */
  char check[4];           /* E_NOT_OURS, E_REFUSED, E_NEEDS_COMPILER: the S0014 step as
                              Python's ArtifactError.step: "1", "1b", "2" ... "6" */
  char section[24];        /* step 6: the payload's section name */
  uint32_t trap;           /* E_TRAP: the trap code 1-18 */
  uint64_t tag;            /* E_EXCEPTION: the tag identity */
  uint32_t npayload;       /* E_EXCEPTION: payload slots, kept in the store until the next call */
  char msg[200];
} waboros_error;

int waboros_engine_new(const waboros_compiler *c /* NULL: none */, waboros_engine **, waboros_error *);
int waboros_engine_set_collector(waboros_engine *, const uint8_t *wbo, size_t n, waboros_error *);
int waboros_module_load(waboros_engine *, const uint8_t *b, size_t n, waboros_module **, waboros_error *);
void waboros_engine_free(waboros_engine *);
void waboros_module_free(waboros_module *);
int waboros_module_dump(const waboros_module *, char *buf, size_t *n);
/* step 6b: the header flags (bit 0 BOUNDS_GUARD, bits 8-15 guard_log2), and the type of a function export as
 * waboros_functype's bytes (E_ARG: no such function export or `cap` too small; E_TYPE: a GC reference) */
uint32_t waboros_module_flags(const waboros_module *);
int waboros_module_export_func(const waboros_module *, const char *name, waboros_functype *, uint8_t *types, size_t cap, waboros_error *);
/* the imports in order: names point into the module, valid while it lives; kind WABOROS_EXTERN_* (E_ARG: `i` past the end) */
size_t waboros_module_import_count(const waboros_module *);
int waboros_module_import(const waboros_module *, size_t i, const char **module, size_t *module_len, const char **name, size_t *name_len, uint32_t *kind, waboros_error *);
int waboros_store_new(waboros_engine *, const waboros_store_config *, waboros_store **, waboros_error *);
void waboros_store_free(waboros_store *);  /* its instances too; the engine outlives its stores */
typedef struct { uint32_t kind; uint32_t index; waboros_instance *inst; } waboros_extern; /* step 2's layout */
/* host-made externs (spectest's, a host's own) */
int waboros_host_func(waboros_store *, waboros_host_fn, void *env, const waboros_functype *, waboros_extern *, waboros_error *);
int waboros_memory_new(waboros_store *, uint64_t min, uint64_t max /* ~0: none */, int a64, waboros_extern *, waboros_error *);
int waboros_table_new(waboros_store *, const waboros_reftype *, uint64_t min, uint64_t max, uint64_t init, waboros_extern *, waboros_error *);
int waboros_global_new(waboros_store *, const waboros_valtype *, int mut, const uint64_t *v, waboros_extern *, waboros_error *);
int waboros_global_get(waboros_store *, const waboros_extern *, uint64_t *v /* 1 or 2 slots */);
int waboros_global_set(waboros_store *, const waboros_extern *, const uint64_t *v, waboros_error *);
int waboros_memory_data(waboros_store *, const waboros_extern *, uint8_t **base, uint64_t *size);
int waboros_instantiate(waboros_store *, waboros_module *, const waboros_extern *imports, size_t n,
                        waboros_instance **, waboros_error *);
int waboros_export(waboros_instance *, const char *name, size_t len, waboros_extern *);
int waboros_call(waboros_store *, const waboros_extern *func, uint64_t *slots, size_t nslots, waboros_error *);
int waboros_exception_payload(waboros_store *, uint64_t *slots, size_t n);
void waboros_store_interrupt(waboros_store *);              /* any thread */
/* references held by the host (the store's handle table, part 3) */
uint64_t waboros_extern_word(waboros_store *, void *host);  /* (h << 2) | 2 */
void    *waboros_extern_host(waboros_store *, uint64_t word);
uint64_t waboros_rooted(waboros_store *, uint64_t handle);  /* its object's current word */
int      waboros_ref_kind(waboros_store *, uint64_t handle); /* WABOROS_REF_STRUCT, _ARRAY, _I31, _EXN; -1 */
void     waboros_ref_release(waboros_store *, uint64_t handle); /* Decision 11; unknown: no effect */
/* host-side operations: the one-thread rule, a lost store refused */
int waboros_memory_grow(waboros_store *, const waboros_extern *, uint64_t delta, uint64_t *old, waboros_error *);
int waboros_table_grow(waboros_store *, const waboros_extern *, uint64_t delta, uint64_t init, uint64_t *old, waboros_error *);
int waboros_table_get(waboros_store *, const waboros_extern *, uint64_t i, uint64_t *v, waboros_error *);
int waboros_table_set(waboros_store *, const waboros_extern *, uint64_t i, uint64_t v, waboros_error *);
void waboros_host_message(waboros_store *, const char *msg); /* in a host function: its status 13's text */
int  waboros_guard_nonchaining(const void *addr, const char *reason); /* process-wide: the image holding addr never chains */
```
* **`WABOROS_E_GUARD`** (B1): a call into a store with guard code while the handler chain is
  broken ("Calls, traps, exceptions"). The message is Python's `guard.LOST` text with the reason
  of `broken` in parentheses, as `guard.check()`.
* **`waboros_guard_nonchaining`** (B1): `dladdr(addr)`'s `dli_fbase` joins a small fixed set of
  images under the process lock. It returns `WABOROS_E_ARG` when `dladdr` finds no image and
  `WABOROS_E_RESOURCE` when the set is full; on a row without a handler it records nothing and
  returns `WABOROS_OK`. `reason` (kept, not copied) is the text `broken` reports when that
  image's handler is above ours; the shim passes Python's ("an interpreter's handler
  (faulthandler or signal) above ours"). With NULL, the loader's own text names the image's path
  last ("a handler of a non-chaining image above ours: PATH"), so a cut message keeps its closing
  parenthesis; that text differs from Python's and is not a contract (A12). The reason gets
  60 bytes of the 200-byte message after the `LOST` prefix (4a review).
* **Values** are part-3 slots: an i32 is zero-extended, a v128 takes two slots.
* **References at the API** (arguments, results, globals, tables, a host function's slots), as
  `_StoreStacks.from_raw`/`to_raw`:
  * a funcref is a record address;
  * a host value is a host word `(h << 2) | 2` from `waboros_extern_word`;
  * an i31 of the any hierarchy is its word `(v << 1) | 1` (Python gives an int);
  * any other non-null reference of the any, extern or exn hierarchy (a struct, an array, an
    exception, an i31 seen as an externref) is a **handle** `n << 2`, n from 1. One handle per
    object, as Python's `gcrefs`: the C store (`instance.c`, not the shim) maps each word to its
    handle, gives the same handle each time the object crosses, and remaps after every collection
    (`collect.py`, B5). A handle lives until `waboros_ref_release` (Decision 11); its slot is
    then reused, and the object, if nothing else roots it, is collected. `waboros_ref_kind` gives a handle's kind for the spec runner's
    `NON_NULL` check; a host word is told by its low bits.
  * `waboros_call`, `waboros_global_set` and `waboros_table_set` check every reference before
    anything runs, as `to_raw` does: a record of this store with a matching type, a live host
    word, an i31 in range for a type that takes one, or a handle of this store whose object fits
    the type. Otherwise they return `WABOROS_E_TYPE`.
* `waboros_call` requires `nslots >= max(nparams, nresults)` (two slots per v128), else
  `WABOROS_E_ARG`, and writes the results over the arguments.
* **The exception at the failing entry**: when an entry returns 14, `waboros_call` reads the tag
  identity and the payload from the object at once, before any wasm or collection runs, as
  `_uncaught` does. References in the payload are rooted as handles. The values are kept in the
  store until the next call.
* `waboros_store_config`: `max_wasm_stack` (default 512 KiB, `DEFAULT_BUDGET`) and the value-stack
  size (1 MiB, `VSTACK_BYTES`).

**Step 3's precisions** (amendments of 2026-12-02, "Changes"):
```c
typedef struct { uint32_t nparams, nresults; const uint8_t *types; } waboros_functype; /* params, then results */
```
* **`waboros_functype`** (A3): `types` holds one byte per value: `0x7F` i32, `0x7E` i64, `0x7D` f32,
  `0x7C` f64, `0x7B` v128, `0x70` funcref, `0x6F` externref (nullable abstract references only).
  `waboros_instantiate` requires the import's function type to be **exactly** these, else
  `WABOROS_E_LINK`. This is a deliberate difference from the oracle: Python's `link.py` checks no
  host function's type; Wasmtime does. The spec suite has no host function and cannot see it.
* **Host-made externs** (A4): an extern with `inst` NULL is host-made, of the store it is passed
  with; `index` numbers the store's host externs of its kind. `waboros_host_func` makes one of kind
  `WABOROS_EXTERN_FUNC`; `waboros_call` on it calls the function directly.
* **Exported imports** (A5): `waboros_export` returns the exporter's `{kind, index, inst}`.
  Linking checks the exporter's declared type (as `link.py`, `_tidx(src.module, idx)`) and uses the
  origin's object (current size, declared maximum). `waboros_call` on it runs the origin; for a host
  function, the function directly (claim, depth and the status mapping of "Host calls"), as
  `JitInstance.call` does. A recorded deviation (review of step 3b): unlike Python's raw call of
  the host function, this direct call masks i32/f32 results and checks reference results as
  `dispatch` does on the wasm path; safe, and consistent with that path. It never consumes the
  interrupt words: only an outermost JIT entry does.
* **Host words** (A10): `waboros_extern_word` returns 0 when the store has no room (2³⁰ − 1 host
  values); `waboros_extern_host` returns NULL for a word that is no live host word.
* `waboros_host_message` sets the text of the current host call's 13 ("Host calls"); `waboros_memory_grow`
  and `waboros_table_grow` follow the one-thread rule (`WABOROS_E_THREAD` from another thread);
  `waboros_memory_data` gives a memory's current base and size, valid until the next grow.
* **Deferred** (A2): `waboros_memory_new`, `waboros_table_new`, `waboros_global_new`,
  `waboros_global_set`, `waboros_table_get` and `waboros_table_set` (with `waboros_valtype` and
  `waboros_reftype`, not yet defined) come with the first step whose tests need them; step 3 has none.
* **Resource messages** (A12, not a contract): the C loader copies the Python runtime's texts for
  a table or memory it cannot allocate ("out of memory (failed to allocate N bytes)", "failed to
  reserve N bytes", "memory minimum size of N pages exceeds memory limits"), since
  `test_huge_table_minimum_is_out_of_memory` compares them. A host function's reference result
  that fails its check (A11) gets one generic text ("a host function's reference result does not
  match its type"), not `to_raw`'s reason for the case: the status (13) is the contract.
* **The walk check's first error** (A12, step 5b, not a contract): the C loader checks each frame
  (a frame base in the value stack, the dead slots nulled, every reference slot valid) while it walks,
  and the segments against the active entries after; `walk.check` walks first, then compares the
  segments, then checks the frames. When several errors coexist, the first text reported can differ;
  both give 13.

**Step 5's precisions** (amendments of 2026-12-06, "Changes"):
```c
enum { WABOROS_REF_STRUCT, WABOROS_REF_ARRAY, WABOROS_REF_I31, WABOROS_REF_EXN };
/* internal.h, tests only (C1): exported from the shared library, not API */
typedef struct {
  uint8_t *heap;                 /* the GC heap's base; NULL: no heap */
  uint64_t cap, lo, end, cursor, limit, committed;
  uint64_t collections, roots_calls, roots_words;   /* counts since the store was made */
  uint64_t exit_record, vstack;  /* addresses: {sp, pc, frame}; the value stack's base */
  uint64_t entry_ret, entry_saved; /* the runtime entry's return point; its saved block from sp */
  uint64_t code;                 /* the instance's module code (0 when `inst` is NULL) */
  uint64_t host_bridge;          /* the instance's context word 8 (step 6b, D71; 0 when `inst` is NULL) */
  int lost;
} waboros_debug;
int waboros_debug_get(waboros_store *, const waboros_instance *inst, waboros_debug *);
```
* **Test introspection** (C1): `waboros_debug_get` is declared in `internal.h`, not in
  `waboros.h`: not API, but exported from `waboros_loader_shared` for the shim's runtime tests
  (the exit record of A9, the heap's numbers, the ROOTS batches, the heap base for a corrupted
  word, `lost`, the instance's `HOST_BRIDGE` for D71's test).
* **Return values** (C2): `waboros_exception_payload` copies the `npayload` slots of the exception
  of the last failing entry and returns `WABOROS_OK`; with no exception kept, or `n < npayload`, it
  returns `WABOROS_E_ARG`. `waboros_rooted` gives 0 and `waboros_ref_kind` −1 for an unknown or
  released handle. An i31 that crosses as an externref is a handle of kind `WABOROS_REF_I31`.
* **In every build** (C6): the handle and payload calls exist with `WABOROS_WITH_GC=OFF` too:
  `waboros_ref_kind` gives −1, `waboros_rooted` 0, `waboros_exception_payload` `WABOROS_E_ARG`,
  `waboros_ref_release` does nothing, and `waboros_engine_set_collector` returns
  `WABOROS_E_NO_GC_BUILD`.
* **Host function types** (C7) stay A3's (nullable abstract funcref and externref only); anyref and
  exnref host types wait for phase 6. An externref argument that holds an object or an i31 reaches
  the host as a handle ("References at the API").
* **Deferred** (A2) stays: step 5's tests need none of those six functions.

### Host calls (D75)
Every import word and every libcall and GC-service word in use holds the address of one static
function, `int32_t dispatch(uint64_t *ctx, uint64_t *slots, uint32_t word)`. The bridge calls it
in the host's convention, with `word` in `edx` (SysV), `r8d` (Win64) or `w2` (AAPCS64). It does
what `Instance._host` and its callback do (`instance.py`, `_host`):
1. Find the instance from `ctx`. **Best-effort check**: `word` must be an import, libcall or
   service word of the instance's layout, and `ctx[word]` must be `dispatch`. Otherwise it returns
   13: "host call with an invalid word".
   * This cannot reliably catch a pre-D75 bridge. Such a bridge leaves a live value in the
     third-argument register: on aarch64 `w2` is a pool register, on SysV it is the low half of
     `slots`, on Win64 `r8` is the exit record. Since every such word of a context holds
     `dispatch`, a stale value inside the range passes the check and calls the wrong function.
   * **So the C loader requires files written after D75** (Decision 7). No format bit tells them
     apart: the only pre-D75 files are our own fixtures, kept for the Python loader's refusal
     test, and no C test loads them. The check stays as a defence against a corrupt file.
2. Save the store's next frame and set it to `slots + 8 · max(n, m)` (the nested-entry rule, B1).
3. Call the import's `f(env, slots)`, or the loader's own service. For an import whose type has
   references (`_ref_host`), the reference arguments are first put in their API form ("C API";
   a word that is no reference of the store gives 13). On status 0, each reference result is
   checked as `to_raw` checks a `waboros_call` argument and put back as its word; a failed check
   gives 13 with `to_raw`'s reason as its text (A11).
4. On status 0, mask each result to its type (`_masks`: i32 and f32 to 32 bits), so slots stay
   zero-extended.
5. Map the status:
   * 0 and the statuses 1-10, 12, 13 and 16-18 pass (Python's `_TRAP_STATUSES`: every `TrapCode`
     but 14; the oracle's `TrapCode` has no 11 and no 15);
   * any other value (11, 14, 15, above 18, the private range) becomes 13, with the message "host
     function returned status N" kept in the store (S0015: a host never returns 14, and no
     private status leaves a bridge).
6. When the status is 0 and the store runs guard code: check that the handler chain is still
   intact ("The guard handler", rule `broken`). A broken chain gives 13 and the S0006 message.
   This holds for every call through `dispatch`, host imports and libcalls alike, as every
   callback of the oracle goes through `_host` (B4).
7. When the status is still 0 and the store is lost (a nested call's collection failed and the
   host went on, D61): 13 with the lost message, so wasm never resumes on a half-moved heap
   (`callback`, instance.py). There is no check before the call, as in Python: a store becomes
   lost only inside a call, every entry refuses a lost store, and this check stops the return.
8. Restore the store's next frame. As the last action, write the status to `ctx[HOST_ERROR]`
   (D34).

* The text of a 13 is the one the host set with `waboros_host_message` during the call, else
  "host function returned status 13"; `waboros_call` returns it in `msg` (truncated). With nested
  calls (A8): `dispatch` clears the text before it calls `f`, and a `waboros_call` that returns
  `WABOROS_E_HOST` hands the text out and clears it, so an outer host function that returns 13
  without a message of its own gets the default text, never an inner call's. So a host function
  sets its text last, just before it returns 13: a text set before a nested call is cleared by the
  inner `dispatch`. `waboros_host_message` from a thread that is not the store's owner is ignored.
* **D34 at the C boundary**: the status is `f`'s return value and `dispatch` writes it, so a host
  that never writes its status cannot exist in C. The hazard moves to the shim: an exception that
  escapes a ctypes callback makes it return 0. **Shim rule**: each callback catches every
  exception (`BaseException`) and returns 13 with `waboros_host_message`. This is a deviation from
  `test_a_host_that_never_writes_its_status_fails`, which maps to a shim test; an exception raised
  after the callback's `try` still returns 0 (A13, "The harness").
* An import from another instance of the store is that instance's record, called directly (D32).
* With `WABOROS_JIT_WALK_CHECK=1`, `dispatch` first runs `walk.check`'s assertions ("The walk,
  roots and a collection"), as `_checked` does.

### The compiler seam (`compiler.h`)
```c
typedef struct waboros_compiler {
    uint16_t e_machine;                  /* the loader's own architecture */
    const char *compiler;                /* its exact `compiler` string (S0014 header) */
    const char *target;                  /* its target token, added to the known targets */
    int  (*compile)(void *self, const uint8_t *wasm, size_t n, uint32_t flags,
                    uint8_t **out, size_t *out_n, waboros_error *e);   /* -> a thin v1 file */
    void (*release)(void *self, uint8_t *out);
    void *self;
} waboros_compiler;
```
* **The output is a file**, and the loader reads it with the same strict reader. This is the one
  path, and the same shape as the wasm build's export (`compile(in_ptr, in_len) -> (out_ptr,
  out_len)`, MICRO-COMPILERS.md requirement 1). An in-memory handoff would be a second path and is
  not added without a measurement.
* The compiler validates the wasm itself. Its file's blob becomes its compiler string's copy, as
  any file's does.
* **The test compiler** (`tests/cloader/`): a seam implementation whose `compile` is a ctypes
  callback into the Python compiler of a given target. It is used by the shim engines and the
  corpus until D68 exists.

### The GC collector: three builds (maintainer, 2026-11-24)
The collector is `runtime/gc/collector.wasm` (D54, D61). It imports the store's heap as `gc.heap`
and exports `begin`, `roots`, `finish` and `is_subtype`.
1. **With the embedded compiler** (`WABOROS_WITH_COMPILER=ON`, `WABOROS_WITH_GC=ON`):
   * the library carries `collector.wasm` as the committed array `collector_wasm.c`; a pytest
     checks that the array equals the `.wasm` (D54's tie);
   * the collector is compiled on first need, once per engine and bounds mode, and kept. "First
     need" is the Python runtime's (S0016, "Runtime and loader"): the instantiation of a module
     with `subtype` 1, or the first collection.
2. **Without a compiler** (`WABOROS_WITH_COMPILER=OFF`, `WABOROS_WITH_GC=ON`): the collector is
   **used only as an AOT file**.
   * The file is a `.wbo` of `collector.wasm` for the loader's architecture, from any compiler of
     it: D68's wasm build on a PC, or today `jit-x86_64`, `jit-aarch64` or `jit-sljit-*`.
   * It is supplied by `waboros_engine_set_collector`, or at build time by
     `WABOROS_COLLECTOR_WBO`.
   * It goes through `waboros_module_load`. Its `module_sha256` must equal the SHA-256 of
     `collector_wasm.c`'s bytes (the array is in this build too, for that hash), and its exports
     are checked.
   * **When a module has `heap` 1 and no collector file is present**, `waboros_instantiate`
     refuses it before anything of the instance is in the store: `WABOROS_E_NO_COLLECTOR`,
     "module needs the GC collector: none supplied (build without a compiler: supply its AOT
     file)". The refusal comes at instantiation, not at the first collection. A module without the
     heap never needs the collector.
3. **Without GC** (`WABOROS_WITH_GC=OFF`): no collector, no heap, no GC services, no collection.
   * A file with `heap` 1 is refused at load: `WABOROS_E_NO_GC_BUILD`, "built without GC".
   * This covers GC types and instructions, a function-subtype `call_indirect`, `throw`, and
     `try_table` with `catch`/`catch_ref`, since exceptions live in the heap (S0013 step 6).
   * A module with only `throw_ref` and `catch_all(_ref)` has no heap and runs (ARTIFACT.md
     part 3).
   * The build stays (D79).
   * The walk is `gc.c`'s, so `WABOROS_JIT_WALK_CHECK=1` checks nothing in this build (step 5c).
   * **When** (C5): `WABOROS_E_NO_GC_BUILD` is given after steps 1-6 have passed, before the
     trampoline copy is adopted, so a malformed `heap` 1 file gets its own step's refusal first, and
     a fat `heap` 1 file that passes steps 2-6 is never compiled. A fat file whose own code fails steps
     2-6 (the other architecture's) is compiled first (D18: the loader has no wasm parser to see the
     heap before), and its output is then refused with `WABOROS_E_NO_GC_BUILD` (step 5c review;
     maintainer, 2026-12-08).

**Step 5's precisions** (amendments of 2026-12-06):
* **Path 1 is the engine having a compiler** (C3): the embedded one or one passed to
  `waboros_engine_new` (today the shim's test compiler), not the CMake option, which has no compiler
  until D68. The collector is compiled from `collector_wasm.c`'s bytes through the seam once per
  engine and read by the strict reader; the compiler decides the bounds mode (the seam's `flags`
  stay 0). A compile or read failure fails the instantiation or the collection that needed it, with
  the compiler's or the reader's code and its message prefixed "the GC collector: ".
* **Path 2's checks** (C4): `waboros_engine_set_collector` loads the file at once and checks that
  its `module_sha256` is the SHA-256 of `collector_wasm.c`'s bytes (else `WABOROS_E_REFUSED`, "not the
  GC collector: module_sha256 differs"), and that it exports `begin` `(i32 i32 i32 i32) -> ()`,
  `roots` `(i32) -> ()`, `finish` `() -> i32` and `is_subtype` `(i64 i64) -> i32` and imports only
  `gc.heap`, an unshared i32 memory (else `WABOROS_E_REFUSED`, the export or import named). A
  `WABOROS_COLLECTOR_WBO` file is installed by `waboros_engine_new`; one that fails these checks
  makes it fail with `WABOROS_E_INTERNAL`.
  These checks catch mistakes, not forgery (maintainer, 2026-12-08): a thin file carries no wasm to
  hash, so `module_sha256` is the file's own claim, and a file built from other code that claims the
  collector's hash and has its exact interface is accepted. The collector file is trusted as the
  loader itself is. A file with the GC heap or a subtype site is refused (step 5c review), so the
  collector can never need itself.
* The collector instance is made per store at first need (path 1's rule, for both paths), with the
  store's heap as its `gc.heap` import, and is never in the store's instance array.

## Semantics

### What is contract and what is runtime-private
The C loader reproduces the **contract** exactly:
* S0014 in full: the order of checks and "Known limitations of v1" included;
* ARTIFACT.md part 3, with D75;
* S0015: `entry`'s five steps, the walk interface, the guard handler contract, and M5 of its
  "Compatibility" (a C entry consumes only its own private status; it holds by construction,
  since a C entry calls only its own module's bodies);
* the heap's code contract.

Where part 3 leaves a choice to the runtime, the C loader copies Python's choice wherever a spec
command or a runtime test could see the difference:

| runtime-private | Python's choice (the oracle) | the C loader |
|---|---|---|
| memory placement | i32: 4 GiB + 32 MiB reserved, committed on grow, never moves; i64: a reservation, moved by a grow past it (D50; `instance.Memory`) | the same on every row |
| memory limits | 65 536 pages (i32), `MAX_PAGES64`; a failed commit makes `memory.grow` return −1 | the same |
| tables | element words reallocated on grow; growth capped at 10 000 000 elements (`TABLE_LIMIT`, D27); a minimum that cannot be allocated is out of memory | the same |
| value stack | 1 MiB per store | the same |
| native budget | `min(max_wasm_stack, half the stack left)`; 128 KiB when the bounds are unknown or implausible (`native_budget`); bounds per OS (`_stack_bounds`) | the same, per row |
| the stack pointer at the first entry | `sp_stub`, a C entry that writes the stack pointer to `frame[0]`, called once per outermost entry | **the same stub bytes**, tied to `entry.py`. The address of a local is wrong under ASan (its fake stack keeps locals on the heap); `__builtin_frame_address` and `_AddressOfReturnAddress` would be two compiler-specific paths |
| `entry` | assembled per target; each target seals its own copy | one copy per process and convention (ARTIFACT.md listings); the walk's entry point is its return point |
| trampolines of a file | never executed: the runtime's `conventions()` | executed: one copy per compiler string **per engine**, shared by its stores ("Loading") |
| type ids, tag ids | process-wide from 1; a function type id below 2²⁰ where the heap's tid map holds it (`gc.TIDS`; `heap.py`: "GC type area exhausted") | per engine from 1, with the same 2²⁰ bound |
| GC heap regions | type area, tid map at 60 MiB (ids below 2²⁰), `ROOTS`, the handle report, semispaces from 64 MiB, committed apart (D69) | the same: `collector.wasm` reads them |
| GC heap growth (`heap.room`, `_grow`) | the first allocation grows; when an allocation does not fit, collect; if more than half of a half is then live, grow, collecting first when the upper half is active; capacity `max(2·cap, 2·S0, 4·(live + r), 2·(cursor − OBJ + r))` rounded to the half unit, capped at `CAP_MAX`; instantiation only grows | the same rule and numbers |
| host values | `(h << 2) \| 2`, from 1, the lowest free number reused, at most 2³⁰ − 1 | the same |
| interrupt | set in every context in `store.instances`, which excludes the collector's; the outermost entry that returns 12 clears every one | the same |
| a lost collection | every later call refused (D61) | `WABOROS_E_LOST` |
| the guard handler | machine code emitted by the runtime | a C function per row ("The guard handler") |

### Loading
**Order** (S0014 "Order of checks", as `artifact.load` runs it):
1. Identification. Otherwise `WABOROS_E_NOT_OURS`, check 1.
2. **The frozen lookup and the fat-file SHA-256**, as `_frozen` does (S0014 step 1b,
   Decision 9):
   * read `e_shoff`, `e_shnum` and `e_shstrndx`. Return "none" (the file counts as thin here) if
     the table, a section, the name table or a name's terminator is outside the file, or if
     `e_shstrndx` is out of range;
   * the names are matched without the layout rules, and **the last** section named
     `.waboros.header` or `.waboros.wasm` wins;
   * no header section means "none";
   * `module_sha256` is the first 32 bytes of the header, or fewer when it is shorter;
   * when `.waboros.wasm` exists and its SHA-256 differs from those bytes, the file is refused:
     ".waboros.wasm: its SHA-256 is not module_sha256 (corrupt file)", check "1b" (P2).
3. `format_version` is 1 (step 2).
4. The container (step 3): every rule of `_sections_r`, including a refusal of an `e_machine` other
   than 62 and 183.
5. The header (step 4), as `_head`:
   * the payload is exact, the reserved fields are zero;
   * the compiler string is "Compiler string, step 4" below;
   * the target is known and matches `e_machine`.
6. Compatibility (step 5):
   * `e_machine` is the host's;
   * `ctx_abi_version` is 1;
   * the compiler string is "Compiler string, step 5" below;
   * `isa_level` is 1 and `isa_features` is 0;
   * `flags` has no bit but 0 and 8-15, and `BOUNDS_GUARD` and a non-zero `GUARD_LOG2` are set
     together;
   * a guard file needs, in `_compatible`'s order, `GUARD_LOG2` of at most 25, a row among its
     architecture's guard rows with the handler built (`WABOROS_GUARD`) and installed, and its
     chain not broken;
   * `features_required` is 0.
7. The payloads (step 6), each with `_R`'s exactness. A failure sets `section`. Strings are
   strict UTF-8 as Python's `bytes.decode()` (`_R.text`): no overlong form, no surrogate
   code point, nothing above U+10FFFF.
8. Only when every payload has passed is the file's trampoline copy adopted ("Trampolines").

**Thin and fat** (D18):
* a thin file is refused at its first failing check;
* a fat file that fails steps 2-6 is compiled from `.waboros.wasm` by the engine's compiler; with
  no compiler it gets `WABOROS_E_NEEDS_COMPILER`, with `check` the failing step;
* a fat file that passes runs as a thin one.

**Compiler string** (S0014 Q3: "Foreign hosts check the contract fields and the target only"):
* **Step 4**, the same as `_head`:
  * ASCII, exactly four tokens separated by single spaces, none empty;
  * the first token is `waboros`;
  * the fourth is digits only, at most 9;
  * the third (the target) is a **known target** whose `e_machine` is the file's.
  The known targets are a build constant: `jit-x86_64` and `jit-sljit-x86_64` (62), `jit-aarch64`
  and `jit-sljit-aarch64` (183), and the embedded compiler's `target`. Python's set is the
  targets registered in its process (`artifact.targets()`): `tests/sljit` registers only the
  host's sljit target, only on Linux, only with the library built. A file of a sljit target that
  Python has not registered is refused by Python at step 4; C refuses the other architecture's at
  step 5 (`e_machine`) and, off Linux, accepts the host architecture's. The corpus writes only
  targets registered in Python's process, and a byte flip cannot turn one target token into
  another known one, so no corpus file meets this; one that does fails outside its class.
* **Step 5**: no further check. The version token (and so the source hash of a development build)
  is not compared: this is the foreign-host rule, and the first designed exception below.

**Trampolines** (S0014, "One copy per store", "A foreign host"; S0015 "Compatibility"):
* **Per engine, one copy per compiler string**, shared by the engine's stores (D64 item 5 allows
  one copy per compiler, shared by stores). A store's sets record the entry point and the
  `restore` points of the copies its instances use.
* The records are checked where Python checks them: in `read`, while reading `.waboros.funcs`
  (after `data_start` and `start`, before its entries), each convention in format order. So a file
  that fails both the trampolines and a later payload is refused on `.waboros.trampolines` by
  both loaders, for the **running** convention (the compare with the copy). A non-running
  convention that differs is class E2: C accepts it, so with a later broken payload Python refuses
  at step 6 on `.waboros.trampolines` and C at the later section (the same kind of two-change file as
  E1's, outside the classes; no single-change file is one).
* The copy is adopted from the first file of its string, and only after the whole file has passed
  steps 1-6. It is mapped under the row's W^X, with the instruction cache invalidated and
  `PROT_BTI` on aarch64.
* A later file of the string must equal the copy byte for byte for the **running** convention:
  `size`, blob, offsets relative to `start`, the two restore numbers. The **other** conventions
  are only checked well-formed: every offset inside its blob, placement and zero gaps as
  `_trampolines` checks, no `0xFFFFFFFF`. A mismatch is a refusal at step 6, section
  `.waboros.trampolines`.
* Copies are never shared between compiler strings, even with identical bytes (D71): two strings
  get two copies and two `HOST_BRIDGE` addresses.

**Mapping.** A module is mapped executable at its first instantiation and shared by its instances.
`.text` starts at a multiple of 4096.

### Designed exceptions to Decision 6
Each corpus file gets one class, computed from Python's verdict. Every class but `agree` is a
deliberate difference, named here:
* **`agree`**: both loaders give the same verdict and step (and section). For an accepted file,
  the dumps are equal.
* **`E1 compiler`**, a thin file: Python refuses at step 5 on the `compiler` field (its
  exact-string rule, `_compatible`), and C accepts, because the string passed step 4. Examples:
  * the thin half of `test_refuse.py::test_other_compiler_target_and_version`'s `version` case
    (`both`, lines 105-115);
  * a byte flip inside the version token that keeps it ASCII without a space.
  The C dump is compared with the Python dump of `artifact.read(b)`, which applies no step-5 rule.
* **`E2 other convention`**, a thin file: Python refuses at step 6, `.waboros.trampolines`,
  because a non-running convention's blob or record differs from `conventions()`. C accepts,
  because it checks that convention only for being well-formed. `read(b)` refuses too, so the C
  dump is compared with the Python dump of the case's source file (the unmutated file it was made
  from), except the `trampolines` lines of the non-running conventions. A change in the running
  convention, or a malformed record in any convention, is `agree`.
* **`E1-fat`, `E2-fat`**: the same files with `.waboros.wasm`. Python compiles them
  (`artifact.load` compiles a fat file on any failure of steps 2-6), and C accepts them as thin,
  with or without a compiler. The dumps are compared as for E1 and E2.
* **`fat`**: a fat file that fails steps 2-6 for both loaders, at the same step (Python's is the
  `ArtifactError.step` that `load` catches before it compiles). Python compiles it; its dump is `dump(read(write(c)))` of the compiled result `c` (a thin file written by the
  same process). C with the test compiler compiles it too, and its dump must be equal; C without
  a compiler gives `WABOROS_E_NEEDS_COMPILER` with that step as `check` (and, at step 6, that
  section). The corpus runs both
  ways. Example: `test_review.py::test_compiler_string_tokens` writes fat files whose strings
  fail step 4 (a space, a long fourth token).
* A file Python refuses with `cannot load: …` fails the corpus as a Python defect (Decision 6).

### The inventory dump
`waboros_module_dump` (C) and `tests/cloader/dump.py` (Python, from `artifact.read`'s
`ModuleView`) print the same text. Format:
* UTF-8, one item per line, `\n` at the end of each line;
* fields separated by one space;
* integers in decimal; keys, hashes and byte strings in lowercase hex;
* strings in double quotes with `\\`, `\"` and `\xNN` for bytes outside 0x20-0x7E;
* `-` for an absent value;
* the order of S0014's sections, and within each the file's order.
```
header <module_sha256> <config_sha256> abi=<n> isa=<n> flags=<n> isa_features=<n> required=<n> optional=<n> compiler=<str>
machine <n>
type <i> group=<g> final=<0|1> super=<i|-> <comp> key=<hex>
import <i> <str module> <str name> <func|table|memory|global|tag> <desc>
func <i> type=<t> code=<offset>
start <i|-> data_start=<offset>
table <i> <valtype> <limits> init=<cexpr|->
memory <i> <limits>
global <i> <valtype> mut=<0|1> init=<cexpr>
tag <i> type=<t>
export <str> <kind> <i>
elem <i> <active|passive|declarative> <valtype> table=<t|-> offset=<cexpr|-> <funcs|exprs> <items>
data <i> <active|passive> memory=<m|-> offset=<cexpr|-> len=<n> sha256=<hex>
context heap=<0|1> subtype=<0|1> records=<list> sigs=<list> thunks=<list> rtts=<list> thrown=<list>
stackmaps sha256=<hex of the payload> sites=<n> maps=<n>
traps <n> <fault>:<resume> ...
trampolines <conv> start=<n> size=<n> bridge=<n> tail_switch=<n> restore=<n> ret_at=<n> up=<n> sha256=<hex of the blob>
text size=<n> sha256=<hex of the bytes up to the first blob>
wasm <-|sha256=<hex>>
```
Placeholders: `<valtype>` is `i32 i64 f32 f64 v128` or `ref:<null|nonnull>:<heap>` (`<heap>` a
type index or the abstract name: `func`, `extern`, `any`, …); `<comp>` is `func params=<valtypes>
results=<valtypes>`, `struct fields=<fields>` or `array field=<field>`, with `<field>`
`<storage>:<mut 0|1>` (`<storage>` a valtype, `i8` or `i16`); `<desc>` per import kind is
`type=<t>`, `<valtype> <limits>`, `<limits>`, `<valtype> mut=<0|1>` or `type=<t>`; `<limits>` is
`min=<n> max=<n|-> a64=<0|1> shared=<0|1>`; `<cexpr>` is its operations in order as
`<wasm name>` or `<wasm name>:<immediate>[:<immediate>]` (v128 as 32 hex digits), joined by `,`;
`<items>` is function indices or cexprs joined by `;`; any list is joined by `,`, `-` when empty.
The Python dumper is written by the implementer in step 1 (about 150 lines); the C one in step 1
too (about 250). *Fixed in step 1* where the format above leaves a choice: `<g>` is the type index of
the group's first member; `func`, `table`, `memory`, `global` and `tag` numbers count the imports
(`import` lines are numbered by import order, as the file lists them); `trampolines` prints the
record's `.text` offsets as written; `text size` is the length of the code and data area (up to the
first blob); `v128` is the value as 32 hex digits, highest byte first; `\xNN` is lowercase hex.
`waboros_module_dump` writes the text and a NUL when `*n` bytes are enough, sets `*n` to its length,
and returns `WABOROS_E_ARG` otherwise (`buf` NULL: the length). `waboros_run --check FILE...` loads
the files in one engine and prints one verdict line each (`accepted`, `refused check=S section=...`
or `needs a compiler check=S`); its exit status is 0 for any clean verdict, 2 for a file it cannot
read or an internal failure, so a sweep over the corpus under sanitizers needs no accepted-only
filter, and ctest checks the verdict text. `--dump FILE...` prints the dump of each file (1 when one
is refused).

### Instantiation (S0014 step 7; D72)
The order of `JitInstance.__init__`:
1. Imports are matched by kind, type key and declared subtyping, limits and address type (as
   `link.py`); an import of another store is refused (`WABOROS_E_LINK`).
2. The context is written (part 3; import, libcall and service words hold `dispatch`; words 2-6
   hold the store's values), and the store's sets are extended. The engine refuses two compiler
   strings with one bridge address (D71), which cannot happen with per-string copies.
3. Guard registration: the code range with its fault map, the reservations. On Windows x64 under
   user shadow stacks with context-IP validation, each resume address is registered first with
   `SetProcessDynamicEHContinuationTargets` (guard.py `_eh_policy`/`_eh_targets`; S0006 step 4,
   CI run 41633456821). A process that cannot register them refuses guard files at step 5;
   otherwise the continuation at the resume address ends the process with 0xC0000409.
4. RTT words and type-info records; function-type records; the `IS_SUBTYPE` record (the
   collector: path 1 or 2).
5. Function records, signature words, tag identities.
6. Globals in order; tables with their `init`; every element segment's items.
7. Active element segments in order (bounds, write, drop; declarative ones dropped).
8. Active data segments in order (`MEMORY_OUT_OF_BOUNDS` past the memory; earlier writes stay).
9. The start function.

Constant expressions are evaluated on an explicit stack of 128-bit values; an allocation follows
part 3 and never collects (D61's deviation). In step 4 of the order, a guard instance with the heap
registers the heap's reservation with the guard registry, once per store (B3); it is removed before
the heap is unmapped at `waboros_store_free`. Instantiation refuses a lost store (`WABOROS_E_LOST`,
as `refuse_lost`). The six libcalls and the seven GC services run behind
`dispatch`, in the specification's bounds and trap order. A trap during instantiation leaves the
instance's roots registered (B6).

### Calls, traps, exceptions
* `waboros_call` follows `Instance.call`:
  * claim the store (one thread);
  * refuse a lost store;
  * check the guard chain when the store has guard code, at every entry, nested ones and a
    start function included: broken gives `WABOROS_E_GUARD` with S0006's message and its reason
    (B1);
  * at the outermost entry, reset the value stack and compute `NSTACK_LIMIT` from `sp_stub` and
    the budget, into every context of the store and the collector's;
  * check the value stack, write the arguments, call `entry(ctx, frame, c_entry)`.
* The call of `entry`'s bytes is in a function marked `__attribute__((no_sanitize("function")))`
  (Clang): `-fsanitize=function` reads a type signature before the target of an indirect call,
  and machine code from a file has none.
* The status:
  * a trap code of the oracle's `TrapCode` (1-10 and 16-18) gives `WABOROS_E_TRAP`, with `trap` set;
    11 and 15 (`OUT_OF_FUEL`, `HEAP_MISALIGNED`: in part 3's table, emitted by no v1 compiler) are
    not in it, so they fall under the last rule, as Python's "JIT code returned status N";
  * 12 gives `WABOROS_E_INTERRUPT`; at the outermost entry, every context's word is cleared under
    the store lock;
  * 13 gives `WABOROS_E_HOST`, with the message of "Host calls";
  * 14 gives `WABOROS_E_EXCEPTION`, read at once ("C API");
  * anything else, the private range included, gives `WABOROS_E_INTERNAL`.
* A host function may call `waboros_call` again: the dispatcher's frame rule and `entry`'s saved
  block make it re-entrant.
* **A lost store** (D61, as `refuse_lost`): `waboros_call`, `waboros_instantiate`,
  `waboros_global_get` and `waboros_table_grow` return `WABOROS_E_LOST` with the lost message, and
  `dispatch` step 7 fails a host call that returns 0 on it.
* **The exception's values** (C2): `tag` and `npayload` in the error, the slots through
  `waboros_exception_payload`; a reference in them is a handle. The tag's type is found among the
  tags of the store's instances (step 5a); host-made tags, deferred with A2's host-made externs,
  must join this lookup when they arrive.

### The walk, roots and a collection (`gc.c`, after `walk.py` and `collect.py`)
* **The walk.** From the exit record, frame by frame through each site's `ret_at`, `up` and
  `shift`, across the fixed points: the entry's return point with its saved block, and every
  compiler's `restore` with its numbers. Its checks (`walk.walk`), each failure
  `WABOROS_E_INTERNAL` and never a crash:
  * a return address is a call site of a code range of the store;
  * every stack word is read inside `[nlimit − 4 KiB, stack top)`; unknown stack bounds stop it;
  * a caller's stack pointer is above its callee's, and a saved one above its entry's block;
  * a restore frame does not return to another restore frame;
  * at an entry's return point, the frame base the entry saved is the segment's base;
  * there are no more segments than active entries.
* **The walk check** (`WABOROS_JIT_WALK_CHECK=1`, `walk.check`), at every host call and libcall:
  the exit record was written for this call (`sp` set, `frame` not above the slots); the
  segments' bases are the active entries' frames, outermost first; a frame base with references
  lies in the value stack; dead reference slots are nulled; every reference slot holds a valid
  word (`walk.valid`: null, an i31, a live host word, or a heap object). A failure gives 13 with
  its reason, as `_checked`.
* **Preconditions**, before anything moves (`collect.collect`):
  * the store is not lost;
  * the exit record's `sp` is set and the store's next frame is above its `frame` (a collection
    happens only inside a host call that set the base, B1);
  * the collector exists (path 1 or 2);
  * `next frame + 4 KiB` (`VSTACK_RESERVE`) fits the value stack, else `STACK_OVERFLOW`.
* **The collector's context** (`collect.collect`, D61):
  * `NSTACK_LIMIT` is the thread's stack low + 64 KiB, or `max(0, nlimit − 256 KiB)` when the low
    is unknown;
  * `VSTACK_LIMIT` is the value stack's top;
  * `INTERRUPT` is 0.
  The collector is not in the store's instance array, so no interrupt or walk reaches it.
* **Roots**, as `_gather`. Only references of the any, extern and exn hierarchies are roots
  (`_root`, `frontend/validate.py`); a funcref table, global or segment never is (its words are
  record addresses, which the collector would trap on):
  * every frame's `live` slots (a frame base outside the value stack is `WABOROS_E_INTERNAL`); the
    `refs` slots outside `live` are nulled;
  * such globals of every instance, **each word once**: an imported global is its owner's word,
    gathered once by address;
  * such tables once each, even when several instances import them;
  * passive, not-dropped element segments of such types;
  * the handle table;
  * the pending exception word.
* **The collection**: `begin(lo, cursor, to, to + half)`; then the roots in batches of at most
  7 680 words through `ROOTS` and `roots(n)`, each batch copied back in place; then `finish`.
  The store is marked lost from `begin` until the cursor, limit, `lo` and `end` are written back.
  A collector trap leaves it lost.
* **Host values**: unless the report's overflow flag (heap offset 16) is set, every host value
  whose handle has no report bit (or whose handle is ≥ 16 384) is freed, and its number is reused
  lowest first (`_free`). With the flag set, nothing is freed.
* **Test switches** (the Python names, read at engine creation; S0013):
  * `WABOROS_JIT_WALK_CHECK=1`: walk at every host call and libcall;
  * `WABOROS_JIT_GC_STRESS=1`: collect at every allocation that may collect;
  * `WABOROS_JIT_GC_POISON=1`: fill the freed space and new space with 0xA5.
  `WABOROS_JIT_GC_VERIFY=1` (`gcverify.py`, a graph digest) is **not** implemented in C; its
  checks run on the Python side of the same files.
  The C loader reads them at engine creation, Python when a store's heap is made (C9): a test sets
  the environment before it creates the engine.
* **Where the walk finds a site** (step 5): code is per module in C, so a return address is looked
  up in the code range of a module of an instance in the store's array (never the collector's), and
  its site by a binary search of the module's `.waboros.stackmaps` by `ret`; the fixed points are
  the runtime entry's return point and saved block (`entry.c`) and the `restore` of each
  compiler-string copy the store's instances use. Roots are runs of words in place (frames, globals
  by address, tables, segment items, the handle table, the pending word), duplicates removed by
  address, so nothing is copied back but the `ROOTS` batches.

### Executable memory (`os_*.c`)
* Code is written read-write and then made read-execute (W^X, R2).
* The loader **copies** `.text` into anonymous memory it maps itself and never maps `PROT_EXEC` from the
  artifact file (ARTIFACT.md, "Artifact format"): the offset 4096 is not page-aligned on 16 KiB-page
  kernels, and Android forbids executing app-writable files.
  * Linux: `mprotect`; on aarch64 `__builtin___clear_cache` after the read-execute flip (as
    `ExecMem.seal`), and `PROT_BTI` when `AT_HWCAP2` has BTI (bit 17, as `execmem._prot_bti`).
    One function maps all executable memory, so this covers the runtime's `entry`, the
    trampoline copies of a file's blob and a module's `.text`. The flush is resolved at **link
    time** (libgcc.a's `__aarch64_sync_cache_range` or compiler-rt's `__clear_cache`, linked
    statically). LESSONS 163 is about a run-time lookup, which C never does, so C needs no flush
    routine of its own. Checked (A10): `readelf --dyn-syms` of `waboros_run` and of the shared
    library shows no undefined `__clear_cache`. From step 6a, on every aarch64 Linux row (not only
    musl), ctest `loader_entry` runs code, rewrites it at the same address through
    `os_exec_seal`, and requires the second version. This catches a missing flush only on
    hardware whose `CTR_EL0` lacks DIC/IDC. QEMU keeps its translations coherent with writes, so
    it passes there either way.
  * macOS arm64: `MAP_JIT`, with `pthread_jit_write_protect_np(0)` and `(1)` around each write,
    then `sys_icache_invalidate`. A signed binary would need the `allow-jit` entitlement; the CI
    binaries are unsigned.
  * Windows: `VirtualAlloc` and `VirtualProtect`, then `FlushInstructionCache`.
* Reservations are `PROT_NONE` / `MEM_RESERVE`, committed by `mprotect` / `MEM_COMMIT`.

### The guard handler (`os_*.c`, S0006's contract)
* **Installation** (B2): once per process, under the process lock, at step 5 of the first guard
  file (as `_compatible`). The previous action is read first, then ours is set with
  `SA_SIGINFO | SA_ONSTACK` (no `SA_NODEFER`); it is never uninstalled. There is no alternate
  stack: our faults happen inside the native budget (S0006). Linux takes `SIGSEGV` only.
* **Registry** (B3), as S0006 "Registry": a code table `{lo, hi, map, count}` and a reservation
  table `{lo, hi}`, each published through one pointer word; a full table is replaced by a larger
  copy and the old one is kept. Writers hold the process lock; an entry is written with `hi` last
  and removed with `hi` zeroed first, in every copy, before its area is unmapped. The handler takes
  no lock and allocates nothing. Registered:
  * a guard module's code area, from its mapping until before it is unmapped, with its
    `.waboros.traps` read in place (the file's bytes outlive the mapping);
  * each i32 memory a guard instance uses, imported or defined, once, until before its
    reservation is unmapped;
  * never an i64 memory: it has no fault point and may move (S0009);
  * the GC heap's reservation, from step 5, as `instance.py` registers it.
* **Ours** if and only if all three hold:
  * a hardware fault: Linux `SIGSEGV` with `si_code > 0`; macOS `SIGSEGV` or `SIGBUS`, where
    `si_code` does not tell; Windows `EXCEPTION_ACCESS_VIOLATION`;
  * the PC at a `fault_offset` of a registered code range. The PC comes from `gregs[REG_RIP]` or
    `pc` (Linux), `__ss.__rip` or `arm_thread_state64_get_pc` (macOS), `Rip` or `Pc` (Windows);
  * the fault address inside a registered reservation.
  Recovery sets the PC to `code + resume_offset` and nothing else (Windows:
  `EXCEPTION_CONTINUE_EXECUTION`; macOS arm64: `arm_thread_state64_set_pc_fptr` of
  `<mach/arm/thread_status.h>`, step 7b).
* **Otherwise**, chain exactly as S0006 says:
  * a previous `SA_SIGINFO` handler is called with the same three arguments, a plain one with the
    signal number. The call is marked `no_sanitize("function")` (Clang): the previous handler may
    be machine code with no type signature (the Python runtime's);
  * a previous `SIG_DFL` or `SIG_IGN` is put back with `sigaction` and the handler returns, and
    the signal is sent again with `raise`: on Linux when `si_code <= 0`, on macOS always;
  * the previous action's flags are applied as the kernel would have at delivery (4a review):
    `SA_RESETHAND` puts `SIG_DFL` back before its handler runs (else a handler that returns makes
    the fault loop forever), and its `sa_mask` is blocked, and the signal unblocked under
    `SA_NODEFER`, while it runs (`pthread_sigmask`, then the mask restored). On macOS xnu's
    `sigaction` never reports `SA_RESETHAND` in the old action (LESSONS 179), so it cannot be applied
    there: a previous handler installed with it that returns from a fault that is not ours makes the
    fault loop, where without us xnu ends the process at once (case 20): a deviation from "as if
    absent" that only the C handler brings, unlike case 6's `SIG_IGN`, which loops without us too. The
    Python runtime's emitted handler does not apply these flags yet (S0006, RISKS R6);
  * Windows returns `EXCEPTION_CONTINUE_SEARCH`.
* **Reading the registry** (4a review): the handler loads a table's head and an entry's `hi` with
  acquire loads and writers store them with release stores (`guard.c`, step 8b: GCC/Clang `__atomic`
  builtins; under MSVC winnt.h's `ReadAcquire64`, `WriteRelease64`, and `ReadNoFence64`/`WriteNoFence64`
  for the relaxed words; plain moves on x86-64, the barriers aarch64 needs; C11 atomics wait for D58).
  An entry whose `lo` is 0
  is skipped, and the scan goes on after a fault point is not found in an area, so a reader that
  pairs a freed `lo` with a reused slot's new `hi` never hides the real area. A removal stores
  `hi` 0 first with a release store. That orders the stores before it, not the relaxed stores of
  `lo`, `map` and `count` after it.
  * What keeps a reader safe: it skips an entry whose `hi` or `lo` reads 0, and `map` points into
    the file's bytes, which are freed only after the area is unmapped.
  * The removal ends with a full fence (`__atomic_thread_fence(__ATOMIC_SEQ_CST)` under GCC/Clang,
    `MemoryBarrier()` under MSVC; A11; the 4a reviewer's barrier before munmap), so the zeroed words
    reach every core before the address can be reused.
  * The fence cannot stop a handler that has already loaded `hi`. Such a handler only compares
    numbers and reads `map` from bytes that are still alive.
  * The fence per compiler: GCC/Clang x86-64 an `mfence`, aarch64 `dmb ish`; MSVC x64 a locked
    read-modify-write on the stack (`__faststorefence`), not an `mfence`, which orders the stores the
    same way; MSVC ARM64 a `dmb` (`__dmb`). The Python runtime has none (its writes go through
    ctypes), and the fence changes nothing it can observe.
* **The PC and the fault address on Linux aarch64** (step 6a): `uc_mcontext.pc` is read and
  written, and the fault address is `si_addr`, as `aarch64/abi.py` `fault_handler` (`UC_PC`).
  x18 is never written.
* **`broken`**, the rule checked at every entry and after a host call (after `guard.broken`):
  * our handler is the current action of each signal: intact;
  * `SIG_DFL` or `SIG_IGN`: broken;
  * a handler inside an image the host has declared non-chaining with
    `waboros_guard_nonchaining` (`dladdr`): broken. The shim declares the Python interpreter's
    image, so faulthandler and the `signal` module's handler count, as in `_broken`;
  * any other handler (another library, another JIT's anonymous code, the Python runtime's own
    emitted handler) is assumed to chain;
  * Windows: a vectored handler cannot be removed, so never broken.
  * **Not detected** (B5; wider than Python's residual, which records faulthandler's state at its
    install): faulthandler enabled after ours below a foreign handler. A guard fault then reaches
    faulthandler through that handler and ends the process (RISKS R6).
* In the shim process both copies are installed: the Python runtime's (when a test instantiates
  there) and the C loader's. Each chains to the other (S0006, "Chain and claim"), and ctest
  checks both install orders with a second copy of the C handler (B7): the static
  `waboros_loader` linked into the test and `waboros_loader_shared` opened with
  `dlopen(RTLD_LOCAL)`, each with its own registry and handler. The chaining ctest runs
  hand-assembled guard code through the internal registry functions: no committed file has a
  fault point outside a module that needs the heap (Q2).
* Windows risk: faulthandler is a vectored handler that `enable()` puts in front of ours, where
  it reports guard faults (LESSONS 59). The Python runtime moves its own handler back to the
  front (`_to_front`); the C loader has no view of faulthandler. The shim's Windows runs disable
  it (`-p no:faulthandler`). Listed under "Risks".

## Test plan

### The harness (Decision 3)
* **The shim** (`tests/cloader/`) loads `waboros_loader_shared` with ctypes and registers the S0001
  engines `cloader-<target>` for each JIT target of the host (the sljit ones where `build/native`
  has them), as `tests/sljit` does (S0016). An engine:
  * `load` compiles the module with `<target>`, writes a fat file, and calls
    `waboros_module_load`. The engine has the test compiler. The compile follows
    `WABOROS_JIT_BOUNDS`, as the oracle's (B9): the default `auto` gives guard code on Linux glibc
    x86-64 and installs the Python runtime's handler too, so the default run has two handlers in
    the process;
  * `instantiate`, `invoke` and `get` call the C API;
  * `spectest` is the runner's `spectest.wasm`, instantiated through the C loader as by every
    engine (the oracle does the same; it has no imports). Import names are resolved by the shim
    from the runner's registry (an unknown name or kind is `LinkError`); the C loader checks the
    types (`WABOROS_E_LINK`). Host functions of the runtime tests are ctypes callbacks of type
    `waboros_host_fn` (step 3b; amendment A1, 2026-12-02).
  * **The shim's D34 hazard** (a documented deviation, A13): an asynchronous exception raised
    after the shim callback's `try` makes ctypes return 0, which reads as success. Each callback
    catches `BaseException`, sets the text with `waboros_host_message` and returns 13; the case
    that escapes it is not closed in the shim.
  * `tests.spec.run` runs each `.wast` in its own child, so a C crash costs one file.
    `spec_diff` works unchanged.
  * Expected failures are the target's, copied to `tests/spec/xfail/cloader-<target>.txt`.
  * **The collector's source** (C11, step 5): with `WABOROS_CLOADER_COLLECTOR=<file.wbo>` the
    engine has no test compiler and supplies that file with `waboros_engine_set_collector`; with
    `WABOROS_CLOADER_COLLECTOR=embedded` it has no compiler and uses the build's
    `WABOROS_COLLECTOR_WBO`. The spec modules still arrive as fat files compiled in Python, which
    load as thin. `tests/cloader/collector.py` writes the collector file (`uv run python -m
    tests.cloader.collector OUT.wbo`, the target and bounds mode of the environment); step 6's
    `make_files.py` reuses it.
  * `cloader-mixed-<arch>` (Linux glibc) alternates `jit-<arch>` and `jit-sljit-<arch>` modules in
    one store (A4, step 6b). Within one engine, the spec file's modules are compiled alternately
    in the order of their `module` commands: the first by `jit-<arch>`, the second by
    `jit-sljit-<arch>`, and so on. `spectest` is always `jit-<arch>`'s. There is one alternation
    only: no run with the order flipped (maintainer, 2026-12-08). The two compiler strings give
    two trampoline copies, so cross-compiler calls take S0015's C path and same-compiler calls
    D71's switch. It has no expected-failures file, and `spec_diff` against `jit-<arch>` through
    files must be empty both ways.
  * **The host's target** (step 6a): the shim registers `cloader-jit-<arch>` and
    `cloader-jit-sljit-<arch>` for the host's architecture (x86-64 or aarch64), and the tests of
    `tests/cloader/` compile with the host's target (`shim.HOST`) instead of `jit-x86_64`.
* **The refusal corpus** (`tests/cloader/test_corpus.py`, in-process):
  * the cases: every whole-file case of `tests/artifact/test_refuse.py`, `test_strict.py` and
    `test_review.py`; every truncation of the D75 small files (P1) and of a GC module; 3 000 byte
    flips each of CoreMark, a GC module and the small module;
  * each file is checked in a fresh engine that already holds the unmutated file of its compiler
    string, so both trampoline compares see the same reference;
  * it runs once with the test compiler and once without one;
  * each file's class comes from "Designed exceptions to Decision 6", and the test fails on any
    file outside its class;
  * the files are also written out as the fuzzer's seeds;
  * the whole-file cases are rebuilt by `tests/cloader/cases.py` (step 1, about 200 lines,
    estimated), since those tests make many of their files under `monkeypatch` (a patched
    `compiler_string`, guard mode); each case records its source file (for E2);
  * in step 1 it runs on explicit files only: a guard file's step 5 needs the handler (step 4),
    and step 1's engine keeps each compiler string's copy as bytes for the compare and maps
    nothing (executable memory is step 2). Item 4 in full is step 4's acceptance (B6, step 4b):
    guard files are included on the rows where the C loader has a handler (Linux x86-64 now,
    aarch64 from step 6) and skipped elsewhere; the truncations cover the four small files of the
    host (guard and explicit, thin and fat); the spec modules and CoreMark's flips run in both
    modes; and a refusal at step 5 is compared by its field too, not by the step alone (Q4).
    The field is the text between `.waboros.header: ` and ` is ` in Python's `_no` message
    (`e_machine`, `ctx_abi_version`, `compiler`, `isa_level`, `isa_features`, `flags`,
    `GUARD_LOG2`, `flags BOUNDS_GUARD`, `features_required`); C's step-5 messages begin with
    the same field name, in the same form.
* **`waboros_run`** (C, no Python in the process): `waboros_run FILE.wbo EXPORT [ARGS…]
  [--wiring] [--collector F.wbo] [--expect-trap N] [--guard]`, and `--dump` / `--check FILE…`.
  `--wiring` supplies CoreMark's imports, as `tools/run_coremark_jit.py` does: `wiring.millis` (a
  monotonic clock in ms) and `wiring.print(ptr, len)` (bytes of the exported `memory` to stdout). Its
  files are written earlier in the same job by `tests/cloader/make_files.py` (about 70 lines,
  step 6b), with each row's Python target: CoreMark, `tests/cloader/traps.wat` (one export per
  trap code), the committed files' module, and the collector.
  * **The run mode** (A1, step 6b; it was in no earlier step's budget). The steps:
    * load `FILE.wbo`;
    * with `--collector F.wbo`, `waboros_engine_set_collector`;
    * a store, then instantiation with `--wiring`'s imports (no other imports);
    * a call of the function export `EXPORT`. Each argument is parsed as the parameter's type, all of
      it, with no leading space and in range (decimal i32: -2^31..2^32-1, i64: -2^63..2^64-1, so the
      unsigned spelling is accepted; f32 as `strtof`, f64 as `strtod`; v128 and references are refused
      as usage), and all of them before anything is instantiated (6b review, 2026-12-09). Each result is printed on its own line as `<type> <value>`, with the same types.
    * Exit codes: 0 for success; 1 for a trap or a refused file (the status and the text on
      stderr); 2 for usage (a wrong number of arguments or a bad one; a module with imports without
      `--wiring`, or an import `--wiring` does not supply), an unreadable file or an internal error
      (6b review, 2026-12-09).
    * `--expect-trap N` (N is 1..18, else exit 2): exit 0 only if the call trapped with code N, 1
      otherwise; a trap in instantiation (a start function) is not the call's trap, so 1; an internal
      or resource error stays 2.
    * `--guard` (maintainer, 2026-12-08): the file must have `BOUNDS_GUARD` and be accepted,
      else exit 2, so a guard run cannot quietly become an explicit one.
  * **`traps.wat`** (A2): one function export per trap code a module raises by itself: `unreachable`,
    integer divide by zero, integer overflow, invalid conversion, out-of-bounds memory (a load and a
    store, each a fault point in guard mode), out-of-bounds table, null and wrong-signature
    `call_indirect`, a null reference, and stack overflow (unbounded recursion). The expected codes
    are the Python loader's on the same file, which `make_files.py` writes beside it.
  * **`make_files.py`** (A3): `uv run python -m tests.cloader.make_files OUT [--target T]` (default:
    the host's JIT target) writes thin files in both bounds modes. Names:
    * `OUT/core.<target>-<bounds>.wbo` (CoreMark);
    * `OUT/traps.<target>-<bounds>.wbo` and `OUT/traps.<target>-<bounds>.expect` (export, code);
    * `OUT/small.<target>-<bounds>.wbo`. "The committed files' module" is `v1-small.wasm` compiled
      by today's compiler: the committed set stays frozen at the D75 compiler and is run as it is;
    * `OUT/collector.<target>-<bounds>.wbo`, through `tests/cloader/collector.py`.
* **Later, not in this spec**: a C wast runner, with the embedded compiler.

### Runtime tests
`tests/cloader/test_runtime.py` re-runs, through the shim, the scenarios of these Python tests
with the same expectations (file `::` test, under `tests/jit/`). The `test_abi.py` ones are
hand-assembled x86-64 (`build` with backend code), so they are rewritten as WAT modules with host
imports (step 3's Python budget); the others already use WAT.
| area | tests |
|---|---|
| nested entries | `test_abi.py::test_reentry_inner_trap_reaches_the_host`, `::test_reentry_50_deep`; `test_exit_record.py::test_exit_record_names_the_caller_and_survives_nested_entries` (step 5: it needs the walk's sites and a `throw`, A9); `test_gc_nested.py::test_nested_entry_from_a_service` |
| interrupts | `test_abi.py::test_interrupt_from_another_thread`, `::test_interrupt_is_consumed_in_every_context_of_the_store`; `test_gc_collect.py::test_an_interrupt_does_not_cut_a_collection` |
| host errors | `test_abi.py::test_host_exception_surfaces_as_itself` (inside a nested entry), `::test_a_host_that_never_writes_its_status_fails` (as the shim test, "Host calls"); `test_exceptions.py::test_a_host_trap_14_is_a_host_error_never_status_14` |
| stacks | `test_abi.py::test_native_stack_overflow_capped_by_a_small_thread_stack`, `::test_value_stack_overflow` |
| memories, tables | `test_memory64.py::test_move_from_wasm`, `::test_move_in_a_nested_entry`, `::test_table64_grow_results_and_cap`, `::test_huge_table_minimum_is_out_of_memory`; `test_tables.py::test_table_grow_across_nested_entries` |
| references | `test_tables.py::test_externref_round_trip`, `::test_funcref_out_and_back_in`; `test_gc_collect.py::test_handles_keep_their_identity`, `::test_released_handles_are_reclaimed`, `::test_held_handles_survive_the_release_of_others`, `::test_host_values_are_freed_and_reused_lowest_first`; `test_gc_roots.py::test_an_imported_global_is_a_root`, `::test_a_table_imported_by_two_instances_is_visited_once`, `::test_a_failed_instantiation_leaves_its_globals_roots`, `::test_a_frame_of_another_instance_and_a_host_thunk_frame` (via a function record, a tail call's restore frame and a host thunk; the walk check on and off; step 5b) |
| dead slots (D65, step 5b) | `test_gc_roots.py::test_t16_a_dead_slot_reads_null_and_its_live_neighbour_moved` (both cases), `::test_t24_t25_a_dead_local_does_not_retain` (without `WABOROS_JIT_NOLIVE`, which no file can carry, S0014 Q11) |
| collector | `test_gc_collect.py::test_growth_doubles_never_shrinks_and_flips`, `::test_a_collector_trap_loses_the_store`, `::test_lost_store_does_not_resume_wasm`, `::test_tables_are_roots_in_batches_and_funcref_tables_are_not` |
| threads | `test_memory64.py::test_another_thread_is_refused_while_a_host_import_runs` |
| boundary | D71's distinctness (step 6b, with mixed stores, A9, A5): a thin file re-labelled with another compiler version (E1, by `cases.py`'s token mutation) loads beside the original in one engine with its own copy; the two instances' `HOST_BRIDGE` differ, read through `waboros_debug`'s new `host_bridge` (the instance's context word 8; C1); and a call through a funcref table from each instance into the other works. The Win64 `entry` bytes and a file's `win64` bridge calling `dispatch` through an `ms_abi` function on Linux x86-64 (step 6c, A6): the test build `waboros_loader_win64` and ctest `loader_link_win64` ("CMake"), not a patch of the context words as in `tests/sljit/test_win64_bridge.py` (maintainer, 2026-12-08) |

**Adaptations** (C8, step 5; Python tests that patch the runtime's internals):
* `test_nested_entry_from_a_service`: a C service cannot be patched to enter wasm; the scenario runs
  under `WABOROS_JIT_GC_STRESS=1`, so the collector is the nested entry that writes above the
  service's slots.
* `test_an_imported_global_is_a_root`: the C loader never removes an instance from its store; the
  scenario runs without the removal (the exporter's word and the importer's are one address,
  visited once).
* `test_tables_are_roots_in_batches_and_funcref_tables_are_not` and
  `test_a_table_imported_by_two_instances_is_visited_once`: the batches are counted by
  `waboros_debug`'s `roots_calls` and `roots_words` around the one stressed call, not by a spy.
* `test_growth_doubles_never_shrinks_and_flips`: `(lo, cap)` is sampled after each call, not at
  each `room`.
* `test_host_values_are_freed_and_reused_lowest_first`: the fillers are 16 384 real host words.
* Heap words a test corrupts are written at `waboros_debug`'s `heap` plus `waboros_rooted`.

### Acceptance commands
1. `cmake -S native -B build/native && cmake --build build/native && ctest --test-dir build/native`:
   0 failures on the six rows of step 0 (Linux glibc, macOS, Windows; musl and Android in step 9).
   ctest covers:
   * the reader on the committed files;
   * `entry` and `sp_stub`, an add and a trap;
   * the handler's chaining (a foreign fault, a sent signal, both install orders): `loader_guard`
     (Linux x86-64, step 4a; Linux glibc aarch64, step 6a), with `loader_link_guard`, `loader_link` on the committed guard
     host file;
   * the consumer check with `waboros::loader`.
2. `-DWABOROS_SLJIT=OFF` with no submodule checked out builds the loader.
3. The spec suite at parity, with `WABOROS_JIT_WALK_CHECK=1`:
   * Linux glibc x86-64: `uv run python -m tests.spec.run --engine cloader-jit-x86_64`, and the
     same for `cloader-jit-sljit-x86_64` and `cloader-mixed-x86_64`, guard and explicit, each
     meeting its expected-failures file;
   * `uv run python tools/spec_diff.py jit-x86_64 cloader-jit-x86_64` (Python side with
     `WABOROS_JIT_ARTIFACT=1`) both ways is empty, and likewise for each sljit engine;
   * `gc/` and `exceptions/` also with `WABOROS_JIT_GC_STRESS=1` and `WABOROS_JIT_GC_POISON=1`;
   * Linux aarch64 native: the same for the aarch64 engines, on the same list `step5.txt` (A12:
     `test_step5_files.py` asserts that `jit-aarch64` claims the same files as `jit-x86_64`); in
     CI job `arm64`, and explicit under QEMU `-cpu max` (BTI enforced) in `arm64-bti`. Under QEMU a
     guard run is compared by `spec_diff` only, since QEMU may tear a straddling store (D45);
   * macOS and Windows, both architectures: `cloader-jit-<arch>`, guard and explicit.
   * **Before step 5** (A7): the walk is `gc.c`'s, so `WABOROS_JIT_WALK_CHECK=1` applies to the
     Python side only.
   * **Step 3's part** (A6): `tests/cloader/step3.txt`, written by `python -m tests.cloader.step3`,
     is the claimed files of `jit-x86_64` minus the `gc/` and `exceptions/` files that have a module
     needing the GC heap (240 files, 64 565 commands at the pinned suite). Five files outside those
     directories have such a module (`bulk-memory/table_init`, `memory64/table_init64`, `instance`,
     `ref_null`, `type-rec`); their heap-module commands and the commands that follow from them are
     in `tests/cloader/step3-xfail.txt`, each naming "S0017 step 5". These are temporary C-loader
     entries (the Python oracle has none on these files), and step 5 removes them. `spec_diff` must
     be empty on the 235 files that have no xfail entry.
   * **Step 4's part** (B9, step 4b): the same list in each bounds mode, the default `auto`
     included (two handlers in the process), in CI (job `sljit`) as on this machine:
     ```
     for b in guard explicit auto; do for e in cloader-jit-x86_64 cloader-jit-sljit-x86_64; do
       WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine $e \
         --xfail tests/cloader/step3-xfail.txt --json $e-$b.json $(cat tests/cloader/step3.txt); done; done
     ```
     fail 0 and xpass 0 in each mode. In guard mode, on the 235 files without an xfail entry
     (`files`, computed from `step3-xfail.txt` as CI does), the oracle through files and the C
     loader each write a report:
     ```
     files=$(grep -vxF "$(grep -v '^#' tests/cloader/step3-xfail.txt | awk '{print $1}' | sed 's/:.*//; s/\.wast$//' | sort -u)" tests/cloader/step3.txt)
     WABOROS_JIT_ARTIFACT=1 WABOROS_JIT_BOUNDS=guard uv run python -m tests.spec.run --engine jit-x86_64 --json py-guard.json $files
     WABOROS_JIT_BOUNDS=guard uv run python -m tests.spec.run --engine cloader-jit-x86_64 --json c-guard.json $files
     ```
     (and the same for `jit-sljit-x86_64`); `tools/spec_diff.py` on the two reports, both ways,
     is empty. The guard
     run also passes with the GCC `address,undefined` library in the shim (LESSONS 171), with
     `ASAN_OPTIONS=handle_segv=0:detect_leaks=0`.
   * **Step 5's part** (C10; replaces the step-3 and step-4 lists from step 5a on):
     `tests/cloader/step5.txt`, written by `uv run python -m tests.cloader.step5`, is every claimed
     file of `jit-x86_64` (260 files, 65 462 commands at the pinned suite; the oracle through files
     passes 64 229 and skips 1 233 in both modes, on both compilers). There is no expected-failures
     file: `step3.py`, `step3.txt`, `step3-xfail.txt` and `test_step3_files.py` are deleted, and
     `test_step5_files.py` checks the list. In each bounds mode, both engines:
     ```
     for b in guard explicit auto; do for e in cloader-jit-x86_64 cloader-jit-sljit-x86_64; do
       WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine $e \
         --json $e-$b.json $(cat tests/cloader/step5.txt); done; done
     ```
     pass 64 229, fail 0, skip 1 233. `gc/` and `exceptions/` (22 files) also with the switches, in
     guard and explicit mode, both engines:
     ```
     WABOROS_JIT_GC_STRESS=1 WABOROS_JIT_GC_POISON=1 WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=$b \
       uv run python -m tests.spec.run --engine $e $(grep -E '^(gc|exceptions)/' tests/cloader/step5.txt)
     ```
     pass 905, fail 0, skip 3. `spec_diff` on the whole list, in guard and explicit mode, both
     compilers, both ways, is empty:
     ```
     WABOROS_JIT_ARTIFACT=1 WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine jit-x86_64 --json py-$b.json $(cat tests/cloader/step5.txt)
     WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine cloader-jit-x86_64 --json c-$b.json $(cat tests/cloader/step5.txt)
     uv run python tools/spec_diff.py py-$b.json c-$b.json; uv run python tools/spec_diff.py c-$b.json py-$b.json
     ```
     (and the same for `jit-sljit-x86_64`). The guard runs of the list and of the switches pass
     with the GCC `address,undefined` library in the shim (LESSONS 171,
     `ASAN_OPTIONS=handle_segv=0:detect_leaks=0`). CI job `sljit` runs the loops and the switches.
4. `uv run pytest tests/cloader/test_corpus.py`: 0 files outside their class, on Linux x86-64
   and aarch64 (the reader is OS-independent). Explicit files from step 1, all files from step 4
   (B6: guard files where the C loader has a handler, the guard truncations, the spec modules and
   CoreMark's flips in both modes, the step-5 field compared; "The harness").
5. **The committed files** (P1's regenerated set, Decision 7), through the shim and `waboros_run`,
   on every row:
   * every file of the set (x86-64 and aarch64 for the host, guard and explicit, thin and fat) is
     read, and its exports run; the host-import module's import gets the right word; where the
     row has no handler ("Rows"), guard files are refused at step 5;
   * the small module has `heap` 1 (a GC struct global): it runs with the collector file
     supplied, and is refused with `WABOROS_E_NO_COLLECTOR` without one (no compiler);
   * a thin file of the other architecture is refused at step 5 (`e_machine`);
   * a fat file whose code fails step 5 (the other architecture's) gets `WABOROS_E_NEEDS_COMPILER`
     without a compiler, and is compiled and run with the test compiler;
   * a copy with `EI_ABIVERSION` 2 is refused at step 2.
   The pre-D75 fixtures are not loaded by the C loader.
6. **The three GC builds**:
   * `WABOROS_WITH_GC=OFF`: a `heap` 1 file is refused at load, and a `throw_ref`-only module runs;
   * no compiler and no collector file: a `heap` 1 module is refused at instantiation, and the
     store stays usable;
   * the collector supplied at run time, and then embedded with `WABOROS_COLLECTOR_WBO`: `gc/`
     runs with the switches;
   * a collector file with another `module_sha256` is refused;
   * a pytest ties `collector_wasm.c` to `collector.wasm`.
   In step 5c (`tests/cloader/test_gc_builds.py` and ctest; Linux glibc x86-64; the no-GC build in CI jobs
   `cloader` and `sljit`, the embedded collector in `sljit`, which has Python to write its file):
   * `cmake -S native -B build/native-nogc -DWABOROS_WITH_GC=OFF && cmake --build build/native-nogc
     && ctest --test-dir build/native-nogc`: 0 failures; the committed `v1-d75-small-x86_64-*`
     files get `WABOROS_E_NO_GC_BUILD`, and a `throw_ref`/`catch_all_ref`-only module runs through
     the shim (`WABOROS_LOADER_LIB=build/native-nogc`);
   * the default build, no compiler, no collector: instantiating the small module gives
     `WABOROS_E_NO_COLLECTOR`, and the store then instantiates and runs a module without the heap;
   * `uv run python -m tests.cloader.collector /tmp/coll.wbo`, then item 3's switch run on `gc/`
     and `exceptions/` with `WABOROS_CLOADER_COLLECTOR=/tmp/coll.wbo` (pass 905), and again with a
     build configured `-DWABOROS_COLLECTOR_WBO=/tmp/coll.wbo` and `WABOROS_CLOADER_COLLECTOR=embedded`.
7. **CoreMark**: `waboros_run core.<target>-<bounds>.wbo setup --wiring` (`make_files.py`'s names,
   A3) passes its self-check (`tools/run_coremark_jit.py --check`) on every row, in both modes.
   Its time is alternated with `tools/run_coremark_jit.py` on the same file (BENCHMARKS.md),
   which gains a `.wbo` input in step 6b. It loads the file with `artifact.load` for `--target`,
   which defaults to the host's target.
8. **Sanitizers** (Linux, both architectures from step 6c; A9): ctest and `waboros_run` (CoreMark, the committed files,
   `traps.wat` in both modes), built with
   `-DCMAKE_C_FLAGS="-fsanitize=address,undefined,function -fno-sanitize-recover=all"` (Clang).
   Every toolchain the loader supports runs its own sanitizers (maintainer, 2026-12-02): GCC
   `address,undefined` (locally and in CI); Clang `address,undefined,function` in CI (the
   `function` check covers host calls through function pointers; this container lacks Clang's
   sanitizer runtime, LESSONS 171); MSVC `/fsanitize=address` with step 8; musl has none, its
   rows run the plain tests. The loader builds and runs with gcc, Clang (Linux and Apple), MSVC
   and musl.
   Guard mode runs with `ASAN_OPTIONS=handle_segv=0`, so ASan does not take the handler's faults.
   On aarch64 the sanitizers run natively only (CI job `arm64`): ASan does not start under
   qemu-user (measured 2026-12-08: a `-fsanitize=address` program dies of SIGSEGV under QEMU
   8.2.2).
9. **Fuzzing**: `native/tests/loader/fuzz_read.c`, libFuzzer over `waboros_module_load` with a fresh
   engine per input (no state carries from one input to the next), seeded by item 4 (the corpus
   writes the seeds to `build/cloader-seeds`). It is built with `-DWABOROS_FUZZ=ON` and Clang
   (A7). It runs five minutes in `fuzz-nightly.yml` on Linux x86-64 and aarch64
   (`ubuntu-latest`, `ubuntu-24.04-arm`), never blocking.
10. Build sizes ("Measurements to take") recorded in BENCHMARKS.md.
11. `python3 tools/check_docs.py`.

## Plan of steps
Every step stops and reports if it needs more than its size. P1 changes a contract (D75); the
other steps change none. A divergence from Python is a bug in one of the loaders, settled by the
text; if the text does not settle it, the text is amended first (the working freeze: a spec or a
decision, no bump). CLAUDE.md requires a `reviewer` after every JIT, ABI, artifact or trap change,
so P1 and steps 2-9 but 6.1 end with one (6a: aarch64 execution, the instruction cache, BTI, the
handler; 6b: `waboros_run`'s run mode, mixed stores, D71; 6c: the Win64 `ms_abi` test, sanitizers,
fuzzing; step 7: the macOS handler, `MAP_JIT`, the PC on arm64).

In the commands of 6a-6c, `build/native-a64` is the aarch64 cross build that `tests/sljit` and the
shim find by ELF machine:
`cmake -S native -B build/native-a64 -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64
-DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc "-DCMAKE_CROSSCOMPILING_EMULATOR=qemu-aarch64;-cpu;max;-L;/usr/aarch64-linux-gnu"
&& cmake --build build/native-a64`. `$Q` is an aarch64 CPython under
`qemu-aarch64 -cpu max -L /usr/aarch64-linux-gnu -0 "$0"`, as `arm64-bti`'s `qpython` (LESSONS 167),
with `PYTHONPATH=src:.:<the venv's site-packages>`. `S5` stands for `$(cat tests/cloader/step5.txt)`
and `GE` for `$(grep -E '^(gc|exceptions)/' tests/cloader/step5.txt)`.

| step | goal | agent | acceptance | size (lines, estimated) |
|---|---|---|---|---|
| P1 | **D75.** The four targets' bridges pass the word (`edx`/`r8d`/`w2`) in every convention. ARTIFACT.md part 3, S0015, S0003, D34/D32 markers. A word test per import, libcall and nested entry on every JIT target. The committed v1 set regenerated by `tools/make_v1_artifacts.py` (x86-64 and aarch64, guard and explicit, thin and fat) plus a host-import module; one or two pre-D75 files kept (Decision 7) | jit-engineer, then reviewer | the spec suite at parity on the four targets in-process and through files, both modes; `tests/artifact/test_old.py` runs the new set (read, inventory, instantiate, the host import's word, load thin and fat, the version refusals) and refuses the kept pre-D75 thin file(s) on their bridge bytes, regenerating the fat; `tools/jit_dump.py` lists unchanged (its hash covers the `Compiled`, not the trampolines); for each file of `tools/artifact_dump.py OUT DIR` before and after, the `artifact.read` views are equal but for `compiler` (the development digest, `_own_digest`), the trampoline records and the blobs, shown by a comparison whose command and output the report gives (the tool prints one hash per file, so its lists cannot show it); `pytest -q` | src ~60, tests ~170, docs ~40 |
| P2 | **Refusal steps.** `ArtifactError.step` and `.section`, set at the phase boundaries of `load`/`read`; the fat-file SHA-256 check named step 1b in S0014 (Decision 9); no corpus case on the `cannot load:` path | implementer | `tests/artifact/` asserts the step per refusal; `pytest -q` | src ~40, tests ~60 |
| 0 | `native/CMakeLists.txt` restructured; `WABOROS_SLJIT`, `WABOROS_LOADER`, `WABOROS_LOADER_SHARED`; an empty loader and `waboros_run`; the consumer check; MSVC confirmed; a `cloader` CI job on the six runners | implementer | items 1-2 on the six rows | cmake ~100, CI ~70 |
| 1 | The reader (`read.c`, `sha256.c`), the frozen lookup, both dumpers, `--dump`/`--check`, the shim's reader part, the corpus test with its classes and `cases.py` (needs P1 and P2); no executable memory, no handler: copies kept as bytes | implementer | item 4 on explicit files, both architectures | C ~1 350, Python ~600 |
| 2 | Linux: executable memory, `entry`/`sp_stub` bytes tied to `entry.py`, trampoline copies, locks and the store claim, calls without imports; the engines | jit-engineer, then reviewer | `uv run python -m tests.spec.run --engine cloader-jit-x86_64 --xfail tests/cloader/step2-xfail.txt $(cat tests/cloader/step2.txt)` (the `.wast` files whose modules import nothing, listed by the step from the converted JSON) passes, and the same for `cloader-jit-sljit-x86_64`, explicit | C ~900, Python ~300 |
| 3a | Linking, libcalls and references at the API: the import match (as `link.py`; A5), shared memories and tables with their users, globals, tags and function records of imports, exported imports, the six libcalls behind `dispatch` (memory.grow with the i64 move, table.grow, table.init, elem.drop, memory.init, data.drop), every element segment's items at instantiation, host words (`waboros_extern_word`/`_host`) and the reference checks of `waboros_call`, exceptions without the heap; the shim resolves import names (`spectest` as a module, A1); `step3.py`, `step3.txt`, `step3-xfail.txt` and `test_step3_files.py` replace step 2's | jit-engineer, then reviewer | `uv run python -m tests.spec.run --engine cloader-jit-x86_64 --xfail tests/cloader/step3-xfail.txt $(cat tests/cloader/step3.txt)` and the same with `--engine cloader-jit-sljit-x86_64`: fail 0, xpass 0, every xfail entry naming "S0017 step 5" or following one (`test_step3_files.py`; item 3, A6); `WABOROS_JIT_BOUNDS=explicit WABOROS_JIT_ARTIFACT=1 uv run python tools/spec_diff.py jit-x86_64 cloader-jit-x86_64 $(grep -vxFf <(sed 's/\.wast:.*//' tests/cloader/step3-xfail.txt) tests/cloader/step3.txt)` and the same with the two engines swapped: 0 commands, and likewise `jit-sljit-x86_64` against `cloader-jit-sljit-x86_64`; `uv run pytest -q tests/cloader`; `python3 tools/check_docs.py` | C ~750, Python ~180 |
| 3b | Host functions (D75): `waboros_functype` checked exactly (A3), `waboros_host_func`, `dispatch` for host imports ("Host calls" steps 1-5 and 8; A8, A11), the direct call of an exported host import, `waboros_host_message`, `waboros_memory_grow`, `waboros_table_grow`, `waboros_memory_data`; the shim's host callbacks (A13); `tests/cloader/test_runtime.py` with the non-GC rows of "Runtime tests" (the `test_abi.py` ones rewritten as WAT; A9 moves two); ctest `loader_link` (`native/tests/loader/test_link.c`: the committed `v1-d75-host-x86_64-explicit-thin.wbo` with C host functions: the word and `env`, results masked, the record, thunk, `return_call` and libcall paths, host statuses 3, 11, 14 and a private one, a nested call, an interrupt) | jit-engineer, then reviewer | `cmake --build build/native && ctest --test-dir build/native`: 0 failures; `cmake -S native -B build/asan -DCMAKE_C_COMPILER=gcc -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" && cmake --build build/asan && ctest --test-dir build/asan -R loader_`: 0 failures, and the step-3 list through that library (LESSONS 171); a CI step (Linux x86-64) builds with Clang `-fsanitize=address,undefined,function` and runs `ctest -R loader_` (item 8); `uv run pytest -q tests/cloader` (with `test_runtime.py`); 3a's spec runs still pass; `python3 tools/check_docs.py` | C ~300 (with the ctest), Python ~370 |
| 4a | **The handler in C** (Linux glibc x86-64): the registry, installation, the handler and its chain, `broken`, `waboros_guard_nonchaining`, `WABOROS_E_GUARD`; the loader's hooks (step 5 installs and checks, the code area at its mapping, the i32 memories of a guard instance, the check at every entry and after every `dispatch` call); ctest `loader_guard` (`native/tests/loader/test_guard.c`: hand-assembled guard code, each case in a forked child: a trap; foreign faults, sent signals after `SIG_DFL` and `SIG_IGN`; foreign handlers before and after ours; `broken` for `SIG_DFL`, `SIG_IGN` and a declared image; the second copy in both install orders; a fault on another thread; removed entries) and `loader_link_guard` | jit-engineer, then reviewer | `cmake --build build/native && ctest --test-dir build/native`: 0 failures; `cmake -S native -B build/asan-gcc -DCMAKE_C_COMPILER=gcc -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" && cmake --build build/asan-gcc && ctest --test-dir build/asan-gcc -R loader_`: 0 failures (the guard tests set `ASAN_OPTIONS=handle_segv=0`); Clang with `function` in CI | C ~270, ctest ~230 |
| 4b | **Guard mode end to end**: the engines follow `WABOROS_JIT_BOUNDS` (B9); the shim declares the interpreter's image non-chaining; the corpus in full (B6, Q4); `tests/cloader/test_guard.py` (the Python runtime and the C loader in one process in either install order with nested calls, faulthandler enabled after ours, a broken chain during a host call, a foreign fault as without us); CI job `sljit`: item 3's step-4 loops | implementer, then reviewer | item 3's step-4 part (three modes, both engines, `spec_diff` on the 235 files, the guard run under the GCC sanitizers); `uv run pytest tests/cloader`: 0 failures, item 4 in full; `python3 tools/check_docs.py` | Python ~250 |
| 5a | **The heap without collection**: the structs of `instance.c` that `gc.c` needs move to `internal.h` (no behaviour change); `gc.c`'s heap (reservation, regions committed apart, growth by `heap.room`'s numbers but never collecting: a temporary state, removed by 5b), type-info, exception and function-type records with the tid map, the context's GC words (heap, services, RTTs, `IS_SUBTYPE`), the seven services behind `dispatch`, the allocating constant expressions, exceptions in the heap (status 14 read at once, C2), handles and references at the API (`waboros_rooted`, `_ref_kind`, `_ref_release`, `waboros_exception_payload`), the heap's reservation for guard instances (B3); `collector_wasm.c` and path 1 (C3) for `is_subtype`; `WABOROS_E_NO_COLLECTOR` for a heap module in an engine with neither a compiler nor a collector; `Tab.refs` written (read by 5b's roots); the reader keeps the subtype bit, RTTs, thrown tags, the stack-map offset and each segment's type; `tests/cloader/step5.py`, `step5.txt` and `test_step5_files.py` replace step 3's files; the shim's GC values | jit-engineer, then reviewer | `uv run python -m tests.cloader.step5` gives 260 files; for b in guard, explicit and auto, both engines: `WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine $e $(cat tests/cloader/step5.txt)`: pass 64 229, fail 0, skip 1 233 (walk check on the Python side only, A7); item 3's `spec_diff` on the whole list, guard and explicit, both compilers, both ways: empty; `cmake --build build/native && ctest --test-dir build/native`; `uv run pytest -q tests/cloader`; the GCC `address,undefined` library on the guard list run; `python3 tools/check_docs.py` | C ~850, Python ~200 |
| 5b | **The walk and the collection**: the walk and its check (`WABOROS_JIT_WALK_CHECK=1` in `dispatch`), roots, the collection through the collector (batches through `ROOTS`, the store lost from `begin` to the write-back), the host values freed, `WABOROS_JIT_GC_STRESS` and `_POISON`, `dispatch` step 7, the lost-store refusals, `waboros_debug_get` (C1); `test_runtime.py`'s GC rows and the exit-record test (A9), adapted as C8. The handle map is rebuilt from the handle table after each collection (`handles_rehash`). Any heap check starts from the roots, never by scanning from `OBJ`: a constant expression that fails after its allocation leaves an object without a header below the cursor, as in Python | jit-engineer, then reviewer | item 3's step-5 part in full (the three modes with the walk check, the switches on `gc/` and `exceptions/`: pass 905, `spec_diff`, the GCC sanitizers); `uv run pytest -q tests/cloader`; ctest; `python3 tools/check_docs.py` | C ~550, Python ~450 |
| 5c | **The three GC builds**: `waboros_engine_set_collector` and its checks (C4), `WABOROS_COLLECTOR_WBO` through `file(READ … HEX)`, `WABOROS_WITH_GC=OFF` (C5, C6), `tests/cloader/collector.py`, the shim's `WABOROS_CLOADER_COLLECTOR` (C11), `test_gc_builds.py`, the tie of `collector_wasm.c` to `collector.wasm`; CI: job `cloader` builds and tests the no-GC build on Linux x86-64, job `sljit` both builds (the embedded collector's file is written by Python) | jit-engineer, then reviewer | item 6 (step 5c's commands); items 3 and 4 still pass; `python3 tools/check_docs.py` | C ~150, CMake ~50, Python ~120, CI ~40 |
| 6a | **Linux aarch64 execution.** `entry.c`'s AAPCS64 `entry` and `sp_stub` bytes, tied to `aarch64.runtime()` by `test_entry_bytes.py`; `os_posix.c`: `PROT_BTI` and the link-time flush (A10), the handler on Linux glibc aarch64 with the PC from `uc_mcontext.pc` and the removal fence (A11), `WABOROS_GUARD` still OFF by default there (A8); ctests on aarch64: `loader_entry` (hand code with `bti jc` pads, `sp_stub`'s sp % 16 == 0, code written twice, a pad-less C entry killed by SIGILL in a child where the CPU has BTI, after the padded run passed: LESSONS 37), `loader_link`, `loader_guard`, `loader_link_guard`; the shim's aarch64 engines and `shim.HOST` in `tests/cloader/`; `test_step5_files.py` for both architectures (A12); CI `arm64` (item 3 and item 4 in full, a build with `-DWABOROS_GUARD=ON`) and `arm64-bti` (the `loader_` ctests under the emulator, the engines explicit under `qpython`). The default turns ON on aarch64 in a separate commit, after `arm64` has passed item 3 in guard mode, with that run's id in "Changes" (A8) | jit-engineer, then reviewer | `cmake --build build/native && ctest --test-dir build/native`: 0 failures. `build/native-a64` configured with `-DWABOROS_GUARD=ON`, then `ctest --test-dir build/native-a64`: 0 failures, and `loader_entry`, `loader_link`, `loader_guard`, `loader_link_guard` and `bti_control` among them. `readelf --dyn-syms build/native-a64/waboros_run build/native-a64/libwaboros_loader_shared.so` shows no undefined `__clear_cache`. `uv run pytest -q tests/cloader/test_entry_bytes.py tests/cloader/test_step5_files.py`. For e in `cloader-jit-aarch64`, `cloader-jit-sljit-aarch64`: `WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=explicit $Q -m tests.spec.run --engine $e --json $e.json S5`: pass 64 229, fail 0, skip 1 233; `WABOROS_JIT_ARTIFACT=1 WABOROS_JIT_BOUNDS=explicit $Q -m tests.spec.run --engine jit-aarch64 --json py-a64.json S5` (and `jit-sljit-aarch64`), then `spec_diff` both ways is empty. `$Q -m pytest -q tests/cloader`: 0 failures. CI `arm64`, natively: item 3's step-5 commands with the aarch64 engines (three modes; the switches on `GE`: pass 905; `spec_diff` in guard and explicit, both compilers) and `WABOROS_JIT_REQUIRE=1 uv run pytest -q tests/cloader` (item 4 in full, guard files included). x86-64: item 3's step-5 commands unchanged. `python3 tools/check_docs.py` | C ~130 (ctest ~70), Python ~90, CMake ~15, CI ~45 |
| 6b | **`waboros_run`, the files, CoreMark, mixed stores, D71.** `waboros_run`'s run mode with `--wiring`, `--collector`, `--expect-trap` and `--guard` (A1); `tests/cloader/traps.wat` (A2); `tests/cloader/make_files.py` (A3); `tests/cloader/test_waboros_run.py`: item 5 on the host's architecture (the committed `small` files' exports with the collector, `small` and traps of `make_files.py` against the Python loader on the same files, `--guard` on an explicit file exits 2); `cloader-mixed-<arch>` (A4); D71's test with `waboros_debug.host_bridge` (A5); `run_coremark_jit.py` takes a `.wbo` (item 7); CI `sljit` and `arm64`: the mixed loops, `make_files.py` and the `waboros_run` runs, the alternated CoreMark; a BENCHMARKS.md row | implementer (the Python and `waboros_run`) + jit-engineer (mixed stores, D71), then reviewer | `uv run python -m tests.cloader.make_files build/files`; for b in guard, explicit: `build/native/waboros_run build/files/core.jit-x86_64-$b.wbo setup --wiring > c-$b.txt && uv run python tools/run_coremark_jit.py --check c-$b.txt`; the same with `jit-aarch64` in CI `arm64`. `uv run pytest -q tests/cloader`: 0 failures (with `test_waboros_run.py` and D71's test); `$Q -m pytest -q tests/cloader/test_runtime.py`: 0 failures. For b in guard, explicit, auto: `WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=$b uv run python -m tests.spec.run --engine cloader-mixed-x86_64 --json m-$b.json S5`: pass 64 229, fail 0, skip 1 233; in guard and explicit, `spec_diff` against `WABOROS_JIT_ARTIFACT=1 --engine jit-x86_64` on S5 is empty both ways. `cloader-mixed-aarch64`: explicit under `$Q`, all three modes in CI `arm64`, the same numbers and `spec_diff`. CoreMark through `waboros_run` and through `run_coremark_jit.py` on the same file, alternated three times per mode, here (x86-64) and in CI `arm64` (aarch64), recorded in BENCHMARKS.md with the conditions. `ctest --test-dir build/native`: 0 failures; `python3 tools/check_docs.py` | C ~210, Python ~250, CI ~40 |
| 6c | **The Win64 test build, sanitizers, fuzzing.** `waboros_loader_win64` and ctest `loader_link_win64`, the Win64 `entry` bytes tied to `x86_64.runtime("win64")` (A6); item 8 on both architectures, the `waboros_run` runs included (A9); `native/tests/loader/fuzz_read.c`, `WABOROS_FUZZ`, a `cloader-fuzz` job in `fuzz-nightly.yml` on `ubuntu-latest` and `ubuntu-24.04-arm` (A7) | jit-engineer, then reviewer | `cmake --build build/native && ctest --test-dir build/native`: 0 failures, `loader_link_win64` among them; `uv run pytest -q tests/cloader/test_entry_bytes.py`. `cmake -S native -B build/asan-gcc -DCMAKE_C_COMPILER=gcc -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" && cmake --build build/asan-gcc && ctest --test-dir build/asan-gcc -R loader_`: 0 failures. With `ASAN_OPTIONS=handle_segv=0:detect_leaks=0`, `build/asan-gcc/waboros_run` passes and reports nothing on: CoreMark in both modes (self-check), the committed `small` files with the collector, and the traps in both modes with `--expect-trap`. The same with Clang `address,undefined,function` (CI `sljit`). In CI `arm64` both builds natively. `cmake -S native -B build/fuzz -DCMAKE_C_COMPILER=clang -DWABOROS_SLJIT=OFF -DWABOROS_FUZZ=ON -DCMAKE_C_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" && cmake --build build/fuzz && ASAN_OPTIONS=handle_segv=0 build/fuzz/waboros_fuzz_read -max_total_time=300 build/cloader-seeds`: no crash; `fuzz-nightly.yml` by `workflow_dispatch` completes on both runners. `python3 tools/check_docs.py` | C ~90, CMake ~30, CI ~85 |
| 6.1 | Build sizes and RAM at run time ("Measurements to take") | runner | a BENCHMARKS.md section with both; Open question 1 answered from it, flash and RAM | tools ~120 |
| 7a | **Both Macs without the handler** (Decision 13): `os_posix.c`'s Apple parts (`MAP_JIT` and the write toggle, `sys_icache_invalidate`, stack bounds, `pthread_threadid_np`); `entry.c`'s AAPCS64 gate with `__APPLE__` and the arm64e `#error`; `test_entry.c` on Apple; `loader_entry`/`loader_link` on Darwin arm64; the shim's `.dylib` and Mach-O machine (a universal file refused); a macOS step in `ci.yml` `cloader` (explicit) | jit-engineer, then reviewer | here: ctest 0 failures, `pytest tests/cloader` unchanged, the x86-64 explicit step-5 loop, the zig compile and link for both macOS targets clean. CI `macos-26` and `macos-26-intel`: `loader_entry` and `loader_link` listed, ctest 0 failures; uv's Python native; `WABOROS_JIT_REQUIRE=1 uv run pytest -q -rs tests/cloader` 0 failures; CoreMark explicit `--check`; the guard file refused at check 5; S5 explicit with the walk check fail 0, `spec_diff` empty both ways; `gc/` and `exceptions/` under stress and poison fail 0; the stack bounds printed | C ~70, CMake ~5, Python ~30, CI ~50 |
| 7b | **The Darwin handler**, both architectures: SIGSEGV and SIGBUS (both installed or neither), the PC through `__ss.__rip` or `arm_thread_state64_get_pc`/`set_pc_fptr`, `broken` on either signal; `WABOROS_HANDLER` with `__APPLE__`; `WABOROS_GUARD` OFF on Apple; `loader_guard`/`loader_link_guard` on Apple (`os_page()` for the page size, both signals, a Darwin table of expected endings); `test_guard.py` with both signals; CI `build/native-guard` with `-DWABOROS_GUARD=ON` | jit-engineer, then reviewer | here: Linux ctest 0 failures, the x86-64 step-5 loops unchanged, the GCC `address,undefined` guard run, the zig compiles with `-DWABOROS_GUARD=1`. CI, both Macs, guard build: both ctests listed and 0 failures; `pytest -rs tests/cloader` 0 failures with no guard skip; CoreMark guard and explicit `--check`; S5 in guard, explicit and auto fail 0; `spec_diff` empty both ways in guard and explicit | C ~180 (ctest ~100), CMake ~10, Python ~40, CI ~30 |
| 7c | `WABOROS_GUARD` ON on macOS in its own commit naming 7b's runs (Decision 13 (10)); `shim.guard_row` with `darwin`; `WABOROS_CLOADER_GUARD` removed; one macOS build | orchestrator | 7b's CI commands on the default build, both Macs | CMake ~5, Python ~5, CI about -15 |
| 7d | **Apple Clang sanitizers** (item 8): `address,undefined`, `ctest -R loader_`, `waboros_run` (CoreMark both modes, `small` with the collector, every trap), `ASAN_OPTIONS=handle_segv=0:handle_sigbus=0:detect_leaks=0`; `function` tried once | runner, then orchestrator | CI both Macs: no sanitizer report, each command's status checked (LESSONS 177) | CMake ~5, CI ~35 |
| 8a | **Windows without the handler**, x64 and ARM64 (Decision 12): `os_windows.c` (`VirtualAlloc`/`VirtualProtect`/`VirtualFree` with W^X, `FlushInstructionCache` after the flip, `SRWLOCK`, `GetCurrentThreadId`, raw `GetCurrentThreadStackLimits`; guard install refuses with its reason, `waboros_guard_nonchaining` a no-op); `entry.c`: `ENTRY_WIN64` on `_WIN32 && _M_X64`, the AAPCS64 bytes on `_M_ARM64`; CMake builds the runtime and GC sources on Windows, `loader_entry` (`test_entry.c` portable through the os functions) and `loader_link` there; `waboros_run`'s run mode on Windows (`QueryPerformanceCounter`); the shim: DLL name, PE machine, `build/native/Release` or `WABOROS_LOADER_LIB`, no `CDLL(None)` on win32, the binary path in `test_waboros_run.py`; CI `cloader` Windows rows: uv, the spec fetch, `make_files`, the explicit runs | jit-engineer, then reviewer | here: `ctest --test-dir build/native` 0 failures (`loader_link_win64` among them); `uv run pytest -q tests/cloader` 0 failures; the x86-64 explicit step-5 loop unchanged (pass 64 229, fail 0, skip 1 233); the mingw x64 build (linked) and the `clang --target=aarch64-w64-mingw32` compile of `native/loader/*.c` and `waboros_run.c` clean with `-Wall -Wextra -Wconversion`. CI `windows-latest` and `windows-11-arm`: `ctest -C Release` 0 failures with `loader_entry` and `loader_link` listed; `waboros_run core.jit-$A-explicit.wbo setup --wiring` passes `run_coremark_jit.py --check`; the guard CoreMark file refused at check 5; `WABOROS_JIT_REQUIRE=1 uv run pytest -q -p no:faulthandler tests/cloader` 0 failures; `WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=explicit` spec run of `cloader-jit-$A` on S5 fail 0, `spec_diff` against `WABOROS_JIT_ARTIFACT=1 --engine jit-$A` on the same runner empty both ways, the switches on GE fail 0; `python3 tools/check_docs.py` | C ~230, CMake ~20, Python ~70, CI ~45 |
| 8b | **The vectored handler**, x64 and ARM64: the registry into `guard.c` (no change of behaviour on Linux); `AddVectoredExceptionHandler(1, …)`: ours only for `EXCEPTION_ACCESS_VIOLATION` at a fault point (`Rip`/`Pc`) with `ExceptionInformation[1]` in a reservation, then the PC set and `EXCEPTION_CONTINUE_EXECUTION`, otherwise `EXCEPTION_CONTINUE_SEARCH`; `broken` 0 once installed; the handler not ASan-instrumented; `WABOROS_GUARD` OFF on Windows; ctest `loader_guard_win` (a trap; a foreign fault reaching a later handler or `__except`; a second copy through `LoadLibrary` in both install orders; a foreign fault with nothing behind ends a child with 0xC0000005); `test_guard.py`'s Windows cases (both handlers in both orders, faulthandler enabled after ours); CI with `-DWABOROS_GUARD=ON`, the three bounds modes. Then its own commit: `WABOROS_GUARD` ON on Windows and the Python side's row list gains it, with the run ids (Decision 12 (8)) | jit-engineer, then reviewer | here: ctest 0 failures (`loader_guard`, `loader_link_guard`); the x86-64 step-5 loops (three modes, both engines) unchanged with `spec_diff` empty in guard and explicit, the guard run under GCC `address,undefined`; the mingw and clang compiles of `os_windows.c` and `guard.c` with `-DWABOROS_GUARD=1` clean. CI, both Windows rows: `loader_guard_win` listed, ctest 0 failures; for b in guard, explicit, auto, `WABOROS_JIT_WALK_CHECK=1 WABOROS_JIT_BOUNDS=$b` on S5 fail 0, `spec_diff` empty both ways in guard and explicit; CoreMark guard and explicit `--check`; `test_waboros_run.py` traps in both modes; `WABOROS_JIT_REQUIRE=1 uv run pytest -q -p no:faulthandler tests/cloader` 0 failures | C ~250 (ctest ~130), CMake ~10, Python ~80, CI ~25 |
| 8c | **CET on x64**: `GetProcessMitigationPolicy(ProcessUserShadowStackPolicy)` decides as the Python runtime's policy (registration needed, or refusal at step 5 with its text when strict mode forbids it or `SetProcessDynamicEHContinuationTargets` is missing, found by `GetProcAddress`); `os_guard_add` registers every resume address before the code runs, `os_guard_remove` unregisters before the unmap, in chunks of at most 65 535, a failed add rolled back, its own error (Decision 12 (5)); `/CETCOMPAT` on `waboros_run` (MSVC x64) | jit-engineer, then reviewer | CI `windows-latest`: `dumpbin /headers waboros_run.exe` shows "CET compatible"; the `/CETCOMPAT` `waboros_run` passes the guard traps (`--expect-trap`) and CoreMark guard `--check`; `test_waboros_run.py`'s forced-CET test (strict shadow stacks and context-IP validation, `system` and `in-process`): in-process the traps pass with exit 0, the strict system policy refused at check 5 where the loader sees `CetDynamicApisOutOfProcOnly` (0x100), else its traps pass too, never 0xC0000409; skipped only where `IsUserCetAvailableInEnvironment` is false; `python3 tools/check_docs.py` | C ~90, CMake ~5, Python ~60, CI ~10 |
| 8d | **MSVC ASan** (item 8): `/fsanitize=address`, the ASan runtime directory on `PATH`; ctest and `waboros_run` only (an ASan DLL does not load into a `python.exe` without ASan) | runner, then orchestrator | CI `windows-latest`: `cmake -S native -B build/asan-msvc -DWABOROS_SLJIT=OFF "-DCMAKE_C_FLAGS=/fsanitize=address /Zi" -DCMAKE_EXE_LINKER_FLAGS=/INCREMENTAL:NO && cmake --build build/asan-msvc --config Release && ctest --test-dir build/asan-msvc -C Release -R loader_` 0 failures; its `waboros_run` reports nothing on CoreMark in both modes (`--check`), `small` with the collector and the traps in both modes; `windows-11-arm` tried once, the result in "Changes" (Decision 12 (6)) | C ~5, CMake ~5, CI ~30 |
| 9 | Linux musl (x86-64, aarch64) and Android (x86-64, arm64): the bionic and musl notes of `os_posix.c`, the NDK build (CMake's Android toolchain file; the shared library for the shim), the CI steps | jit-engineer + runner, then reviewer | musl, both architectures: items 1, 5, 7 and 8's `waboros_run` runs (no sanitizer); a fully static `waboros_run` (`-static`, musl libc linked in; `file` reports "statically linked", `ldd` none) runs CoreMark and the committed files, and the same binary runs on a glibc host of its architecture (maintainer, 2026-12-03); and item 3 with `cloader-jit-x86_64` in the x86-64 container. Android x86-64: `tests/cloader/test_android.py` in the cell's app (the shim loads the NDK-built library; guard faults through libsigchain, as `tests/jit/test_android.py`), and `waboros_run` over `adb shell` (no ART) for CoreMark and the committed files. Android arm64: the same where an arm64 emulator runs, else the build | C ~60, CMake ~30, Python ~80, CI ~100 |
| 10 | Docs ("Docs this changes"), a DECISIONS entry | orchestrator | `python3 tools/check_docs.py` | — |
| 11 | Final review without the implementers' reasoning: the whole loader against S0014, S0015 and this spec, C99 conformance | reviewer | findings closed | — |

* **Order**: P1 and P2, then 0. Step 1 needs P1 (the corpus uses the D75 files) and P2 (the
  steps), and no executable memory or handler. Then 2-6 on Linux glibc (item 4 in full after
  step 4), 6.1, 8 (Windows), 7 (macOS) and 9: Windows before macOS (maintainer, 2026-12-06); the
  step numbers stay as they are, so the references to them hold.
* **Total** (estimated): about 5 760 lines of C, 1 530 of Python, 160 of CMake and 350 of CI,
  plus P1 and P2. With step 6 re-estimated as 6a-6c (2026-12-08), this becomes about 5 990 lines
  of C, 1 730 of Python, 205 of CMake and 395 of CI. With step 8 re-estimated as 8a-8d
  (2026-12-11: C ~575, CMake ~40, CI ~110, Python ~210 instead of 450, 30, 30 and none), about
  6 115 lines of C, 1 940 of Python, 215 of CMake and 475 of CI. With step 7 re-estimated as 7a-7d
  (2026-12-19: C ~250, Python ~75, CMake ~25, CI ~100 instead of 300, none, none and 30), about
  6 065 lines of C, 2 015 of Python, 240 of CMake and 545 of CI.
* **Step 8's order**: 8a, 8b, the commit turning `WABOROS_GUARD` ON on Windows, then 8c; 8d needs
  only 8a, its guard runs need 8b. A reviewer after 8a, 8b and 8c.
* **Step 7's order**: 7a, 7b, 7c (the commit turning `WABOROS_GUARD` ON on macOS), then 7d. A reviewer
  after 7a and 7b.
  This is scaled from the Python sizes: `artifact.py` 1 184, `instance.py` 1 374, and `heap.py`,
  `collect.py`, `walk.py`, `guard.py` and `execmem.py` about 1 460. C needs more lines per rule
  and has no ctypes plumbing.

## Measurements to take
* Load and instantiation time against Python's, for CoreMark and a GC module (BENCHMARKS.md,
  "Instantiation from an artifact").
* CoreMark through the C loader against the Python loader on the same file, alternated, per row.
  The code bytes are the same, so a difference points to a context or placement discrepancy.
* A host call through `dispatch`: the import loop of STATIC-BUILDS.md ("Cheap host calls"), a C
  host against a Python host.
* **Build sizes** (step 6.1; Open question 1):
  * the stripped size (text + data, `size` after `strip`) of a static `waboros_run` in four
    builds: full, no compiler, no GC, neither;
  * at `-Os` (MinSizeRel) and `-O2`, x86-64 and aarch64, LTO
    (`CMAKE_INTERPROCEDURAL_OPTIMIZATION`) on and off;
  * the collector's thin `.wbo` per architecture and bounds mode;
  * **RAM at run time** (maintainer, 2026-12-09: the stripped size is flash; 150 KB of flash is
    little, of RAM it is not), for `waboros_run` in the same four builds (`-Os`, LTO on) on three
    modules: the `small` module with the collector, CoreMark, and a GC module that collects; guard
    and explicit; x86-64 here and aarch64 natively in CI (`arm64`: an RSS under qemu-user is
    QEMU's):
    * static RAM: `.data` + `.bss` of the stripped static binary;
    * the loader's own heap (`malloc`): its peak, and what stays after instantiation;
    * mapped memory by kind: executable code (the file's code and the trampoline copies), the
      module's own linear memories and tables (reported apart: they are the program's, not the
      loader's), the GC heap committed against reserved, and the guard reservations (address space
      only, no RAM);
    * the process's peak RSS (`VmHWM`) less that of a static `int main(void){return 0;}` built the
      same way, as the whole-process figure;
    * measured from outside (valgrind massif for the heap, `--pages-as-heap=yes` for the mappings,
      `/proc/<pid>/status`), with no change to `waboros_run`'s behaviour; where a tool cannot see a
      kind, the report says so instead of estimating.
  * recorded in BENCHMARKS.md with the compiler version. Until D68 exists, "full" and "no GC" use
    S0016's `waboros_sljit` as a stand-in for the compiler's sljit part and say so.
  * The orchestrator's inputs (2026-11-24; sljit 39c508d1, gcc 13, the full sljit API as the shared
    library):
    * sljit text 56 KB (x86-64) and 47 KB (aarch64) at MinSizeRel `-Os`, 90 and 80 KB at `-O2`;
    * `collector.wasm` 1 517 bytes, thin `.wbo` 11.4 KB and 11.1 KB (code 3.7 and 3.6 KB);
    * CoreMark 19.5 KB of wasm, thin `.wbo` 53 KB and 48 KB.
  * For scale, in Python lines: the front end 1 962; the JIT's common core (compiler, lower,
    liveness, backend, simd) about 1 760; the sljit backend 1 728 (both architectures); the loader
    and runtime side about 4 000. So the compiler is expected to be sljit plus a C port of about
    5 400 Python lines, against about 4 000 for the loader.

## Risks
* **Two implementations of instantiation** (D72's accepted risk). Covered by items 3-5 and the
  runtime tests. RUNTIME-MODULES.md item 4 names where re-implementations fail: the order of traps.
* **The handlers** (R6):
  * four mechanisms on eight guard rows, Android's beside ART;
  * a second handler beside Python's in the shim process;
  * on Windows, faulthandler in front of ours (LESSONS 59), which the C loader cannot see;
  * under CET, a resume address that is not registered ends the process;
  * on Windows the vectored handler is never removed, so unloading the loader's DLL (`FreeLibrary`)
    would leave a dangling handler in the list; ctypes never unloads a DLL (step 8b review).
  S0006's chaining is the contract. ctest checks both install orders, `waboros_run` runs guard
  traps with no Python handler, and step 8 runs a `/CETCOMPAT` build.
* **Old bridges**: a pre-D75 file's host call could go to the wrong function (the check is
  best-effort). Decision 7 removes such files from everything but the Python refusal test.
* **Android**: the handler beside ART (libsigchain), and a child process that resets the chain
  (S0006). The arm64 row may stay build-only until a runner has an arm64 emulator.
* **Executing a file's blob** is new on every row (Python never does). Steps 2, 7 and 8 are the
  first runs.
* **The walk and the collector** run across foreign frames: a wrong site number corrupts the heap
  silently. The walk check and poison run in item 3.
* **Hidden Python behaviour**: a choice of `instance.py` that is neither contract nor in the table
  shows up as a `spec_diff` line or a runtime-test failure. It then goes into the table, or into
  part 3.
* **MSVC's C**: clang-cl is the fallback (step 0).

## Alternatives considered
* **Q1, what it is** (decided: test tool). The other option was a product from the start: a
  stable, versioned API and `find_package`, which is phase-6 work done in C.
* **Q2, rows** (decided: six rows, then musl and Android by Decision 8). The other option was
  Linux glibc only. macOS and Windows cost about 300 and 450 lines plus their CI rows and the
  first runs of the file's `win64` blob; musl and Android about 60 lines plus their CI steps.
* **Pre-D75 files** (Decision 7, (a')). The rejected options were a `features_optional` bit that
  the C loader requires, a `features_required` bit (rejected by D75), the compiler version (a
  development string's source hash has no order), and best-effort support of old host calls.
* **Q3, harness** (decided: shim plus `waboros_run`). The other options were:
  * a C line server under the Python runner: about 250 C lines, process isolation, no Python in
    the C process, round trips of about 10-20 µs (estimated);
  * a standalone C wast runner now: about 600 C lines, the runner's semantics written twice, and
    no `spec_diff`.
* **Q4, host calls** (decided: D75). The other options were:
  * a pool of preprocessor-made dispatchers (`WABOROS_HOST_SLOTS`), with a fixed limit;
  * per-import machine-code thunks, per-architecture bytes;
  * the raw part-3 signature, which cannot tell imports apart.
* **Q5, data in the build** (decided). The other option was run-time supply only.
* **Q6, refusal agreement** (decided: accept/refuse, dump, step). Finer check ids and message
  equality were rejected: S0014 does not make them normative.
* **Reuse WAMR pieces**: its AOT format, context and convention are its own
  ([WAMR-INTEROP.md](../WAMR-INTEROP.md)). Only its platform layer fits, and it brings a licence
  and a build for about 600 lines of `os_*.c`.
* **Rust or Zig**: D60 chose C.
* **C generated from the Python loader**: it is ctypes over Python objects, and D36 asks for a
  loader written from the text.
* **Instantiation as a wasm runtime module**: rejected by D72.
* **`entry` as `.S` files**: needs `enable_language(ASM)` and MASM syntax. Byte arrays tied to
  `entry.py` need no assembler (ARTIFACT.md part 1 plans the hex bytes).
* **A local's address instead of `sp_stub`**: wrong under ASan's fake stack ("What is contract").
* **Mach exception ports on macOS**: Wasmtime's default; the oracle uses signals.
* **A separate C runtime for the no-compiler build**: one library with options instead; the seam
  pointer may be NULL.

## Open questions
None. *(Former Open question 1, the no-compiler and no-GC builds: decided 2026-12-09 (maintainer),
option (a), both kept; DECISIONS.md D79.)*

## Docs this changes
When approved and implemented:
* By P1 (D75):
  * ARTIFACT.md part 3: "Host functions" (`host(ctx, slots, word)`) and a fixed per-architecture
    row;
  * [S0015](S0015-boundary-convention.md): the bridge rows;
  * [S0003](S0003-jit-context-abi.md): the `host` prototype;
  * DECISIONS.md D34 and D32: markers;
  * D75 itself:
    * its Evidence "S0017 Q4 (a)-(c)" becomes "S0017, Alternatives considered (Q4)";
    * "the C loader's dispatcher checks the word's range and `ctx[word]`" becomes
      "best-effort; the C loader requires files written after D75 (S0017 Decision 7)";
  * `tests/artifact/data/README.md`: the regenerated set (made by `tools/make_v1_artifacts.py`,
    with the host-import module), the one or two pre-D75 files kept only for the Python refusal
    test, and the removal of the rest.
* By P2: [S0014](S0014-artifact-format.md) "Order of checks": step 1b, the frozen lookup's rules
  ("Loading", 2), and `ArtifactError.step` and `.section` in "Semantics: the loader".
* [ARTIFACT.md](../ARTIFACT.md):
  * part 1: "Planned: hex bytes" points to `native/loader/entry.c`;
  * part 2: "A loader refuses … whose `compiler` string is not the store's" names the waboros
    loader, with the foreign-host rule and its target check beside it;
  * "Versioning rules": the last bullet names this spec.
* [D70](../DECISIONS.md) and S0015 "Compatibility": the foreign-blob path and the per-architecture
  rule are exercised by the C loader before phase 6 (a foreign host, S0014 Q3). The waboros
  loader's rule is unchanged.
* [ROADMAP.md](../ROADMAP.md): phase 6's deferred list notes that the foreign-blob path already
  runs in the C loader; "Next" (6)(b) is done.
* [S0016](S0016-sljit-on-the-boundary.md) "Where it lives": a marker that "no generated sources"
  reads "no generator outside CMake" (Decision 5), and that `native/` configures without the
  submodule.
* [S0006](S0006-guard-pages.md): the row table gains the C loader's handler on the oracle's
  guard rows (none on Linux musl aarch64, opt-in on Android arm64, as the Python runtime), and the
  C `broken` rule.
* [RISKS.md](../RISKS.md) R6: the C loader's handlers, the shim process with two copies,
  Windows faulthandler.
* [DECISIONS.md](../DECISIONS.md): D36's marker exists; an entry when the loader is implemented
  (rows, harness, GC builds, Decisions 7-9, Open question 1).
* [TESTING.md](../TESTING.md), [TARGETS.md](../TARGETS.md),
  [MICRO-COMPILERS.md](../MICRO-COMPILERS.md) ("The C variant" links the seam and the three
  collector paths), [BENCHMARKS.md](../BENCHMARKS.md), CLAUDE.md "Commands",
  [LESSONS.md](../LESSONS.md) (traps found on the way).

## Changes
* 2026-11-24: created (draft).
* 2026-11-24: the three paths of the GC collector stated explicitly (maintainer's clarification).
* 2026-11-24: build sizes as a measurement (step 6.1) with the orchestrator's inputs; whether the
  no-compiler and no-GC builds stay is decided after it.
* 2026-11-24: Q1-Q6 decided by the maintainer (Decisions 1-6; the rejected options in
  "Alternatives considered"). The draft had recommended Q2 (a), Q3 a C line server, Q4 a
  dispatcher pool and Q6 (a) alone.
* 2026-11-25: revised to the decisions: a Decisions list, six rows, the internal API with
  `dispatch`, the harness, and the plan with P1, P2 and steps 7 and 8.
* 2026-11-25: revised after an independent review (docs only). Blocking: the compiler-string
  rule stated exactly (step 4 as `_head`, S0014 Q3's target check, no step-5 compare); the designed
  exceptions to Decision 6 (E1, E2, fat); the inventory dump defined; the corpus with and without
  the test compiler. Should-fix: the dispatcher check best-effort (Open question 1) and its steps
  after `_host`; `sp_stub` kept; locks and the one-thread rule; the collection after `collect.py`;
  the C API extended; the plan (P1 before step 1, step 2's command, step 3 to the jit-engineer,
  reviewers, the D35 statement); D47 (a)/(d); the handlers per OS (CET targets, `raise` only after
  `SIG_DFL`/`SIG_IGN`, `broken`, faulthandler, `arm_thread_state64_get_pc`); the trampoline copy
  (adopted after the whole file, per engine, D71's test, M5); the runtime tests; `_frozen`'s rules;
  `ArtifactError.section`; `no_sanitize("function")`; Docs this changes extended; nits.
* 2026-11-25: open question 1 decided (maintainer): no format bit; P1 regenerates the committed set with a
  host import, the old files stay only for the refusal test.
* 2026-11-25: open question 2 decided (maintainer): Linux musl and Android are rows of this spec.
* 2026-11-25: open question 4 decided (maintainer): (a), the fat-file SHA-256 is S0014's step 1b.
* 2026-11-25: revised to Decisions 7-9: the dispatcher text, item 5 and P1 on the regenerated
  set; four new rows (Linux musl and Android, both architectures) with their evidence and a
  step 9; the remaining open question renumbered 1 (the build sizes).
* 2026-11-25: revised after a second independent review (docs only). Blocking: the dispatcher's
  lost-store check after the call, as `callback`; E1-fat and E2-fat classes, the `fat` dump, and
  E2's compare. Should-fix: GC roots only of the any, extern and exn hierarchies; references at
  host functions as `_ref_host`; one handle per object in the C store; the `test_abi.py`
  scenarios rewritten as WAT and the D34 shim rule; step 1 without executable memory or the
  handler, the full corpus after step 4; reviewers after steps 6 and 7; guard rows per
  architecture and D47 rule 3; a process lock for the handler; the walk's checks; C API calls
  (`waboros_ref_kind`, `waboros_host_message`, `waboros_guard_nonchaining`, host-side grow and
  table calls); `_GNU_SOURCE`; the sljit known-target difference; P1's dump acceptance. Nits:
  `check` "1b", the trampoline check at Python's point, the main-thread stack rule on glibc, type
  ids below 2²⁰, the collector hash in path 2, strict UTF-8, `--wiring` and CoreMark's tool,
  `cases.py`, the D47 (d) record at approval, estimates marked.
* 2026-11-25: Decision 10 (no guard handler on musl aarch64 and Android arm64, as the oracle;
  a handler there is a v2 candidate for both loaders).
* 2026-11-25: Decision 10 amended (maintainer, option A): Android arm64 has the handler, opt-in
  (`guard_rows`, not `verified`), in the Python runtime now and in the C loader at step 9; musl
  aarch64 still none (its JIT now runs explicit with our own I-cache flush, S0004).
* 2026-11-25: Decision 11 (handles released: weak in Python, `waboros_ref_release` in C).
* 2026-11-25: Decision 11 implemented in the Python runtime (the oracle); the two tests in the runtime-test table.
* 2026-11-25: approved by the maintainer (Decisions 1-11; the build-size question stays open until step 6.1); D76 records it. First step: P1.
* 2026-11-25: P1 implemented (D75): the four targets' bridges pass the word; `tests/jit/test_host_word.py`; the
  committed `v1-d75` set (16 files, `small` and `host`) replaces the earlier ones, two pre-D75 x86-64 files kept
  for the refusal on the bridge bytes.
* 2026-11-25: P2 done: `ArtifactError.step` and `.section` (`artifact.py`, phase wrappers), S0014 step 1b,
  `tests/artifact/test_steps.py` and a conftest guard; the two exits in `artifact.NO_STEP` carry no step.
* 2026-11-25: executable memory: the loader copies `.text`, never maps it from the file (Android 10 / 16 KiB pages; RISKS R2).
* 2026-11-25: Decision 11 amended by S0018 Decision 4 (generation-checked handles, explicit roots).
* 2026-11-26: step 0 done: `native/CMakeLists.txt` restructured (`WABOROS_LOADER`, `WABOROS_LOADER_SHARED`, `WABOROS_SLJIT`, and the inert `WABOROS_WITH_COMPILER`, `_WITH_GC`, `_GUARD`, `_COLLECTOR_WBO`); `waboros_loader`, `waboros_loader_shared`, `waboros_run` (usage, `--version`); ctest `loader_smoke`, `loader_run_version`, `consumer_nosljit`; a `cloader` CI job on the six runners (the Windows rows build with `-DWABOROS_SLJIT=OFF`: `waboros_sljit.c` and `test_native.c` are POSIX (mmap, fork); the macOS rows build sljit too, see the next entry). MSVC: `C_STANDARD 99` is passed unchanged and CMake adds no flag for it (MSVC compiles C as C11/17 by default); not yet confirmed by CI, the fallback is `-T ClangCL`. A multi-config generator needs `--build-config`/`-C` in the consumer tests, added.
* 2026-11-26: the macOS rows (`macos-26`, `macos-26-intel`) build and ctest `waboros_sljit` (`sljit: "ON"`). The first run failed on macos-26: Apple Clang's arm64 default (apple-m1) defines `__ARM_FEATURE_ATOMICS`, which `waboros_sljit.c` refuses; `native/CMakeLists.txt` now adds `-march=armv8-a` to `waboros_sljit` on Apple arm64 (S0016 baseline: ARMv8.0-A). `test_native.c` `test_baseline` on aarch64 asserts: CAS refused by sljit, an atomic pair is `ldxr`/`stxr`, no CAS or LDADD-class word (checked here under qemu-aarch64 and with `-march=armv8.1-a` still hitting the `#error`); `test_native.c` no longer needs `sys/auxv.h`/`PROT_BTI` off Linux. Not yet confirmed by CI: that `-march=armv8-a` drops `__ARM_FEATURE_ATOMICS` on Apple Clang (else the `#error` shows it; fallback `-mcpu=generic`). Windows stays OFF.
* 2026-11-26: the Windows rows (`windows-latest`, `windows-11-arm`) build and ctest `waboros_sljit` under MSVC (`sljit: "ON"`; unverified until CI runs): `test_native.c` maps its code with `VirtualAlloc`/`VirtualProtect`/`FlushInstructionCache`, the BTI ping-pong and control (`fork`) are not registered on Windows, `waboros_sljit` exports all symbols from its DLL (`WINDOWS_EXPORT_ALL_SYMBOLS`).
* 2026-11-26: step 1 done: the reader (`native/loader/read.c`, `sha256.c`, `compiler.h`; about 1 480 lines of C in `read.c`, 1 730 with `sha256.c`, the headers and `waboros_run.c`): the frozen lookup and step 1b, steps 2-6 with the Python reader's checks (canonical type keys, subtyping for the constant expressions' typing, the stack maps, the trampolines against the engine's per-compiler-string copy, kept as bytes), the inventory dump in C and in Python (`tests/cloader/dump.py`), `waboros_run --dump`/`--check`, the ctypes shim with the test compiler, `tests/cloader/cases.py` and `test_corpus.py` (about 860 lines of Python, 43 % over the 600 estimated: the modules family, the subtyping modules and the thin flips were added; the C side, 1 730 lines with the headers and `waboros_run.c`, is 28 % over its 1 350), ctest `loader_check_committed` and `loader_check_other_architecture`, the corpus in CI (`sljit`, `arm64`). Item 4 on explicit files: 0 files outside their class on Linux x86-64 (173 whole-file cases, 2 529 module files, 31 424 prefixes, 9 000 flips of fat and thin files, 16 committed files). Points the text left open, settled by the oracle: Python's `ArtifactError.section` of a constant-expression error is `<section> constant expression` (its reader's `what`), so the corpus compares the section without that suffix and C reports the payload's name; the corpus compares sections only at step 6; the test compiler compiles for the host for a case loaded with the other architecture's target; a file with two changes (a compiler string that differs and a broken payload) is refused by C at step 6 and by Python at step 5, which is outside the classes (the designed exception E1 covers C's acceptance of a file only), and no single-change file is one. Where the C reader had to copy a Python wart to agree (LESSONS 168): `_frozen` returns none for the whole file when any section name is unreadable; a section name that is not valid UTF-8 is refused at step 3 (Python decodes with `replace`, so its canonical `.shstrtab` never equals the file's). Not done: guard files (step 4), executable memory (step 2), the aarch64 shim run (the shim needs an aarch64 Python: the aarch64 reader was compared under `qemu-aarch64` on the dumps and verdicts of 4 098 files, not in the repository), libFuzzer (not installed here), MSVC/Apple Clang builds (CI).

* 2026-11-27: step 1 review fixes: `ABOVE[none]` lacked `eq` (valid modules such as an `eqref` global initialised from a `(ref null none)` global were refused; `cases.py` now has 160 subtyping modules, every abstract heap type and a concrete type against each supertype in a global, a table initial value and an element item, which fail with the old constant); the running convention is Win64's record on Windows x64 and the first one elsewhere (as `JitX86_64Target.convention`); the `fat` class compares the step-6 section too; the corpus asserts that its source loads; `test_accepted_modules` needs the spec cache (a failure under `WABOROS_JIT_REQUIRE=1`); the `arm64` CI step runs after the spec fetch; `waboros_run` keeps the larger status and checks read and print errors; sums of counts are checked (`add32`).
* 2026-11-27: step 2 done (Linux x86-64, explicit): `native/loader/entry.c` (the SysV `entry` and `sp_stub` bytes of
  `entry.py`, one executable copy per process; `tests/cloader/test_entry_bytes.py`), `os_posix.c` (W^X memory,
  reservations, locks, the thread id, the stack bounds as `_stack_bounds`), `instance.c` (stores with the one-thread
  claim under the engine lock, the value stack, instantiation of modules without imports in `JitInstance`'s order,
  calls as `Instance.call`, `dispatch` checking the word and failing every libcall with 13 until step 3),
  `internal.h`; `read.c` keeps the file's bytes and the reader's arrays in the module, maps each compiler string's
  trampoline copy executable at adoption, and compares and adopts under the engine lock. C API additions:
  `waboros_store_free` and `waboros_extern`'s layout (`{kind, index, inst}`). Moved into step 2: the native stack
  limit (`sp_stub`, `native_budget`; without it deep recursion would crash: no fault handler in explicit mode) and
  `waboros_store_interrupt` (the store lock's user; the interrupt runtime tests stay in step 3). The engines
  `cloader-jit-x86_64` and `cloader-jit-sljit-x86_64` (`tests/cloader/engine.py`); `tests/cloader/step2.txt` (195
  files) passes on both with `step2-xfail.txt` (451 commands, every one step-3 work: libcalls, host references, and
  the commands after them that read what they did not write; all pass on `WABOROS_JIT_ARTIFACT=1 --engine
  jit-x86_64`). Off Linux x86-64 the runtime files build (POSIX) but have no `entry` (steps 6-8); Windows builds the
  reader only (step 8).
* 2026-11-27: step 2 review fixes and notes. "Calls, traps, exceptions" and "Host calls (D75)" step 5 follow the
  oracle: statuses 11 and 15 are not in `TrapCode`, so an entry's 11 or 15 is `WABOROS_E_INTERNAL` ("JIT code
  returned status N", as `Instance._error`) and a host's 11 or 15 becomes 13 (the text had listed both as traps).
  Deferred to step 3: element segments' items are evaluated only for the active segments, when they are written
  (Instantiation step 6 evaluates every segment's items first; `table.init` needs the passive ones). The fixes: a
  failed instantiation leaves the store's instance array under the store lock; the context's word numbers are
  summed in 64 bits and a context past 2^28 words is `WABOROS_E_RESOURCE`, as is an i64 reservation that would
  wrap; `tests.spec.run` registers the `cloader-*` engines so that a stale loader library fails only those
  (`tests/cloader/test_lazy_engines.py`); `test_step2_files.py` accepts a follow-on failure only with no
  `module` command between it and its file's step-3 failure. Budget: step 2 is over its estimate, C about 1 200
  lines against 900 (the reader keeping the module and the store), Python about 560 against 300 (the engine, the
  shim, and five test files).
* 2026-11-27: step 2, CI fix: ctest `loader_entry` checks the stack bounds after `sp_stub` only on Linux
  (`os_stack_bounds` returns none elsewhere until steps 7-8); macOS x86-64 failed on it. cibuildwheel's
  `test-sources` carry `native/loader/entry.c` for `test_entry_bytes.py` (Android failed without it).
  `test_store.py` skips off x86-64 instead of failing under `WABOROS_JIT_REQUIRE=1` (the `arm64` job).
* 2026-12-02: step 3's plan approved by the maintainer, with amendments A1-A13 (docs only, before any code):
  A1 `spectest` is the runner's `spectest.wasm` instantiated through the C loader ("The harness"); A2
  `waboros_memory_new`, `_table_new`, `_global_new`, `_global_set`, `_table_get` and `_table_set` deferred to the
  first step whose tests need them ("C API"); A3 `waboros_functype` (type bytes, nullable abstract references only)
  must equal the import's type, else `WABOROS_E_LINK`, a deliberate difference from Python's `link.py`, which checks
  no host function's type (Wasmtime does; D76); A4 an extern with `inst` NULL is host-made; A5 exported imports:
  the exporter's declared type, the origin's object; A6 step 3's list `step3.txt` (240 files), heap-module commands
  and their follow-ons xfail naming "S0017 step 5" (temporary, removed by step 5; the oracle has none), `spec_diff`
  empty on the 235 files without an xfail entry ("Acceptance commands", item 3); A7 the walk check on the Python
  side only before step 5; A8 the text of a 13 with nested calls ("Host calls"); A9 D71's distinctness test moves
  to step 6 and `test_exit_record_names_the_caller_and_survives_nested_entries` to step 5 ("Runtime tests"); A10
  `waboros_extern_word` returns 0 without room, `waboros_extern_host` NULL for no live word; A11 a failed host
  reference result is 13 with `to_raw`'s reason; A12 the resource messages copied from Python (not a contract); A13
  the shim's D34 hazard a documented deviation ("The harness"). Step 3 is split into 3a (linking, libcalls,
  references; the spec suite) and 3b (host functions, the runtime tests, ctest `loader_link` under ASan/UBSan),
  each followed by an independent reviewer ("Plan of steps").
* 2026-12-02: step 3a done (Linux x86-64, explicit): linking in C as `link.py` (`instance.c` `link`: kind, store, the
  exporter's declared type against the import's with `waboros_heap_sub`, now shared with the reader, address type,
  the origin's size and declared maximum), memories and tables shared with their users' context words, imported
  globals, tags and function records (an import's record is its origin's, D32), exported imports resolved to their
  origin (A5), the six libcalls behind `dispatch` (memory.grow with the i64 move, table.grow, table.init, elem.drop,
  memory.init, data.drop), every element segment's items at instantiation, host words (`waboros_extern_word`,
  `waboros_extern_host`) and `waboros_call`'s reference checks (`WABOROS_E_TYPE`; `func_subtype` over the engine's
  supertype ids); the reader keeps the import kinds and the tags' types. The shim resolves imports by name
  (`spectest` is its module, A1) and maps `ExternRef`/`HostRef` to host words. `tests/cloader/step3.py`,
  `step3.txt` (240 files) and `step3-xfail.txt` (66 commands: 15 "the GC heap: S0017 step 5", 51 following them, in
  `bulk-memory/table_init`, `memory64/table_init64`, `instance`, `ref_null`, `type-rec`) replace step 2's;
  `test_step3_files.py` checks them. Both engines: pass 63 269, fail 0, xfail 66, skip 1 230 (the oracle through
  files: 63 335 passed); `spec_diff` both ways, both compilers, on the 235 files without an xfail entry: 0. ctest 9/9;
  the ASan/UBSan build with GCC (this container's clang has no sanitizer runtime, LESSONS 171): ctest 5/5 and the
  whole step-3 list through the instrumented library in the shim, the same numbers, no report. Size: C +554/-124
  lines (budget about 750), Python +80/-38 (about 180).
* 2026-12-02: step 3a review fixes: a declared maximum of 2^64 - 1 is a maximum (`Lim.has_max`; the reader had kept
  "none" as ~0, so a table64 import with that maximum linked against an exporter without one, which `link.py`
  refuses); `waboros_extern_word`, `waboros_extern_host` and `waboros_call`'s reference checks claim the store
  first (another thread gets 0, NULL or `WABOROS_E_THREAD`); a grow rewrites every user's context words before it
  unmaps the old reservation or frees the old elements (`_move`'s order; step 4's handler relies on it); the
  resource messages print Python's numbers without wrap; `dispatch`'s branch for an import of another instance is
  removed (its word is reached only through the module's host thunk, which no record names for such an import,
  D32); `test_step3_files.py` accepts a follow-on on an instantiating or registering command only with an
  unknown-import, no-current-module or missing-module reason. New: `tests/cloader/test_link.py` (C against Python:
  the 2^64 - 1 maximum, an i64 memory moving with its data and its importer, a table grown through two instances)
  and the other-thread cases in `test_store.py`.
* 2026-12-02: sanitizers per toolchain (maintainer): the loader builds and runs with gcc, Clang, MSVC and musl;
  GCC `address,undefined` locally and in CI, Clang `address,undefined,function` in a CI step (3b), MSVC
  `/fsanitize=address` with step 8, musl plain tests (item 8, rows 3b and 8).
* 2026-12-03: step 9 adds a fully static musl build of `waboros_run` (maintainer): the loader itself is a static
  library everywhere, libc is dynamic except in this build; on glibc a fully static build is not a default.
* 2026-12-03: step 3b done (Linux x86-64, explicit): `waboros_host_func` with `waboros_functype` checked exactly at
  linking (A3), `dispatch` for host imports through the importer's type ("Host calls" steps 1-5 and 8: the nested
  frame above the slots, the text cleared before the call and handed out once (A8), reference results checked
  (A11), i32/f32 results masked, statuses outside 0, 1-10, 12, 13, 16-18 made 13), host imports' records naming the
  module's thunk, the direct call of a host extern or an exported host import, `waboros_host_message`,
  `waboros_memory_grow`, `waboros_table_grow` (its initial value checked) and `waboros_memory_data` under the
  one-thread rule; the shim's host callbacks (A13). `tests/cloader/test_runtime.py` (29 tests after the review fixes: the non-GC rows of
  "Runtime tests" as WAT, plus a direct and a re-exported host import) and ctest `loader_link`
  (`native/tests/loader/test_link.c`, the committed host-import file, every case of row 3b). Numbers: ctest 10/10;
  the GCC `address,undefined` build: `ctest -R loader_` 6/6, the step-3 list through it in the shim (pass 63 269,
  fail 0, xfail 66, no report) and `test_runtime.py`, `test_store.py`, `test_link.py` through it (39 passed); both
  engines on `step3.txt`: pass 63 269, fail 0, xfail 66; `pytest -n 4`: 1 588 passed, 121 skipped. A CI step in job
  `sljit` installs `libclang-rt-<v>-dev` and runs `ctest -R loader_` with Clang `address,undefined,function` (not run
  here: no Clang sanitizer runtime, LESSONS 171). Size, with the review fixes: C +403/-26 with the 150-line ctest (estimate about 300), Python +578/-2 (about
  370; `test_runtime.py` 486 of it).
* 2026-12-03: step 3b review fixes: a direct host call (a host extern or an exported host import) that returns 12
  no longer clears the interrupt words (only an outermost JIT entry consumes them; `test_runtime.py` has the
  case); `waboros_host_message` ignores another thread; linking reads an import's function type only for a
  function import; the unreachable exported-import branch of `call_func` is removed; the shim's callback cannot
  leak an exception, checks the result count, and `instantiate` re-raises a host start function's exception.
  Added tests: A8's nested default text (`loader_link`), A11's funcref and externref results, A3 for reference
  types, f32 masking and a v128 host type, `waboros_table_grow`'s initial value, a host start function, the direct
  call's reference check. A5 and A12 record the direct call's checks and the generic A11 text, and "Host calls"
  says to set the text last.
* 2026-12-05: step 4's plan approved by the maintainer, with amendments B1-B9 (docs only, before any code): B1
  `WABOROS_E_GUARD` (17, appended) for a call into a guard store whose chain is broken, with Python's `LOST` text
  and the reason ("C API", "Calls, traps, exceptions"), and `waboros_guard_nonchaining`'s results; B2 installation
  once per process at the first guard file's step 5, the previous action read first, no alternate stack; B3 the
  registry: a guard module's code area from its mapping, the i32 memories of a guard instance, never an i64 memory,
  the GC heap's reservation from step 5 (a line in step 5's row); B4 the check after a host call covers every
  `dispatch` call, libcalls included; B5 the residual C cannot see (faulthandler enabled after ours below a foreign
  handler; RISKS R6); B6 item 4 in full defined ("The harness"); B7 the second C copy is the static library plus
  the shared one opened with `RTLD_LOCAL`, and the chaining ctest runs hand-assembled guard code; B8 where the
  handler code exists per step ("Rows"); B9 the engines follow `WABOROS_JIT_BOUNDS`. The answers: Q1 a new
  `WABOROS_E_GUARD` = 17; Q2 hand-assembled guard code, no committed binary fixture; Q3 step 4 split into 4a (the
  handler in C, the ctests) and 4b (guard mode end to end), each followed by an independent reviewer; Q4 the corpus
  in full in guard mode, the spec modules and CoreMark's flips included, and a step-5 refusal compared by its field;
  Q5 item 3's CI step also runs the default `auto`, with two handlers in the process. Base numbers before step 4
  (2026-12-05): both engines with `WABOROS_JIT_BOUNDS=guard` on `step3.txt` pass 63 269, fail 0, xfail 66, skip
  1 230, because the engine compiled explicit whatever the mode; the oracle through files in guard mode passes
  63 335 on both compilers; the committed x86-64 guard files "agreed" only by the step (Python refuses them on
  `compiler`, C on `BOUNDS_GUARD`), which Q4's field comparison closes.
* 2026-12-05: step 4a done (Linux glibc x86-64): the guard handler in C (`os_posix.c`, under `WABOROS_GUARD &&
  __linux__ && __x86_64__ && __GLIBC__`; stubs that refuse elsewhere): the registry of guard.py (two tables, `hi`
  written last and zeroed first in every copy, old tables kept), installation at the first guard file's step 5, the
  handler (`si_code`, `REG_RIP` at a fault point by binary search over the file's `.waboros.traps` in place,
  `si_addr` in a reservation; else the chain of S0006), `broken` with `waboros_guard_nonchaining` (`dladdr`),
  `WABOROS_E_GUARD`; the hooks: step 5 installs and checks (its messages name the field as `artifact._no`), a guard
  module's code area registered at its mapping and removed before the unmap, each i32 memory of a guard instance
  registered once and removed before its unmap, the chain checked at every entry and after every `dispatch` call.
  ctest `loader_guard` (`native/tests/loader/test_guard.c`, 17 cases in forked children, two copies through the
  dlopen'd shared library) and `loader_link_guard`, both with `ASAN_OPTIONS=handle_segv=0` (without it ASan is the
  previous handler and reports the foreign faults itself). Numbers: ctest 12/12 after a fresh build; GCC
  `address,undefined`: `ctest -R loader_` 8/8; Clang: 8/8; `-DWABOROS_GUARD=OFF`: 10/10, guard files refused at
  step 5; both engines on `step3.txt` (explicit, the engines unchanged): pass 63 269, fail 0, xfail 66; with the
  engines' explicit compile bypassed by a scratch hook (4b's work), guard and `auto` also pass 63 269, fail 0.
  Mutants of the handler (no reservation check, any PC of an area taken, no `raise` after a restored `SIG_DFL`, a
  grown table without the live entries) each fail the ctest; calling a previous `SA_SIGINFO` handler as a plain one
  is not caught (on x86-64 the arguments stay in their registers). Size: C sources +309 lines (estimate about
  270), CMake +29, ctest 195 (about 230).
* 2026-12-05: step 4a review fixes (no correctness bug found): the chain applies the previous action's
  `SA_RESETHAND` (`SIG_DFL` first; a returning handler made a foreign fault loop forever), `sa_mask` and
  `SA_NODEFER`; the registry's head and `hi` are published with release stores and read with acquire loads
  (`__atomic` builtins; the -O2 x86-64 code has no fence and the same instructions), and the handler skips an
  entry whose `lo` is 0 and goes on scanning after a failed search (a freed `lo` paired with a reused slot's `hi`
  could turn a real trap on another thread into a crash); the `WABOROS_E_GUARD` check runs after the store records
  its owner (`entered`), as `Instance.call`; `waboros_guard_nonchaining(addr, reason)` takes the text `broken`
  reports (A12; the shim passes Python's), and the `LOST` message keeps its closing parenthesis; ctest
  `loader_link_guard` and `loader_guard` are registered only where glibc is (`check_symbol_exists(__GLIBC__)`);
  `loader_guard` gains a returning `SA_RESETHAND` handler before ours (must end with SIGSEGV; each child has a
  20 s alarm) and `si_code` deciding (the handler called with a crafted siginfo), 19 cases; the mutants "no
  `SA_RESETHAND` reset" (SIGALRM, not SIGSEGV) and "`si_code` ignored" fail it. The Python runtime's emitted
  handler has the same `SA_RESETHAND` gap and the same read shape (and a 32-bit compare of the offset): recorded in
  S0006 and RISKS R6, to be fixed as its own step. LESSONS 173 (ASan as the previous SIGSEGV handler).
* 2026-12-05: step 4b done (Linux glibc x86-64): the engines compile in the mode `WABOROS_JIT_BOUNDS` gives (B9);
  the shim declares the interpreter's image non-chaining with Python's reason; the corpus runs every family in
  both modes, compares a step-5 refusal by its field, and skips guard files only where the C loader has no handler
  (`shim.guard_handler()`, asked of the loader); `compile_thin`'s cache key includes the mode;
  `tests/cloader/test_guard.py` (the two handlers in one process in both orders with nested calls, faulthandler
  after the C install, `SIG_DFL` in a host function, foreign faults); CI job `sljit` runs item 3's step-4 part
  after the spec fetch. Numbers: both engines on `step3.txt` in guard, explicit and `auto`: pass 63 269, fail 0,
  xfail 66, skip 1 230 each (`WABOROS_JIT_WALK_CHECK=1`); in guard mode on the 235 files without an xfail entry the
  oracle through files and the C loader both pass 61 571, and `spec_diff` is empty both ways for `jit-x86_64` and
  `jit-sljit-x86_64`; the guard runs through the GCC `address,undefined` library (`handle_segv=0`) pass the same
  with no report. The corpus: 14 tests in 48.7 s (7 in 23.9 s before); guard mode adds whole files 173 {agree 111,
  E1 3, fat 57, E1-fat 2}, modules 2 689 agree, truncations 31 392 agree, flips CoreMark {agree 2 739, fat 240, E2
  15, E1 2, E2-fat 4}, GC {agree 2 309, fat 630, E2 43, E2-fat 14, E1 4}, small {agree 2 305, fat 623, E2 46,
  E2-fat 18, E1 6, E1-fat 2}; the explicit run's committed family, its guard files no longer skipped, is 16
  {agree 4, fat 4, E1 4, E1-fat 4}. Review fixes: on the row that should have the handler (Linux glibc x86-64) a
  loader without it fails the guard tests under `WABOROS_JIT_REQUIRE=1` instead of skipping them; where there is no
  handler the corpus skips only what that row cannot compare (Python accepts, refuses at step 6, or stops at
  `compiler` where C stops at `flags BOUNDS_GUARD`); the shim checks `waboros_guard_nonchaining`'s result and finds
  the image by `Py_IncRef` or `PyPy_IncRef`. Size: Python +277/-66 with the review fixes (budget about 250).
* 2026-12-06: Windows (step 8) comes before macOS (step 7) (maintainer); the numbers are kept.
* 2026-12-06: step 5's plan approved by the maintainer, with amendments C1-C11 (docs only, before any code): C1
  `waboros_debug_get` (tests only, in `internal.h`, exported from the shared library); C2 the return values of
  `waboros_exception_payload`, `waboros_rooted` and `waboros_ref_kind`, an i31 as an externref a `REF_I31` handle;
  C3 path 1 is the engine having a compiler, the collector compiled once per engine through the seam; C4 path 2
  checked at `waboros_engine_set_collector` (`module_sha256`, exports, import), a bad embedded file fails
  `waboros_engine_new`; C5 `WABOROS_E_NO_GC_BUILD` after steps 1-6; C6 the handle and payload calls in every
  build; C7 host function types stay A3's; C8 the runtime-test adaptations; C9 the switches read at engine
  creation; C10 step 5's list `step5.txt` (every claimed file, 260), no expected-failures file, `spec_diff` on
  the whole list; C11 `WABOROS_CLOADER_COLLECTOR` and `tests/cloader/collector.py`. Answers: the introspection
  in `internal.h`; 5a's heap that only grows accepted as an intermediate state; `step3.py`, `step3.txt`,
  `step3-xfail.txt` and `test_step3_files.py` deleted (in the history), the commands moved to `step5.txt`;
  `collector.py` as the collector-file writer. Step 5 is split into 5a, 5b and 5c, each followed by an
  independent reviewer. Base numbers (2026-12-06): the oracle through files on the 260 files passes 64 229 and
  skips 1 233 in both modes on both compilers (`gc/` and `exceptions/`: 905, also with stress and poison); the C
  loader on them passes 63 384 and fails 845 (the 779 of the 20 heap files of `gc/` and `exceptions/` and the 66
  step-3 xfails).
* 2026-12-06: step 5a done (Linux glibc x86-64): `native/loader/gc.c` (the heap, a hidden i32 memory with the
  header page, type area, tid map and objects committed apart; type-info, exception and function-type records
  by canonical key; growth by `heap.room`'s numbers, without collection until 5b; the seven services behind
  `dispatch`, operands re-read after the allocation; the allocating constant expressions; status 14 read at once
  into `tag`, `npayload` and `waboros_exception_payload`; the handle table, one handle per object, released slots
  reused lowest first), `collector_wasm.c` (path 1: the collector compiled once per engine through the seam,
  instantiated per store outside the instance array, its `is_subtype` the `IS_SUBTYPE` record, its stack limit set
  with the others), the structs `gc.c` shares moved to `internal.h`, the reader keeping the subtype bit, RTTs,
  thrown tags, the stack-map payload and each segment's type; the context's GC words; the heap's reservation in
  the guard registry for a guard instance (B3); `waboros_rooted`, `_ref_kind`, `_ref_release`,
  `waboros_exception_payload`; references at the API as handles (results, globals, a host import's arguments)
  and handles checked and turned into words (`waboros_call`, a host's results, `waboros_table_grow`); a heap
  module refused with `WABOROS_E_NO_COLLECTOR` by an engine with neither a compiler nor a collector.
  `tests/cloader/step5.py`, `step5.txt` (260 files) and `test_step5_files.py` replace step 3's files;
  `test_gc_refs.py` (handles, a payload, the refusal) and `test_collector_bytes.py`; the engines show a handle
  as an `OpaqueRef` of its kind and release it. Numbers: both engines in guard, explicit and `auto` on
  `step5.txt` pass 64 229, fail 0, skip 1 233 (no xfail; 63 384 and 845 failures before); `spec_diff` against
  the oracle through files on the whole list, guard and explicit, both compilers, both ways: 0 commands; the
  guard runs through the GCC `address,undefined` library pass the same with no report; ctest 12/12, the GCC
  sanitizer build `ctest -R loader_` 8/8; `pytest -n 4` 1 606 passed, 122 skipped. Size: C +1 129/−160 (gc.c
  685, `collector_wasm.c` 105 of data, about 75 lines moved from `instance.c` to `internal.h`), Python +208/−193
  with the deleted step-3 files. LESSONS 174.
* 2026-12-06: step 5a review fixes (no correctness bug found): the handle map is an open-addressing map from word
  to handle with backward-shift deletion and a min-heap of free slots (lowest first), rebuilt from the handle
  table by `handles_rehash` (5b calls it after a collection); a crossing that makes a handle no longer costs a
  scan of the table (10 000 calls returning a new struct: 0.11 s with 0 live handles rising to 0.84 s at 50 000
  before, 0.020-0.027 s flat after); the records are found by an open-addressing map on (exn, canonical key)
  instead of a scan; `new_array` writes its record before allocating (kept, and commented: nothing that may
  collect comes between); a constant expression that fails after its allocation leaves a headerless object, as
  Python (commented; 5b's row: checks start from the roots); `gc_uncaught` clears the kept payload first; a
  type record that cannot be written in a reference check is `WABOROS_E_RESOURCE` (a host result: 13), not
  `WABOROS_E_TYPE`; `Tab.refs` is written in 5a, read by 5b's roots; `WABOROS_E_NO_COLLECTOR` moved from row 5c
  to 5a; host-made tags must join the tag lookup of "Calls, traps, exceptions". `test_gc_refs.py` gains 3 000
  handles of arrays of random lengths released out of order (words in an arithmetic progression never collide
  under the multiplicative hash, so they would test no cluster); the mutants "never shift back" and "always
  shift back" fail it.
* 2026-12-07: step 5b done (Linux glibc x86-64): `gc.c` gains the walk (`walk.walk`: sites by binary search
  of the module's stack maps, the runtime entry's return point and saved block from `entry.c`, the restore
  point of each compiler-string copy the store's instances use, every read inside the stack's bounds) and the
  walk check at every host call and libcall (`dispatch`, `WABOROS_JIT_WALK_CHECK=1`; the nested entries'
  frames kept as `walk_vsp`); roots taken in place in Python's order, globals and tables deduplicated by
  address (an index sorted by address, the first kept); the collection (`collect.collect`: the
  preconditions, the collector's context, the store lost from `begin` to the write-back, ROOTS in batches
  of 7 680 copied back, the handle map rebuilt with 5a's `handles_rehash`, host values freed unless the
  report overflowed and their numbers reused lowest first, the poison); `heap.room`'s collecting rule with
  `WABOROS_JIT_GC_STRESS` and `_POISON`; the switches read at engine creation (C9); `dispatch` step 7 and
  `WABOROS_E_LOST` from `waboros_call`, `waboros_instantiate`, `waboros_global_get` and
  `waboros_table_grow`; `waboros_debug_get` (C1). The reader keeps each stack map's offset. Tests:
  `test_runtime.py`'s GC rows and the exit-record test (A9), 16 cases adapted as C8 with the Python tests'
  WAT. Numbers: both engines on `step5.txt` with the walk check in guard, explicit and `auto`: pass 64 229,
  fail 0, skip 1 233; `gc/` and `exceptions/` under stress and poison, guard and explicit, both engines:
  pass 905, fail 0, skip 3; `spec_diff` on the whole list, guard and explicit, both compilers, both ways:
  0; the GCC `address,undefined` library on both list runs and both switch runs in guard mode and on the
  runtime tests: the same numbers, no report; `ctest -R loader_` under it 8/8; ctest 12/12; `pytest tests/cloader` 96
  passed, 1 skipped, and `pytest -n 4` 1 635 passed, 122 skipped, after the review fixes below (84 and 1 623 before
  the follow-ups). Mutants (each removed): global, table, frame and handle roots, the handle-map rebuild, the host
  values' release, `dispatch` step 7 and the deduplication each fail a runtime test or the switch run;
  passive segments fail the switch run only; the pending word (D7's defence, as in Python) and the
  dead-slot nulling (D65; Python's t16/t24 are not in "Runtime tests") survive. Size: C +577/−53, Python
  +316/−8.
* 2026-12-07: step 5b follow-ups (orchestrator): Python's t16 and t24/t25 join "Runtime tests" (D65's
  nulling has a C test now: the "dead slots not nulled" mutant fails `test_t16…[collection]`); the walk
  check's first error text recorded under A12 (not a contract); host values get the handles' shape: a
  pointer -> number map (open addressing, backward-shift deletion) and the free numbers in a min-heap,
  shared with the handles (`waboros_minheap_push`/`_pop` in `instance.c`), so a collection's frees and the
  next `waboros_extern_word` cost no scan (10 000 new host values, each kept in a table by a call: 0.027 s
  rising to 0.031 s from 0 to 60 000 live, against 0.091 s to 0.555 s with the scan of HEAD); a test frees a
  third of 3 000 host values with random keys in one collection and checks the survivors' words and the
  lowest reused (the mutants "never shift back" and "always shift back" fail it). Size of the follow-ups:
  C +83/−31, Python +70 (step 5b in all: C +660/−84, Python +386/−8).
* 2026-12-07: step 5b review fixes: **a crash** of the interpreter: the roots ran over every global and table of
  every instance, but an instantiation that failed in a global's or a table's initial value (B6) leaves the later
  ones unmade (NULL); the gathering now takes only what exists, as Python iterates what it created (a reviewer's
  script ended with SIGSEGV, ASan at the null table; the other walks over a partial instance read its context or
  check for NULL already). New runtime tests: `test_a_failed_initial_value_leaves_a_usable_store` (a trap in a
  global's and in a table's initial value, then collections), `test_a_frame_of_another_instance_and_a_host_thunk_frame`
  (a record call, a tail call's restore frame and a host thunk, the walk check on and off; LESSONS 116: no C test
  walked a restore frame); `waboros_table_grow` on a lost store; the tables test asserts the first batch full
  (`waboros_debug` gains `roots_last`; `committed` documented as the low region only, as Python's). The mutants
  "no restore branch in the walk" and "the old root loop" fail them. The store's flag is `gc_lost` (the guard
  helper is `lost()`). Numbers after the fixes: the reviewer's script survives in both cases; command 3 in guard
  mode, both engines, pass 905; command 2 in guard mode on `cloader-jit-x86_64` pass 64 229; `pytest
  tests/cloader` 96 passed, 1 skipped; `pytest -n 4` 1 635 passed, 122 skipped; ctest 12/12; the GCC sanitizer
  build's `ctest -R loader_` 8/8 and the runtime tests through it 61 passed, no report. Step 5b in all: C
  +670/−85, Python +452/−8.
* 2026-12-08: step 5c done, and with it step 5 (Linux glibc x86-64): `waboros_engine_set_collector` (path 2 at
  run time) loads the file and checks it as C4 (`module_sha256` and the import read from the inventory dump, the
  four exports' types from the module), then keeps it in the engine; `-DWABOROS_COLLECTOR_WBO=<file>` has CMake
  write `collector_wbo.c` in the build directory (`file(READ … HEX)`, rewritten only when it changes, the file a
  configure dependency), which `waboros_engine_new` installs, failing with `WABOROS_E_INTERNAL` ("the embedded GC
  collector: …") when it does not pass; `-DWABOROS_WITH_GC=OFF` builds neither `gc.c` nor `collector_wasm.c`, a
  `heap` 1 file gets `WABOROS_E_NO_GC_BUILD` after steps 1-6 (never compiled when fat, C5), and `instance.c`'s
  stubs answer "none" (C6; the walk check checks nothing there); CMake refuses `WABOROS_COLLECTOR_WBO` without GC.
  `tests/cloader/collector.py` writes the collector file; `WABOROS_CLOADER_COLLECTOR=<file>|embedded` (C11);
  `test_gc_builds.py` (item 6, the other builds in a child); ctest `loader_check_no_gc` (the committed small files)
  in the no-GC build, where `loader_check_committed` takes the host files only; CI: `cloader` builds and tests
  the no-GC build on Linux x86-64, `sljit` builds both other builds and runs the switch runs with both collector
  sources. Numbers: the no-GC build's ctest 10/10 (the four small files refused, "built without GC"); the
  embedded build's ctest 9/9; `gc/` and `exceptions/` under stress, poison and the walk check, guard and explicit,
  both engines, with the collector file at run time and embedded: pass 905, fail 0, skip 3 each (8 runs); a
  build embedding another module's file: `waboros_run` exits 2 (the engine refused); the default build: ctest
  12/12, the GCC sanitizer build's `ctest -R loader_` 8/8, command 2 in guard mode on both engines pass 64 229,
  fail 0, skip 1 233; `pytest tests/cloader` 99 passed, 1 skipped; `pytest -n 4` 1 638 passed, 122 skipped.
  Size: C +154/−7, CMake +36/−3, Python +154/−2, CI +23.
* 2026-12-08: step 5c review fixes. B1: in the build without GC a fat `heap` 1 file whose own code fails steps
  2-6 is compiled (D18) and its output was refused as `WABOROS_E_INTERNAL` ("the compiler's output is refused:
  built without GC"); the second pass now returns `WABOROS_E_NO_GC_BUILD` unchanged, and C5's text says so
  (for the maintainer). B2, an interpreter crash: a supplied file of the collector's shape claiming its
  `module_sha256` but with the heap or a subtype site made `collector()` recurse; `waboros_engine_set_collector`
  now refuses a module with `heap` or `subtype` 1 (after the `module_sha256` check). R1, a use-after-free: the
  engine's collector is never replaced once a store has taken it (`collector_used`, set where the module is read
  under the engine lock): `WABOROS_E_ARG`, documented in `waboros.h`. R2: `tests/cloader/collector.py` writes an
  explicit-mode collector by default (`--bounds guard` for the other; a guard one installs the handler when it is
  loaded, so an embedded one would make `waboros_engine_new` fail where guard mode is unavailable), so CI embeds
  and supplies the explicit one; `waboros_run` prints the engine's error. R4: `test_gc_builds.py` refuses a wrong
  export type, a non-function export, no import, a non-memory import, an i64 heap, two imports, the heap and a
  subtype site; the collector in use; the aarch64 small files in the no-GC build (thin: step 5; fat:
  `E_NO_GC_BUILD`); and a second, tiny build (`waboros_run` only, about 1 s) embedding another module's file:
  no engine, exit 2 with the message. Nits: an empty `WABOROS_COLLECTOR_WBO` file stops CMake; ctest
  `loader_check_no_gc` fails on any refusal with a step; the embedded failure clears `check` and `section`.
  Numbers: ctest 12/12 (default), 10/10 (no GC), 9/9 (embedded); `test_gc_builds.py` 13 passed; the reviewer's
  t1 (no-GC build: x86-64 small files and fat aarch64 ones `E_NO_GC_BUILD`, thin aarch64 refused at step 5), t2
  (every wrong shape refused with its reason; a well-shaped module claiming the hash is accepted, which only the
  hash could tell) and t3 (refused, no crash); command 3 with the explicit collector file at run time and
  embedded, guard and explicit, both engines: 905 passed each (8 runs); `pytest -n 4` 1 648 passed, 122 skipped;
  ruff, pyright and `check_docs` clean.
* 2026-12-08: step 6's plan approved by the maintainer, with amendments A1-A12 (docs only, before
  any code). A1: `waboros_run`'s run mode (argument and result format, exit codes 0/1/2,
  `--expect-trap N`; `--guard` requires a `BOUNDS_GUARD` file that is accepted, else exit 2). A2:
  `traps.wat`, with the Python loader's codes as the oracle. A3: `make_files.py`'s command and file
  names (`core.<target>-<bounds>.wbo`; "the committed files' module" is `v1-small` from today's
  compiler). A4: `cloader-mixed-<arch>` alternates once (no flipped run). A5: D71's test, with
  `waboros_debug.host_bridge`. A6: the `ms_abi` test is the test build `waboros_loader_win64` with
  ctest `loader_link_win64` (option A), not a patch of the context words. A7: `WABOROS_FUZZ` and
  `fuzzer-no-link`; fuzzing on both architectures. A8: the handler's code on Linux glibc aarch64
  from step 6a, with `WABOROS_GUARD` OFF by default there until a separate commit records CI
  `arm64`'s item-3 guard run (D47 rule 3). A9: item 8 on both architectures, aarch64 natively only
  (ASan does not start under qemu-user). A10: the flush is resolved at link time, checked by
  `readelf --dyn-syms`, and the code-written-twice ctest runs on every aarch64 Linux row. A11: a fence
  after a registry removal. A12: `step5.txt` serves both architectures. The Rows table's CI cell for
  Linux glibc aarch64 now names `arm64` and `arm64-bti` (QEMU `-cpu max`), not `jit`.
  Step 6 is split into 6a (aarch64 execution, BTI, the flush, the handler), 6b (`waboros_run`,
  the files, CoreMark, mixed stores, D71) and 6c (the Win64 test build, sanitizers, fuzzing), each
  followed by a reviewer. **Over its estimate**: step 6 was C ~200, Python ~150, CI ~120, and is now
  C ~430, Python ~350, CMake ~45, CI ~165. The main cause is `waboros_run`'s run mode ("The
  harness"), which no earlier step had in its budget. Base numbers before step 6 (2026-12-08):
  * CI `cloader (ubuntu-24.04-arm)` ctest 9/9, with no execution test on aarch64
    (`waboros_runtime_get` returns none there);
  * CI `arm64`: `pytest tests/cloader` 14 passed, 96 skipped (no aarch64 engines); the Python
    loader on aarch64 passes 64 229 and skips 1 233 in every mode, through files included;
    CoreMark `jit-aarch64` from wasm: guard about 19 500 it/s, explicit about 17 300;
  * here, a cross build of `native/` for aarch64 under QEMU 8.2.2 `-cpu max`: ctest 10/10, BTI
    enforced (`bti_control`).
* 2026-12-08: step 6a done (Linux aarch64 execution).
  * **C:**
    * `entry.c` carries `aarch64.runtime()`'s `entry` and `sp_stub` (Linux only; macOS arm64 needs
      `MAP_JIT`, step 7), tied by `test_entry_bytes.py`.
    * `os_posix.c`: `os_exec_seal` flips to read-execute with `PROT_BTI` where `AT_HWCAP2` has BTI,
      then calls `__builtin___clear_cache`. `os_exec_map` uses it for every code mapping.
    * The handler is built on Linux glibc aarch64 (the PC is `uc_mcontext.pc`). A removal ends with
      a full fence (A11).
    * `WABOROS_GUARD` defaults to OFF on aarch64 (A8).
  * **ctests on aarch64:**
    * `loader_entry`: AAPCS64 hand code with `bti jc`; `sp_stub`'s sp 16-aligned; a pad-less C
      entry dies of SIGILL where the CPU has BTI. Mutant checked: without `PROT_BTI` the test fails
      ("returned").
    * Also in `loader_entry`: code is run, rewritten at the same address through `os_exec_seal`,
      and the second version must run. This catches a missing flush only on hardware whose
      `CTR_EL0` lacks DIC/IDC. Mutant checked: with `__builtin___clear_cache` removed (the
      `__aarch64_sync_cache_range` symbol gone from the library), the test still passes under QEMU
      8.2.2, which keeps its translations coherent with writes. Only CI `arm64` can show a missing
      flush, and only on such a CPU.
    * `loader_link`, `loader_guard` (19 cases, two copies) and `loader_link_guard` on the committed
      aarch64 host files.
  * **Python:** `shim.ARCH` and `shim.HOST`; the aarch64 engines; `tests/cloader/` on the host's
    target; `step5.txt` for both architectures (A12). `test_a_build_without_gc` now expects a thin
    guard file to be refused at step 5 where the build has no handler (LESSONS 176).
  * **CI:**
    * `arm64`: built with `-DWABOROS_GUARD=ON`, the no-GC and embedded-collector builds, `pytest
      tests/cloader` under `WABOROS_JIT_REQUIRE=1`, item 3 in three modes with the switches and
      `spec_diff`.
    * `arm64-bti`: `ctest -R '^(bti_|loader_)'` under QEMU; both engines explicit against the oracle
      through files; the runtime, store, link and guard tests under `qpython`.
  * **Numbers, here:**
    * x86-64: ctest 12/12; GCC `address,undefined` `ctest -R loader_` 8/8; `pytest -n 4
      tests/cloader` 110 passed, 1 skipped; both engines in guard, explicit and `auto` on
      `step5.txt`: pass 64 229, fail 0, skip 1 233.
    * aarch64 cross build under QEMU 8.2.2 `-cpu max`, with `-DWABOROS_GUARD=ON`: ctest 14/14. With
      the default (OFF): 12/12, no guard test registered, a guard file refused at step 5.
    * `readelf --dyn-syms` shows no `__clear_cache`: the flush (`__aarch64_sync_cache_range`) is
      local in the library.
    * Under `qpython`: `cloader-jit-aarch64` and `cloader-jit-sljit-aarch64`, explicit, walk check:
      pass 64 229, fail 0, skip 1 233 each, and `spec_diff` against the oracle through files is empty
      both ways.
    * Guard mode (`cloader-jit-aarch64`): pass 64 229, and `spec_diff` against the oracle in guard
      mode is empty both ways.
    * `gc/` and `exceptions/` under stress and poison: pass 905, skip 3, both engines.
    * `pytest tests/cloader`: 107 passed; 3 failed only through the QEMU harness. Two needed aarch64
      `native-nogc` and `native-cwbo` builds; with them (and the fix above) they pass. The third
      (`test_a_bad_embedded_collector_fails_the_engine`) builds with the host's x86-64 `cmake`, so
      it can pass only natively.
  * **Review fixes:**
    * The written-twice test runs the first version before the rewrite.
    * In `auto` mode, the engines and the test compiler compile explicit code where the build has no
      guard handler (`shim.compile_mode`). This is the aarch64 default, so the default build no
      longer fails `auto` runs. On `address` and `i32` with the default (handler OFF) aarch64 build
      under QEMU, both engines:
      * `auto`: was pass 84, fail 634; now pass 718, fail 0, skip 2;
      * `explicit`: pass 718;
      * `guard`: still refused at step 5 (fail 634).
    * The removal's comment and text now say what the release store and the fence order (A11).
    * Android arm64 and Linux musl aarch64 fall under the same `entry.c` gate; they are step 9's rows
      and untested.
    * The commit that turns `WABOROS_GUARD` on by default on aarch64 also adds aarch64 to
      `shim.guard_row()` (A8).
  * **For CI to show:**
    * `arm64`: the native path without BTI (`PROT_BTI` 0), real instruction-cache coherence,
      ordering on real cores (`loader_guard` case 13, another thread), sp alignment faults, and
      item 3 in guard mode at parity. That guard run's id turns `WABOROS_GUARD` ON on aarch64 in its
      own commit (A8).
    * `arm64-bti`: BTI enforced in the C loader's executions.
  * **Size:** C +79/−14, ctests +89/−11 (C ~168 against ~130, 1.29×), Python +91/−62, CMake
    +22/−14 (over its 15: the architecture block moved up so the entry, link and guard tests
    share it), CI +47/−5.
* 2026-12-08: A8 done: `WABOROS_GUARD` is ON by default on Linux glibc aarch64, and `shim.guard_row()`
  includes aarch64. Evidence (D47 rule 3): CI run 48118746342 on 8a13946, job `arm64` (147668358538,
  native `ubuntu-24.04-arm`): item 3 in guard, explicit and auto for both aarch64 engines pass 64229 fail
  0, `spec_diff` empty in guard and explicit for both compilers, `gc/`+`exceptions/` under stress 905,
  ctest with `loader_entry` and `loader_guard` 13/13. The CI configure lines no longer name
  `-DWABOROS_GUARD=ON`.
* 2026-12-08: CI `arm64-bti` runs the C loader under QEMU on 16 files whose control flow crosses the loader's
  code (calls, tables, links, GC services, exceptions), not on all of `step5.txt`: the whole list took over 4
  hours there. Every claimed file still runs natively in job `arm64`.
* 2026-12-09: step 6b, the `waboros_run` part (A1-A3): the run mode (`--wiring`, `--collector`, `--expect-trap`,
  `--guard`; exit 0/1/2), `tests/cloader/traps.wat` (12 exports, one per trap code the module raises by itself),
  `tests/cloader/make_files.py`, `tests/cloader/test_waboros_run.py` (item 5 on the host's architecture),
  and `tools/run_coremark_jit.py` taking a `.wbo` (item 7). `waboros_run` reads the export's type, the
  flags and the imports (`--wiring` matches by module, name and kind) through `waboros_module_export_func`,
  `waboros_module_flags`, `waboros_module_import_count` and `waboros_module_import` (maintainer, 2026-12-09: an API
  query, not the dump text; run mode no longer calls `waboros_module_dump`). An i32 result prints signed. 6b review, 2026-12-09: run mode is POSIX only until step 8 (on Windows it prints
  "run mode: not on this OS yet (S0017 step 8)" and exits 2: the runtime is not built there, and the
  clock has no per-OS branch); strict argument parsing and the exit-code rules of A1 above; `MixedEngine` counts
  its loads per compiler and a test asserts both compilers were used and the shim's compile callback never ran.
  CoreMark through `waboros_run` passes its self-check
  in both modes (x86-64); the alternated timings are in BENCHMARKS.md ("CoreMark through `waboros_run`").
  Mixed stores (A4) and D71's test (A5) are another part of the step.
* 2026-12-09: step 6b, its mixed-store and D71 part (A4, A5); `waboros_run`, the files and CoreMark are
  another part of 6b. `waboros_debug` gains `host_bridge`, the instance's context word 8 (C1; tests
  only, no ABI or format change). `cloader-mixed-<arch>` (`tests/cloader/engine.py`, `MixedEngine`;
  Linux glibc) holds one C engine (its compiler `jit-<arch>`'s) and one store; the modules the front
  end accepts are compiled alternately by `jit-<arch>` and `jit-sljit-<arch>`, `spectest` always by
  `jit-<arch>` and not counted. `test_runtime.py`'s D71 test: an E1 thin file (another version token)
  beside the original, `HOST_BRIDGE` distinct (a second instance of the original shares the
  first's), funcref-table calls across the two copies both ways, each callee reaching its own host
  import. Results (2026-12-09, `WABOROS_JIT_WALK_CHECK=1`, S5): `cloader-mixed-x86_64` pass 64 229,
  fail 0, skip 1 233 in guard, explicit and auto; `spec_diff` against `WABOROS_JIT_ARTIFACT=1
  --engine jit-x86_64` empty both ways in guard and explicit; `cloader-mixed-aarch64` under `$Q`
  (explicit) the same numbers, `spec_diff` against `jit-aarch64` through files under `$Q` empty both
  ways; `test_runtime.py` 60 passed on x86-64 (58 when the step landed, then the query and mixed-engine tests) and under `$Q` (the D71 WAT needs `tests/wat_cache`
  there, as every WAT of the file). No loader bug found. Size: C +3, Python +90/−5.
* 2026-12-09: step 6c (A6, A7, A9). **The Win64 test build:** `waboros_loader_win64` (Linux x86-64, GCC or
  Clang, tests only) compiles the loader with `WABOROS_TEST_WIN64`. `internal.h`'s `WABOROS_HOSTCALL` is
  `__attribute__((ms_abi))` there and empty elsewhere (on Windows the default convention is Win64 already).
  `entry.c` maps `ENTRY_WIN64` (`x86_64.runtime("win64")`, tied by `test_entry_bytes.py`) and `waboros_enter`
  calls it through a `WABOROS_HOSTCALL` pointer; `read.c`'s `RUN_WIN64` makes the `win64` record the running
  one; `dispatch` is `WABOROS_HOSTCALL`. No context word is patched, and the format, the context ABI and the
  default builds are unchanged. ctest `loader_link_win64` runs `test_link.c` on the committed host file, and
  under the define it asserts that the runtime's entry is the Win64 one. Mutants, each in a scratch build:
  `dispatch` without `ms_abi` fails the checks (rc 1); the SysV record running, or `entry` called as SysV,
  ends in SIGSEGV (rc 139). **Sanitizers (item 8, A9):** CI `sljit` runs `waboros_run` from both of its
  sanitizer builds. CI `arm64` builds Clang `address,undefined,function` and GCC `address,undefined` natively,
  runs `ctest -R loader_`, then the same `waboros_run` runs: CoreMark in both modes with its self-check, the
  committed `small` files (`add`, `glob`) with the collector, every trap of `traps.wat` in both modes with
  `--expect-trap`, under `ASAN_OPTIONS=handle_segv=0:detect_leaks=0`. **Fuzzing (item 9, A7):**
  `WABOROS_FUZZ` builds `waboros_fuzz_read` (`native/tests/loader/fuzz_read.c`, a fresh engine per input,
  `-fsanitize=fuzzer` on its link only). Job `cloader-fuzz` in `fuzz-nightly.yml` (`ubuntu-latest`,
  `ubuntu-24.04-arm`, `continue-on-error`) writes the seeds with `test_corpus.py` after the spec fetch, then
  fuzzes for 300 s and keeps a crash input in the artifact. Results here (2026-12-09, Linux x86-64): ctest
  `build/native` 13/13 with `loader_link_win64`; `build/asan-gcc` and `build/asan` (Clang
  `address,undefined,function`: this container now has Clang's sanitizer runtime, LESSONS 171) `-R loader_`
  9/9 each; `waboros_run` from both, every run above: no report; `waboros_fuzz_read` with
  `fuzzer-no-link,address,undefined` on 3 193 seeds, 810 792 runs in 301 s, no crash or report; then with
  `-fno-sanitize-recover=all` added (maintainer, 2026-12-09: a UBSan report must count as a crash under libFuzzer,
  as in the other sanitizer builds; A7 amended), 3 638 seeds, 922 617 runs in 301 s, no crash or report;
  6c review (2026-12-09): `cloader-fuzz`'s run step had no `pipefail`, so a crash left the job green; it now
  sets it, checks the seeds are there, and keeps the whole log. Gaps recorded, not fixed here:
  `loader_link_win64` covers the explicit thin host file only (no guard fault or GC walk through the `win64`
  bridge); ctest `native` (`test_native.c`, sljit frames, outside `-R loader_`) fails under the Clang
  `address,undefined,function` build with an ASan SEGV in `check_frame`, a finding older than this step;
  `build/native-a64` under QEMU 14/14; `pytest tests/cloader` 124 passed, 1 skipped. CI only: the aarch64
  sanitizer builds (ASan does not start under qemu-user), the Clang runtime on the arm runner, and both
  `cloader-fuzz` runs. **Size:** C +75/−7 (with the 22 lines of the Win64 byte array; ctest and fuzz target
  +30), CMake +23, CI +95/−1 (over its ~85: the `waboros_run` loop is written once per job), Python +15/−11.
* 2026-12-09: step 6.1 also measures RAM at run time (maintainer: the stripped size is flash, and
  150 KB of flash is little where 150 KB of RAM is not): static RAM, the loader's heap peak and
  steady state, mapped memory by kind (code, the module's memories and tables apart, the GC heap
  committed and reserved, guard reservations as address space), and the peak RSS less an empty
  program's, for `waboros_run` in the four builds on three modules, x86-64 here and aarch64 in CI
  `arm64` ("Measurements to take"). Open question 1 is decided on flash and RAM. 6.1's tools budget
  goes from ~40 to ~120 lines.
* 2026-12-09: step 6.1 measured (BENCHMARKS.md, "C loader: build sizes and RAM at run time"; `tools/loader_sizes.py`,
  CI step in `arm64`): flash for four builds × `-Os`/`-O2` × LTO on/off × x86-64/aarch64 (aarch64 cross-compiled; "full"
  and "no GC" add the stripped text + data of `libwaboros_sljit.so`, the full sljit API, as the stand-in), the collector's
  thin file per architecture and mode, and RAM at run time on x86-64 (static RAM, heap by massif and `malloc_stats`,
  mapped memory by kind by gdb breakpoints, `VmHWM`) for the no-compiler and no-GC builds on `small`, CoreMark and a
  collecting GC module. CI only: the aarch64 RAM table (job `arm64` prints it; its numbers are to be added to
  BENCHMARKS.md). Unmeasured until S0020: the compiler's own size and RAM. Open question 1 is not yet answered here.
  **Size:** Python ~300 lines of `tools/loader_sizes.py` (budget ~120: three tools, two architectures and the
  cross build in one script), CI +8.
* 2026-12-09: Open question 1 decided (maintainer): option (a), the no-compiler and no-GC builds both stay
  (DECISIONS.md D79, from step 6.1's sizes: the loader without both is 29 % smaller, RAM the same). CI (`sljit`,
  `arm64`) runs the build without both (`build/native-nogc`) on AOT files through `waboros_run`: CoreMark in both
  bounds modes with its self-check, every trap of `traps.wat`, a heap file refused at load. No open questions remain.
* 2026-12-09: the aarch64 RAM table of step 6.1 added to BENCHMARKS.md from CI (job `arm64`, run 48429510694); step
  6.1 is complete.
* 2026-12-11: step 8 planned and split into 8a-8d (maintainer approved the plan): Decision 12 (the eleven answers: the
  registry in a shared `guard.c`, the Windows runs in `ci.yml` `cloader`, faulthandler as written, the CET test as a
  pytest, CET's own error, MSVC ASan required on x64, the DLL path, `WABOROS_GUARD` ON on Windows only after CI, the
  no-op `waboros_guard_nonchaining`, acceptance by parity on the same runner, raw stack limits); the Rows table's
  Windows CI column; `guard.c` in "Where it lives"; the totals. The plan's findings: every loader file but
  `os_posix.c` already compiles for Windows (mingw-w64, `-Wall -Wextra -Wconversion`); the AAPCS64 `entry` bytes are
  right on Windows ARM64; the shim has never run on Windows (ELF lookup, `CDLL(None)`, the `Release` directory);
  the handler must not be ASan-instrumented (ASan commits its shadow from its own vectored handler behind ours);
  wine 9.0 aborts at start in this container, so runs are CI-only.
* 2026-12-11: step 8a (Windows x64 and ARM64 without the handler). `native/loader/os_windows.c`: `VirtualAlloc`
  read-write, the copy, `VirtualProtect` to `PAGE_EXECUTE_READ` and `FlushInstructionCache` (both
  architectures), reservations `MEM_RESERVE`/`PAGE_NOACCESS`, commits `MEM_COMMIT`/`PAGE_READWRITE`,
  `VirtualFree(MEM_RELEASE)` (every caller frees a whole mapping), `SRWLOCK`, `GetCurrentThreadId`, raw
  `GetCurrentThreadStackLimits`; the guard functions refuse as `os_posix.c` without `WABOROS_GUARD`, and
  `waboros_guard_nonchaining` returns OK. `entry.c`: the Win64 bytes on `_WIN32` x64 (the host's convention, no
  `ms_abi`), the AAPCS64 bytes on `_WIN32` ARM64. CMake builds the runtime and GC sources everywhere (`os_windows.c`
  or `os_posix.c`), `WABOROS_RUNTIME` on Windows too, `WABOROS_COLLECTOR_WBO` no longer refused there;
  `loader_entry` and `loader_link` on Windows (`test_entry.c` rewrites its page through `os_commit`, not
  `mprotect`). `waboros_run`'s run mode on Windows (`QueryPerformanceCounter`). The shim: the DLL
  (`waboros_loader_shared.dll`, MinGW's `lib` prefix too) in the build directory or its `Release`/`Debug`, its
  machine from the PE header (0x8664, 0xAA64), `ctypes.pythonapi` instead of `CDLL(None)`; `shim.built` finds
  `waboros_run(.exe)` for `test_waboros_run.py` and `test_gc_builds.py`. CI `cloader`, Windows rows: uv, the spec
  fetch, the no-GC and embedded-collector builds (`test_gc_builds.py` needs them), `tests/cloader` with
  `WABOROS_JIT_REQUIRE=1 -p no:faulthandler`, CoreMark explicit `--check`, the guard CoreMark file refused at
  check 5 (`--check` exits 0 on a refusal: the text is checked), `step5.txt` explicit with the walk check and
  `spec_diff` both ways against the Python loader through files, `gc/` and `exceptions/` under stress and poison.
  Here: ctest 13/13 (`loader_link_win64` among them; 14/14 after the review); `tests/cloader` 124 passed, 1 skipped; the explicit
  step-5 loop pass 64 229, fail 0, skip 1 233; mingw-w64 x64 (loader, DLL, `waboros_run.exe`, both ctests, with
  and without GC, linked) and `clang --target=aarch64-w64-mingw32 -c` clean with
  `-std=c99 -Wall -Wextra -Wconversion -Wvla`; a CMake configure with the mingw toolchain builds and lists
  `loader_entry` and `loader_link`. The Windows runs themselves are CI's. **Size:** C ~170 (os_windows.c 121),
  CMake ~15, Python ~45, CI ~39. Review (2026-12-11): no must-fix; fixed: the `ctest -N` listing check was an
  `&&` list that `bash -e` does not stop on (each `grep` now exits on failure); `os_commit` calls `VirtualProtect`
  after the commit (pages already committed, such as a sealed code page, become read-write without relying on
  `VirtualAlloc`); new ctest `loader_entry_win64` runs `test_entry.c` against the Win64 entry bytes on Linux (the
  host entry on Windows x64); CI asserts that uv's Python is native on the runner (`platform.machine()` against
  `RUNNER_ARCH`), so an emulated x64 interpreter on `windows-11-arm` cannot pass for ARM64.
* 2026-12-11: step 8a accepted on Windows (CI run 48896708201, `cloader` `windows-latest` and `windows-11-arm`,
  MSVC; the first run, 48891357145, failed one test that compiled with the host's default bounds, guard on
  Windows, fixed to explicit). Both rows: ctest 100 % (10 and 4 tests); uv's Python native (`AMD64`, `ARM64`);
  `WABOROS_JIT_REQUIRE=1 pytest tests/cloader` 106 passed, 19 skipped (the guard and POSIX-only cases); CoreMark
  explicit through `waboros_run` valid (14 980 it/s x64, 17 254 it/s ARM64, one run each, not a measurement); the
  guard CoreMark file refused at check 5; `step5.txt` explicit with the walk check pass 64 229, fail 0, skip 1 233
  on both the Python loader and `cloader-jit-<arch>`, `spec_diff` 0 commands both ways; `gc/` and `exceptions/`
  under stress and poison pass 905, fail 0. Next: 8b.
* 2026-12-12: step 8b (the vectored handler, Windows x64 and ARM64; not yet run on Windows). The registry moved
  unchanged from `os_posix.c` into `native/loader/guard.c` (Decision 12 (1)): the tables, `os_guard_add`/`_remove`,
  `guard_init` and `guard_claim(pc, addr)`, the lookup both handlers call (the resume address, or 0), with `__atomic`
  under GCC/Clang and winnt.h's `ReadAcquire64`/`WriteRelease64`/`MemoryBarrier` under MSVC; `os_*.c` keep the
  handler, its installation and `broken`. `WABOROS_HANDLER` (`internal.h`) names the rows with a handler (Linux
  glibc x86-64/aarch64, Windows x64/ARM64, with `WABOROS_GUARD`). `os_windows.c`: `AddVectoredExceptionHandler(1,
  h)` once under the process lock; ours only for `EXCEPTION_ACCESS_VIOLATION` with at least two parameters, `Rip`
  (x64) or `Pc` (ARM64) at a fault point and `ExceptionInformation[1]` in a reservation, then the PC set to the
  resume address and `EXCEPTION_CONTINUE_EXECUTION`, else `EXCEPTION_CONTINUE_SEARCH`, as the Python runtime's
  emitted handler; `broken` 0 once installed; the handler and `guard_claim` are `no_sanitize_address`
  (`WB_NO_ASAN`). `WABOROS_GUARD` defaults OFF on Windows (Decision 12 (8)). Tests: ctest `loader_guard_win` and
  `loader_link_guard` on Windows (TESTING.md), `test_guard.py`'s Windows cases, `test_waboros_run.py` takes
  `waboros_run` beside the shim's library. CI (`cloader`, Windows rows): `build/native-guard` with
  `-DWABOROS_GUARD=ON`, its ctest with both tests listed, `pytest tests/cloader` and `waboros_run` from it, CoreMark
  guard and explicit `--check`, `step5.txt` in the three bounds modes with the walk check, `spec_diff` both ways in
  guard and explicit; the 8a step keeps `build/native` without the handler (guard file refused at check 5).
  CET continuation targets (8c) are not registered: `python.exe` and CMake's test programs are not CETCOMPAT. Here
  (Linux x86-64): ctest 100 % (14), the step-5 loops unchanged (three modes, both engines: pass 64 229, fail 0,
  skip 1 233), the GCC `address,undefined` loader ctests 100 %, `pytest tests/cloader` 124 passed, 4 skipped; mingw
  x64 (loader, DLL, `waboros_run.exe`, `waboros_test_guard_win.exe`, linked; a CMake configure lists
  `loader_guard_win` only with `-DWABOROS_GUARD=ON`) and `clang --target=aarch64-w64-mingw32 -c` clean with
  `-std=c99 -Wall -Wextra -Wconversion -Wvla`.
  Review of 8b (independent, no must-fix); applied: the shim expects the handler where
  `WABOROS_CLOADER_GUARD=1` (`guard_row`), so in CI's Windows guard build a refused install fails
  `test_guard.py` and `test_waboros_run.py`'s guard cases under `WABOROS_JIT_REQUIRE=1` instead of skipping, and
  the CI step fails on any of their skips but the POSIX-only ones (`-rs`); "Reading the registry" names the MSVC
  mapping and the fence per compiler; `os_guard_broken` on Windows reads the handle with an acquire load (no lock;
  published with a release store under the install lock); `loader_guard_win` passes its std handles to the
  children, gives `LoadLibraryA` a path with `\`, and names the cases that ran (CI greps "cases 0-9 ran, two
  copies"); docstrings of `shim.py` and `engine.py` name the Windows rows; "Risks" names the never-removed
  vectored handler (a `FreeLibrary` would leave it dangling).
* 2026-12-12: step 8b accepted on Windows (CI run 48989061643, head 711aa7c, `cloader` `windows-latest` and
  `windows-11-arm`, MSVC). Both rows, `build/native-guard` (`-DWABOROS_GUARD=ON`): ctest 100 %, `loader_guard_win`
  printed "cases 0-9 ran, two copies"; `WABOROS_JIT_REQUIRE=1 pytest tests/cloader` 120 passed, 8 skipped (the
  POSIX-only signal cases and two not about the handler; no guard skip); CoreMark through `waboros_run` valid in
  guard (16 800 it/s x64, 19 460 it/s ARM64) and explicit (14 973, 17 232; one run each, not a measurement); every
  `step5.txt` run of the step (the three bounds modes with the walk check) pass 64 229, fail 0, skip 1 233,
  `spec_diff` empty both ways in guard and explicit. The 8a step on the same run unchanged (guard file refused at
  check 5). Next: the commit turning `WABOROS_GUARD` ON on Windows (Decision 12 (8)).
* 2026-12-14: `WABOROS_GUARD` ON by default on Windows x64 and ARM64 (Decision 12 (8); evidence: run
  48989061643, step 8b's acceptance above). `shim.guard_row()` is true on `win32` (x86-64, aarch64), so a build
  without the handler fails the guard tests under `WABOROS_JIT_REQUIRE=1`; `WABOROS_CLOADER_GUARD` is gone. CI's
  Windows step is one build, `build/native`: ctest with `loader_guard_win` and `loader_link_guard` listed and
  "cases 0-9 ran, two copies", `pytest tests/cloader` failing on any guard skip but the POSIX-only ones, CoreMark
  guard and explicit `--check`, `step5.txt` in the three bounds modes with the walk check, `spec_diff` both ways
  in guard and explicit, `gc/` and `exceptions/` under stress and poison (explicit). The check that a build
  without the handler refuses the guard file at check 5 is dropped on Windows, as on Linux. Next: 8c.
* 2026-12-14: step 8c (CET on x64; not yet run on Windows). `os_windows.c`: at the first install,
  `GetProcessMitigationPolicy(ProcessUserShadowStackPolicy)` decides as common/guard.py `_eh_policy`
  (shadow stacks and context-IP validation on: registration needed; with CetDynamicApisOutOfProcOnly, or
  without `SetProcessDynamicEHContinuationTargets` in `kernelbase.dll` or `kernel32.dll` (`GetProcAddress`), the
  install is refused and the guard file with it at check 5: "user shadow stacks validate the resume address and
  this process cannot register it (shadow-stack policy 0x…; S0006)", the Python text without its "guard-mode
  code … cannot run here:" prefix, which `waboros_error.msg` (200 bytes) has no room for and check 5's own
  "cannot run guard code here" already says); x64 only, ARM64 unchanged. `os_eh_targets` registers or removes a
  code area's resume addresses (sorted, each once) as `_eh_targets`, in calls of at most 65 535, each entry
  checked for PROCESSED; a failed add removes what it had added. `guard.c` calls it in `os_guard_add` (kind 0,
  before the entry is written, so before any of the code runs) and in `os_guard_remove` (after the entry is
  zeroed, before the caller unmaps); `os_guard_add` returns -2 for a refusal, which `instance.c` reports as
  `WABOROS_E_RESOURCE` "SetProcessDynamicEHContinuationTargets refused the resume addresses" (`add_code`'s text;
  Decision 12 (5)). The SDK's CET names are mirrored under local names in `os_windows.c` (mingw-w64 has none).
  CMake: `/CETCOMPAT` on `waboros_run` (MSVC x64). Tests: the forced-CET launch moved from `test_guard.py` into
  `tests/jit/cet.py` (Decision 12 (4)), which also starts the child suspended to read its policy;
  `test_waboros_run.py`'s forced-CET test (TESTING.md). CI (`cloader`, `windows-latest`): `dumpbin /headers`
  shows "CET compatible"; the forced-CET test runs in `tests/cloader`. Here
  (Linux x86-64): ctest 100 % (14); `WABOROS_JIT_REQUIRE=1 pytest tests/cloader tests/jit/test_guard.py` 173
  passed, 13 skipped; the mingw x64 build (linked) and the direct mingw x64 and
  `clang --target=aarch64-w64-mingw32` compiles of `os_windows.c`, `guard.c` and `instance.c` clean with
  `-std=c99 -Wall -Wextra -Wconversion -Wvla -DWABOROS_GUARD=1`.
* 2026-12-14: step 8c, first Windows run (CI run 49358600739, head 5258779; run 49340751527 stopped earlier:
  Git Bash rewrote `dumpbin /headers` as a path, now `-headers`). `dumpbin` shows "CET compatible"; the forced-CET
  test passed in both variants (traps exit 0 in-process; no 0xC0000409, so the `longjmp` out of a check-5 refusal
  survives context-IP validation). Three `test_waboros_run.py` tests failed: by default Windows gives a `/CETCOMPAT`
  image policy 0x105 (shadow stacks, context-IP validation, CetDynamicApisOutOfProcOnly), so the C loader refused
  every guard file at check 5 as the policy says. Fix: `waboros_run` is also linked `/CETDYNAMICAPISINPROC` (the
  image allows the dynamic CET APIs in its own process; lld has it as `/cetdynamicapisinproc` since 2025-09); a
  host that embeds the loader in a CETCOMPAT image needs the same flag for guard files.
* 2026-12-14: CI run 49370812871 (head d2a1f1e) landed on a `windows-latest` machine without user CET
  (`IsUserCetAvailableInEnvironment` false): the forced-CET test skipped and the default policy was 0, so it proves
  nothing about `/CETDYNAMICAPISINPROC`; the step's skip filter missed it (pytest reports the skip at
  `tests/jit/cet.py`). The step now prints "user CET on this runner: 0|1" and, where it is 1, fails on that skip.
  8c is accepted only on a run whose line says 1.
* 2026-12-15: step 8c accepted (CI run 49383302222, head 6dfaaff, `cloader` `windows-latest`, "user CET on this
  runner: 1"). `dumpbin` shows "CET compatible"; `WABOROS_JIT_REQUIRE=1 pytest tests/cloader` 122 passed, 8 skipped
  (none CET): the forced-CET test in both variants and the guard traps of the `/CETCOMPAT /CETDYNAMICAPISINPROC`
  `waboros_run` under its default policy; CoreMark guard and explicit valid (21 678 and 19 630 it/s, one run each,
  not a measurement); `step5.txt` in the three bounds modes pass 64 229, fail 0, skip 1 233, `spec_diff` empty in
  guard and explicit; `gc/` and `exceptions/` under stress and poison pass 905. Next: 8d (MSVC ASan).
* 2026-12-15: step 8d (MSVC ASan; not yet run on Windows). CI `cloader`, Windows rows: `build/asan-msvc` with
  `/fsanitize=address /Zi` and `/INCREMENTAL:NO`, the ASan runtime directory (`cl.exe`'s, found by `vswhere`) on
  `PATH`, `ctest -R loader_`, then its `waboros_run` in guard and explicit: CoreMark `--check`, `small` (fat and thin)
  with the collector, every trap of `traps.wat` with `--expect-trap` (`ASAN_OPTIONS=handle_segv=0:detect_leaks=0`).
  x64 required; ARM64 `continue-on-error`, its result to be recorded here (Decision 12 (6)). No C or CMake change.
* 2026-12-15: step 8d accepted (CI run 49671465945, head c2ffd6f, `cloader` `windows-latest` and `windows-11-arm`;
  three runs before it stopped in the step's own shell: Git Bash path conversion, LESSONS 178, and `cl.exe`, which a
  Visual Studio generator keeps out of `CMakeCache.txt`, now read from `CMakeCCompiler.cmake`). MSVC 14.52
  `-fsanitize=address` on both rows, the runtime `clang_rt.asan_dynamic-x86_64.dll` / `-aarch64.dll` beside
  `cl.exe`: `ctest -R loader_` 100 % (8), then `waboros_run` in guard and explicit with no report: CoreMark
  `--check`, `small` fat and thin with the collector, every trap of `traps.wat` (`--expect-trap`). ARM64 (Decision 12
  (6), tried once): passes the same; the step stays `continue-on-error` there until the maintainer makes it
  required. Step 8 is complete.
* 2026-12-16: MSVC ASan required on Windows ARM64 too (maintainer, 2026-12-16; Decision 12 (6) settled by the
  ARM64 run above): `continue-on-error` removed. The step covers code that runs only there (the handler's
  `ContextRecord->Pc`, `FlushInstructionCache`, the AAPCS64 entry under Windows) and took about 71 s; if MSVC's ARM64
  ASan gives false reports, it is turned off with the reason recorded here.
* 2026-12-19: step 7 planned (maintainer approved the plan): Decision 13 (the thirteen answers); steps 7a-7d replace
  row 7; the macOS rows' CI column is `ci.yml` `cloader`; "Step 7's order"; totals re-estimated. Locally, the loader
  (all but `os_windows.c`) compiles and links for `aarch64-macos` and `x86_64-macos` with zig's clang.
* 2026-12-19: step 7a (macOS x86-64 and arm64 without the handler; not yet run on macOS). `os_posix.c`'s Apple
  parts: on arm64 code is mapped read-write-execute `MAP_JIT`, `os_exec_map`'s one copy runs between
  `pthread_jit_write_protect_np(0)` and `(1)`, and `os_exec_seal` is `sys_icache_invalidate` alone (never an
  `mprotect`; `execmem.py`'s darwin arm64 `_alloc`, `_write`, `_protect` and `_flush`); x86-64 keeps read-write then
  read-execute, as `execmem.py` there. Stack bounds as `instance.py` `_stack_bounds`: `pthread_get_stackaddr_np` the
  top, `pthread_get_stacksize_np` the size, on the main thread (`pthread_main_np`) the smaller of it and a finite
  `RLIMIT_STACK`, `lo = top - size + page`. The thread id is `pthread_threadid_np` (never reused; a `pthread_t`
  address is). `entry.c`: the AAPCS64 bytes on `__APPLE__` too; `#error` under `__has_feature(ptrauth_calls)`
  (arm64e, RISKS R6; checked with zig's clang and `-Xclang -fptrauth-calls`). `test_entry.c` checks the stack
  bounds on macOS and prints the main thread's (`stack:`, with `RLIMIT_STACK` and `pthread_get_stacksize_np`, the
  plan's open question); on arm64 its rewrite goes through the write toggle. CMake: `loader_entry` and
  `loader_link` on Darwin arm64 (x86-64 had them); `WABOROS_GUARD` unchanged (no Apple handler: guard files refused
  at check 5). The shim: `libwaboros_loader_shared.dylib` on darwin, the Mach-O 64 cputype (0x01000007: 62,
  0x0100000C: 183), a universal file refused with an error. CI `cloader`, a macOS step of its own: uv and the spec
  cache, `loader_entry` and `loader_link` listed (one `grep` each, LESSONS 177), the `stack:` line, uv's Python
  native (`X64`: `x86_64`, `ARM64`: `arm64`), the no-GC and embedded-collector builds, `WABOROS_JIT_REQUIRE=1
  pytest -q -rs tests/cloader` failing on any skip but the named ones (no C guard handler, the Windows-only cases,
  the committed set's single run, the mixed engine), CoreMark explicit through `waboros_run` with `--check`, the
  guard CoreMark file refused at check 5 for want of a handler, `step5.txt` explicit with the walk check on
  `cloader-jit-<arch>` and `spec_diff` both ways against `WABOROS_JIT_ARTIFACT=1 --engine jit-<arch>`, `gc/` and
  `exceptions/` under stress and poison; `timeout-minutes` 60 on the macOS rows (Decision 13 (8)). Here: zig's clang
  for `aarch64-macos` and `x86_64-macos` compiles every loader source but `os_windows.c`, and `test_entry.c`, with
  no warning (`-std=c99 -Wall -Wextra -Wconversion -Wvla`) and links `waboros_run` and `test_entry`; Linux ctest
  14/14 (and `build/native-a64` under QEMU 14/14); `tests/cloader` 124 passed, 6 skipped (as before); the explicit
  step-5 loop pass 64 229, fail 0, skip 1 233; mingw-w64 x64 (linked) and `clang --target=aarch64-w64-mingw32`
  compiles clean. **Size:** C ~75, CMake 3, Python ~10, CI ~52.
  **Review:** nothing to fix in code; TESTING.md's OS row corrected. Deferred: `shim.guard_handler` takes any
  refusal of the guard file as "no handler" (check the reason in 7b); `pthread_jit_write_protect_np(1)` is
  unconditional and a MAP_JIT refusal (no `allow-jit`) is a plain resource error, as in `execmem.py` (the
  embedding note of Decision 13 (13)).
* 2026-12-20: step 7a accepted (CI `ci` run 50644836470, b0ed934). Both Macs: ctest 0 failures with `loader_entry`
  and `loader_link` listed; uv's Python native (`x86_64`, `arm64`); `pytest tests/cloader` 106 passed, 24 skipped,
  every skip an allowed reason; CoreMark explicit `--check` valid (6 274 it/s on `macos-26-intel`, 13 514 on
  `macos-26`; not a benchmark); the guard file refused at check 5; S5 explicit with the walk check pass 64 229,
  fail 0, skip 1 233, `spec_diff` empty both ways; `gc/` and `exceptions/` under stress and poison pass 905,
  fail 0. Stack bounds, main thread: `macos-26-intel` 65 528 KiB (RLIMIT_STACK 65 532 KiB less a 4 KiB page),
  `macos-26` 65 504 KiB (65 520 KiB less a 16 KiB page). Before it, the Windows ARM64 ASan step had failed once on
  50a7362 (`waboros_run` CoreMark in guard mode exited 0x80000004, no ASan report) and passed on rerun; it is
  watched, and a second failure goes to jit-engineer.
* 2026-12-20: step 7b (the Darwin handler, x86-64 and arm64; not yet run on macOS). `os_posix.c`: the handler block
  serves Linux and Darwin with a list of signals, `SIGSEGV` on Linux, `SIGSEGV` and `SIGBUS` on Darwin, one saved
  previous action each, installed all or none (a failed `sigaction` puts back the ones already set, as guard.py);
  `broken` checks each signal and names it (`SIGBUS reset to SIG_DFL/SIG_IGN`). The PC is behind the `uc_mcontext`
  pointer: `__ss.__rip`, or `arm_thread_state64_get_pc`/`_set_pc_fptr`; the offsets compiled by zig's clang match
  the abi.py handlers (mcontext at 48, `__rip` at 0x90, `__pc` at 0x110, `si_addr` at 24). The `si_code > 0`
  filter stays; on Darwin a restored `SIG_DFL`/`SIG_IGN` is always followed by `raise` (LESSONS 57). Linux keeps its
  texts and behaviour. `internal.h`: `WABOROS_HANDLER` with `__APPLE__`; CMake: `WABOROS_GUARD` OFF by default on
  Apple, `loader_guard` and `loader_link_guard` built there too (`handle_sigbus=0` beside `handle_segv=0`).
  `test_guard.c`: `os_page()` for the pages, the foreign handlers on every signal ours takes, a Darwin table of
  endings (a fault on a PROT_NONE page is SIGBUS; `foreign_plain` exits 46 for SIGBUS), case 6 skipped on Darwin,
  case 18 with an `si_code` of 0 there (it checks the filter; xnu delivers a sent SIGSEGV/SIGBUS with `si_code` > 0,
  LESSONS 57) and a SIGBUS fault, and case 19 (SIGBUS alone
  reset: broken on Darwin, not on Linux). The shim's `guard_row` takes `WABOROS_CLOADER_GUARD=1` again (as before
  42289fa, until 7c); `test_guard.py`: the handler on top checked on each signal, `SIG_DFL` per signal, and on
  macOS a PROT_NONE read and a sent SIGBUS end with -10. CI `cloader`, a second macOS step: `build/native-guard`
  with `-DWABOROS_GUARD=ON`, its ctest with the four `loader_` tests listed and "20 cases, two copies", `pytest -rs
  tests/cloader` on that library failing on any skip but the named non-guard ones, CoreMark guard and explicit
  `--check`, S5 in guard, explicit and `auto` with the walk check, `spec_diff` both ways in guard and explicit.
  Here: Linux ctest 14/14 (`loader_guard` 20 cases, two copies); `tests/cloader` 124 passed, 6 skipped (as
  before); step-5 loops on `cloader-jit-x86_64` in guard and explicit pass 64 229, fail 0, skip 1 233; the GCC
  `address,undefined` build: `ctest -R loader_` 10/10 and `waboros_run` with no report on CoreMark guard and explicit
  (`--check`), `small` with the collector and the 12 traps per mode; zig's clang for `aarch64-macos` and
  `x86_64-macos` with `-DWABOROS_GUARD=1` compiles `guard.c`, `os_posix.c` and `test_guard.c` with no warning and
  links `waboros_run`, `test_guard` and `test_link`. **Size:** C +165/-59 (ctest +81/-27), CMake +18/-10, Python
  +40/-15, CI +38. Open: `shim.guard_handler` still takes any refusal as "no handler" (7a's deferred point).
  **Review:** `guard_row`'s `WABOROS_CLOADER_GUARD` scoped to `darwin`; the case-18 text corrected. Kept: the
  C `LOST` text names SIGSEGV on macOS too (Python's says SIGSEGV/SIGBUS) — a longer prefix would cut the
  shim's 60-byte reason in the 200-byte message, and the text is not a contract (A12); case 6 (SIG_IGN and a real
  fault) stays skipped on Darwin, a known gap.
  **CI (run 50687048924):** `loader_guard` case 17 (a previous `SA_RESETHAND` handler that returns) ran to
  its alarm on both Macs (142, want 138); every other case passed. `chain` now `raise`s after such a handler
  on Darwin while the action is still SIG_DFL (LESSONS 179); Linux unchanged. Case 20, case 17 without our
  handler, is printed as a control (21 cases); the fix awaits its CI run.
  **CI (run 50690568037):** case 17 still 142 and case 20 138 at once on both Macs. Cause (xnu
  bsd/kern/kern_sig.c `sigaction`): the old action never carries `SA_RESETHAND`, so `chain` never saw the
  flag, called the returning handler with the action unchanged, and the fault looped; the `raise` above never
  ran and is removed. On Darwin case 17 now checks that the flag reads back absent (exit 0); the gap stays
  (LESSONS 179). Linux unchanged.
* 2026-12-21: step 7b accepted (CI `ci` run 50890449947, 1cc54f6). Both Macs, `build/native-guard`: ctest 0 failures
  with the four `loader_` tests listed, `loader_guard` "21 cases, two copies" (case 6 skipped with its reason);
  `pytest -rs tests/cloader` 128 passed, 7 skipped, no guard skip (the committed set once, the vectored handler
  ×3, the mixed engine, CET ×2); CoreMark guard and explicit `--check` valid; S5 in guard, explicit and `auto`
  with the walk check pass 64 229, fail 0, skip 1 233; `spec_diff` empty both ways in guard and explicit. The
  default build (step 7a's step) unchanged. `platforms` jobs `macOS arm64` and `artifacts macos-26` of that
  commit were not acquired by a runner (capacity, Decision 13 (8)).
* 2026-12-21: step 7c, `WABOROS_GUARD` ON on macOS (Decision 13 (10); 7b's guard build passed on both Macs in
  run 50890449947): CMake's Apple default removed, the option plainly ON; `shim.guard_row` with `darwin`;
  `WABOROS_CLOADER_GUARD` removed; CI `cloader`'s two macOS steps merged into one on `build/native` (the guard
  ctests listed and "21 cases, two copies", pytest with no guard skip, CoreMark guard and explicit, S5 in guard,
  explicit and `auto`, `spec_diff` both ways in guard and explicit, GC stress explicit); the check that the guard
  file is refused is gone with the build that refused it. Docstrings and TESTING updated.
* 2026-12-27: step 7c accepted (CI `ci` run 52035801665, 1de61fa; macOS arm64, `arm64-bti` and `test (pypy3.11)`
  from its rerun). Both Macs, the default `build/native`: the four `loader_` tests listed, "21 cases, two copies";
  `pytest -rs tests/cloader` 128 passed, 7 skipped, no guard skip; CoreMark guard and explicit valid; S5 in guard,
  explicit and `auto` pass 64 229, fail 0, skip 1 233; `spec_diff` empty both ways; GC stress 905. Stack bounds:
  intel 65 528 KiB, arm64 65 504 KiB. In the first attempt macOS arm64 was not acquired by a runner (Decision 13
  (8)); `arm64-bti` hung after the Python side of its spec group (1 263, 0 failures) in
  `cloader-jit-aarch64` under QEMU, silent until the 6-hour limit, and passed on rerun in 8 minutes (Linux code
  unchanged by 7c; cause not found, a second hang is investigated); `test (pypy3.11)`'s RSS bound in
  `test_move_past_4_gib` (71 MB over 64 MiB) passed on rerun.
* 2026-12-27: step 7d, Apple Clang sanitizers (item 8, Decision 13 (9)): in `cloader`, after the macOS step, a
  required step builds `build/asan` (`address,undefined`, `-fno-sanitize-recover=all`) and runs `ctest -R loader_`
  and `waboros_run` as step 8d (CoreMark both modes, `small` with the collector, every trap) with
  `handle_segv=0:handle_sigbus=0`; a second step tries `function` once with `continue-on-error`. TESTING updated.
* 2026-12-28: step 7d accepted (CI `ci` run 52186792443, 45399bd; macOS arm64 from its rerun, attempt 2, after
  no runner in attempt 1; `platforms` `macOS x86_64` lost its runner once and passed on rerun). Both Macs: ctest
  `loader_` 8 of 8, CoreMark guard and explicit `--check`, `small` with the collector `i32 42` and `i32 47`, the
  12 traps in both modes with their codes, no sanitizer report; the `function` try: ctest 8 of 8, no report. By
  the maintainer's choice `function` joins the required step (Decision 13 (9)) and the try step is gone.
