# pyright: basic
"""S0017 "Runtime tests": the scenarios of tests/jit through the C loader, with the Python tests'
expectations (step 3b; the GC ones and the exit-record test, A9, from step 5b, adapted as C8). The
`test_abi.py` ones were hand-assembled there; here they are WAT modules with host imports (C host
functions through `dispatch`, D75). D71's distinctness since step 6b (A5). The native-stack cap
on a small thread and the interrupt from another thread are in `test_store.py`. Explicit bounds;
the host's target (`shim.HOST`: x86-64, and aarch64 from step 6a)."""

import ctypes
import hashlib
import random
import threading
from collections.abc import Callable, Sequence
from typing import Any

import pytest

from tests.cloader import shim
from tests.jit import need
from tests.jit.test_gc_collect import HOSTCATCH as GC_HOSTCATCH
from tests.jit.test_gc_collect import TABLES as GC_TABLES
from tests.jit.test_gc_collect import W as GC_W
from tests.jit.test_gc_nested import W as NESTED_W
from tests.jit.test_gc_roots import (
    CALLEE,
    CALLER,
    EXPORTER,
    HOLDER,
    IMPORTER,
    T16,
    T16C,
    T24,
    T25,
    TABLE,
    TAILER,
)
from tests.jit.test_gc_roots import N as N_ROOTS
from tests.watcache import wat2wasm
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets import base
from waboros.targets.base import Trap, TrapCode
from waboros.targets.jit.common import artifact as A
from waboros.targets.jit.common import gc

M32, M64 = (1 << 32) - 1, (1 << 64) - 1
I32, I64 = b"\x7f", b"\x7e"


@pytest.fixture
def st(monkeypatch: pytest.MonkeyPatch) -> Any:
    need(shim.LIB, "build/native's loader library (S0017)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only (S0017 steps 2, 6a)")
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")
    eng = shim.Engine(shim.HOST)
    s = shim.Store(eng)
    yield s
    s.close()
    eng.close()


class Inst:
    """An instance of `wat` in store `st`, called by export name with raw slots."""

    def __init__(self, st: shim.Store, wat: str, imports: Sequence[shim.Extern] = ()) -> None:
        w = wat2wasm(wat)
        m = parse(w)
        validate(m)
        c: Any = base.TARGETS[shim.HOST]().compile(m)
        self.st, self.mod, self.c = st, m, c
        self.h = st.instantiate(
            st.engine.load_module(A.write(c, target=shim.HOST, wasm=w)), list(imports)
        )

    def x(self, name: str) -> shim.Extern:
        x = self.st.export(self.h, name)
        assert x is not None, name
        return x

    def __call__(self, name: str, *args: int, n: int = 1) -> list[int]:
        return self.st.call(self.x(name), list(args), max(n, len(args)))[:n]


def _code(f: Callable[[], object]) -> object:
    try:
        f()
    except shim.CError as e:
        return e.trap if e.code == shim.E_TRAP else e.code
    return None


def _in_thread(fn: Callable[[], object]) -> object:
    out: list[object] = []

    def run() -> None:
        try:
            out.append(fn())
        except BaseException as e:  # noqa: BLE001 - reported to the caller
            out.append(e)

    t = threading.Thread(target=run)
    t.start()
    t.join()
    return out[0]


# ---------------------------------------------------------------- nested entries
def test_reentry_inner_trap_reaches_the_host(st: shim.Store) -> None:
    caught: list[object] = []

    def host(args: Sequence[int]) -> list[int]:
        caught.append(_code(lambda: i("inner")))
        return [41]

    i = Inst(st, """(module (import "h" "f" (func $h (result i32)))
      (func (export "outer") (result i32) (i32.add (call $h) (i32.const 1)))
      (func (export "inner") (result i32) (i32.div_s (i32.const 0x80000000) (i32.const -1))))""",
             [st.host_func(host, b"", I32)])  # fmt: skip
    assert i("outer") == [42] and caught == [TrapCode.INTEGER_OVERFLOW]


def test_reentry_50_deep(st: shim.Store) -> None:
    def host(args: Sequence[int]) -> list[int]:
        return [i("g", args[0] - 1)[0] + 1 if args[0] else 1000]

    i = Inst(st, """(module (import "h" "f" (func $h (param i32) (result i32)))
      (func (export "g") (param i32) (result i32) (call $h (local.get 0))))""",
             [st.host_func(host, I32, I32)])  # fmt: skip
    assert i("g", 50) == [1050]


# ---------------------------------------------------------------- interrupts
def test_interrupt_is_consumed_in_every_context_of_the_store(st: shim.Store) -> None:
    a = Inst(st, '(module (func (export "spin") (loop br 0)))')
    b = Inst(st, '(module (func (export "nop") (loop (br_if 0 (i32.const 0)))))')
    timer = threading.Timer(0.1, st.interrupt)
    timer.start()
    assert _code(lambda: a("spin", n=0)) == shim.E_INTERRUPT
    timer.join()
    assert b("nop", n=0) == []
    st.interrupt()  # made while idle: stays set for the next call
    assert _code(lambda: b("nop", n=0)) == shim.E_INTERRUPT


# ---------------------------------------------------------------- host errors
ODD_TRAP = Trap(13, "trap 13")  # type: ignore[arg-type]  # 13 is no wasm trap: a host exception
HOSTS = """(module (import "h" "raises" (func $r)) (import "h" "outer" (func $o))
  (func (export "call0") (call $r)) (func (export "call1") (call $o)))"""


@pytest.mark.parametrize("exc", [ValueError("v"), KeyboardInterrupt(), IndexError("i"), ODD_TRAP])
@pytest.mark.parametrize("nested", [False, True])
def test_host_exception_surfaces_as_itself(
    st: shim.Store, exc: BaseException, nested: bool
) -> None:
    def raises(args: Sequence[int]) -> list[int]:
        raise exc

    def outer(args: Sequence[int]) -> list[int]:
        return i("call0", n=0)  # the inner entry raises; it passes through here

    i = Inst(st, HOSTS, [st.host_func(raises, b"", b""), st.host_func(outer, b"", b"")])
    with pytest.raises(type(exc)) as got:
        i("call1" if nested else "call0", n=0)
    assert got.value is exc and st.pending is None


