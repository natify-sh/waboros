# pyright: basic
"""S0017 item 6, the three GC builds (step 5c): path 2 at run time (`waboros_engine_set_collector`,
C4: a file of another `module_sha256` refused), a build without GC (`build/native-nogc`,
`-DWABOROS_WITH_GC=OFF`: a heap file refused at load with `WABOROS_E_NO_GC_BUILD`, C5, even fat; a
`throw_ref`-only module runs; the API answers "none", C6), and a collector embedded at build time
(`build/native-cwbo`, `-DWABOROS_COLLECTOR_WBO`), each in a child (one library per process). The
rest of item 6: `test_gc_refs.py` (no compiler, no collector), `test_collector_bytes.py`."""

import os
import subprocess
import sys
from pathlib import Path

import pytest

from tests.cloader import shim
from tests.cloader.collector import collector_file
from tests.cloader.test_runtime import Inst
from tests.jit import need
from waboros.targets import base

ROOT = Path(__file__).resolve().parents[2]
DATA = ROOT / "tests/artifact/data"
OTHER = {"x86_64": "aarch64", "aarch64": "x86_64"}.get(shim.ARCH or "", "aarch64")
SMALL = sorted(DATA.glob(f"v1-d75-small-{shim.ARCH or 'x86_64'}-*.wbo"))  # the host's
SMALL_OTHER = sorted(DATA.glob(f"v1-d75-small-{OTHER}-*.wbo"))
CALL_SUB = "(call_indirect (type $t) (i32.const 0))"  # a subtype site: the collector's is_subtype
HEAP = """(module (type $p (struct (field i32)))
  (func (export "f") (result i32) (struct.get $p 0 (struct.new $p (i32.const 7)))))"""


@pytest.fixture(autouse=True)
def _host(monkeypatch: pytest.MonkeyPatch) -> None:
    need(shim.LIB, "build/native's loader library (S0017)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only (S0017 steps 2, 6a)")
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", "explicit")


def _child(build: str, code: str) -> None:
    """`code` in a child with the library of build/<build> (skipped when it is not built)."""
    lib = shim.built(ROOT / "build" / build, shim.NAME)
    if not lib.is_file():
        if os.environ.get("WABOROS_JIT_REQUIRE") == "1":
            pytest.fail(f"{lib} is not built")
        pytest.skip(f"{lib} is not built (cmake -S native -B build/{build} ...)")
    env = dict(os.environ, WABOROS_LOADER_LIB=str(lib.parent), PYTHONPATH=str(ROOT))
    pre = "from tests.cloader import shim\nfrom tests.cloader.test_runtime import Inst, _code\n"
    r = subprocess.run(
        [sys.executable, "-c", pre + code], env=env, capture_output=True, text=True, timeout=300
    )
    assert r.returncode == 0, r.stdout + r.stderr


