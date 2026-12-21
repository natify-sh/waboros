# pyright: basic
"""S0017 step 4b: the C loader's guard handler in a Python process beside the Python runtime's
(S0006 "Chain and claim", S0017 "The guard handler"), each scenario in a child interpreter: the
handlers stay for the process's lifetime. Both install orders, with nested calls across them (a C
module's host function traps in a Python instance, and the reverse); faulthandler enabled after
the C install breaks the chain (the shim declares the interpreter's image); `SIG_DFL` set inside a
host function fails that call and the next; faults that are not ours end the process as without
us. The C handler runs on Linux glibc x86-64 (step 4a) and, by default since A8,
aarch64 (step 6a); on Windows x64 and ARM64 (step 8b, a vectored handler; by default since
Decision 12 (8)): both install orders with nested calls, faulthandler enabled after ours (in front
of it, reporting the guard fault, which is still a trap: Decision 12 (3)), a foreign fault reaching
ctypes' own `__except`. On macOS x86-64 and arm64 (step 7b, SIGSEGV and SIGBUS; built with
WABOROS_GUARD until step 7c): the POSIX cases, with both signals where the installed handler is
checked. Elsewhere these skip."""

import os
import subprocess
import sys
from pathlib import Path

import pytest

from tests.cloader import shim
from tests.jit import native, native_jit, need

ROOT = Path(__file__).resolve().parents[2]
_SETUP = r"""
import ctypes, faulthandler, os, signal, sys
from tests.cloader.shim import CError, Engine, Store
from tests.watcache import wat2wasm
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.runtime import link
from waboros.runtime.store import StoreState
from waboros.targets import base
from waboros.targets.jit.common import artifact as A
from tests.cloader.shim import HOST as JIT
WASM = wat2wasm('(module (import "h" "cb" (func $cb (param i32))) (memory 1) '
                '(func (export "f") (param i32) (result i32) (i32.load (local.get 0))) '
                '(func (export "g") (param i32 i32) (result i32) (call $cb (local.get 1)) '
                '(i32.load (local.get 0))))')
insts = {}
HOOK = None  # run inside the C module's host function

def python(cb):
    mod = parse(WASM)
    validate(mod)
    t = base.TARGETS[JIT]()
    inst = t.instantiate(t.compile(mod), link.resolve(mod, {"h": {"cb": cb}}), StoreState())
    names = {n: i for n, k, i in mod["exports"] if k == 0}
    def call(name, *args):
        try:
            return inst.call(names[name], list(args))[0]
        except base.Trap as e:
            return e.code.name
    return call

def c_loader(cb):
    mod = parse(WASM)
    validate(mod)
    eng = Engine(JIT)
    st = Store(eng)
    h = st.host_func(lambda a: (HOOK and HOOK(), cb([a[0]]))[1], b"\x7f", b"")
    fat = A.write(base.TARGETS[JIT]().compile(mod), target=JIT, wasm=WASM)
    inst = st.instantiate(eng.load_module(fat), [h])
    keep = (eng, st)
    def call(name, *args):
        try:
            return st.call(st.export(inst, name), [a & 0xFFFFFFFF for a in args], 2)[0]
        except CError as e:
            return "trap %d" % e.trap if e.code == 10 else "error %d %s" % (e.code, e.msg)
    call.keep = keep
    return call

def cb(other):
    def f(args):
        if args[0]:
            print("inner", insts[other]("f", args[0]), flush=True)
        return []
    return f
"""
_ORDER = r"""
for name, other in (("python", "c"), ("c", "python"))[::int(sys.argv[1])]:
    insts[name] = (python if name == "python" else c_loader)(cb(other))
for name, i in insts.items():
    print(name, i("f", 65536), i("f", 8), i("g", 65533, 65535), flush=True)
from waboros.targets.jit.common import guard
if sys.platform != "win32":  # no action to read on Windows: the vectored list is not visible
    tops = set()
    for sig in guard.SIGNALS:  # SIGSEGV; and SIGBUS on macOS: the same handler on top of each
        cur = guard._Sigaction()
        guard._handler["sigaction"](sig, None, ctypes.byref(cur))
        tops.add("python" if cur.handler == guard._handler["addr"] else "other")
    print("top", *sorted(tops))
"""
WIN = sys.platform == "win32"
DARWIN = sys.platform == "darwin"
SIGNALS = ["SIGSEGV", "SIGBUS"] if DARWIN else ["SIGSEGV"]  # the handlers' (S0017 Decision 13)
# a PROT_NONE page of libc's mmap (MAP_PRIVATE | MAP_ANON on macOS), read: SIGBUS there (xnu)
_PROT_NONE = ("m = ctypes.CDLL(None).mmap\nm.restype = ctypes.c_void_p\nI = ctypes.c_int\n"
              "m.argtypes = [ctypes.c_void_p, ctypes.c_size_t, I, I, I, ctypes.c_long]\n"
              "ctypes.string_at(m(None, 1 << 16, 0, 0x1002, -1, 0))")  # fmt: skip
posix = pytest.mark.skipif(WIN, reason="signals: POSIX (Windows: the cases below)")
windows = pytest.mark.skipif(not WIN, reason="the vectored handler (S0017 step 8b)")