def test_an_escaping_exception_is_never_a_success(st: shim.Store) -> None:
    """The shim's D34 rule (A13): the callback catches everything and returns 13."""

    def raises(args: Sequence[int]) -> list[int]:
        raise SystemExit(3)

    i = Inst(st, """(module (import "h" "f" (func $f (result i32)))
      (func (export "go") (result i32) (i32.add (call $f) (i32.const 5))))""",
             [st.host_func(raises, b"", I32)])  # fmt: skip
    with pytest.raises(SystemExit):
        i("go")


def test_a_host_trap_14_is_a_host_error_never_status_14(st: shim.Store) -> None:
    forged = Trap(TrapCode.UNCAUGHT_EXCEPTION, "forged")

    def host(args: Sequence[int]) -> list[int]:
        raise forged

    i = Inst(st, """(module (import "h" "f" (func $f))
      (func (export "go") (result i32)
        (block (try_table (catch_all 0) (call $f))) (i32.const 1)))""",
             [st.host_func(host, b"", b"")])  # fmt: skip
    with pytest.raises(Trap) as e:
        i("go")
    assert e.value is forged and str(e.value) == "forged"


def test_a_host_function_called_directly_and_reexported(st: shim.Store) -> None:
    f = st.host_func(lambda a: [a[0] + 1 | 1 << 40], I32, I32)  # garbage above 32 bits: masked
    assert st.call(f, [5], 1) == [6]
    i = Inst(
        st,
        '(module (import "h" "f" (func $f (param i32) (result i32))) (export "hf" (func $f)))',
        [f],
    )
    assert i("hf", 6) == [7]
    j = Inst(
        st,
        """(module (import "i" "hf" (func $f (param i32) (result i32)))
      (func (export "go") (param i32) (result i32) (call $f (local.get 0))))""",
        [i.x("hf")],
    )
    assert j("go", 7) == [8]
    with pytest.raises(shim.CError) as e:  # A3: the type must be exactly the import's
        Inst(st, '(module (import "h" "f" (func $f (param i64) (result i32))))', [f])
    assert e.value.code == shim.E_LINK


# ---------------------------------------------------------------- stacks
def test_value_stack_overflow(st: shim.Store) -> None:
    calls: list[int] = []
    params = " ".join(["i64"] * 100)
    args = " ".join(f"(local.get {k})" for k in range(100))
    i = Inst(st, f"""(module (import "h" "f" (func $h))
      (func $r (export "r") (param {params}) (call $h) (call $r {args})))""",
             [st.host_func(lambda a: calls.append(1) or [], b"", b"")])  # fmt: skip
    assert _code(lambda: i("r", *range(100), n=0)) == TrapCode.STACK_OVERFLOW
    assert 1000 < len(calls) <= (1 << 20) // 800  # 100 slots a frame on the 1 MiB value stack


# ---------------------------------------------------------------- memories and tables
MOVE = """(module (import "h" "f" (func $h)) (memory $a (export "a") i64 1) (memory $b i64 1)
  (func $get (param i64) (result i64) (i64.load (local.get 0)))
  (func (export "grow0") (param i64) (result i64) (memory.grow $a (local.get 0)))
  (func (export "grow1") (param i64) (result i64) (memory.grow $b (local.get 0)))
  (func (export "put0") (param i64 i64) (i64.store $a (local.get 0) (local.get 1)))
  (func (export "get0") (param i64) (result i64) (i64.load $a (local.get 0)))
  (func (export "put1") (param i64 i64) (i64.store $b (local.get 0) (local.get 1)))
  (func (export "get1") (param i64) (result i64) (i64.load $b (local.get 0)))
  (func (export "outer") (result i64 i64 i64 i64)
    (i64.store (i64.const 8) (i64.const 77)) (i64.store $b (i64.const 8) (i64.const 78))
    (call $h)
    (i64.load (i64.const 8)) (call $get (i64.const 8)) (i64.load $b (i64.const 8))
    (i64.store (i64.sub (i64.shl (memory.size) (i64.const 16)) (i64.const 8)) (i64.const 79))
    (call $get (i64.sub (i64.shl (memory.size) (i64.const 16)) (i64.const 8)))))"""
IMPORT_A = """(module (import "m" "a" (memory i64 1))
  (func (export "get") (param i64) (result i64) (i64.load (local.get 0)))
  (func (export "grow") (param i64) (result i64) (memory.grow (local.get 0))))"""
FIRST, SECOND = 70_000, 110_000  # pages: past the 4 GiB reservation, then past its 2 GiB reserve


def test_move_from_wasm(st: shim.Store) -> None:
    """Marks survive both moves of both memories, the new end is usable and the next byte traps;
    the base changes at each move and not inside the growth reserve."""
    i = Inst(st, MOVE, [st.host_func(lambda a: [], b"", b"")])
    marks = [0, 8, 65528, 4 * 65536 + 8]
    for m in "01":
        i(f"put{m}", 0, 0x1111, n=0)
        i(f"put{m}", 65528, 0x2222, n=0)
        assert i(f"grow{m}", 4) == [1]
        i(f"put{m}", 4 * 65536 + 8, 0x3333, n=0)
        for pages in (FIRST, SECOND):
            base = st.memory_data(i.x("a"))[0]
            assert i(f"grow{m}", pages - 5 if pages == FIRST else SECOND - FIRST) == [
                5 if pages == FIRST else FIRST
            ]
            assert (st.memory_data(i.x("a"))[0] != base) == (m == "0")
            assert [i(f"get{m}", k)[0] for k in marks] == [0x1111, 0, 0x2222, 0x3333]
            i(f"put{m}", pages * 65536 - 8, pages, n=0)
            assert i(f"get{m}", pages * 65536 - 8) == [pages]
            past = pages * 65536 - 7
            assert _code(lambda: i(f"get{m}", past)) == TrapCode.MEMORY_OUT_OF_BOUNDS  # noqa: B023
        base = st.memory_data(i.x("a"))[0]
        assert (
            i(f"grow{m}", 1) == [SECOND] and st.memory_data(i.x("a"))[0] == base
        )  # in the reserve


