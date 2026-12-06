"""seed.bin, read by src/game/rando.c. Little-endian.

  0  "PDRS"   4 u16 version   6 u8 difficulty (0 A, 1 SA, 2 PA, 3 LTK, 4 DLTK: Perfect Dark mode on PA)   7 u8 goal (0 letters, 1 all)
  8  u32 settings flags (generate.Settings.flags)   12 u32 seed lo   16 u32 seed hi
  20 u8 start stage[3]   23 u8 bonus count   24 (u8 bonus stage, u8 parent stage)[4]
  32 u16 item count   34 u16 placement count
  36 items, ITEM_BYTES each:
     0 u8 home stage (0xff: none)  1 u8 kind (0 item, 1 clearance, 2 letter)  2 u16 home cmd idx (0xffff: none)
     4 u8 arg (clearance: stage, letter: index)   5 u8 objtype   6 u8 weaponnum   7 u8 pad0
     8 u16 extrascale  10 s16 modelnum  12 s16 maxdamage  14 u16 pad1
     16 u32 flags  20 u32 flags2  24 u32 flags3  28 u32 extra (key: lockbits, crate: ammotype)
     32 char name[32] (pickup text)
  .. (optional) u8 start weapon count + u8 weapon numbers (given on every level entry, low ammo)
  .. (optional) u32 mirrored levels, one bit per solo stage index
  .. (optional) u8 extra lock count + 6 bytes each: u8 stage, u8 lock bit number, u16 door cmd idx, u16 key item
     (item kind 3 = such a key: arg = the locked stage; the game hands a real key over in that level)
  .. placements, 6 bytes each: u8 stage, u8 objtype the spot holds in the ROM (checked), u16 spot cmd idx, u16 item index
     (Anywhere spots: objtype 0xF0 pad / 0xF1 inside a crate / 0xF2 on a guard, see NEW_SPOTS)
"""

import re
import struct
from functools import lru_cache
from pathlib import Path

from . import levels
from .items import POOL

VERSION = 1
ITEM_BYTES = 64
ROOT = Path(__file__).resolve().parent.parent
POSITIONAL = 0x00004000 | 0x00008000          # OBJFLAG_ASSIGNEDTOCHR | OBJFLAG_INSIDEANOTHEROBJ
EXCLUDE2 = 0x10 | 0x20 | 0x40 | 0x80            # OBJFLAG2_EXCLUDE_A/SA/PA/PD
UNCOLLECTABLE = 0x00080000                      # see constants.h, checked at load below
# Pickup models for loadout gadgets (they have no setup object of their own)
GADGET_MODELS = {"EYESPY": "MODEL_CHREYESPY", "DOORDECODER": "MODEL_CHRDOORDECODER", "LASER": "MODEL_CHRLASER",
                 "NIGHTVISION": "MODEL_CHRNIGHTSIGHT", "IRSCANNER": "MODEL_CHRNIGHTSIGHT",
                 "CLOAKINGDEVICE": "MODEL_CHRCLOAKER", "NBOMB": "MODEL_CHRNBOMB", "DATAUPLINK": "MODEL_CHRDATATHIEF"}
# Spots that aren't an object of the original game (rando.c SPOT_*): u16 spot =
# pad number / the crate's command index / the guard's command index.
NEW_SPOTS = {"pad": 0xF0, "inside": 0xF1, "guard (any)": 0xF2}
OBJTYPES = {"stdobject": 0x03, "key": 0x04, "ammocrate": 0x07, "weapon": 0x08, "ammocratemulti": 0x14,
            "shield": 0x15}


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


def value(expr):
    expr = expr.strip()
    if not expr:
        return 0
    total = 0
    for part in expr.split("|"):
        part = part.strip()
        total |= int(part, 0) if re.match(r"-?(0x[0-9a-fA-F]+|\d+)$", part) else constants()[part]
    return total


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


