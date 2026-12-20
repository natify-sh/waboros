# pyright: basic
"""The ctypes shim over `waboros_loader_shared` (S0017 "The harness"): an engine that loads bytes
and dumps them (step 1); stores, instantiation and calls (step 2, `Store`; the spec engines are in
`engine.py`). The library is `build/native/libwaboros_loader_shared.so` (Windows:
`waboros_loader_shared.dll`, in `build/native/Release` from the Visual Studio generator; macOS:
`.dylib`) or `WABOROS_LOADER_LIB`, a file or a directory, as `tests/sljit` finds its library: by
ELF, PE or Mach-O machine, refused when older than a `native/` source. The test compiler is a
callback into the Python compiler of a target (the compiler seam, `compiler.h`), until the
embedded one exists (D68)."""

import contextlib
import ctypes
import functools
import hashlib
import os
import sys
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from tests.sljit import MACHINE, ROOT, _machine
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets import base
from waboros.targets.jit.common import artifact as A
from waboros.targets.jit.common import guard

WIN = sys.platform == "win32"
NAME = (
    "waboros_loader_shared.dll"
    if WIN
    else "libwaboros_loader_shared." + ("dylib" if sys.platform == "darwin" else "so")
)
EXE = ".exe" if WIN else ""
OK, NOT_OURS, REFUSED, NEEDS_COMPILER, E_INTERNAL = 0, 1, 2, 3, 16
E_NO_GC_BUILD, E_NO_COLLECTOR, E_LINK, E_TYPE, E_ARG = 4, 5, 6, 7, 8
E_THREAD, E_TRAP, E_INTERRUPT = 9, 10, 11
E_EXCEPTION, E_HOST, E_LOST, E_RESOURCE, E_GUARD = 12, 13, 14, 15, 17
REF_KINDS = ("struct", "array", "i31", "exn")  # WABOROS_REF_* (S0017 step 5)
EXTERN_FUNC, EXTERN_TABLE, EXTERN_MEMORY, EXTERN_GLOBAL, EXTERN_TAG = range(5)
ARCH = {62: "x86_64", 183: "aarch64"}.get(MACHINE or 0)  # the host's (S0017 step 6a)
HOST = (
    f"jit-{ARCH}" if ARCH else ""
)  # the host's JIT target (empty: none): the tests compile with it


def built(d: Path, name: str) -> Path:
    """`d/name` as a build directory holds it: also in `Release` or `Debug` (the multi-config
    Visual Studio generator) and, on Windows, a library under MinGW's `lib` prefix."""
    names = [name, "lib" + name] if WIN and name.endswith(".dll") else [name]
    for sub in ("", "Release", "Debug"):
        for n in names:
            if (d / sub / n).is_file():
                return d / sub / n
    return d / name


def _pe_or_elf_machine(p: Path) -> int:
    """The ELF e_machine, or a PE or Mach-O file's machine as an ELF number (0x8664: 62, 0xAA64:
    183; Mach-O cputype 0x01000007: 62, 0x0100000C: 183). A universal Mach-O is refused."""
    with p.open("rb") as f:
        head = f.read(64)
        if head[:4] in (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):  # FAT_MAGIC(_64), big-endian
            raise RuntimeError(f"{p} is a universal Mach-O: build for one architecture")
        if head[:4] == b"\xcf\xfa\xed\xfe":  # MH_MAGIC_64, little-endian; cputype follows
            return {0x01000007: 62, 0x0100000C: 183}.get(int.from_bytes(head[4:8], "little"), 0)
        if head[:2] != b"MZ":
            return _machine(p)
        f.seek(int.from_bytes(head[60:64], "little") + 4)  # e_lfanew, then the PE signature
        return {0x8664: 62, 0xAA64: 183}.get(int.from_bytes(f.read(2), "little"), 0)


