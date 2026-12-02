# pyright: basic
"""Writes tests/cloader/step3.txt (S0017 step 3's acceptance, A6): the converted `.wast` files of
the directories `jit-x86_64` claims, without the files of `gc/` and `exceptions/` that have a module
needing the GC heap (step 5). Files elsewhere with such a module stay: their heap commands are in
`step3-xfail.txt`. A module is any command with a binary `.wasm` the runner instantiates (`module`,
`assert_trap`/`assert_uninstantiable`/`assert_unlinkable` of a module).

    uv run python -m tests.cloader.step3"""

import json
import os
from pathlib import Path
from typing import Any, cast

from tests.spec import fetch
from tests.spec.claims import claimed
from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets import base

OUT = Path(__file__).with_name("step3.txt")
HEAP_DIRS = ("gc", "exceptions")  # files with a heap module there wait for step 5 whole
MODULES = ("module", "assert_trap", "assert_uninstantiable", "assert_unlinkable")


def stems() -> list[str]:
    os.environ["WABOROS_JIT_BOUNDS"] = "explicit"
    target = base.TARGETS["jit-x86_64"]()
    json_dir = fetch.CACHE_DIR / "json"
    manifest = json.loads((fetch.CACHE_DIR / "manifest.json").read_text(encoding="utf-8"))
    out = []
    for stem in manifest["converted"]:
        directory = stem.rsplit("/", 1)[0] if "/" in stem else "core"
        if not claimed("jit-x86_64", directory):
            continue
        commands = json.loads((json_dir / f"{stem}.json").read_text(encoding="utf-8"))["commands"]
        ok = True
        for c in commands:
            name = c.get("binary_filename", c.get("filename", ""))
            if c["type"] not in MODULES or not name.endswith(".wasm"):
                continue
            m = parse((json_dir / stem / name).read_bytes())
            validate(m)
            if directory in HEAP_DIRS and cast(Any, target.compile(m)).layout.heap:
                ok = False
                break
        if ok:
            out.append(stem)
    return out


if __name__ == "__main__":
    OUT.write_text("".join(f"{s}\n" for s in stems()), encoding="utf-8")
    print(f"{OUT}: {len(OUT.read_text(encoding='utf-8').split())} files")