@pytest.mark.parametrize("how", ["wasm", "host"])
def test_move_in_a_nested_entry(st: shim.Store, how: str) -> None:
    """wasm -> host -> (wasm memory.grow | waboros_memory_grow) moves memory 0 under a suspended
    frame, which then uses it directly and through a call; an importer sees the move too."""
    box: dict[str, Inst] = {}

    def f(args: Sequence[int]) -> list[int]:
        i = box["i"]
        if how == "wasm":
            assert i("grow0", FIRST) == [1]
        else:
            assert st.memory_grow(i.x("a"), FIRST) == 1
        assert i("grow1", 20) == [1]
        return []

    i = box["i"] = Inst(st, MOVE, [st.host_func(f, b"", b"")])
    j = Inst(st, IMPORT_A, [i.x("a")])
    top = (FIRST + 1) * 65536
    assert i("outer", n=4) == [77, 77, 78, 79]
    assert j("get", 8) == [77] and j("get", top - 8) == [79]
    assert _code(lambda: j("get", top - 7)) == TrapCode.MEMORY_OUT_OF_BOUNDS
    base = st.memory_data(i.x("a"))[0]
    assert (
        j("grow", 40_000) == [FIRST + 1] and st.memory_data(i.x("a"))[0] != base
    )  # moved by the importer
    assert i("get0", 8) == [77] and i("get0", (FIRST + 40_001) * 65536 - 8) == [0]


def test_table64_grow_results_and_cap(st: shim.Store) -> None:
    """-1 at the table's width; the D27 cap of 10M elements."""
    grow = "(func (export {n}) (param {a}) (result {a})"
    grow += " (table.grow {t} (ref.null func) (local.get 0)))"
    tabs = "(table $t i64 5 20 funcref) (table $u 5 funcref) (table $big i64 1 funcref)"
    each = (("$big", "i64"), ("$t", "i64"), ("$u", "i32"))
    body = "".join(grow.format(n=f'"grow{t}"', t=t, a=a) for t, a in each)
    i = Inst(st, f"(module {tabs} {body})")
    assert i("grow$big", 10_000_000) == [M64] and i("grow$big", 9_999_999) == [1]
    assert i("grow$t", 100) == [M64] and i("grow$u", 10_000_000) == [M32]


@pytest.mark.parametrize("n", [1 << 61, M64])
def test_huge_table_minimum_is_out_of_memory(st: shim.Store, n: int) -> None:
    with pytest.raises(shim.CError) as e:
        Inst(st, f"(module (table i64 {n} funcref))")
    assert e.value.code == shim.E_RESOURCE
    assert e.value.msg == f"out of memory (failed to allocate {8 * n} bytes)"


def test_table_grow_across_nested_entries(st: shim.Store) -> None:
    box: dict[str, Inst] = {}
    i = box["i"] = Inst(st, """(module
      (type $ii (func (param i32) (result i32)))
      (import "env" "reenter" (func $re (result i32)))
      (table $t (export "t") 1 funcref)
      (elem declare func $neg)
      (func $neg (type $ii) (i32.sub (i32.const 0) (local.get 0)))
      (func (export "grow") (param i32) (result i32)
        (table.grow $t (ref.func $neg) (local.get 0)))
      (func (export "outer") (result i32 i32 i32)
        (call $re) (table.size $t)
        (call_indirect $t (type $ii) (i32.const 9) (i32.const 1000))))""",
        [st.host_func(lambda a: box["i"]("grow", 1000), b"", I32)])  # fmt: skip
    assert i("outer", n=3) == [1, 1001, -9 & M32]
    assert i("grow", 20_000_000) == [M32]  # the 10M element cap (D27)
    assert st.table_grow(i.x("t"), 5) == 1001


# ---------------------------------------------------------------- references
def test_externref_round_trip(st: shim.Store) -> None:
    """Host objects come back as themselves (globals, tables, parameters); null is 0."""
    objs: dict[int, object] = {}

    def word(o: object) -> int:
        objs[id(o)] = o
        return st.extern_word(id(o))

    def back(w: int) -> object:
        return None if not w else objs[st.extern_host(w) or 0]

    i = Inst(
        st,
        """(module
      (table $t 2 externref)
      (global $g (export "g") (mut externref) (ref.null extern))
      (func (export "id") (param externref) (result externref) (local.get 0))
      (func (export "keep") (param externref) (global.set $g (local.get 0))
        (table.set $t (i32.const 1) (local.get 0)))
      (func (export "back") (result externref externref)
        (table.get $t (i32.const 0)) (table.get $t (i32.const 1)))
      (func (export "isnull") (param externref) (result i32) (ref.is_null (local.get 0))))""",
    )
    a, b = object(), ["x"]
    assert back(i("id", word(a))[0]) is a and i("id", 0) == [0]
    i("keep", word(b), n=0)
    assert [back(w) for w in i("back", n=2)] == [None, b]
    assert back(st.global_get(i.x("g"))[0]) is b
    assert i("isnull", 0) == [1] and i("isnull", word(a)) == [0]
    with pytest.raises(
        shim.CError
    ) as e:  # a word that is no live host value: refused before any run
        i("id", 1000 << 2 | 2)
    assert e.value.code == shim.E_TYPE


def test_funcref_out_and_back_in(st: shim.Store) -> None:
    i = Inst(
        st,
        """(module
      (type $ii (func (param i32) (result i32)))
      (table $t 1 funcref)
      (elem declare func $sq)
      (func $sq (type $ii) (i32.mul (local.get 0) (local.get 0)))
      (func (export "get") (result funcref) (ref.func $sq))
      (func (export "run") (param funcref i32) (result i32)
        (table.set $t (i32.const 0) (local.get 0))
        (call_indirect $t (type $ii) (local.get 1) (i32.const 0))))""",
    )
    (f,) = i("get")
    assert f and i("get") == [f] and i("run", f, 7) == [49]
    assert _code(lambda: i("run", 0, 7)) == TrapCode.INDIRECT_CALL_TO_NULL
    assert _code(lambda: i("run", f + 8, 7)) == shim.E_TYPE  # not a record of this store


# ---------------------------------------------------------------- D71: a copy per compiler string
D71 = """(module
  (import "h" "id" (func $id (result i32)))
  (type $ii (func (param i32) (result i32)))
  (table $t 1 funcref)
  (elem declare func $f)
  (func $f (type $ii) (i32.add (i32.mul (call $id) (i32.const 1000)) (local.get 0)))
  (func (export "get") (result funcref) (ref.func $f))
  (func (export "run") (param funcref i32) (result i32)
    (table.set $t (i32.const 0) (local.get 0))
    (call_indirect $t (type $ii) (local.get 1) (i32.const 0))))"""


