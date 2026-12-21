---
title: Micro-compilers - what they are and why
kind: reference
status: draft
updated: 2026-12-02
---

# Micro-compilers: what they are and why

A note from the maintainer's discussion, for the orchestrator. It explains the idea behind ROADMAP
open question 14 so that later steps keep the doors open. **Nothing here is approved for
implementation**: building it needs its own spec, now [S0020](specs/S0020-c-micro-compiler.md)
(approved 2026-12-02, D78), which takes precedence over this note. Until it is implemented this note
only constrains how today's work is done ("Rules for now" below).

## The idea in one paragraph

A **micro-compiler** is our JIT compiler, rewritten in a language that compiles to WebAssembly (Zig,
C or Rust), shipped as **one small wasm module per target architecture** (`riscv64.wasm`,
`x86_64.wasm`, ...). It takes wasm bytes and returns a native JIT artifact in our format (ARTIFACT.md,
context ABI of [S0003](specs/S0003-jit-context-abi.md)). Wasm is the portable IR (D16), and the
micro-compiler is a program written in that IR that translates the IR to native code, including
itself.

## Why: portability of the compiler itself (not compile speed)

* **The compiler becomes a portable artifact.** The Python compiler needs CPython with `ctypes`. A
  micro-compiler runs on any wasm engine, even a slow interpreter (`pyc`, wasm3, anything), and
  because it only writes bytes and never runs them, it emits code for **any** architecture from any
  host (cross-compilation, D35).
* **Hosts in other languages get the whole pipeline** (D36): any wasm engine to run the compiler,
  plus a small loader and the runtime services to run its output. No compiler is written per host
  language.
* **Bootstrap on a new machine without a prebuilt binary**: run the micro-compiler on an
  interpreter once, let it compile itself to native, keep that artifact, compile everything else
  natively from then on.
* **New architectures are cheaper**: the core is written once; an architecture adds only its
  backend.
* Compile speed is a side benefit, not the goal: a native one-pass compiler is much faster than the
  Python one (~0.6-0.8 MB/s of wasm code today, BENCHMARKS.md).

Precedents of parts of this: BCPL (compiler shipped as INTCODE), Pascal-P / UCSD p-System, OCaml
(`boot/ocamlc` bytecode run by `ocamlrun`), Zig (`zig1.wasm` bootstrap), GraalVM and Jikes RVM
(compiler written in the language it compiles), and Diverse Double-Compiling (byte-identical
cross-checks). The combination - per-architecture compiler modules written in wasm, compiling wasm,
emitting a stable language-neutral ABI, checked byte-for-byte against a reference - is new.

Not a candidate: `zig1.wasm` itself. It compiles **Zig to C** (only its C backend is enabled) and
needs a system C compiler; it does not compile wasm. Useful lessons from it: an interpreter was too
slow for their bootstrap, so they translate the wasm to C with a ~4k-line `wasm2c` and use `cc`
(a route a C host could also use for our micro-compiler); and a committed binary artifact is not
source, which is why a shipped micro-compiler needs a reproducible build.

## Roles of the two implementations

* **The Python compilers (`jit-x86_64`, `jit-aarch64`) stay the source of truth**: readable,
  debuggable, checked by the spec suite and by parity with `pyc`. They are the reference every
  micro-compiler is compared with, byte for byte, on every spec module and CoreMark. Any backend or
  core change lands in Python first, with tests; a byte difference is a micro-compiler bug by
  definition.
* **They are also the short bootstrap path** on x86-64 and aarch64: our JIT compiles `x86_64.wasm`
  straight to a native micro-compiler, no `pyc` step.
* **Micro-compilers are the portable path**: architectures with no Python backend first; on x86-64
  and aarch64 they may later become the production path for speed and for other-language hosts,
  with Python kept as the executable specification.

## What gets ported and what stays in the host

Counts are non-blank lines on `phase0-skeleton` as of SIMD 5f (2026-11-02). The SIMD modules are compiler-side too and are counted in their own rows.

