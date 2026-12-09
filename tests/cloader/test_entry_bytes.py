"""S0017 steps 2, 6a and 6c: the runtime's `entry` and `sp_stub` bytes in native/loader/entry.c are
the ones `targets/jit/x86_64/entry.py` builds for a SysV host (`x86_64.runtime("sysv")`), for a
Win64 host (`x86_64.runtime("win64")`: the Win64 test build, A6) and `aarch64/entry.py` for
AAPCS64 (`aarch64.runtime()`): the C loader carries the oracle's bytes, not a copy that drifts.
Reads the C source; runs on any host."""

import re
from pathlib import Path

import pytest

from waboros.targets.jit.x86_64 import runtime

SRC = Path(__file__).resolve().parents[2] / "native" / "loader" / "entry.c"


def _array(text: str, name: str) -> bytes:
    body = re.search(rf"static const uint8_t {name}\[\] = \{{(.*?)\}};", text, re.S)
    assert body, name
    code = re.sub(r"/\*.*?\*/", "", body.group(1), flags=re.S)
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", code))


def _define(text: str, name: str) -> int:
    m = re.search(rf"#define {name} (\d+)", text)
    assert m, name
    return int(m.group(1))


@pytest.mark.parametrize("conv", ["sysv", "win64"])
def test_x86_64_entry_and_sp_stub_are_entry_py(conv: str) -> None:
    text, c = SRC.read_text(encoding="utf-8"), conv.upper()
    blob, (entry_ret, sp_stub), saved = runtime(conv)
    assert _array(text, f"ENTRY_{c}") == blob
    assert _define(text, f"ENTRY_{c}_RET") == entry_ret
    assert _define(text, f"SP_STUB_{c}") == sp_stub
    assert _define(text, f"ENTRY_{c}_SAVED") == saved


def test_aapcs64_entry_and_sp_stub_are_entry_py() -> None:
    from waboros.targets.jit.aarch64 import runtime as a64

    text = SRC.read_text(encoding="utf-8")
    blob, (entry_ret, sp_stub), saved = a64()
    assert _array(text, "ENTRY_AAPCS64") == blob
    assert _define(text, "ENTRY_AAPCS64_RET") == entry_ret
    assert _define(text, "SP_STUB_AAPCS64") == sp_stub
    assert _define(text, "ENTRY_AAPCS64_SAVED") == saved
