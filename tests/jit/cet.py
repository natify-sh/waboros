"""A child process with user CET shadow stacks forced on (S0006 step 4; shared with S0017 step 8c).

python.exe is not CETCOMPAT, so user shadow stacks are off in a default process. `forced_cet` starts
a command with them on in strict mode and with context-IP validation always on
(PROCESS_CREATION_MITIGATION_POLICY2_*, winbase.h): if Windows refused the resume address a guard
handler writes into the context, the child would end with 0xC0000409. Skips where the machine has
no user CET (`IsUserCetAvailableInEnvironment`). `dynamic`: "in-process" also allows the dynamic
CET APIs in process (..._CET_DYNAMIC_APIS_OUT_OF_PROC_ONLY_ALWAYS_OFF); "system" leaves that to
the system."""

import subprocess
import sys
from pathlib import Path

import pytest


def forced_cet(
    argv: list[str], dynamic: str, cwd: Path, log: Path | None = None
) -> tuple[int, int]:
    """Run `argv` (its stdout and stderr into `log`, if given) under the forced policy; return its
    exit status and its shadow-stack policy read while it is still suspended (-1: unread). A child
    that runs for 120 s fails the test."""
    assert sys.platform == "win32"
    import ctypes as C
    import msvcrt
    import os
    from ctypes import wintypes as W

    k32 = C.WinDLL("kernel32", use_last_error=True)
    available = getattr(k32, "IsUserCetAvailableInEnvironment", None)  # Windows 10 2004 and later
    if not (available and available(0)):  # USER_CET_ENVIRONMENT_WIN32_PROCESS (sysinfoapi.h)
        pytest.skip("no user CET on this machine (IsUserCetAvailableInEnvironment: no)")
    size = C.c_size_t()
    k32.InitializeProcThreadAttributeList(None, 1, 0, C.byref(size))
    attrs = C.create_string_buffer(size.value)
    assert k32.InitializeProcThreadAttributeList(attrs, 1, 0, C.byref(size)), C.get_last_error()
    in_proc = 2 << 48 if dynamic == "in-process" else 0  # dynamic CET APIs: ALWAYS_OFF (winbase.h)
    policy = (C.c_uint64 * 2)(0, 3 << 28 | 1 << 32 | in_proc)  # strict; set-context IP check
    k32.UpdateProcThreadAttribute.argtypes = [C.c_void_p, W.DWORD, C.c_size_t, C.c_void_p,
                                              C.c_size_t, C.c_void_p, C.c_void_p]  # fmt: skip
    mitigation = 0x20007  # PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY
    assert k32.UpdateProcThreadAttribute(attrs, 0, mitigation, policy, 16, None, None)
    dwords = [(n, W.DWORD) for n in ("x", "y", "xs", "ys", "xc", "yc", "fill", "flags")]
    si = type("SIEX", (C.Structure,), {"_fields_": [
        ("cb", W.DWORD), ("r", C.c_void_p), ("desk", C.c_void_p), ("title", C.c_void_p), *dwords,
        ("show", W.WORD), ("cb2", W.WORD), ("r2", C.c_void_p), ("hin", W.HANDLE),
        ("hout", W.HANDLE), ("herr", W.HANDLE), ("attrs", C.c_void_p)]})()  # fmt: skip
    si.cb, si.attrs = C.sizeof(si), C.addressof(attrs)
    out = open(log, "wb") if log else None  # closed below, once the child has it
    if out:
        h = msvcrt.get_osfhandle(out.fileno())
        os.set_handle_inheritable(h, True)
        si.flags, si.hout, si.herr = 0x100, h, h  # STARTF_USESTDHANDLES
    pi = (C.c_void_p * 3)()  # hProcess, hThread, {dwProcessId, dwThreadId}
    cmd = C.create_unicode_buffer(subprocess.list2cmdline(argv))
    k32.CreateProcessW.argtypes = [C.c_void_p, C.c_void_p, C.c_void_p, C.c_void_p, W.BOOL,
                                   W.DWORD, C.c_void_p, C.c_wchar_p, C.c_void_p,
                                   C.c_void_p]  # fmt: skip
    # EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED
    ok = k32.CreateProcessW(None, cmd, None, None, bool(out), 0x80004, None, str(cwd),
                            C.byref(si), pi)  # fmt: skip
    if out:
        out.close()
    if not ok:
        pytest.fail(f"CreateProcessW with forced shadow stacks: error {C.get_last_error()}")
    k32.GetProcessMitigationPolicy.argtypes = [C.c_void_p, C.c_int, C.c_void_p, C.c_size_t]
    f = C.c_uint32()  # ProcessUserShadowStackPolicy 15 (winnt.h)
    flags = f.value if k32.GetProcessMitigationPolicy(C.c_void_p(pi[0]), 15, C.byref(f), 4) else -1
    k32.ResumeThread.argtypes = [C.c_void_p]
    k32.ResumeThread.restype = W.DWORD
    if k32.ResumeThread(C.c_void_p(pi[1])) == 0xFFFFFFFF:
        k32.TerminateProcess(C.c_void_p(pi[0]), 1)
        pytest.fail(f"ResumeThread: error {C.get_last_error()}")
    k32.WaitForSingleObject.argtypes = [C.c_void_p, W.DWORD]
    timeout = k32.WaitForSingleObject(pi[0], 120_000) != 0  # WAIT_OBJECT_0
    if timeout:
        k32.TerminateProcess(C.c_void_p(pi[0]), 1)
        k32.WaitForSingleObject(pi[0], 10_000)
    status = W.DWORD()
    k32.GetExitCodeProcess(C.c_void_p(pi[0]), C.byref(status))
    for h in pi[:2]:
        k32.CloseHandle(C.c_void_p(h))
    text = log.read_text(errors="replace") if log and log.exists() else ""
    assert not timeout, f"the child ran for 120 s: {text!r}"
    return status.value, flags