| ported into the micro-compiler | lines |
|---|---|
| `frontend/binary.py` (reader) | 469 |
| `frontend/validate.py` (validator: a foreign host must not need its own) | 598 |
| `jit/common/compiler.py` (one-pass core) | 751 |
| `jit/common/backend.py` (backend interface, frozen by D39) | 128 |
| `jit/common/context.py` (context layout constants, shared with the runtime) | 52 |
| **core total, without SIMD** | **1 998** |
| `frontend/simd.py` (v128 operator tables) | 176 |
| `jit/common/simd.py` | 159 |
| **core total, with SIMD** | **2 333** |
| `jit/x86_64/{backend,encoder,abi}.py` | 1 496 |
| `jit/x86_64/simd.py` | 522 (2 018 in all) |
| `jit/aarch64/{backend,encoder,abi}.py` | 1 250 |
| `jit/aarch64/simd.py` | 416 (1 666 in all) |

`abi.py` belongs to the compiler: its bridge and `tail_switch` are bytes inside the artifact. The
`entry` is the runtime's (`entry.py` per architecture, S0015). Every function of an artifact has a
C entry in the boundary ABI of its architecture (D70), so a store may hold a micro-compiler's
modules next to `jit-x86_64`'s: D64's "one compiler per store" is replaced by one boundary ABI per
architecture (D70, D71). A mixed store is enabled in phase 6; until then the loader keeps the
exact `compiler` string.

| stays in the host (runtime / loader) | why |
|---|---|
| `jit/common/execmem.py` | executable memory, W^X, per OS |
| `jit/common/instance.py` | context, stacks, entry, host bridge, services (`memory.grow`, `table.grow`, init), traps: the D36 loader |
| `jit/common/target.py`, `runtime/*`, `targets/base.py` | probe, selection, store, linking |
| `targets/pyc/*` | another target; its output is Python source |

Estimate: one micro-compiler = core ~2 000 + one backend ~1 200-1 500 = about 3-3.5k lines in
Zig/C/Rust (without SIMD; with it core ~2 300 + one backend ~1 700-2 000, about 4-4.3k). *Superseded
(2026-12-02):* that count predates exceptions, GC, memory64, the boundary and the frontend's growth.
S0020 "Inventory" estimates **12-17k lines of C** (an estimate, not a measurement): about 5 000 lines
of architecture-neutral Python core and 3 800 of backend for both architectures (`wc -l`, 2026-12-02),
times 1.5-2, the ratio taken from S0017 step 1's reader (about 1 480 lines of C for 790 of Python,
1.9x); S0020 records the real count per step. The compiler side imports neither `ctypes` nor `mmap` today: keep it that way.

## Requirements on a micro-compiler module

1. **No runtime, no GC, no WASI**: `wasm32-freestanding` / `wasm32-unknown-unknown`. A contract like
   `compile(in_ptr, in_len) -> (out_ptr, out_len)` in its own memory, plus an allocator export;
   versioned like the artifact format.
2. **Only wasm features every waboros target runs**: MVP + Wasm 2.0 core (no SIMD, threads, exceptions,
   GC). Pin toolchain `target-feature`s explicitly; some enable extras by default.
3. **Deterministic**: the same input always gives the same bytes (no randomly seeded hash maps, no
   address-dependent ordering). Byte-identical checks depend on it.
4. **Reproducible build of the module itself**, toolchain pinned, so a shipped compiler artifact can
   be verified by rebuilding it.
5. **Small**: the core plus one backend; size and first-run time on `pyc` recorded in BENCHMARKS.md.

Language choice is about safety and ergonomics, not architecture: Zig (already in the stack via
`zig cc`, tiny freestanding modules), Rust (`no_std`, watch determinism), C (simplest, least safe).
**Decided: C** (D60, maintainer, 2026-11-15): it embeds anywhere; a native runtime embeds its own
architecture's micro-compiler compiled ahead of time and takes the others as `.wasm` for
cross-compilation.