def test_a_supplied_collector_is_checked_and_used(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("WABOROS_JIT_GC_STRESS", "1")  # read when the engine is made
    eng = shim.Engine(None)  # no compiler: the collector must be supplied
    try:
        with pytest.raises(shim.CError) as e:
            eng.set_collector(SMALL[0].read_bytes())
        assert e.value.code == shim.REFUSED and "module_sha256 differs" in e.value.msg
        eng.set_collector(collector_file(shim.HOST))
        st = shim.Store(eng)
        i = Inst(st, HEAP)  # a fat file: it passes, so it needs no compiler
        assert i("f") == [7] and i("f") == [7] and st.debug().collections
        st.close()
    finally:
        eng.close()


def test_a_build_without_gc() -> None:
    _child(
        "native-nogc",
        f"""
eng = shim.Engine(shim.HOST)  # with a compiler: a fat heap file is still not compiled (C5)
for f in {[str(p) for p in SMALL]!r}:
    r = eng.load(open(f, "rb").read())
    if f.endswith("-guard-thin.wbo") and not shim.guard_handler():  # no handler: step 5 first (A8);
        # a fat one is compiled in the run's (explicit) mode, then refused as the others
        assert (r.code, r.check) == (shim.REFUSED, "5") and "BOUNDS_GUARD" in r.msg, (f, r)
        continue
    assert r.code == shim.E_NO_GC_BUILD and r.msg == "built without GC" and r.check == "", (f, r)
# the other architecture's: a thin file fails step 5; a fat one is compiled (D18), then refused
for f in {[str(p) for p in SMALL_OTHER]!r}:
    r = eng.load(open(f, "rb").read())
    want = (shim.REFUSED, "5") if f.endswith("-thin.wbo") else (shim.E_NO_GC_BUILD, "")
    assert (r.code, r.check) == want, (f, r)
st = shim.Store(eng)
i = Inst(st, '''(module
  (func (export "f") (param exnref) (result i32)
    (block $h (result exnref) (try_table (catch_all_ref $h) (throw_ref (local.get 0)))
      (return (i32.const 0)))
    (drop) (i32.const 1))
  (func (export "g") (result i32) (i32.const 2)))''')
assert not i.c.layout.heap and i("g") == [2]  # a module with throw_ref only has no heap and runs
assert _code(lambda: i("f", 0)) == 10  # throw_ref of null: NULL_REFERENCE
assert st.ref_kind(4) is None and st.rooted(4) == 0  # the API answers "none" (C6)
assert _code(lambda: eng.set_collector(b"x")) == shim.E_NO_GC_BUILD
""",
    )


def test_an_embedded_collector() -> None:
    _child(
        "native-cwbo",
        f"""
import os
os.environ["WABOROS_JIT_GC_STRESS"] = "1"
eng = shim.Engine(None)  # no compiler, no file supplied: the build's collector
st = shim.Store(eng)
i = Inst(st, {HEAP!r})
assert i("f") == [7] and i("f") == [7] and st.debug().collections
""",
    )


def _like_collector(
    extra: str = "",
    imp: str = '(import "gc" "heap" (memory 1))',
    sub: str = "i64",
    begin: str = '(func (export "begin") (param i32 i32 i32 i32))',
) -> bytes:
    """A module of the collector's shape claiming its `module_sha256`: only C4's checks tell."""
    import hashlib
    import importlib.resources

    from tests.watcache import wat2wasm
    from waboros.frontend.binary import parse
    from waboros.frontend.validate import validate
    from waboros.targets.jit.common import artifact as A

    wasm = (importlib.resources.files("waboros.runtime") / "gc/collector.wasm").read_bytes()
    m = parse(
        wat2wasm(f"""(module {imp} {extra} {begin}
      (func (export "roots") (param i32)) (func (export "finish") (result i32) (i32.const 0))
      (func (export "is_subtype") (param i64 {sub}) (result i32) (i32.const 0)))""")
    )
    validate(m)
    c = base.TARGETS[shim.HOST]().compile(m)
    return A.write(c, target=shim.HOST, module_sha256=hashlib.sha256(wasm).digest())


@pytest.mark.parametrize(
    ("case", "want"),
    [
        ({"sub": "i32"}, "the export is_subtype"),  # a wrong export type
        (
            {"begin": '(global (export "begin") i32 (i32.const 0))'},
            "the export begin",
        ),  # no function
        ({"imp": ""}, "its import"),  # no import
        ({"imp": '(import "gc" "heap" (func))'}, "its import"),  # not a memory
        ({"imp": '(import "gc" "heap" (memory i64 1))'}, "its import"),  # an i64 heap
        ({"extra": '(import "a" "b" (func))'}, "its import"),  # two imports
        ({"extra": "(type $s (struct)) (global anyref (struct.new $s))"}, "GC heap"),  # B2
        ({"extra": f"(type $t (sub (func))) (table 1 funcref) (func {CALL_SUB})"}, "GC heap"),
    ],
)
def test_a_supplied_collector_of_the_wrong_shape_is_refused(case: dict, want: str) -> None:
    eng = shim.Engine(None)
    try:
        with pytest.raises(shim.CError) as e:
            eng.set_collector(_like_collector(**case))
        assert e.value.code == shim.REFUSED and want in e.value.msg
    finally:
        eng.close()


def test_the_collector_is_not_replaced_once_used() -> None:
    eng = shim.Engine(shim.HOST)  # path 1: compiled at the first need, then in use (R1)
    st = shim.Store(eng)
    try:
        Inst(st, f"(module (type $t (sub (func))) (table 1 funcref) (func {CALL_SUB}))")
        with pytest.raises(shim.CError) as e:
            eng.set_collector(collector_file(shim.HOST))
        assert e.value.code == shim.E_ARG and "in use" in e.value.msg
    finally:
        st.close()
        eng.close()


def test_a_bad_embedded_collector_fails_the_engine(tmp_path: Path) -> None:
    """A second, tiny build (`waboros_run` only) embedding another module's file: no engine."""
    import shutil

    if not shutil.which("cmake"):
        pytest.skip("no cmake")
    b, bad = tmp_path / "b", SMALL[0]
    opts = ["-DWABOROS_SLJIT=OFF", "-DWABOROS_BUILD_TESTS=OFF", "-DWABOROS_LOADER_SHARED=OFF"]
    subprocess.run(
        ["cmake", "-S", ROOT / "native", "-B", b, f"-DWABOROS_COLLECTOR_WBO={bad}", *opts],
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["cmake", "--build", b, "--target", "waboros_run"], check=True, capture_output=True
    )
    host = DATA / f"v1-d75-host-{shim.ARCH}-explicit-thin.wbo"
    run = shim.built(b, "waboros_run" + shim.EXE)
    r = subprocess.run([run, "--check", host], capture_output=True, text=True)
    assert r.returncode == 2 and "the embedded GC collector: not the GC collector" in r.stderr, (
        r.stderr
    )
