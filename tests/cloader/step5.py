# pyright: basic
"""Writes tests/cloader/step5.txt (S0017 step 5's acceptance, C10): every converted `.wast` file of
the directories `jit-x86_64` claims, with no expected-failures file. `jit-aarch64` claims the same
(A12), so the list serves both architectures.

    uv run python -m tests.cloader.step5"""

import json
from pathlib import Path

from tests.spec import fetch
from tests.spec.claims import claimed

OUT = Path(__file__).with_name("step5.txt")


def stems(target: str = "jit-x86_64") -> list[str]:
    manifest = json.loads((fetch.CACHE_DIR / "manifest.json").read_text(encoding="utf-8"))
    return [
        s
        for s in manifest["converted"]
        if claimed(target, s.rsplit("/", 1)[0] if "/" in s else "core")
    ]


if __name__ == "__main__":
    OUT.write_text("".join(f"{s}\n" for s in stems()), encoding="utf-8")
    print(f"{OUT}: {len(OUT.read_text(encoding='utf-8').split())} files")
