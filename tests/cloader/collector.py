# pyright: basic
"""Writes the GC collector as a thin `.wbo` (S0017 "The GC collector: three builds", path 2; C11):
`runtime/gc/collector.wasm` compiled by `--target` (default the host's `jit-<arch>`), its
`module_sha256` the `.wasm`'s. For `waboros_engine_set_collector` (`WABOROS_CLOADER_COLLECTOR`) and
`-DWABOROS_COLLECTOR_WBO`. Explicit bounds by default (`--bounds guard` for the other): a guard
collector installs the fault handler when it is loaded, so an embedded one would make
`waboros_engine_new` fail wherever guard mode is unavailable.

    uv run python -m tests.cloader.collector OUT.wbo [--target jit-x86_64] [--bounds explicit]"""

import argparse
import hashlib
import importlib.resources
import os
import platform
from pathlib import Path

from waboros.frontend.binary import parse
from waboros.frontend.validate import validate
from waboros.targets import base
from waboros.targets.jit.common import artifact as A


def collector_file(target: str, bounds: str = "explicit") -> bytes:
    wasm = (importlib.resources.files("waboros.runtime") / "gc/collector.wasm").read_bytes()
    m = parse(wasm)
    validate(m)
    old = os.environ.get("WABOROS_JIT_BOUNDS")
    os.environ["WABOROS_JIT_BOUNDS"] = bounds  # the compiler reads the mode from the environment
    try:
        c = base.TARGETS[target]().compile(m)
    finally:
        if old is None:
            del os.environ["WABOROS_JIT_BOUNDS"]
        else:
            os.environ["WABOROS_JIT_BOUNDS"] = old
    return A.write(c, target=target, module_sha256=hashlib.sha256(wasm).digest())


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("out", type=Path)
    host = "jit-aarch64" if platform.machine().lower() in ("aarch64", "arm64") else "jit-x86_64"
    p.add_argument("--target", default=host)
    p.add_argument("--bounds", default="explicit", choices=("explicit", "guard"))
    args = p.parse_args()
    args.out.write_bytes(collector_file(args.target, args.bounds))
    print(f"{args.out}: {args.out.stat().st_size} bytes, {args.target}, {args.bounds}")
