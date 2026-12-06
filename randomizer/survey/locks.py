"""Doors the "extra locks" setting may lock, per level.

    python -m randomizer.survey.locks [--export randomizer/data/locks.json]

From the game's own dump (build/propdump/spots-<stage>-<difficulty>.txt, see spots.py) and
the setup sources. A door qualifies when it is normally open to the player:
no key, no one-way lock, not deactivated or unusable, not a lift's door, not
one a script refers to (tagged), an ordinary sliding/swinging/vertical door,
on every difficulty, and on the guards' route network (so a lock there is
actually in the way). Characters open doors whatever their lock, so an ally
is never shut out; only the player needs the key.

Per level it also lists the lock bits already in use (doors and key items),
so a new lock gets a bit nothing else in the level opens.
"""

import argparse
import json
import re
from pathlib import Path

from .. import levels
from . import spots
from .survey import args, preprocess

ROOT = Path(__file__).resolve().parents[2]

OBJFLAG_DEACTIVATED = 0x00000020
OBJFLAG_CANNOT_ACTIVATE = 0x02000000
EXCLUDE_ANY = 0x10 | 0x20 | 0x40 | 0x80
LOCKS_ONEWAY = 0x08000000 | 0x10000000
DOOR_TYPES = {0, 4, 5}          # DOORTYPE_SLIDING, VERTICAL, SWINGING
RESERVED_BITS = 0x80000000      # the Skedar King's door (rando.c kingDoorsLock)


def commands(setup):
    """The props command list of a setup source, as the game indexes it."""
    lines = preprocess(open(ROOT / "src" / "setups" / f"setup{setup}.c", encoding="latin1").read())
    cmds, buf, inprops = [], "", False
    for l in lines:
        st = l.strip().split("//")[0].strip()
        if st.startswith("u32 props[]"):
            inprops = True
            continue
        if not inprops or not st:
            continue
        if st.startswith("endprops") or st == "};":
            break
        buf = (buf + " " + st).strip()
        if buf.count("(") > buf.count(")"):
            continue
        cmds.append(buf)
        buf = ""
    return cmds


def source_facts(setup):
    """(tagged command indices, lift door indices, {door idx: sibling idx})"""
    cmds = commands(setup)
    tagged, lift, sibling = set(), set(), {}
    for i, st in enumerate(cmds):
        m = re.match(r"tag\((\w+),\s*(-?\d+)\)", st)
        if m:
            tagged.add(i + int(m.group(2)))
        m = re.match(r"lift_door\((-?\d+),\s*(-?\d+)", st)
        if m:
            lift.add(i + int(m.group(1)))
            lift.add(i + int(m.group(2)))
        if st.startswith("door("):
            a = args(st)
            try:
                rel = int(a[17], 0)
            except (IndexError, ValueError):
                rel = 0
            if rel >= 0x80000000:
                rel -= 1 << 32
            if rel:
                sibling[i] = i + rel
    return tagged, lift, sibling


def find(lv_key):
    """Doors that qualify on every difficulty; bits used on any."""
    per = [find_on(lv_key, d) for d in spots.DIFFS]
    common = set.intersection(*({d["idx"] for d in r["doors"]} for r in per))
    used = 0
    for r in per:
        used |= r["used_bits"]
    return dict(doors=[d for d in per[0]["doors"] if d["idx"] in common], used_bits=used)


def find_on(lv_key, diff):
    lv_def = levels.BY_KEY[lv_key]
    lv = spots.parse(lv_def.stage, diff)
    if not lv["waypoints"] or not lv["start"]:
        return dict(doors=[], used_bits=0)
    tagged, lift, sibling = source_facts(lv_def.setup)
    pads, wps = lv["pads"], lv["waypoints"]
    best, _ = spots.route_needs(lv)

    def on_route(d):
        if d["pad"] not in pads:
            return False
        for w in best:
            for n in wps[w]["nb"]:
                if n not in best:
                    continue
                pa, pb = pads[wps[w]["pad"]]["pos"], pads[wps[n]["pad"]]["pos"]
                if spots.crosses(pads[d["pad"]], pa, pb):
                    return True
        return False

    used = RESERVED_BITS
    for d in lv["doors"]:
        used |= d["keyflags"]
    world = json.loads((ROOT / "randomizer" / "data" / "world.json").read_text(encoding="utf-8"))
    for o in world.get(lv_def.setup, {}).get("objects", []):
        if o["kind"] == "key":
            try:
                used |= int(o["args"][6], 0)
            except ValueError:
                pass

    doors = {d["idx"]: d for d in lv["doors"]}
    ok = []
    for d in lv["doors"]:
        i = d["idx"]
        if d["keyflags"] or d["flags2"] & (LOCKS_ONEWAY | EXCLUDE_ANY) \
                or d["flags"] & (OBJFLAG_DEACTIVATED | OBJFLAG_CANNOT_ACTIVATE) \
                or d["doortype"] not in DOOR_TYPES or i in tagged or i in lift or not on_route(d):
            continue
        sib = sibling.get(i)
        if sib is not None and (sib not in doors or sib in tagged or sib in lift or doors[sib]["keyflags"]
                                or doors[sib]["flags2"] & LOCKS_ONEWAY):
            continue      # a double door whose other half isn't an ordinary one
        if sib is not None and sib < i and any(c["idx"] == sib for c in ok):
            continue      # the pair is listed once, by its first half
        ok.append(dict(idx=i, sibling=sib, room=d["rooms"][0] if d["rooms"] else -1))
    return dict(doors=ok, used_bits=used)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--export")
    a = ap.parse_args()
    data = {}
    for lv in levels.ALL:
        r = find(lv.key)
        data[lv.setup] = r
        free = 31 - bin(r["used_bits"] & 0x7FFFFFFF).count("1")
        print(f"{lv.key:13} lockable doors {len(r['doors']):3}  free lock bits {free}")
    if a.export:
        Path(a.export).write_text(json.dumps(data, indent=1), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
