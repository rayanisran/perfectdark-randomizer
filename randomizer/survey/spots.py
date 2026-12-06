"""Anywhere-mode hiding spots, from the game's own level data.

    python -m randomizer.survey.spots [--export randomizer/data/spots.json]

Input: build/propdump/spots-<stage>.txt, written by the game itself
(PD_RANDO=1 PD_RANDO_SPOTDUMP=1 pd.x86_64.exe --boot-stage 0x<stage>, see
src/game/rando.c spotDump). Same idea as the GoldenEye randomizer's spots:

  pad     dead ends of the guards' route network: corners and the far ends of
          side rooms, never the middle of a route
  inside  breakable crates, bins and barrels (boxsanity): the item drops when it breaks
  guard   ordinary armed enemies (filler only: a script may take one away)

Every spot is on the route network that starts where the player starts. The
routes cross doors; a door that needs a key makes every spot behind it need
that key (its lock bits are matched to the level's key items by the
generator; bits no key item has mean a script unlocks it), and spots behind
a door only a script opens ("script") only ever get filler.
"""

import argparse
import collections
import json
import math
import re
from pathlib import Path

from .. import levels, seedfile

ROOT = Path(__file__).resolve().parents[2]
DUMP = ROOT / "build" / "propdump"

OBJFLAG_INVINCIBLE = 0x00020000
OBJFLAG2_IMMUNETOGUNFIRE = 0x00004000
OBJFLAG2_LOCKS = 0x08000000 | 0x10000000      # LOCKEDFRONT | LOCKEDBACK: a script opens it
EXCLUDE = {"agent": 0x10, "special": 0x20, "perfect": 0x40}
SPAWN_ONLY = {"agent": 0x00000001, "special": 0x00000002, "perfect": 0x00000004}   # see chrdiffs below
CONTAINER = re.compile(r"CRATE|BARREL|WASTEBIN|LAB_CONTAINER")
MIN_START_DISTANCE = 600.0     # keep spots out of the spawn area
DOOR_NEAR = 160.0              # a route passes a door when it runs this close to the door's position
TEAM_ALLY, TEAM_NONCOMBAT = 0x10, 0x80

# Levels with no hiding spots of their own in Anywhere mode (
# nothing in The Duel; WAR! may hold items).
NO_SPOTS = {"duel"}


def parse(stage):
    out = dict(start=None, pads={}, waypoints={}, doors=[], objects=[], chrs=[])
    for line in open(DUMP / f"spots-{stage:02x}.txt", encoding="latin1"):
        a = line.split()
        if not a:
            continue
        if a[0] == "S":
            out["start"] = (tuple(map(int, a[1:4])), int(a[4]))
        elif a[0] == "P":
            out["pads"][int(a[1])] = dict(pos=tuple(map(int, a[2:5])), room=int(a[5]), lift=int(a[6]))
        elif a[0] == "W":
            out["waypoints"][int(a[1])] = dict(pad=int(a[2]), nb=[int(x) & 0x3FFFFFFF for x in a[3:]])
        elif a[0] == "D":
            out["doors"].append(dict(idx=int(a[1]), pad=int(a[2]), keyflags=int(a[3], 16), flags=int(a[4], 16),
                                     flags2=int(a[5], 16), doortype=int(a[7]), rooms=[int(x) for x in a[8:]]))
        elif a[0] == "O":
            out["objects"].append(dict(idx=int(a[1]), type=int(a[2]), model=int(a[3]), pad=int(a[4]),
                                       flags=int(a[5], 16), flags2=int(a[6], 16), live=a[9] == "1",
                                       rooms=[int(x) for x in a[10:]]))
        elif a[0] == "C":
            out["chrs"].append(dict(idx=int(a[1]), chrnum=int(a[2]), pad=int(a[3]), body=int(a[4]),
                                    spawnflags=int(a[6], 16), flags=int(a[7], 16), team=int(a[9]),
                                    live=a[10] == "1", armed=a[11] == "1", rooms=[int(x) for x in a[12:]]))
    return out


def seg_dist(p, a, b):
    """Distance from p to segment ab, on the floor plane (x, z)."""
    px, pz, ax, az, bx, bz = p[0], p[2], a[0], a[2], b[0], b[2]
    dx, dz = bx - ax, bz - az
    L = dx * dx + dz * dz
    t = 0.0 if L == 0 else max(0.0, min(1.0, ((px - ax) * dx + (pz - az) * dz) / L))
    return math.hypot(px - (ax + t * dx), pz - (az + t * dz))


def door_lock(d):
    """None (open), "script" or the key bits it needs."""
    if d["flags2"] & OBJFLAG2_LOCKS:
        return "script"
    return d["keyflags"] or None


