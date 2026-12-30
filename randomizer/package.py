"""Package the randomizer for sharing: one folder, one zip (tar.gz on Linux).

    python -m randomizer.package          (version: randomizer/version.py)

Takes the game from build/ (PC-PORT.md says how to build it), its runtime
libraries and the launcher, frozen with PyInstaller together with
randomizer/data. No ROM and no game data: each player supplies their own US
ROM, which the game reads directly.

Run it on the platform you are packaging for (PyInstaller does not cross-build).
Windows: MSYS2's MINGW64 (strip.exe and the DLLs come from there).
Linux: needs patchelf. See randomizer/LINUX-BUILD.md.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from .version import RELEASE

ROOT = Path(__file__).resolve().parent.parent
WINDOWS = sys.platform == "win32"
PLATFORM = "win64" if WINDOWS else "linux"
NAME = "Perfect Dark Randomizer"
DLLS = ("SDL2.dll", "zlib1.dll", "libwinpthread-1.dll", "libgcc_s_seh-1.dll")
LICENSES = ("SDL2", "zlib", "gcc-libs", "libwinpthread", "mingw-w64")   # MSYS2's share/licenses

START_HERE = """Perfect Dark Randomizer {release}
==========================

1. Put your own Perfect Dark US V1.1 ROM in the data folder, named
   pd.ntsc-final.z64
   (md5 e03b088b6ac9e0080440efed07c1e40f, other versions don't work).
2. Open "{launcher}".
3. Generate a seed (or paste a race code from your opponent and press
   "Load race seed"), then press PLAY.

Items found so far: in the pause menu and the main menu, press I.

Racing: one player generates, presses "Copy race code" and sends the code.
The other pastes it under "Race code". Both should see the same check words
before you start; if they differ, you are not on the same seed.

Your progress is saved per seed, in the rando folder. The game's own settings
are in pd.ini, its save file is eeprom.bin.

Everything else, including playing on an N64:
https://github.com/rayanisran/perfectdark-randomizer
"""


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd))
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def have(module):
    try:
        __import__(module)
        return True
    except ImportError:
        return False


def freeze(work):
    """The launcher as one file, with Python and tkinter inside."""
    work.mkdir(parents=True, exist_ok=True)
    # entry script outside the package, so PyInstaller imports `randomizer` as a package
    entry = work / "perfectdark_randomizer.py"
    entry.write_text("from randomizer.launcher import main\n\nmain()\n", encoding="utf-8")
    sep = ";" if WINDOWS else ":"
    run([sys.executable, "-m", "PyInstaller", "--onefile", "--windowed", "--noconfirm", "--clean", "--name", NAME,
         "--distpath", work / "dist", "--workpath", work / "build", "--specpath", work, "--paths", ROOT,
         "--hidden-import", "randomizer.launcher",
         *(["--icon", ROOT / "dist" / "windows" / "icon.ico"] if WINDOWS else []),
         *(["--hidden-import", "certifi", "--collect-data", "certifi"] if have("certifi") else []),   # updater TLS fallback
         "--add-data", f"{ROOT / 'randomizer' / 'data'}{sep}randomizer/data", entry], cwd=ROOT)
    return work / "dist" / (NAME + (".exe" if WINDOWS else ""))


def add_windows_libs(exe, out, mingw):
    for d in DLLS:
        shutil.copy2(mingw / "bin" / d, out / d)
    # nothing else from MINGW64 may be needed: it isn't on the player's PC
    for f in (exe, *(out / d for d in DLLS)):
        dump = subprocess.run([str(mingw / "bin" / "objdump.exe"), "-p", str(f)], capture_output=True, text=True, check=True)
        for dll in re.findall(r"DLL Name: (\S+)", dump.stdout):
            if (mingw / "bin" / dll).exists() and dll not in DLLS:
                raise SystemExit(f"{f.name} also needs {dll}: add it to DLLS")
    for lib in LICENSES:
        src = mingw / "share" / "licenses" / lib
        if src.is_dir():
            shutil.copytree(src, out / "licenses" / lib)


def add_linux_libs(exe, out):
    """SDL2 next to the game, found through its rpath: no package to install."""
    ldd = subprocess.run(["ldd", str(exe)], capture_output=True, text=True, check=True).stdout
    m = re.search(r"(libSDL2\S*) => (\S+)", ldd)
    if not m:
        raise SystemExit("can't find libSDL2 in ldd's output:\n" + ldd)
    shutil.copy2(Path(m.group(2)).resolve(), out / m.group(1))
    needs = subprocess.run(["patchelf", "--print-needed", str(out / m.group(1))], capture_output=True, text=True).stdout.split()
    extra = [n for n in needs if not re.match(r"(libc|libm|libdl|libpthread|librt|ld-linux.*)\.so", n)]
    if extra:
        print(f"warning: this SDL2 makes players install {', '.join(extra)}; SDL's own build doesn't (linux-package.yml)")
    run(["patchelf", "--set-rpath", "$ORIGIN", exe])
    for lic in ("/usr/local/share/licenses/SDL2/LICENSE.txt", "/usr/share/doc/libsdl2-2.0-0/copyright"):
        if Path(lic).exists():
            shutil.copy2(lic, out / "licenses" / "SDL2.txt")
            break


def main():
    ap = argparse.ArgumentParser(prog="randomizer.package", description=__doc__.splitlines()[0])
    ap.add_argument("--build", default=ROOT / "build", type=Path, help="folder with the built game")
    ap.add_argument("--mingw", default=Path(os.environ.get("MINGW_PREFIX_WIN", "C:/msys64/mingw64")), type=Path)
    a = ap.parse_args()

    game = a.build / ("pd.x86_64.exe" if WINDOWS else "pd.x86_64")
    if not game.exists():
        raise SystemExit(f"{game} not found: build the game first (PC-PORT.md)")
    out = ROOT / "dist" / f"PerfectDark-Randomizer-{RELEASE}-{PLATFORM}"
    if out.exists():
        shutil.rmtree(out)
    (out / "data").mkdir(parents=True)
    (out / "licenses").mkdir()

    exe = out / game.name
    shutil.copy2(game, exe)
    run([a.mingw / "bin" / "strip.exe" if WINDOWS else "strip", exe])   # debug info: 17 MB and the build PC's paths
    if WINDOWS:
        add_windows_libs(exe, out, a.mingw)
    else:
        add_linux_libs(exe, out)
    shutil.copy2(ROOT / "LICENSE", out / "licenses" / "LICENSE-perfect-dark-port.txt")

    launcher = freeze(ROOT / "dist" / "_launcher-build")
    shutil.copy2(launcher, out / launcher.name)
    (out / "data" / "PUT YOUR ROM HERE.txt").write_text(
        "Copy your Perfect Dark US V1.1 ROM into this folder as pd.ntsc-final.z64\n", encoding="utf-8")
    commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT, capture_output=True, text=True).stdout
    (out / "build.txt").write_text(commit + ("-changed" if dirty.strip() else "") + "\n", encoding="ascii")   # release.py, updater.py
    (out / "START HERE.txt").write_text(START_HERE.format(launcher=launcher.name, release=RELEASE), encoding="utf-8")

    for f in out.rglob("*"):
        if f.suffix.lower() in (".z64", ".n64", ".v64", ".rom", ".eep", ".bin"):
            raise SystemExit(f"refusing to package: {f.name} doesn't belong in it")
    archive = shutil.make_archive(str(out), "zip" if WINDOWS else "gztar", root_dir=out.parent, base_dir=out.name)
    print(f"\n{archive}  ({Path(archive).stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
