"""Test mode: every mission open on every difficulty, every level mirrored,
with a throwaway seed. Your own seed and its save are set aside and put back
when the game closes.

    python -m randomizer.testmode [--mirror off|on|all]     ("Test mode.bat")
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

from . import generate as gen
from .launcher import exe_name, game_root

KEEP = ("seed.bin", "seed.json", "current.txt")


def main():
    ap = argparse.ArgumentParser(prog="randomizer.testmode")
    ap.add_argument("--mirror", choices=gen.MIRRORS, default="all")
    a = ap.parse_args()
    root = game_root()
    rando = root / "rando"
    aside = rando / "_your_seed"          # your seed while the test runs
    rando.mkdir(parents=True, exist_ok=True)
    if aside.exists():
        print("A test seems to be running already (rando/_your_seed exists). Close it first.")
        return 1
    before = set(p.name for p in rando.iterdir())
    aside.mkdir()
    for name in KEEP:
        if (rando / name).exists():
            shutil.copy2(rando / name, aside / name)
    try:
        res = gen.generate(gen.new_seed(), gen.Settings(mirror=a.mirror))
        gen.write(res, rando)
        env = dict(os.environ, PD_RANDO_ALLOPEN="1", PD_RANDO_TIMER="1")
        subprocess.run([str(root / exe_name()), "--log"], cwd=str(root), env=env)
    finally:
        for name in KEEP:                  # your seed back, the test seed's files gone
            if (aside / name).exists():
                shutil.copy2(aside / name, rando / name)
            elif (rando / name).exists():
                (rando / name).unlink()
        for p in rando.iterdir():
            if p.is_file() and p.name not in before and p.name not in KEEP:
                p.unlink()
        shutil.rmtree(aside, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
