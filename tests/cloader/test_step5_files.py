"""S0017 step 5's acceptance list (C10): `step5.txt` is every claimed file of `jit-x86_64`, as
`step5.py` writes it from the converted spec JSON, and no expected-failures file exists. The same
list serves aarch64 (A12): `jit-aarch64` claims the same files."""

from pathlib import Path

import pytest

from tests.cloader import step5
from tests.spec import fetch

HERE = Path(__file__).resolve().parent


def test_step5_is_every_claimed_file() -> None:
    if not (fetch.CACHE_DIR / "manifest.json").is_file():
        pytest.skip("no spec cache: run `uv run python tests/spec/fetch.py` first")
    assert (HERE / "step5.txt").read_text(encoding="utf-8").split() == step5.stems()
    assert not list(HERE.glob("step*-xfail.txt"))
    assert step5.stems("jit-aarch64") == step5.stems()
