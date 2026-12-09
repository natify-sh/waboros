# ruff: noqa: E501
"""Build sizes and RAM at run time of the C loader's `waboros_run` (S0017 step 6.1; BENCHMARKS.md).

    uv run python tools/loader_sizes.py [--arch x86_64|aarch64]   # flash: stripped static sizes, 4 builds, + collector files
    uv run python tools/loader_sizes.py --ram                     # RAM at run time, the host's architecture (needs gdb, valgrind)

Builds are under build/sizes-*. Flash: `size` (text + data) after `strip` of a static `waboros_run`; "full" and
"no GC" add the text + data of S0016's `waboros_sljit` (shared library, full sljit API, same flags) as the stand-in
for the compiler's sljit part
(D68's compiler does not exist). RAM: measured from outside with no change to `waboros_run`: gdb breakpoints
on `os_reserve`/`os_commit`/`os_exec_map` (mapped memory by kind), VmHWM from /proc/<pid>/status, valgrind
massif and glibc's `malloc_stats` at the first call (heap; a dynamic build: valgrind cannot see a static
binary's malloc)."""

import argparse
import os
import platform
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
VARIANTS = {
    "nocomp": "ON",
    "neither": "OFF",
}  # the builds that exist (WABOROS_WITH_GC); "full" and "no GC" add sljit
OPTS = {"MinSizeRel": "-Os", "Release": "-O2"}  # CMake's Release is -O3: -O2 is set below
BOUNDS = ("guard", "explicit")
WARN: set[str] = set()
GCWAT = """(module (type $n (struct (field i32) (field (ref null $n)))) (type $a (array (mut i32)))
 (func (export "run") (param $k i32) (result i32) (local $i i32) (local $keep (ref null $n))
  (loop $l (local.set $keep (struct.new $n (local.get $i) (local.get $keep)))
   (drop (array.new $a (local.get $i) (i32.const 16)))
   (if (i32.eqz (i32.and (local.get $i) (i32.const 1023))) (then (local.set $keep (ref.null $n))))
   (local.set $i (i32.add (local.get $i) (i32.const 1)))
   (br_if $l (i32.lt_u (local.get $i) (local.get $k))))
  (struct.get $n 0 (local.get $keep))))"""
MODS = [
    ("small", "add", ["40", "2", "--collector", "{c}"]),
    ("core", "setup", ["--wiring"]),
    ("gcmod", "run", ["400000", "--collector", "{c}"]),
]


def sh(*a: object, **k: object) -> str:
    r = subprocess.run([str(x) for x in a], check=True, text=True, capture_output=True, **k)  # pyright: ignore
    WARN.update(re.findall(r"warning: .*", r.stdout + r.stderr))
    return r.stdout


def tool(arch: str, name: str) -> str:
    return name if arch == platform.machine() else "aarch64-linux-gnu-" + name


def build(arch: str, opt: str, lto: int, var: str, dyn: bool = False) -> Path:
    """waboros_run (var nocomp, neither) or, var "sljit", libwaboros_sljit.so"""
    d = ROOT / "build" / f"sizes-{arch}-{opt}-lto{lto}-{var}{'-dyn' if dyn else ''}"
    gc, sl = VARIANTS.get(var, "ON"), "ON" if var == "sljit" else "OFF"
    cross = (
        []
        if arch == platform.machine()
        else [
            "-DCMAKE_SYSTEM_NAME=Linux",
            "-DCMAKE_SYSTEM_PROCESSOR=aarch64",
            "-DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc",
        ]
    )
    fl = [
        f"-DCMAKE_BUILD_TYPE={opt}",
        "-DCMAKE_C_FLAGS=-g",
        f"-DCMAKE_C_FLAGS_{opt.upper()}={OPTS[opt]} -DNDEBUG",
        f"-DCMAKE_INTERPROCEDURAL_OPTIMIZATION={'ON' if lto else 'OFF'}",
        f"-DWABOROS_WITH_GC={gc}",
        f"-DWABOROS_SLJIT={sl}",
        f"-DWABOROS_SLJIT_SHARED={sl}",
        f"-DWABOROS_LOADER={'OFF' if sl == 'ON' else 'ON'}",
        "-DWABOROS_BUILD_TESTS=OFF",
        "-DWABOROS_LOADER_SHARED=OFF",
    ]
    ld = "" if dyn else "-static"

    def make(target: str) -> None:
        sh("cmake", "-S", ROOT / "native", "-B", d, *fl, *cross, f"-DCMAKE_EXE_LINKER_FLAGS={ld}")
        sh("flock", "/tmp/waboros-build.lock", "cmake", "--build", d, "-j4", "--target", target)

    make("waboros_sljit" if sl == "ON" else "waboros_run")
    return d / ("libwaboros_sljit.so" if sl == "ON" else "waboros_run")


