---
title: Benchmarks
kind: log
status: current
updated: 2026-12-09
---

# Benchmarks

Everything measured during the PoC, with its conditions. Numbers from different sessions differ by up
to ~20 % (shared cloud machine); compare within a session.

## Corpus of freestanding libraries (`poc/bench/corpus/`)

Real libraries compiled to wasm (REAL-PROGRAMS section 1): Monocypher 4.0.2 (BLAKE2b, X25519,
XChaCha20-Poly1305), SHA-256 (B-Con crypto-algorithms), BLAKE3 1.5.4 (portable C), miniz 3.0.2
(deflate, inflate), xxHash 0.8.2 (XXH32, XXH64, XXH3-64, XXH3-128; scalar, no SIMD), QOI (`qoi.h`, content
pinned by sha256, no tag), and a C++ program with real `throw`/`catch` (`cxx_exc.cpp`, below). Built by `poc/bench/corpus/build.sh`: Ubuntu clang 18.1.3 (`cxx_exc.wasm`: Zig 0.17.1, clang 22.1.8), wasm-ld 18,
`--target=wasm32 -O3 -nostdlib -ffunction-sections -fno-builtin -Wl,--gc-sections -Wl,-z,stack-size=1048576`
(BLAKE3 with its SIMD dispatch off, miniz without archive/stdio/time); sources are fetched from
raw.githubusercontent.com and checked against the pinned sha256, the build is byte-reproducible. A driver
per library exports one function per operation plus `put`/`get` (8 bytes per call) over a static I/O buffer
and a 1 MiB bump `malloc`. Runner: `uv run python tools/run_corpus.py --rounds 3`. Every result is
compared with `hashlib` (BLAKE2b, SHA-256), `zlib` (miniz deflate output decompressed by `zlib`, `zlib`
output inflated by miniz), the BLAKE3 test vectors (`test_vectors.json`, 1.5.4) or a pure-Python reference
(RFC 7748 ladder for X25519; XChaCha20-Poly1305 built from the RFC 8439 pieces), values of the reference
xxHash built natively once (`xxh_vectors.json`: 20 lengths from 0 to 8192 B x seeds 0 and 12345 x 4 algorithms,
the three known empty-input values agree with the published ones), and for QOI the FNV-1a of the reference
decoder's pixels plus a decode-then-encode that must return the reference encoder's bytes (`qoi_test.qoi`,
64x48 RGBA, 8312 B), on `pyc`, `jit-x86_64` and Wasmtime: 184 of 184 agree on each (552 of 552), also with
`WABOROS_JIT_BOUNDS=explicit`; on `jit-aarch64` under QEMU (`python3 tools/run_arm64.py
tools/run_corpus.py --targets jit-aarch64 --rounds 1`) 184 of 184 agree (no timings).

Conditions: 2026-11-02, the machine below, CPython 3.13.17, wasmtime-py 50.0.1, one session, 3 rounds
alternated, median; microseconds per call of the export (the input transfer is not timed; `pyc` 1
repetition per call, the others 20).

| case | pyc | jit-x86_64 | Wasmtime |
|---|---|---|---|
| BLAKE2b, 1 KiB | 1 117 | 3.3 | 4.5 |
| X25519 (scalar mult) | 59 110 | 182 | 117 |
| XChaCha20-Poly1305, 1000 B | 2 452 | 5.2 | 5.6 |
| SHA-256, 4 KiB | 15 754 | 44.1 | 37.1 |
| BLAKE3, 1 KiB | 1 200 | 4.4 | 3.9 |
| BLAKE3, 8 KiB | 9 787 | 22.2 | 17.3 |
| inflate, 8 KiB (to 8 KiB) | 7 598 | 45.5 | 38.2 |
| deflate, 8 KiB | 62 337 | 487.6 | 364.6 |

Rows added 2026-11-09 (same machine and settings, `uv run python tools/run_corpus.py --rounds 3`, guard
bounds; one session, so not comparable with the rows above):

| case | pyc | jit-x86_64 | jit-x86_64 explicit | Wasmtime |
|---|---|---|---|---|
| XXH32, 4 KiB | 409 | 1.6 | 1.2 | 3.7 |
| XXH64, 4 KiB | 385 | 1.3 | 0.9 | 2.8 |
| XXH3-64, 4 KiB | 290 | 1.9 | 1.4 | 4.2 |
| XXH3-128, 4 KiB | 343 | 2.0 | 1.4 | 4.6 |
| QOI decode, 64x48 RGBA | 5 262 | 23.3 | 28.3 | 27.4 |
| QOI decode + encode | 13 019 | 69.0 | 54.9 | 54.5 |
| C++ throw/catch, 13 lines (below) | 637 | 5.0 | 6.6 | 14.2 |

The C++ row (2026-11-09; `explicit` from the separate `WABOROS_JIT_BOUNDS=explicit` run, so only roughly
comparable with the others): `cxx_exc.cpp`, an expression evaluator over 13 lines in which 5 raise
`ParseError` (caught, counted, rethrown with `throw;` and turned into a number three frames up), 1 `DivZero`
and 1 an `Other` caught by `catch (...)`; 116 destructors run during unwinding. The module is built with
`-fwasm-exceptions -mllvm -wasm-use-legacy-eh=false` by Zig 0.17.1's clang 22.1.8 and holds `try_table` (52),
`throw_ref` (38) and `throw` (1), no legacy opcode; 169 KB, 6 WASI imports that only abort paths use
(stubbed by the runner; `proc_exit` traps). The libc++abi exception runtime is built by `build.sh` from the
sources in the Zig wheel (the wheel's own wasm libc++abi has none). 7 throws per call, so about 90 us per throw
on `pyc`, under 1 us on `jit-x86_64`, 2 us on Wasmtime. All results equal the native g++ build on `pyc`,
`jit-x86_64` (guard and explicit), `jit-aarch64` (QEMU) and Wasmtime 50.0.1 with `wasm_exceptions` on.

The "explicit" column is a separate run with `WABOROS_JIT_BOUNDS=explicit` (its Wasmtime column is a
different run of the same thing: 3.2, 2.8, 3.1, 3.4, 17.0, 37.5), so differences of 10-40 % between the two
`jit-x86_64` columns on these 1-30 us calls are noise, not a bounds-check effect.

The i64-heavy X25519 is 1.55x behind Wasmtime on `jit-x86_64`, the 32-bit hashes and the byte loops of
miniz 1.1-1.4x; BLAKE2b and the AEAD are on par.

**Machine**: cloud container, x86-64 Linux, Intel Xeon @ 2.10 GHz, 2 vCPU.
**Software**: CPython 3.13.17 (also 3.8.20, 3.9.25, 3.10.20 from uv), PyPy 7.3.19 (3.10), MicroPython
1.29.0 unix port (standard build), wasmtime-py 50.0.1, pywasm3 0.5.0, pywasm 2.2.3, lupa 2.8 (Lua 5.4,
5.5, LuaJIT 2.1), mypy/mypyc 2.4.0, warpy (kanaka, 2019) translated with RPython from PyPy `main` under
CPython 2.7.18.

**Workload**: CoreMark 1.0, `poc/in/core.wasm` (zig cc wasm32 -O3, 19 KB); it/s as CoreMark prints it.
Every run listed passed CoreMark's own self-check (crclist 0xe714, crcmatrix 0x1fd7, crcstate 0x8e3a;
crcfinal depends on the iteration count).

## CoreMark

| engine | it/s | notes |
|---|---|---|
| wasmtime (Cranelift) | 16 589 / **19 044** | first / last session |
| **w2jit2: stdlib JIT with registers, CPython 3.13 / 3.8** | 15 088, **15 337 / 15 437** | last session; ~80 % of wasmtime, 6.3× wasm3 |
| **package `jit-x86_64`** (step 3c: one-pass core, explicit bounds checks, stack checks, interrupt polls, trap-by-return) | 16 299 / 16 315 / 15 100 | 2026-10-30, alternated with `w2jit2` in one session: 16 949 / 16 023 / 16 411 (medians 16 299 vs 16 411, −0.7 %, within noise); details below |
| package `jit-x86_64` (step 3d: + tables, references, `call_indirect`, bulk memory) | 16 571 / 15 385 / 15 879 | 2026-10-30, alternated with `w2jit2` in one session: 16 058 / 15 819 / 16 569 (medians 15 879 vs 16 058, −1.1 %, within noise); details below |
| package `jit-x86_64` (step 5: + tail calls, function records; the ISA gate) | 17 663 / 17 526 / 17 648 / 16 513 / 17 231 | 2026-10-31, alternated with `w2jit2` in one session: 17 662 / 17 817 / 18 053 / 17 073 / 17 324 (medians 17 526 vs 17 662, 99.2 %); details in "Package JIT checkpoint (JIT step 5)" |
| w2jit: stdlib JIT, every value in memory | 3 874–3 898 (3.13), 3 882 (3.8) | |
| w2py → PyPy 7.3.19 | 2 873; 2 300–2 900 later | noisy |
| wasm3 (pywasm3) | 1 850–2 035 / **2 433** | first / last session |
| w2luajit → LuaJIT 2.1 | 1 873 | was 67 with `goto`-based loops |
| w2py --mypyc → native extension | 1 734–1 814 | needs `librt` at run time (dropped) |
| w2lua → Lua 5.4 / 5.5 | 271 / 246 | was 244 with `goto`-based loops |
| warpy (RPython, meta-tracing JIT) | 186–193 | MVP-only; patched for 4 post-MVP ops |
| w2py → CPython 3.13 | 78 → 86 → ~100 | first PoC → codegen optimisations → last run |
| package `pyc` (step 5b: + SIMD, S0005) | 110.4 / 107.6 | 2026-11-01, alternated with the code before the step in one session: 107.6 / 107.0 (before) vs 110.4 / 107.6 (after); the generated source of CoreMark is byte-identical, so the change is noise |
| w2py → CPython 3.8 / 3.9 / 3.10 | 86.6 / 81.9 / 82.6 | `--legacy` (no `:=`) on 3.8: 89 |
| w2py → MicroPython 1.29 | .py 66 · .mpy 69 · `@native` 94 | native .mpy needs the big printf function left as bytecode |
| w2py `--trust-align` (memoryview casts) | CPython 74 · PyPy 137 | rejected |
| pywasm 2.2.3 | CPython 0.58 · PyPy 6.1 | PyPy run < 10 s (formally invalid for CoreMark) |

### Package JIT, first CoreMark checkpoint (JIT step 3c)

Conditions: 2026-10-30, the same cloud machine type but 4 vCPU, CPython 3.13.17, CoreMark self-check
passed in every run (crcfinal 0x4983). Runner: `python3 tools/run_coremark_jit.py poc/in/core.wasm` (the package API; host
`millis`/`print` through the host bridge), alternated round by round with `python3 poc/run_jit2.py poc/in/core.wasm`.

| round | package `jit-x86_64` | `w2jit2` (PoC) | package, no `test eax; jnz` after wasm calls |
|---|---|---|---|
| 1 | 16 299 | 16 949 | 16 853 |
| 2 | 16 315 | 16 023 | 15 307 |
| 3 | 15 100 | 16 411 | 15 640 |
| median | **16 299** | 16 411 | 15 640 |

* Trap-by-return (S0003: `test eax, eax; jnz unwind` after every wasm → wasm call) has no measurable
  cost: the build without it (a local patch, not kept) is not faster; the run-to-run noise is ~±5 %.
* Compile: 61–67 ms, 45 396 bytes of code (`w2jit2`: 28–29 ms, 39 357 bytes). The package adds
  stack-limit checks and an interrupt poll per function, the value-stack frame and the reload of the
  memory registers after host calls.

### Package JIT, second CoreMark checkpoint (JIT step 3d)

Conditions: 2026-10-30, 4 vCPU cloud machine, CPython 3.13.17, CoreMark self-check passed in every
run (crcfinal 0x4983 / 0xcc42 by iteration count). Same commands as the first checkpoint, alternated
round by round: `python3 tools/run_coremark_jit.py poc/in/core.wasm`, then
`python3 poc/run_jit2.py poc/in/core.wasm`.

| round | package `jit-x86_64` | `w2jit2` (PoC) |
|---|---|---|
| 1 | 16 571 | 16 058 |
| 2 | 15 385 | 15 819 |
| 3 | 15 879 | 16 569 |
| median | **15 879** | 16 058 |

* CoreMark has no table, `call_indirect` or bulk-memory instruction, so this checks that step 3d
  costs nothing elsewhere: the code is byte-for-byte the size of step 3c's (45 396 bytes, data area
  from 44 872); compile 60–64 ms. The −1.1 % is within the run-to-run noise (~±5 %).

### Package JIT: function imports through their records (JIT step 3f, D32)

Conditions: 2026-10-30, Intel Xeon @ 2.10 GHz, 4 vCPU cloud machine, CPython 3.13.17. HEAD
(the `src/` of the commit that added the one-time JIT fallback warning (step 4, 2026-10-30), exported to a scratch directory and put first on `PYTHONPATH`) and the change,
alternated round by round in one session.

* **1e6 calls of an import from a wasm loop** (a scratch script: `(call $f (local.get 0))` in a
  `loop`, best of 5 runs per round, ns per iteration). A host function (`lambda a: [a[0] & 1]`):
  HEAD 1545 1469 1466 1449 1497 1628 1553 1472 1597, new 1602 1570 1617 1589 1490 1635 1475 1758
  1444: minima 1449 / 1444, medians 1497 / 1589 (the first three rounds) and 1525 / 1540 (the
  last six); no difference beyond the noise of the ctypes callback. The same loop calling a
  function of another JIT instance: HEAD 4757–5057 (through the host bridge and a nested entry),
  new **3** (a direct call with a context switch).
* **CoreMark** (`tools/run_coremark_jit.py poc/in/core.wasm`, self-check passed in every run,
  crcfinal 0x4983): HEAD 14 872 · 14 769 · 14 837, new 15 069 · 16 067 · 14 704 it/s (medians
  14 837 / 15 069: noise). Code 45 396 → 45 579 bytes (a thunk per import, longer import call
  sites).

### Package JIT checkpoint (JIT step 5)

Conditions: 2026-10-31, Intel Xeon Processor @ 2.10 GHz (`/proc/cpuinfo`), 4 vCPU cloud machine,
CPython 3.13.17, CoreMark self-check passed in all 10 runs (crcfinal 0x4983 / 0xcc42 by iteration
count). Alternated round by round in one session: `python3 tools/run_coremark_jit.py
poc/in/core.wasm`, then `cd poc && python3 run_jit2.py in/core.wasm`.

| round | package `jit-x86_64` | `w2jit2` (PoC) |
|---|---|---|
| 1 | 17 663 | 17 662 |
| 2 | 17 526 | 17 817 |
| 3 | 17 648 | 18 053 |
| 4 | 16 513 | 17 073 |
| 5 | 17 231 | 17 324 |
| median | **17 526** | 17 662 |

* Ratio of medians **99.2 %** (target ≥ 95 %). Compile 58–69 ms (`w2jit2` 26–42 ms).
* ISA gate (`tools/isa_all.py`, D24): 379 code blobs (every spec module of `jit-x86_64` plus
  CoreMark), 0 instructions above x86-64-v1; about 32 s locally.

### Package JIT on aarch64 (step 4e): first numbers from the arm64 CI runners

CI run 41346000607 (2026-11-01), one CoreMark run per runner
(`uv run python tools/run_coremark_jit.py poc/in/core.wasm --target jit-aarch64`), self-check
"Correct operation validated" on all three. Single runs on shared CI runners: noisy, not a
comparison between the OSes or with x86-64; no Wasmtime or `pyc` run alternated on the same runner yet.

| runner | CPython | CoreMark it/s | compile |
|---|---|---|---|
| `ubuntu-24.04-arm` (Linux aarch64, Azure) | 3.13.18 | 16 592 | 50 ms |
| `macos-latest` (macOS 26, Apple Silicon) | 3.13.16 | 16 049 | 42 ms |
| `windows-11-arm` (Windows 11 ARM64) | 3.13.17 | 16 545 | 104 ms |

Under QEMU 8.2 user mode the same command passes its self-check (crcfinal 0x5275); QEMU speed says
nothing about hardware. The same run: spec core 20509 pass / 0 fail and `auto` selects
`jit-aarch64` on all three runners.
(The macOS and Windows legs of the `arm64` job no longer exist; those platforms run in `platforms.yml`, which does not
measure speed. The Linux leg stays: native CoreMark, guard against explicit, below.)

## Package vs Wasmtime, fresh (2026-11-27)

* After S0017 step 1 (2026-11-27, branch `gc`); Intel Xeon @ 2.10 GHz, 4 vCPU, kernel 6.18; CPython 3.13.18;
  wasmtime-py 50.0.1 (Cranelift, default config); `taskset -c 2`, the engines alternated in one
  session, three rounds, no build running. Every run printed "Correct operation validated".
* Commands: `uv run python tools/run_coremark_jit.py poc/in/core.wasm` (the default bounds mode,
  guard pages on this row, D44), the same with `WABOROS_JIT_BOUNDS=explicit`,
  `cd poc && uv run python ref_run.py in/core.wasm wasmtime`, `uv run python tools/run_coremark_pyc.py poc/in/core.wasm`.

| engine | round 1 | round 2 | round 3 | of Wasmtime (median) |
|---|---|---|---|---|
| Wasmtime (Cranelift) | 21 124 | 20 687 | 21 103 | 100 % |
| package `jit-x86_64`, guard (default) | 20 172 | 19 915 | 19 653 | **94.4 %** |
| package `jit-x86_64`, explicit | 16 371 | 16 292 | 16 356 | 77.5 % |
| package `pyc` | 159.3 (one run) | | | 0.75 % |

The package JIT in its default mode is within ~6 % of Wasmtime on CoreMark here; the explicit bounds
checks cost ~18 % (guard +21 % over explicit, more than S0006's +9.35 % of 2026-11-04: the code has
changed since, and this is one machine and one session).

## Pulley vs wasm3 (32-bit host) (2026-11-26)

Conditions: cloud container, x86-64 Linux 6.18.44, Intel Xeon @ 2.10 GHz, 4 vCPU, every run pinned with
`taskset -c 2`, runs alternated, two rounds. Workload `poc/in/core.wasm` (CoreMark 1.0), it/s as CoreMark
prints it; every run printed "Correct operation validated" (the iteration count differs per engine, so crcfinal does).
The i686 rows are native 32-bit processes on the x86-64 kernel (`gcc-multilib`, `i686-unknown-linux-gnu`).
Wasmtime 50.0.1 (as in `uv.lock`), Rust 1.97.0 (`cargo build --release`, opt-level 3), crate features
`runtime`, `cranelift`, `pulley`; Cranelift compiles the module to Pulley bytecode when the process starts,
and the 32-bit host runs it with the interpreter. On the i686 host the default target and an explicit
`pulley32` gave the same engine (rounds below: default 1 620 / 1 573, explicit 1 554 / 1 468). wasm3 v0.5.0
(commit 6b8bcb1, the tag pywasm3 0.5.0 wraps), `gcc` 13.3.0 `-O3` `-m32` / `-m64`, without WASI.
Hosts: a small Rust program (Wasmtime) and a small C program (wasm3) with `wiring.millis` (monotonic ms)
and `wiring.print`; scratch sources were not added to the repository.

| engine | host | round 1 | round 2 |
|---|---|---|---|
| **Pulley** (`pulley32`) | **i686** | 1 620 | 1 573 |
| **wasm3** v0.5.0 | **i686** | 1 035 | 1 064 |
| Pulley (`pulley64`), Rust host | x86-64 | 1 700 | 1 649 |
| Pulley (`pulley64`), wasmtime-py | x86-64 | 1 535 | 1 570 |
| wasm3 v0.5.0, C host | x86-64 | 2 418 | 2 393 |
| wasm3 pywasm3 0.5.0 | x86-64 | 2 533 | 2 397 |
| Wasmtime Cranelift, Rust host | x86-64 | 19 801 | 20 322 |
| Wasmtime Cranelift, wasmtime-py | x86-64 | 20 919 | 20 845 |

Commands (wasmtime-py rows use `ref.py`, a copy of `poc/ref_run.py`'s wasmtime branch with
`Config().target = "pulley64"`; the Rust host takes `core.wasm [target]`):

```
cargo build --release --target i686-unknown-linux-gnu      # and without --target for x86-64
taskset -c 2 target/i686-unknown-linux-gnu/release/host poc/in/core.wasm [pulley32]
taskset -c 2 target/release/host poc/in/core.wasm [pulley64]
gcc -m32 -O3 -Iw3src/source <m3_*.c without wasi/libc/tracer> w3host.c -o w3_32 -lm   # -m64 for x86-64
taskset -c 2 ./w3_32 poc/in/core.wasm
taskset -c 2 uv run --with pywasm3==0.5.0 python poc/ref_run.py poc/in/core.wasm wasm3
taskset -c 2 uv run python ref.py {pulley64,default}
```

On this machine Pulley on an i686 host ran CoreMark about 1.5 times faster than wasm3 (1 573-1 620 vs
1 035-1 064 it/s), while on x86-64 wasm3 ran about 1.4-1.5 times faster than Pulley (`pulley64`); Pulley
(Rust host, mean of two rounds) lost 5 % and wasm3 (C host) 56 % going from x86-64 to i686. A `pulley32` module cannot be run in an x86-64
process (Wasmtime refuses: the target does not match the host), so no proxy was used.


## Compile and load times (CoreMark)

| step | time |
|---|---|
| `pyc`: parse 0.2 ms · codegen 53 ms · `compile()` 58 ms · exec 0.4 ms | cold ≈ 111 ms (19 KB wasm → 146 KB / 3 871 lines of Python) |
| `pyc` from a cached code object (`marshal.loads` + exec) | 0.5 ms (123 KB) |
| `mpy`: import of source / of `.mpy` | 59 ms / 2 ms (`.mpy` 37 KB bytecode; native `.mpy` 285–312 KB) |
| JIT `w2jit` / `w2jit2` | ~28–31 ms (3.13), ~50 ms (3.8); 71 KB / 39 KB of x86-64 |

## Artifact size (S0014 step 2, 2026-11-18; trampolines from step 5, 2026-11-21)

