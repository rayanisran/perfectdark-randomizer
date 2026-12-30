"""The launcher's "Report a bug": one text file with what a report needs, and
that file on the clipboard, ready to paste into a chat or an e-mail."""

import os
import platform
import subprocess
import sys
import time
from pathlib import Path

from .version import RELEASE, build_commit

LOG_LINES = 300


def _tail(path, lines=LOG_LINES):
    try:
        return "\n".join(path.read_text(encoding="utf-8", errors="replace").splitlines()[-lines:])
    except OSError:
        return ""


def write(folder, title, status, log=None, crash=None):
    """Make the report and return its path. No account name in it: the home
    folder is written as ~."""
    parts = [f"{title} bug report", time.strftime("%Y-%m-%d %H:%M"),
             f"Version {RELEASE} ({build_commit()[:8] or 'from source'}), {platform.system()} {platform.release()} ({platform.version()})",
             "", status]
    for name, path in (("Run log", log), ("Crash log", crash)):
        text = _tail(path) if path else ""
        if text:
            when = time.strftime("%Y-%m-%d %H:%M", time.localtime(path.stat().st_mtime))
            parts += ["", f"---- {name} ({when}) ----", text]
    text = "\n".join(parts) + "\n"
    home = str(Path.home())
    for h in {home, home.replace("\\", "/"), home.replace("\\", "\\\\")}:
        text = text.replace(h, "~")
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    out = folder / f"bug-report-{RELEASE}-{time.strftime('%Y%m%d-%H%M%S')}.txt"
    out.write_text(text, encoding="utf-8")
    return out


def copy_file(path):
    """Put the file itself on the Windows clipboard, as Explorer's Copy does."""
    import ctypes
    from ctypes import wintypes as w
    k, u = ctypes.WinDLL("kernel32", use_last_error=True), ctypes.WinDLL("user32", use_last_error=True)
    k.GlobalAlloc.restype = k.GlobalLock.restype = ctypes.c_void_p
    k.GlobalAlloc.argtypes = [w.UINT, ctypes.c_size_t]
    k.GlobalLock.argtypes = k.GlobalUnlock.argtypes = k.GlobalFree.argtypes = [ctypes.c_void_p]
    u.SetClipboardData.argtypes, u.SetClipboardData.restype = [w.UINT, ctypes.c_void_p], ctypes.c_void_p
    u.OpenClipboard.argtypes = [w.HWND]
    # DROPFILES: offset of the names, a point, two flags (the second: UTF-16)
    data = (20).to_bytes(4, "little") + bytes(12) + (1).to_bytes(4, "little") + (str(path) + "\0\0").encode("utf-16-le")
    for _ in range(10):   # another program may have it open for a moment
        if u.OpenClipboard(None):
            break
        time.sleep(0.05)
    else:
        return False
    try:
        mem = k.GlobalAlloc(0x0042, len(data))   # movable, zeroed
        ctypes.memmove(k.GlobalLock(mem), data, len(data))
        k.GlobalUnlock(mem)
        u.EmptyClipboard()
        if u.SetClipboardData(15, mem):          # CF_HDROP
            return True
        k.GlobalFree(mem)
        return False
    finally:
        u.CloseClipboard()


def show(path):
    """Open the file's folder, with the file selected where that's possible."""
    try:
        if os.name == "nt":
            subprocess.Popen(f'explorer /select,"{path}"')
        else:
            env = dict(os.environ)
            if getattr(sys, "frozen", False):   # PyInstaller's own libraries aren't for other programs
                env["LD_LIBRARY_PATH"] = env.get("LD_LIBRARY_PATH_ORIG", "")
            subprocess.Popen(["xdg-open", str(path.parent)], env=env)
    except OSError:
        pass
