# pyright: basic
"""S0017 item 5 on the host's architecture, through `waboros_run` (step 6b, A1-A3): the committed
`small` files' exports with the collector file, the files of `make_files.py` against the Python
loader on the same files (the small module's exports, the trap code of every export of
`traps.wat`), and `--guard` on an explicit file; on Windows x64, the traps under forced CET shadow
stacks (step 8c)."""

import os
import subprocess
import sys
from pathlib import Path

import pytest

from tests.cloader import make_files, shim
from tests.cloader.make_files import ROOT
from tests.jit import need
from waboros.runtime import link
from waboros.runtime.store import StoreState
from waboros.targets import base
from waboros.targets.jit.common import artifact as A

# beside the shim's library (WABOROS_LOADER_LIB, else build/native)
_DIR = shim.LIB.parent if shim.LIB else ROOT / "build" / "native"
RUN = shim.built(_DIR, "waboros_run" + shim.EXE)
DATA = ROOT / "tests" / "artifact" / "data"
BOUNDS = ("guard", "explicit")


@pytest.fixture(scope="module")
def files(tmp_path_factory: pytest.TempPathFactory) -> Path:
    if not RUN.is_file():
        if os.environ.get("WABOROS_JIT_REQUIRE") == "1":
            pytest.fail(f"{RUN} is not built")
        pytest.skip(f"{RUN} is not built (cmake -S native -B build/native)")
    if not shim.HOST:
        pytest.skip("the C loader runs code on x86-64 and aarch64 only")
    out = tmp_path_factory.mktemp("files")
    subprocess_env = dict(os.environ, PYTHONPATH=str(ROOT))
    subprocess_env.pop("WABOROS_JIT_BOUNDS", None)
    subprocess.run(  # a child: make_files sets the bounds mode of its process
        [sys.executable, "-m", "tests.cloader.make_files", str(out), "--target", shim.HOST],
        env=subprocess_env, cwd=ROOT, check=True, capture_output=True,
    )  # fmt: skip
    return out


def run(*args: object) -> subprocess.CompletedProcess[str]:
    return subprocess.run([RUN, *map(str, args)], capture_output=True, text=True, timeout=300)


def wbo(files: Path, name: str, bounds: str) -> Path:
    return files / f"{name}.{shim.HOST}-{bounds}.wbo"


def need_guard(bounds: str) -> None:
    if bounds != "guard" or shim.guard_handler():
        return
    if shim.guard_row():  # a build without the handler fails here under WABOROS_JIT_REQUIRE=1
        need(False, "the C loader's guard handler (WABOROS_GUARD, S0017)")
    pytest.skip("this build of the C loader has no guard handler here")


def py_small(path: Path) -> dict[str, list[int]]:
    c = A.load(path.read_bytes(), target=shim.HOST)
    inst = base.TARGETS[shim.HOST]().instantiate(c, link.resolve(c.module, {}), StoreState())
    idx = {n: i for n, k, i in c.module["exports"] if k == 0}
    calls = {"add": [40, 2], "load": [], "table": [1], "glob": [], "bump": [], "obj": []}
    return {n: inst.call(idx[n], a) for n, a in calls.items()}


@pytest.mark.parametrize("bounds", BOUNDS)
def test_small_against_the_python_loader(files: Path, bounds: str) -> None:
    need_guard(bounds)
    f, coll = wbo(files, "small", bounds), wbo(files, "collector", bounds)
    want = py_small(f)
    r = run(f, "load")  # the heap needs the collector: refused without one
    assert r.returncode == 1 and "collector" in r.stderr
    for name, args in {
        "add": [40, 2],
        "load": [],
        "table": [1],
        "glob": [],
        "bump": [],
        "obj": [],
    }.items():
        r = run(f, name, *args, "--collector", coll)
        assert r.returncode == 0, r.stderr
        assert r.stdout == f"i32 {want[name][0]}\n", name


@pytest.mark.parametrize("bounds", BOUNDS)
def test_the_committed_small_files_run(bounds: str, files: Path) -> None:
    need_guard(bounds)
    arch = shim.HOST.removeprefix("jit-")
    coll = wbo(files, "collector", bounds)
    for thin in ("", "-thin"):
        f = DATA / f"v1-d75-small-{arch}-{bounds}{thin}.wbo"
        r = run(f, "add", 40, 2, "--collector", coll)
        assert r.returncode == 0 and r.stdout == "i32 42\n", (f, r.stderr)
        r = run(f, "glob", "--collector", coll)
        assert r.returncode == 0 and r.stdout == "i32 47\n", (f, r.stderr)
        assert run(f, "glob").returncode == 1  # no collector