def test_d71_a_relabelled_file_has_its_own_copy(st: shim.Store) -> None:
    """The boundary row (S0017 A5): a thin file re-labelled with another compiler version (E1, the
    token mutation of `cases.py`) loads beside the original in one engine with its own copy: the
    instances' HOST_BRIDGE (context word 8, `waboros_debug.host_bridge`) differ, a second instance
    of the original shares the first's; calls through a funcref table cross the two copies both
    ways, each callee reaching its own host import through its own bridge."""
    w = wat2wasm(D71)
    m = parse(w)
    validate(m)
    c: Any = base.TARGETS[shim.HOST]().compile(m)
    sha = hashlib.sha256(w).digest()
    orig = A.write(c, target=shim.HOST, module_sha256=sha)
    tok = A.compiler_string(shim.HOST).split(" ")
    with pytest.MonkeyPatch.context() as mp:
        mp.setattr(A, "compiler_string", lambda _t: " ".join([tok[0], tok[1] + "e1", *tok[2:]]))
        relabelled = A.write(c, target=shim.HOST, module_sha256=sha)
    assert relabelled != orig

    def inst(f: bytes, k: int) -> int:
        h = st.host_func(lambda _a: [k], b"", I32)
        return st.instantiate(st.engine.load_module(f), [h])

    a, b, a2 = inst(orig, 1), inst(relabelled, 2), inst(orig, 3)
    ba, bb, ba2 = (st.debug(i).host_bridge for i in (a, b, a2))
    assert ba and bb and ba != bb and ba2 == ba

    def x(i: int, name: str) -> shim.Extern:
        e = st.export(i, name)
        assert e is not None
        return e

    (fa,), (fb,) = (st.call(x(i, "get"), [], 1) for i in (a, b))
    pairs = ((a, fb), (b, fa), (a, fa), (b, fb), (a2, fb))  # across the copies, then within one
    got = [st.call(x(i, "run"), [f, 7], 2)[0] for i, f in pairs]
    assert got == [2007, 1007, 1007, 2007, 2007]


QUERY = """(module
  (import "h" "f" (func $f (param f32 i64) (result i32)))
  (import "h" "m" (memory 1))
  (import "k" "g" (global i32))
  (export "memory" (memory 0))
  (export "imp" (func $f))
  (func (export "multi") (param i32 f64) (result i64 f32 i32)
    (i64.const 0) (f32.const 0) (i32.const 0))
  (func (export "refs") (param externref) (result funcref) (ref.null func)))"""


def test_module_query_export_type_and_flags(st: shim.Store) -> None:
    """`waboros_module_export_func` and `waboros_module_flags` (step 6b, what `waboros_run` uses):
    the imports (count, order, names, kinds, an index past the end), a multi-value type, an
    imported function re-exported, reference types, and the errors (unknown name, a memory, a
    buffer too small); the BOUNDS_GUARD flag of the committed thin guard and explicit files."""
    w = wat2wasm(QUERY)
    m = parse(w)
    validate(m)
    c: Any = base.TARGETS[shim.HOST]().compile(m)
    e = st.engine
    mod = e.load_module(A.write(c, target=shim.HOST, module_sha256=hashlib.sha256(w).digest()))
    assert e.export_func(mod, "multi") == (b"\x7f\x7c", b"\x7e\x7d\x7f")
    assert e.export_func(mod, "imp") == (b"\x7d\x7e", b"\x7f")
    assert e.export_func(mod, "refs") == (b"\x6f", b"\x70")
    for name in ("nope", "memory"):
        with pytest.raises(shim.CError) as x:
            e.export_func(mod, name)
        assert x.value.code == shim.E_ARG
    with pytest.raises(shim.CError) as x:
        e.export_func(mod, "multi", cap=4)  # 2 + 3 values
    assert x.value.code == shim.E_ARG
    assert e.import_count(mod) == 3
    assert [e.import_(mod, i) for i in range(3)] == [("h", "f", 0), ("h", "m", 2), ("k", "g", 3)]
    with pytest.raises(shim.CError) as x:
        e.import_(mod, 3)
    assert x.value.code == shim.E_ARG
    assert e.flags(mod) == c.flags  # this process's bounds mode
    data = shim.ROOT / "tests" / "artifact" / "data"
    for bounds, want in (("explicit", 0), ("guard", 1)):
        if bounds == "guard" and not shim.guard_handler():
            continue
        f = (data / f"v1-d75-host-{shim.ARCH}-{bounds}-thin.wbo").read_bytes()
        assert e.flags(e.load_module(f)) & 1 == want


def test_the_mixed_engine_uses_both_compilers_and_never_the_callback() -> None:
    """S0017 A4 (6b review): a fat file the strict load refused would be recompiled by the engine's
    own `jit-<arch>` compiler and the mix would silently be one compiler. Four modules and the
    spectest module go through `cloader-mixed-<arch>`: two per compiler, spectest counted apart,
    and the compile callback is never called."""
    from tests.cloader import engine
    from tests.spec import fetch

    need(shim.LIB, "build/native's loader library (S0017)")
    make = engine.engines().get(f"cloader-mixed-{shim.ARCH}")
    if make is None or not (fetch.CACHE_DIR / "spectest.wasm").is_file():
        pytest.skip("no mixed engine on this row, or the spec suite is not fetched")
    e: Any = make()
    try:
        for _ in range(4):
            e.load(wat2wasm(QUERY))
        e.load(e.spectest)
        assert e.eng.compiled == 0
        assert e.loaded == {f"jit-{shim.ARCH}": 2, f"jit-sljit-{shim.ARCH}": 2, "spectest": 1}
    finally:
        e.store.close()
        e.eng.close()


