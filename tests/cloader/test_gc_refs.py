# pyright: basic
"""S0017 step 5a: GC values at the C API through the shim (C2, C7): one handle per object, its kind,
a handle passed back checked against the parameter's type, release and the lowest slot reused, an
exception's payload with a handle, a host import's externref holding a struct, and a heap module
refused without a compiler or a collector (the store usable after). Explicit bounds, the host's
target (`shim.HOST`)."""

import random
from typing import Any

import pytest

from tests.cloader import shim
from tests.cloader.test_runtime import Inst
from tests.jit import need
from tests.watcache import wat2wasm
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets import base
from waboros.targets.jit.common import artifact as A

W = """(module (type $p (struct (field i32))) (type $q (struct (field i64)))
  (tag $t (param i32 anyref))
  (import "env" "see" (func $see (param externref)))
  (func (export "mk") (param i32) (result anyref) (struct.new $p (local.get 0)))
  (func (export "get") (param (ref $p)) (result i32) (struct.get $p 0 (local.get 0)))
  (func (export "id") (param anyref) (result anyref) (local.get 0))
  (func (export "arr") (result anyref) (array.new_default $a (i32.const 3)))
  (type $a (array i8))
  (func (export "mka") (param i32) (result anyref) (array.new_default $a (local.get 0)))
  (func (export "len") (param (ref $a)) (result i32) (array.len (local.get 0)))
  (func (export "throw") (throw $t (i32.const 7) (struct.new $p (i32.const 9))))
  (func (export "show") (call $see (extern.convert_any (struct.new $p (i32.const 5))))))"""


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


def test_handles_kinds_identity_release(st: shim.Store) -> None:
    seen: list[int] = []
    i = Inst(st, W, [st.host_func(lambda a: seen.append(a[0]) or [], b"\x6f", b"")])
    h = i("mk", 41)[0]
    assert h and not h & 3 and st.ref_kind(h) == "struct" and st.rooted(h) % 8 == 0
    assert i("id", h) == [h] and i("get", h) == [41]  # one handle per object; back in, checked
    a = i("arr")[0]
    assert st.ref_kind(a) == "array" and a != h
    with pytest.raises(shim.CError) as e:
        i("get", a)  # an array for (ref $p)
    assert e.value.code == shim.E_TYPE
    st.release(h)
    assert st.ref_kind(h) is None and st.rooted(h) == 0
    with pytest.raises(shim.CError):
        i("get", h)  # a released handle
    assert i("mk", 1)[0] == h  # the lowest free slot again
    assert i("id", 7 << 1 | 1) == [7 << 1 | 1]  # an i31 of the any hierarchy stays its word
    i("show")
    assert len(seen) == 1 and st.ref_kind(seen[0]) == "struct"  # a host import's externref (C7)


def test_many_handles_released_out_of_order(st: shim.Store) -> None:
    """The word -> handle map through growth and deletions (backward shift), and the free slots
    reused lowest first (the min-heap), with each live handle still its own object's. Arrays of
    random lengths: words in an arithmetic progression never collide, so they test no cluster."""
    i = Inst(st, W, [st.host_func(lambda a: [], b"\x6f", b"")])
    rnd = random.Random(5)
    lens = [rnd.randrange(1, 200) for _ in range(3000)]
    hs = [i("mka", n)[0] for n in lens]
    assert len(set(hs)) == 3000
    gone = sorted(hs[k] for k in rnd.sample(range(3000), 1000))
    for h in reversed(gone):
        st.release(h)
    for n, h in zip(lens, hs, strict=True):
        if h not in gone:
            assert i("id", h) == [h] and i("len", h) == [n]
    assert [i("mk", 0)[0] for _ in range(3)] == gone[:3]  # lowest first


def test_exception_payload(st: shim.Store) -> None:
    i = Inst(st, W, [st.host_func(lambda a: [], b"\x6f", b"")])
    with pytest.raises(shim.CError) as e:
        i("throw")
    assert e.value.code == shim.E_EXCEPTION and e.value.tag and e.value.npayload == 2
    v, r = st.payload(2)
    assert v == 7 and st.ref_kind(r) == "struct" and i("get", r) == [9]
    i("mk", 0)  # the next call drops the kept values (C2)
    with pytest.raises(RuntimeError):
        st.payload(2)


def test_a_heap_module_needs_a_collector_without_a_compiler(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    need(shim.LIB, "build/native's loader library (S0017)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only (S0017 steps 2, 6a)")
    # explicit files: the default may be guard where the C loader has no handler (Windows, 8a)
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")
    eng, store = shim.Engine(None), None
    try:
        store = shim.Store(eng)

        def thin(wat: str) -> int:
            w = wat2wasm(wat)
            m = parse(w)
            validate(m)
            c = base.TARGETS[shim.HOST]().compile(m)
            return eng.load_module(A.write(c, target=shim.HOST, wasm=w))

        heap = thin("(module (type $p (struct)) (global anyref (struct.new $p)))")
        with pytest.raises(shim.CError) as e:
            store.instantiate(heap)
        assert e.value.code == shim.E_NO_COLLECTOR and "supply its AOT file" in e.value.msg
        ok = store.instantiate(thin('(module (func (export "f") (result i32) (i32.const 3)))'))
        f = store.export(ok, "f")
        assert f is not None and store.call(f, [], 1) == [3]
    finally:
        if store is not None:
            store.close()
        eng.close()
