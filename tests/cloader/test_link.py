# pyright: basic
"""S0017 step 3a: linking and the libcalls through the C loader, each scenario run on the C loader
(`cloader-jit-<arch>`) and on the Python loader (`jit-<arch>`, the oracle) with the same results:
a declared maximum of 2**64 - 1 is a maximum (not "none") when a table64 import is checked; an
i64 memory that grows past its reservation moves with its data, and an importer sees the new base
and size; a table grown through either of two instances is one table."""

from typing import Any

import pytest

from tests.cloader import shim
from tests.jit import native, native_jit, need
from tests.spec.engine import LinkError
from tests.watcache import wat2wasm

EXPORTER64 = '(module (table (export "t") i64 0 funcref))'
IMPORTER64 = '(module (import "M" "t" (table i64 0 0xffffffffffffffff funcref)))'
MEM_A = """(module (memory (export "m") i64 1)
  (func (export "grow") (param i64) (result i64) (memory.grow (local.get 0)))
  (func (export "st") (param i64 i32) (i32.store (local.get 0) (local.get 1)))
  (func (export "ld") (param i64) (result i32) (i32.load (local.get 0))))"""
MEM_B = """(module (import "M" "m" (memory i64 1))
  (func (export "size") (result i64) memory.size)
  (func (export "ld") (param i64) (result i32) (i32.load (local.get 0)))
  (func (export "st") (param i64 i32) (i32.store (local.get 0) (local.get 1))))"""
TAB_A = """(module (table (export "t") 1 funcref)
  (func $f (result i32) i32.const 7) (elem declare func $f)
  (func (export "grow") (param i32) (result i32) (table.grow 0 (ref.func $f) (local.get 0)))
  (func (export "call") (param i32) (result i32) (call_indirect (result i32) (local.get 0))))"""
TAB_B = """(module (import "A" "t" (table 1 funcref))
  (func (export "size") (result i32) table.size 0)
  (func (export "grow") (param i32) (result i32) (table.grow 0 (ref.null func) (local.get 0)))
  (func (export "call") (param i32) (result i32) (call_indirect (result i32) (local.get 0))))"""
HIGH = 70_000 << 16  # past an i64 memory's first 4 GiB reservation: the grow moves it


@pytest.fixture(params=["c", "python"])
def engine(request: pytest.FixtureRequest, monkeypatch: pytest.MonkeyPatch) -> Any:
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")
    if request.param == "python":
        from tests.spec.target_engine import TargetEngine

        native(native_jit())  # skips where this machine has no JIT (armv7l, i686, ...)
        return TargetEngine(
            native_jit()
        )  # the oracle runs on any JIT row; the C loader on x86-64, aarch64
    need(shim.LIB, "build/native's loader library (S0017)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only (S0017 steps 2, 6a)")
    from tests.cloader.engine import CloaderEngine

    return CloaderEngine(shim.HOST)


def _inst(e: Any, wat: str, imports: dict[str, Any] | None = None) -> Any:
    return e.instantiate(e.load(wat2wasm(wat)), imports or {})


def test_a_declared_maximum_of_2_64_minus_1_is_a_maximum(engine: Any) -> None:
    exp = _inst(engine, EXPORTER64)  # no maximum: it cannot satisfy one
    with pytest.raises(LinkError):
        _inst(engine, IMPORTER64, {"M": exp})
    full = _inst(engine, EXPORTER64.replace("i64 0", "i64 0 0xffffffffffffffff"))
    _inst(engine, IMPORTER64, {"M": full})


def test_an_i64_memory_moves_with_its_data_and_its_importer_follows(engine: Any) -> None:
    a = _inst(engine, MEM_A)
    b = _inst(engine, MEM_B, {"M": a})
    engine.call(a, "st", [100, 12345])
    assert engine.call(a, "grow", [70_000 - 1]) == [1]  # past the reservation: a move
    assert engine.call(b, "size", []) == [70_000] and engine.call(b, "ld", [100]) == [12345]
    engine.call(b, "st", [HIGH - 4, 9])
    assert engine.call(a, "ld", [HIGH - 4]) == [9]
    assert engine.call(a, "grow", [1]) == [70_000]  # within the growth reserve
    assert engine.call(b, "ld", [HIGH - 4]) == [9] and engine.call(b, "ld", [100]) == [12345]
    assert engine.call(b, "size", []) == [70_001]


def test_a_table_grown_through_either_instance_is_one_table(engine: Any) -> None:
    a = _inst(engine, TAB_A)
    b = _inst(engine, TAB_B, {"A": a})
    assert engine.call(b, "grow", [100]) == [1] and engine.call(a, "grow", [1000]) == [101]
    assert engine.call(b, "size", []) == [1101] and engine.call(b, "call", [1050]) == [7]
