# pyright: basic
"""The S0001 engines `cloader-<target>` (S0017 "The harness"): the Python compiler of `<target>`
writes a fat file, the C loader loads, instantiates and calls it in-process through the shim
(`shim.py`). `tests.spec.run` runs each `.wast` in its own child, so a C crash costs one file.

The bounds mode is the one `WABOROS_JIT_BOUNDS` gives the Python compiler, as for the oracle (S0017
B9; `shim.compile_mode`): the default `auto` gives guard code on Linux glibc x86-64 and aarch64
(and on Windows x64 and ARM64 with a `-DWABOROS_GUARD=ON` build, step 8b) and installs the Python
runtime's fault handler too, so such a run has two handlers in the process; `guard` installs only
the C loader's. Where the build has no handler (Windows by default until step 8b's CI runs are
recorded, S0017 Decision 12 (8)), `auto` compiles explicit code, and `guard` is refused at step 5.
Imports are other instances' exports, resolved here by name from the runner's registry (`spectest`
is its module, S0017 A1) and checked by the C loader; the spec suite has no host functions
(`test_runtime.py` has them). References: null, the funcrefs
the C loader returns, and host values (`ExternRef`, `HostRef`) as host words; a struct, an array or
an exception the C loader returns is a handle (S0017 step 5), seen as an `OpaqueRef` of its kind and
released at once."""

import os
from collections.abc import Callable, Mapping, Sequence
from pathlib import Path
from typing import Any, cast

from tests.cloader import shim
from tests.spec import fetch
from tests.spec.engine import (
    ExternRef,
    FuncRef,
    HostRef,
    Instance,
    LinkError,
    Module,
    OpaqueRef,
    SpecEngine,
    Trap,
    TrapCode,
    Unsupported,
    Value,
)
from tests.spec.target_engine import TargetEngine
from waboros.frontend.binary import F32, I32, I64
from waboros.frontend.types import ANY, EXTERN, FUNC, isref, nn, top
from waboros.runtime import link
from waboros.targets import base
from waboros.targets.jit.common import artifact as A
from waboros.targets.jit.common import guard

V128 = 0x7B
M32, M64 = (1 << 32) - 1, (1 << 64) - 1
GC_REFS = "cloader: a reference the shim cannot express (the spec suite passes none)"
KINDS = {"func": shim.EXTERN_FUNC, "table": shim.EXTERN_TABLE, "mem": shim.EXTERN_MEMORY}
KINDS |= {"global": shim.EXTERN_GLOBAL, "tag": shim.EXTERN_TAG}


class _Module:
    def __init__(self, mod: Any, handle: int) -> None:
        self.mod, self.handle = mod, handle


class _Instance:
    def __init__(self, mod: Any, handle: int) -> None:
        self.mod, self.handle = mod, handle


def _width(ts: Sequence[Any]) -> int:
    return sum(2 if t == V128 else 1 for t in ts)


def _to_raw(store: shim.Store, t: Any, v: Value) -> list[int]:
    if isref(t):
        if v is None:
            return [0]
        if isinstance(v, FuncRef) and isinstance(v.handle, int):  # a record this loader returned
            return [v.handle]
        if isinstance(v, (ExternRef, HostRef)):  # host value n: key n + 1 (never NULL)
            return [store.extern_word(v.n + 1)]
        raise NotImplementedError(GC_REFS)
    assert isinstance(v, int)
    if t == V128:
        return [v & M64, v >> 64 & M64]
    return [v & (M32 if t in (I32, F32) else M64)]


def _from_raw(store: shim.Store, mod: Any, t: Any, w: list[int]) -> Value:
    if isref(t):
        r = w[0]
        if not r:
            return None
        h = top(mod, nn(t)[1])
        if h == FUNC:
            return FuncRef(r)
        key = store.extern_host(r) if h in (ANY, EXTERN) else None
        if key is not None:  # a host value: itself; seen as an anyref, the runner's HostRef
            return ExternRef(key - 1) if h == EXTERN else HostRef(key - 1)
        if r & 1 and h == ANY:  # an i31 of the any hierarchy: its word
            return OpaqueRef("i31")
        kind = store.ref_kind(r)  # a handle (S0017 step 5): its kind, then released at once
        if kind is None:
            raise NotImplementedError(GC_REFS)
        store.release(r)
        return OpaqueRef("extern" if h == EXTERN else kind)
    if t == V128:
        return w[0] | w[1] << 64
    if t in (I32, I64):
        m = M32 if t == I32 else M64
        v = w[0] & m
        return v - ((v & (m + 1 >> 1)) << 1)
    return w[0] & (M32 if t == F32 else M64)


def _error(e: shim.CError) -> Exception:
    if e.code == shim.E_TRAP:
        return Trap(TrapCode[base.TrapCode(e.trap).name], e.msg)
    if e.code == shim.E_EXCEPTION:
        return Trap(TrapCode.UNCAUGHT_EXCEPTION, e.msg)
    if e.code == shim.E_LINK:
        return LinkError(e.msg)
    if e.code == shim.E_RESOURCE:
        return MemoryError(e.msg)
    if e.code == shim.E_TYPE:
        return TypeError(e.msg)
    return RuntimeError(e.msg)