def sizes(arch: str, exe: Path) -> tuple[int, int]:
    """(flash: text + data, static RAM: data + bss) of the stripped binary"""
    sh(tool(arch, "strip"), "-o", f"{exe}.stripped", exe)
    t, d, b = map(int, sh(tool(arch, "size"), f"{exe}.stripped").splitlines()[1].split()[:3])
    return t + d, d + b


def baseline(arch: str, opt: str, lto: int) -> Path:
    exe = ROOT / "build" / f"sizes-{arch}-{opt}-lto{lto}-main"
    (src := Path(f"{exe}.c")).write_text("int main(void){return 0;}\n")
    sh(tool(arch, "gcc"), OPTS[opt], *(["-flto"] if lto else []), "-static", "-o", exe, src)
    return exe


def kib(n: float) -> str:
    return f"{n / 1024:,.0f}" if n < 1 << 30 else f"{n / (1 << 30):.1f} GiB"


def collector_sizes(arch: str) -> str:
    from tests.cloader import collector

    return ", ".join(f"{b} {len(collector.collector_file('jit-' + arch, b)):,}" for b in BOUNDS)


def flash(arch: str) -> None:
    print(
        f"\nflash {arch} ({sh(tool(arch, 'gcc'), '--version').splitlines()[0]}): text+data of the stripped static binary, bytes"
    )
    print(
        "| opt | LTO | static `int main` | "
        + "sljit (.so) | full | no compiler | no GC | neither |\n|---|---|---|---|---|---|---|---|"
    )
    for opt in OPTS:
        for lto in (0, 1):
            sl, nc, ne = (
                sizes(arch, build(arch, opt, lto, v))[0] for v in ("sljit", "nocomp", "neither")
            )
            row = [sizes(arch, baseline(arch, opt, lto))[0], sl, nc + sl, nc, ne + sl, ne]
            print(
                f"| {OPTS[opt]} | {'on' if lto else 'off'} | "
                + " | ".join(f"{x:,}" for x in row)
                + " |"
            )
    print(f"collector thin .wbo, {arch}: {collector_sizes(arch)} bytes")


def gdb(exe: Path, cmd: list[str], script: str) -> str:
    f = ROOT / "build" / "sizes-gdb.cmd"
    f.write_text("set pagination off\nhandle SIGSEGV nostop noprint pass\n" + script + "run\n")
    r = subprocess.run(
        ["gdb", "-batch", "-x", str(f), "--args", str(exe), *cmd], text=True, capture_output=True
    )
    return r.stdout + r.stderr


def bp(fn: str, body: str) -> str:
    return f"break {fn}\ncommands\nsilent\n{body}\ncontinue\nend\n"


