"""N64 ROM for a flash cart or an emulator: the randomizer's base ROM (the
original game built from the decompilation with the randomizer compiled in, see
randomizer/n64/build_base.sh) plus a seed.

    python -m randomizer.n64rom --base pd-rando-base.z64 --out run.z64 --race CODE
    python -m randomizer.n64rom --base ... --out ... [the options of randomizer.generate]

The seed goes into the ROM's last 64 KB (src/game/rando.c, RANDO_ROM), outside
what the boot checksum covers. Progress is kept in the game's own 16K EEPROM.
"""

import argparse
import hashlib
import struct
import sys
from pathlib import Path

from . import generate as gen

ROM_SIZE = 0x2000000
RANDO_ROM = 0x1FF0000      # rando.c RANDO_ROM
SEED_OFF = 0x40            # rando.c RANDO_ROM_SEED
MAX_ITEMS = 256            # rando.c N64_MAX_ITEMS
MAX_PLACES = 256           # rando.c N64_MAX_PLACES
FLAG_TIMER, FLAG_LOG, FLAG_BOOT, FLAG_FOUND, FLAG_LIST = 1, 2, 4, 8, 16
BASE_NAME = "pd-rando-base.z64"
BASE_VERSION = 3           # bump when rando.c or game.patch change: older base ROMs are refused
STAMP_OFF = ROM_SIZE - 16  # build_base.sh's mark: "PDRB", u32 BASE_VERSION

# A new agent starts with these (rando.c randoDefaultSettings has the same order).
CONTROL_STYLES = ["1.1", "1.2", "1.3", "1.4", "2.1", "2.2", "2.3", "2.4"]
SCREENS = ["Full", "Wide", "Cinema"]
N64_DEFAULTS = {
    "control": "1.2", "screen": "Wide", "ratio_16_9": False, "hires": False,
    "look_reverse": True, "auto_aim": True, "aim_toggle": False, "sight": True, "look_ahead": False,
    "ammo": True, "head_roll": False, "gun_function": True, "show_target": True, "zoom_range": True,
}


def saved_settings(prefs):
    """The launcher's saved N64 settings. Saved before r3: head roll and the
    full screen were the defaults then, not a choice."""
    d = dict(prefs.get("n64_settings") or {})
    if d and prefs.get("n64_settings_v", 1) < 2:
        if d.get("screen") == "Full":
            del d["screen"]
        if d.get("head_roll") is True:
            del d["head_roll"]
    return d


def settings_bytes(d=None):
    """"S", control style, u16 on/off bits."""
    d = {**N64_DEFAULTS, **(d or {})}
    on = [not d["look_reverse"], d["auto_aim"], d["aim_toggle"], d["sight"], d["look_ahead"], d["ammo"],
          d["head_roll"], d["gun_function"], d["show_target"], d["zoom_range"], True,   # mission time
          d["screen"] == "Wide", d["screen"] == "Cinema", d["ratio_16_9"], d["hires"]]
    style = CONTROL_STYLES.index(d["control"]) if d["control"] in CONTROL_STYLES else 0
    return b"S" + bytes([style]) + struct.pack(">H", sum(1 << i for i, v in enumerate(on) if v))


def find_base(root):
    """The base ROM where build_base.sh puts it, or next to the game's data."""
    for p in (root / "randomizer" / "n64" / "build" / BASE_NAME, root / "data" / BASE_NAME):
        if p.exists():
            return p
    return None


def cic6105_crc(rom):
    """The boot checksum pair the CIC-6105 checks (1 MB from 0x1000)."""
    m = 0xFFFFFFFF
    t1 = t2 = t3 = t4 = t5 = t6 = 0xDF26F436
    for i in range(0x1000, 0x101000, 4):
        d = int.from_bytes(rom[i:i + 4], "big")
        if (t6 + d) & m < t6:
            t4 = (t4 + 1) & m
        t6 = (t6 + d) & m
        t3 ^= d
        r = ((d << (d & 0x1F)) | (d >> (32 - (d & 0x1F)))) & m if d & 0x1F else d
        t5 = (t5 + r) & m
        t2 = t2 ^ r if t2 > d else t2 ^ t6 ^ d
        k = 0x750 + (i & 0xFF)
        t1 = (t1 + (int.from_bytes(rom[k:k + 4], "big") ^ d)) & m
    return t6 ^ t4 ^ t3, t5 ^ t2 ^ t1