class CloaderEngine:
    """`cloader-<target>`: one C engine with the test compiler of `<target>`, one store."""

    def __init__(self, target: str) -> None:
        self.target = target
        self.py = TargetEngine(target)  # the front end and the compiler (TargetEngine.load)
        # C11: with WABOROS_CLOADER_COLLECTOR the engine has no compiler; the collector is that file
        # (path 2 at run time) or, with `embedded`, the build's WABOROS_COLLECTOR_WBO
        coll = os.environ.get("WABOROS_CLOADER_COLLECTOR")
        self.eng = shim.Engine(None if coll else target)
        if coll and coll != "embedded":
            self.eng.set_collector(Path(coll).read_bytes())
        self.store = shim.Store(self.eng)

    def load(self, wasm: bytes) -> Module:
        return self._load(wasm, self.target, self.py)

    def _load(self, wasm: bytes, target: str, py: TargetEngine) -> Module:
        with shim.compile_mode():
            m = py.load(wasm)
        if isinstance(m, Unsupported):
            return m
        c = cast(Any, m).compiled
        fat = A.write(c, target=target, wasm=wasm)
        try:
            return _Module(cast(Any, m).mod, self.eng.load_module(fat))
        except shim.CError as e:
            raise RuntimeError(f"the C loader refused the file: {e}") from None

    def instantiate(self, module: Module, imports: Mapping[str, Instance]) -> Instance:
        if isinstance(module, Unsupported):
            raise Unsupported(str(module))
        m = cast(_Module, module)
        externs = []
        for kind, modname, name, _ in m.mod["imports"]:  # by name, as runtime/link.py resolves
            try:
                src = imports[modname]
            except KeyError:
                raise LinkError(f"unknown import {modname}.{name}") from None
            if isinstance(src, Unsupported):
                raise Unsupported(str(src))
            x = self.store.export(cast(_Instance, src).handle, name)
            if x is None or x.kind != KINDS[kind]:
                raise LinkError(f"unknown import {modname}.{name}")
            externs.append(x)
        try:
            return _Instance(m.mod, self.store.instantiate(m.handle, externs))
        except shim.CError as e:
            raise _error(e) from None

    def _export(self, inst: _Instance, name: str, kind: int) -> tuple[shim.Extern, int]:
        idx = next((i for n, k, i in inst.mod["exports"] if n == name and k == kind), None)
        x = self.store.export(inst.handle, name)
        if idx is None or x is None or x.kind != kind:
            raise LookupError(f"no export {name}")
        return x, idx

    def call(self, instance: Instance, name: str, args: Sequence[Value]) -> list[Value]:
        inst = cast(_Instance, instance)
        x, idx = self._export(inst, name, shim.EXTERN_FUNC)
        ps, rs = link.func_type(inst.mod, idx)
        raw = [w for t, a in zip(ps, args, strict=True) for w in _to_raw(self.store, t, a)]
        try:
            out = self.store.call(x, raw, max(_width(ps), _width(rs)))
        except shim.CError as e:
            raise _error(e) from None
        res, at = [], 0
        for t in rs:
            n = 2 if t == V128 else 1
            res.append(_from_raw(self.store, inst.mod, t, out[at : at + n]))
            at += n
        return res

    def get_global(self, instance: Instance, name: str) -> Value:
        inst = cast(_Instance, instance)
        x, idx = self._export(inst, name, shim.EXTERN_GLOBAL)
        return _from_raw(
            self.store, inst.mod, link.global_type(inst.mod, idx)[0], list(self.store.global_get(x))
        )


class MixedEngine(CloaderEngine):
    """`cloader-mixed-<arch>` (S0017 A4): one engine and one store whose modules are compiled
    alternately by `jit-<arch>` and `jit-sljit-<arch>`, in the order the front end accepts them (a
    `module`, a `module_definition`, the module of an `assert_unlinkable` or
    `assert_uninstantiable`; an invalid or malformed one is not counted). `spectest` is always
    `jit-<arch>`'s and is not counted. The C engine's compiler (fat files, the collector) is
    `jit-<arch>`'s. Two compiler strings, two trampoline copies: cross-compiler calls take S0015's
    C path, same-compiler calls D71's switch."""

    def __init__(self, arch: str) -> None:
        super().__init__(f"jit-{arch}")
        self.sljit = f"jit-sljit-{arch}"
        self.py_sljit = TargetEngine(self.sljit)
        self.n = 0  # the modules loaded so far, spectest aside
        self.loaded = {self.target: 0, self.sljit: 0, "spectest": 0}  # per compiler
        self.spectest = (fetch.CACHE_DIR / "spectest.wasm").read_bytes()

    def load(self, wasm: bytes) -> Module:
        if wasm == self.spectest:
            self.loaded["spectest"] += 1
            return self._load(wasm, self.target, self.py)
        tp = (self.target, self.py) if self.n % 2 == 0 else (self.sljit, self.py_sljit)
        m = self._load(wasm, *tp)  # a LoadError (invalid, malformed) leaves the count
        self.n += 1
        self.loaded[tp[0]] += 1
        return m


def engines() -> dict[str, Callable[[], SpecEngine]]:
    """`cloader-<target>` for each JIT target of this host the shim can run (the library built)."""
    if shim.LIB is None:
        return {}
    if shim.ARCH is None:
        return {}
    names = [t for t in (f"jit-{shim.ARCH}", f"jit-sljit-{shim.ARCH}") if t in base.TARGETS]

    def make(t: str) -> Callable[[], SpecEngine]:
        return lambda: cast(SpecEngine, CloaderEngine(t))

    out = {f"cloader-{t}": make(t) for t in names}
    if len(names) == 2 and guard.host_row() == "linux-glibc":  # S0017 A4: Linux glibc only
        arch = shim.ARCH
        out[f"cloader-mixed-{arch}"] = lambda: cast(SpecEngine, MixedEngine(arch))
    return out