# ---------------------------------------------------------------- threads
def test_another_thread_is_refused_while_a_host_import_runs(st: shim.Store) -> None:
    """Entry, waboros_memory_grow, waboros_table_grow and instantiation from another thread are
    refused before anything changes; the owner thread may grow; the owner stays after the call."""
    box: dict[str, Inst] = {}

    def f(args: Sequence[int]) -> list[int]:
        i = box["i"]
        tries = [
            lambda: i("nop", n=0),
            lambda: st.memory_grow(i.x("a"), 1),
            lambda: st.table_grow(i.x("t"), 1),
            lambda: Inst(st, IMPORT_A, [i.x("a")]),
        ]
        for t in tries:
            e = _in_thread(t)
            assert isinstance(e, shim.CError) and e.code == shim.E_THREAD, e
        assert st.memory_grow(i.x("a"), 1) == 1
        return []

    i = box["i"] = Inst(st, """(module (import "h" "f" (func $h)) (memory (export "a") i64 1)
      (table (export "t") 1 funcref)
      (func (export "outer") (result i64) (call $h) (memory.size))
      (func (export "nop")))""", [st.host_func(f, b"", b"")])  # fmt: skip
    assert i("outer") == [2]
    e = _in_thread(lambda: st.memory_grow(i.x("a"), 1))
    assert isinstance(e, shim.CError) and e.code == shim.E_THREAD


# ---------------------------------------------------------------- host functions: edges
LOOP = """(module (import "h" "f" (func $h)) (global $n (mut i32) (i32.const 0))
  (func (export "go") (result i32) (call $h)
    (loop $l (global.set $n (i32.add (global.get $n) (i32.const 1)))
      (br_if $l (i32.lt_u (global.get $n) (i32.const 100000))))
    (global.get $n)))"""


def test_a_direct_host_call_never_consumes_an_interrupt(st: shim.Store) -> None:
    """Only an outermost JIT entry consumes the interrupt words (`JitInstance.call` of a host
    import touches none): a nested direct host call that traps 12 leaves the request for wasm."""
    k = st.host_func(lambda a: (_ for _ in ()).throw(Trap(TrapCode(12))), b"", b"")

    def h(args: Sequence[int]) -> list[int]:
        st.interrupt()
        assert _code(lambda: st.call(k, [], 0)) == shim.E_INTERRUPT  # swallowed here
        return []

    i = Inst(st, LOOP, [st.host_func(h, b"", b"")])
    assert _code(lambda: i("go")) == shim.E_INTERRUPT


def test_host_types_results_and_arguments(st: shim.Store) -> None:
    FR, ER, F32, V128 = b"\x70", b"\x6f", b"\x7d", b"\x7b"
    good = st.extern_word(5)
    out = {"f": 0, "e": good}
    ref_f = st.host_func(lambda a: [out["f"]], b"", FR)
    ref_e = st.host_func(lambda a: [out["e"]], b"", ER)
    i = Inst(st, """(module (import "h" "f" (func $f (result funcref)))
      (import "h" "e" (func $e (result externref)))
      (func (export "f") (result funcref) (call $f))
      (func (export "e") (result externref) (call $e)))""",
             [ref_f, ref_e])  # fmt: skip
    assert i("f") == [0] and i("e") == [good]
    out["f"], out["e"] = 8, 1000 << 2 | 2  # A11: no record of the store, no live host value
    for name in "fe":
        with pytest.raises(shim.CError) as e:
            i(name)
        assert e.value.code == shim.E_HOST and "reference result" in e.value.msg
    for imp in ("(result (ref func))", "(result externref)"):  # A3: exactly, nullability included
        with pytest.raises(shim.CError) as e:
            Inst(st, f'(module (import "h" "f" (func {imp})))', [ref_f])
        assert e.value.code == shim.E_LINK
    f32 = st.host_func(lambda a: [0xDEAD_0000_3F80_0000], b"", F32)  # 1.0 with garbage above
    swap = st.host_func(lambda a: [a[1], a[0]], V128, V128)
    j = Inst(
        st,
        """(module (import "h" "f" (func $f (result f32)))
      (import "h" "v" (func $v (param v128) (result v128)))
      (func (export "f") (result i32) (i32.reinterpret_f32 (call $f)))
      (func (export "v") (param v128) (result v128) (call $v (local.get 0))))""",
        [f32, swap],
    )
    assert j("f") == [0x3F80_0000] and j("v", 1, 2, n=2) == [2, 1]
    ident = st.host_func(lambda a: [a[0]], ER, ER)  # the direct call checks its arguments too
    assert st.call(ident, [good], 1) == [good]
    with pytest.raises(shim.CError) as e:
        st.call(ident, [7 << 2 | 2], 1)
    assert e.value.code == shim.E_TYPE


def test_table_grow_checks_its_initial_value(st: shim.Store) -> None:
    i = Inst(st, '(module (table (export "e") 0 externref) (table (export "f") 0 funcref))')
    assert st.table_grow(i.x("e"), 1, st.extern_word(9)) == 0
    for t, init in (("e", 1000 << 2 | 2), ("f", 8)):
        with pytest.raises(shim.CError) as e:
            st.table_grow(i.x(t), 1, init)
        assert e.value.code == shim.E_TYPE


def test_a_start_function_that_is_a_host_import(st: shim.Store) -> None:
    calls: list[int] = []
    s = st.host_func(lambda a: calls.append(1) or [], b"", b"")
    Inst(st, '(module (import "h" "s" (func $s)) (start $s))', [s])
    assert calls == [1]
    boom = ValueError("start")
    bad = st.host_func(lambda a: (_ for _ in ()).throw(boom), b"", b"")
    with pytest.raises(ValueError) as e:
        Inst(st, '(module (import "h" "s" (func $s)) (start $s))', [bad])
    assert e.value is boom and st.pending is None


# ---------------------------------------------------------------- GC (step 5b; C8)
OBJ = 64 << 20


@pytest.fixture
def gc_store(monkeypatch: pytest.MonkeyPatch) -> Any:
    """`make(*switches, check="1")`: a store of a new engine with the GC switches ("stress",
    "poison") and the walk check (on unless `check` is "0"), read at engine creation (C9)."""
    need(shim.LIB, "build/native's loader library (S0017)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only (S0017 steps 2, 6a)")
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")
    made: list[tuple[shim.Engine, shim.Store]] = []

    def make(*on: str, check: str = "1") -> shim.Store:
        monkeypatch.setenv("WABOROS_JIT_WALK_CHECK", check)
        for k in ("stress", "poison"):
            monkeypatch.setenv(f"WABOROS_JIT_GC_{k.upper()}", "1" if k in on else "0")
        e = shim.Engine(shim.HOST)
        made.append((e, shim.Store(e)))
        return made[-1][1]

    yield make
    for e, s in made:
        s.close()
        e.close()


