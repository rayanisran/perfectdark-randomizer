"""The numbers seed.bin needs from the game's source, in randomizer/data/gamedata.json.

    python -m randomizer.survey.consts

Run it again when src/include/constants.h or a solo setup changes.
"""

import json
import re
from functools import lru_cache
from pathlib import Path

from .. import levels

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().parents[1] / "data" / "gamedata.json"
KEEP = re.compile(r"(MODEL|WEAPON|AMMOTYPE|OBJFLAG\d?)_\w+$")


@lru_cache(None)
def constants():
    out = {}
    text = (ROOT / "src/include/constants.h").read_text(encoding="latin1")
    for line in text.splitlines():
        m = re.match(r"#define\s+(\w+)\s+(0x[0-9a-fA-F]+|\d+)\b", line)
        if m:
            out[m.group(1)] = int(m.group(2), 0)
    # enums (weapon numbers): members count up from 0 or an explicit "= n"
    for body in re.findall(r"\benum\s+\w*\s*\{(.*?)\}", text, re.S):
        n = 0
        for entry in re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S).split(","):
            entry = entry.strip()
            if not entry or entry.startswith("#"):
                continue
            m = re.match(r"(\w+)\s*(?:=\s*(\S+))?$", entry)
            if not m:
                continue
            if m.group(2):
                n = int(m.group(2), 0) if re.match(r"-?(0x[0-9a-fA-F]+|\d+)$", m.group(2)) else out.get(m.group(2), n)
            out.setdefault(m.group(1), n)
            n += 1
    return out


@lru_cache(None)
def weapon_models():
    """WEAPON_x -> most used pickup model across the solo setups (for loadout gadgets)."""
    counts = {}
    for lv in levels.ALL:
        text = (ROOT / f"src/setups/setup{lv.setup}.c").read_text(encoding="latin1")
        for m in re.finditer(r"weapon\(0x[0-9a-f]+,\s*(MODEL_\w+),[^\n]*WEAPON_(\w+)\)", text):
            counts.setdefault(m.group(2), {}).setdefault(m.group(1), 0)
            counts[m.group(2)][m.group(1)] += 1
    return {w: max(ms, key=ms.get) for w, ms in counts.items()}


def main():
    data = {"constants": {k: v for k, v in constants().items() if KEEP.match(k)}, "weapon_models": weapon_models()}
    OUT.write_text(json.dumps(data, indent=0, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    print(f"{OUT}: {len(data['constants'])} constants, {len(data['weapon_models'])} weapon models")


if __name__ == "__main__":
    main()
