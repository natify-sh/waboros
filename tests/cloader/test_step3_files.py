"""S0017 step 3's acceptance lists (A6): `step3.txt` (`step3.py`) and `step3-xfail.txt`. Every
expected failure is step-5 work, never a crash or a timeout: its reason names S0017 step 5 (a module
that needs the GC heap), or it follows such a failure of the same module: an earlier entry of the
file names step 5 and no `module` command lies between them (a new module cannot depend on what an
earlier one failed to do). A follow-on on a command that instantiates or registers a module must
also say why the failed module caused it: an unknown import, no current module, or a missing named
module. The commands come from the converted spec JSON."""

import json
import re
from pathlib import Path
from typing import Any

import pytest

from tests.spec import fetch
from tests.spec.run import read_xfail

HERE = Path(__file__).resolve().parent
LATER = re.compile(r"S0017 step 5")
# commands that make or name an instance; their follow-on can only be the failed module's absence
INSTANTIATING = {
    "module",
    "module_instance",
    "register",
    "assert_uninstantiable",
    "assert_unlinkable",
}
CAUSED = re.compile(r"unknown import|no current module|^KeyError: ")


def test_xfail_entries_are_later_steps() -> None:
    stems = set((HERE / "step3.txt").read_text(encoding="utf-8").split())
    xfail = read_xfail(HERE / "step3-xfail.txt")
    json_dir = fetch.CACHE_DIR / "json"
    if not json_dir.is_dir():
        pytest.skip("no spec cache: run `uv run python tests/spec/fetch.py` first")
    last_later: dict[str, int] = {}  # file -> line of its latest step-5 failure so far
    modules: dict[str, list[int]] = {}
    kinds: dict[str, dict[int, str]] = {}  # file -> line -> command type
    for key, reason in sorted(xfail.items(), key=lambda kv: _line(kv[0])):
        stem, line = _line(key)
        assert stem in stems, key
        assert not reason.startswith(("crash", "timeout")), f"{key}: {reason}"
        if stem not in modules:
            cmds = json.loads((json_dir / f"{stem}.json").read_text(encoding="utf-8"))["commands"]
            modules[stem] = [c["line"] for c in cmds if c["type"] == "module"]
            kinds[stem] = {c["line"]: _kind(c) for c in cmds}
        if LATER.search(reason):
            last_later[stem] = line
            continue
        at = last_later.get(stem)
        assert at is not None and at < line, f"{key}: {reason} (no step-5 failure before it)"
        between = [m for m in modules[stem] if at < m < line]
        assert not between, f"{key}: {reason} (a module at line {between[0]} after the failure)"
        if kinds[stem].get(line) in INSTANTIATING:
            assert CAUSED.search(reason), f"{key}: {reason} (not caused by the failed module)"


def _kind(c: dict[str, Any]) -> str:
    """The command type; an `assert_trap` of a module (a `.wasm` file) instantiates one."""
    if c["type"] == "assert_trap" and str(c.get("filename", "")).endswith(".wasm"):
        return "module"
    return str(c["type"])


def _line(key: str) -> tuple[str, int]:
    stem, rest = key.split(".wast:")
    return stem, int(re.match(r"\d+", rest).group())  # type: ignore[union-attr]