def kinds(out: str) -> dict[str, float]:
    """mapped memory by kind from the os_* breakpoints: the caller's function names the kind"""
    page, res, com = os.sysconf("SC_PAGE_SIZE"), {}, {}
    for m in re.finditer(r"OS (\w) (\w+) (\d+)\n#0.*\n((?:#[1-3].*\n?)+)", out):
        op, p, n, fr = m[1], int(m[2], 16), int(m[3]), m[4]
        n = -(-n // page) * page
        kind = (
            "code"
            if op == "X"
            else "gcheap"
            if "/gc.c:" in fr.splitlines()[0]
            else "vstack"
            if "waboros_store_new" in fr.splitlines()[0]
            else "mem"
        )
        (res if op == "R" else com).setdefault(kind, []).append((p, p + n))
    r: dict[str, float] = {}
    for kind, iv in {
        **{f"{k}:c": v for k, v in com.items()},
        **{f"{k}:r": v for k, v in res.items()},
    }.items():
        iv.sort()
        tot, end = 0, 0
        for a, b in iv:  # the union: a commit may repeat an earlier range
            tot, end = tot + max(0, b - max(a, end)), max(end, b)
        r[kind] = tot
    r["code:c"] = r.get("code:c", 0)
    return r


def files(arch: str) -> Path:
    import wasmtime

    from tests.cloader import collector
    from tests.cloader.make_files import SOURCES, thin, wasm_of

    out = ROOT / "build" / f"sizes-files-{arch}"
    out.mkdir(exist_ok=True)
    mods = {
        "small": wasm_of(SOURCES["small"]),
        "core": wasm_of(SOURCES["core"]),
        "gcmod": bytes(wasmtime.wat2wasm(GCWAT)),
    }
    for b in BOUNDS:
        for n, w in mods.items():
            (out / f"{n}-{b}.wbo").write_bytes(thin(w, "jit-" + arch, b))
        (out / f"collector-{b}.wbo").write_bytes(collector.collector_file("jit-" + arch, b))
    return out


def ram(arch: str) -> None:
    out = files(arch)

    def rss(exe: Path, cmd: list[str]) -> tuple[int, int]:
        """(exit status, VmHWM): /proc/<pid>/status read until the process ends (wait4's ru_maxrss starts at the parent's)"""
        p, hwm = (
            subprocess.Popen(
                [str(exe), *cmd], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
            ),
            0,
        )
        while p.poll() is None:
            try:
                m = re.search(
                    rf"Name:\t{re.escape(exe.name[:15])}\n(?:.*\n)*?VmHWM:\s+(\d+) kB",
                    Path(f"/proc/{p.pid}/status").read_text(),
                )
            except OSError:
                break
            hwm = int(m[1]) * 1024 if m else hwm
        return p.wait(), hwm

    base = max(
        rss(baseline(arch, "MinSizeRel", 1), [])[1] for _ in range(20)
    )  # a run this short is sampled coarsely
    print(
        f"\nRAM {arch}, -Os, LTO on; static `int main` VmHWM {kib(base)} KiB. KiB unless GiB; res = reserved, com = committed"
    )
    print(
        "| build | module | bounds | data+bss | heap peak | heap after inst. | code | memory res/com | GC heap res/com "
        "| value stack | collections | VmHWM | VmHWM - main |\n|" + "---|" * 13
    )
    for var in ("nocomp", "neither"):
        st, dy = build(arch, "MinSizeRel", 1, var), build(arch, "MinSizeRel", 1, var, True)
        for mod, exp, ex in MODS:
            for b in BOUNDS:
                c = [str(out / f"{mod}-{b}.wbo"), exp] + [
                    x.replace("{c}", str(out / f"collector-{b}.wbo")) for x in ex
                ]
                rc, hwm = rss(st, c)
                if rc:
                    print(f"| {var} | {mod} | {b} | refused (exit {rc}) |" + " |" * 9)
                    continue
                o = gdb(
                    st,
                    c,
                    bp("os_reserve", 'printf "OS R 0 %lu\\n", n\nbt 2')
                    + bp("os_commit", 'printf "OS C %lx %lu\\n", (unsigned long)p, n\nbt 2')
                    + bp("os_exec_map", 'printf "OS X 0 %lu\\n", n\nbt 2')
                    + (bp("collect", 'printf "GC\\n"') if var == "nocomp" else ""),
                )
                k = kinds(o)
                inuse = re.search(
                    r"in use bytes\s+=\s+(\d+)",
                    gdb(dy, c, bp("call_func", "call (void)malloc_stats()")),
                )
                mf = ROOT / "build" / "sizes-massif.out"
                subprocess.run(
                    [
                        "timeout",
                        "-s",
                        "TERM",
                        "60",
                        "valgrind",
                        "--tool=massif",
                        "--smc-check=all-non-file",
                        f"--massif-out-file={mf}",
                        str(dy),
                        *c,
                    ],
                    capture_output=True,
                )
                peak = max(
                    int(a) + int(e)
                    for a, e in re.findall(
                        r"mem_heap_B=(\d+)\nmem_heap_extra_B=(\d+)", mf.read_text()
                    )
                )
                print(
                    f"| {var} | {mod} | {b} | {kib(sizes(arch, st)[1])} | {kib(peak)} | {kib(int(inuse[1])) if inuse else 'n/a'} | "
                    f"{kib(k['code:c'])} | {kib(k.get('mem:r', 0))} / {kib(k.get('mem:c', 0))} | "
                    f"{kib(k.get('gcheap:r', 0))} / {kib(k.get('gcheap:c', 0))} | {kib(k.get('vstack:c', 0))} | "
                    f"{o.count(chr(10) + 'GC') if var == 'nocomp' else '-'} | {kib(hwm)} | {kib(hwm - base)} |"
                )


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("--arch", choices=("x86_64", "aarch64"))
    p.add_argument(
        "--ram",
        action="store_true",
        help="RAM at run time for the host's architecture, instead of the flash tables",
    )
    a = p.parse_args()
    if a.ram:
        ram(a.arch or platform.machine())
    else:
        for arch in [a.arch] if a.arch else ["x86_64", "aarch64"]:
            flash(arch)
    for w in sorted(WARN):
        print("build warning:", w)


if __name__ == "__main__":
    main()
