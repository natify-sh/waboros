# pyright: basic
"""S0017 step 3b, "Runtime tests": the non-GC scenarios of tests/jit through the C loader, with the
Python tests' expectations. The `test_abi.py` ones were hand-assembled there; here they are WAT
modules with host imports (C host functions through `dispatch`, D75). Moved by A9: the exit-record
test to step 5, D71's distinctness to step 6. The native-stack cap on a small thread and the
interrupt from another thread are in `test_store.py`. Explicit bounds; x86-64 only until step 6."""

import threading
from collections.abc import Callable, Sequence
from typing import Any

import pytest

from tests.cloader import shim
from tests.jit import need
from tests.watcache import wat2wasm
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets.base import Trap, TrapCode
from waboros.targets.jit.common import artifact as A
from waboros.targets.jit.x86_64 import JitX86_64Target

M32, M64 = (1 << 32) - 1, (1 << 64) - 1
I32, I64 = b"\x7f", b"\x7e"


@pytest.fixture
def st(monkeypatch: pytest.MonkeyPatch) -> Any:
    need(shim.LIB, "build/native's loader library (S0017)")
    if shim.MACHINE != 62:
        pytest.skip("the C loader runs code on x86-64 only (S0017 step 2)")
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")
    eng = shim.Engine("jit-x86_64")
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
        c: Any = JitX86_64Target().compile(m)
        self.st, self.mod = st, m
        self.h = st.instantiate(
            st.engine.load_module(A.write(c, target="jit-x86_64", wasm=w)), list(imports)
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
