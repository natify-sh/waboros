# pyright: basic
"""The files `waboros_run` runs (S0017 A3), thin, in both bounds modes, for one JIT target:

    uv run python -m tests.cloader.make_files OUT [--target jit-x86_64]

`core.<target>-<bounds>.wbo` (CoreMark), `traps.<target>-<bounds>.wbo` and `.expect` (`export code`
per line: the code the Python loader gives each export of `traps.wat`),
`small.<target>-<bounds>.wbo` (`v1-small.wasm` compiled by today's compiler) and
`collector.<target>-<bounds>.wbo`."""

import argparse
import hashlib
import os
from pathlib import Path

from tests.cloader import collector, shim
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.runtime import link
from waboros.runtime.store import StoreState
from waboros.targets import base
from waboros.targets.jit.common import artifact as A

ROOT = Path(__file__).resolve().parents[2]
SOURCES = {
    "core": ROOT / "poc" / "in" / "core.wasm",
    "traps": ROOT / "tests" / "cloader" / "traps.wat",
    "small": ROOT / "tests" / "artifact" / "data" / "v1-small.wasm",
}


def wasm_of(path: Path) -> bytes:
    if path.suffix == ".wat":
        import wasmtime  # development tool: the oracle's wat2wasm

        return bytes(wasmtime.wat2wasm(path.read_text()))
    return path.read_bytes()


def thin(wasm: bytes, target: str, bounds: str) -> bytes:
    os.environ["WABOROS_JIT_BOUNDS"] = bounds  # the compiler reads the mode from the environment
    m = parse(wasm)
    validate(m)
    c = base.TARGETS[target]().compile(m)
    return A.write(c, target=target, module_sha256=hashlib.sha256(wasm).digest())


def expect(wbo: bytes, target: str) -> str:
    """`export code` for each function export, run by the Python loader on the file itself."""
    c = A.load(wbo, target=target)
    lines = []
    for name, kind, idx in c.module["exports"]:
        if kind != 0:
            continue
        inst = base.TARGETS[target]().instantiate(c, link.resolve(c.module, {}), StoreState())
        try:
            inst.call(idx, [])
            raise SystemExit(f"{name}: did not trap")
        except base.Trap as t:
            lines.append(f"{name} {int(t.code)}")
    return "\n".join(lines) + "\n"


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("out", type=Path)
    p.add_argument("--target", default=shim.HOST or "jit-x86_64")
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    tag = a.target
    for bounds in ("guard", "explicit"):
        for name, src in SOURCES.items():
            f = thin(wasm_of(src), a.target, bounds)
            (a.out / f"{name}.{tag}-{bounds}.wbo").write_bytes(f)
            if name == "traps":
                (a.out / f"{name}.{tag}-{bounds}.expect").write_text(expect(f, a.target))
        (a.out / f"collector.{tag}-{bounds}.wbo").write_bytes(
            collector.collector_file(a.target, bounds)
        )
    print(f"{a.out}: {len(list(a.out.iterdir()))} files, {a.target}")


if __name__ == "__main__":
    main()