def check_base(base):
    """Why `base` can't be used, or None."""
    if base[:4] != b"\x80\x37\x12\x40":
        return "not a big-endian N64 ROM (.z64)"
    if len(base) != ROM_SIZE:
        return f"{len(base) / 0x100000:.0f} MB, the base ROM is 32 MB"
    mark = base[STAMP_OFF:STAMP_OFF + 4]
    if base[RANDO_ROM:STAMP_OFF].strip(b"\xff") != b"" or mark not in (b"PDRB", b"\xff" * 4):
        return "its last 64 KB aren't free: this isn't the randomizer's base ROM (the original game's ROM won't do)"
    made = int.from_bytes(base[STAMP_OFF + 4:STAMP_OFF + 8], "big") if mark == b"PDRB" else 0
    if made != BASE_VERSION:
        return (f"this base ROM is from {'an older' if made < BASE_VERSION else 'a newer'} version of the randomizer: "
                "build it again with this version's randomizer/n64/build_base.sh (see the README)")
    return None


def stamp(path):
    """build_base.sh: marks a fresh base ROM with the version it was built from."""
    with open(path, "r+b") as f:
        f.seek(STAMP_OFF)
        f.write(b"PDRB" + struct.pack(">I", BASE_VERSION))


def patch(base, seed_blob, settings=None, timer=True, test=None, emulator=False):
    """Base ROM bytes + a packed seed -> the finished ROM. `settings`: the
    launcher's N64 settings (None = N64_DEFAULTS). `emulator`: the "ED" homebrew
    header that tells Mupen64Plus-based emulators about the 16K EEPROM (carts
    know it from Perfect Dark's own game ID). `test`: (stage, difficulty, flags)
    for a test ROM that boots into a level and logs."""
    bad = check_base(base)
    if bad:
        raise ValueError(bad)
    items, places = struct.unpack_from("<HH", seed_blob, 32)
    if items > MAX_ITEMS or places > MAX_PLACES or SEED_OFF + len(seed_blob) > STAMP_OFF - RANDO_ROM:
        raise ValueError(f"this seed is too big for the N64 ({items} items, {places} places)")
    stage, diff, flags = test or (0, 0, 0)
    flags |= FLAG_TIMER if timer else 0
    head = b"PDRN" + struct.pack(">IIBBH", len(seed_blob), flags, stage, diff, 0) + settings_bytes(settings)
    rom = bytearray(base)
    rom[RANDO_ROM:RANDO_ROM + SEED_OFF] = head.ljust(SEED_OFF, b"\0")
    rom[RANDO_ROM + SEED_OFF:RANDO_ROM + SEED_OFF + len(seed_blob)] = seed_blob
    if emulator:
        rom[0x3C:0x3E] = b"ED"
        rom[0x3F] = 0x20            # save type 2 = 16K EEPROM
    return bytes(rom)


def main(argv=None):
    ap = argparse.ArgumentParser(prog="randomizer.n64rom", description=__doc__.splitlines()[0])
    ap.add_argument("--base", required=True, help="the randomizer base ROM (randomizer/n64/build_base.sh)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--race", help="race code (sets seed and settings)")
    ap.add_argument("--seed", type=int)
    ap.add_argument("--difficulty", choices=gen.DIFFS, default="agent")
    ap.add_argument("--placement", choices=gen.PLACEMENTS, default="original")
    ap.add_argument("--goal", choices=gen.GOALS, default="letters")
    ap.add_argument("--emulator", action="store_true", help="header for Mupen64Plus-based emulators (saving)")
    ap.add_argument("--no-timer", action="store_true", help="don't show the run timer")
    a = ap.parse_args(argv)
    if a.race:
        seed, settings = gen.parse_race_code(a.race)
    else:
        seed = a.seed if a.seed is not None else gen.new_seed()
        settings = gen.Settings(difficulty=a.difficulty, placement=a.placement, goal=a.goal)
    res = gen.generate(seed, settings)
    rom = patch(Path(a.base).read_bytes(), gen.seed_bytes(res), timer=not a.no_timer, emulator=a.emulator)
    Path(a.out).write_bytes(rom)
    print(f"{a.out}: {res['code']}, sha1 {hashlib.sha1(rom).hexdigest()[:12]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
