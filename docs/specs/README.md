---
title: Specifications index
kind: index
status: current
updated: 2026-12-02
---

# Specifications

One file per component: `S<nnnn>-<slug>.md`, written from `docs/templates/spec.md`. Rules and
lifecycle: [STANDARDS.md](../STANDARDS.md).

| id | title | status | owner |
|---|---|---|---|
| [S0001](S0001-engine-interface.md) | Engine interface of the spec-suite runner | implemented | maintainer |
| [S0002](S0002-target-interface.md) | Target interface | implemented | maintainer |
| [S0003](S0003-jit-context-abi.md) | JIT context ABI and entry (phase 3, x86-64) | implemented | maintainer |
| [S0004](S0004-jit-aarch64.md) | jit-aarch64, the second architecture (phase 4, integer core) | implemented | maintainer |
| [S0005](S0005-simd.md) | Fixed-width SIMD (v128) on pyc, jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0006](S0006-guard-pages.md) | Guard pages instead of explicit bounds checks on jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0007](S0007-scalar-codegen.md) | Scalar code generation in both JITs (addressing, returns, temporaries) | implemented | maintainer |
| [S0008](S0008-relaxed-simd-wide-arithmetic.md) | Relaxed SIMD (deterministic profile) and wide arithmetic on pyc, jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0009](S0009-memory64.md) | memory64 and table64 (Wasm 3.0) on pyc, jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0010](S0010-pyc-branch-emission.md) | pyc: leaving nested blocks without `_br` ladders | implemented | maintainer |
| [S0011](S0011-jit-low-layer.md) | JIT low layer: wasm memory semantics written once over per-architecture operations | implemented | maintainer |
| [S0012](S0012-exceptions.md) | Exception handling (exnref) on pyc, jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0013](S0013-gc.md) | Garbage collection (Wasm GC) on pyc, jit-x86_64 and jit-aarch64 | implemented | maintainer |
| [S0014](S0014-artifact-format.md) | JIT artifact format v1 in the ELF64 container | implemented | maintainer |
| [S0015](S0015-boundary-convention.md) | The boundary convention between separately compiled JIT artifacts | implemented | maintainer |
| [S0016](S0016-sljit-on-the-boundary.md) | jit-sljit on the boundary: the first second compiler in a mixed store | implemented | maintainer |
| [S0017](S0017-c-reference-loader.md) | The C reference loader | approved | maintainer |
| [S0018](S0018-python-public-api.md) | The public Python API (phase 6, part 1: the runtime API) | approved | maintainer |
| [S0019](S0019-lir-vocabulary.md) | One LIR vocabulary: the operation names of D39 as one enumerated list | implemented | maintainer |
| [S0020](S0020-c-micro-compiler.md) | The micro-compiler: our JIT core in C over sljit, built to wasm and natively | approved | maintainer |