def spec(item, world):
    """(objtype, weaponnum, extrascale, model, maxdamage, flags, flags2, flags3, extra)."""
    c = constants()
    if item.clearance or item.letter >= 0 or item.newlock:
        return (0x04, 0, 0x0080, c["MODEL_KEYCARD"], 1000, c["OBJFLAG_COLLECTABLE"], 0, 0, 0)
    if item.idx < 0:   # loadout gadget: no setup object of its own
        model = GADGET_MODELS.get(item.weapon) or weapon_models().get(item.weapon, "MODEL_CHRBRIEFCASE")
        return (0x08, c[f"WEAPON_{item.weapon}"], 0x0100, c[model], 1000, c["OBJFLAG_FALL"], 0, 0, 0)
    row = next(o for o in world[levels.BY_KEY[item.home].setup]["objects"] if o["idx"] == item.idx)
    a, kind = row["args"], row["kind"]
    flags = value(a[3]) & ~POSITIONAL & ~c["OBJFLAG_UNCOLLECTABLE"]
    flags2 = value(a[4]) & ~EXCLUDE2 & ~c["OBJFLAG2_INVISIBLE"]
    flags3 = value(a[5])
    extra, weaponnum, maxdamage = 0, 0, 1000
    if kind == "weapon":
        weaponnum = value(a[6])
    elif kind == "key":
        extra = value(a[6])
    elif kind == "ammocrate":
        maxdamage, extra = value(a[6]), value(a[7])
    elif kind in ("shield", "stdobject", "ammocratemulti"):
        maxdamage = value(a[6])
    if kind == "stdobject":
        flags |= c["OBJFLAG_COLLECTABLE"]
    return (OBJTYPES[kind], weaponnum, value(a[0]), value(a[1]), maxdamage, flags, flags2, flags3, extra)


def write(path, result, world):
    s = result["settings"]
    placement = result["placement"]
    used = []
    for it in placement.values():
        if it not in used:
            used.append(it)
    # home items of every level are listed too (placed elsewhere or left out),
    # so each level knows which of its own objects leave
    for it in POOL:
        if it.home and it.idx >= 0 and it not in used and it.home in result["enabled"]:
            used.append(it)
    index = {it.key: i for i, it in enumerate(used)}

    def stage(key):
        return levels.BY_KEY[key].stage if key else 0xFF

    out = bytearray()
    out += b"PDRS" + struct.pack("<HBB", VERSION, ("agent", "special", "perfect", "ltk", "dltk").index(s.difficulty),
                                 ("letters", "all").index(s.goal))
    out += struct.pack("<III", s.flags(), result["seed"] & 0xFFFFFFFF, result["seed"] >> 32)
    out += bytes(stage(k) for k in result["start"])
    parents = list(result["parents"].items())
    out += struct.pack("<B", len(parents))
    for i in range(4):
        b, p = parents[i] if i < len(parents) else (None, None)
        out += bytes((stage(b), stage(p)))
    out += struct.pack("<HH", len(used), len(placement))
    for it in used:
        objtype, weaponnum, scale, model, maxdamage, flags, flags2, flags3, extra = spec(it, world)
        kind = 1 if it.clearance else 2 if it.letter >= 0 else 3 if it.newlock else 0
        arg = stage(it.clearance) if it.clearance else it.letter if it.letter >= 0 \
            else stage(it.newlock) if it.newlock else 0
        name = it.label.encode("ascii", "replace")[:31]
        out += struct.pack("<BBHBBBBHhhHIIII32s", stage(it.home) if it.home else 0xFF, kind,
                           it.idx if it.idx >= 0 and it.home else 0xFFFF, arg, objtype, weaponnum, 0,
                           scale, model, maxdamage, 0, flags & 0xFFFFFFFF, flags2, flags3, extra & 0xFFFFFFFF, name)
    for spot, it in sorted(placement.items(), key=lambda kv: (levels.BY_KEY[kv[0].level].stage, kv[0].kind, kv[0].idx)):
        if spot.kind in NEW_SPOTS:   # Anywhere / boxsanity: the game adds a new object there
            out += struct.pack("<BBHH", stage(spot.level), NEW_SPOTS[spot.kind], spot.idx, index[it.key])
            continue
        row = next(o for o in world[levels.BY_KEY[spot.level].setup]["objects"] if o["idx"] == spot.idx)
        out += struct.pack("<BBHH", stage(spot.level), OBJTYPES[row["kind"]], spot.idx, index[it.key])
    # optional trailing section: start weapons (u8 count, u8 weapon numbers)
    c = constants()
    out += bytes([len(result.get("loadout", []))] + [c[f"WEAPON_{w}"] for w in result.get("loadout", [])])
    # optional: mirror mode, u32 one bit per solo stage index (levels.ALL order = SOLOSTAGEINDEX_*)
    out += struct.pack("<I", sum(1 << i for i, lv in enumerate(levels.ALL) if lv.key in result.get("mirrored", [])))
    # optional: extra locks, u8 count + (u8 stage, u8 lock bit number, u16 door cmd idx, u16 key item index)
    locks = result.get("locks", [])
    out += bytes([len(locks)])
    for lv, door, bit in locks:
        out += struct.pack("<BBHH", stage(lv), bit.bit_length() - 1, door, index[f"newkey_{lv}"])
    Path(path).write_bytes(bytes(out))
    return bytes(out)