CoreMark (`poc/in/core.wasm`, 19 463 bytes of wasm) written by `artifact.write` as an ELF64 file
(the package's `gc` branch). Thin = no `.waboros.wasm`, fat = with it. Step 5 added the trampolines
of every convention (blobs, padding, `.waboros.trampolines`, their symbols and section header):
+1 208 bytes per x86-64 file (`sysv` 308 and `win64` 314 bytes of code), +688 (explicit) and +680
(guard) per aarch64 one (316 bytes of code); the before column is step 4.2's commit, measured in
the same session (it equals step 2's numbers).

| target, bounds mode | thin (bytes) | fat (bytes) | thin, fat before step 5 |
|---|---|---|---|
| `jit-x86_64`, explicit | 56 256 | 75 792 | 55 048, 74 592 |
| `jit-x86_64`, guard | 52 616 | 72 152 | 51 408, 70 952 |
| `jit-aarch64`, explicit | 50 144 | 69 688 | 49 456, 69 000 |
| `jit-aarch64`, guard | 47 400 | 66 944 | 46 720, 66 264 |

The spec's estimate (about 51 KB thin, 70 KB fat, x86-64 guard) holds: 52 616 and 72 152. Step 5's
`write` and `read` times (CPython 3.13, `taskset -c 2`, best of 7, alternated with step 4.2 twice,
the second pair): `write` 0.18 against 0.15 ms (explicit) and 0.37 against 0.32 ms (guard), `read`
0.33 against 0.32 ms and 0.76 against 0.78 ms (step 2's single run gave about the same: `write`
0.2 and 0.4 ms, `read` 0.3 and 0.8 ms, 669 fault points in guard mode). Wasmtime's `.cwasm` of the
same module is 53 608 bytes. The instantiation time through a file is step 3's.

## Artifact size after S0015 (2026-11-23)

The same CoreMark, thin and fat. S0015 steps 1 and 3 changed the code (the C entries); step 4
changed the trampolines: a file carries the compiler's bridge and `tail_switch` only (28-byte
records, a `centry` symbol, no `sp_stub`, no entry or other global symbols). "After steps 1-3" is
the step-3 commit, "after step 4" the step-4 tree, both measured on 2026-11-23 (aarch64 compiled
on x86-64, D35), each mode by

```
WABOROS_JIT_BOUNDS=<mode> uv run python -c "import hashlib; from waboros.frontend.binary import parse; \
from waboros.frontend.validate import validate; from waboros.targets import base; \
from waboros.targets.jit.common import artifact as A; w = open('poc/in/core.wasm', 'rb').read(); \
[print(t, len(A.write(c, target=t, module_sha256=hashlib.sha256(w).digest())), len(A.write(c, target=t, wasm=w))) \
 for t in ('jit-x86_64', 'jit-aarch64') for m in [parse(w)] if validate(m) is None for c in [base.TARGETS[t]().compile(m)]]"
```

| target, bounds mode | thin, fat after steps 1-3 (bytes) | thin, fat after step 4 (bytes) |
|---|---|---|
| `jit-x86_64`, explicit | 57 360, 76 896 | 56 824, 76 368 |
| `jit-x86_64`, guard | 53 720, 73 256 | 53 184, 72 728 |
| `jit-aarch64`, explicit | 51 032, 70 576 | 50 864, 70 400 |
| `jit-aarch64`, guard | 48 304, 67 848 | 48 136, 67 672 |

Step 4 saves 536 bytes per x86-64 file (the entry and `sp_stub` of two conventions) and 168 thin,
176 fat per aarch64 file.

## Instantiation from an artifact (S0014 step 3, 2026-11-19)

`jit-x86_64`, guard mode (the default here), CPython 3.13, `taskset -c 2`, Intel Xeon @ 2.10 GHz
(Linux 6.18); best of 7 (compile: of 3), two runs each, the second in brackets. "From the read form"
is `JitInstance` built from `artifact.read`'s `ModuleView` (no `ValidModule`), each with a new
store; `ref_test.1.wasm` is the largest import-free GC module (structs) of the suite's `gc/`.

| module | parse + validate | compile | write (thin) | read | instantiate compiled | instantiate read form | file |
|---|---|---|---|---|---|---|---|
| CoreMark (19 463 B) | 9.3 ms | 35.0 (33.0) ms | 0.34 (0.32) ms | 0.77 (0.76) ms | 0.24 (0.26) ms | 0.28 (0.24) ms | 51 408 B |
| `gc/ref_test.1.wasm` (1 014 B) | 1.2 ms | 7.5 (7.6) ms | 0.16 (0.17) ms | 0.40 (0.39) ms | 0.25 (0.23) ms | 0.22 (0.22) ms | 21 744 B |

Loading a file (read + instantiate) takes about 1.1 ms against 45 ms for parse, validate and
compile on CoreMark: about 40 times less. Instantiation is the same from either form.

CoreMark run through a file (`WABOROS_JIT_ARTIFACT=1 tools/run_coremark_jit.py`, alternated with
the direct path, same session and conditions, 6 runs each): direct 17 236, 17 030, 17 650,
16 745, 17 296, 17 496 it/s (median 17 266); through a file 15 840, 17 376, 17 326, 17 414,
17 499, 16 928 it/s (median 17 351). Within the spread, as expected: the code bytes are the same.

## Micro-benchmarks behind the decisions

**Memory access in CPython 3.13** (`poc/bench/mem_access_cpython.py`, ns per op): `M[a]` 35 ·
`Struct.unpack_from` 86 · `memoryview.cast('I')[i]` 69 · `int.from_bytes(slice)` 209 · 4 bytes
composed 253 · `Struct.pack_into` 84 · memoryview store 77 · `(a+v) & 0xFFFFFFFF` 67 · `a+v` 34.

**Masking**: `l = l + 2` 31 ns · `l = (l + 2) & 0xFFFFFFFF` 64 ns · compare-and-adjust forms 45–51 ns
(this is why "single wrap" normalisation replaced masks: 675 → 158 masks in CoreMark, +15 %).

**v128 representation on `pyc`** (S0005, step 5b; `timeit` min of 5 × 100 000, CPython 3.13.17, Xeon 2.1 GHz,
4 cores, one session, 2026-11-01), ns per operation on 16-byte operands: `i32x4.add` on an `int` through
`struct` 976 (the package's generic helper `_i32x4_add`: 1 599) · on `bytes` through `struct` 726 · on a
tuple of lanes 583 · on an `int` by SWAR (`((a & L) + (b & L)) ^ ((a ^ b) & H)`) 131; `v128.xor` on an
`int` 44. `i8x16.add` through the helper 2 375 · `f32x4.add` through the helper 4 631 (each lane through
`_f32_i32` / `_i32_f32`). Correct first: the package uses `struct` for every lane operator and the `int`
for bitwise ones; SWAR for the integer lane operators is the measured optimisation for later.

**mypyc** (ns per op): `Struct.unpack_from` 68 · bytearray composed 159 · `librt` `BytesWriter`
load 11.5 / store 13.5 · `i64` arithmetic 1.8.

**CPython vs MicroPython** (`poc/bench/ops_cpython_vs_micropython.py`, ns per iteration):

| operation | CPython 3.13 | MP bytecode | MP `@native` |
|---|---|---|---|
| arithmetic, values < 256 | 32–36 | 44 | 26 |
| arithmetic, i32-sized values | 56–62 | 46 | 25 |
| `unpack_from` load | 123–131 | 262 | 149 |
| `pack_into` store | 129–143 | 128 | 105 |
| function call | 35–53 | 99 | 57 |
| empty loop | 14 | 24 | 13 |

MicroPython keeps small ints inside the pointer (63 bits on 64-bit unix), CPython allocates every
result above 256: that is why MicroPython wins on arithmetic.

**MicroPython 32-bit load** (`poc/bench/micropython_viper_load.py`): `unpack_from` (native) 158 ns ·
bytes composed (native) 140 ns · **viper `ptr32` 3.4 ns**.

**Machine code from Python** (`poc/bench/jit_loop_feasibility.py`, one loop iteration = i32 add +
i32 load): CPython 3.13 222 ns → mmap+ctypes code 0.66 ns (×338); CPython 3.8 176 → 1.04 ns; PyPy 5.6
→ 0.89 ns.

**Crossing into machine code** (`poc/bench/ctypes_call_cost.py`, ns per call): plain Python call 47 ·
`CFUNCTYPE` 327 · `PYFUNCTYPE` 303 (CPython 3.13); 64 / 277 / 206 (3.8). PyPy's ctypes ≈ 13 µs per
call (use its built-in cffi there).

**Long calls and the GIL** (`w2jit2`, CoreMark `setup`, CPython 3.13): during a 19.6 s guest call another
Python thread ran 17 175 iterations of a `sleep(0.001)` loop (~876/s): the GIL is released. A SIGINT
sent ~3 s into the call did not stop it; the call returned normally after 20.6 s.

**pywasm spec suite**: 54 006 commands, 0 failures, 40 s on CPython 3.13 (assert_invalid /
assert_malformed — 3 956 of them — are not checked by its runner).

## `br_table` (a dense `switch`)

`poc/bench/switch/`: a bytecode VM in C (`vm.c`, a 32-case `switch` that clang lowers to one
`br_table` of 31 entries, 32 targets), built with `clang --target=wasm32 -O2`; `run_switch.py`
runs it on each mode. Millions of VM operations per second; all modes return the same checksum.
CPython 3.13, PyPy 7.3.19, same Xeon 2.1 GHz cloud machine, one session.

| mode | linear chain (before) | after | change |
|---|---|---|---|
| wasmtime (Cranelift) | 433 | — | reference |
| `w2jit2` | 105–132 | **392–406** (jump table) | ×3.5, 92–94 % of wasmtime (was ~25 %) |
| `pyc`, CPython 3.13 | 0.9–1.1 (0.69–0.82 s) | 1.0–1.1 (0.70–0.77 s) (balanced if-tree) | ~+10 %, within noise |
| `pyc`, PyPy 7.3 | 41–44 | 43–47 (balanced if-tree) | ~+5 %, within noise |

CoreMark is unchanged (its tables are small and not hot): `w2jit2` 16 403 / 16 649 it/s without,
16 779 / 16 435 with jump tables; `pyc` still passes CoreMark's self-check.

* **JIT**: `cmp ecx,n; jae default; lea rax,[rip+T]; movsxd rdx,[rax+rcx*4]; add rax,rdx; jmp rax`, a
  table of int32 offsets relative to itself (position-independent) followed by one stub per target.
  Used from 4 non-default entries (`W2PY_JT`, 0 = off). The indirect `jmp` needs `endbr64` at the
  stubs once CET IBT is enforced (RISKS.md, R2).
* **pyc**: dispatch is no longer the cost. Python has no goto, so a `switch` compiled to nested blocks
  leaves through the `_br` flag: after the dispatch every one of the 32 block levels runs two tests
  (`if _br == d` and `if not _br`), ~64 per operation against 5 for the tree. The fix is structural:
  recognise the switch idiom (a `br_table` to the immediately enclosing blocks whose case segments end
  in an unconditional branch) and emit each case body at the leaf of the tree, with no flags; or, more
  cheaply, number labels so that one test `if _br <= d` replaces the two. Not done. (`W2PY_BT`: tree
  above this many runs, 0 = off.)
  Taken up by [S0010](specs/S0010-pyc-branch-emission.md) (approved 2026-11-04; step 0 below, "`pyc`: `_br`
  ladders (S0010 step 0)": the switch VM ×2.2-2.5 on CPython with the experiment's pass).

## meld on the PoC (a real 1.7 MB Rust program)

meld 0.66.0 (pulseengine, Apache-2.0), `meld-core` built for `wasm32-unknown-unknown` with
`opt-level="z"`, LTO, behind a ~40-line wrapper (no imports). Task: fuse the `wasm32-wasip2` build of
meld itself (a 2.9 MB component) into a core module. Same Xeon 2.1 GHz cloud machine, one session.

| run | translate | load + `compile()` | fuse | output |
|---|---|---|---|---|
| wasmtime-py (Cranelift) | — | — | 1.05 s | 2 834 770 bytes, the reference |
| meld p1 CLI under wasmtime (WASI) | — | — | 1.09 s | 2 841 680 bytes (attestation with a wall-clock timestamp) |
| PoC `pyc`, PyPy 7.3.19 | 8.7 s (CPython) | 8.2 s | **44 s** | byte-identical to the reference |
| PoC `pyc`, CPython 3.13 | 8.7 s | 6.1 s | **253 s** | byte-identical to the reference |

The module: 4 336 functions, 1 267 `call_indirect`, `memory.copy` ×940, `memory.fill` ×16, no SIMD,
no multi-value, no `trunc_sat`; translated to 13.6 MB of Python source. The PoC JIT cannot run it yet
(no bulk memory, `memory.grow`, full i64). The fused result has one memory and 38 `wasi:*@0.2.9`
imports. Wrapper and how to reproduce: `poc/bench/meld/`.

## Compile time on large modules

`poc/bench/compile/jit_compile_time.py`: code generation only. The PoC JIT does not cover every opcode
yet (missing: `call_indirect`, i64 arithmetic and conversions, bulk memory, …); functions it cannot
compile are replaced by a trap stub and counted, and the full time is **projected** from the covered
functions by body bytes — an estimate, weakest for QuickJS (10 % covered). Modules from
natify-sh/py-wasmext (`dev` branch) and meld (above). CPython 3.13 and PyPy 7.3.19, Xeon 2.1 GHz,
2 cores, one session. wasmtime-py's Cranelift compiles functions in parallel on both cores.

| module | wasm | JIT covered | **PoC JIT**, CPython (projected) | PoC JIT, PyPy (projected) | wasmtime Cranelift | `pyc`: translate + `compile()` |
|---|---|---|---|---|---|---|
| CoreMark | 19 KB | 100 % | 0.03 s (measured) | — | — | — |
| Lua 5.4 | 321 KB | 54 % | 0.37–0.44 s | 1.54 s | 0.25 s | 0.40 + 1.60 s |
| QuickJS | 1.1 MB | 10 % | 1.4–1.6 s | 2.75 s | 0.58 s | 1.47 + 4.22 s |
| wat2wasm (wabt) | 1.26 MB | 32 % | 0.74–0.78 s | 1.14 s | 0.49 s | 0.80 + 0.97 s |
| wasm2c (wabt) | 1.25 MB | 27 % | 0.66 s | — | — | — |
| meld-core | 1.7 MB | 31 % | 2.07 s | 1.66 s | 0.96 s | 1.98 + 6.49 s |
| CPython 3.13 (WASI, brettcannon/cpython-wasi-build v3.13.0) | 28 MB file, 4.1 MB code, 9 752 functions | 72 % | 5.06 s | — | 3.11 s | 6.6 s, then **fails**: 742 nested blocks > CPython's 100 indentation levels (LESSONS.md 22) |

* The single-pass JIT in Python generates code at **~600–840 KB of wasm per second** — about 1.5–2.5×
  the wall time of Cranelift on two cores. A megabyte-sized module costs ~1–2 s on first load; from the
  cache it is a file read and an `mmap`.
* The JIT rate holds on the largest module (CPython: ~800 KB of code bodies per second, 6.7 MB of
  x86-64 for the covered 72 %).
* PyPy does not help the compiler (warm-up dominates; only the largest module gains).
* `pyc` is dominated by CPython's own `compile()` of the generated source (up to 6.5 s): caching the
  marshalled code object matters more for `pyc` than for the JIT.
* Not yet measured: the full JIT (more opcodes, bounds-check elimination) may be slower per byte;
  **lazy compilation** (a function compiled on its first call, as V8 does with Liftoff) would make the
  first-load cost proportional to the code actually used — ROADMAP.md, open question 13.

## WAMR (iwasm) next to the PoC

`poc/bench/wamr/` (a minimal C host over `libiwasm`). WAMR 2.4.3 runtime for AOT (an `.aot` made by
`wamrc` 2.4.3 is refused by a runtime built from WAMR `main`: "unknown binary version"); fast
interpreter and Fast JIT from WAMR `main` (f8ed1f4). Same Xeon 2.1 GHz cloud machine, one session;
CoreMark passes its self-check in every row.

| engine | CoreMark it/s | switch VM, M ops/s | what it needs at run time |
|---|---|---|---|
| **iwasm AOT** (`wamrc` = LLVM, ahead of time) | **26 016 – 26 349** | **595 – 617** | `libiwasm` 134–244 KB AOT-only (x86-64, stripped) + an `.aot` per module × target × WAMR version |
| wasmtime (Cranelift) | 21 104 | 419 | a 29.7 MB library |
| **PoC JIT (`w2jit2`)** | **16 896** | **406** | the Python standard library |
| iwasm Fast JIT (x86-64 only) | 15 550 | 368 | `libiwasm` with Fast JIT |
| iwasm fast interpreter | 2 410 | 43 | `libiwasm` |

WAMR runtime sizes (x86-64 Linux, `MinSizeRel`, stripped; the CLI shows what a linked program keeps,
the `.so` is the whole archive): AOT only 134 KB CLI / 244 KB `.so`; + WASI 223 / 364 KB; + fast
interpreter 307 / 461 KB; + SIMD 356 / 506 KB.

* LLVM ahead of time beats Cranelift by ~25 % on CoreMark and ~45 % on the switch VM.
* The PoC JIT is ahead of WAMR's Fast JIT — the same class of compiler, written in C — on both.
* WAMR's fast interpreter runs at wasm3's speed (2 433 it/s, earlier table).

## Guard pages in the JIT (`poc/w2jit_guard.py`)

Same session, CoreMark it/s, alternating runs:

| engine | runs | vs wasmtime |
|---|---|---|
| wasmtime, guard pages (default) | 20 246 / 20 247 / 20 787 / 21 218 | 100 % |
| wasmtime, `signals_based_traps=False` (explicit checks) | 16 372 / 17 922 | 81–89 % |
| **PoC JIT, guard pages** (JIT-emitted SIGSEGV handler) | 18 349 / 19 989 / 19 221 / 18 923 / 19 279 | **~91 %** |
| PoC JIT, explicit checks | 15 252 / 15 581 / 15 981 / 16 084 / 16 636 | ~78 % |

Machine code 39 357 → 30 403 bytes. The switch VM (not memory-bound) does not change (397 vs 397–447
M ops/s, wasmtime 432–485). With explicit checks on both sides the PoC JIT and Cranelift are level:
the gap was the bounds checks, not the code.

**Package `jit-x86_64`, S0006 step 1** (`WABOROS_JIT_BOUNDS=guard` vs `explicit`, then the default):
2026-11-02, Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17, `uv run python
tools/run_coremark_jit.py poc/in/core.wasm`, 7 pairs alternated in one session, every run
"Correct operation validated". Another agent's spec run shared the machine during part of the
session (load average ~2.5), so treat the spread with care.

| mode | runs (it/s) | median | mean |
|---|---|---|---|
| explicit | 13 879 / 13 854 / 13 924 / 13 979 / 14 507 / 14 322 / 13 540 | 13 924 | 14 001 |
| guard | 16 088 / 15 773 / 16 194 / 15 912 / 15 613 / 16 202 / 13 985 | 15 912 | 15 681 |

Guard **+14.3 %** (median; mean +12.0 %; per pair +3.3 to +16.3 %), above S0006's +7.5 % from the
drafter's session: the gain depends on the session and the machine. Code 45 055 → 36 058 bytes
(−20.0 %), 669 fault points (the fault map, 8 bytes each).

**Guard vs explicit, quiet machine (the D44 switch).** 2026-11-02 15:17–15:24 UTC, the same Intel
Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17, one benchmark process at a time, load average 0.53 at
the start and 1.00 at the end. CoreMark: `tools/run_coremark_jit.py poc/in/core.wasm`, 9 pairs
alternated (explicit first in each), the mode set by `WABOROS_JIT_BOUNDS`, every run "Correct
operation validated". Raw log: the session's `session.log` (scratchpad, not kept in the repository).

| mode | runs (it/s) | median | mean |
|---|---|---|---|
| explicit | 15 581 / 15 324 / 15 742 / 15 072 / 14 183 / 14 702 / 13 486 / 14 825 / 13 240 | 14 824.7 | 14 683.9 |
| guard | 16 265 / 17 721 / 16 331 / 15 879 / 16 211 / 17 091 / 15 486 / 14 412 / 15 407 | 16 211.4 | 16 089.4 |

Guard **+9.35 %** (median; mean +9.57 %). The ranges overlap and pair 8 goes the other way, but
eight pairs of nine favour guard. SIMD benchmark (`tools/run_simd_bench.py --targets jit-x86_64
--rounds 5`, three alternated rounds per mode, median of the three; µs per iteration, explicit →
guard): scalar builds addsat 7.92 → 6.67 (+18.7 %), scan 3.30 → 2.72 (+21.3 %), nearest 1.84 →
1.58 (+16.5 %), matmul 4.14 → 3.74 (+10.7 %), dot and swizzle 0–3 %; SIMD builds addsat 0.51 →
0.43 and nearest 0.63 → 0.56, the others 0–3 %, scan 0.70 → 0.73 (−4.1 %, noise). The corpus of
real libraries was measured too, but its sub-µs rows spread 2× between rounds: not a basis. This
measurement is the condition D44 named for making `auto` (guard on verified rows) the default.

**Checked stores in guard mode (rejected alternative; D45, LESSONS 50).** A prototype in which a
store of 2 bytes or more keeps its explicit check in guard mode, because a straddling store may
write part of itself before the fault under QEMU. The maintainer rejected it (D45): stores stay
fault points, as in Wasmtime, so the guard code in use is *old guard* below.
2026-11-02 16:52–17:16 UTC, the same Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17, one
benchmark process at a time, load average 0.4–1.0. Compared: *old guard* (every access unchecked,
the code of the D44 switch, from a worktree; the code in use), *new guard* (checked stores, rejected),
*explicit*. CoreMark:
`tools/run_coremark_jit.py poc/in/core.wasm`, alternated with the order rotated each round, every
run "Correct operation validated". Code: explicit 45 055 bytes; old guard 36 058 (−20.0 %, 669
fault points); new guard 38 457 (−14.6 %, 493 fault points).

| session | mode | runs (it/s) | median | vs explicit (median / mean) |
|---|---|---|---|---|
| 1 (9 rounds) | old guard | 16 898 / 15 862 / 14 738 / 16 147 / 15 727 / 15 900 / 15 229 / 16 547 / 16 028 | 15 899.5 | +9.8 % / +11.0 % |
| 1 | new guard | 15 528 / 15 733 / 15 421 / 14 911 / 14 492 / 15 396 / 14 947 / 16 163 / 14 854 | 15 396.5 | +6.3 % / +6.6 % |
| 1 | explicit | 14 773 / 14 542 / 14 288 / 14 013 / 14 481 / 13 098 / 14 753 / 14 601 / 14 334 | 14 481.2 | — |
| 2 (9 rounds) | old guard | 15 268 / 16 116 / 16 555 / 17 313 / 16 771 / 15 883 / 15 013 / 15 205 / 15 341 | 15 883.1 | +6.7 % / +7.0 % |
| 2 | new guard | 15 245 / 14 302 / 16 801 / 16 480 / 15 563 / 15 562 / 14 942 / 14 451 / 16 207 | 15 561.8 | +4.5 % / +4.1 % |
| 2 | probe (not adopted) | 15 023 / 15 210 / 15 101 / 16 569 / 15 310 / 15 860 / 15 579 / 13 642 / 15 005 | 15 210.3 | +2.1 % / +2.4 % |
| 2 | explicit | 15 175 / 13 869 / 13 662 / 15 768 / 16 221 / 14 578 / 15 084 / 14 781 / 14 893 | 14 893.1 | — |

Checked stores cost **2–3 %** of CoreMark against the old guard code (median −3.2 % and −2.0 %;
new below old in 8 and 7 rounds of 9); with them guard would lead explicit by **+4.5 to +6.3 %**
(median), down from +6.7 to +9.8 % in the same sessions. *Probe* is a scratch prototype of the
cheaper-looking alternative: no check, a 1-byte read of the store's last byte (`cmp byte
[addr+n-1], 0`) as the fault point before the store, the store itself unmarked (Wasmtime's open
PR 8221 does the same with a full-size load). It was no faster than the check (median −2.3 %
against new guard, 4 rounds of 9 ahead), so it was not adopted.

SIMD benchmark: `tools/run_simd_bench.py --targets jit-x86_64 --rounds 5` per run, 3 and then 9
alternated runs per mode (rotated order). The runs spread up to 2× within one mode (bimodal: e.g.
explicit scalar addsat 7.5–13.7 µs), so the medians are noise; the table gives the **minimum** over
the 9 runs (µs per iteration; the 3-run session agrees within a few percent).

| build | kernel | explicit | old guard | new guard | new vs old |
|---|---|---|---|---|---|
| scalar | addsat | 7.52 | 5.80 | 5.88 | −1.4 % |
| scalar | dot | 2.87 | 2.89 | 2.84 | +1.8 % |
| scalar | scan | 3.16 | 2.57 | 2.57 | 0 % |
| scalar | matmul | 3.89 | 3.53 | 3.62 | −2.5 % |
| scalar | swizzle | 4.78 | 3.99 | 4.51 | −11.5 % |
| scalar | nearest | 1.81 | 1.51 | 1.64 | −7.9 % |
| simd | addsat | 0.47 | 0.38 | 0.39 | −2.6 % |
| simd | dot | 1.06 | 1.04 | 1.04 | 0 % |
| simd | scan | 0.65 | 0.63 | 0.63 | 0 % |
| simd | matmul | 2.21 | 2.18 | 2.20 | −0.9 % |
| simd | swizzle | 6.80 | 6.64 | 6.68 | −0.6 % |
| simd | nearest | 0.60 | 0.53 | 0.56 | −5.4 % |

With checked stores, load-bound kernels keep their gain (scalar addsat and scan +23–28 % over explicit). Store-heavy
ones lose part of it: scalar swizzle drops from +20 % to +6 % over explicit, and nearest from +20 %
to +10 %. Raw logs: the session's `bench.log`, `bench2.log`, `simd.log` and `simd9.log`
(scratchpad, not kept in the repository).

**Package `jit-aarch64`, S0006 step 2: code size, no speed claim.** 2026-11-02, `poc/in/core.wasm`
compiled by `jit-aarch64` (cross-compiled on the Intel Xeon host; the D35 lists show that QEMU on
arm64 gives the same code), `WABOROS_JIT_BOUNDS=explicit` vs `=guard`: code 37 372 → 29 284 bytes
(−21.6 %), 669 fault points (the fault map, 8 bytes each). The emitted fault handler is 304 bytes
(x86-64: 324). CoreMark under QEMU 8.2.2 user mode (`python3 tools/run_arm64.py
tools/run_coremark_jit.py poc/in/core.wasm --target jit-aarch64`, one run per mode): "Correct operation
validated" in both modes. The it/s (guard 3 606, explicit 2 154) come from TCG emulation and are not a
measurement of either mode.

**Package `jit-aarch64`, guard pages against explicit checks, native.** 2026-11-03, the Linux `arm64`
job of `ci` (GitHub `ubuntu-24.04-arm` runner, CPython 3.13, CI run 41711993940), `tools/run_coremark_jit.py
poc/in/core.wasm --target jit-aarch64`, modes alternated, two runs each, both "Correct operation
validated": guard 19 465 and 19 430 it/s, explicit 17 463 and 17 447 it/s; guard +11.4 % (median of
each mode; the runs of a mode differ by less than 0.2 %). A shared CI runner, not a quiet machine; the
gap is larger than on x86-64 (+9.35 %, step 1) and supports `auto` giving guard pages on aarch64.

## `wasm-opt -O3` (binaryen 125) on CoreMark

`wasm-opt --enable-nontrapping-float-to-int --enable-sign-ext --enable-mutable-globals -O3`: 29 → 10
functions (inlining), 8 527 → 8 097 instructions, 19.5 → 18.0 KB. Pairs in one session (it/s):

| engine | baseline | `-O3` | change |
|---|---|---|---|
| iwasm AOT | 24 472 | 23 405 | −4 % |
| wasmtime | 20 710 | 20 950 | +1 % |
| PoC JIT v2 | 16 780 | 16 477 | −2 % (`-Oz` +4 %, `-O4` −7 %) |
| iwasm Fast JIT | 13 540 | 13 213 | −2 % |
| PoC `pyc`, PyPy | 3 140 | 3 094–3 116 | −1 % |
| w2luajit, LuaJIT | 2 645 | 2 678 | +1 % |
| wasm3 | 2 479 | 2 306 | −7 % |
| iwasm fast interpreter | 2 256 | 2 066 | −8 % |
| w2lua, Lua 5.4 | 366 | 428 | +17 % |
| PoC `pyc`, CPython | 139 | 132 | −5 % |
| PoC, MicroPython | 82 | 83 | +1 % |

## Precompiled Lua

w2lua output loaded as source or as `string.dump` bytecode (stripped) inside lupa: load 2.4–2.9 ms →
0.1–0.2 ms (Lua 5.4, 130 → 76 KB), 1.8–2.6 → 0.0–0.1 ms (LuaJIT, 109 → 48 KB); CoreMark unchanged
(Lua 5.4 416–456, LuaJIT 2 547–2 754 it/s).

## `pyc` in the package vs the PoC (phase 0 port)

* Date: 2026-10-30 · commit: the "port PoC front end and pyc" step on `phase0-skeleton` · machine:
  Intel Xeon @ 2.10 GHz, 4 cores (`nproc`) · CPython 3.13.17.
* Commands: `uv run python tools/run_coremark_pyc.py poc/in/core.wasm` vs
  `cd poc && python3 w2py.py in/core.wasm out/core.py && python3 run_pyc.py out/core.pyc`.
* Result (CoreMark it/s, self-check passed, runs alternated): package 90.3, 96.1, 96.0, 98.5, 95.9,
  97.1, 99.7; PoC 99.6, 100.3, 91.0, 96.4, 95.4, 94.3, 101.7. Medians ≈ 97 / 96: same within noise
  (±5 it/s on this machine).
* Conditions: helpers imported from `waboros.targets.pyc.runtime` (D18) instead of pasted into the
  generated module; no measurable cost.

## `pyc`: checked `call_indirect` (table bounds, null, signature)

* Date: 2026-10-30 · machine: Intel Xeon @ 2.10 GHz, 4 cores · CPython 3.13.17 · command:
  `tools/run_coremark_pyc.py poc/in/core.wasm`, HEAD (unchecked) vs the change, from a worktree, alternated.
* Result (it/s): implementer 89.8 / 85.4, 92.9 / 90.4; orchestrator 90.4 / 95.7, 82.9 / 90.8,
  83.7 / 90.6 (HEAD / new). The two series disagree in sign; the run order (HEAD first) and a
  ±5 % noise dominate. Conclusion: no cost measurable on this machine; the check is required by the
  spec (BAD_SIGNATURE, INDIRECT_CALL_TO_NULL, TABLE_OUT_OF_BOUNDS) regardless.

## SIMD benchmark (S0005, `poc/bench/simd/`)

Six kernels in `poc/bench/simd/kernels.c` (u8 saturating add over 4 096 bytes, f32 dot product of 1 024,
i8 scan with `eq` + `bitmask`, 4×4 f32 matrix multiply ×64, byte table lookup with `swizzle` over
4 096 bytes, `f32x4.nearest` over 1 024 with ties), each built twice by `poc/bench/simd/build.sh`:
`clang --target=wasm32 -O3 -nostdlib` (Ubuntu clang 18.1.3, wasm-ld 18) without and with `-msimd128`;
the SIMD build uses `wasm_simd128.h` intrinsics, the scalar one plain loops. Runner:
`uv run python tools/run_simd_bench.py --rounds 5` (the package API for `pyc` and `jit-x86_64`,
wasmtime-py 50.0.1 for Wasmtime); `--ops` lists the v128 operators. Every kernel's checksum is equal on
`pyc`, `jit-x86_64` and Wasmtime for both builds (the runner fails otherwise), and on `jit-aarch64`
under QEMU (`python3 tools/run_arm64.py tools/run_simd_bench.py --targets jit-aarch64,wasmtime,pyc
--rounds 1`; its timings are meaningless and not listed).

Conditions: 2026-11-02, the machine above, CPython 3.13.17, one session; every configuration run once
per round, 5 rounds alternated, median. Microseconds per kernel iteration (one pass over the buffers;
`pyc` ran 5 iterations per call, the others 2 000). The checksum is computed once per call.

| kernel | pyc scalar | pyc SIMD | jit-x86_64 scalar | jit-x86_64 SIMD | Wasmtime scalar | Wasmtime SIMD |
|---|---|---|---|---|---|---|
| u8 `add_sat` | 1 381 | 1 412 | 7.26 | 0.45 | 2.87 | 0.18 |
| f32 dot | 1 006 | 2 792 | 2.87 | 1.49 | 0.74 | 0.18 |
| i8 scan (`eq`+`bitmask`) | 462 | 1 360 | 3.04 | 3.85 | 2.02 | 0.16 |
| 4×4 matmul ×64 | 2 505 | 9 986 | 3.96 | 12.06 | 1.39 | 0.40 |
| `swizzle` lookup | 1 048 | 639 | 4.62 | 6.74 | 2.56 | 0.16 |
| `f32x4.nearest` | 1 208 | 2 473 | 1.87 | 0.59 | 0.52 | 0.16 |

Speed-up of the SIMD build over the scalar build (scalar time / SIMD time):

| kernel | pyc | jit-x86_64 | Wasmtime |
|---|---|---|---|
| u8 `add_sat` | 0.98 | 16.1 | 15.9 |
| f32 dot | 0.36 | 1.9 | 4.1 |
| i8 scan | 0.34 | 0.79 | 12.6 |
| matmul | 0.25 | 0.33 | 3.5 |
| `swizzle` | 1.64 | 0.69 | 16.0 |
| `nearest` | 0.49 | 3.2 | 3.3 |

SIMD instructions in the SIMD build (`--ops`; the scalar build has none): `add_sat` 8
(`i8x16.add_sat_u`, `v128.load`, `v128.store`); dot 21 (`f32x4.add`, `f32x4.mul`,
`f32x4.extract_lane`, `v128.load`, `v128.const`); scan 7 (`i8x16.eq`, `i8x16.bitmask`,
`v128.load8_splat`, `v128.load`); matmul 52 (`f32x4.add`, `f32x4.mul`, `v128.load32_splat`,
`v128.load`, `v128.store`); `swizzle` 13 (`i8x16.swizzle`, `v128.load`, `v128.store`); `nearest` 57
(`f32x4.nearest`, `i8x16.shuffle`, `f32x4.convert_i32x4_s`, `i32x4.trunc_sat_f32x4_s`,
`i32x4.add`, `i32x4.mul`, `i32x4.extract_lane`, `v128.load`, `v128.store`, `v128.const`).

Reading: `pyc` SIMD is slower than scalar on four of six kernels, as expected (a lane operation through
`struct`); it wins only on `swizzle` (1.6×) and ties on `add_sat`.
`jit-x86_64` SIMD is 16× faster than its scalar build on `add_sat` (as fast as ~2.5× Wasmtime's SIMD
time), but slower than its scalar build on scan, matmul and `swizzle`, and 24–42× behind Wasmtime's
SIMD on those (scan 24×, matmul 30×, `swizzle` 42×). The scalar builds on `jit-x86_64` are 1.5–3.9×
behind Wasmtime's scalar builds. Per v128 operator in the hot loop: `add_sat` ≈ 1.8 ns per
vector (3 operators), matmul ≈ 3 ns per operator, scan ≈ 15 ns per vector, `swizzle` ≈ 26 ns per vector.
CoreMark is not affected (no `src/` change in this step).

### Why `jit-x86_64` SIMD is slower than scalar on some kernels (investigation, 2026-11-02)

Method: hot-loop disassembly (`WABOROS_JIT_DUMP` + `objdump`), instruction counts per category, and
controlled experiments. The experiments were patches to the code generator that were never committed;
every experiment's checksums equal the baseline's. Wasmtime's disassembly comes from the ELF of
`Module.serialize()`. Conditions: the tip before the rename (the code is identical after it), 7 alternated
rounds, median, one session, microseconds per inner iteration (a separate session from the table above,
so the `base` column differs from it a little).

Experiments: `m` = v128 local get/set and constants by one 16-byte `movups`, splat built in xmm (`movq` +
`punpcklqdq`); `p` = skip a slot reload right after a store to it (a stand-in for a vector `tos`); `b` / `B` =
no bounds check on v128 accesses / on all accesses; `s` = `swizzle` by `paddusb 0x70` + `pshufb` (x86-64-v2);
`r` = `nearest` by `roundps` (v2); `c` = `popcnt` (v2). Letters combine (`mpsrc` = m+p+s+r+c).

| kernel | scalar | base | m | ms | mc | mr | mp | mps | mpsrc | mpsrcb | mpsrcB | Wasmtime |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| addsat | 7.78 | 0.49 | 0.45 | 0.46 | 0.56 | 0.46 | 0.47 | 0.47 | 0.53 | 0.39 | 0.40 | 0.31 |
| dot | 3.15 | 1.54 | 1.11 | 1.21 | 1.12 | 1.10 | 0.93 | 0.92 | 0.91 | 0.90 | 0.98 | 0.27 |
| scan | 3.20 | 4.01 | 0.72 | 0.79 | 0.45 | 0.67 | 0.62 | 0.62 | 0.49 | 0.39 | 0.48 | 0.22 |
| matmul | 4.22 | 12.03 | 2.25 | 2.20 | 2.19 | 2.19 | 2.17 | 2.20 | 2.19 | 2.23 | 2.22 | 0.48 |
| swizzle | 4.60 | 6.78 | 6.82 | 0.52 | 6.75 | 6.77 | 6.83 | 0.50 | 0.52 | 0.50 | 0.50 | 0.23 |
| nearest | 1.83 | 0.61 | 0.61 | 0.60 | 0.60 | 0.36 | 0.68 | 0.73 | 0.33 | 0.30 | 0.29 | 0.19 |

Instructions per inner iteration, base -> m -> mpsrc: scan 77 -> 73 -> 43; matmul 427 -> 411 -> 407
(slot moves 192, operators 60, memory 24, bounds checks 72, scalar 78); `swizzle` 483 -> 475 -> 115
(the scalar part is 414 = 16 lanes x 6); dot 114 -> 110 -> 109; `add_sat` 65; `nearest` 162 -> 162 -> 86.

Cause: store-to-load forwarding failures. A v128 is written as two 8-byte stores (`get_local`/`set_local` in
`common/simd.py` through two `b.move` of 64-bit halves; constant pairs from `_pair`; splat and `load_splat`:
`imul` then two `mov [slot]`) or as 16 byte stores (the `swizzle` scratch), then read back by one 16-byte
`movups`. Per iteration: matmul 28 such pairs, scan 2, `swizzle` 4, dot 1. With 16-byte moves matmul goes
427 -> 411 instructions and runs 5.4x faster, so the cost is the forwarding stall, not the instruction count.

Ranking by gain per complexity (the investigation's, data not a decision):

1. 16-byte v128 moves in the core and splat in xmm: matmul 5.4x, scan 5.6x, dot 1.4x; matmul and scan then
   beat their scalar builds. About 40-60 lines and one Backend method (a 16-byte slot move / constant write):
   a D39 amendment; no ABI, artifact or ISA change.
2. An x86-64-v2 variant (D42): `swizzle` 13x, `nearest` 1.7x, scan 1.6x on top of 1. Needs its own spec; opt-in.
3. A vector `tos` (S0005 Q3): the proxy `p` gives 0-16 % on top of 1. High complexity, low gain.
4. Bounds checks: 0-20 %; guard pages (D29).
5. The remaining 2-5x to Wasmtime: Wasmtime compiles for the host ISA (AVX/AVX2, `popcnt`, `vpshufb`), has no
   bounds checks (guard pages) and keeps values in xmm registers (dot's accumulator, matmul's `b0`..`b3`):
   register allocation, a design topic of its own.

Open: aarch64 likely has the same pattern (two `str x`, then `ldr q`); unmeasured (QEMU only). Flush and
branch moves still move v128 halves.

### After the 16-byte move fix (2026-11-02)

The fix (S0005, the D39 amendment `move_v128`; LESSONS 44): v128 locals, constants and `select` move as one
16-byte access on both JITs; on `jit-x86_64` splat, `load*_splat`, `load*_zero` and `v128.not` are built in xmm0
and written by one `movups`; on `jit-aarch64` `load*_zero` by `fmov d0` + `str q0`. The `swizzle` scratch is
unchanged (its fix is the v2 `pshufb`, D42), so `swizzle` stays slower than scalar.

Conditions: 2026-11-02, the machine above (4 cores), CPython 3.13.17, one session. `uv run python
tools/run_simd_bench.py --targets jit-x86_64,wasmtime --rounds 5`, three runs of the code before the step (a
worktree of its parent, `PYTHONPATH`) alternated with three runs after it; each run is the median of 5
alternated rounds, the table the median of the three runs. Microseconds per kernel iteration. All checksums OK
in every run; the full runner (`pyc` included) also OK after.

| kernel | jit-x86_64 scalar | jit-x86_64 SIMD before | jit-x86_64 SIMD after | SIMD over scalar, after | Wasmtime SIMD |
|---|---|---|---|---|---|
| u8 `add_sat` | 7.46 | 0.47 | 0.45 | 16.6 | 0.19 |
| f32 dot | 2.87 | 1.49 | 1.03 | 2.8 | 0.18 |
| i8 scan | 3.08 | 3.81 | 0.64 | 4.8 | 0.16 |
| 4×4 matmul ×64 | 3.87 | 12.10 | 2.17 | 1.8 | 0.40 |
| `swizzle` lookup | 4.68 | 6.72 | 6.66 | 0.70 | 0.17 |
| `f32x4.nearest` | 1.80 | 0.63 | 0.59 | 3.1 | 0.14 |

(The scalar and Wasmtime columns: the median of all six runs; the scalar build has no v128 and its code is
byte-identical before and after.) Matmul is 5.6× and scan 6.0× faster, as the experiment `m` predicted
(2.25, 0.72); both now beat their scalar builds. CoreMark on `jit-x86_64`: code byte-identical (D35 lists),
validated before and after (13 434 / 15 734 before, 13 826 / 14 251 after, alternated: noise).

## Scalar code generation (S0007)

One row per step of [S0007](specs/S0007-scalar-codegen.md), each against the commit before it, alternated in
the same session.

### Step 1: results straight to slots 0..m (2026-11-02)

The change: at a function's `end` and at `return`, the results are moved straight into slots 0..m (a result
in `tos` is one store instead of a store, a load and a store through `rcx`); the entries below them are no
longer flushed. Conditions: 2026-11-02 17:58–18:14 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17,
wasmtime-py 50.0.1, `jit-x86_64` in its default bounds mode (guard, D44), one benchmark process at a time,
load average 0.5–0.8. Baseline: HEAD (`git archive` into a scratch directory, `PYTHONPATH`), alternated run
by run with the step's code.

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| calls, `leaf` (ns per call) | 5 runs × 11 rounds | 2.24 | 2.15 | −4 % |
| calls, `leaf` | 8 runs × 21 rounds | 2.30 | 2.16 | −6 % |
| calls, `fib(27)` (ns per call) | 5 runs × 11 rounds | 3.14 (3.05–3.19) | 2.56 (2.51–2.67) | −18 % |
| calls, `fib(27)` | 8 runs × 21 rounds | 3.22 (3.09–3.72) | 2.60 (2.51–2.78) | −19 % |
| CoreMark (it/s) | 5 | 16 694 (16 458–17 222) | 16 849 (16 469–17 259) | +0.9 % (noise) |

Calls: `tools/run_calls_bench.py`, the median over runs of each run's median; `leaf` was faster after in 12
of the 13 alternated pairs (its run medians overlap: 2.19–2.95 before, 2.08–2.57 after), `fib` in all 13
with no overlap. Wasmtime in the same runs: `leaf` 1.39, `fib` 2.64 ns per call. CoreMark: `tools/
run_coremark_jit.py poc/in/core.wasm`, every run "Correct operation validated"; code 36 058 → 35 788 bytes
(aarch64 39 152 → 38 960).

Scalar kernels (`tools/run_simd_bench.py --targets jit-x86_64 --rounds 5`, 8 alternated runs, median µs per
iteration of the scalar build): addsat 5.82 → 5.94, dot 2.89 → 2.88, scan 2.70 → 2.65, matmul 3.65 → 3.62,
nearest 1.56 → 1.54 (noise), **swizzle 4.09 → 4.49**. Swizzle's code differs only in its return, which runs
once per 2 000 iterations; the other functions' returns shrink, so its loop moves by 66 bytes. A control
(8 alternated runs of four builds) settles it: before 4.09, after 4.61, after with 66 bytes of padding at the
start of the module (swizzle at the baseline's offset) 4.14, after with 2 bytes (its offset ≡ the baseline's
mod 64) 4.06. The loss is code placement, not the change (LESSONS 51).

Corpus (`tools/run_corpus.py --targets jit-x86_64`, 2 alternated runs of 3 rounds each, same session): results
equal; every case within the spread of the two baseline runs (for example x25519 143.4 → 141.9–147.0 µs,
sha256 4096B 42.6 → 41.1–41.9, deflate 8K 430.3–438.2 → 418.7–450.7).

### Step 2: add/sub as one `lea` (L) (2026-11-02)

Reverted 2026-11-04: under the placement control L gave no gain once K was in ("Steps 2 (L) and 3 (K)
re-measured under the placement control", below).

The change (`jit-x86_64` only): `binop` add/sub of a register `x` other than the destination and an immediate
that fits a sign-extended disp32 at the operand's width, or add of two registers, is one `lea` instead of
`mov` + `add`/`sub` (for example `lea eax, [rbx-0x1]`). aarch64 code is unchanged (its `jit_dump` list is
identical to the baseline's); on x86-64, 61 modules change (CoreMark included), exactly the modules where
`binop` takes the new path. Conditions: 2026-11-02 18:39–18:50 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM,
CPython 3.13.17, `jit-x86_64` in its default bounds mode (guard, D44), one benchmark process at a time, load
average 0.5–1.0. Baseline: HEAD (`git archive` into a scratch directory, `PYTHONPATH`), alternated run by run
with the step's code.

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| CoreMark (it/s) | 8 pairs | 16 250 (14 623–16 989) | 16 610 (16 313–16 818) | +2.2 % (within the spread) |
| scalar `addsat` (µs per iteration) | 16 pairs × 5 rounds | 5.94 | 5.27 | −11 %, faster in 15 of 16 pairs |
| scalar `scan` | 16 pairs | 2.64 | 2.38 | −10 %, 14 of 16 |
| scalar `nearest` | 16 pairs | 1.55 | 1.46 | −6 %, 12 of 16 |
| scalar `dot`, `matmul` | 16 pairs | 2.91, 3.64 | 2.90, 3.62 | noise |
| scalar `swizzle` | 16 pairs | 4.54 | 3.15 | code placement (below) |
| calls, `leaf` (ns per call) | 16 pairs × 11 rounds | 2.17 | 2.12 | noise |
| calls, `fib(27)` | 16 pairs × 11 rounds | 2.65 | 2.79 | code placement (below) |

Padding control (LESSONS 51): both trees were built with 0, 8, …, 56 bytes of `int3` before the first function
(a scratch patch), alternated, 3 runs per pad. `addsat` after the change is faster at every pad (5.04–5.30 µs
against 5.91–8.64); `scan` (2.26–2.39 against 2.59–2.65) and `nearest` (1.38–1.45 against 1.53–1.58) at 7 of 8
pads. `swizzle` spans 3.82–4.78 before and 3.16–4.56 after, so its gain is placement and is not claimed. `fib`'s
code changes only in two `lea`s, each 1 byte shorter, and it starts 3 bytes earlier. With 3 bytes of padding
(fib back at the baseline's offset), 16 alternated triples gave base 2.60, after 2.75, after+3 2.61: the loss is
placement. JCC erratum check (the code area is page-aligned, so module offsets mod
32 are absolute): in the slow build fib's return `jmp` (run on every call) spans 0x19d–0x1a2, crossing a 32-byte
boundary. In the padded build, as fast as the baseline, it spans 0x1a0–0x1a5. That `jmp` is the only
difference between those two builds: the two `test`+`jne` status checks after the calls cross a boundary in
both, and in neither of them in the baseline. So the padded build has two crossings more than the baseline
and is just as fast; the erratum explains `fib` at most in part. For `swizzle` (ROADMAP, "Code placement", first check), the
inner loop's back edge does not cross a boundary in the slow baseline build (0x2ec7–0x2ed0), but it does in the
fast build after the change (0x2e1c–0x2e25). Both inner loops have three crossing branches. So the back edge
alone does not explain swizzle.

Corpus (`tools/run_corpus.py --targets jit-x86_64`, 2 sets of 4 alternated pairs, 3 rounds each): results equal
in all 16 runs. No case is slower than the baseline beyond the spread. Medians move both ways between the two
sets (for example `inflate 8K` −14 % then +11 %; x25519 #0 −6 % then −5 %), and some runs of both trees are
disturbed by about 2×, so the corpus does not show a change. CoreMark: every run "Correct operation validated".

### Step 1b: a block that ends the function writes its results to slots 0..m (2026-11-02; dropped)

Not merged: no gain beyond code placement (S0007's rule); the numbers are kept for a revisit after
the code-placement work (ROADMAP).

The change (core, both JITs): a block, `if` with `else` or loop at stack height 0 whose `end` only `end`s follow
(its parent the function or such a block) has its results moved straight into slots 0..m, as a return does.
`fib`'s two arms each lose a load and a store (`mov [r12+8],rax; mov rcx,[r12+8]; mov [r12],rcx` becomes
`mov [r12],rax`). 29 spec modules change on each target. CoreMark, the scalar and SIMD kernels and the corpus
compile to byte-identical code on both targets, so their speed cannot change. Conditions: 2026-11-02
19:20–19:25 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17, `jit-x86_64` in its default bounds mode
(guard, D44), one benchmark process at a time, load average 0.3–1.0. Baseline: HEAD (`git archive`, `PYTHONPATH`),
alternated run by run.

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| calls, `fib(27)` (ns per call), as built | 10 pairs × 21 rounds | 2.63 (2.56–2.67) | 2.73 (2.60–2.85) | +4 %, slower in 10 of 10 pairs |
| calls, `fib(27)`, padding sweep 0–56 bytes | 5 × 8 pairs × 21 rounds | 3.04 | 2.95 | −3 %, faster in 27 of 40 pairs |
| calls, `leaf` | the same runs | 1.96 / 2.03 | 2.02 / 2.06 | noise (code unchanged) |
| CoreMark (it/s) | 3 pairs | 17 094 (16 782–17 309) | 17 367 (16 439–17 464) | identical code; every run validated |

Padding control (LESSONS 51): both trees with 0, 8, …, 56 bytes of `int3` before the first function. `fib`
after the change is faster at pads 16–48 (for example pad 32: 3.09 → 2.92, 5 of 5 pairs) and slower or equal at
pads 0 and 8 (pad 0: 2.66 → 2.71, 1 of 5). Placement alone moves `fib` by 15 % (2.66 at pad 0, 3.06 at pad 8, base).
JCC erratum check: the crossings of 32-byte boundaries repeat every 32 bytes (pad 0 and 32 alike: base 3, after
4, the extra one the base case's `jmp`), but pad 0 and pad 32 go opposite ways, so the erratum does not explain
the loss at pad 0. The step does not show a gain beyond placement. Compile time (CoreMark and the three corpus
modules, 3 alternated pairs): 188–198 → 197–203 ms median, minimums equal (182–191 ms).

### Step 3: `local + const` as one operand (K) (2026-11-02)

The change (core and both JITs, D39 amendment A): `i32.add`/`i32.sub` of a pinned i32 local and a constant
stays on the operand stack as one entry and is consumed as the operand `AddK`: a load/store address forms
it in the index register with one `lea ecx, [rbx+k]` (aarch64 `add w9, w19, #k`) instead of `lea eax` +
`mov ecx, eax`; `local.set`/`local.tee` writes it into the local with one `lea`; any other consumer computes
it into `tos`. 47 spec modules change on each target (the same 47, each with such an add/sub; CoreMark
included); CoreMark code 34 963 → 33 993 bytes in guard mode, 43 960 → 42 990 explicit, aarch64 38 960 →
37 372. Conditions: 2026-11-02 19:45–20:25 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17,
`jit-x86_64` in its default bounds mode (guard, D44), one benchmark process at a time, load average
0.8–1.06. Baseline: HEAD (`git archive` into a scratch directory, `PYTHONPATH`, `waboros.__file__` checked),
alternated run by run with the step's code.

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| CoreMark (it/s), as built | 8 pairs | 16 758 (15 604–17 197) | 16 741 (16 324–17 637) | −0.1 %, faster in 5 of 8 (noise) |
| CoreMark, padding sweep 0–56 bytes | 16 pairs | 17 189 (16 523–17 910) | 17 347 (16 693–18 493) | +0.9 %, faster in 10 of 16 (within the spread) |
| scalar `addsat` (µs per iteration) | 16 pairs × 5 rounds | 5.04 (4.97–5.39) | 4.12 (3.94–4.61) | −18 %, faster in 16 of 16 |
| scalar `scan` | 16 pairs | 2.29 (2.25–2.43) | 2.08 (2.03–2.15) | −9 %, 16 of 16 |
| scalar `nearest` | 16 pairs | 1.41 (1.38–1.50) | 1.25 (1.21–1.93) | −11 %, 14 of 16 |
| scalar `matmul` | 16 pairs | 3.54 (3.47–3.88) | 3.41 (3.30–5.97) | −4 %, 12 of 16 |
| scalar `dot` | 16 pairs | 2.87 | 2.86 | noise |
| scalar `swizzle` | 16 pairs | 3.13 (3.05–3.28) | 4.04 (3.71–5.45) | code placement (below) |
| calls, `leaf` / `fib(27)` (ns per call) | 16 pairs × 11 rounds | 1.98 / 2.64 | 1.94 / 2.69 | noise (9 and 6 of 16) |

Padding control (LESSONS 51): both trees with 0, 8, …, 56 bytes of `int3` before the first function (a scratch
patch), alternated, 3 runs of the kernels per pad. `addsat` after the change is faster at every pad (3.92–4.24
against 5.01–5.29 µs), `scan` (2.04–2.14 against 2.25–2.35) and `matmul` (3.38–3.47 against 3.48–3.60) at 8 of 8,
`nearest` at 7 of 8. `swizzle` spans 3.09–4.60 before and 2.68–4.05 after, faster at 4 of 8 pads (pooled 3.54 →
3.25): its loop lost only `mov`s (every `lea eax, [rbx+k]; mov ecx, eax` became `lea ecx, [rbx+k]`), so the
as-built loss is placement and is not counted either way. CoreMark does not gain beyond the spread, as built or
over the pads (the investigation's +6.2 % was K, L and Z together; step 2's L alone gave +2.2 %, within the spread).

Corpus (`tools/run_corpus.py --targets jit-x86_64`, 8 alternated pairs, 3 rounds each): results equal (21 of 21
OK in all 16 runs); every case within the spread (for example x25519 #0 139.5 → 141.1 µs, deflate 8K 396.7 →
406.3 with ranges 386–420 and 381–429, blake3 8192B 20.3 → 20.0). Compile time (CoreMark and the three corpus
modules, `jit-x86_64`, median of 10 compilations per run): 178.6 → 186.9 ms (5 alternated pairs) and 185.7 →
193.6 ms (8 more), +4–5 %, within the +10 % bound; a `pop` without the extra call was measured and did not pay.
Every CoreMark run "Correct operation validated".

### Step 5: a parameter accessed once is not pinned (2026-11-03; dropped)

Not merged: the calls benchmark's `leaf` does not get faster, so by S0007's rule the step is dropped. The
numbers are kept for a revisit.

The change (core, both JITs): `choose_pins` skipped a parameter of weight 1 (one `local.get`/`set`/`tee`,
outside every loop). Such a parameter stayed in its slot. The leaf `$add` of `poc/bench/calls/` lost
`push rbx; push rbp`, the two pops and one load (`mov ebx,[r12]; mov ebp,[r12+8]; lea eax,[rbx+rbp]` became
`mov eax,[r12]; add eax,[r12+8]`): 25 → 21 instructions, 99 → 92 bytes. 319 spec modules changed on each target
(the same 319), exactly the modules where the rule changed some function's pins. CoreMark's code changed too
(x86-64 33 993 → 33 997 bytes in guard mode: a parameter left in its slot loses the K path). Conditions:
2026-11-03 21:15–21:24 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM, CPython 3.13.17, `jit-x86_64` in its default
bounds mode (guard, D44), one benchmark process at a time, load average 0.1–1.0. Baseline: HEAD ffd4c9f
(`git archive`, `PYTHONPATH`, `waboros.__file__` checked), alternated run by run with the order swapped each
pair. `tools/run_calls_bench.py --targets jit-x86_64 --rounds 11`, the median of the run medians (range).

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| calls, `leaf` (ns per call), as built | 16 pairs | 2.00 (1.94–2.19) | 2.31 (2.19–3.48) | +16 %, slower in 16 of 16 (placement, below) |
| calls, `leaf`, padding sweep 0–56 bytes | 8 pads × 8 pairs | 2.06 (1.87–3.24) | 2.13 (1.85–2.64) | +3 %, faster in 23 of 64 |
| calls, `leaf`, the rest of the module at the baseline's offsets | 4 pads × 8 pairs | 2.04 (1.94–2.40) | 2.13 (2.02–3.43) | +4 %, faster in 8 of 32 |
| calls, `fib(27)` (code unchanged), as built / sweep / control | 16 / 64 / 32 pairs | 2.77 / 3.11 / 3.12 | 3.15 / 3.10 / 3.11 | placement; equal when placed alike |
| CoreMark (it/s) | 8 pairs | 17 099 (16 850–17 309) | 17 212 (15 795–17 785) | +0.7 %, faster in 6 of 8 (within the spread) |

Padding control (LESSONS 51): both trees had 0, 8, …, 56 bytes of `int3` before the first function (a scratch
patch). Placement alone moves `leaf` from 1.91 to 2.29 ns and `fib` from 2.77 to 3.17 ns in the baseline. The
last control padded the new tree with 7 bytes of `int3` after `$add`. Then the code from the caller on was
byte-identical to the baseline's and at the same offsets, so only `$add`'s body differed. With everything else
equal, removing the two pushes, the two pops and one load did not make the call faster; it was slightly
slower, if anything. Every CoreMark run "Correct operation validated". Spec parity held with the change
(54 385 pass, 0 fail, 91 xfail on `jit-x86_64` in explicit and guard mode and on `jit-aarch64` under QEMU in
both modes; the ISA gates clean).

### Step 7: temporaries in free pool registers (R) (2026-11-03; dropped)

Not merged: with the code placement controlled, neither CoreMark nor `scan` nor `swizzle` gets faster, so by
S0007's rule the step is dropped. The patch is kept outside the repository for a revisit.

The change (core and both JITs, D39 amendments B, C, D): when `tos` spilled, the value went to the first pool
register that no local is pinned to and no stack entry, popped operand or pending compare holds (a new entry
kind `REG`), else to its slot; `flush` still wrote every entry to its slot, so at edges and calls only pins
were live. A function that used temporaries was rewound and compiled once more with the save set pins ∪
temporaries (x86-64 `rewind` became a real truncation). The spec suite has few such spills: 40 modules
changed on each target (the same 40, exactly the modules whose baseline compilation spills `tos`). CoreMark:
6 of its 29 functions used temporaries on x86-64 (the pins take most of the 8-register pool), 8 on aarch64;
code 33 993 → 34 006 bytes in guard mode. The scalar kernels `addsat`, `dot`, `scan` and `swizzle` changed;
`matmul` and `nearest` were byte-identical. Conditions: 2026-11-03 21:45–22:05 UTC, Intel Xeon @ 2.10 GHz,
4 vCPU VM, CPython 3.13.17, `jit-x86_64` in its default bounds mode (guard, D44), one benchmark process at a
time, load average about 1.0. Baseline: HEAD 3f1168c (`git archive`, `PYTHONPATH`, `waboros.__file__`
checked), alternated run by run with the order swapped each pair. Kernels: `tools/run_simd_bench.py
--targets jit-x86_64 --rounds 5`, the median of the run medians (range).

| benchmark | runs | before | after | change |
|---|---|---|---|---|
| CoreMark (it/s), as built | 8 pairs | 15 710 (15 138–16 872) | 16 893 (15 305–18 609) | +7.5 %, faster in 6 of 8 (placement, below) |
| CoreMark, every function at the baseline's offset, pads 0–56 | 16 pairs | 16 930 (15 276–17 680) | 16 512 (14 995–17 498) | −2.5 %, faster in 4 of 16 |
| scalar `swizzle` (µs per iteration), as built | 16 pairs | 3.95 (3.85–5.31) | 2.87 (2.63–3.91) | −27 %, 16 of 16 (placement) |
| scalar `swizzle`, controlled | 32 pairs | 3.31 (2.77–6.14) | 3.41 (2.83–4.72) | +3 %, faster in 19 of 32 (noise) |
| scalar `scan`, as built / controlled | 16 / 32 pairs | 2.08 / 2.08 | 2.08 / 2.09 | noise (8 of 16, 15 of 32) |
| scalar `addsat`, as built / controlled | 16 / 32 pairs | 4.12 / 4.03 | 4.41 / 3.96 | +7 % as built (3 of 16), −2 % controlled (14 of 32) |
| scalar `dot`, `matmul`, `nearest`, controlled | 32 pairs | 2.86, 3.42, 1.28 | 2.88, 3.42, 1.27 | noise |
| compile time, CoreMark + the three corpus modules (ms, median of 10) | 8 pairs | 205.7 (189.7–238.0) | 222.2 (206.2–239.5) | +8.0 %, within the +10 % bound |

Placement control (LESSONS 51): a scratch patch in both trees put every function at the same offset (each
function's start = the sum of the larger of its two sizes before it, plus a pad of 0, 8, …, 56 bytes of `int3`
for the whole module). The sha256 of each function's range was then equal in both trees for every function but
the changed ones. Under it the as-built CoreMark gain and `swizzle`'s −27 % disappear. In a function with few
pins a temporary costs a push and a pop per call in exchange for a store and a load per spill, and in the
changed functions that did not pay. Every CoreMark run "Correct operation validated". Spec parity held with
the change (54 385 pass, 0 fail, 91 xfail on `jit-x86_64` in explicit and guard mode and on `jit-aarch64`
under QEMU in both modes); `tests/jit` passed in both bounds modes, also under QEMU; the ISA gates were clean.

### Steps 2 (L) and 3 (K) re-measured under the placement control (2026-11-03)

Steps 1b, 5 and 7 lost their gains once every function sat at the same offset in both trees, so the two kept
steps were measured again the same way. Trees: HEAD of 2026-11-03, HEAD without L (the `lea` block in
`x86_64/backend.py` removed), HEAD without K (`fold_addk` returns False; its `jit_dump` list is identical to a
full revert's). The placement control was the step 7 patch: each function starts at the sum of the largest of
its three sizes, plus a pad of 0, 8, …, 56 bytes of `int3`. Starts were equal in all trees, and the sha256 of
every unchanged function's range was equal. Conditions: 22:45–23:37 UTC, Intel Xeon @ 2.10 GHz, 4 vCPU VM,
CPython 3.13.17, `jit-x86_64` in guard mode (explicit where marked), one process at a time, load average
0.2–1.0. The three trees ran in alternated triples, the order rotating through all six. Kernels:
`tools/run_simd_bench.py --targets jit-x86_64 --rounds 5`, scalar build. CoreMark:
`tools/run_coremark_jit.py`. Every run validated.

| benchmark | runs | without | with | change |
|---|---|---|---|---|
| L: scalar `addsat` (µs), as built / controlled | 32 / 64 | 4.12 / 4.03 | 4.12 / 4.03 | 0 % (18 of 32, 28 of 64) |
| L: scalar `scan`, `nearest`, `matmul`, controlled | 64 | 2.13, 1.28, 3.46 | 2.12, 1.27, 3.46 | noise (30, 29, 24 of 64; 3–4 of 8 pads) |
| L: CoreMark (it/s), as built | 8 | 16 937 (16 644–17 276) | 16 757 (16 472–17 069) | −1.1 %, faster in 2 of 8 |
| L: CoreMark, controlled | 32 | 17 158 (16 319–17 865) | 17 383 (16 519–18 228) | +1.3 %, faster in 26 of 32 (within the spread) |
| K: scalar `addsat`, as built / controlled | 32 / 64 | 5.11 / 5.15 | 4.12 / 4.03 | −19 % / −22 %, 29 of 32 / 61 of 64, 8 of 8 pads |
| K: scalar `scan`, controlled | 64 | 2.34 | 2.12 | −9 %, 62 of 64, 8 of 8 pads |
| K: scalar `nearest`, controlled | 64 | 1.43 | 1.27 | −11 %, 55 of 64, 7 of 8 pads |
| K: scalar `matmul`, controlled | 64 | 3.59 | 3.46 | −4 %, 54 of 64, 8 of 8 pads |
| K: `addsat`, `scan`, `nearest`, `matmul`, explicit, controlled | 32 | 6.65, 2.85, 1.67, 3.79 | 5.54, 2.52, 1.47, 3.65 | −17, −12, −12, −4 %, 8 of 8 pads each |
| K: CoreMark, as built / controlled | 8 / 32 | 16 718 / 17 115 | 16 757 / 17 383 | +0.2 % (5 of 8) / +1.6 % (23 of 32), within the spread |

K's kernel gains hold under the control. L's do not: with K in place, L no longer changes `addsat` or
`swizzle`; in `scan` and `nearest` it replaces one `add` with one `lea`, and only `dot` and `matmul` lose a
`mov`, so step 2's kernel gains were taken over by K or were placement. `swizzle`'s as-built +22 % (L, code
unchanged) and +26 % (K) are placement; controlled, they are −0.2 % and −8 %. Decision (maintainer,
2026-11-04): K kept, L reverted. The `lea` block is removed from `x86_64/backend.py`; with it, 21 x86-64
spec modules change against HEAD in each bounds mode (the list equals the measured tree's), and aarch64 is
unchanged.

## JIT low layer: reconnaissance (ROADMAP "Next" 3b, 2026-11-04)

The bounds checks of loads, stores and SIMD memory operators (i32 and i64, guard and explicit) written
once in a shared module over a per-architecture low layer, in a scratch prototype behind
`WABOROS_JIT_TWOLEVEL=1` (the design of [S0011](specs/S0011-jit-low-layer.md); `_end_check` and
`_element` not included). Branch `phase5` after S0009 step 4, the dev VM: Intel Xeon @ 2.10 GHz,
4 vCPU, CPython 3.13.17, load average 1-2 (spec suites ran before, not during, the timing).

**Code identity (D35 lists).** `tools/jit_dump.py --target {jit-x86_64,jit-aarch64}` with
`WABOROS_JIT_BOUNDS=guard` and `=explicit`, switch on against off, 5 979 modules (spec cache and
CoreMark): in each of the four cells 4 lists differ, `memory64/address64.0-3` (i64 offsets beyond 2³¹,
formed differently; S0011 "Identity"); **CoreMark identical on both architectures in both modes**, so
its speed is unchanged by construction and no timed run was made (maintainer, 2026-11-04). Spec suite
with the switch: `jit-x86_64` 63 231 pass, 0 fail, 93 xfail in both modes; the memory subset on
`jit-aarch64` under QEMU 10 988 pass, 0 fail, 2 xfail in both modes; `tests/jit` 337 passed.

**Compile time.** CoreMark and the three corpus modules (`hash`, `mono`, `zip`), `jit-x86_64`, median
of 10 compiles per process (scratch `ctime.py`), `taskset -c 2`, 10 pairs alternated (order swapped
each pair):

| mode | runs | switch off (ms) | switch on (ms) | change |
|---|---|---|---|---|
| explicit | 10 pairs | 218.1 (208.0–235.8) | 227.8 (218.2–248.7) | +3.9 % paired median, slower in 8 of 10 |
| guard | 10 pairs | 195.0 (185.5–220.9) | 210.4 (195.3–215.5) | +3.2 % paired median, slower in 9 of 10 |

An earlier set of 6 pairs (explicit, not pinned, load average 1.7) gave `jit-x86_64` +8 % and `jit-aarch64`
(compiled on this host) +2.4 % by medians; the pinned 10-pair set above is the one recorded. S0011 sets
the bound at +5 %.

Not measured (maintainer, 2026-11-04): the `thin` variant (the offset always added into the index; x86-64
CoreMark code 34 023 → 35 151 bytes in guard mode, 43 020 → 43 848 explicit; aarch64 unchanged), which
would need a placement-controlled run.

### S0011 step 1 in the package (2026-11-05)

`WABOROS_JIT_TWOLEVEL=1` against off, the same tree, the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU,
CPython 3.13.17, load average about 1; another agent's timings ran pinned to core 3). Compile time:
CoreMark and the three corpus modules, median of 10 compiles per process (scratch `ctime.py`),
`taskset -c 2`, 10 pairs alternated (order swapped each pair), aarch64 compiled on this host (D35).
Code: D35 lists as in S0011 "Identity" (CoreMark identical on both targets in both modes).

| target, mode | switch off (ms) | switch on (ms) | paired median | slower in |
|---|---|---|---|---|
| `jit-x86_64` explicit, first build | 193.5 (188.4–204.3) | 206.9 (192.1–240.5) | +5.7 % | 10 of 10 |
| `jit-x86_64` guard, first build | 185.9 (173.0–201.4) | 188.1 (173.0–214.1) | +0.8 % | 6 of 10 |
| `jit-aarch64` explicit, first build | 203.7 (194.6–216.5) | 202.0 (196.7–217.4) | −0.8 % | 3 of 10 |
| `jit-aarch64` guard, first build | 188.6 (178.9–195.6) | 191.3 (179.8–198.6) | +2.0 % | 7 of 10 |
| `jit-x86_64` explicit, final | 208.7 (204.1–223.1) | 217.2 (204.4–234.9) | +1.1 % (medians +4.1 %) | 7 of 10 |
| `jit-x86_64` guard, final | 192.2 (182.2–233.4) | 192.1 (174.8–215.1) | +0.6 % | 5 of 10 |
| `jit-aarch64` explicit, final | 209.1 (195.6–236.5) | 210.4 (201.1–216.6) | +0.7 % | 6 of 10 |
| `jit-aarch64` guard, final | 195.1 (177.5–252.9) | 187.3 (178.8–221.6) | −3.3 % | 4 of 10 |

"Final": `ll_mem` is `_mem` itself and x86-64's `ll_index32` emits its move directly (one Python
frame less each, S0011 Changes). In one process, the switch toggled each round, 30 rounds,
`jit-x86_64`: explicit +4.8 % before those two changes and +2.4 % after (paired medians), guard +1.7 % and
+1.5 %. Within S0011's +5 % bound.

### S0011 step 2 in the package (2026-11-05)

The end checks of bulk memory and tables and the table element check through the shared layer,
`WABOROS_JIT_TWOLEVEL=1` against off, the same tree, the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU,
CPython 3.13.17), nothing else running (load average about 1). Code: the D35 lists with the switch
off equal HEAD's, and with it on equal HEAD's switch-on lists, on both targets in both modes
(CoreMark identical).

Standard set: CoreMark and the three corpus modules, median of 10 compiles per process (scratch
`ctime.py`), `taskset -c 2`, 10 pairs alternated, aarch64 compiled on this host (D35). The set
reaches the step-2 code once (one `call_indirect` check in `zip`), so the changes are noise:

| target, mode | switch off (ms) | switch on (ms) | paired median | slower in |
|---|---|---|---|---|
| `jit-x86_64` explicit | 270.1 (224.3–618.6) | 258.9 (225.3–535.5) | −7.8 % | 3 of 10 |
| `jit-x86_64` guard | 206.3 (196.6–262.4) | 205.9 (193.0–224.0) | −1.2 % | 4 of 10 |
| `jit-aarch64` explicit | 219.9 (214.3–231.8) | 226.3 (209.7–239.0) | +1.7 % | 6 of 10 |
| `jit-aarch64` guard | 206.3 (190.5–266.6) | 211.7 (189.2–256.0) | −4.3 % | 4 of 10 |

Worst case: a generated module of 300 functions, each with memory.fill, two memory.copy, table.get,
table.set, table.fill, table.copy, a table64 get and a call_indirect (scratch `ctime2.py`). Median of
5 compiles, the switch toggled in one process for 30 rounds (order swapped each round),
`taskset -c 2`:

| target, mode | switch off (ms) | switch on (ms) | paired median | slower in |
|---|---|---|---|---|
| `jit-x86_64` explicit | 165.7 | 155.3 | −3.3 % | 13 of 30 |
| `jit-x86_64` guard | 169.5 | 162.9 | −6.4 % | 11 of 30 |
| `jit-aarch64` explicit | 275.9 | 284.9 | +1.3 % | 18 of 30 |
| `jit-aarch64` guard | 272.3 | 272.9 | +1.9 % | 16 of 30 |

Within S0011's +5 % bound.

### S0011 step 4: the switch-over (2026-11-05)

The per-backend bodies and `WABOROS_JIT_TWOLEVEL` are removed. The bulk operators' operand rules move
into `common/lower.py`, in aarch64's order per operator (S0011 amendment B2, D53). The base is HEAD
before the step. The step's source files were measured in a scratch copy, with the same files as
committed. The dev VM: Intel Xeon @ 2.10 GHz, 4 vCPU, CPython 3.13.17, load average about 1.

**Code (D35 lists, 5 979 modules), step 4 against the base with the switch on:**
* aarch64: identical in both modes.
* x86-64: the 70 modules with `memory.copy` differ, in both modes. Each has the same length and
  the same instructions in another order: the destination's `add rax, base` moves before the
  source check.
* CoreMark: identical on both targets in both modes.

**Short `memory.copy` (x86-64, native).** This is the only x86-64 change, so it is the only one
timed. Each function runs a loop of 2 000 000 iterations:
* `mc0`: a 16-byte `memory.copy` on memory 0;
* `mc1`: the same on memory 1, whose base and size are context words;
* `tc`: a 4-element `table.copy`, as the control. Its bytes are identical before and after.

The WAT:
```
(module (memory 1) (memory $b 1) (table 32 funcref)
 (func (export "mc0") (param i32) (local i32)
   (loop $l (memory.copy (i32.and (local.get 1) (i32.const 255)) (i32.const 1024) (i32.const 16))
     (local.set 1 (i32.add (local.get 1) (i32.const 1))) (br_if $l (i32.ne (local.get 1) (local.get 0)))))
 (func (export "mc1") (param i32) (local i32)
   (loop $l (memory.copy $b $b (i32.and (local.get 1) (i32.const 255)) (i32.const 1024) (i32.const 16))
     (local.set 1 (i32.add (local.get 1) (i32.const 1))) (br_if $l (i32.ne (local.get 1) (local.get 0)))))
 (func (export "tc") (param i32) (local i32)
   (loop $l (table.copy (i32.and (local.get 1) (i32.const 7)) (i32.const 16) (i32.const 4))
     (local.set 1 (i32.add (local.get 1) (i32.const 1))) (br_if $l (i32.ne (local.get 1) (local.get 0))))))
```
Each process builds the module with `tests.jit.test_compiler.build`. It calls each export once with
1 000 iterations, then times 5 calls with 2 000 000 and keeps the median. The processes run
under `taskset -c 2`, base and step alternated, 40 pairs:

| export | base (ns/iteration) | step 4 | paired median | IQR of the ratio |
|---|---|---|---|---|
| `mc0` | 5.146 (min 4.962) | 5.118 (min 4.912) | 0.989 | 0.968-1.013 |
| `mc1` | 4.738 (min 4.561) | 4.737 (min 4.439) | 0.987 | 0.932-1.027 |
| `tc` (control) | 5.720 | 5.719 | 1.000 | 0.976-1.085 |

Earlier sets of 12 pairs (unpinned) and 20 pairs gave 1.006 / 1.006 / 0.981 and 1.000 / 1.013 /
0.996. The reorder costs nothing measurable.

**Compile time.** The standard set (CoreMark, `hash`, `mono`, `zip`), median of 10 compiles per
process (scratch `ctime.py`), `taskset -c 2`, 10 rounds with the order alternated. aarch64 is
compiled on this host (D35). The step is compared with the base, switch off (the +5 % bound's
reference) and switch on:

| target, mode | base, off (ms) | base, on (ms) | step 4 (ms) | against off | against on |
|---|---|---|---|---|---|
| `jit-x86_64` explicit | 220.1 | 221.8 | 219.9 | −0.4 % (slower in 5 of 10) | +0.3 % |
| `jit-x86_64` guard | 194.9 | 196.1 | 195.4 | +1.6 % (6 of 10) | −0.9 % |
| `jit-aarch64` explicit | 230.1 | 221.4 | 239.2 | +0.8 % (6 of 10) | +4.3 % |
| `jit-aarch64` guard | 204.3 | 222.8 | 218.9 | +0.5 % (5 of 10) | +1.0 % |

The "against" columns are paired medians (each round's ratio, then the median); the three ms
columns are medians of their own column, and their ratios do not agree with the paired figures
(aarch64 guard: 218.9 / 204.3 = +7.1 %; base on against off +9 %), which shows how far the
host drifts between rounds. The step-4 review re-measured `jit-aarch64` guard on CoreMark alone
(6 alternated pairs of median-of-10 compiles, `taskset -c 2`): ratios 0.986 to 1.115, median
+2.4 %. Read the bound as met on the paired medians, with a spread of several percent.

The worst case is step 2's module: 300 functions of bulk and table operators, explicit, median
of 5 compiles.
* `jit-x86_64`: +4.7 % against the switch off over 10 rounds (8 slower), then **+1.9 % over 20
  pairs** (13 slower).
* `jit-aarch64`: −0.2 % over 10 rounds.

Within S0011's +5 % bound.

## `pyc`: `_br` ladders (S0010 step 0)

[S0010](specs/S0010-pyc-branch-emission.md) step 0: the experiment's post-pass (`poc/pyc-bropt/bropt.py`)
applied to the package's `pyc` through the `PYTHONPATH=poc/pyc-bropt/site` hook and `PYC_BROPT=1`
(`BROPT_RULES`, `BROPT_DSE` select the rules), against the same tree without it. Branch `phase5` at the S0010
step 0 commit; the dev VM: Intel Xeon @ 2.10 GHz, 4 vCPU, `taskset -c 3`; CPython 3.11.18, 3.13.18, 3.14.10
and PyPy 3.11.17 (PyPy 8.0.1). Base and variant alternated, the order rotated each round. Noise on this VM:
±5-10 % between runs of identical sources. CoreMark: `poc/pyc-bropt/tools/run_src.py` on the source
`translate()` gives, CoreMark's own it/s, every run "Correct operation validated".

**CoreMark, base against the full rule set** (simplify, chain, to_else, sink; dse on), median (min-max):

| Python | rounds | base (it/s) | full set (it/s) | change |
|---|---|---|---|---|
| CPython 3.11.18 | 5 | 127.8 (124.3–130.7) | 144.1 (133.7–146.5) | +12.8 % |
| CPython 3.13.18 | 5 | 121.3 (121.1–129.9) | 136.9 (129.4–143.8) | +12.8 % |
| CPython 3.13.18 | 10 | 130.5 (119.5–139.2) | 144.5 (136.1–148.3) | +10.7 % |
| CPython 3.14.10 | 5 | 135.7 (134.1–138.5) | 144.9 (142.4–149.7) | +6.8 % |
| PyPy 3.11.17 | 5 | 478.0 (446.0–501.5) | 463.6 (455.6–501.6) | −3.0 %, within the ~10 % spread |

*The PyPy row measured generated code run in a plain dict (`run_src.py`, like `load()` then), where
PyPy's JIT does not fold global reads: about 7 times below what the same code reaches in a module's
`__dict__` ("`pyc` on PyPy: the module namespace", 2026-11-19). The CPython rows are unaffected.*

**Per rule, CPython 3.13** (cumulative, then each rule left out of the full set). The 10-round set is the
one that decides; the 5-round set is below it for the left-out rows:

| rules | rounds | median (it/s) | vs base | `_br` in the source |
|---|---|---|---|---|
| base | 10 | 130.5 | — | 635 |
| simplify + chain + to_else (dse on) | 10 | 133.9 | +2.6 % | 322 |
| all four (dse on) | 10 | 144.5 | +10.7 % | 235 |
| base | 5 | 129.1 | — | 635 |
| simplify (dse off / on) | 5 | 127.6 / 127.1 | −1.1 / −1.6 % | 587 / 531 |
| simplify + chain (dse off / on) | 5 | 132.7 / 134.2 | +2.8 / +4.0 % | 569 / 498 |
| simplify + chain + to_else (dse off / on) | 5 | 141.6 / 141.3 | +9.7 / +9.4 % | 492 / 322 |
| all four (dse off / on) | 5 | 140.8 / 142.9 | +9.1 / +10.7 % | 461 / 235 |
| full set without simplify / chain / to_else | 5 | 144.6 / 144.3 / 143.0 | +1.2 / +1.0 / +0.1 % vs full | — |
| full set without sink | 5 | 133.2 | −6.8 % vs full | — |

Sink carries the gain (about +8 % of the +10.7 %). Left out of the full set, simplify, chain and to_else each
change CoreMark by at most 1.2 %, below the noise; the 5-round cumulative rows (+9.7 % without sink) are not
confirmed by the 10-round set (+2.6 %). dse adds nothing beyond the noise; it only cuts the `_br` count
(461 → 235 with all four rules).

**Switch VM** (`poc/bench/switch/vm.wasm` through the package's `pyc`, million VM operations per second,
median of 5 sets of 3 runs; every run the same result, `fb62750f`): CPython 3.11 1.11 → 2.81 (×2.5), 3.13
1.00 → 2.28 (×2.3), 3.14 1.23 → 2.68 (×2.2), PyPy 15.2 → 15.7 (×1.03). `_br` occurrences 158 → 0. (PyPy: plain-dict namespace, see
"`pyc` on PyPy: the module namespace".)

**Switch VM per rule** (follow-up, 2026-11-05, CPython 3.13.18, `taskset -c 3`; 12 configurations, one
process each per round, 10 rounds, order rotated each round and reversed on odd rounds; a value is the
median over the rounds of each process's median of 3 timed runs of 2 000 iterations; every run gives
`fb62750f`). Spreads (max − min over the rounds, relative to the median) are 10-30 %:

| rules | M ops/s | vs base | `_br` in the source |
|---|---|---|---|
| base | 0.959 | — | 158 |
| simplify (dse on) | 1.155 | ×1.20 | 96 |
| simplify + chain (dse on) | 1.497 | ×1.56 | 64 |
| simplify + chain + to_else (dse on) | 1.461 | ×1.52 | 64 |
| all four, dse on / off | 2.595 / 2.436 | ×2.71 / ×2.54 | 0 / 95 |
| all four without simplify / chain / to_else (dse on) | 2.542 / 2.618 / 2.594 | ×2.65 / ×2.73 / ×2.71 | 0 |
| all four without sink (dse on) | 1.485 | ×1.55 | 64 |
| **sink only**, dse on / off | 2.611 / 2.265 | **×2.72** / ×2.36 | 0 / 95 |

Sink alone gives the whole gain of the full set (×2.72 against ×2.71); simplify, chain and to_else left out
of the full set change nothing beyond the spread, and without sink the first three reach only ×1.55. With
sink alone, dse matters here (×2.72 against ×2.36): the 95 stores left without it are the `_br = K` /
`_br = 0` pairs and the cases' `_br = 5` exits that sink leaves in the leaves.

**CoreMark, sink only** (same follow-up, CPython 3.13.18, `poc/pyc-bropt/tools/run_src.py`, three sources
alternated, 10 rounds, every run "Correct operation validated"), median (min-max):

| source | it/s | vs base | `_br` | bytes |
|---|---|---|---|---|
| base | 126.2 (110.5–135.2) | — | 635 | 148 123 |
| sink only (dse on) | 139.0 (129.0–143.8) | +10.1 % | 517 | 156 661 (+5.8 %) |
| all four (dse on) | 140.6 (134.5–151.8) | +11.4 % | 235 | 149 367 |

Sink only with dse off leaves 597 `_br` (158 618 bytes); it was not timed. The difference between sink only
and all four (1.3 %) is below the noise. The source growth of sink only (+5.8 %) comes from the pass
copying guard arms into leaves; the codegen does not emit those guards (S0010, Design).

**Decision (maintainer, 2026-11-05):** S0010 implements sink alone, with the dead `_br` stores that are
evident at emission; simplify, chain and to_else are measured and rejected (sink subsumes their gain).

**Corpus** (`tools/run_corpus.py --targets pyc`, CPython 3.13, 5 alternated rounds): 21/21 agree with and
without the pass; per-call times 2-8 % faster, `inflate 8K` −13.6 %, `deflate 8K` 58.0 → 54.6 ms. As a
post-pass at load it costs 10-15× `generate()`: the whole corpus run takes 4 s without and 15 s with it, so
the rules have to live in the codegen (S0010's design).

**Static** (CPython 3.13, median of 3):

| module | `generate()` | pass | `_br` | max indentation (levels) |
|---|---|---|---|---|
| CoreMark | 27 ms | 366 ms | 635 → 235 | 14 → 13 |
| corpus `zip` | 46 ms | 494 ms | 1 244 → 576 | 30 → 30 |
| switch VM | 1.4 ms | 19 ms | 158 → 0 | 9 → 10 |
| 1 648 spec modules that validate and generate | 215 ms (all) | 2.9 s | 8 805 → 8 104 | +1 level in 38 modules (sink) |

Max indentation grows by one level in the switch VM and in 38 of the 1 648 spec modules, all from sink;
step 2 must watch it (LESSONS 22). Re-checked 2026-11-05 on the pass's output (CPython 3.13.18, the cached
spec modules that validate and generate: 2 366 on this run, 20 of them with `_br`): most of the growth is
`ast.unparse` splitting the codegen's one-line `if c: x` into two lines. Against the base after the same
parse/unparse round trip, only `align.106`, `align64.106` and `switch.0` grow (4 → 5 levels); in the switch
VM the deepest lines after the pass are such split one-liners (`l3 -= …`) at the new leaf depth. Source size: CoreMark 148 123 → 149 366 bytes, `zip` 278 682 → 276 388.

**Line profile** (`poc/pyc-bropt/tools/lines.py`, CPython 3.13, one CoreMark run): line events −27 %; `_br`
guards fall from 31.0 % to 5.4 % of the executed lines.

**Correctness of the pass in the repository**: spec suite on `pyc` with the hook 63 231 pass, 0 fail,
93 xfail in both FBITS modes, `tools/spec_diff.py` empty both ways; corpus 21/21; `tools/fuzz.py 1000 1000`:
938 modules run, 129 rewritten by the pass, 0 mismatches; `tools/fuzz.py 300 5000 --fbits`: 281 run,
0 mismatches. The MicroPython compile check was not done (not installed on the VM).

**The experiment's claims** (S0010 "Summary"): CoreMark +13 % is corrected to +11-13 % on CPython 3.13,
+7 % on 3.14 and none on PyPy; the corpus, spec, fuzz and cost claims are confirmed.

**Measured and rejected** (external experiment, 2026-11-04, `poc/pyc-bropt/README.md`; not re-measured
here), so they are not tried again:

| idea | result |
|---|---|
| `memoryview.cast('I')` instead of `struct.unpack_from` (aligned, inside a function) | ~31 vs ~40 ns per load, but needs a runtime alignment check; with the check or with four shifted views (for unaligned addresses) no faster |
| local aliases of `M`, `U32`, `P32`... as default arguments | within noise |
| wrap as `x & 0xFFFFFFFF`, or `if x >> 32:`, or the walrus expression form | all slower than the statement `if x > 0xFFFFFFFF: x -= 0x100000000` (39 vs 41-47 ns) |
| CPython's experimental JIT (3.14, `PYTHON_JIT=1`) | slower: 103 vs 125 it/s |

The same experiment, same generated source, CoreMark by CPython version: 3.13 ~120, 3.14 ~127 (+5 %),
3.15b4 ~138 (+14 %) (external, not re-measured).

## `pyc`: `_br` ladders (S0010 step 1)

[S0010](specs/S0010-pyc-branch-emission.md) step 1: sink and the evidently dead `_br` stores in
`codegen.py` (`WABOROS_PYC_BR`, default `sink,dse`), against the same tree with `WABOROS_PYC_BR=0` (the
emission before S0010, byte-identical to the step's parent for CoreMark, the corpus, the switch VM and every
spec module, both FBITS modes). Branch `phase5`, 2026-11-05, the dev VM, `taskset -c 3`, uv builds of
CPython 3.11.18, 3.13.18, 3.14.10.

**CoreMark** (`poc/pyc-bropt/tools/run_src.py` on the two `translate()` sources, alternated, the order
reversed every other round, 10 rounds; every run "Correct operation validated"), median (min-max):

| Python | `WABOROS_PYC_BR=0` (it/s) | default (it/s) | change | default faster |
|---|---|---|---|---|
| CPython 3.11.18 | 127.4 (101.4–135.9) | 139.3 (127.5–141.8) | +9.4 % | 10 of 10 |
| CPython 3.13.18 | 130.8 (104.5–138.0) | 143.9 (137.4–152.1) | +10.0 % | 10 of 10 |
| CPython 3.14.10 | 138.3 (130.8–142.4) | 146.1 (115.5–156.3) | +5.7 % | 8 of 10 |

On 3.13 this is the gain `bropt.py` with sink only gave (+10.1 %, "`pyc`: `_br` ladders (S0010 step 0)").

**Switch VM** (`poc/bench/switch/vm.wasm`, CPython 3.13.18, 10 rounds of one process per configuration,
median of each process's 3 runs of 2 000 iterations; every run `fb62750f`): 1.010 (0.923–1.046) → 2.494
(2.247–2.691) M ops/s, ×2.47. Head to head with `bropt.py` (sink only, dse on), 6 rounds, per-round
medians: ours 2.05-2.75, the pass's 2.71-2.87. The two sources compile to the **same bytecode** (`co_code` and constants of
`f0` identical on 3.13; the pass's `ast.unparse` changes only line numbers), so the gap is between processes,
not in the code; the follow-up's ×2.72 was measured in another session.

**Static** (CoreMark, the corpus, the switch VM; `generate()` alternated with the rules off and on in one
process, 101 times each, median; two sessions):

| module | `_br` | bytes | max indentation | `generate()` |
|---|---|---|---|---|
| CoreMark | 635 → 538 | 148 123 → 151 486 (+2.3 %) | 14 → 14 | +8.8 / +9.5 % |
| corpus `hash` | 60 → 53 | 96 125 → 95 936 | 9 → 9 | — |
| corpus `mono` | 64 → 60 | 179 632 → 179 567 | 10 → 10 | — |
| corpus `zip` | 1 244 → 978 | 278 682 → 278 309 | 30 → 30 | +9.6 / +10.6 % |
| switch VM | 158 → 0 | 11 301 → 6 931 | 9 → 9 | 1.4 → 2.2 ms |

All modules together (CoreMark, corpus, switch VM, 2 366 spec modules): `_br` 10 966 → 10 069; 13 modules
change, two of them grow by one level of indentation (`align.106`, `align64.106`: 4 → 5). `bropt.py` with sink
only leaves 517 `_br` in CoreMark: the 21 more here are stores that its general liveness proves dead and the
evident rule does not (a store read by a later `if not _br:` on another path), and fall-through cases that it
copies (`f11`: 34 against 29). `generate()` is at the 10 % budget on `zip` (sink's splices and record shifts,
about 4 ms of 49).

**Depth limits measured for the cap** (`SINK_MAXIND` = 90; LESSONS 87): nested `if`/`else` arms of `pyc`'s
shape, with one-line wrap `if`s, inside 0, 5 or 19 `while True:` loops, compile and run at 99 levels on
CPython 3.11.18, 3.12.16, 3.13.18, 3.14.10, 3.14t, 3.15.2 and 3.15t, in the main thread and in a thread with a
256 KiB stack (the parser's limit of 100 binds); PyPy 3.11.17 passes 139. `if/elif` chains under 98 levels:
~5 400 arms on 3.14/3.15 (~550 in a 256 KiB thread); 3.11 in a 256 KiB thread crashes at 1 000 arms and
compiles 300. The 26 sources that the rules change (13 modules, both FBITS modes) and 25 deep-nest modules
around the cap (`tests/test_pyc_branches.py`, sunk, at the cap and kept) compile, and the latter run with the
results of `WABOROS_PYC_BR=0`, on every one of those interpreters. MicroPython is not installed on the VM: not
checked.

**Correctness**: spec suite on `pyc` 63 231 pass, 0 fail, 93 xfail in both FBITS modes, `tools/spec_diff.py`
against `WABOROS_PYC_BR=0` empty both ways; corpus 21/21 (`inflate 8K` included); `tools/fuzz.py` (default,
`WABOROS_PYC_BR=0`, and that + `bropt.py`): `1000 1000` ran 938 modules, the rules changed 8, 0 mismatches;
`300 5000 --fbits` ran 281, changed 1, 0 mismatches. Corpus timings were not re-measured.

**After two reviews** (three defects, LESSONS 88: the routing of escapes through a sunk case block in a
Python loop was cut; leaves moved with their region kept their old depth; a cut could empty a closed nest's
suite; all fixed, the default output of CoreMark, the corpus, the switch VM and every spec module unchanged by
the fixes, so the speed figures stand). Smith reaches the rules in 0.9 % of its modules, so `tools/fuzz.py
--gen` generates the shapes they rewrite (TESTING.md); it compares the default, `sink` alone, `dse` alone and
`bropt.py` with `WABOROS_PYC_BR=0`, with `BRTREE` drawn from {0, 1, 2, 4}:

| run | modules | changed by the rules | mismatches | `bropt.py` wrong |
|---|---|---|---|---|
| `--gen 5000 1` + `--gen 5000 5001` | 10 000 | 4 045 (40 %) | 0 | 1 |
| `--gen 1000 100000 --fbits` | 1 000 | 421 (42 %) | 0 | 1 |
| smith `1000 1000` | 938 | 8 (0.9 %) | 0 | 0 |
| smith `300 5000 --fbits` | 281 | 1 | 0 | 0 |

Each of the three defects, re-planted in a copy of the code, is found by `--gen 2000 1`: the routing cut 3
times, the depth 23 times (an assertion at translation), the empty suite 2 times (`IndentationError`). The
oracle's disagreements are `bropt.py`'s own: with all four rules it gave 3189 instead of 27 773 for `f(1, 0)`
of a module of the generator's first version, and was wrong in 150 of 300 calls of another, where Wasmtime,
`pyc` and `pyc` with S0010's rules agree (LESSONS 89). Spec suite again 63 231 / 0 / 93 in both FBITS modes, spec_diff
empty both ways, corpus 21/21. CoreMark on CPython 3.13 after the fix, 10 alternated rounds: 125.3
(117.7–130.2) → 138.1 (127.1–147.7) it/s, +10.2 %, faster in 10 of 10; switch VM 0.986 → 2.471 M ops/s,
×2.50.

## Code placement on x86-64 (ROADMAP "Code placement", 2026-11-04/05)

Why a loop's speed moves with code elsewhere (LESSONS 51). Host: the dev VM, CPU family 6 model 207
(Emerald Rapids, "Intel Xeon Processor @ 2.10GHz"), 4 vCPU, no PMU in the VM (no performance counters).
CPython 3.13.17, `jit-x86_64` in guard mode, `taskset -c 3`, one process at a time. A scratch patch put
`PAD` bytes of `int3` before the first function (the code area is page-aligned, so offsets are absolute).
Kernels: the scalar build of the SIMD benchmark (`swizzle`, `addsat`, `scan`, `nearest`, `matmul`), µs per
iteration from a scratch driver over `tools/run_simd_bench.py`'s modules; CoreMark:
`tools/run_coremark_jit.py`, every run validated.

**Hypothesis 2, the JCC erratum: refuted on this host.** Model 207 is not in Intel's list for the erratum
(Skylake-derived models only), and builds with identical 32-byte pictures (every branch at the same offset
mod 32) ran 20-50 % apart.

**Hypothesis 1 as stated, 32-byte loop-header alignment: refuted.** Builds with the same header offset mod 32
ran at different speeds, and with headers aligned to 32 `swizzle` still has two speed levels.

**What holds:** the speed follows the hot loop's position mod 64, i.e. how the fetch blocks between taken
branches fall on 64-byte lines. The exact mechanism is not identified (no PMU).

**Sweep of 0..63 pad bytes** (8 sessions, every pad once per session in shuffled order, median of 5 rounds
per run, then the median over the sessions):

| kernel | range over the pads | fastest – slowest |
|---|---|---|
| `swizzle` | 61 % | 2.71 µs (pad 17) – 4.37 µs (pad 47) |
| `nearest` | 27 % | 1.21 µs (pad 13) – 1.55 µs (pad 59) |
| `addsat` | 14 % | 3.89 µs (pad 59) – 4.46 µs (pad 5) |
| `matmul` | 9 % | 3.36 µs (pad 56) – 3.65 µs (pad 41) |
| `scan` | 8 % | 2.04 µs (pad 58) – 2.20 µs (pad 17) |

Within one pad, the spread between sessions is 11-13 %.

**Prototype: inner-loop headers aligned to 64 bytes** (NOP padding; scratch, not in the package), against the
same tree unaligned, alternated, 4 pads (0, 8, 24, 40) each:

| measure | result |
|---|---|
| CoreMark (it/s) | +5.3 % median, faster in 23 of 24 pairs; spread between pads 6.5 % → 2.0 % |
| scalar `swizzle` | 18 % slower: flat at its slow level |
| corpus (`tools/run_corpus.py --targets jit-x86_64`, 21 cases, all agree) | geomean −0.9 % |
| code size, CoreMark | +10.3 % |

Alignment to 32 gave CoreMark about +4 % in 2 sessions (not pursued further).

Decision (maintainer, 2026-11-05): **not implemented**. It fails ROADMAP's rule (a gain over CoreMark, the
kernels and the corpus, beyond the spread): it trades one kernel for another. Still open: aarch64 measured
natively on the CI arm runners (a `PAD` sweep in 4-byte steps over 0..124 bytes, then alignment to 16, 32 and
64); alignment to 32 only if the item is revisited.

## Code placement on aarch64 (method; ROADMAP "Code placement")

The numbers come from the workflow `.github/workflows/placement-arm.yml` (started by hand,
`workflow_dispatch`). It runs on GitHub's `ubuntu-24.04-arm` runner, CPython 3.13,
one job per bounds mode (guard, explicit). Results go to the job summary and to the artifact
`placement-<mode>` (CSV of every value, the summary, `lscpu`). Its tool, `tools/placement_sweep.py`,
compiles with two aarch64-only knobs. Both are off by default, and the code with them unset is
byte-identical (D35 lists, all spec modules and CoreMark, both modes). `WABOROS_JIT_PAD` puts N
bytes of `nop` before the first function. `WABOROS_JIT_LOOP_ALIGN` aligns every loop header (not only
inner ones, unlike the x86-64 prototype) with `nop`. The configurations are pads 0..124 in 4-byte
steps, plus alignment to 16, 32 and 64 at pads 0, 20, 40 and 60, judged against the same pad
unaligned. Each round runs every configuration once, in a shuffled order, in one process; values
are medians over the rounds (5 by default):
* CoreMark it/s (its `millis()` runs 4 times fast, so a run takes about 3 s; the rate is scaled
  back), validated on every run;
* the scalar kernels of `run_simd_bench.py`, µs per iteration, median of 5 calls of 2000 iterations
  each, checksums equal across configurations;
* the corpus of `run_corpus.py`, µs per call over 20 calls, every result checked; the summary gives
  the geomean.

The decision rule is the x86-64 one.

Results of the first run (2026-11-09, `placement-arm` run 42721947272; Neoverse-N2, 4 vCPU, `lscpu` lists
no `bti`; 5 rounds, 44 configurations, 925 s guard, 1017 s explicit). Pad sweep, median over the pads, the
range between the best and the worst pad, and the spread between rounds:

| bench | guard: median | range | spread | explicit: median | range | spread |
|---|---|---|---|---|---|---|
| CoreMark (it/s) | 19 308 | 3.1 % | 0.3 % | 17 440 | 3.3 % | 0.2 % |
| addsat (µs/iter) | 4.40 | 0.1 % | 0.1 % | 6.06 | 4.3 % | 0.1 % |
| dot | 2.60 | 1.4 % | 0.3 % | 2.60 | 2.2 % | 0.5 % |
| scan | 5.74 | 0.1 % | 0.1 % | 5.74 | 0.2 % | 0.1 % |
| matmul | 5.75 | 0.3 % | 0.1 % | 6.01 | 0.8 % | 0.1 % |
| swizzle | 3.31 | 11.6 % | 0.8 % | 4.38 | 12.3 % | 1.0 % |
| nearest | 0.61 | 0.4 % | 0.4 % | 0.89 | 5.2 % | 0.6 % |
| corpus (geomean µs/call) | 9.62 | 2.2 % | 1.4 % | 9.58 | 2.0 % | 1.5 % |

The best pad differs per benchmark and per mode (CoreMark: 68 guard, 44 explicit), so no single pad is a
target. Loop headers aligned, gain over the same pad unaligned (positive = faster), median over pads 0, 20,
40, 60 (faster at n of 4):

| bench | guard 16 | guard 32 | guard 64 | explicit 16 | explicit 32 | explicit 64 |
|---|---|---|---|---|---|---|
| CoreMark | +0.0 % (2) | +1.4 % (4) | +0.5 % (2) | +1.9 % (3) | +1.2 % (4) | +0.5 % (4) |
| addsat | +0.0 % (4) | −0.1 % (0) | +0.0 % (2) | +1.7 % (4) | +1.6 % (3) | +1.6 % (3) |
| dot | +0.0 % (3) | +0.8 % (3) | +0.9 % (3) | −1.0 % (0) | −0.3 % (0) | −0.3 % (1) |
| scan | −0.0 % (2) | +0.1 % (4) | +0.2 % (4) | +0.0 % (3) | −0.1 % (0) | +0.0 % (3) |
| matmul | +0.0 % (2) | +0.0 % (2) | +0.1 % (3) | +0.5 % (4) | +0.4 % (4) | +0.7 % (4) |
| swizzle | +0.1 % (2) | +0.3 % (2) | −0.3 % (1) | −1.3 % (2) | +1.0 % (3) | +1.0 % (3) |
| nearest | −0.1 % (1) | −0.2 % (0) | −0.3 % (0) | +0.1 % (3) | +0.1 % (2) | +0.4 % (3) |
| corpus | +0.3 % (3) | +0.3 % (2) | +0.3 % (2) | +0.5 % (3) | +0.7 % (3) | +0.4 % (3) |
| code size, CoreMark | +2.6 % | +6.0 % | +12.3 % | +1.8 % | +4.5 % | +10.0 % |

Reading: placement moves CoreMark by about 3 % and `swizzle` by about 12 % between pads, ten times the
spread between rounds, so the effect is real on aarch64 too, but smaller than on x86-64 for CoreMark.
Alignment to 32 is the closest to the rule (CoreMark +1.2…1.4 % at every pad, corpus +0.3…0.7 %), yet `dot`
loses in explicit mode (0 of 4) and `nearest` in guard mode (0 of 4), for +4.5…6 % code; no alignment is a
gain over CoreMark, the kernels and the corpus in both modes. By the rule: **not implemented** (the knobs
stay, off by default). Decision (maintainer, 2026-11-10): not implemented, closed for aarch64.

## Exceptions: the status check after a call (S0012 Q1, 2026-11-05)

The cost of option A's check, which every JIT call site already has for traps (`test eax, eax; jnz
unwind` on x86-64). A scratch script (`nocheck_calls.py`, not committed) compiles the calls
benchmark (`poc/bench/calls/calls.wasm`) twice in one process: once as is, once with
`Backend.call_direct` patched to emit no status test. It runs the two alternated, 11 rounds per
run, three runs.

* Machine: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU), CPython 3.13.17, `jit-x86_64`, guard mode
  (the default), branch `phase5` at S0011 step 2. Other agents may have been running.
* Command: `uv run python <scratchpad>/nocheck_calls.py 11`, three times.

| run | `leaf` with check | `leaf` without | `fib(27)` with check | `fib(27)` without |
|---|---|---|---|---|
| 1 | 2.155 | 2.055 | 2.886 | 3.357 |
| 2 | 2.053 | 1.970 | 2.728 | 3.261 |
| 3 | 2.024 | 1.929 | 2.658 | 3.204 |

The values are ns per call (median of 11 rounds).

* **Result.** On `leaf`, removing the check saves 0.08-0.13 ns per call (4-6 %). On `fib`,
  removing it makes the code 16-20 % *slower*. The code moved, and `fib` follows code placement
  (LESSONS 51; "Code placement on x86-64" above).
* **Conclusion.** The check costs at most about 0.1 ns, about 0.2 cycles, per call, below the
  placement spread. S0012's option A adds no instruction to it. Options B and C would not remove
  it either while traps return through frames.

## Exceptions: throw cost (S0012 step 3, 2026-11-05)

One `throw` caught D frames up by a `catch` in a wasm loop (`$f0` calls `$f1` … `$f{D-1}` throws an
i32; the payload is added up). The value is ns per throw-and-catch, the best of 5 runs of 20 000
iterations (5 000 at D = 100).
* "before": the plan's prototype, a throw service called through the host bridge for every throw
  (object from a Python-side arena).
* "after": this step, which allocates the object in machine code from the store's arena.

The two were alternated, three rounds, in one session.
* Machine: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU), CPython 3.13.17, guard mode (the default),
  wasmtime-py 50.0.1, branch `phase5` at S0012 step 3. Other agents may have been running.
* Command: `uv run python tools/bench_throw.py` (`--targets jit-x86_64,pyc,wasmtime --frames
  1,10,100 --rounds 3` are the defaults; `--nothrow` times the call chain alone). The table below
  was taken with a scratch version of it, run once per target and D, while the "before" build
  still existed. A run of the committed tool afterwards, same machine:
  * throw-and-catch: D = 1 / 10 / 100: jit-x86_64 15 / 28 / 991, pyc 412 / 1357 / 11 536,
    Wasmtime 194 / 487 / 3218;
  * `--nothrow`, jit-x86_64: 2 / 23 / 984.

| D | jit-x86_64 before | jit-x86_64 after | pyc | Wasmtime |
|---|---|---|---|---|
| 1 | 2121 / 2230 / 2139 | 13 / 12 / 12 | 419 / 419 | 192 / 196 |
| 10 | 2450 / 2572 / 2366 | 39 / 40 / 32 | 1329 / 2067 | 956 / 795 |
| 100 | 4041 / 4373 / 4007 | 1021 / 991 / 976 | 11857 / 11446 | 4020 / 5913 |

* **Result.** At one frame a throw costs about 12 ns, 170 times less than through the bridge, and
  16 times less than Wasmtime, whose throw is a runtime call that walks the frames (S0012, option C).
* **The 100-frame number is call depth, not unwinding.** The same chain returning normally costs
  2 / 19 / 1456 ns at D = 1 / 10 / 100 (`--nothrow`). A wasm call
  chain 100 deep is that slow on this machine whether or not it throws.
* **Memory.** Each throw keeps 8·(1 + payload words) bytes until the store is dropped: 16 bytes
  here. One ctypes object per throw (the plan's first prototype) kept 137 bytes.

## GC safepoints (S0013 step 3a, 2026-11-11)

Step 3a adds a site record per call (data, no instruction), an exit record written by the host
bridge (8 instructions per host call on x86-64) and saved and restored by every entry (15), and a
frame walk that runs only with `WABOROS_JIT_WALK_CHECK=1`. Module code is byte-identical (D35 lists
of both JITs, guard and explicit), so only compile time and the trampolines can change.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU), CPython 3.13.17, `jit-x86_64` in guard mode
(the default) unless named, every process pinned with `taskset -c 2`. "Before" is the tree after
S0013 step 2 (before 3a.1), "after" the tree after step 3a.3, both run from `git archive` copies, alternated (the order
swapped every round) in one session, the machine just rebooted (load about 1 from the runs
themselves). Scratch scripts, not in the tree.

| measurement | rounds | before | after | change |
|---|---|---|---|---|
| compile, CoreMark + `hash` + `mono` + `zip`, `jit-x86_64` explicit (ms; median of each process's fastest of 10 compiles) | 30 | 217.5 | 219.8 | paired +0.9 % (slower in 19/30) |
| the same, `jit-x86_64` guard | 30 | 196.4 | 195.8 | paired +0.3 % (17/30) |
| the same, `jit-aarch64` explicit (cross-compiled) | 30 | 212.9 | 214.3 | paired −0.5 % (14/30) |
| the same, `jit-aarch64` guard | 30 | 189.8 | 194.2 | paired +1.1 % (17/30) |
| bridge round trip to a machine-code host (`mov qword [rdi+56], 0; ret`), 10⁷ calls, best of 7 (ns) | 12 | 4.42 (4.30–6.53) | 5.53 (5.41–8.38) | about +1.1 ns |
| bare entry: the ctypes call of the entry trampoline on an empty function, 10⁶, best of 7 (ns) | 10 | 577.9 (545.0–631.6) | 554.1 (546.9–667.2) | none measurable (paired −29 ns, slower in 3/10) |
| host call from a wasm loop to `lambda a: [a[0]]`, 2·10⁵, best of 5 (ns) | 28 | 4 977 | 5 029 | paired +1.0 % (interquartile −2.5 … +7.2 %, 16/28) |
| libcall loop, `memory.grow 0` (ns) | 28 | 6 133 | 6 276 | paired +4.4 % (−4.1 … +6.9 %, 18/28) |
| entry from Python, `Instance.call` of an exported `nop`, 10⁵ (ns) | 28 | 7 335 | 7 550 | paired +3.0 % (−3.3 … +5.8 %, 18/28) |
| CoreMark (`tools/run_coremark_jit.py poc/in/core.wasm`, iterations/s, self-check passed) | 8 | 15 048 (14 039–15 722) | 14 853 (13 921–16 019) | paired −1.3 % (faster in 3/8) |

* **Compile time** stays within the +3 % bound. The per-process median is too noisy on this VM (a
  tree's own medians spanned 200-320 ms), so each process's fastest compile is compared; a profile
  puts the new code (`site`, `_site`, `encode`) at 0.2 % of the compile. The step-3a.1 measurement
  on a loaded VM gave the same picture (−0.2 … +1.8 % on the fastest).
* **The trampolines** cost about 1.1 ns per host call (machine-code host); the entry's extra
  instructions are not measurable against the ctypes call. The Python-level loops vary by ±5 %
  between sessions with no code change: in the same comparison, step 3a.2 measured −1.5 % on host
  calls and −3 % on entries, step 3a.3 (the walk off) −2.9 % and −0.6 %; their interquartile ranges
  here straddle zero, so they show no change beyond the spread.
* **CoreMark** runs the same code bytes; the difference is within the spread.
* **Section size:** CoreMark 108 sites in 1 736 bytes (5.1 % of its 34 KB of code); every compiled
  module now carries its table.

## GC on `jit-x86_64` (S0013 step 3b, 2026-11-15)

Step 3b makes `jit-x86_64` run GC on a store-lifetime heap that is **not collected yet** (the
collector is step 5): every object stays until the store is dropped, so these loops measure
allocation, access and casts, not collection. Wasmtime runs its default collector (DRC) on the
same loops.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU), CPython 3.13.17, wasmtime-py 50.0.1, every
process pinned with `taskset -c 2`, the machine otherwise idle.

**CoreMark** (`tools/run_coremark_jit.py poc/in/core.wasm`, iterations/s, every run's self-check
passed): the tree before step 3b (656816b) against step 3b (2d668f2 plus the 3b.4 tests), each from
its own `git archive` copy, alternated, 5 pairs per bounds mode. The code is byte-identical (D35
lists of both JITs, both modes, every module without GC), so no change is expected:

| mode | before 3b: median (range) | after 3b: median (range) |
|---|---|---|
| guard | 15 770 (14 901–18 085) | 16 698 (15 829–17 598) |
| explicit | 14 250 (13 970–15 348) | 14 542 (13 724–16 462) |

The ranges overlap; this VM's CoreMark varies by ±10 % between runs of the same code.

**GC loops** (`tools/bench_gc.py --rounds 5`: ns per iteration, the best of 5 rounds, the targets
alternated round by round, a fresh instance per round; `pyc` runs 1/50 of the iterations; the
three targets' results compared and equal):

| loop | `jit-x86_64` (guard) | `pyc` | Wasmtime 50.0.1 |
|---|---|---|---|
| churn: `struct.new` of two i32 fields + `struct.get`, 10⁶ | 8.9 | 81.8 | 36.3 |
| list: build 2·10⁵ nodes, then walk them (per node) | 11.8 | 403.0 | 66.6 |
| casts: `ref.test` to a final type + `ref.cast` to a non-final type at depth 3, 10⁶ | 2.7 | 199.3 | 7.4 |
| arrays: `array.fill` of 4 KiB of i8 + `array.copy` of 512 i64, 2·10⁴ | 602.0 | 2 550.4 | 58.8 |

* The allocation loops are faster than Wasmtime's because nothing is reclaimed (no reference
  counting, no collection); S0013's lowered-shape estimate (6.6 ns for the churn) is close. These are
  not the numbers to compare after step 5, which adds the collections.
* The array loop is 10× Wasmtime's: the backend's `memory_fill` and `memory_copy` (S0011 bulk
  operators) copy 8 bytes per iteration where Wasmtime calls `memset`/`memcpy`. It is a bulk-memory
  cost, the same for `memory.fill`/`memory.copy` of linear memory, not specific to GC; any change
  needs its own measurement.

## GC collector (S0013 step 5, 2026-11-16)

Step 5 makes the JIT heap collect (D61). This section measures the collector, and answers S0013 Q2:
Cheney (breadth-first, the to-space is the queue; `collector.wat`) or a depth-first work list.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU, Linux 6.18), CPython 3.13.17, wasmtime-py
50.0.1, every process pinned with `taskset -c 2`, `WABOROS_JIT_GC_STRESS`, `_POISON` and `_VERIFY`
unset, `jit-x86_64`. The VM is noisy: the same code differs by 20-40 % between rounds, so every
comparison has a **control** (the same build measured twice, `cheney2`, as the code-placement
rule of S0013 Q2 asks for).

**The depth-first build** (a scratch build, `poc/gc_dfs/collector_dfs.wat`, 249 lines; not in `src`):
the same four exports and the same checks, with an explicit stack of field addresses in the free
end of to-space (`[sp, to_hi)`, growing down; a push that would meet the copy cursor traps). An
object is copied when its field is popped, so the copy order is a pre-order (the first field's
subtree first); `roots` drains the stack after each root and `finish` only returns the cursor. It is
**not** a drop-in: the stack can need up to 4 bytes per pending field of free to-space (an array of
10⁶ references pushes 4 MB), where Cheney needs nothing. Correct on the suite: `WABOROS_JIT_GC_STRESS=1
WABOROS_JIT_GC_POISON=1 WABOROS_JIT_GC_VERIFY=1 python -m tests.spec.run --engine jit-x86_64 gc
exceptions` with the variant's `.wasm` swapped into a `git archive` copy of HEAD (d4be34f): 905 pass,
0 fail, in guard and in explicit mode (the copy's `collect.py` logged the SHA-256 of the `.wasm` it
loaded: 14 collector instances, all the variant's); `tests/jit/test_gc_collect.py`, `_roots.py`
and `_moving.py` also pass on it (75).

**Microbenchmarks** (`tools/bench_gc_collect.py --builds cheney=DIR,dfs=DIR,cheney2=DIR --rounds 9
--bounds guard|explicit`: three builds alternated round by round, each in its own process; median
and the range over 9 rounds). Each heap has about 10⁶ live objects, is built, then garbage is
allocated until six more collections have run: *pause* is the mean time of `collect()` (root
gathering in Python plus the collector), *collector* only the calls into the collector module,
*walk* the mutator walking the live data afterwards (median of 5 walks, per object):

| bounds | measure (10⁶ live objects) | Cheney | depth-first | Cheney again (control) |
|---|---|---|---|---|
| guard | list: pause, ms | 25.5 (20.7-33.7) | 28.9 (20.7-41.1) | 25.3 (23.6-42.4) |
| guard | list: walk, ns/object | 6.7 (4.5-9.5) | 6.2 (4.7-8.2) | 5.7 (3.9-8.8) |
| guard | tree (depth 20, 2²⁰-1 nodes): pause, ms | 35.0 (31.1-45.5) | 47.7 (37.4-57.8) | 42.8 (29.8-53.8) |
| guard | tree: walk, ns/node | 7.3 (6.0-9.5) | 10.1 (6.4-11.7) | 7.8 (5.8-10.8) |
| guard | array of 10⁶ references to pairs: pause, ms | 27.4 (25.5-38.4) | 29.8 (20.3-50.5) | 28.6 (25.6-69.8) |
| guard | array: scan, ns/element | 3.2 (1.9-4.8) | 2.3 (2.0-5.2) | 2.3 (1.8-5.7) |
| explicit | list: pause, ms | 27.3 (21.2-45.0) | 35.8 (24.6-45.6) | 35.1 (24.6-40.9) |
| explicit | list: walk, ns/object | 6.0 (4.8-7.6) | 5.7 (4.9-8.1) | 6.0 (4.8-7.0) |
| explicit | tree: pause, ms | 44.5 (35.7-51.6) | 42.4 (39.1-67.0) | 38.4 (36.9-50.4) |
| explicit | tree: walk, ns/node | 10.2 (6.4-11.3) | 8.5 (6.5-12.6) | 8.4 (5.5-10.1) |
| explicit | array: pause, ms | 32.0 (28.3-41.7) | 34.1 (24.7-44.5) | 34.4 (24.4-45.5) |
| explicit | array: scan, ns/element | 4.0 (2.5-4.7) | 3.1 (2.4-5.1) | 3.9 (2.3-4.7) |

* The pause is **25-45 ns per live object**, 25-45 ms per 10⁶ live objects (the collector module's
  own time is 99 % of it: the Python root walk is not the cost with few roots).
* The list and the array have the same layout in both orders (one pointer per object; elements in
  index order), so they are controls too: their differences (Cheney against Cheney again differs by up to
  7.8 ms in the list pause and 0.9 ns in the array scan) show the noise floor. The tree is where the
  orders differ. There the depth-first mutator is faster in one bounds mode (explicit, 8.5 against
  10.2) and slower in the other (guard, 10.1 against 7.3), each within the spread of the control
  (the control's own medians differ by up to 1.8 ns); its pause is 36 % longer in guard and 5 %
  shorter in explicit. No consistent gain, in the pause or the mutator.
* The collector module is compiled once per process and bounds mode: 5-9 ms (parse, validate and
  compile of 1.5 kB of wasm; the table's run: 6.2 ms guard, 6.1 explicit); each store that collects
  instantiates it in 0.3 ms (0.28-0.39 ms, the medians of the three builds in both modes). Neither
  depends on the order.

**The Kotlin program** (`gc_kotlin` of the corpus, `run` once in a fresh store, the wall time of the
export; 36 collections in the first run; `taskset -c 2`, 7 alternated rounds of Cheney, depth-first
and Cheney again, each in a new process; the result checked against the Python reference every run;
"later runs" is the mean of nine further runs in the same store):

| bounds | measure | Cheney | depth-first | Cheney again (control) |
|---|---|---|---|---|
| guard | first run, ms | 161.8 (137.5-218.5) | 184.5 (141.5-204.1) | 211.2 (135.0-241.9) |
| guard | later runs, ms per run | 78.7 (68.5-87.6) | 78.7 (61.7-98.7) | 78.2 (60.4-83.4) |
| explicit | first run, ms | 199.4 (182.5-296.4) | 205.1 (161.0-330.2) | 211.7 (161.0-238.4) |
| explicit | later runs, ms per run | 77.1 (62.7-122.5) | 96.0 (88.7-109.5) | 89.9 (76.3-104.8) |

Depth-first gains nowhere here: within the spread in guard, 25 % slower in explicit on the later
runs (the control itself is 17 % away from Cheney).

**The decision (S0013 Q2 rule): Cheney stays.** Depth-first would replace it only if it gained on the
microbenchmarks **and** on the corpus program beyond the spread between rounds. It gains on neither:
the one cell where it looks better (the tree walk in explicit mode) is within the spread and
reversed in guard mode, the Kotlin program is equal or slower, its collection pause on the tree is
no shorter, and it needs a stack in the free end of to-space (a trap when the stack meets the
cursor) where Cheney needs none. Only `collector.wasm` of Cheney is committed; nothing in `src` changes.

**The four loops of 3b with collections** (`tools/bench_gc.py --targets jit-x86_64,wasmtime
--rounds 5`, ns per iteration, best of 5 rounds, the targets alternated; run three times from
`git archive` copies, Cheney, depth-first, Cheney; the first and last are the same code):

| loop | 3b (no collection) | Cheney | depth-first | Cheney again | Wasmtime (the three runs) |
|---|---|---|---|---|---|
| churn | 8.9 | 4.8 | 5.5 | 4.9 | 37.3 / 30.5 / 29.7 |
| list | 11.8 | 43.2 | 42.5 | 43.4 | 70.8 / 71.4 / 64.6 |
| casts | 2.7 | 2.8 | 2.3 | 2.2 | 6.7 / 7.6 / 6.3 |
| arrays | 602.0 | 349.8 | 297.5 | 280.2 | 58.6 / 59.1 / 56.4 |

* Churn is 1.8× faster than without a collector (the 3b heap only grew, so every object touched fresh
  pages; now two semispaces are reused) and 6-8× faster than Wasmtime's.
* The list loop is 3.7× slower than in 3b: building 2·10⁵ nodes collects with growth while the list
  is live: a fresh store collects 4 times while building 2·10⁵ nodes (counted with
  `heap.collections`), each copying the list built so far, and at the 25-45 ns per live object of
  the pause measurements below that is about the 31 ns per node added; Wasmtime's 65-71 ns per
  node is still 1.6× more.
* Casts do not allocate in the loop: unchanged. The array loop is still 5-6× Wasmtime's, the
  bulk-memory cost of the 3b section (copy of 8 bytes per iteration); it varies by 25 % between
  the three runs here.
* The depth-first column is within the spread of the two Cheney runs on every loop.

**CoreMark** (`tools/run_coremark_jit.py poc/in/core.wasm`, iterations/s, every self-check passed):
the tree before step 5.3 (5c0ef35, no collector) against HEAD d4be34f, each from its own `git archive`
copy, alternated, 5 pairs per bounds mode. No JIT code of a module without GC changes, so no change is
expected:

| mode | before 5.3: median (range) | HEAD: median (range) |
|---|---|---|
| guard | 16 737 (15 977-17 378) | 16 982 (15 792-18 420) |
| explicit | 14 853 (14 334-16 948) | 15 007 (14 796-15 615) |

The ranges overlap, as in 3b.

## Exceptions in the GC heap (S0013 step 6, 2026-11-16)

Step 6 moves exception objects from the store's arena (D52: 16 bytes bumped per throw, never
freed) into the GC heap (D63: 24 bytes for an `i32` payload, collected). This section measures
the throw, the collection's share, the memory and the instantiation. S0012's throw-cost section
stays as history.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU, Linux 6.18), CPython 3.13.17, wasmtime-py
50.0.1, every process pinned with `taskset -c 2`, `WABOROS_JIT_GC_STRESS`, `_POISON` and `_VERIFY`
unset, `jit-x86_64`. Other agents may have been running (the VM is noisy, S0013 step 5).
* **arena**: the last commit before the throw moved to the heap, 7ee63ce (step 6.1: the heap
  exists for exception modules, the throw still bumps the arena), as a `git archive` copy in a
  fresh directory, run with `PYTHONPATH=<copy>/src:<copy>`. The venv's `waboros` is an editable
  install of the checkout (LESSONS 121), so every run printed `waboros.__file__` first and the
  driver checked it was the copy's.
* **heap**: the working tree at 02c3673 plus this step (`tools/bench_throw.py --median` only).
* **Wasmtime**: wasmtime-py 50.0.1, run by the same tool.
* The same `tools/bench_throw.py` (the working tree's) drove all three; the module, the
  alternation and the check that the results agree are the tool's.

**Throw cost.** `tools/bench_throw.py --rounds 1 --median --targets T --frames 1,10,100` (one
`i32` payload thrown D frames up and caught in a wasm loop; ns per throw-and-catch; 20 000
iterations, 5 000 at D = 100), one process per call. 5 rounds, the order of the three builds
rotated each round, in each bounds mode. Median (min-max) over the 5 rounds, ns:

| bounds | D | arena | heap | Wasmtime |
|---|---|---|---|---|
| guard | 1 | 15 (12-16) | 14 (13-16) | 242 (160-286) |
| guard | 10 | 24 (22-28) | 25 (24-29) | 435 (396-746) |
| guard | 100 | 234 (222-289) | 232 (223-234) | 2 888 (2 566-5 063) |
| explicit | 1 | 11 (10-16) | 19 (16-34) | 174 (168-308) |
| explicit | 10 | 22 (21-27) | 26 (25-40) | 439 (418-779) |
| explicit | 100 | 221 (215-241) | 239 (229-331) | 2 919 (2 681-4 935) |

* In guard mode the arena and the heap are the same within the spread at every D. In explicit mode
  the heap is 4-8 ns slower at D = 1 and 10 (the ranges overlap at D = 10, not at D = 1) and 8 %
  slower at D = 100 with a wider spread. One round per process, five processes: this is the size
  of the evidence, and nothing here shows more than a few ns.
* A throw caught one frame up costs 14-19 ns on the heap, 9-17 times less than Wasmtime's
  174-242 ns. The D = 100 numbers are call depth (as in S0012), not unwinding. They are lower than
  S0012's (991 ns) on another day and with `taskset`; the cause was not looked for.
* Each timed run allocates 20 000 objects of 24 bytes (480 kB), under one semispace, so the rows
  above do not include a collection's cost; the collecting rows follow.

**A payload that must be collected** (scratch driver, not in the tree): `loop(n)` allocates a
struct `(struct (field i32))` per iteration and throws it as the payload of a `(tag (param anyref))`
one frame up; the catch reads the field and adds it up. `nothrow` is the same loop without the
throw (the struct is allocated and read: the allocation's own cost). A global holds an array of
`anyref` with 1 or 10 000 live structs, so each collection has them to copy. 300 000 warm-up
iterations of each loop first (the collector module is compiled once per process, 5-9 ms, S0013
step 5), then 200 000 timed iterations of each; one process per call, 5 rounds with the two
builds alternated; median (min-max) ns per iteration, the collections in the timed run (equal in
all five rounds) and the heap's capacity at the end:

| bounds | live structs | build | throw | collections | nothrow | collections | heap size at the end |
|---|---|---|---|---|---|---|---|
| guard | 1 | arena | 9 (8-12) | 0 | 5 (4-8) | 0 | 33 MiB |
| guard | 1 | heap | 10 (9-18) | 7 | 4 (4-7) | 3 | 2 MiB |
| guard | 10 000 | arena | 10 (9-18) | 0 | 5 (4-8) | 0 | 33 MiB |
| guard | 10 000 | heap | 20 (19-24) | 10 | 7 (7-9) | 3 | 2 MiB |
| explicit | 1 | arena | 11 (9-14) | 0 | 5 (5-8) | 0 | 33 MiB |
| explicit | 1 | heap | 12 (10-16) | 7 | 4 (4-6) | 3 | 2 MiB |
| explicit | 10 000 | arena | 10 (9-12) | 0 | 4 (4-5) | 0 | 33 MiB |
| explicit | 10 000 | heap | 25 (23-42) | 10 | 9 (8-17) | 3 | 2 MiB |

* **The arena's payloads were never freed.** Its exception chunks are roots (the arena scan in
  `collect.py` until step 6), so every struct thrown stayed alive: the heap grew to 33 MiB during
  the warm-up and the timed run did not collect at all. That is why the arena's throw is cheap
  here: it avoided the collections by keeping every payload, at the price of memory. With the
  heap the exception and its payload are garbage after the catch: the heap stays at 2 MiB, and the
  200 000 throws (40 bytes each with the struct) collect 7 times, once per 26 000-29 000 iterations.
* **The collection's share.** With 1 live struct the heap's throw is within the spread of the
  arena's (10 against 9 in guard mode, 12 against 11 in explicit mode). With 10 000 live structs
  (each collection copies an array of 10 000 references and 10 000 structs, 25-45 ns per live
  object, S0013 step 5: 0.25-0.45 ms) it is 10 ns (guard) and 14 ns (explicit) above the same loop
  with 1 live struct: 10 collections, so (20 - 10) ns × 200 000 / 10 = 0.2 ms and
  (25 - 12) ns × 200 000 / 10 = 0.26 ms for one. The collection is a cost of the live set, not of
  the throw: the exception adds 24 bytes to the struct's 16 per iteration, so the throwing loop
  collects more often than `nothrow` (7 collections against 3 with 1 live struct).
  The spread of single runs (up to 2×) does not allow a finer split.

**Memory.** 10 M exceptions thrown, caught and dropped in one process (`i32` payload, the module
of t12; scratch driver, `ru_maxrss` before and after, guard mode, two runs of each build, equal):

| build | peak RSS growth | state at the end |
|---|---|---|
| arena | 153.0 MiB | 2 pages of heap; the arena's 16 bytes × 10⁷ = 152.6 MiB |
| heap | 2.1 MiB | 1 056 pages committed, capacity 2 MiB, 228 collections |

The arena's growth is linear and the heap's is flat: the same 10⁷ throws leave the committed
pages where 10⁶ left them (with 10⁶ throws the growth was 15.2 MiB for the arena and 2.1 MiB for
the heap). The object is 24 bytes against the arena's 16, and is collected.

**Instantiation.** A module with a tag and one function that throws and catches, compiled once,
then instantiated 1 000 times in new `StoreState`s, kept alive (scratch driver; mean µs per
instance, 5 runs alternated, median (min-max); `ru_maxrss` after the 1 000):

| build | µs per instance | RSS after 1 000 instances |
|---|---|---|
| arena | 385 (346-396) | 138 992-139 248 KiB |
| heap | 271 (241-395) | 73 876-74 008 KiB |

* **No new cost.** The plan expected the heap's reservation and header page to be the new cost.
  They are not: from step 6.1 an exception module already had its heap (128 KiB committed, no
  object space, `cap` 0), and the arena build also allocated its first 64 KiB chunk per store.
  Removing the arena saves about 65 KiB of RSS per store ((138 992 - 73 888) KiB / 1 000), the
  size of the chunk, and about 100 µs of the instantiation (the heap's range overlaps the
  arena's in its slowest run; the other four are 241-375).

**CoreMark** was not re-run. Its code does not change in this step (plan section 5; S0013 Changes
6.3 for the identity check), which is the evidence for code without exceptions (S0012's rule). `jit-aarch64` throw cost is not
measured: QEMU is not a benchmark and there is no arm64 hardware here.

## Liveness (S0013 step 7, 2026-11-17)

Step 7 gives each stack map a second bitmap (`live`), runs a backward liveness pass over every
function that has a reference local and a site, and has the collection null the dead reference
slots (D65). This section measures what it costs (compile time, instantiation, the collection) and
what it frees (retention), as section 7 of `docs/plans/S0013-7-plan.md` lays it out. The plan
expected reference-free compile time unchanged (the pass does not run, D4) and recorded the rest.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU, Linux 6.18), CPython 3.13.17, `taskset -c 2`
for every timed process, the GC switches unset unless named, one session, the builds alternated
(the order rotated each round; nothing else ran during the timed parts).
* **base**: a `git archive` of 112d981 (step 6, the last commit before step 7), `src` and `tests`;
  **HEAD**: a `git archive` of 081305e (step 7.3 and its review; `src` is the same as this step's
  tree, the step changes tools, tests and docs). Each run had `PYTHONPATH=<copy>/src:<copy>` and
  the driver checked `waboros.__file__` against the copy (LESSONS 52, 98, 121).
* **NOLIVE**: HEAD with `WABOROS_JIT_NOLIVE=all` (D8: `live = refs`, no pass, the step-6 maps; the
  code bytes are the same): the same-tree control. For the collection tool, which sets no
  environment per build, a copy of HEAD with a `sitecustomize.py` that sets it.
* Scratch drivers (in the session's scratch directory, not in the tree) for everything except
  `tools/bench_gc_collect.py`, which is unchanged.
* CoreMark is **not re-run**: its code and tables are byte-identical to step 6 (S0013 Changes 7.1
  and 7.2, the D35 lists), so there is nothing to time; no `jit-aarch64` timings (QEMU).

**Compile time, reference-free modules** (CoreMark + `hash` + `mono` + `zip`, the 3a method: each
process's fastest of 10 compiles of the four; 30 rounds, one process per build and round; median
(min-max) over the 30 processes in ms, and the paired change, the median of the per-round HEAD/base
ratios, with the rounds in which HEAD was slower):

| target | bounds | base | HEAD | paired |
|---|---|---|---|---|
| `jit-x86_64` | guard | 204.5 (197.9-295.9) | 204.4 (197.6-310.0) | +0.4 % (17/30) |
| `jit-x86_64` | explicit | 231.4 (221.7-287.9) | 232.2 (223.2-329.0) | +0.7 % (16/30) |
| `jit-aarch64` (cross-compiled) | guard | 201.3 (194.6-323.4) | 204.8 (195.5-333.9) | +1.3 % (17/30) |
| `jit-aarch64` (cross-compiled) | explicit | 224.1 (213.8-296.5) | 228.5 (215.9-328.0) | −0.3 % (14/30) |

Unchanged within the spread, as expected: the pass does not run for these modules (D4), and a
profile with the pass wrapped counted 0 runs and 0.0 % for them.

**Compile time, GC modules** (`jit-x86_64`; "GC suite" is the 121 modules of the spec cache's `gc/`
and `exceptions/` that compile, summed; "Kotlin" is `poc/bench/corpus/gc_kotlin.wasm`; the same
method and 30 rounds, three builds per round):

| group | bounds | base | HEAD | NOLIVE | HEAD against base | NOLIVE against HEAD |
|---|---|---|---|---|---|---|
| GC suite | guard | 88.8 (83.3-129.8) | 89.0 (85.7-141.9) | 88.4 (83.2-143.0) | +2.7 % (19/30) | −1.6 % (12/30) |
| GC suite | explicit | 92.7 (90.3-142.9) | 92.3 (86.9-140.9) | 95.4 (88.6-139.9) | +0.0 % (15/30) | +0.9 % (18/30) |
| Kotlin | guard | 121.6 (115.5-189.8) | 130.3 (121.9-198.4) | 127.8 (116.2-194.4) | +4.7 % (24/30) | −2.0 % (12/30) |
| Kotlin | explicit | 134.2 (126.7-230.8) | 136.4 (131.9-215.8) | 136.1 (128.5-159.5) | +2.2 % (19/30) | −2.1 % (9/30) |

The pass's own share, `liveness.live` wrapped with a timer (HEAD, median of 10 compiles of the
group; the wrapper's two clock reads per call are in it):

| group | bounds | pass runs | share of the compile | passes per run |
|---|---|---|---|---|
| GC suite | guard | 50 | 0.45 % (0.42-0.48) | 1 (50) |
| GC suite | explicit | 50 | 0.41 % (0.38-0.42) | 1 (50) |
| Kotlin | guard | 135 | 3.28 % (3.14-3.56) | 1 (109), 2 (25), 3 (1) |
| Kotlin | explicit | 135 | 2.81 % (2.72-2.94) | 1 (109), 2 (25), 3 (1) |

* A compile that has the pass pays 0.4 % (the spec's GC modules, whose functions are small) to
  3 % (the Kotlin program, 4-5 ms of 137-144 ms): the paired +4.7 % and +2.2 % of the table are the
  pass plus the second bitmap per map; NOLIVE (no pass, the second bitmap still written) is 2 %
  below HEAD (1.6-2.1 %) in three of the four rows. The spread of a single process is 15-50 % on this VM, so the
  signs of single rows are weak; the shares are the sharper number.
* **Passes**: the Kotlin program's 135 runs take at most 3 passes, the spec suite's 50 take 1, the
  same counts as in S0013 Changes 7.2 for the Kotlin program; the plan's "loop depth + 2"
  expectation holds (no function in either set needed more). A pathological module, the case D5's
  fallback is for, did not appear.

**Instantiation** (D2's eager, checked decode of `STACKMAPS` at every instantiation; one compile,
then 100 or 1 000 new `StoreState`s kept alive, guard mode; mean µs per instance and the RSS growth
of the loop, `ru_maxrss`; 7 rounds alternated, median (min-max)):

| module | stores | base µs | HEAD µs | base RSS per instance | HEAD RSS per instance |
|---|---|---|---|---|---|
| CoreMark | 1 000 | 366 (298-456) | 491 (397-625) | 63.7 KiB | 83.1 KiB |
| CoreMark | 100 | 380 (292-446) | 512 (366-563) | 60.2 KiB | 80.6 KiB |
| Kotlin | 1 000 | 7 249 (5 997-8 015) | 9 690 (8 100-11 092) | 302.6 KiB | 476.7 KiB |
| Kotlin | 100 | 7 737 (5 424-8 451) | 8 577 (7 034-11 196) | 288.0 KiB | 464.6 KiB |

* **This is a cost the plan did not expect to be this size** (before step 7.5, below). Every instantiation now decodes the
  table (the walk's lazy decode, which only a store that collected or checked paid, is gone, 7.1):
  +125 µs (+34 %) for CoreMark and about +2.4 ms (+34 %) for the Kotlin program at 1 000 stores,
  and +19 KiB and +174 KiB of resident memory per instance. `gc.decode` alone, timed on the
  finished table: 54 µs for CoreMark (108 sites, 1 736 bytes, 7.4 KiB of Python objects kept) and
  1.7 ms for the Kotlin program (907 sites, 20 332 bytes, 72 KiB): 40-70 % of the time and about
  40 % of the memory; the rest was not attributed. The decode result depends only on the compiled
  module, so it could be done once per `Compiled` and shared by its instances (a source change,
  not made here: the step's scope is measurement; open question in S0013).
* The ranges overlap in the 100-store rows (the spread is 30-50 %); the medians and the RSS growth
  (which has no noise to speak of: 63 744 against 83 072 KiB over 1 000 CoreMark stores) agree.

After step 7.5 (the table decoded once per `Compiled`, `Compiled.sites`; same driver, HEAD d2a4b4c
as the base, 7 rounds alternated, median (min-max); the base column is the per-instance decode):

| module | stores | d2a4b4c µs | 7.5 µs | d2a4b4c RSS per instance | 7.5 RSS per instance |
|---|---|---|---|---|---|
| CoreMark | 1 000 | 477 (446-539) | 397 (311-536) | 83.1 KiB | 63.7 KiB |
| CoreMark | 100 | 527 (366-594) | 422 (292-459) | 79.4 KiB | 58.9 KiB |
| Kotlin | 1 000 | 9 021 (8 155-10 318) | 6 984 (6 680-8 300) | 476.3 KiB | 302.7 KiB |
| Kotlin | 100 | 9 413 (7 254-10 580) | 6 143 (5 418-8 015) | 465.9 KiB | 289.3 KiB |

The RSS per instance is back at the 112d981 figures (63.7 and 302.6 KiB at 1 000 stores). The time
drops by 17-35 % against d2a4b4c in the same run; against the 112d981 rows above it is lower for
Kotlin and still higher for CoreMark (397 against 366 µs), but those rows come from another run on
a machine that was faster then (d2a4b4c: 491 µs there, 477 µs here), so only the two columns of
this table compare.

**Collection pause** (`tools/bench_gc_collect.py --builds base=B,live=H,nolive=N,live2=H --rounds 9
--bounds guard|explicit`: the tool of step 5.7, each heap about 10⁶ live objects, six collections
timed; `live2` is HEAD again, the control; median (min-max) of the mean pause in ms; these
collections have few frames, so the liveness work is the table decode per frame and nothing else):

| bounds | heap | base | HEAD | NOLIVE | HEAD again (control) |
|---|---|---|---|---|---|
| guard | list | 36.0 (26.5-41.2) | 35.8 (26.4-45.1) | 30.7 (26.5-45.9) | 37.5 (26.5-42.4) |
| guard | tree | 46.4 (34.7-59.7) | 41.5 (35.0-55.5) | 38.7 (34.8-51.3) | 48.6 (34.9-57.6) |
| guard | array | 29.9 (28.2-43.3) | 32.1 (26.5-40.8) | 29.6 (26.4-42.4) | 31.4 (26.1-42.5) |
| explicit | list | 46.9 (29.4-52.2) | 31.8 (29.7-51.9) | 40.2 (28.7-51.9) | 37.9 (29.5-48.2) |
| explicit | tree | 49.4 (39.3-69.9) | 46.7 (39.4-68.8) | 48.7 (42.4-61.1) | 55.6 (41.8-65.8) |
| explicit | array | 45.3 (30.1-52.9) | 39.1 (30.8-42.1) | 36.5 (29.7-50.3) | 43.7 (30.0-52.1) |

No change beyond the spread: the control differs from HEAD by up to 9 ms, base from HEAD by up
to 15 ms (explicit list, base the slower); the mutator's walk time after a collection (ns per object, not repeated here) is within the spread too.

**The nulling, per frame** (scratch driver: a recursion 10 000 deep in which each frame has two
reference locals and the first is dead at the call (its last read is before it); the leaf allocates
10⁶ small structs, so about 20 collections walk all the frames; mean collection pause divided by
the depth, 15 rounds alternated, HEAD pooled with a second HEAD process per round, median
(min-max), ns per frame). **A**: the dead local holds a fresh struct per frame (HEAD copies half
as many objects); **B**: it holds one shared struct, so the copy is the same and only the nulling
differs:

| variant | base | HEAD | NOLIVE | collections in the run |
|---|---|---|---|---|
| A, a fresh struct | 4 465 (2 960-5 535) | 6 256 (4 040-8 238) | 4 150 (3 207-5 996) | base 22, HEAD 18, NOLIVE 22 |
| B, a shared struct | 4 049 (2 872-5 882) | 5 715 (4 075-7 699) | 4 490 (3 436-6 422) | 18 in all three |

* **Nulling a frame's dead slot costs about 1.2-2.1 µs** in the Python gatherer (HEAD against
  NOLIVE in B: 5 715 against 4 490; against base 4 049), a pause of 57 ms against 45 ms for 10 000
  frames. The whole gather is 4-6 µs per frame, so the nulling adds 25-50 % to it; a collection
  with few frames, as the table above, has no frames to pay it. The spread is large: two HEAD
  processes of the same build differed by 25 % in the first, 9-round run.
* In A, HEAD collects 18 times where base and NOLIVE collect 22: the dead struct of each frame is
  not copied, so the live set is smaller and the allocation reaches the limit later.

**Retention** (a scratch driver; t24's module of `tests/jit/test_gc_roots.py`: a 16 MiB array held
only by a dead local while a loop allocates, with the test's switches `WABOROS_JIT_GC_STRESS`,
`_POISON` and `_VERIFY` on so that each allocation collects; `go(3)` twice, then `go(100)`; four
runs of each build, one process each):

| build | collections after `go(3)` ×2 | live bytes after the last collection | collections after `go(100)` | `go(100)`, ms | heap capacity |
|---|---|---|---|---|---|
| base | 7 | 16 777 248 | 108 | 7 670-8 696 | 64 MiB |
| HEAD | 7 | 16 | 108 | 150-218 | 64 MiB |
| NOLIVE | 7 | 16 777 248 | 108 | 7 597-8 679 | 64 MiB |

The array is copied by every collection without liveness (16 MiB each, so 100 collections cost
8 s) and by none with it: 35-58 times faster, and the heap does not hold it. NOLIVE equals base
exactly, as D8 says.

**The Kotlin program** (`gc_kotlin`, `run` in a fresh store; the corpus's stub host; 9 alternated
rounds per bounds mode, each build in a process of its own; first `run`, then the mean of nine
more in the same store; median (min-max) ms):

| bounds | build | first run | later runs, per run | collections, first run | pause in the first run |
|---|---|---|---|---|---|
| guard | base | 243 (209-278) | 106 (78-123) | 36 | 166 (143-194) |
| guard | HEAD | 223 (174-278) | 92 (76-110) | 36 | 151 (113-194) |
| guard | NOLIVE | 238 (173-302) | 95 (79-123) | 36 | 162 (120-214) |
| explicit | base | 281 (209-304) | 116 (105-125) | 36 | 192 (143-207) |
| explicit | HEAD | 271 (191-328) | 116 (100-137) | 36 | 185 (131-217) |
| explicit | NOLIVE | 279 (225-309) | 118 (107-122) | 36 | 192 (157-213) |

The run takes the same time on all three (the ranges overlap in every column) and makes the same 36
collections, 7.6 per later run; the result is equal (13887334026647758917, the corpus's reference).
At the end of the first run the heap holds **14 879 704 bytes on HEAD against 15 928 248 on base
and on NOLIVE** (1 048 544 fewer, 6.6 %); the capacity is 32 MiB for all. So the Kotlin program
shows the feature working (a 1 MiB object stops being retained) but its live set is mostly real,
and the saving is small. A first draft ran the Kotlin program after t24's stress stage in the
same process and showed HEAD 50-100 ms slower than base in the first run; with `run` as the first
work of a fresh process, as here, it does not reproduce (the cause was not looked for; LESSONS
129).

**Summary.** Reference-free code and compile time: unchanged. GC compile time: the pass is 0.4-3 %
of the compile. A collection with few frames: unchanged; per frame, the nulling costs 1.2-2.1 µs.
Retention: a 16 MiB dead local freed (a stress loop 35-58 times faster), the Kotlin program's heap
6.6 % smaller. **Instantiation: +34 % and +19 to +174 KiB per instance, the one cost larger than
planned**; step 7.5 (a decode per `Compiled`, not per instance) removed it (the table above).

## `pyc` on PyPy: the module namespace (2026-11-19)

**Finding (maintainer).** The package's `pyc` ran CoreMark on PyPy about 6.5 times slower than the
PoC (`poc/w2py.py`, loaded as a real module through `importlib`): `load()` and
`PycTarget.instantiate()` executed the generated code in a plain dict `{"__name__": ...}`. PyPy keeps
a module's globals in a cell dict whose lookups its JIT folds into constants; in a plain dict every
read of `M`, `U32`, `G0` or a function `fN` is a dict lookup with guards (PyPy `jit-summary`: 34 167
guards against the PoC's 12 732). The generated source itself was not the cause. Fix: both sites run
the code in `ModuleType(...).__dict__` (`pyc._namespace`; `tests/test_pyc.py`
`test_generated_code_runs_in_a_module_namespace`).

**CoreMark, `tools/run_coremark_pyc.py poc/in/core.wasm`, it/s, every run "Correct operation
validated".** Maintainer's container, x86-64, 2 vCPU, `taskset -c 1`, branch `gc` after S0014 step 1:

| Python | before (plain dict) | after (module `__dict__`) | PoC `w2py`, same machine |
|---|---|---|---|
| PyPy 7.3.23 (3.11.15) | 526 / 534 | 3 249 / 3 281 | 3 359 / 3 363 |
| PyPy 7.3.19 (3.10.16) | 499 / 515 | 3 240 / 3 303 | 3 390 / 3 286 |
| CPython 3.13.17 (isolated wrapper) | 156 | 161 | — |

Checked by the orchestrator (dev VM, `taskset -c 2`, PyPy 3.11.17, rounds alternated): before 400 /
405, after 2 941 / 3 085. CPython is unaffected within the noise. Earlier PyPy rows of the package's
`pyc` in this file (S0010 step 0, the switch VM) measured the plain dict and are low by about that
factor; the PoC rows were right.


## GC heap: committed bytes (S0014 step 4.2, 2026-11-20)

D69 commits the GC heap's regions apart (the header page and the type area as records are written,
the whole tid map with the first function-type record, the semispaces) instead of from its start.
This section measures what a store commits, before and after.

Conditions: the dev VM (Intel Xeon @ 2.10 GHz, 4 vCPU, Linux 6.18), CPython 3.13.17, `jit-x86_64`,
the GC switches unset. **before**: the working tree just before the change; **after**: with it;
one session. Committed bytes are deterministic (no timing), so the builds were not alternated.
Linux counts what `mprotect` makes read-write in `VmData` (and against RLIMIT_DATA), as Windows
counts `MEM_COMMIT` against the commit charge; RssAnon does not move (the pages are not touched).
The heap's own figure is `GcHeap.committed` (after) or the reservation's contiguous commit (before).
Scratch drivers, not committed: a store per row built through `tests.jit.test_compiler.build`,
`VmData` read from `/proc/self/status` around the instantiation and the first call (each row's
second run, after a warm-up).

| case (`VmData` growth) | before | after |
|---|---|---|
| a module without GC, instantiation (its value stack; no heap) | +1.0 MiB | +1.0 MiB |
| a struct type, no allocation: instantiation | +1.125 MiB | +1.125 MiB |
| a non-final function type with `call_indirect`, no allocation: instantiation | +65.0 MiB | +5.125 MiB |
| one `struct.new`: the first call | +65.875 MiB | +2.0 MiB |
| the heap of a store with one struct (`committed`) | 66.0 MiB | 2.125 MiB |

Per spec file of `gc/` and `exceptions/` (the largest heap a file makes; each makes one, `tag` and
`binary-gc` none): before 67 584 KiB for each file that allocates, 65 536 KiB for
`gc/type-subtyping` (function-type records, no object), 64 KiB for `gc/i31`; after 2 176 KiB,
4 224 KiB (the tid map is 4 MiB of it) and 64 KiB. Sum over the 22 files: 1 282 112 KiB before,
43 456 KiB after.

A commit limit (the mechanism of LESSONS 135): RLIMIT_DATA set to the current `VmData` + 256 MiB,
then live stores each allocating one struct. Before: four stores fit and the fifth failed (`OSError` ENOMEM,
`VmData` +202 MiB; `execmem._retry` freed the dropped warm-up store once); after: all 16 fit, `VmData` +47 MiB. The test is
`tests/jit/test_gc_commit.py::test_live_stores_fit_under_a_commit_limit` (Linux).

## C-ABI boundary between instances (prototype, 2026-11-21)

What a C-ABI boundary at function records (D70) costs on `jit-x86_64`, measured with a scratch
prototype in which **every** call through a record takes the C path: a 16-byte stub before each
body (`endbr64; lea rdx, [rip + 5]; jmp centry`) is the record's `code`; one `centry` per module
(saves r12-r15, sets up r15/r12/r13/r14, calls the body; a site with shift 0); every
`call_record`, `call_indirect` and `call_ref` pushes and pops rsi, rdi and r8-r11 (the pool
registers SysV lets a callee clobber), calls `[record]` with rdi = context, rsi = frame, and
reloads r13/r14. Tail calls: the first cross-context hop through `tail_switch`, which now saves
those six registers (restore frame 64 bytes); later hops unwind the module's `centry` frame and
jump to the foreign C entry.

* Date: 2026-11-21. Code: branch `gc` after S0014 step 4.3; four copies of `src/waboros` on
  `PYTHONPATH`, not committed: **base** (as is), **basepad** (base with 16 bytes of `int3` before
  each function: the placement control for the stubs), **cabi** (the prototype), **cabi2** (cabi
  plus a fast path: a record of the caller's own context is called at its internal body).
* Machine: Intel Xeon @ 2.10 GHz, 4 vCPU cloud VM, Linux 6.18; CPython 3.13.17; guard mode.
* Commands, under `taskset -c 2`, variants alternated round by round in one session: the scratch
  driver `xcall.py` (10⁷ loop iterations with one call each, median of 5 rounds per run;
  option 1: 10⁵), `tools/run_calls_bench.py --targets jit-x86_64 --rounds 5`,
  `tools/run_coremark_jit.py poc/in/core.wasm`. Session 1: 5 rounds of base, cabi, cabi2;
  session 2: 6 rounds of all four. Every CoreMark run passed its self-check.
* Correctness of cabi: the spec suite with `WABOROS_JIT_WALK_CHECK=1` 64 229 pass, 0 fail, in guard
  and in explicit mode; `gc` and `exceptions` with the three GC switches 905 pass, 0 fail;
  `tests/jit/test_tail.py` passes (10⁵ cross-instance tail hops in a 256 KiB thread). 53 tests of
  `tests/jit` fail on fixed shapes only (one more site per module, one more walk frame per
  cross call, code offsets moved by 16).

Median of the run medians (range over runs), session 1 / session 2:

| case | base | basepad | cabi | cabi2 |
|---|---|---|---|---|
| `call` of another instance's function (ns) | 2.60 / 2.67 | – / 2.68 | 4.42 / 4.37 | 5.07 / 5.04 |
| `call_indirect`, own table (ns) | 3.79 / 3.79 | – / 3.00 | 4.51 / 4.57 | 3.45 / 3.54 |
| `call_indirect` to another instance's function (ns) | 3.14 / 3.45 | – / 2.93 | 4.56 / 4.53 | 5.34 / 5.86 |
| direct call, code unchanged (ns) | 2.02 / 2.35 | – / 1.90 | 1.96 / 1.94 | 1.96 / 1.93 |
| option 1: a host function calling into another store (µs) | 13.8 / 13.5 | – / 13.0 | 13.1 / 13.7 | 13.4 / 13.8 |
| CoreMark (it/s) | 17 216 / 16 443 (15 620-18 437) | – / 17 054 (16 023-17 224) | 18 095 / 17 353 (16 255-18 880) | 17 676 / 17 657 (16 897-18 932) |
| calls `leaf` (ns) | 1.96 / 1.98 | – / 1.96 | 2.11 / 1.92 | 1.86 / 1.96 |
| calls `fib(27)` (ns) | 2.58 / 2.66 | – / 2.92 | 3.06 / 2.96 | 2.87 / 2.98 |

Reading: the C path costs about **+1.7 ns per cross-instance call** and about **+1.5 ns per
`call_indirect`** against the placement control (3.00 → 4.51-4.57 ns; against base without the
control it looks like +0.7 ns, corrected 2026-11-21). CoreMark sorts through function pointers, yet its variants differ by less than
one variant's own spread (about 17 %): no loss is measurable, and the apparent gain of cabi is
placement, since basepad gains too. `fib` and `leaf` run code that did not change; their shift
is placement as well (LESSONS 51, 139). cabi2's fast path gains nothing beyond the noise. A call
through the host into another store (D64's only path between compilers) is about 5 000 times a
direct cross-instance call. CoreMark code: 34 547 bytes (base), 35 011 (basepad), 35 057 (cabi),
35 159 (cabi2). Not measured: aarch64, and a store that really mixes two compilers.

## The boundary convention on `jit-x86_64` (S0015 step 1, 2026-11-22)

What S0015 step 1 costs on `jit-x86_64`: every function record's `code` is a C entry (a 16-byte
stub before each body and host thunk, one `centry` per module), every call through a record saves
`rsi rdi r8`–`r11` around it, the runtime's `entry` calls C entries, and tail calls hop by
return-then-jump. aarch64 is unchanged (D35 lists identical).

* Date: 2026-11-22. Code: branch `gc`, the S0015 step-1 working tree against the commit before it
  ("S0015 approved; threads section (D58)"); three copies of `src` on `PYTHONPATH`, not
  committed: **base** (that commit), **basepad** (base with 16 bytes of `int3` before each body
  and host thunk and 75 bytes, the size of `centry`, after the last thunk: the placement control,
  LESSONS 139), **new** (step 1).
* Machine: Intel Xeon @ 2.10 GHz, 4 vCPU cloud VM, Linux 6.18; CPython 3.13.17; default bounds
  mode (guard).
* Commands, under `taskset -c 2`, variants alternated round by round, 6 rounds in one session:
  `tools/run_coremark_jit.py poc/in/core.wasm` (every run passed its self-check), the scratch
  cross-call driver `xcall.py` of the prototype (10⁷ loop iterations with one call each, median of
  5; `host_xstore` 10⁵), `tools/run_calls_bench.py --targets jit-x86_64 --rounds 5`.

Median of the 6 rounds (range):

| case | base | basepad (control) | new | new − basepad |
|---|---|---|---|---|
| `call` of another instance's function (ns) | 2.42 (2.37-2.55) | 2.38 (2.32-2.44) | 4.19 (4.13-4.81) | +1.8 ns |
| `call_indirect`, own table (ns) | 3.31 (3.19-3.57) | 2.98 (2.85-3.03) | 4.44 (4.41-5.23) | +1.5 ns |
| `call_indirect` to another instance's function (ns) | 2.94 (2.90-3.10) | 2.88 (2.85-3.12) | 4.56 (4.42-5.30) | +1.7 ns |
| direct call, code unchanged (ns) | 1.75 (1.70-1.88) | 1.71 (1.67-1.72) | 1.76 (1.67-1.93) | within the spread |
| a host function calling into another store (µs) | 12.1 (11.6-13.5) | 11.9 (11.7-12.5) | 12.3 (11.9-22.9) | within the spread |
| CoreMark (it/s) | 17 698 (16 788-18 559) | 19 505 (18 451-19 799) | 19 406 (16 016-20 012) | within the spread |
| calls `leaf` (ns) | 1.69 (1.67-1.92) | 1.69 (1.62-3.43) | 1.69 (1.59-3.66) | none |
| calls `fib(27)` (ns) | 2.25 (2.20-2.73) | 2.42 (2.23-3.57) | 2.35 (2.14-4.09) | within the spread |

* CoreMark code: 34 547 bytes (base), 35 118 (basepad), 35 085 (new, +1.6 %).
* Native stack per level of a recursion until `STACK_OVERFLOW` (scratch driver, a 128 KiB
  `max_wasm_stack`, no pinned locals): a direct call 16 bytes before and after (8 192 → 8 189
  levels); `call_indirect` 32 → 112 bytes (4 096 → 1 170 levels), from the six saved registers,
  the C entry's frame and its return address. With the default 512 KiB that is about 4 680
  levels through `call_indirect`.

Reading: as in the prototype, a call through a record costs about **+1.5 to +1.8 ns** against the
placement control, and CoreMark does not move beyond the control: base to basepad is the placement
effect alone (+10 %), and new is within basepad's spread. Single rounds of every variant (base
included) were up to twice as slow when the VM was disturbed, which the medians absorb. The hop
compare on every C-entry return is included in these numbers. Not measured: aarch64 (S0015
step 3), the Win64 entry's xmm saves.

**The own-context path (D71, same date, a second session).** After the step-1 review, a record of
the caller's own context is called at its body. Same machine and commands; 6 rounds alternating
base, basepad, **step 1** (the code above) and **fast** (step 1 with D71):

| case | base | basepad | step 1 | fast |
|---|---|---|---|---|
| `call` of another instance's function (ns) | 2.42 (2.36-2.45) | 2.60 (2.35-3.73) | 4.25 (4.08-4.99) | 4.28 (4.21-4.63) |
| `call_indirect`, own table (ns) | 3.40 (3.19-4.06) | 3.53 (2.98-4.32) | 4.57 (4.41-5.39) | 2.67 (2.53-3.06) |
| `call_indirect` to another instance's function (ns) | 3.00 (2.85-3.20) | 3.17 (2.89-4.33) | 4.51 (4.46-4.91) | 4.79 (4.72-5.31) |
| direct call (ns) | 1.71 (1.69-1.88) | 1.89 (1.69-2.87) | 1.74 (1.66-3.55) | 1.75 (1.67-2.05) |
| a host function calling into another store (µs) | 11.9 | 13.4 | 12.8 | 12.5 |
| CoreMark (it/s) | 17 550 (16 089-17 832) | 17 614 (16 864-19 014) | 18 636 (17 279-19 677) | 18 119 (17 337-19 436) |
| calls `leaf` / `fib(27)` (ns) | 1.76 / 2.37 | 1.70 / 2.40 | 1.77 / 2.44 | 1.69 / 2.36 |

CoreMark code: 35 187 bytes with fast (+102 over step 1, +1.9 % over base). Native stack until
`STACK_OVERFLOW` (scratch driver `depth2.py`, levels at a 128 KiB / 512 KiB `max_wasm_stack`,
bytes a level):

| recursion | base | step 1 | fast | Wasmtime (512 KiB, the step-1 review) |
|---|---|---|---|---|
| direct `call` | 8 192 / 32 768 (16) | 8 189 / 32 765 (16) | 8 189 / 32 765 (16) | 32 761 |
| `call_indirect`, own table | 4 096 / 16 384 (32) | 1 170 / 4 681 (112) | 8 189 / 32 765 (16) | 16 380 |
| across instances, in calls (A's `call_indirect` to B, B's `call` of A's import; the review's `xdepth.py`, 512 KiB) | 16 383 calls (32 bytes a call) | 4 680 (112) | 4 680 (112) | 21 840 calls (about 24 bytes a call) |

Reading: the own-table `call_indirect` is now faster than before S0015 (2.67 ns against basepad's
3.53) and recurses as deep as a direct call, twice Wasmtime's depth; recursion across instances reaches 4 680 calls against Wasmtime's 21 840
and 16 383 before S0015; calls into another instance
keep the C path's cost, and a `call_indirect` to another instance pays the context compare on top
(+0.3 ns). CoreMark stays within the spread. The cross-instance stack cost was the deviation
D71 first proposed; the maintainer rejected it, and the next paragraph removes it.

**The same-compiler path (D71 accepted, same date, a third session).** A record of another
context whose `HOST_BRIDGE` word is the caller's (the same compiler) is called at its body with a
context switch, as before S0015; `tail_switch` serves it too. Same machine and commands, the
cross-call driver and CoreMark under `taskset -c 2`; 6 rounds alternating **basepad**, **fast**
(the previous paragraph's code) and **same** (fast with this path):

| case | basepad | fast | same | same − basepad |
|---|---|---|---|---|
| `call` of another instance's function (ns) | 2.39 (2.32-2.52) | 4.29 (4.12-4.48) | 3.09 (2.94-3.73) | +0.7 ns |
| `call_indirect`, own table (ns) | 3.07 (2.94-3.82) | 2.59 (2.52-2.62) | 2.65 (2.61-3.11) | −0.4 ns |
| `call_indirect` to another instance's function (ns) | 2.98 (2.89-3.52) | 4.88 (4.78-5.15) | 3.50 (3.30-3.93) | +0.5 ns |
| direct call (ns) | 1.69 (1.67-1.87) | 1.69 (1.66-2.06) | 1.77 (1.70-1.89) | within the spread |
| a host function calling into another store (µs) | 12.2 | 12.2 | 12.3 | within the spread |
| CoreMark (it/s) | 18 631 (18 073-18 911) | 18 785 (18 151-19 519) | 18 802 (17 955-19 468) | within the spread |
| calls `leaf` / `fib(27)` (ns) | 1.68 / 2.33 | 1.69 / 2.36 | 2.22 / 2.56 | noise: rounds 5 and 6 of every variant ran at up to twice the time |

CoreMark code: 35 403 bytes (+216 over fast: CoreMark has record calls, each with the new path).
Depth until `STACK_OVERFLOW` (`depth2.py`, 128 KiB / 512 KiB; `xdepth.py`, 512 KiB):

| recursion | base | fast | same |
|---|---|---|---|
| direct `call` | 8 192 / 32 768 (16) | 8 189 / 32 765 (16) | 8 189 / 32 765 (16) |
| `call_indirect`, own table | 4 096 / 16 384 (32) | 8 189 / 32 765 (16) | 8 189 / 32 765 (16) |
| across instances, `depth2.py` (A → B → A pairs) | 2 048 / 8 192 (32 a call) | 585 / 2 341 (112) | 2 048 / 8 192 (32) |
| across instances, `xdepth.py` (calls) | 16 383 | 4 680 | 16 382 (one C-entry frame at the bottom) |

Reading: recursion across instances is back to the code before S0015 (32 bytes a call; Wasmtime
21 840 calls, about 24 bytes), and a cross-instance call costs about +0.5 to +0.7 ns over the
placement control instead of +1.9 (the compare of the two `HOST_BRIDGE` words and the
`code + 16` computation; not optimised further). The C path's cost (112 bytes, +1.5 to +1.8 ns)
now applies only to a callee of another compiler; no such compiler exists yet, so it is
measured with hand-made C entries in tests only. Not measured: aarch64 (S0015 step 3).

## The boundary convention on `jit-aarch64` (S0015 step 3, 2026-11-22): depth and code size

What S0015 step 3 costs on `jit-aarch64` in native stack and code: 12-byte C entries and a
per-module `centry`, record calls on D71's three paths, the 80-byte `tail_switch` restore frame.
QEMU's timings mean nothing for native code; the native timing below is the `compare` mode of
`.github/workflows/placement-arm.yml` (`tools/bench_compare.py`: base, the placement control
basepad, new; CoreMark, the calls benchmark, a cross-instance call and an own-table
`call_indirect`, alternated).

* Date: 2026-11-22. Code: branch `gc`, the step-3 working tree (**new**) against commit `9599795`
  (**base**; the commit after it, D72, changes docs only, so its code is base's); **basepad** is base with
  `tools/bench_compare.py --pad-control` (12 bytes of `nop` before each body and host thunk, 88,
  the size of `centry`, after the last). The control covers the stubs and `centry` only, not
  the longer record-call and tail-call sequences: those are the +300 bytes below.
* Depth: QEMU 8.2 user mode on the Intel Xeon host, CPython 3.13.18 aarch64; a native stack's
  arithmetic does not depend on the emulator. The driver (scratch, not committed) builds the
  modules `DEPTH` (own table) and `XA` + `XB` (across instances) of `tests/jit/test_boundary.py`
  and a direct twin of `DEPTH` (`call $f` instead of the `call_indirect`) with
  `StoreState(max_wasm_stack=128 << 10)` and `512 << 10`, calls `f(0)` until `STACK_OVERFLOW`
  and reads the level count from the global `$n` (across instances, twice `XA`'s count: one call
  each way); bytes a level = the stack size / the count. `test_boundary.py`'s
  `test_recursion_*` checks are looser than these values on purpose: 40 bytes a level own-table
  (measured 32) and 52 a call across instances (measured 48), to absorb the entry's frames. Code: CoreMark compiled
  by `jit-aarch64` on the x86-64 host (D35: the same bytes as under QEMU), the code area without
  the data.

| recursion | base | new |
|---|---|---|
| direct `call` (one pin) | 4 096 / 16 384 (32) | 4 094 / 16 382 (32) |
| `call_indirect`, own table | 2 731 / 10 923 (48) | 4 094 / 16 382 (32) |
| across instances (A's `call_indirect` to B, B's `call` of A's import), calls | 2 732 / 10 924 (48) | 2 730 / 10 922 (48) |

| CoreMark code (bytes) | base | basepad | new |
|---|---|---|---|
| guard | 29 284 | 29 744 | 30 044 (+2.6 %; +300 over the control) |
| explicit | 37 372 | 37 832 | 38 132 (+2.0 %; +300 over the control) |

**Native timing** (2026-11-23): GitHub `ubuntu-24.04-arm` runner (Neoverse-N2), CPython 3.13,
`placement-arm.yml` compare run 45169731213 on the step-3 commit against base `9599795`,
6 alternated rounds, median (min-max):

| case | bounds | base | basepad | new |
|---|---|---|---|---|
| CoreMark (it/s) | guard | 19 465 (19 445-19 472) | 19 524 (19 430-19 564) | 19 521 (19 409-19 559) |
| CoreMark (it/s) | explicit | 17 449 (17 437-17 462) | 17 283 (17 262-17 294) | 17 272 (17 262-17 304) |
| calls `leaf` / `fib` (ns) | guard | 3.25 / 2.42 | 3.25 / 2.46 | 3.25 / 2.46 |
| cross-instance call (ns) | guard | 3.29 | 3.29 | 3.30 |
| own-table `call_indirect` (ns) | guard | 3.62 | 3.57 | **3.25** |
| cross-instance call (ns) | explicit | 3.29 | 3.29 | 3.32 |
| own-table `call_indirect` (ns) | explicit | 3.61 | 3.59 | **3.25** |

Reading: against the placement control, CoreMark is unchanged in both modes (new within 0.1 % of
basepad; explicit base's +1 % over both is placement, as the control shows); a cross-instance call
of the same compiler costs the same as before S0015 (+0.01-0.03 ns, within the range); the
own-table `call_indirect` is 0.3 ns faster (D71's fast path). The C path between compilers is not
timed natively (no second compiler; x86-64 numbers above).

Reading: as on x86-64 (D71), the own-table `call_indirect` now costs a direct call's stack (32
bytes a level, 48 before), a call into another context of this compiler costs what it did before
S0015, and one C-entry frame (48 bytes) sits at the bottom of each entry. The +300 bytes over the
control are the three-path record calls (about 31 instructions each, 9 before).

## `jit-sljit-x86_64` on the boundary: depth and compile time (S0016 step 1, 2026-11-24)
* Date: 2026-11-24
* Commit: the S0016 step-1 working tree, on top of the spec amendment "frames without a pre-pass"
  (`tests/sljit/`, `native/` getters; no change to the core or to the Python backends)
* Machine: Intel Xeon @ 2.10 GHz, 4 vCPU (the sandbox)
* Python: CPython 3.13.17
* Command (depth): a scratch driver (`depth.py`, not committed) that builds `test_boundary.py`'s
  `DEPTH` (own-table `call_indirect`), its direct twin (`call $f`), and `XA` + `XB` (across
  instances; across compilers with `XA` by one target and `XB` by the other) with
  `StoreState(max_wasm_stack=128 << 10)` and `512 << 10`, calls `f(0)` until `STACK_OVERFLOW` and
  reads the level count from `$n` (across instances: twice `XA`'s count, one call each way);
  Wasmtime 50.0.1 through wasmtime-py with `Config.max_wasm_stack = 512 << 10` (`depth_wt.py`).
* Command (compile time): a scratch driver (`ctime.py`) that compiles `poc/in/core.wasm` with
  `TARGETS[t]().compile` on `jit-x86_64` and `jit-sljit-x86_64` alternately, 7 rounds after one
  warm-up, under `taskset -c 2`, `WABOROS_JIT_BOUNDS=guard` then `explicit`; median (range).
* Result, depth (levels at 128 KiB / 512 KiB, bytes a level):

| recursion | `jit-x86_64` | `jit-sljit-x86_64` | Wasmtime 50.0.1 (512 KiB) |
|---|---|---|---|
| direct `call` | 8 189 / 32 765 (16) | 8 190 / 32 766 (16) | 32 762 |
| `call_indirect`, own table | 8 189 / 32 765 (16) | 8 190 / 32 766 (16) | 16 381 |
| across instances (calls) | 4 096 / 16 384 (32) | 4 096 / 16 384 (32) | 21 842 |
| across compilers, either way (calls) | 1 260 / 5 042 (104) | (the same chain) | — |

* Result, CoreMark compile time and code size (bytes, the code without the data area):

| bounds | `jit-x86_64` | `jit-sljit-x86_64` |
|---|---|---|
| guard | 41 ms (40-46), 34 879 | 42 ms (38-46), 35 617 |
| explicit | 68 ms (63-71), 43 876 | 63 ms (61-69), 47 094 |

* Conditions: in-process, one store per measurement, no walk check. Across compilers a pair
  costs `jit-x86_64`'s C path (112 bytes) plus `jit-sljit`'s (96: a 16-byte caller frame, `ccall`'s
  48 and the callee's 32-byte centry), 104 a call on average. Reading: `jit-sljit`'s internal
  frames cost what `jit-x86_64`'s do (S0016 "Frame size": the record helpers keep the context
  and C-path saves out of the body frames); its compile time is within the spread of
  `jit-x86_64`'s. No run-time speed is claimed here (CoreMark: S0016 step 6).

## `jit-sljit-aarch64` on the boundary: depth (S0016 step 5, 2026-11-24)
* Date: 2026-11-24
* Commit: the S0016 step-5 working tree (`tests/sljit/` aarch64 paths, `native/`'s page-aligned
  buffer and constants; no change to the core or to the Python backends)
* Machine: QEMU 8.2.2 user mode on the Intel Xeon @ 2.10 GHz host (4 vCPU), CPython 3.13.18
  aarch64; a native stack's arithmetic does not depend on the emulator
* Command: `python3 tools/run_arm64.py depth.py`, step 1's scratch driver (not committed) with the
  pair `jit-aarch64` / `jit-sljit-aarch64`: `DEPTH` (own-table `call_indirect`), its direct twin
  and `XA` + `XB` of `tests/jit/test_boundary.py`, `StoreState(max_wasm_stack=128 << 10)` and
  `512 << 10`, `f(0)` until `STACK_OVERFLOW`, the level count from `$n` (across instances and
  compilers: twice `XA`'s count). Both targets in one session, the same modules. Wasmtime
  50.0.1 (wasmtime-py for aarch64, `.cache/arm64-site`) under the same QEMU with
  `Config.max_wasm_stack = 512 << 10` (step 1's `depth_wt.py` through `tools/run_arm64.py`).
* Result (levels at 128 KiB / 512 KiB, bytes a level):

| recursion | `jit-aarch64` | `jit-sljit-aarch64` | Wasmtime 50.0.1 (512 KiB) |
|---|---|---|---|
| direct `call` (one pin) | 4 094 / 16 382 (32) | 4 095 / 16 383 (32) | 32 756 |
| `call_indirect`, own table | 4 094 / 16 382 (32) | 4 095 / 16 383 (32) | 16 378 |
| across instances (calls) | 2 730 / 10 922 (48) | 2 730 / 10 922 (48) | 21 838 |
| across compilers, either way (calls) | 1 092 / 4 370 (120) | (the same chains) | — |

* Before the step-5 amendment ("aarch64 has no xcall"), with an `xcall` helper as on x86-64, the
  same run gave 2 048 / 8 192 (64) across instances: sljit's aarch64 frame is a 16-byte record
  plus locals rounded to 16, so `xcall`'s one slot made it 32 bytes (LESSONS 153). The body now
  pushes S0 around that call (16 bytes, in the site's numbers), as `jit-aarch64` pushes x28.
* Reading: `jit-sljit-aarch64`'s frames cost what `jit-aarch64`'s do on all three rows (one level
  more at each size: the entry's frames differ). Across compilers one measurement covers both
  directions. No timing is claimed (QEMU; CoreMark on the native runner: S0016 step 6).

## jit-sljit CoreMark (S0016 step 6, 2026-11-24)
* Date: 2026-11-24
* Commit: 0fc2f30 (branch `gc`), working tree on top of it: no source change (the CI step only)
* Machine: Intel Xeon @ 2.10 GHz, 4 vCPU (the sandbox); the run is pinned with `taskset -c 2`
* Python: CPython 3.13.17; sljit 39c508d (`native/`, built fresh with `cmake --build build/native`)
* Command: `WABOROS_JIT_BOUNDS=$bounds taskset -c 2 uv run python tools/run_coremark_jit.py
  poc/in/core.wasm --target $target`, for `$bounds` in guard, explicit and `$target` in
  `jit-x86_64`, `jit-sljit-x86_64`; 5 rounds, alternated (guard then explicit within a round, the
  two targets alternated within each bounds mode). Raw output: the session's scratchpad
  `s16-6/x86.txt`. Every one of the 20 runs printed "Correct operation validated".
* Result, Iterations/Sec (CoreMark 1.0, `zig cc` wasm32 -O3 STATIC):

guard:

| round | `jit-x86_64` | `jit-sljit-x86_64` |
|---|---|---|
| 1 | 14 933.17 | 15 968.06 |
| 2 | 16 235.52 | 15 488.27 |
| 3 | 16 879.54 | 16 091.40 |
| 4 | 16 687.53 | 14 504.32 |
| 5 | 15 677.67 | 16 116.04 |
| median | 16 235.52 | 15 968.06 |

explicit:

| round | `jit-x86_64` | `jit-sljit-x86_64` |
|---|---|---|
| 1 | 14 642.36 | 13 698.63 |
| 2 | 13 807.39 | 14 164.31 |
| 3 | 15 556.94 | 13 891.78 |
| 4 | 13 986.01 | 13 212.66 |
| 5 | 13 652.81 | 13 121.64 |
| median | 13 986.01 | 13 698.63 |

* Ratio of medians (`jit-sljit-x86_64` / `jit-x86_64`): guard 0.9835, explicit 0.9795.
* Spread (min-max over the 5 rounds): guard `jit-x86_64` 14 933-16 880, `jit-sljit-x86_64`
  14 504-16 116; explicit `jit-x86_64` 13 653-15 557, `jit-sljit-x86_64` 13 122-14 164.
* aarch64: the native arm64 runner in CI (ci.yml, job arm64, ubuntu-24.04-arm, guard pages,
  alternated, 3 rounds each; CI run 45483232518, S0016 step 6, 2026-11-24); every run passes its
  self-check. Iterations/Sec:

  | round | `jit-aarch64` | `jit-sljit-aarch64` |
  |---|---|---|
  | 1 | 19 579.7 | 18 500.2 |
  | 2 | 19 499.5 | 18 494.5 |
  | 3 | 19 560.5 | 18 496.8 |
  | median | 19 560.5 | 18 496.8 |

  Ratio of medians 0.946. The spread within a target is under 0.5 %, so on aarch64 `jit-sljit`
  is about 5 % slower, unlike x86-64 (0.98, within noise). Not investigated in S0016 (no speed
  goal for the development target); the code differs from `jit-aarch64`'s in sljit's instruction
  selection, the pool (S3-S9) and the frame layout.

## LIR vocabulary: compile time (S0019 step 1, 2026-11-30)

The operation selectors as `IntEnum` members of `jit/common/lir.py` instead of strings, against the
base commit (3ffe7ed), the same session. The code is unchanged (the six D35 lists of `jit-x86_64`,
`jit-aarch64` and `jit-sljit-x86_64`, guard and explicit, identical), so only compile time is
measured. Conditions: a fresh container, Intel Xeon @ 2.10 GHz, 4 vCPU, CPython 3.13.18, nothing
else running (load average about 1). Standard set: CoreMark and the three corpus modules (`hash`,
`mono`, `zip`), the sum of the four per compile, median of 10 compiles per process after one
warm-up (scratch `ctime.py`), `taskset -c 2`, 10 rounds with the base and the new tree alternated
in each cell (order swapped each round; the base imported from an extract of `src/` at 3ffe7ed),
`jit-aarch64` compiled on this host (D35):

| target, mode | base (ms) | `lir.py` (ms) | paired median | slower in |
|---|---|---|---|---|
| `jit-x86_64` explicit | 220.7 (212.9–241.3) | 217.8 (205.9–259.0) | −1.0 % | 3 of 10 |
| `jit-x86_64` guard | 195.9 (185.2–205.8) | 190.2 (187.3–214.0) | −1.7 % | 4 of 10 |
| `jit-aarch64` explicit | 214.2 (204.7–248.3) | 215.2 (204.2–245.7) | +0.1 % | 6 of 10 |
| `jit-aarch64` guard | 198.6 (190.6–207.9) | 194.9 (188.5–200.9) | −1.2 % | 1 of 10 |

Within S0019's bound of +2 % in every cell; the changes are noise. Sets and maps of members are
module-level constants in every backend (S0019, "Why IntEnum").

## jit-sljit on the low layer: CoreMark and compile time (S0019 Q4, 2026-12-01)

`jit-sljit` implements S0011's `ll_*` operations and calls `lower.py` instead of its own checks,
against the base commit (cf73d2e), the same session. CoreMark's code is byte-identical on
`jit-sljit-x86_64` in both modes (D35 lists), so its speed cannot change; the runs confirm it.
Conditions: a fresh container, Intel Xeon @ 2.10 GHz, 4 vCPU, CPython 3.13.18, nothing else
running (load average about 1), `taskset -c 2`. The base runs from a `git worktree` of cf73d2e
with its own `tests/sljit` and `src/` (`bench_compare.py` takes `src/` only) and the same
`libwaboros_sljit.so` (`native/` unchanged).

CoreMark (`tools/run_coremark_jit.py poc/in/core.wasm --target jit-sljit-x86_64`), 5 rounds, base
then new in each round, every run validated; median (min–max), it/s:

| mode | base | `lower.py` | paired median |
|---|---|---|---|
| explicit | 15 014 (14 623–15 223) | 14 977 (14 387–15 542) | −0.4 % |
| guard | 17 230 (17 043–17 756) | 17 039 (16 787–17 689) | −1.5 % |

Identical code, so these differences are run-to-run noise (single runs vary by up to 6 %).

Compile time: `TARGETS["jit-sljit-x86_64"]().compile` of CoreMark, median of 10 compiles per
process after one warm-up (scratch `ctime.py`), 10 rounds, order swapped each round; median
(min–max), ms:

| mode | base | `lower.py` | paired median | slower in |
|---|---|---|---|---|
| explicit | 37.7 (36.4–65.4) | 38.4 (37.1–40.0) | +3.0 % | 7 of 10 |
| guard | 35.5 (34.9–40.8) | 35.6 (35.4–38.6) | −0.2 % | 5 of 10 |

Within S0011's compile-time bound of +5 %. Explicit mode pays a few Python calls more per access
(`lower.bounds` through the `ll_*` methods instead of one inline method); guard mode checks
little.

## CoreMark through `waboros_run` (S0017 step 6b, 2026-12-09)

The C loader's program against the Python loader on the same file. Conditions: Intel Xeon @ 2.10 GHz, 4 vCPU,
Python 3.13.18, Linux x86-64 (glibc), no `taskset`, other work in the same tree possible. Files from
`uv run python -m tests.cloader.make_files build/files` (`core.jit-x86_64-<bounds>.wbo`, thin, compiled by
`jit-x86_64`); C: `build/native/waboros_run build/files/core.jit-x86_64-$b.wbo setup --wiring`; Python:
`uv run python tools/run_coremark_jit.py build/files/core.jit-x86_64-$b.wbo` (`artifact.load`). The two alternated
three times per mode, every run's output valid (`run_coremark_jit.py --check` for the first of each mode);
it/s:

| mode | `waboros_run` (3 runs) | `run_coremark_jit.py` (3 runs) |
|---|---|---|
| guard | 17 576, 16 953, 17 017 | 17 037, 17 044, 18 736 |
| explicit | 14 068, 13 925, 13 690 | 13 499, 13 399, 13 901 |

The same code runs in both, so the difference is run-to-run noise (single runs vary by several percent):
the C loader's entry and the Python one cost the same.

Linux glibc aarch64, CI job `arm64` (`ubuntu-24.04-arm`, run 48323699839, 2026-12-09), the same commands
with `jit-aarch64`, alternated three times per mode; it/s:

| mode | `waboros_run` (3 runs) | `run_coremark_jit.py` (3 runs) |
|---|---|---|
| guard | 19 543, 19 544, 19 548 | 19 519, 19 548, 19 549 |
| explicit | 17 302, 17 271, 17 285 | 17 305, 17 279, 17 262 |

The same conclusion: the two loaders run the same code at the same speed (within 0.2 %).


## C loader: build sizes and RAM at run time (S0017 step 6.1, 2026-12-09)

The inputs of S0017's former Open question 1 (are the no-compiler and no-GC builds worth having; decided: both stay, D79). Everything comes from
`tools/loader_sizes.py` (`uv run python tools/loader_sizes.py [--arch x86_64|aarch64]` for flash, `--ram` for RAM);
builds are in `build/sizes-*`.

Conditions: Intel Xeon @ 2.30 GHz, 4 vCPU, Linux x86-64 (Ubuntu 24.04, glibc 2.39), branch `gc`, the step's tree. gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1) for x86-64; `aarch64-linux-gnu-gcc` 13.3.0 with glibc
2.39 (`libc6-dev-arm64-cross` 2.39-0ubuntu8cross1) cross-compiles aarch64 (flash only; aarch64 RAM is CI-only,
below). CMake 3.28.3, gdb 15.1, valgrind 3.22.0. The compiler is not built: `WABOROS_WITH_COMPILER` is inert (D68,
S0020 do not exist yet). Flags: `-DWABOROS_SLJIT=OFF -DWABOROS_BUILD_TESTS=OFF -DWABOROS_LOADER_SHARED=OFF`,
`-DCMAKE_EXE_LINKER_FLAGS=-static`, `-g` (does not change the code; stripped away below), `-Os -DNDEBUG`
(`MinSizeRel`) or `-O2 -DNDEBUG` (`Release`, with `CMAKE_C_FLAGS_RELEASE` set to `-O2`: CMake's own is `-O3`),
LTO = `-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON`; no collector embedded (`WABOROS_COLLECTOR_WBO` empty: the
collector is a file, below). No warnings in any build's output (the script prints any).

### A. Flash: `size` (text + data) after `strip` of a static `waboros_run`

Bytes. The two builds that exist are "no compiler" (`WABOROS_WITH_GC=ON`) and "neither" (`WABOROS_WITH_GC=OFF`).
**"full" and "no GC" are not built: they are "no compiler" and "neither" plus the text + data of the stripped
`libwaboros_sljit.so` of S0016 (shared library, the whole sljit API) built at the same flags, as the stand-in for the
compiler's sljit part.** The compiler's own C port (about 5 400 Python lines, S0017 "Measurements to take") is not
in any number. The static-library form of `waboros_sljit` is not used for the stand-in: it is built with
`SLJIT_CONFIG_STATIC`, where sljit's functions are `static` and only those the shim's own wrappers reach stay (a
first run linked it whole-archive into `waboros_run`: +4 912 B at `-Os` without LTO, +0 with LTO). `static int main` is
`int main(void){return 0;}` built and stripped the same way: what a static glibc costs by itself.

x86-64:

| opt | LTO | static `int main` | sljit (.so) | full | no compiler | no GC | neither |
|---|---|---|---|---|---|---|---|
| -Os | off | 690,837 | 59,178 | 975,141 | 915,963 | 954,565 | 895,387 |
| -Os | on | 690,837 | 59,190 | 971,526 | 912,336 | 950,110 | 890,920 |
| -O2 | off | 690,837 | 77,957 | 1,018,048 | 940,091 | 993,208 | 915,251 |
| -O2 | on | 690,837 | 78,197 | 1,016,693 | 938,496 | 987,885 | 909,688 |

aarch64 (cross):

| opt | LTO | static `int main` | sljit (.so) | full | no compiler | no GC | neither |
|---|---|---|---|---|---|---|---|
| -Os | off | 523,155 | 49,257 | 739,601 | 690,344 | 722,665 | 673,408 |
| -Os | on | 523,155 | 49,257 | 737,995 | 688,738 | 712,763 | 663,506 |
| -O2 | off | 523,155 | 58,891 | 767,667 | 708,776 | 740,219 | 681,328 |
| -O2 | on | 523,155 | 58,875 | 761,085 | 702,210 | 738,565 | 679,690 |

Collector thin `.wbo` (a file the program supplies, not in the binary; `tests.cloader.collector.collector_file`):
x86-64 guard 11,432 B, explicit 11,592 B; aarch64 guard 11,136 B, explicit 11,264 B.

What the two builds remove (bytes and share), computed from the tables:

| arch, opt, LTO | no compiler removes: sljit | of "full" | of "full" above `int main` | no GC removes: `gc.c`, `collector_wasm.c` | of "no compiler" | of "no compiler" above `int main` |
|---|---|---|---|---|---|---|
| x86-64 -Os off | 59,178 | 6.1 % | 20.8 % | 20,576 | 2.2 % | 9.1 % |
| x86-64 -Os on | 59,190 | 6.1 % | 21.1 % | 21,416 | 2.3 % | 9.7 % |
| x86-64 -O2 off | 77,957 | 7.7 % | 23.8 % | 24,840 | 2.6 % | 10.0 % |
| x86-64 -O2 on | 78,197 | 7.7 % | 24.0 % | 28,808 | 3.1 % | 11.6 % |
| aarch64 -Os off | 49,257 | 6.7 % | 22.8 % | 16,936 | 2.5 % | 10.1 % |
| aarch64 -Os on | 49,257 | 6.7 % | 22.9 % | 25,232 | 3.7 % | 15.2 % |
| aarch64 -O2 off | 58,891 | 7.7 % | 24.1 % | 27,448 | 3.9 % | 14.8 % |
| aarch64 -O2 on | 58,875 | 7.7 % | 24.7 % | 22,520 | 3.2 % | 12.6 % |

With a static glibc the floor (`int main`) is 523-691 KB of every number, so the shares "above `int main`" are the
ones that say what the loader and its options cost. The no-GC share of "full" above `int main` is 7.2-8.8 % on
x86-64 and 7.8-11.7 % on aarch64.

### B. RAM at run time, x86-64

`waboros_run` at `-Os`, LTO on, in the two builds that run (the stand-in cannot run: the compiler's RAM, at
instantiation and at compile time, is **unmeasured until S0020**). Static binary for the mappings, `VmHWM` and
`data+bss`; a **dynamic** build with the same flags for the heap (valgrind cannot intercept the malloc of a static
binary: massif reports 0 B for it). Modules, files from `tests.cloader` and the script (both bounds modes,
thin files of `jit-x86_64`): `small` (`v1-small.wasm`, export `add 40 2`, with the collector file); CoreMark
(`setup --wiring`, 19.5 s); `gcmod`, a module written for this step (the WAT is in `tools/loader_sizes.py`: 400 000
iterations, each one a `struct.new` linked to the previous one and an `array.new` of 16 i32, the list dropped every
1 024 iterations), with the collector file. In the no-GC build, `small` and `gcmod` are refused at load (exit 1:
`heap` 1 files).

How each column was taken (nothing in `waboros_run` changed):

* **data+bss**: `size` of the stripped static binary. `int main`: 44.8 KiB; no compiler 45.8 KiB (24,136 + 22,760 B);
  neither 45.7 KiB (24,040 + 22,792 B). The stand-in's own `.data`+`.bss` (stripped `libwaboros_sljit.so`): 2,848 B
  on x86-64 (2,752 B on aarch64), not run.
* **heap peak**: valgrind massif (`--smc-check=all-non-file`, the dynamic build), the largest `mem_heap_B` +
  `mem_heap_extra_B` (malloc's headers). CoreMark was killed after 60 s (SIGTERM; massif writes its file); the peak
  is reached at start. The peak includes `waboros_run`'s own file buffers (its `slurp` starts at 64 KiB), not only
  the loader's.
* **heap after instantiation**: glibc's `malloc_stats` "in use bytes", called by gdb at the first entry into
  `call_func` of the dynamic build (so: after the instance exists, before anything runs; includes libc's own
  allocations, for instance the stdio buffer).
* **mapped memory by kind**: gdb breakpoints on `os_reserve`, `os_commit` and `os_exec_map` of the static build,
  with the caller named from the backtrace (`gc.c`: the GC heap; `waboros_store_new`: the value stack; the rest of
  `instance.c`: the module's linear memories; `os_exec_map`: code, rounded to pages). "res" is the bytes
  reserved (`PROT_NONE`, address space), "com" the union of the ranges made read-write (committed; most of it is
  never touched, so it is not RSS). Tables are `calloc`ed, so they are in the heap columns, not in the memory
  column. `massif --pages-as-heap=yes` was tried on `small`: its peak is 8.66 GB, the two reservations, and it
  does not see the later `mprotect` commits, so it is **not seen by massif**: committed against reserved; the
  figures above come from the breakpoints.
* **VmHWM**: `/proc/<pid>/status` read in a loop until the process ends (wait4's `ru_maxrss` starts at the
  parent's RSS and is not usable); one run per row, so a few KiB of noise (the CoreMark rows of one build differ by
  8 KiB). `VmHWM - main` subtracts the static `int main`'s, 668 KiB, the largest of 20 runs; single runs of it gave
  576, 648 and 668 KiB over the session, so that column is good to about +-50 KiB.
* **collections**: the hits of a gdb breakpoint on `collect` (the no-compiler build only; `-` where there is no GC).

KiB unless GiB:

| build | module | bounds | data+bss | heap peak | heap after inst. | code | memory res / com | GC heap res / com | value stack (com) | collections | VmHWM | VmHWM - main |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| no compiler | small | guard | 46 | 109 | 49 | 4 | 4.0 GiB / 64 | 4.0 GiB / 2,176 | 1,024 | 0 | 1,020 | 352 |
| no compiler | small | explicit | 46 | 108 | 48 | 4 | 4.0 GiB / 64 | 4.0 GiB / 2,176 | 1,024 | 0 | 1,012 | 344 |
| no compiler | core | guard | 46 | 158 | 85 | 36 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | 0 | 1,104 | 436 |
| no compiler | core | explicit | 46 | 146 | 81 | 44 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | 0 | 1,096 | 428 |
| no compiler | gcmod | guard | 46 | 218 | 42 | 4 | 0 / 0 | 4.0 GiB / 2,176 | 1,024 | 36 | 2,952 | 2,284 |
| no compiler | gcmod | explicit | 46 | 217 | 41 | 8 | 0 / 0 | 4.0 GiB / 2,176 | 1,024 | 36 | 2,952 | 2,284 |
| neither | small | guard | refused (exit 1) | | | | | | | | | |
| neither | small | explicit | refused (exit 1) | | | | | | | | | |
| neither | core | guard | 46 | 158 | 85 | 36 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | - | 1,100 | 432 |
| neither | core | explicit | 46 | 146 | 81 | 44 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | - | 1,100 | 432 |
| neither | gcmod | guard | refused (exit 1) | | | | | | | | | |
| neither | gcmod | explicit | refused (exit 1) | | | | | | | | | |

Guard mode ran under valgrind and gdb without trouble (no fault is taken by these modules, so the handler itself
was not exercised under valgrind). **aarch64** (CI job `arm64`, run 48429510694, runner image `ubuntu-24.04-arm`, glibc 2.39; the same
script, `-Os`, LTO on; static `int main` `VmHWM` 492 KiB):

| build | module | bounds | data+bss | heap peak | heap after inst. | code | memory res / com | GC heap res / com | value stack (com) | collections | VmHWM | VmHWM - main |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| no compiler | small | guard | 44 | 108 | 48 | 4 | 4.0 GiB / 64 | 4.0 GiB / 2,176 | 1,024 | 0 | 796 | 304 |
| no compiler | small | explicit | 44 | 107 | 47 | 4 | 4.0 GiB / 64 | 4.0 GiB / 2,176 | 1,024 | 0 | 788 | 296 |
| no compiler | core | guard | 44 | 153 | 80 | 32 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | 0 | 868 | 376 |
| no compiler | core | explicit | 44 | 140 | 75 | 40 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | 0 | 860 | 368 |
| no compiler | gcmod | guard | 44 | 217 | 41 | 4 | 0 / 0 | 4.0 GiB / 2,176 | 1,024 | 36 | 2,764 | 2,272 |
| no compiler | gcmod | explicit | 44 | 216 | 40 | 4 | 0 / 0 | 4.0 GiB / 2,176 | 1,024 | 36 | 2,764 | 2,272 |
| neither | small | guard | refused (exit 1) | | | | | | | | | |
| neither | small | explicit | refused (exit 1) | | | | | | | | | |
| neither | core | guard | 44 | 153 | 80 | 32 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | - | 844 | 352 |
| neither | core | explicit | 44 | 140 | 75 | 40 | 4.0 GiB / 1,088 | 0 / 0 | 1,024 | - | 832 | 340 |
| neither | gcmod | guard | refused (exit 1) | | | | | | | | | |
| neither | gcmod | explicit | refused (exit 1) | | | | | | | | | |

On aarch64 the loader's own figures (data+bss, heap, code) are 1-6 KiB below x86-64's; `VmHWM` above
`int main` is 48-92 KiB lower for `small` and CoreMark and 12 KiB lower for `gcmod` (the cause is not
measured).

### Reading, for Open question 1

* **Flash, no compiler** removes the stand-in's 59 KB (x86-64) and 49 KB (aarch64) at `-Os` with LTO, 6-7 % of
  the "full" binary and about a fifth of what the binary has above a static `int main` (21 % and 23 %); at `-O2`
  78 KB and 59 KB. The compiler's own port is not counted, so the real saving is larger.
* **Flash, no GC** removes 17-29 KB (2.2-3.9 % of the no-compiler binary, 9-15 % above `int main`; 7-12 % of
  "full" above `int main`). The measured numbers do not order with the optimisation level or LTO (aarch64 `-Os`
  16.9 KB without LTO, 25.2 KB with it; `-O2` 27.4 and 22.5 KB).
* **RAM, no GC** saves, in the same two builds on the one module both run (CoreMark): `data+bss` 64 B (45.8 against
  45.7 KiB), the heap peak and the heap after instantiation: equal to the KiB (158/85 and 146/81), `VmHWM` 1,096-1,104
  against 1,100 KiB (inside the noise). The build exists to refuse GC files; a program that uses the GC
  (`gcmod`) pays 2,176 KiB committed in the GC heap (4.0 GiB of address space reserved) and 2,284 KiB of `VmHWM`
  above `int main`, and `small` 344-352 KiB, in the no-compiler build, but that is the program's, and the no-GC
  build cannot run it.
* **RAM, no compiler**: the loader's side is the figures above (a CoreMark run costs 428-436 KiB of `VmHWM` above
  `int main`, `small` 344-352 KiB; the value stack's 1,024 KiB are committed but not all touched, as `small`'s
  344-352 KiB shows). The compiler's RAM is
  unmeasured until S0020; its static RAM is, per the stand-in, 2.8 KB (x86-64) and 2.7 KB (aarch64).


## CoreMark on `pyc` across Python hosts, CPython 3.15 JIT (2026-12-09)

The same translation of CoreMark run by four Python hosts; the point is CPython 3.15's experimental JIT
on against off in the same build. Conditions: Intel Xeon @ 2.30 GHz, 4 vCPU (`nproc` 4), Linux 6.18
x86-64 (glibc), no `taskset`, branch `gc`. Hosts (`sys.version`):

* CPython 3.13.18 (the project's uv venv, `[Clang 23.1.3]`);
* CPython 3.15.0b4 from uv (python-build-standalone, `(main, Jul 18 2026, 17:04:20) [Clang 22.1.3]`, the
  newest 3.15 uv 0.11.32 installs), run twice: `PYTHON_JIT=0` (`sys._jit.is_available()` True,
  `is_enabled()` False) and `PYTHON_JIT=1` (True, True). The JIT is compiled in but off by default, so
  the two rows are the same binary;
* PyPy 7.3.23 (3.11.15) from uv.

Command, per host: `PYTHONPATH=src:. <python> tools/run_coremark_pyc.py poc/in/core.wasm` (the generated
code runs in a module's `__dict__`, so the PyPy rows are not the plain-dict case of "`pyc` on PyPy: the
module namespace"). Every run's output valid (`run_coremark_jit.py --check`). The translation is timed
in a separate cold process before each run (a scratch driver, not committed: import of
`waboros.targets.pyc`, then `translate(wasm)` and `compile(..., optimize=2)` timed with
`time.perf_counter`; 153 905 characters of source on every host). Hosts alternated round-robin, three
rounds.

**it/s:**

| host | run 1 | run 2 | run 3 | median |
|---|---|---|---|---|
| CPython 3.13.18 | 157.9 | 189.0 | 189.9 | 189.0 |
| CPython 3.15.0b4, JIT off | 187.7 | 215.5 | 176.8 | 187.7 |
| CPython 3.15.0b4, JIT on | 196.3 | 187.4 | 220.4 | 196.3 |
| PyPy 7.3.23 (3.11.15) | 3 257.9 | 3 194.2 | 3 442.6 | 3 257.9 |

**Translation, s (translate + compile; the package import apart):**

| host | run 1 | run 2 | run 3 | median | import (median) |
|---|---|---|---|---|---|
| CPython 3.13.18 | 0.059 | 0.057 | 0.083 | 0.059 | 0.040 |
| CPython 3.15.0b4, JIT off | 0.079 | 0.082 | 0.058 | 0.079 | 0.039 |
| CPython 3.15.0b4, JIT on | 0.061 | 0.066 | 0.071 | 0.066 | 0.041 |
| PyPy 7.3.23 (3.11.15) | 0.321 | 0.297 | 0.376 | 0.321 | 0.113 |

The spread within a host (up to 25 % on CPython) is larger than the JIT's effect, so five more rounds of
the 3.15 pair alone followed (order reversed each round, all valid): JIT on 221.1, 188.9, 210.9, 224.6,
232.7; off 212.9, 218.0, 207.3, 213.7, 200.3. Over all eight rounds the median is 215.6 on and 210.1
off (+2.6 %); on beats off in 6 rounds of 8, by −29 to +44 it/s. These five rounds ran without the
other hosts, so they are not compared with the 3.13 row.

Reading: CPython 3.15's JIT does not change `pyc` CoreMark beyond this machine's noise (+2.6 % on the
median of eight paired rounds, with per-round differences of both signs), and 3.15 with the JIT off is
level with 3.13. PyPy runs the same source about 17 times faster than CPython. The translation is
under 0.1 s on CPython and about 0.3 s on PyPy (its `translate` is about eight times slower there,
`compile` about the same); either is small against a CoreMark run of 15-22 s.

## CPython 3.15 JIT on `pyc`'s code shapes: microbenchmarks (2026-12-09)

Why the JIT does nothing for `pyc` CoreMark (the section above): each loop shape `pyc` emits, timed
alone. Conditions as above (Intel Xeon @ 2.30 GHz, 4 vCPU, Linux 6.18 x86-64, no `taskset`); hosts
CPython 3.13.18, CPython 3.15.0b4 with `PYTHON_JIT=0` and `=1` (checked through `sys._jit.is_enabled()`
in every process), PyPy 7.3.23 (3.11.15). Each benchmark is one function with a counted loop of
n = 5·10⁶ iterations over a 64 KiB `bytearray` memory; warm-up n/5, then 5 timed calls per process,
3 processes per mode, modes alternated; the number is the median, in ns per iteration. Every run's
checksum equals the 3.13 run's. The memory accessors (`U32`, `U16`, `P32`, ...) are copied verbatim
from `src/waboros/targets/pyc/runtime.py`. The traces were read with `_testinternalcapi`
(executors, uops per executor). The scripts were throwaway and are not in the repository.

**ns per iteration** (on/off: 3.15 JIT on over JIT off, below 1 is faster; spread: the range of
per-process medians; rerun: a second run of the same benchmark in a separate batch):

| # | shape | 3.13 | 3.15 off | 3.15 on | on/off | rerun on/off | off spread | on spread | PyPy |
|---|---|---|---|---|---|---|---|---|---|
| 1a | i32 arithmetic with `& 0xFFFFFFFF` masks, full u32 values | 206.8 | 201.1 | 193.8 | 0.96 | 0.81 | 197.6-201.6 | 160.1-212.4 | 1.4 |
| 1b | the same, values below 2³⁰ | 137.1 | 124.5 | 97.7 | 0.79 | 0.78 | 121.7-139.5 | 95.5-101.7 | 1.4 |
| 2a | 1a plus sign extension | 247.5 | 213.8 | 186.8 | 0.87 | | 208.2-290.6 | 184.8-200.7 | 1.6 |
| 2b | i32 add wrap: walrus and `if l > MAX: l -= 2**32` | 141.3 | 147.5 | 144.4 | 0.98 | 0.83 | 146.1-148.8 | 126.3-195.2 | 6.7 |
| 3a | load through `U32(M, a)[0]` (`pyc` today) | 158.5 | 137.0 | 134.9 | 0.98 | 0.91 | 134.5-227.2 | 124.8-166.3 | 2.7 |
| 3b | byte load `M[a]` | 106.8 | 78.5 | 54.8 | 0.70 | | 78.1-82.8 | 53.7-55.6 | 2.8 |
| 4 | load through `int.from_bytes(M[a:a+4], 'little')` | 253.5 | 207.8 | 206.8 | 1.00 | 0.98 | 202.5-209.1 | 204.5-206.9 | 29.1 |
| 5 | load through a `memoryview` cast to `'I'` (aligned) | 149.9 | 124.3 | 110.3 | 0.89 | | 123.9-131.4 | 109.1-111.7 | 31.9 |
| 6a | store through `P32(M, a, v)` (`pyc` today) | 149.4 | 128.4 | 112.0 | 0.87 | 0.84 | 128.0-145.4 | 104.2-175.5 | 1.3 |
| 6b | store through `struct.pack_into` | 150.7 | 137.4 | 111.0 | 0.81 | | 134.3-186.0 | 108.6-114.4 | 1.3 |
| 6c | store through a `memoryview` cast | 140.0 | 128.5 | 106.3 | 0.83 | | 126.3-136.7 | 103.9-112.4 | 109.6 |
| 7 | linked-list walk shaped like CoreMark's list loop | 133.6 | 135.9 | 111.4 | 0.82 | | 135.8-145.0 | 110.6-122.4 | 2.0 |
| 8a | `block`/`br` as `pyc` emits it: nested `while True` with a `_br` flag | 202.7 | 186.2 | 163.9 | 0.88 | | 183.4-187.1 | 161.6-173.3 | 6.3 |
| 8b | the same logic as plain structured control | 176.2 | 174.9 | 163.1 | 0.93 | | 172.2-186.9 | 158.5-171.0 | 6.7 |
| 10a | call to a small arithmetic function | 142.6 | 149.2 | 129.0 | 0.87 | | 147.8-157.4 | 128.2-131.1 | 1.3 |
| 10b | call to a CRC helper shaped like CoreMark's (two `U16` table loads) | 330.5 | 274.3 | 280.3 | 1.02 | 0.98 | 272.2-282.9 | 277.4-282.4 | 7.7 |
| 10c | 10b with the helper inlined | 316.8 | 264.8 | 261.4 | 0.99 | 1.02 | 259.3-275.6 | 260.2-276.3 | 6.5 |
| 11 | loop body updates a `global` (`pyc`'s stack-pointer global) | 159.9 | 159.8 | 127.1 | 0.80 | 0.85 | 155.0-215.7 | 120.3-165.1 | 1.3 |
| 12a | 1a inside a function of about 47 000 bytes of bytecode | 184.0 | 174.5 | 154.2 | 0.88 | | 171.9-174.8 | 150.6-159.4 | 1.5 |
| 12b | 12a with the loop in the middle of the function | 172.6 | 184.5 | 151.4 | 0.82 | | 182.1-184.6 | 147.6-155.4 | 1.4 |
| 9c | loop body of 100 statement pairs (u32 arithmetic) | 106.1 | 119.1 | 222.2 | **1.87** | | 118.7-119.3 | 221.2-228.6 | 1.3 |
| 9a | loop body of 5 statement pairs | 129.8 | 129.7 | 114.4 | 0.88 | | 127.8-129.8 | 111.8-117.7 | 1.4 |

9c and 9a are per statement pair. The spread with the JIT on is often wider than the effect (1a, 3a);
the rerun column is the check.

**Loop-body length** (3.15, JIT off against on, ns per statement pair; K statement pairs per loop body;
"u32": full u32 values as in 1a, "< 2³⁰": as in 1b):

| K | 5 | 10 | 20 | 30 | 40 | 50 | 75 | 100 | 200 |
|---|---|---|---|---|---|---|---|---|---|
| u32: on/off | 0.98 | 1.08 | 1.11 | 1.51 | 1.39 | 1.81 | 1.68 | 1.66 | 1.21 |
| u32: executors | 1 | 1 | 1 | 2 | 1 | 6 | 7 | 8 | 1 |
| < 2³⁰: on/off | 0.88 | 0.97 | 0.95 | 0.99 | 0.96 | 0.96 | 1.01 | 1.18 | 1.80 |
| < 2³⁰: executors | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 2 | 3 |

**Traces.** No executor was longer than 1 539 uops; a statement pair takes 75-80 uops, so a trace ends
after about 20 pairs, and a longer body runs as several executors, or falls back to the interpreter
for the part no trace covers. In 1a, 7 of the 10 binary operations stay the generic `_BINARY_OP` (the
operands are not compact ints above 2³⁰); in 1b, 4 of 10. Traces 9c: 12 executors, 967 generic
`_BINARY_OP`. The CoreMark translation has 126 loops; five have bodies over 100 lines (two of them
about 1 280 lines).

Reading (measured): with the JIT on, most short shapes run 10-30 % faster, the best case being a byte
load (0.70) and arithmetic on values below 2³⁰ (0.79); the loads `pyc` uses for words (3a,
`int.from_bytes`, the CRC helper) are within noise; a loop body longer than about 30 statement pairs
of u32 arithmetic runs 1.4-1.9 times slower than with the JIT off. PyPy runs every shape 7-150 times
faster than CPython, except the `memoryview` ones: the load (5) only about 4 times, the store (6c)
about as slow as CPython (as the PoC found for `--trust-align`).

Reading (inferred, not measured on CoreMark): CoreMark's time goes mostly to word loads and stores and
to u32 arithmetic, which the JIT barely speeds up, and to long loop bodies, which it slows down; the two
cancel out, which would explain the +2.6 % above. No change of the memory accessor alone unlocks the
JIT: the alternatives (4, 5) are not faster than `U32` on CPython and much slower on PyPy. Any `pyc`
change aimed at this (shorter loop bodies, compact-int arithmetic) needs its own spec and a CoreMark
measurement on every host of the previous section, with the JIT on and off.