def _library() -> Path | None:
    env = os.environ.get("WABOROS_LOADER_LIB")
    dirs = [Path(env)] if env else [ROOT / "build" / "native", ROOT / "build" / "native-a64"]
    found = [built(d, NAME) if d.is_dir() else d for d in dirs]
    found = [p for p in found if p.is_file() and _pe_or_elf_machine(p) == MACHINE]
    if not found:
        return None
    native = ROOT / "native"
    sources = [native / "CMakeLists.txt", *(native / "loader").iterdir()]
    newest = max((s for s in sources if s.is_file()), key=lambda s: s.stat().st_mtime)
    if newest.stat().st_mtime > found[0].stat().st_mtime:
        raise RuntimeError(
            f"{found[0]} is older than {newest}: rebuild it (cmake --build build/native)"
        )
    return found[0]


LIB = _library()


class _Error(ctypes.Structure):  # waboros_error
    _fields_ = [
        ("code", ctypes.c_int32),
        ("check", ctypes.c_char * 4),
        ("section", ctypes.c_char * 24),
        ("trap", ctypes.c_uint32),
        ("tag", ctypes.c_uint64),
        ("npayload", ctypes.c_uint32),
        ("msg", ctypes.c_char * 200),
    ]


_U8P = ctypes.POINTER(ctypes.c_uint8)
_SIZEP = ctypes.POINTER(ctypes.c_size_t)
_COMPILE = ctypes.CFUNCTYPE(
    ctypes.c_int, ctypes.c_void_p, _U8P, ctypes.c_size_t, ctypes.c_uint32,
    ctypes.POINTER(_U8P), _SIZEP, ctypes.POINTER(_Error),
)  # fmt: skip
_RELEASE = ctypes.CFUNCTYPE(None, ctypes.c_void_p, _U8P)


class Debug(ctypes.Structure):  # waboros_debug (internal.h, tests only: S0017 C1)
    _fields_ = [
        ("heap", ctypes.c_void_p),
        *((n, ctypes.c_uint64) for n in ("cap", "lo", "end", "cursor", "limit", "committed")),
        *(
            (n, ctypes.c_uint64)
            for n in ("collections", "roots_calls", "roots_words", "roots_last")
        ),
        *(
            (n, ctypes.c_uint64)
            for n in ("exit_record", "vstack", "entry_ret", "entry_saved", "code", "host_bridge")
        ),
        ("lost", ctypes.c_int),
    ]


class Extern(ctypes.Structure):  # waboros_extern
    _fields_ = [("kind", ctypes.c_uint32), ("index", ctypes.c_uint32), ("inst", ctypes.c_void_p)]


class _FuncType(ctypes.Structure):  # waboros_functype
    _fields_ = [
        ("nparams", ctypes.c_uint32),
        ("nresults", ctypes.c_uint32),
        ("types", ctypes.c_char_p),
    ]


HOST_FN = ctypes.CFUNCTYPE(ctypes.c_int32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint64))
TRAP_STATUSES = frozenset(range(1, 11)) | {12, 16, 17, 18}  # a host's Trap passes as its status


class _Compiler(ctypes.Structure):  # waboros_compiler
    _fields_ = [
        ("e_machine", ctypes.c_uint16),
        ("compiler", ctypes.c_char_p),
        ("target", ctypes.c_char_p),
        ("compile", _COMPILE),
        ("release", _RELEASE),
        ("self", ctypes.c_void_p),
    ]


