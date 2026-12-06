"""Crash check for the N64 ROM: every level of a few seeds, booted straight in
under Mupen64Plus (Windows console build). Each run must enter the right level,
spawn every item placed there and reach five seconds of play with no emulator
error.

    python -m randomizer.n64.validate --base randomizer/n64/build/pd-rando-base.z64 \
        --emulator C:/path/mupen64plus/Release [--seeds 2] [--difficulty agent] [--levels villa,rescue]
        [--placement anywhere]

The test ROMs (n64rom.patch test=) boot into a level and log to the IS-Viewer
port, which Mupen64Plus prints as "IS64: ...". Normal ROMs do neither.
"""

import argparse
import concurrent.futures
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from .. import generate as gen, levels, n64rom

FRAMES = 3000          # past the intro and five seconds of play on every level
TIMEOUT = 300          # seconds of wall clock before a run counts as hung


def run_level(emu, rom_bytes, name):
    """One emulator run of level `name`: (ok, summary)."""
    with tempfile.TemporaryDirectory(prefix="pd-n64-", ignore_cleanup_errors=True) as work:
        rom = Path(work) / "test.z64"
        rom.write_bytes(rom_bytes)
        cmd = [str(emu / "mupen64plus-ui-console.exe"), "--configdir", work, "--datadir", str(emu),
               "--plugindir", str(emu), "--nosaveoptions", "--nospeedlimit", "--noosd", "--windowed",
               "--resolution", "320x240", "--emumode", "2", "--gfx", "mupen64plus-video-glide64mk2.dll",
               "--audio", "dummy", "--input", "mupen64plus-input-sdl.dll", "--rsp", "mupen64plus-rsp-hle.dll",
               "--set", f"Core[ScreenshotPath]={work}", "--set", f"Core[SaveSRAMPath]={work}",
               "--set", "Core[DisableExtraMem]=False", "--testshots", str(FRAMES), str(rom)]
        try:
            out = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=TIMEOUT).stdout
        except subprocess.TimeoutExpired:
            return False, f"hung (no frame {FRAMES} within {TIMEOUT} s)"
    log = [ln.split("IS64: ", 1)[1].strip() for ln in out.splitlines() if "IS64: " in ln]
    errors = [ln for ln in out.splitlines() if "Core Error" in ln and "config file" not in ln]
    entered = next((ln for ln in log if ln.startswith("--> Enter")), None)
    spawned = next((m for m in (re.search(r"(\d+) of (\d+) placed items spawned", ln) for ln in log) if m), None)
    check = next((ln for ln in log if ln.startswith("check:")), None)
    if errors:
        return False, errors[0]
    if entered is None:
        return False, "never entered the level"
    if not entered.startswith(f"--> Enter {name} ("):
        return False, "wrong level: " + entered
    if spawned is None or spawned.group(1) != spawned.group(2):
        return False, spawned.group(0) if spawned else "no items line"
    if check is None:
        return False, "didn't reach five seconds of play"
    if "Captured screenshot for frame" not in out:
        return False, f"no frame {FRAMES}"
    return True, f"{spawned.group(0)}, {check.split(', ', 1)[-1]}"


def main(argv=None):
    ap = argparse.ArgumentParser(prog="randomizer.n64.validate", description=__doc__.splitlines()[0])
    ap.add_argument("--base", required=True, help="the randomizer base ROM")
    ap.add_argument("--emulator", required=True, help="folder with mupen64plus-ui-console.exe and its plugins")
    ap.add_argument("--seeds", type=int, default=2)
    ap.add_argument("--first-seed", type=int, default=1)
    ap.add_argument("--difficulty", choices=gen.DIFFS, default="agent")
    ap.add_argument("--placement", choices=gen.PLACEMENTS, default="original")
    ap.add_argument("--levels", help="comma-separated level keys (default: all)")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args(argv)

    emu = Path(a.emulator)
    base = Path(a.base).read_bytes()
    if n64rom.cic6105_crc(base) != (int.from_bytes(base[16:20], "big"), int.from_bytes(base[20:24], "big")):
        raise SystemExit(f"{a.base}: wrong boot checksum, a console would hang on it")
    todo = [lv for lv in levels.ALL if not a.levels or lv.key in a.levels.split(",")]
    diff = min(gen.DIFFS.index(a.difficulty), 2)   # LTK and DLTK are played as Perfect Agent
    bad = total = 0
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for seed in range(a.first_seed, a.first_seed + a.seeds):
            res = gen.generate(seed, gen.Settings(difficulty=a.difficulty, placement=a.placement))
            blob = gen.seed_bytes(res)

            def run(lv):
                test = (lv.stage, diff, n64rom.FLAG_LOG | n64rom.FLAG_BOOT)
                return run_level(emu, n64rom.patch(base, blob, test=test, emulator=True), lv.name)

            for lv, (ok, summary) in zip(todo, pool.map(run, todo)):
                total += 1
                bad += not ok
                print(f"{'ok  ' if ok else 'FAIL'} {res['code']} {lv.key:14} {summary}", flush=True)
    print(f"\n{total - bad} of {total} level runs fine ({a.difficulty}, {a.placement})")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