## The main use: a fast compiler inside a pure-Python package (maintainer, 2026-11-24)

The strongest reason for a micro-compiler delivered as wasm is the Python package itself, which
stays pure Python (`py3-none-any`, never a binary wheel):
1. The wheel carries `<arch>.wasm` as data (decided, delivery (a): maintainer, 2026-12-02, S0020
   Q1, D78; no precompiled `.wbo` is shipped, it exists only as the local cache).
2. On the first use on a machine, the Python JIT compiles that wasm once to a native `.wbo` and
   caches it (expected about a second for a few hundred KB of compiler at the Python JIT's
   0.6-0.8 MB/s; to be measured).
3. Every later wasm module goes through the cached native micro-compiler, many times faster than
   the Python JIT.

Shipping a ready `.wbo` saves that first second, but ties the wheel to the exact compiler string
until phase 6. A shipped `.wbo` also emits code for the context ABI it was built against: when the runtime moves to another `ctx_abi_version` (or a GC-related `features_required` bit), its files no longer match the store's GC heap and collector and are refused, so the runtime must then rebuild the micro-compiler from the `.wasm` (an argument for shipping `.wasm` and keeping `.wbo` only as the cache; maintainer, 2026-11-24; decided so on 2026-12-02, D78). Where no executable memory exists (Pyodide, iOS, MDWE) neither the Python JIT nor a
micro-compiler can run and `pyc` remains. Bootstrapping through an interpreter (wasm3, `pyc`) is
for hosts without the Python JIT but with executable memory (a C loader without an embedded
compiler); for the Python package the bootstrap is the Python JIT. The native C variant needs no bootstrap at all: there the micro-compiler is compiled into the C loader for the loader's own architecture (ROADMAP "Next" (6) item (c)), and the wasm form matters only for the other hosts. The other reasons below
(hosts in other languages, cross-compilation, determinism) stand as well.

## The C variant

(Maintainer, 2026-11-24.) One set of C sources (our core over sljit) builds two ways: to wasm, for bootstrap, precompiling and cross-compiling on any wasm runtime; and natively, statically embedded in the C loader for the architecture the loader is built for (x86-64 and aarch64 for now; no compiler `.wbo` for the C loader). The C loader has a build option without the compiler, for small memory (microcontrollers, microservices): it then runs only AOT files cross-compiled for it on a PC by the wasm build of the same compiler. The GC collector stays a wasm module and takes the same path as any module: compiled on first need by the embedded compiler, or, without the compiler, supplied as one more AOT file (or its `.wbo` linked into the binary as data); a build option without GC leaves the collector and the GC heap out for devices whose modules use no GC. When this works, a tool or written instructions help build a C loader without the compiler together with a wasm module's AOT file and the GC collector to embed.

## Bootstrap paths