@functools.cache
def _lib() -> ctypes.CDLL:
    assert LIB is not None
    lib, vp = ctypes.CDLL(str(LIB)), ctypes.c_void_p
    lib.waboros_engine_new.argtypes = [vp, vp, vp]
    lib.waboros_engine_free.argtypes = [vp]
    lib.waboros_module_load.argtypes = [vp, _U8P, ctypes.c_size_t, vp, ctypes.POINTER(_Error)]
    lib.waboros_module_dump.argtypes = [vp, ctypes.c_char_p, _SIZEP]
    lib.waboros_module_free.argtypes = [vp]
    lib.waboros_module_flags.argtypes = [vp]
    lib.waboros_module_flags.restype = ctypes.c_uint32
    lib.waboros_module_import_count.argtypes = [vp]
    lib.waboros_module_import_count.restype = ctypes.c_size_t
    lib.waboros_module_import.argtypes = [
        vp,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(_Error),
    ]
    lib.waboros_module_export_func.argtypes = [
        vp,
        ctypes.c_char_p,
        ctypes.POINTER(_FuncType),
        _U8P,
        ctypes.c_size_t,
        ctypes.POINTER(_Error),
    ]
    ep, xp, u64p = ctypes.POINTER(_Error), ctypes.POINTER(Extern), ctypes.POINTER(ctypes.c_uint64)
    lib.waboros_store_new.argtypes = [vp, vp, vp, ep]
    lib.waboros_store_free.argtypes = [vp]
    lib.waboros_instantiate.argtypes = [vp, vp, vp, ctypes.c_size_t, vp, ep]
    lib.waboros_export.argtypes = [vp, ctypes.c_char_p, ctypes.c_size_t, xp]
    lib.waboros_call.argtypes = [vp, xp, u64p, ctypes.c_size_t, ep]
    lib.waboros_global_get.argtypes = [vp, xp, u64p]
    lib.waboros_store_interrupt.argtypes = [vp]
    lib.waboros_extern_word.argtypes = [vp, vp]
    lib.waboros_extern_word.restype = ctypes.c_uint64
    lib.waboros_extern_host.argtypes = [vp, ctypes.c_uint64]
    lib.waboros_extern_host.restype = vp
    lib.waboros_host_func.argtypes = [vp, HOST_FN, vp, ctypes.POINTER(_FuncType), xp, ep]
    lib.waboros_host_message.argtypes = [vp, ctypes.c_char_p]
    lib.waboros_memory_grow.argtypes = [vp, xp, ctypes.c_uint64, u64p, ep]
    lib.waboros_table_grow.argtypes = [vp, xp, ctypes.c_uint64, ctypes.c_uint64, u64p, ep]
    lib.waboros_memory_data.argtypes = [vp, xp, ctypes.POINTER(ctypes.c_void_p), u64p]
    lib.waboros_guard_nonchaining.argtypes = [vp, ctypes.c_char_p]
    lib.waboros_rooted.argtypes = [vp, ctypes.c_uint64]
    lib.waboros_rooted.restype = ctypes.c_uint64
    lib.waboros_ref_kind.argtypes = [vp, ctypes.c_uint64]
    lib.waboros_ref_release.argtypes = [vp, ctypes.c_uint64]
    lib.waboros_exception_payload.argtypes = [vp, u64p, ctypes.c_size_t]
    lib.waboros_debug_get.argtypes = [vp, vp, ctypes.POINTER(Debug)]
    lib.waboros_engine_set_collector.argtypes = [vp, _U8P, ctypes.c_size_t, ctypes.POINTER(_Error)]
    # the interpreter's image never chains (faulthandler, the `signal` module): its handler above
    # the C loader's breaks the chain, with Python's reason (S0017 "The guard handler"; `_broken`
    # finds the image the same way, `guard._image_finder`); on Windows a no-op (Decision 12 (9))
    libc = ctypes.pythonapi if WIN else ctypes.CDLL(None)
    for name in ("Py_IncRef", "PyPy_IncRef"):
        if hasattr(libc, name):
            st = lib.waboros_guard_nonchaining(ctypes.cast(getattr(libc, name), vp), _PY_REASON)
            if st != OK:
                raise RuntimeError(f"waboros_guard_nonchaining({name}) returned {st}")
            break
    return lib


# kept for the process: C keeps the pointer
_PY_REASON = ctypes.create_string_buffer(
    b"an interpreter's handler (faulthandler or signal) above ours"
)


@dataclass
class Result:
    code: int
    check: str
    section: str
    msg: str
    dump: str | None  # the inventory dump of an accepted file