def _child(body: str, *argv: str, faulthandler: bool = False) -> subprocess.CompletedProcess[str]:
    env = {k: v for k, v in os.environ.items() if k not in ("PYTHONFAULTHANDLER", "PYTHONDEVMODE")}
    env["WABOROS_JIT_BOUNDS"] = "guard"
    fh = ["-X", "faulthandler"] if faulthandler else []
    cmd = [sys.executable, *fh, "-c", _SETUP + body, *argv]
    return subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True, timeout=180)


@pytest.fixture(autouse=True)
def _handlers() -> None:
    native(native_jit())  # the Python runtime's handler: the oracle on this machine's JIT
    need(shim.LIB, "build/native's loader library (S0017)")
    if shim.guard_row():  # a build without the handler fails here under WABOROS_JIT_REQUIRE=1
        need(shim.guard_handler(), "the C loader's guard handler (WABOROS_GUARD, S0017 step 4a)")
    elif not shim.guard_handler():
        pytest.skip('the C loader has no guard handler here (S0017 "Rows": WABOROS_GUARD)')


@pytest.mark.parametrize("order", [1, -1], ids=["python-first", "c-first"])
def test_two_handlers_chain_in_either_order_with_nested_calls(order: int) -> None:
    p = _child(_ORDER, str(order))
    assert p.returncode == 0, p
    lines = sorted(p.stdout.splitlines())
    want = ["inner MEMORY_OUT_OF_BOUNDS", "inner trap 2", "c trap 2 0 trap 2",
            "python MEMORY_OUT_OF_BOUNDS 0 MEMORY_OUT_OF_BOUNDS"]  # fmt: skip
    if not WIN:
        want.append("top " + ("other" if order == 1 else "python"))
    assert lines == sorted(want), p


@posix
def test_faulthandler_after_the_c_install_breaks_the_chain() -> None:
    body = ("i = c_loader(cb('c'))\nprint(i('f', 65536))\nfaulthandler.enable()\n"
            "print(i('f', 65536))\n")  # fmt: skip
    p = _child(body)
    assert p.returncode == 0, p
    first, second = p.stdout.splitlines()
    assert first == "trap 2"
    assert second.startswith("error 17 the guard-page fault handler no longer receives SIGSEGV")
    assert second.endswith("(an interpreter's handler (faulthandler or signal) above ours)"), p


@posix
@pytest.mark.parametrize("sig", SIGNALS)
def test_sig_dfl_set_in_a_host_function_fails_that_call_and_the_next(sig: str) -> None:
    body = ("i = c_loader(lambda a: [])\n"
            f"HOOK = lambda: signal.signal(signal.{sig}, signal.SIG_DFL)\n"
            "print(i('g', 65536, 0))\nHOOK = None\nprint(i('f', 65536))\n")  # fmt: skip
    p = _child(body)
    assert p.returncode == 0, p
    during, after = p.stdout.splitlines()
    assert during.startswith("error 13 the guard-page fault handler"), p
    assert after.startswith("error 17 the guard-page fault handler"), p
    assert during.endswith(f"({sig} reset to SIG_DFL/SIG_IGN)") and after.endswith(during[9:]), p


_KILL = "os.kill(os.getpid(), signal.%s)"
_FAULTS = [pytest.param("ctypes.string_at(16)", -11, id="null"),
           pytest.param(_KILL % "SIGSEGV", -11, id="kill-segv")]  # fmt: skip
if DARWIN:
    _FAULTS += [pytest.param(_PROT_NONE, -10, id="prot-none"),
                pytest.param(_KILL % "SIGBUS", -10, id="kill-bus")]  # fmt: skip


@posix
@pytest.mark.parametrize("fh", [False, True], ids=["plain", "faulthandler"])
@pytest.mark.parametrize(("fault", "status"), _FAULTS)
def test_a_foreign_fault_behaves_as_without_us(fault: str, status: int, fh: bool) -> None:
    body = f"i = c_loader(cb('c'))\nprint(i('f', 65536), flush=True)\n{fault}\n"
    p = _child(body, faulthandler=fh)
    assert p.returncode == status and p.stdout == "trap 2\n", p
    if fh:  # faulthandler, enabled before us, still reports the foreign fault
        assert ("Segmentation fault" if status == -11 else "Bus error") in p.stderr, p


@windows
def test_faulthandler_after_ours_reports_but_the_trap_stays() -> None:
    body = ("i = c_loader(cb('c'))\nprint(i('f', 65536), flush=True)\nfaulthandler.enable()\n"
            "print(i('f', 65536))\np = python(cb('python'))\nprint(p('f', 65536))\n"
            "print(i('f', 65536))\n")  # fmt: skip
    p = _child(body)
    assert p.returncode == 0, p
    assert p.stdout.splitlines() == ["trap 2", "trap 2", "MEMORY_OUT_OF_BOUNDS", "trap 2"], p
    # faulthandler sits in front of ours and reports the guard fault (LESSONS 59)
    assert "Windows fatal exception: access violation" in p.stderr, p


@windows
@pytest.mark.parametrize("fh", [False, True], ids=["plain", "faulthandler"])
def test_a_foreign_fault_reaches_ctypes_except(fh: bool) -> None:
    body = ("i = c_loader(cb('c'))\nprint(i('f', 65536), flush=True)\n"
            "try:\n    ctypes.string_at(16)\nexcept OSError as e:\n    print(e)\n"
            "print(i('f', 65536))\n")  # fmt: skip
    p = _child(body, faulthandler=fh)
    assert p.returncode == 0, p
    first, foreign, last = p.stdout.splitlines()
    assert first == last == "trap 2", p
    assert foreign.startswith("exception: access violation reading"), p
