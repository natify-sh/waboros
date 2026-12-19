# pyright: reportUnknownVariableType=false, reportUnknownArgumentType=false, reportUnknownMemberType=false, reportPrivateUsage=false
"""S0017 acceptance item 4 in full (step 1 on explicit files, step 4b on all): the C reader and the
Python loader agree on every corpus file (`cases.py`): accept or refuse, the S0014 step (and, at
step 6, the section; at step 5, the field), and for an accepted file the inventory dump, apart from
the designed exceptions to Decision 6. Each file gets a class from Python's verdict, and the test
fails on any file outside its class:

* `agree`: the same verdict and step (and section at step 6, and the field at step 5: the text
  between `.waboros.header: ` and ` is ` in both messages, B6); both dumps equal for an accepted
  file;
* `E1`, `E2`: a thin file that Python refuses at step 5 on the `compiler` field, or at step 6 on a
  convention that is not the running one, and C accepts (dumps compared with `read(file)`, and with
  the source's, minus the other conventions' `trampolines` lines);
* `E1-fat`, `E2-fat`: the same with `.waboros.wasm` (C accepts it as thin, with and without a
  compiler);
* `fat`: both refuse at the same step; Python regenerates, C with the test compiler compiles it to
  the same dump, C without one says `NEEDS_COMPILER` with that step. (The engine's test compiler is
  the host's: a case loaded with the other architecture's target is compared with the host's
  compile.)

Every file runs in a fresh engine that already holds the unmutated file of its compiler string, once
with the test compiler and once without. Every family runs in both bounds modes (`mode`); guard
files are skipped only where the C loader has no fault handler (`shim.guard_handler()`: Linux glibc
x86-64 has one since step 4a; aarch64 from step 6; Windows x64 and ARM64 from step 8b), so
there the guard mode is skipped and the committed guard files are not compared. Seeds for the
fuzzer go to `WABOROS_CLOADER_SEEDS` (default `build/cloader-seeds`): the first 3 files of each
(family, class, step, section), and every whole-file case."""

import hashlib
import os
import re
from collections import Counter
from collections.abc import Iterable
from pathlib import Path
from typing import Any

import pytest

from tests.artifact.test_refuse import JIT
from tests.cloader import cases
from tests.cloader.dump import RUNNING, dump
from tests.cloader.shim import (
    LIB,
    NEEDS_COMPILER,
    NOT_OURS,
    OK,
    REFUSED,
    Engine,
    Result,
    compile_thin,
    guard_handler,
    guard_row,
)
from tests.jit import need
from tests.sljit import MACHINE
from waboros.targets.jit.common import artifact as A

FLIPS = int(os.environ.get("WABOROS_CLOADER_FLIPS", "3000"))
SEEDS = Path(os.environ.get("WABOROS_CLOADER_SEEDS", cases.ROOT / "build" / "cloader-seeds"))


@pytest.fixture(autouse=True, params=["explicit", "guard"])
def mode(request: pytest.FixtureRequest, monkeypatch: pytest.MonkeyPatch) -> str:
    need(
        LIB,
        "build/native/libwaboros_loader_shared.so "
        "(cmake -S native -B build/native && cmake --build build/native)",
    )
    if request.param == "guard":
        if guard_row():
            need(guard_handler(), "the C loader's guard handler (WABOROS_GUARD, S0017 step 4a)")
        elif not guard_handler():
            pytest.skip('the C loader has no fault handler on this host (S0017 "Rows")')
    monkeypatch.setenv("WABOROS_JIT_BOUNDS", request.param)
    return request.param


def field(msg: str) -> str:
    """The field a step-5 refusal names (`artifact._no`'s form, which C's messages follow)."""
    return msg.removeprefix(".waboros.header: ").partition(" is ")[0]


def py_verdict(b: bytes, target: str) -> tuple[Any, ...]:
    """What `artifact.load` decides, up to the regeneration of a fat file: ("accept",), or
    ("refuse", step, section, message, wasm or None), or ("bad", why): an exit without a step is a
    defect."""
    wasm = None
    try:
        A._ident(b)
        msha, wasm = A._frozen(b) or (b"", None)
        if wasm is not None and hashlib.sha256(wasm).digest() != msha:
            raise A.ArtifactError("corrupt file", "1b", ".waboros.wasm")
        A._compatible(A._head(b)[1], target)
        A.read(b)
    except A.ArtifactError as e:
        return (
            ("bad", str(e)) if e.step is None else ("refuse", e.step, e.section or "", str(e), wasm)
        )
    except Exception as e:
        return ("bad", repr(e))
    return ("accept",)


def other_conventions(text: str) -> str:
    keep = RUNNING[MACHINE or 0]
    lines = text.splitlines(True)
    return "".join(x for x in lines if not x.startswith("trampolines ") or x.split()[1] == keep)