Shipping the native micro-compilers pre-compiled, with bootstrap as the fallback and a check
anyone can run: [MICRO-COMPILERS-SHIPPING.md](MICRO-COMPILERS-SHIPPING.md) (maintainer's note, draft).

1. **Short** (x86-64, aarch64): the Python JIT compiles the micro-compiler to native directly.
2. **Long** (no Python backend): `pyc` runs `<arch>.wasm` (~150x slower than native, once per
   machine), it compiles itself, the artifact is cached (key: waboros version, architecture, ISA level).
3. **Cross** (D35): an x86-64 machine runs `riscv64.wasm` and emits a native riscv64 compiler
   artifact for a slow device, which then skips the bootstrap. A shipped artifact must be
   byte-identical with a self-built one.
4. **C host** (D36): the loader plus any wasm engine, or the Zig-style route (wasm -> C -> `cc`).

## Where it fits, and the order

* Prerequisites: the backend interface frozen (**done**, D39), the artifact format and context ABI
  fixed with a version (**phase 5**, D36), the C reference loader in CI (phase 5).
* **Superseded in part by D68 (maintainer, 2026-11-17): the micro-compilers are our core in C over
  sljit (generating code through our own thin backend interface, the C counterpart of D39, as static
  inline functions so LTO inlining stays; sljit is its main implementation and ISAs it lacks, such as
  Thumb-1 and Xtensa, get hand-written backends, maintainer, 2026-11-24), not hand-written ports of the Python backends; the oracle is behaviour, as for
  `poc/sljit/sljit-be/`.** The order below is the earlier plan.
* **First: `aarch64.wasm`, a port of the aarch64 backend** (maintainer, 2026-11-02). The Python
  `jit-aarch64` is a ready oracle: every spec module and CoreMark compared byte for byte, so the
  ported core, the backend and the toolchain are validated before anything new is written. aarch64
  is the smaller backend (~1.2k lines).
* **The oracle depends on the code generator** (maintainer, 2026-11-17): a hand-written port is
  compared byte for byte with the Python JIT of its architecture; a port over sljit cannot be, and
  is compared by behaviour (the spec suite, `spec_diff` both ways, the walk check and poison), as
  the `poc/sljit/sljit-be/` prototype already is (D60, D64, D70).
* **Then the third architecture: `riscv64`**, written as a micro-compiler on the proven core instead
  of a third Python backend; checked by the spec suite under QEMU against `pyc` and Wasmtime (no
  byte oracle exists for it).
* The micro-compilers are `x86_64.wasm`, `aarch64.wasm` and `riscv64.wasm`; later candidates: none hand-written (D48); optionally, later, `sljit-<arch>.wasm` for the other architectures (D48 amendment, [SLJIT-BACKEND.md](SLJIT-BACKEND.md)). `s390x`, `armv7l`, `ppc64le`, `i686`/`x86` and the
  rest stay on `pyc`. *History, before D48:* they were listed as later
  candidates, and `i686` was judged costly (8 registers, i64 as register pairs, x87 vs SSE2, cdecl
  trampolines, 4 GB address space) and lowest priority.
* Replacing the Python compilers on x86-64/aarch64 as the production path: proposed as "port, then
  replace" in [JIT-AS-WASM.md](JIT-AS-WASM.md) (draft, maintainer 2026-11-05); decided after the
  artifact format is fixed (ROADMAP phase 5, item 6).

## Rules for now (so the door stays open)

* Keep the compiler side free of Python- and OS-specific code: no `ctypes`, `mmap`, threads or
  Python objects in `frontend/` and `jit/common/{compiler,backend,context,simd}.py` or the backends, encoders, `abi.py` and `simd.py` files (`tests/test_source_rules.py` checks it, and that none imports the host side: `execmem`, `instance`, `target`).
* Keep compilation deterministic and host-independent (already checked by D35 in CI).
* Specify runtime services in ARTIFACT.md precisely enough to implement without reading our code
  (D36): the micro-compiler path and every foreign host depend on it.
* Do not start a micro-compiler before phase 5 fixes the artifact format; do not change D39's
  interface for it without the amendment process D39 describes.

## Related (not micro-compilers)

* **MicroPython's native emitters** ([MICROPYTHON-NATIVE.md](MICROPYTHON-NATIVE.md), maintainer, 2026-11-19): the
  same one-pass design; a reference for encoders on small targets, Xtensa above all (no sljit
  backend), not a base for waboros on MicroPython.

* **Pyodide**: no compiler is needed there; the browser's WebAssembly engine already JIT-compiles a
  guest module. A pass-through target (`WebAssembly.compile` via Pyodide's `js`, imports as proxies,
  our Store and Linker) would give near-native guest speed. Main risk for D25 parity: mapping
  engine-specific `RuntimeError` / `RangeError` messages to trap codes; guest memory is a separate
  `WebAssembly.Memory`, so host access copies. ROADMAP open question on Pyodide; a better route, an
  Emscripten side module sharing Pyodide's heap, is in [PYODIDE.md](PYODIDE.md).
* **Microcontrollers**: not a target for running a micro-compiler on the device (memory). The path
  there is cross-compiling on a host (D35) and a minimal loader, or MicroPython's own emitters
  (`mpy`).