def _w(st: shim.Store) -> Inst:
    """test_gc_collect.py's module W; its `poke` interrupts the store."""
    return Inst(st, GC_W, [st.host_func(lambda a: st.interrupt() or [], b"", b"")])


def test_growth_doubles_never_shrinks_and_flips(gc_store: Any) -> None:
    st = gc_store()
    i, seen = _w(st), list[tuple[int, int]]()
    for n in (1000, 60000, 120000):
        i("chain", n, n=0)
        seen.append((st.debug().lo, st.debug().cap))
    for _ in range(30):  # 24 MB of garbage in pieces: (lo, cap) sampled after each call (C8)
        i("churn", 1000, n=0)
        seen.append((st.debug().lo, st.debug().cap))
    assert i("sum") == [sum(n * (n + 1) // 2 for n in (1000, 60000, 120000)) & M32]
    caps = [c for _, c in seen]
    assert st.debug().collections and caps == sorted(caps) and caps[-1] >= 4 << 20
    assert {lo == OBJ for lo, _ in seen} == {True, False}


def test_a_collector_trap_loses_the_store(gc_store: Any) -> None:
    st = gc_store("stress")
    i = _w(st)
    i("chain", 3, n=0)
    k = i("keep")[0]
    ctypes.c_uint32.from_address(st.debug().heap + st.rooted(k)).value = 0x1234  # no record there
    with pytest.raises(shim.CError) as e:
        i("churn", 1, n=0)
    assert e.value.code == shim.E_HOST and "the collector trapped" in e.value.msg
    assert _code(lambda: i("sum")) == shim.E_LOST and st.debug().lost


def test_an_interrupt_does_not_cut_a_collection(gc_store: Any) -> None:
    st = gc_store("stress")
    i = _w(st)
    i("chain", 2, n=0)
    n = st.debug().collections
    assert _code(lambda: i("intr", n=0)) == shim.E_INTERRUPT
    assert st.debug().collections == n + 1 and not st.debug().lost and i("sum") == [3]


def test_host_values_are_freed_and_reused_lowest_first(gc_store: Any) -> None:
    st = gc_store("stress")
    i = _w(st)
    words = set[int]()
    for key in range(1, 3001):
        w = st.extern_word(key)
        words.add(w)
        i("ext", w, n=0)
    assert max(words) >> 2 <= 3  # freed by the collections and reused
    fillers = [st.extern_word(key) for key in range(10001, 10001 + 16384)]  # held by nothing
    big = st.extern_word(99999)
    assert big >> 2 > 16384
    i("ext", big, n=0)  # big is a root above the report's handles: overflow, nothing freed
    assert all(st.extern_host(w) for w in fillers)
    i("ext", 0, n=0)  # big is garbage now: everything but the live values is freed
    assert st.extern_host(big) is None and not any(st.extern_host(w) for w in fillers)
    assert st.extern_word(55555) == 1 << 2 | 2  # the lowest number first


def test_handles_keep_their_identity(gc_store: Any) -> None:
    st = gc_store("stress", "poison")
    i = _w(st)
    i("chain", 1, n=0)
    r = i("keep")[0]
    words = set[int]()
    for _ in range(6):  # each call collects: the object moves, the halves alternate
        assert i("ident", r) == [r]
        words.add(st.rooted(r))
    assert len(words) == 2 and i("ident", 0) == [0]


def _live_after_release(gc_store: Any, hold: bool) -> tuple[int, Inst, shim.Store, int]:
    st = gc_store("stress", "poison")
    i = _w(st)
    r = i("mk")[0]
    assert i("ident", r) == [r]
    if not hold:
        st.release(r)
    i("churn", 1, n=0)  # collects (stress)
    return st.debug().cursor - st.debug().lo, i, st, r


def test_released_handles_are_reclaimed(gc_store: Any) -> None:
    held, _, st0, r0 = _live_after_release(gc_store, True)
    assert st0.rooted(r0)
    live, i, st, r = _live_after_release(gc_store, False)
    assert (
        live < held and st.rooted(r) == 0
    )  # the same allocations: only the dropped object is gone
    assert i("mk")[0] == r  # the slot is reused


def test_held_handles_survive_the_release_of_others(gc_store: Any) -> None:
    st = gc_store("stress", "poison")
    i = _w(st)
    a = i("mk")[0]
    ghosts = [i("mk")[0] for _ in range(20)]
    for g in ghosts:
        st.release(g)
    for _ in range(3):
        assert i("ident", a) == [a]  # collections move it; identity stays
    assert st.rooted(a) and _code(lambda: i("ident", ghosts[0])) == shim.E_TYPE  # a stale handle
    j = _w(gc_store())
    assert _code(lambda: j("ident", a)) == shim.E_TYPE  # another store's handle


def test_tables_are_roots_in_batches_and_funcref_tables_are_not(gc_store: Any) -> None:
    st = gc_store("stress", "poison")
    t = Inst(st, GC_TABLES)
    t("setup", n=0)
    d0 = st.debug()
    assert t("check") == [8000 * 7999 // 2 + 1 + 77]  # one collection, 8 000 table roots
    d1 = st.debug()
    assert d1.collections == d0.collections + 1 and d1.roots_calls - d0.roots_calls == 2
    sent = d1.roots_words - d0.roots_words
    assert sent - d1.roots_last == 7680  # the first batch full: sent[0] == NROOTS
    assert 8000 < sent < 2 * 7680 and d1.committed == d0.committed


def test_lost_store_does_not_resume_wasm(gc_store: Any) -> None:
    st = gc_store("stress")
    i = _w(st)
    i("chain", 3, n=0)
    k = i("keep")[0]
    caught: list[object] = []

    def cb(_: Sequence[int]) -> list[int]:
        ctypes.c_uint32.from_address(st.debug().heap + st.rooted(k)).value = 0x1234
        caught.append(_code(lambda: i("churn", 1, n=0)))  # a host that tolerates errors
        return []

    h = Inst(st, GC_HOSTCATCH, [st.host_func(cb, b"", b"")])
    tab = Inst(st, '(module (table (export "t") 1 externref))')
    with pytest.raises(shim.CError) as e:
        h("run")  # the host returned normally: the dispatcher fails the call (step 7)
    assert e.value.code == shim.E_HOST and "GC heap lost" in e.value.msg and caught == [shim.E_HOST]
    with pytest.raises(RuntimeError, match="status 14"):  # WABOROS_E_LOST
        st.global_get(shim.Extern(shim.EXTERN_GLOBAL, 0, i.h))  # W's $keep
    with pytest.raises(shim.CError) as e:
        Inst(st, GC_HOSTCATCH, [st.host_func(cb, b"", b"")])
    assert e.value.code == shim.E_LOST
    with pytest.raises(shim.CError) as e:  # nor a host-side table operation
        st.table_grow(shim.Extern(shim.EXTERN_TABLE, 0, tab.h), 1)
    assert e.value.code == shim.E_LOST


@pytest.mark.parametrize(("name", "want"), [("default", 101), ("bytes", 104), ("service", 108)])
def test_nested_entry_from_a_service(gc_store: Any, name: str, want: int) -> None:
    """C8: a C service cannot be patched to enter wasm; under stress the collector is the nested
    entry, its frame right above the service's slots (B1)."""
    st = gc_store("stress", "poison")
    i = Inst(st, NESTED_W)
    i(name)  # the heap's first allocation does not collect (LESSONS 149)
    n = st.debug().collections
    assert i(name) == [want] and st.debug().collections > n


def test_an_imported_global_is_a_root(gc_store: Any) -> None:
    """C8: no instance leaves a C store, so the exporter is not taken out: the imported word is its
    owner's, one address, visited once."""
    st = gc_store("stress", "poison")
    e = Inst(st, EXPORTER)
    i = Inst(st, IMPORTER, [st.export(e.h, "g"), st.export(e.h, "t")])  # type: ignore[list-item]
    e("set", 41, n=0)
    n = st.debug().collections
    for _ in range(3):
        i("alloc", n=0)
    assert st.debug().collections >= n + 3 and i("get") == [41]


def test_a_table_imported_by_two_instances_is_visited_once(gc_store: Any) -> None:
    st = gc_store("stress")
    e = Inst(st, EXPORTER)
    i = Inst(st, IMPORTER, [st.export(e.h, "g"), st.export(e.h, "t")])  # type: ignore[list-item]
    e("fill", n=0)
    d0 = st.debug()
    assert (
        i("sum") == [N_ROOTS * (N_ROOTS - 1) // 2] and st.debug().collections == d0.collections + 1
    )
    assert (
        N_ROOTS <= st.debug().roots_words - d0.roots_words <= N_ROOTS + 8
    )  # the table's words once


def test_a_failed_instantiation_leaves_its_globals_roots(gc_store: Any) -> None:
    st = gc_store("stress", "poison")
    t = Inst(st, TABLE)
    with pytest.raises(shim.CError) as e:
        Inst(st, HOLDER, [st.export(t.h, "t")])  # type: ignore[list-item]
    assert e.value.code == shim.E_TRAP
    n = st.debug().collections
    assert t("go") == [77] and st.debug().collections > n


def _word(a: int) -> int:
    return ctypes.c_uint64.from_address(a).value


def test_exit_record_names_the_caller_and_survives_nested_entries(gc_store: Any) -> None:
    """A9: seen from inside a host function the exit record names the calling frame exactly as the
    walk needs it; the site numbers step to the entry, whose saved block holds the enclosing
    record and its frame; every entry puts back the record of its host call, also when it traps or
    throws."""
    st = gc_store()
    seen: list[int] = []
    recs: list[tuple[int, ...]] = [(0, 0, 0)]
    box: list[Inst] = []

    def host(args: Sequence[int]) -> list[int]:
        n, d, i = args[0], st.debug(box[0].h), box[0]
        sites = sorted(gc.decode(i.c.stackmaps).items())
        ce = sites.pop()  # the module's C entry's call into a body (S0015)
        (call_ret, call), (thunk_ret, thunk) = sites[0], sites[-1]
        rec = tuple(_word(d.exit_record + 8 * k) for k in range(3))
        sp, pc, frame = rec
        base_ = d.vstack + 16 * (3 - n)  # run's frame (above the outer call's slots)
        assert pc == d.code + thunk_ret and frame == base_ + 8 * thunk[0] + 8 * call[0]

        def ret(sp: int, site: Any) -> tuple[int, int]:
            pc, sp = _word(sp + site[1]), sp + site[2]
            if pc == d.code + ce[0]:  # over the module's C-entry frame
                pc, sp = _word(sp + ce[1][1]), sp + ce[1][2]
            return pc, sp

        pc, sp_run = ret(sp, thunk)
        assert pc == d.code + call_ret
        pc, sp_entry = ret(sp_run, call)
        assert pc == d.entry_ret
        saved = sp_entry + d.entry_saved  # the entry's block: enclosing record, its frame
        assert (
            tuple(_word(saved + 8 * k) for k in range(3)) == recs[-1] and _word(saved + 24) == base_
        )
        seen.append(sp)
        if n:
            recs.append(rec)
            assert i("run", n - 1) == [n - 1]
            assert tuple(_word(d.exit_record + 8 * k) for k in range(3)) == rec
            assert _code(lambda: i("trap", n=0)) == TrapCode.UNREACHABLE
            assert tuple(_word(d.exit_record + 8 * k) for k in range(3)) == rec
            assert _code(lambda: i("throw", n=0)) == shim.E_EXCEPTION
            assert tuple(_word(d.exit_record + 8 * k) for k in range(3)) == rec
            recs.pop()
        return [n]

    box.append(Inst(st, """(module (import "env" "h" (func $h (param i32) (result i32)))
      (tag $e)
      (func (export "run") (param i32) (result i32) (call $h (local.get 0)))
      (func (export "trap") unreachable)
      (func (export "throw") (throw $e)))""", [st.host_func(host, I32, I32)]))  # fmt: skip
    assert box[0]("run", 3) == [3]
    assert len(seen) == 4 and seen == sorted(seen, reverse=True)  # deeper: lower on the stack
    assert _word(st.debug().exit_record) == 0


@pytest.mark.parametrize("by", ["collection", "check"])
def test_t16_a_dead_slot_reads_null_and_its_live_neighbour_moved(gc_store: Any, by: str) -> None:
    """t16 (D65): after a collection the dead local is 0 and the live one in the next slot holds
    its moved struct; in check mode, without a heap, the dead slot is 0 at any host call. `go` is
    the outermost entry's function: its slots 0 and 1 are at the value stack's base."""
    st = gc_store("stress", "poison") if by == "collection" else gc_store()
    seen: list[list[int]] = []

    def h(_: Sequence[int]) -> list[int]:
        seen.append([_word(st.debug().vstack + 8 * k) for k in (0, 1)])
        return []

    if by == "check":
        i = Inst(st, T16C, [st.host_func(h, b"", b"")])
        a, b = st.extern_word(1), st.extern_word(2)
        assert i("go", a, b) == [b] and seen[0] == [0, b]
        return
    i = Inst(st, T16, [st.host_func(h, b"", b"")])
    assert i("go") == [2] and seen[0][0] == 0
    d = st.debug()  # the live slot: an object of the active space after the collection
    assert d.collections and d.lo <= seen[0][1] < d.cursor


def test_t24_t25_a_dead_local_does_not_retain(gc_store: Any) -> None:
    """t24: a 16 MiB array held only by a dead local is not copied by the next collection, and the
    heap does not grow; t25: a host value held only by a dead local is freed (D61). (Python's
    `WABOROS_JIT_NOLIVE=all` case cannot be written as a file, S0014 Q11.)"""
    st = gc_store("stress", "poison")
    i = Inst(st, T24)
    i("go", 3, n=0)
    cap = st.debug().cap
    i("go", 3, n=0)
    d = st.debug()
    assert d.cursor - d.lo < 1 << 24 and d.cap == cap
    o, j = st.extern_word(77), Inst(st, T25)
    n = st.debug().collections
    assert j("go", o) == [0] and st.debug().collections == n + 1 and st.extern_host(o) is None


HOSTS_T = """(module (type $p (struct (field i32))) (table $t 3000 externref)
  (func (export "set") (param i32 externref) (table.set $t (local.get 0) (local.get 1)))
  (func (export "clr") (param i32) (table.set $t (local.get 0) (ref.null extern)))
  (func (export "alloc") (drop (struct.new $p (i32.const 0)))))"""


def test_host_values_freed_out_of_order_keep_their_words(gc_store: Any) -> None:
    """The pointer -> number map through a collection that frees a third of 3 000 host values
    (backward-shift deletion), and the freed numbers reused lowest first. Random keys: pointers in
    an arithmetic progression never collide, so they would test no cluster."""
    st = gc_store("stress")
    i = Inst(st, HOSTS_T)
    i("alloc", n=0)  # the heap's first allocation does not collect (LESSONS 149)
    rnd = random.Random(7)
    keys = rnd.sample(range(1, 1 << 40), 3000)
    words = [st.extern_word(k) for k in keys]
    for n, w in enumerate(words):
        i("set", n, w, n=0)
    gone = set(rnd.sample(range(3000), 1000))
    for n in gone:
        i("clr", n, n=0)
    i("alloc", n=0)  # one collection: the cleared values are freed
    for n, (k, w) in enumerate(zip(keys, words, strict=True)):
        assert (st.extern_host(w) is None) == (n in gone)
        if n not in gone:
            assert st.extern_word(k) == w  # found through the map after the deletions
    low = sorted(words[n] for n in gone)[:3]
    assert [st.extern_word(k) for k in (1 << 41, 1 << 42, 1 << 43)] == low


@pytest.mark.parametrize("check", ["0", "1"])
@pytest.mark.parametrize("via", ["viaB", "viaTail", "viaHost"])
def test_a_frame_of_another_instance_and_a_host_thunk_frame(
    gc_store: Any, via: str, check: str
) -> None:
    """The caller's local is the only reference; the collection happens in another instance, called
    directly (a function record), after a tail call into it (a restore frame between, LESSONS 116)
    or through a host function (a thunk frame between); with the walk check on and off."""
    st = gc_store("stress", "poison", check=check)  # read when the engine is made (C9)
    b = Inst(st, CALLEE)
    t = Inst(st, TAILER, [st.export(b.h, "alloc")])  # type: ignore[list-item]
    cb = st.host_func(lambda a: b("alloc", n=0) or [], b"", b"")
    a = Inst(st, CALLER, [st.export(b.h, "alloc"), st.export(t.h, "tail"), cb])  # type: ignore[list-item]
    n = st.debug().collections
    assert a(via) == [{"viaB": 5, "viaTail": 7, "viaHost": 6}[via]]
    assert st.debug().collections >= n + 2


FAILS = "(type $a (array i8)) (type $p (struct (field i32)))"
FAILED_INITS = {  # the trap (ALLOCATION_TOO_LARGE) in a global's or a table's initial value
    "global": f"""(module {FAILS} (global $k (ref null $p) (struct.new $p (i32.const 3)))
      (global $g (ref null $a) (array.new_default $a (i32.const -1)))
      (global $h (ref null $a) (ref.null $a)) (table $t 1 anyref))""",
    "table": f"""(module {FAILS} (global $k (ref null $p) (struct.new $p (i32.const 3)))
      (table $u 1 anyref) (table $t 1 anyref (array.new_default $a (i32.const -1)))
      (table $v 1 anyref) (global $h (ref null $a) (ref.null $a)))""",
}


@pytest.mark.parametrize("where", sorted(FAILED_INITS))
def test_a_failed_initial_value_leaves_a_usable_store(gc_store: Any, where: str) -> None:
    """B6 with a failure inside a global's or a table's initial value: the instance stays in the
    store with its later globals and tables unmade, and the collections that follow take only what
    exists (the reviewer's crash of step 5b); the store stays usable."""
    st = gc_store("stress", "poison")
    i = _w(st)
    i("chain", 3, n=0)
    with pytest.raises(shim.CError) as e:
        Inst(st, FAILED_INITS[where])
    assert e.value.code == shim.E_TRAP and e.value.trap == TrapCode.ALLOCATION_TOO_LARGE
    n = st.debug().collections
    i("churn", 5, n=0)
    assert st.debug().collections > n and i("sum") == [6] and not st.debug().lost
