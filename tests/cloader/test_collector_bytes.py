"""S0017 Decision 5: native/loader/collector_wasm.c holds runtime/gc/collector.wasm's bytes."""

import importlib.resources
import re
from pathlib import Path

C = Path(__file__).resolve().parents[2] / "native" / "loader" / "collector_wasm.c"


def test_collector_wasm_c_is_collector_wasm() -> None:
    wasm = (importlib.resources.files("waboros.runtime") / "gc/collector.wasm").read_bytes()
    body = C.read_text(encoding="utf-8").split("{", 1)[1].split("}", 1)[0]
    assert bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", body)) == wasm