def judge(c: cases.Case, py: tuple[Any, ...], cc: Result, nc: Result) -> tuple[str | None, str]:
    """(class, "") or (None, why) for the file `c`, Python's verdict, and C with and without a
    compiler."""
    if py[0] == "bad":
        return None, f"Python: {py[1]}"
    if py[0] == "accept":
        want = dump(c.data)
        for r in (cc, nc):
            if r.code != OK or r.dump != want:
                return (
                    None,
                    f"C: {r.code} {r.check} {r.section} {r.msg}" if r.code else "the dumps differ",
                )
        return "agree", ""
    _, step, section, msg, wasm = py
    fat = wasm is not None and step not in ("1", "1b")
    section = section.removesuffix(" constant expression")  # Python names the cexpr reader's `what`

    def same(r: Result) -> bool:
        return (
            r.code in (NOT_OURS, REFUSED)
            and r.check == step
            and (step != "6" or r.section == section)
            and (step != "5" or field(r.msg) == field(msg))
        )

    if not fat and same(cc) and same(nc):
        return "agree", ""
    if (
        wasm is not None
        and fat
        and nc.code == NEEDS_COMPILER
        and nc.check == step
        and (step != "5" or field(nc.msg) == field(msg))
    ):
        ok = cc.code == OK and cc.dump == dump(compile_thin(wasm, JIT))
        ok = ok and (step != "6" or nc.section == section)
        return (
            ("fat", "") if ok else (None, f"fat: with the compiler {cc.code} {cc.check} {cc.msg}")
        )
    if nc.code == OK and cc.code == OK:
        try:
            if step == "5" and msg.startswith(".waboros.header: compiler is"):
                cls, want, got = "E1", dump(c.data), nc.dump
            elif step == "6" and section == ".waboros.trampolines" and c.source is not None:
                cls, want = "E2", other_conventions(dump(c.source))
                got = other_conventions(nc.dump or "")
            else:
                return None, f"C accepted: Python refused at {step} {section}: {msg}"
        except A.ArtifactError as e:  # not a single-field mutation: no file to compare with
            return None, f"Python cannot read the file that the class compares with: {e}"
        if got != want or cc.dump != nc.dump:
            return None, f"{cls}: the dumps differ"
        return cls + "-fat" * fat, ""
    return (
        None,
        f"Python refused at {step} {section}; C {nc.code} {nc.check} {nc.section} {nc.msg} / "
        f"{cc.code} {cc.check}",
    )


def guard_file(b: bytes) -> bool:
    return (
        len(b) > 140 and b[136] & 1 == 1 and b[137] <= 25
    )  # BOUNDS_GUARD, GUARD_LOG2 of at most 25


def run(files: Iterable[cases.Case], family: str) -> Counter[str]:
    """Check every file; the failures are collected and asserted at the end."""
    counts: Counter[str] = Counter()
    failed: list[str] = []
    seeds: Counter[tuple[str, ...]] = Counter()
    for c in files:
        py = py_verdict(c.data, c.target)
        nohandler = not guard_handler() and guard_file(c.data)
        if nohandler and (py[0] == "accept" or (py[0] == "refuse" and py[1] == "6")):
            counts["skipped: guard (no C handler here)"] += 1
            continue
        res = []
        for target in (JIT, None):  # with the test compiler, then without
            e = Engine(target)
            if c.source is not None:  # the engine holds the unmutated file of its compiler string
                r = e.load(c.source)
                assert (
                    r.code == OK
                    or guard_file(c.source)
                    or py_verdict(c.source, c.target)[0] == "refuse"
                ), f"{c.name}: the source is refused by C only: {r.check} {r.msg}"
            res.append(e.load(c.data))
            e.close()
        if (  # Python stops at `compiler`, before the guard check that C, without a handler, fails
            nohandler
            and py[0] == "refuse"
            and py[1] == "5"
            and field(py[3]) == "compiler"
            and res[1].check == "5"
            and field(res[1].msg) == "flags BOUNDS_GUARD"
        ):
            counts["skipped: guard (no C handler here)"] += 1
            continue
        cls, why = judge(c, py, res[0], res[1])
        counts[cls or "OUTSIDE"] += 1
        if cls is None:
            failed.append(f"{c.name}: {why}")
        key = (
            family,
            cls or "",
            py[0] if py[0] == "accept" else py[1],
            py[2] if py[0] == "refuse" else "",
        )
        if family.startswith("whole files") or seeds[key] < 3:
            seeds[key] += 1
            SEEDS.mkdir(parents=True, exist_ok=True)
            (
                SEEDS / (re.sub(r"[^A-Za-z0-9_.-]+", "_", f"{family}-{c.name}")[:100] + ".wbo")
            ).write_bytes(c.data)
    print(f"\n{family}: {sum(counts.values())} files {dict(counts)}")
    assert not failed, f"{len(failed)} files outside their class:\n" + "\n".join(failed[:20])
    return counts


def test_whole_file_cases(mode: str) -> None:
    run(cases.whole_file(mode), f"whole files ({mode})")


def test_accepted_modules(mode: str) -> None:
    need(cases.fetch.CACHE_DIR.is_dir(), "the spec cache (tests/spec/fetch.py)")
    counts = run(cases.modules(mode), f"modules ({mode})")
    assert counts["agree"] > 1000


def test_committed_files(mode: str) -> None:
    if mode == "guard":
        pytest.skip("the committed set holds both modes: run once, in the explicit parameter")
    run(cases.committed(), "committed")


def test_every_truncation(mode: str) -> None:
    run(cases.truncations(mode), f"truncations ({mode})")


@pytest.mark.parametrize("what", list(cases.FLIPS))
def test_byte_flips(what: str, mode: str) -> None:
    run(cases.flips(what, FLIPS, mode=mode), f"flips {what} ({mode})")