def route_needs(lv):
    """{waypoint: frozenset of locks crossed} on the cheapest route from the start
    (fewest locks). A "script" lock may be crossed: the generator only puts
    filler (never a needed item) behind one, since a script may never open it."""
    pads, wps = lv["pads"], lv["waypoints"]
    doorpos = [(d, pads[d["pad"]]["pos"]) for d in lv["doors"] if d["pad"] in pads]

    def edge_locks(a, b):
        pa, pb = pads[wps[a]["pad"]], pads[wps[b]["pad"]]
        locks = set()
        for d, pos in doorpos:
            if abs(pos[1] - (pa["pos"][1] + pb["pos"][1]) / 2) > 300:
                continue
            if seg_dist(pos, pa["pos"], pb["pos"]) < DOOR_NEAR:
                lock = door_lock(d)
                if lock is not None:
                    locks.add(lock)
        return frozenset(locks)

    # start: the nearest waypoint to where the player stands
    (sx, sy, sz), _ = lv["start"]
    start = min(wps, key=lambda w: math.dist(pads[wps[w]["pad"]]["pos"], (sx, sy, sz)))
    best = {start: frozenset()}
    queue = collections.deque([start])
    while queue:
        w = queue.popleft()
        for n in wps[w]["nb"]:
            if n not in wps:
                continue
            locks = best[w] | edge_locks(w, n)
            old = best.get(n)
            if old is None or (locks < old) or (len(locks) < len(old) and "script" not in locks):
                best[n] = locks
                queue.append(n)
    return best, start


def chr_diffs(c):
    """Difficulties a character exists on (setup spawn flags), like the survey's carriers."""
    only = c["spawnflags"] & 0x7
    return [d for d, bit in SPAWN_ONLY.items() if not only or only & bit]


def find(lv_key):
    lv_def = levels.BY_KEY[lv_key]
    lv = parse(lv_def.stage)
    if lv_key in NO_SPOTS or not lv["waypoints"] or not lv["start"]:
        return dict(pads=[], inside=[], guards=[], stats={})
    pads, wps = lv["pads"], lv["waypoints"]
    best, start = route_needs(lv)
    start_pos = lv["start"][0]
    names = {v: k for k, v in seedfile.constants().items() if k.startswith("MODEL_")}

    by_room = collections.defaultdict(list)          # room -> reached waypoints
    for w in best:
        by_room[pads[wps[w]["pad"]]["room"]].append(w)

    def room_needs(room, pos):
        """Locks to reach a thing standing in `room` at `pos`: those of the nearest reached waypoint there."""
        cands = by_room.get(room)
        if not cands:
            return None
        w = min(cands, key=lambda c: math.dist(pads[wps[c]["pad"]]["pos"], pos))
        return best[w]

    out = dict(pads=[], inside=[], guards=[])
    for w, locks in best.items():
        nb = [n for n in wps[w]["nb"] if n in wps]
        pad = pads[wps[w]["pad"]]
        if len(set(nb)) != 1 or pad["lift"] or math.dist(pad["pos"], start_pos) < MIN_START_DISTANCE:
            continue
        out["pads"].append(dict(pad=wps[w]["pad"], room=pad["room"], locks=sorted(locks, key=str)))

    for o in lv["objects"]:
        model = names.get(o["model"], "")
        if o["type"] != 3 or not CONTAINER.search(model) or o["flags"] & OBJFLAG_INVINCIBLE \
                or o["flags2"] & OBJFLAG2_IMMUNETOGUNFIRE or not o["live"] or not o["rooms"]:
            continue
        pos = pads[o["pad"]]["pos"] if o["pad"] in pads else start_pos
        locks = room_needs(o["rooms"][0], pos)
        if locks is None or math.dist(pos, start_pos) < MIN_START_DISTANCE:
            continue
        diffs = [d for d, bit in EXCLUDE.items() if not o["flags2"] & bit]
        out["inside"].append(dict(idx=o["idx"], model=model.replace("MODEL_", "").lower(), room=o["rooms"][0],
                                  diffs=diffs, locks=sorted(locks, key=str)))

    for c in lv["chrs"]:
        if not c["live"] or not c["armed"] or c["team"] & (TEAM_ALLY | TEAM_NONCOMBAT) or not c["rooms"]:
            continue
        pos = pads[c["pad"]]["pos"] if c["pad"] in pads else start_pos
        locks = room_needs(c["rooms"][0], pos)
        if locks is None:
            continue
        out["guards"].append(dict(chrnum=c["chrnum"], idx=c["idx"], body=c["body"], room=c["rooms"][0],
                                  diffs=chr_diffs(c), locks=sorted(locks, key=str)))

    out["stats"] = dict(waypoints=len(wps), reached=len(best), doors=len(lv["doors"]),
                        keyed=sorted({hex(d["keyflags"]) for d in lv["doors"] if d["keyflags"]}),
                        scripted=sum(1 for d in lv["doors"] if d["flags2"] & OBJFLAG2_LOCKS))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--export")
    a = ap.parse_args()
    data = {}
    for lv in levels.ALL:
        r = find(lv.key)
        data[lv.setup] = {k: v for k, v in r.items() if k != "stats"}
        s = r.get("stats", {})
        locked = sum(1 for p in r["pads"] if p["locks"])
        print(f"{lv.key:13} pads {len(r['pads']):3} ({locked} behind keys)  inside {len(r['inside']):3}  "
              f"guards {len(r['guards']):3}  | routes {s.get('reached', 0)}/{s.get('waypoints', 0)} "
              f"doors {s.get('doors', 0)} keyed {s.get('keyed')} script {s.get('scripted')}")
    if a.export:
        Path(a.export).write_text(json.dumps(data, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