_THIN: dict[tuple[bytes, str, str], bytes] = {}


def compile_thin(wasm: bytes, target: str) -> bytes:
    """What the test compiler returns for a fat file's wasm: the thin file of the Python compiler
    (what `artifact.load` regenerates); the one definition of "compiled", for C and for Python."""
    with compile_mode():
        key = hashlib.sha256(wasm).digest(), target, guard.mode()  # the mode the compiler sees
        if key not in _THIN:
            m = parse(wasm)
            validate(m)
            c: Any = base.TARGETS[target]().compile(m)
            _THIN[key] = A.write(c, target=target, module_sha256=key[0])
    return _THIN[key]


@contextlib.contextmanager
def compile_mode() -> Iterator[None]:
    """The bounds mode for the Python compiler: as `WABOROS_JIT_BOUNDS` gives (B9). The one
    exception is `auto` where this build of the C loader has no guard handler (a build without
    `WABOROS_GUARD`; macOS by default until step 7c): there `auto` compiles explicit code, as `auto`
    does on a row without a verified handler. `guard` stays guard and is refused at step 5. Not
    thread-safe: it sets the variable for the duration."""
    old = os.environ.get("WABOROS_JIT_BOUNDS")
    if (old or "auto") != "auto" or guard_handler():
        yield
        return
    os.environ["WABOROS_JIT_BOUNDS"] = "explicit"
    try:
        yield
    finally:
        if old is None:
            del os.environ["WABOROS_JIT_BOUNDS"]
        else:
            os.environ["WABOROS_JIT_BOUNDS"] = old


def guard_row() -> bool:
    """Is this a row where the C loader has a guard handler (S0017 "Rows": Linux glibc x86-64 since
    step 4a; aarch64 since step 6a, ON by default since CI showed item 3 in guard mode, A8)? There a
    build without it is a failure under WABOROS_JIT_REQUIRE=1, not a skip. Windows x64 and ARM64
    since step 8b, ON by default since CI showed item 3 in guard mode there (Decision 12 (8)). macOS
    x86-64 and arm64 (step 7b) have it only in a `-DWABOROS_GUARD=ON` build until step 7c:
    `WABOROS_CLOADER_GUARD=1` says the library is such a build (CI's `build/native-guard`)."""
    if sys.platform == "darwin" and os.environ.get("WABOROS_CLOADER_GUARD") == "1":
        return True
    return MACHINE in (62, 183) and guard.host_row() in ("linux-glibc", "win32")


@functools.cache
def guard_handler() -> bool:
    """Does this build of the C loader run guard files here? (S0017 "Rows": Linux glibc x86-64
    from step 4a; aarch64 from step 6a, ON by default since A8; Windows x64 and ARM64 from step 8b
    ON by default since Decision 12 (8); macOS from step 7b with `-DWABOROS_GUARD=ON`.) Asked of the
    loader itself: the committed guard file of the host is refused at step 5 exactly where it has
    no handler (or the chain is already broken)."""
    f = ROOT / "tests" / "artifact" / "data" / f"v1-d75-host-{ARCH}-guard-thin.wbo"
    if LIB is None or ARCH is None or not f.is_file():
        return False
    e = Engine(None)
    try:
        return e.load(f.read_bytes()).code == OK
    finally:
        e.close()