@pytest.mark.parametrize("bounds", BOUNDS)
def test_every_trap_has_the_python_code(files: Path, bounds: str) -> None:
    need_guard(bounds)
    f = wbo(files, "traps", bounds)
    expect = f.with_suffix(".expect").read_text().split("\n")[:-1]
    assert len(expect) == 12
    for line in expect:
        name, code = line.split()
        assert run(f, name, "--expect-trap", code).returncode == 0, line
        assert run(f, name, "--expect-trap", int(code) + 1).returncode == 1, line
        assert run(f, name).returncode == 1, line


@pytest.mark.skipif(
    sys.platform != "win32" or shim.HOST != "jit-x86_64", reason="CET shadow stacks: Windows x64"
)
@pytest.mark.parametrize("dynamic", ["system", "in-process"])
def test_guard_traps_under_forced_cet_shadow_stacks(
    files: Path, dynamic: str, tmp_path: Path
) -> None:
    """S0017 step 8c: every trap of `traps.wat` in guard mode through `waboros_run` (CETCOMPAT, and
    a native image, so the policy reaches the process that runs the code) started with user shadow
    stacks forced on in strict mode and context-IP validation on (`tests.jit.cet.forced_cet`, as
    test_guard.py's Python version). Never 0xC0000409: either every trap passes (the resume
    addresses registered as EH continuation targets), or, where the policy the loader read says
    CetDynamicApisOutOfProcOnly (the system set it in CI run 41633456821), the file is refused at
    check 5 with the Python runtime's reason. "in-process" allows the dynamic CET APIs: traps."""
    from tests.jit.cet import forced_cet

    need_guard("guard")
    f = wbo(files, "traps", "guard")
    for line in f.with_suffix(".expect").read_text().split("\n")[:-1]:
        name, code = line.split()
        log = tmp_path / f"{name}.txt"
        status, flags = forced_cet(
            [str(RUN), str(f), name, "--expect-trap", code], dynamic, ROOT, log
        )
        text = log.read_text(errors="replace")
        assert flags != -1 and flags & 5 == 5, f"policy not applied: {flags}"  # enabled, IP check
        assert status != 0xC0000409, (line, text)
        if "check=5" in text:  # refused: the loader's own reading of the policy says out of process
            read = int(text.split("shadow-stack policy ")[1].split(";")[0], 16)
            assert dynamic == "system" and read & 0x100 and "cannot register it" in text, text
            assert status == 1, (hex(status), text)
            return
        assert status == 0, (line, hex(status), text)


def test_guard_needs_a_guard_file(files: Path) -> None:
    f = wbo(files, "small", "explicit")
    r = run(f, "add", 40, 2, "--guard", "--collector", wbo(files, "collector", "explicit"))
    assert r.returncode == 2 and "BOUNDS_GUARD" in r.stderr
    assert run(f, "nothing").returncode == 2
    assert run(files / "missing.wbo", "add").returncode == 2


def test_guard_on_a_refused_file_is_a_usage_error(files: Path, tmp_path: Path) -> None:
    f = wbo(files, "small", "guard")
    cut = tmp_path / "cut.wbo"
    cut.write_bytes(f.read_bytes()[:200])
    assert run(cut, "add", 1, 2, "--guard").returncode == 2


def test_arguments_are_strict_and_checked_first(files: Path) -> None:
    f, coll = wbo(files, "small", "explicit"), wbo(files, "collector", "explicit")

    def add(*a: object, tail: tuple[object, ...] = ()) -> subprocess.CompletedProcess[str]:
        return run(f, "add", *a, "--collector", coll, *tail)

    r = add(-(2**31), 0)
    assert r.returncode == 0 and r.stdout == f"i32 {-(2**31)}\n"
    assert add(2**32 - 1, 0).returncode == 0
    for bad in (2**32, -(2**31) - 1, 2**64, "1x", " 1", "", "0x10", "1.5"):
        assert add(bad, 0).returncode == 2, bad
    assert add(1).returncode == 2 and add(1, 2, 3).returncode == 2
    for bad in (0, 19, "abc", "-1", "1x", ""):
        assert add(1, 2, tail=("--expect-trap", bad)).returncode == 2, bad
    assert add(1, 2, tail=("--expect-trap", 1)).returncode == 1  # no trap
    core = wbo(files, "core", "explicit")
    assert run(core, "setup").returncode == 2  # imports, and no --wiring


def test_make_files_names(files: Path) -> None:
    t = shim.HOST
    want = {f"{n}.{t}-{b}.wbo" for n in ("core", "traps", "small", "collector") for b in BOUNDS}
    want |= {f"traps.{t}-{b}.expect" for b in BOUNDS}
    assert {p.name for p in files.iterdir()} == want
    assert make_files.SOURCES.keys() == {"core", "traps", "small"}
