# SPDX-License-Identifier: GPL-3.0-or-later
"""What the tools ask the operating system for, where Linux and Windows differ.

Linux is where the server is built, tested and compared with vanilla, and every function here does
there what the tools did before there was a second system: the lines were moved, not changed. The
Windows side (MSYS2's UCRT64 python, which is a Windows python) is beside it.

Nothing here knows the server or Java; the standard library and ctypes only. tests/integration and
tools/ both use it (tools/ has tests/integration on its path already, for mcproto).

MC_WINDOWS_WAYS=1 makes the tools go the Windows way on Linux wherever that way is plain Python -
a server stopped by typing `stop`, its start seen in its log, a console reached through a relay -
so that those ways are run by somebody before a Windows machine runs them.
"""
from __future__ import annotations

import os
import subprocess
import sys
import time

if sys.platform in ("cygwin", "msys"):
    raise SystemExit("this is MSYS2's own python (/usr/bin/python): run the tools with the UCRT64 one "
                     "(the UCRT64 shell's `python`, package mingw-w64-ucrt-x86_64-python)")

WINDOWS = sys.platform == "win32"
AS_WINDOWS = WINDOWS or os.environ.get("MC_WINDOWS_WAYS") == "1"


def utf8_mode() -> None:
    """Files are UTF-8 whatever the machine's code page is. Linux reads and writes them so already;
    a Windows python does once it runs in UTF-8 mode, which a process can only be started in: this
    one is started again that way, once, and its children inherit it."""
    if not WINDOWS or sys.flags.utf8_mode:
        return
    env = dict(os.environ, PYTHONUTF8="1")
    raise SystemExit(subprocess.run([sys.executable, "-X", "utf8", *sys.argv], env=env).returncode)


def exe(path):
    """The file a program is in: `path` on Linux, `path`.exe on Windows."""
    if not WINDOWS or str(path).lower().endswith(".exe"):
        return path
    return type(path)(str(path) + ".exe")


def ask_stop(proc: subprocess.Popen) -> None:
    """Ask a server of ours to stop, as its machine's users do: SIGTERM, or `stop` on its console -
    which a server started by a tool has for standard input. (On Windows terminate() is
    TerminateProcess: nothing is saved, and the exit code is not the server's.)"""
    if not AS_WINDOWS:
        proc.terminate()
        return
    try:
        proc.stdin.write(b"stop\n")
        proc.stdin.flush()
    except (OSError, ValueError):
        pass  # it is gone already, and its exit code says how


def process_cpu_seconds(pid: int) -> float:
    """User + system CPU time a process has used so far."""
    if not WINDOWS:
        with open(f"/proc/{pid}/stat") as f:
            fields = f.read().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
    times = _times(pid)
    return (times[2] + times[3]) / 1e7 if times else 0.0


def thread_cpu_seconds(pid: int, names: str) -> dict[str, float]:
    """User + system CPU time that each thread of a process whose name begins with `names` has used so far. Nothing on Windows, where
    nobody asks."""
    used = {}
    if WINDOWS:
        return used
    for task in os.listdir(f"/proc/{pid}/task"):
        with open(f"/proc/{pid}/task/{task}/stat") as f:
            head, fields = f.read().rsplit(")", 1)
        name = head.split("(", 1)[1]
        if name.startswith(names):
            fields = fields.split()
            used[name] = (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
    return used


def process_peak_memory(pid: int) -> int | None:
    """The most memory a process has had at a time so far, in bytes. None: nobody asks there (Windows)."""
    if WINDOWS:
        return None
    with open(f"/proc/{pid}/status") as f:
        return next(int(line.split()[1]) << 10 for line in f if line.startswith("VmHWM:"))


def born(pid: int) -> int | None:
    """When a process was started, as the system counts it - with the pid, a name that is not given
    twice (Windows hands a pid out again within seconds). None: there is no such process, or - on
    Linux, where nobody asks - nothing."""
    if not WINDOWS:
        return None
    times = _times(pid)
    return times[0] if times else None


def alive(pid: int, was_born: int | None = None) -> bool:
    """Whether the process is there - on Windows: and is the one that was started at `was_born`."""
    if not WINDOWS:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except PermissionError:
            pass
        return True
    # (os.kill(pid, 0) is no question on Windows: it ends the process.)
    times = _times(pid)
    return times is not None and times[1] == 0 and (was_born is None or times[0] == was_born)


def kill(pid: int, was_born: int | None) -> None:
    """End a process of a run that is gone - the one started at `was_born`, not whatever has its
    pid now."""
    if not WINDOWS:
        os.kill(pid, 15)
        return
    k = _kernel32()
    handle = k.OpenProcess(0x0001 | 0x1000 | 0x00100000, False, pid)  # TERMINATE | QUERY_LIMITED_INFORMATION | SYNCHRONIZE
    if not handle:
        return
    try:
        times = _times(pid, handle)
        if times and times[1] == 0 and (was_born is None or times[0] == was_born):
            k.TerminateProcess(handle, 1)
            k.WaitForSingleObject(handle, 60_000)
    finally:
        k.CloseHandle(handle)


def detached() -> dict:
    """Popen's arguments for a process that outlives this one and its terminal."""
    if not WINDOWS:
        return {"start_new_session": True}
    return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW}


def remove(path) -> None:
    """Delete a file that another process may still be letting go of (Windows: a file that is open
    somewhere cannot be deleted, and a process that has just ended has it open a moment longer)."""
    for attempt in range(200):
        try:
            os.unlink(path)
            return
        except FileNotFoundError:
            return
        except PermissionError:
            if not WINDOWS or attempt == 199:
                raise
            time.sleep(0.01)


def fine_timers() -> None:
    """Sleeps and socket timeouts of a millisecond are a millisecond: on Windows they are a tick of
    the system's timer - 15.6 ms - until a process asks for finer ones."""
    if WINDOWS:
        import ctypes
        ctypes.WinDLL("winmm").timeBeginPeriod(1)


# ---------------------------------------------------------------------------- Windows, by ctypes

_k32 = None


def _kernel32():
    global _k32
    if _k32 is None:
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        k.OpenProcess.restype = wintypes.HANDLE
        k.CloseHandle.argtypes = [wintypes.HANDLE]
        k.CloseHandle.restype = wintypes.BOOL
        k.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
        k.GetProcessTimes.restype = wintypes.BOOL
        k.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        k.GetExitCodeProcess.restype = wintypes.BOOL
        k.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
        k.TerminateProcess.restype = wintypes.BOOL
        k.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        k.WaitForSingleObject.restype = wintypes.DWORD
        _k32 = k
    return _k32


def _times(pid: int, handle=None):
    """(created, ended, kernel, user) of a process in 100 ns; `ended` is 0 while it runs. None: no
    such process."""
    import ctypes
    from ctypes import wintypes
    k = _kernel32()
    own = handle is None
    if own:
        handle = k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return None
    try:
        t = [wintypes.FILETIME() for _ in range(4)]
        if not k.GetProcessTimes(handle, *[ctypes.byref(x) for x in t]):
            return None
        created, ended, kernel, user = [(x.dwHighDateTime << 32) | x.dwLowDateTime for x in t]
        code = wintypes.DWORD()
        running = k.GetExitCodeProcess(handle, ctypes.byref(code)) and code.value == 259  # STILL_ACTIVE
        return created, 0 if running else (ended or 1), kernel, user
    finally:
        if own:
            k.CloseHandle(handle)