class Engine:
    """A `waboros_engine`; `target` None: no compiler, else the test compiler of that target."""

    def __init__(self, target: str | None = None) -> None:
        self.lib, self.kept, self.comp = _lib(), {}, None
        self.modules: list[int | None] = []
        self.compiled = 0  # calls of the compile callback (a fat file the strict load refused)
        if target is not None:
            guard_handler()  # cached before a compile callback runs inside a C call (compile_mode)
            compile_ = _COMPILE(
                lambda _s, w, n, _f, o, on, e: self._compile(target, w, n, o, on, e)
            )
            release = _RELEASE(lambda _s, p: self.kept.pop(ctypes.addressof(p.contents), None))
            name = A.compiler_string(target).encode()
            # kept alive: the engine copies the struct, the callbacks must outlive it
            self.comp = _Compiler(MACHINE, name, target.encode(), compile_, release, None)
        self.eng = ctypes.c_void_p()
        comp = ctypes.byref(self.comp) if self.comp else None
        assert (
            self.lib.waboros_engine_new(comp, ctypes.byref(self.eng), ctypes.byref(_Error())) == OK
        )

    def _compile(self, target: str, wasm: Any, n: int, out: Any, outn: Any, e: Any) -> int:
        self.compiled += 1
        try:
            thin = compile_thin(ctypes.string_at(wasm, n), target)
        except BaseException as x:  # an exception must not cross the callback
            e.contents.code, e.contents.msg = E_INTERNAL, repr(x).encode()[:199]
            return E_INTERNAL
        buf = (ctypes.c_uint8 * len(thin)).from_buffer_copy(thin)
        self.kept[ctypes.addressof(buf)] = buf
        out[0], outn[0] = ctypes.cast(buf, _U8P), len(thin)
        return 0

    def set_collector(self, b: bytes) -> None:
        """`waboros_engine_set_collector` (path 2, C4), or `CError`."""
        buf, err = (ctypes.c_uint8 * len(b)).from_buffer_copy(b), _Error()
        if self.lib.waboros_engine_set_collector(self.eng, buf, len(b), ctypes.byref(err)) != OK:
            raise CError(err)

    def load(self, b: bytes) -> Result:
        buf = (ctypes.c_uint8 * len(b)).from_buffer_copy(b)
        mod, err = ctypes.c_void_p(), _Error()
        st = self.lib.waboros_module_load(
            self.eng, buf, len(b), ctypes.byref(mod), ctypes.byref(err)
        )
        if st != OK:
            return Result(st, err.check.decode(), err.section.decode(), err.msg.decode(), None)
        n = ctypes.c_size_t(0)
        self.lib.waboros_module_dump(mod, None, ctypes.byref(n))
        text = ctypes.create_string_buffer(n.value + 1)
        n = ctypes.c_size_t(n.value + 1)
        assert self.lib.waboros_module_dump(mod, text, ctypes.byref(n)) == OK
        self.lib.waboros_module_free(mod)
        return Result(OK, "", "", "", text.raw[: n.value].decode())

    def load_module(self, b: bytes) -> int:
        """`waboros_module_load` kept (a handle), or `CError`."""
        buf = (ctypes.c_uint8 * len(b)).from_buffer_copy(b)
        mod, err = ctypes.c_void_p(), _Error()
        st = self.lib.waboros_module_load(
            self.eng, buf, len(b), ctypes.byref(mod), ctypes.byref(err)
        )
        if st != OK:
            raise CError(err)
        self.modules.append(mod.value)
        return cast_int(mod.value)

    def export_func(self, module: int, name: str, cap: int = 64) -> tuple[bytes, bytes]:
        """`waboros_module_export_func`: the params and the results as type bytes, or `CError`."""
        ft, buf, err = _FuncType(), (ctypes.c_uint8 * cap)(), _Error()
        if self.lib.waboros_module_export_func(
            module, name.encode(), ctypes.byref(ft), buf, cap, ctypes.byref(err)
        ):
            raise CError(err)
        raw = bytes(buf[: ft.nparams + ft.nresults])
        return raw[: ft.nparams], raw[ft.nparams :]

    def import_count(self, module: int) -> int:
        return int(self.lib.waboros_module_import_count(module))

    def import_(self, module: int, i: int) -> tuple[str, str, int]:
        """`waboros_module_import`: (module, name, kind) of import `i`, or `CError`."""
        mp, np_, ml, nl = ctypes.c_void_p(), ctypes.c_void_p(), ctypes.c_size_t(), ctypes.c_size_t()
        kind, err = ctypes.c_uint32(), _Error()
        if self.lib.waboros_module_import(
            module, i, ctypes.byref(mp), ctypes.byref(ml), ctypes.byref(np_), ctypes.byref(nl),
            ctypes.byref(kind), ctypes.byref(err),
        ):  # fmt: skip
            raise CError(err)
        return (
            ctypes.string_at(mp, ml.value).decode(),
            ctypes.string_at(np_, nl.value).decode(),
            kind.value,
        )

    def flags(self, module: int) -> int:
        return int(self.lib.waboros_module_flags(module))

    def close(self) -> None:
        for m in getattr(self, "modules", []):
            self.lib.waboros_module_free(m)
        self.lib.waboros_engine_free(self.eng)


