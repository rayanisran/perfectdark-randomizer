"""Anywhere-mode hiding spots, from the game's own level data.

    python -m randomizer.survey.spots [--export randomizer/data/spots.json]

Input: build/propdump/spots-<stage>-<0|1|2>.txt, written by the game itself on
each difficulty (PD_RANDO=1 PD_RANDO_SPOTDUMP=<1|2|3> pd.x86_64.exe
--boot-stage 0x<stage>, see src/game/rando.c spotDump): which doors are locked
depends on it. Same idea as the GoldenEye randomizer's spots:

  pad     dead ends of the guards' route network: corners and the far ends of
          side rooms, never the middle of a route
  inside  breakable crates, bins and barrels (boxsanity): the item drops when it breaks
  guard   ordinary armed enemies (filler only: a script may take one away)

Every spot is on the route network that starts where the player starts. The
routes cross doors; a door that needs a key makes every spot behind it need
that key (its lock bits are matched to the level's key items by the
generator; bits no key item has mean a script unlocks it), and spots behind
a door only a script opens ("script") only ever get filler. Each spot's locks
are listed per difficulty; a crate or guard isn't listed where it doesn't exist.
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
OBJFLAG_CANNOT_ACTIVATE = 0x02000000          # a door you can't open by hand
OBJFLAG2_LOCKS = 0x08000000 | 0x10000000      # LOCKEDFRONT | LOCKEDBACK: a script opens it
DIFFS = ("agent", "special", "perfect")
EXCLUDE = {"agent": 0x10, "special": 0x20, "perfect": 0x40}
SPAWN_ONLY = {"agent": 0x00000001, "special": 0x00000002, "perfect": 0x00000004}   # see chrdiffs below
CONTAINER = re.compile(r"CRATE|BARREL|WASTEBIN|LAB_CONTAINER")
MIN_START_DISTANCE = 600.0     # keep spots out of the spawn area
DOOR_MARGIN = 80.0             # a route crosses a door when it goes through it or passes this close to its edge
TEAM_ALLY, TEAM_NONCOMBAT = 0x10, 0x80

# Levels with no hiding spots of their own in Anywhere mode (
# nothing in The Duel; WAR! may hold items).
NO_SPOTS = {"duel"}

# Pads with no floor under them (rando.c PD_RANDO_PADCHECK): nothing there can be picked up.
BAD_PADS = {("villa", 194), ("infiltration", 1185), ("rescue", 1185), ("escape", 1185), ("maiansos", 1185)}


def parse(stage, diff):
    out = dict(start=None, pads={}, waypoints={}, doors=[], objects=[], chrs=[])
    for line in open(DUMP / f"spots-{stage:02x}-{DIFFS.index(diff)}.txt", encoding="latin1"):
        a = line.split()
        if not a:
            continue
        if a[0] == "S":
            out["start"] = (tuple(map(int, a[1:4])), int(a[4]))
        elif a[0] == "P":
            out["pads"].setdefault(int(a[1]), {}).update(pos=tuple(map(int, a[2:5])), room=int(a[5]), lift=int(a[6]))
        elif a[0] == "N":
            v = list(map(float, a[2:8]))
            out["pads"].setdefault(int(a[1]), {}).update(normal=v[:3], up=v[3:], size=list(map(int, a[8:12])))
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


def crosses(door, a, b):
    """Does the straight route from a to b go through the door on this pad? A door
    lies in the plane of its pad's up and look; its position may be a corner."""
    n, up = door["normal"], door["up"]
    look = [n[1] * up[2] - n[2] * up[1], n[2] * up[0] - n[0] * up[2], n[0] * up[1] - n[1] * up[0]]
    dot = lambda p, axis: sum((p[i] - door["pos"][i]) * axis[i] for i in range(3))
    da, db = dot(a, n), dot(b, n)
    if da * db > 0 and min(abs(da), abs(db)) > DOOR_MARGIN / 2:
        return False
    t = 0.5 if abs(da - db) < 1 else max(0.0, min(1.0, da / (da - db)))
    p = [a[i] + t * (b[i] - a[i]) for i in range(3)]
    for axis, lo, hi in ((up, *door["size"][:2]), (look, *door["size"][2:])):
        if not lo - DOOR_MARGIN < dot(p, axis) < hi + DOOR_MARGIN:
            return False
    return True


def door_lock(d):
    """None (open), "script" or the key bits it needs."""
    if d["flags2"] & OBJFLAG2_LOCKS or d["flags"] & OBJFLAG_CANNOT_ACTIVATE:
        return "script"
    return d["keyflags"] or None


def route_needs(lv):
    """{waypoint: frozenset of locks crossed} on the cheapest route from the start
    (fewest locks). A "script" lock may be crossed: the generator only puts
    filler (never a needed item) behind one, since a script may never open it."""
    pads, wps = lv["pads"], lv["waypoints"]
    locked = [(pads[d["pad"]], door_lock(d)) for d in lv["doors"] if d["pad"] in pads and door_lock(d) is not None]

    def edge_locks(a, b):
        pa, pb = pads[wps[a]["pad"]]["pos"], pads[wps[b]["pad"]]["pos"]
        return frozenset(lock for pad, lock in locked if crosses(pad, pa, pb))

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
    """The level's spots, each with its locks per difficulty."""
    out, stats = dict(pads=[], inside=[], guards=[]), {}
    for diff in DIFFS:
        r = find_on(lv_key, diff)
        stats = stats or r["stats"]
        for kind, name in (("pads", "pad"), ("inside", "idx"), ("guards", "idx")):
            have = {s[name]: s for s in out[kind]}
            for s in r[kind]:
                locks = s.pop("locks")
                if s[name] not in have:
                    have[s[name]] = s
                    s["locks"] = {}
                    out[kind].append(s)
                have[s[name]]["locks"][diff] = locks
    out["stats"] = stats
    return out


def find_on(lv_key, diff):
    lv_def = levels.BY_KEY[lv_key]
    lv = parse(lv_def.stage, diff)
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
        if (lv_key, wps[w]["pad"]) in BAD_PADS:
            continue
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
        if o["flags2"] & EXCLUDE[diff]:
            continue
        out["inside"].append(dict(idx=o["idx"], model=model.replace("MODEL_", "").lower(), room=o["rooms"][0],
                                  locks=sorted(locks, key=str)))

    for c in lv["chrs"]:
        if diff not in chr_diffs(c) or not c["live"] or not c["armed"] or c["team"] & (TEAM_ALLY | TEAM_NONCOMBAT) or not c["rooms"]:
            continue
        pos = pads[c["pad"]]["pos"] if c["pad"] in pads else start_pos
        locks = room_needs(c["rooms"][0], pos)
        if locks is None:
            continue
        out["guards"].append(dict(chrnum=c["chrnum"], idx=c["idx"], body=c["body"], room=c["rooms"][0],
                                  locks=sorted(locks, key=str)))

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
        locked = sum(1 for p in r["pads"] if any(p["locks"].values()))
        print(f"{lv.key:13} pads {len(r['pads']):3} ({locked} behind keys)  inside {len(r['inside']):3}  "
              f"guards {len(r['guards']):3}  | routes {s.get('reached', 0)}/{s.get('waypoints', 0)} "
              f"doors {s.get('doors', 0)} keyed {s.get('keyed')} script {s.get('scripted')}")
    if a.export:
        Path(a.export).write_text(json.dumps(data, indent=1), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