def cast_int(v: int | None) -> int:
    assert v is not None
    return v


class CError(Exception):
    """A status of the C API other than OK, with its `waboros_error`."""

    def __init__(self, err: _Error) -> None:
        self.code, self.trap = err.code, err.trap
        self.tag, self.npayload = err.tag, err.npayload  # WABOROS_E_EXCEPTION
        self.msg = err.msg.decode(errors="replace")
        super().__init__(f"C loader status {self.code}: {self.msg}")


class Store:
    """A `waboros_store` of `engine`: instantiate (with imports: other instances' exports), export,
    call, global_get, interrupt, host words. Values are part-3 slots (a v128 takes two)."""

    def __init__(self, engine: Engine) -> None:
        self.engine, self.lib = engine, engine.lib
        self.st, err = ctypes.c_void_p(), _Error()
        self.pending: BaseException | None = None  # a host function's exception, raised by `call`
        self.callbacks: list[Any] = []  # kept alive with the store
        if self.lib.waboros_store_new(engine.eng, None, ctypes.byref(self.st), ctypes.byref(err)):
            raise CError(err)

    def instantiate(self, module: int, imports: list[Extern] | None = None) -> int:
        inst, err = ctypes.c_void_p(), _Error()
        ims = imports or []
        arr = (Extern * max(len(ims), 1))(*ims)
        if self.lib.waboros_instantiate(
            self.st, module, arr, len(ims), ctypes.byref(inst), ctypes.byref(err)
        ):
            pending, self.pending = self.pending, None  # a host start function's exception
            if err.code == E_HOST and pending is not None:
                raise pending
            raise CError(err)
        return cast_int(inst.value)

    def export(self, inst: int, name: str) -> Extern | None:
        x, b = Extern(), name.encode()
        return x if self.lib.waboros_export(inst, b, len(b), ctypes.byref(x)) == OK else None

    def call(self, func: Extern, args: list[int], nslots: int) -> list[int]:
        """`nslots` >= max(arguments, results); the slots after the call (results first)."""
        slots, err = (ctypes.c_uint64 * max(nslots, 1))(*args), _Error()
        if self.lib.waboros_call(self.st, ctypes.byref(func), slots, nslots, ctypes.byref(err)):
            pending, self.pending = self.pending, None
            if err.code == E_HOST and pending is not None:
                raise pending  # the host's own exception, nested or not (as Instance._error)
            raise CError(err)
        return list(slots)

    def host_func(self, fn: Any, params: bytes, results: bytes) -> Extern:
        """A host function of the store (`waboros_host_func`): `fn(args) -> results`, raw slots (a
        v128 takes two). The callback never lets an exception out (S0017 A13: ctypes would return
        0, a success): a `Trap` with a public code returns that status, anything else is kept as
        `pending`, its text given with `waboros_host_message`, and returns 13."""
        from waboros.targets.base import Trap

        np_ = sum(2 if b == 0x7B else 1 for b in params)
        nr_ = sum(2 if b == 0x7B else 1 for b in results)

        def cb(_env: Any, slots: Any) -> int:
            try:
                try:
                    res = list(fn(slots[:np_]))
                    if len(res) != nr_:  # as zip(strict=True) in Python's `_host`
                        raise ValueError(f"host function returned {len(res)} slots, not {nr_}")
                    for i, r in enumerate(res):
                        slots[i] = r & ((1 << 64) - 1)
                    return 0
                except Trap as e:
                    if int(e.code) in TRAP_STATUSES:
                        return int(e.code)
                    self.pending = e
                except BaseException as e:  # noqa: BLE001 - kept for the entry, as Python's `_host`
                    self.pending = e
                self.lib.waboros_host_message(self.st, repr(self.pending).encode()[:199])
            except BaseException:  # noqa: BLE001, S110 - nothing leaves a callback (A13)
                pass
            return E_HOST

        c = HOST_FN(cb)
        self.callbacks.append(c)
        ft = _FuncType(len(params), len(results), params + results)
        x, err = Extern(), _Error()
        if self.lib.waboros_host_func(
            self.st, c, None, ctypes.byref(ft), ctypes.byref(x), ctypes.byref(err)
        ):
            raise CError(err)
        return x

    def memory_grow(self, mem: Extern, delta: int) -> int:
        old, err = ctypes.c_uint64(), _Error()
        if self.lib.waboros_memory_grow(
            self.st, ctypes.byref(mem), delta, ctypes.byref(old), ctypes.byref(err)
        ):
            raise CError(err)
        return old.value

    def table_grow(self, tab: Extern, delta: int, init: int = 0) -> int:
        old, err = ctypes.c_uint64(), _Error()
        if self.lib.waboros_table_grow(
            self.st, ctypes.byref(tab), delta, init, ctypes.byref(old), ctypes.byref(err)
        ):
            raise CError(err)
        return old.value

    def memory_data(self, mem: Extern) -> tuple[int, int]:
        """(base address, size in bytes); RuntimeError when refused (another thread)."""
        base, size = ctypes.c_void_p(), ctypes.c_uint64()
        if self.lib.waboros_memory_data(
            self.st, ctypes.byref(mem), ctypes.byref(base), ctypes.byref(size)
        ):
            raise RuntimeError("waboros_memory_data refused")
        return base.value or 0, size.value

    def global_get(self, g: Extern) -> tuple[int, int]:
        v = (ctypes.c_uint64 * 2)()
        st = self.lib.waboros_global_get(self.st, ctypes.byref(g), v)
        if st != OK:
            raise RuntimeError(f"waboros_global_get: status {st}")
        return v[0], v[1]

    def debug(self, inst: int | None = None) -> Debug:
        """The store's numbers (`waboros_debug_get`, tests only)."""
        d = Debug()
        assert self.lib.waboros_debug_get(self.st, inst, ctypes.byref(d)) == OK
        return d

    def extern_word(self, key: int) -> int:
        """The host word of host value `key` (a non-zero number the caller chose)."""
        w = self.lib.waboros_extern_word(self.st, key)
        if not w:
            raise MemoryError("too many host references in one store")
        return w

    def extern_host(self, word: int) -> int | None:
        """The key of a live host word, else None."""
        return self.lib.waboros_extern_host(self.st, word)

    def ref_kind(self, handle: int) -> str | None:
        """A handle's kind (`REF_KINDS`), None for no live handle."""
        k = self.lib.waboros_ref_kind(self.st, handle)
        return REF_KINDS[k] if 0 <= k < len(REF_KINDS) else None

    def rooted(self, handle: int) -> int:
        return self.lib.waboros_rooted(self.st, handle)

    def release(self, handle: int) -> None:
        self.lib.waboros_ref_release(self.st, handle)

    def payload(self, n: int) -> list[int]:
        """The slots of the last failing entry's exception (`npayload` of its error)."""
        slots = (ctypes.c_uint64 * max(n, 1))()
        if self.lib.waboros_exception_payload(self.st, slots, n) != OK:
            raise RuntimeError("no exception payload kept")
        return list(slots[:n])

    def interrupt(self) -> None:
        self.lib.waboros_store_interrupt(self.st)

    def close(self) -> None:
        self.lib.waboros_store_free(self.st)
