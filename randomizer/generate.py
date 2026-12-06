"""Generate a Perfect Dark seed (port of the GoldenEye randomizer's generator).

    python -m randomizer.generate [--seed N] [--difficulty agent|special|perfect|ltk|dltk]
                                  [--placement original|anywhere] [--goal letters|all]
                                  [--no-bonus] [--ammo-crates] [--race CODE] [--out data/rando]

Writes <out>/seed.bin (read by the game, randomizer/seedfile.py), seed.json and
<out>/spoiler-<code>.txt. Every seed is played through on paper before it is
written: the run must be able to beat every level and the goal from nothing.

Placement is an "assumed fill": progression items are placed one at a time,
each only where it could be reached while assuming every item still unplaced
is already owned, so circular locks are impossible by construction.
"""

import argparse
import collections
import hashlib
import json
import secrets
from dataclasses import dataclass, field
from pathlib import Path

from . import levels, logic
from .items import EXPLOSIVE, GOAL_WORD, POOL, PLAIN_START, Item, SPOT_CATS, DIFF_OF, WORLD
from .rng import SeedRNG

LOGIC_VERSION = 7             # bump whenever generation can change for the same code
DIFFS = ("agent", "special", "perfect", "ltk", "dltk")
DIFF_CHARS = "ASPLD"
DIFF_LABELS = {"agent": "Agent", "special": "Special Agent", "perfect": "Perfect Agent", "ltk": "LTK", "dltk": "DLTK"}


def world_diff(difficulty):
    """LTK and DLTK are the game's "Perfect Dark" difficulty with fixed sliders
    (rando.c): Perfect Agent's objects and objectives, so its items and logic."""
    return "perfect" if difficulty in ("ltk", "dltk") else difficulty
PLACEMENTS = ("anywhere", "original")   # race-code bit 11
PLACEMENT_LABELS = {"anywhere": "Anywhere", "original": "Original locations only"}
GOALS = ("letters", "all")               # race-code bit 12
GOAL_LABELS = {"letters": f"Find the {GOAL_WORD} letters", "all": "Beat every level"}
TIERS = ("easy", "normal", "advanced")   # race-code bits 1-2, as in the GoldenEye randomizer
CARRIERS = ("greyer", "same")            # race-code bit 10: index 0 is the default
CARRIER_LABELS = {"greyer": "Slightly greyer", "same": "Look the same"}
MIRRORS = ("off", "on", "all")           # race-code bits 13-14
MIRROR_LABELS = {"off": "Off", "on": "50% of levels", "all": "Every level"}
MIRROR_SHARE = 0.5                       # "on": each level's chance of being one of the mirrored ones
# Ammo in a gun a guard drops (race-code bits 15-19): 0 = the game's own amount
# (default), 1-30 = that many rounds, 31 = random (1 to twice the game's amount).
DROP_AMMO = 0
DROP_AMMO_RANDOM = 31
DROP_AMMO_RANGE = range(1, 31)
START_LEVELS = 3
# Start weapons (same rule as the GoldenEye randomizer): 1-2 light guns, low ammo.
LIGHT_WEAPONS = ["FALCON2", "FALCON2_SILENCER", "MAGSEC4", "CMP150", "CYCLONE"]
MIN_SPHERES = 4               # progression has to unfold in steps
MIN_LEVELS = 10               # letters goal: a seed has you visit at least this many levels
LETTER_CROWD = 0.35           # each letter already in a level makes another there this much likelier
ORIGINAL_SAME_LEVEL_WEIGHT = 0.04
SAME_LEVEL_WEIGHT = 0.3       # Anywhere: ~1-3% of items land on their own level
# Anywhere: how likely each kind of spot is per spot (the floor spots are the
# main ones; crates only with boxsanity; any guard only carries filler).
KIND_WEIGHT = {"pad": 1.0, "inside": 0.6, "guard (any)": 0.4}
NEW_KINDS = set(KIND_WEIGHT)   # spots that are not an original item location
SPOTS = Path(__file__).resolve().parent / "data" / "spots.json"
LOCKS = Path(__file__).resolve().parent / "data" / "locks.json"
NEW_LOCKS_MAX = 10
MAX_TRIES = 2000
CHAIN = [lv.key for lv in levels.CHAIN]
BONUS = [lv.key for lv in levels.BONUS]
GOAL = levels.GOAL
LETTER_KEYS = [it.key for it in POOL if it.letter >= 0]
CHECK_WORDS = ["Joanna", "Carrington", "Elvis", "Cassandra", "Trent", "Velvet", "Jonathan", "Mr Blonde",
               "Skedar", "Maian", "dataDyne", "Falcon", "Laptop", "Farsight", "Mauler", "Phoenix", "Reaper",
               "Slayer", "Callisto", "Dragon", "Cyclone", "Magsec", "CamSpy", "Uplink", "Villa", "Chicago",
               "Area 51", "Pelagic", "Hoverbike", "Shrine", "Grimshaw", "Foster"]


class GenerationError(Exception):
    pass


@dataclass(frozen=True)
class Settings:
    """The GoldenEye randomizer's settings, with the same defaults and the same place
    in race codes, plus Perfect Dark's own."""
    difficulty: str = "agent"
    bonus: bool = True
    tier: str = "easy"
    containers: bool = False
    show_handover: bool = False     # announce carried items when a level starts
    new_locks: int = 0
    glow_items: bool = True
    carriers: str = "greyer"
    placement: str = "original"     # the main mode
    goal: str = "letters"
    mirror: str = "off"
    drop_ammo: int = DROP_AMMO
    armor_respawn: bool = False
    jp_armor: bool = False
    jp_autoaim: bool = False
    ammo_crates: bool = False       # PD option (off by default): ammo crates join the shuffle
    keep_ammo: bool = False         # a level you don't beat gives back the ammo you came in with

    def flags(self):
        return (1 if self.bonus else 0) | (TIERS.index(self.tier) << 1) | (8 if self.containers else 0) | \
               (16 if self.show_handover else 0) | (self.new_locks << 5) | \
               (0 if self.glow_items else 512) | ((0 if self.carriers == "greyer" else 1) << 10) | \
               (PLACEMENTS.index(self.placement) << 11) | (GOALS.index(self.goal) << 12) | \
               (("off", "on", "all").index(self.mirror) << 13) | ((self.drop_ammo & 31) << 15) | \
               (1 << 20 if self.armor_respawn else 0) | (1 << 21 if self.jp_armor else 0) | \
               (1 << 22 if self.jp_autoaim else 0) | (1 << 23 if self.ammo_crates else 0) | \
               (1 << 24 if self.keep_ammo else 0)


# ------------------------------------------------------------------ race codes

def _b36(n):
    digits = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    out = ""
    while True:
        n, r = divmod(n, 36)
        out = digits[r] + out
        if n == 0:
            return out


def fingerprint():
    """The data the generator works from, whatever line endings the files have."""
    return hashlib.sha256(b"".join(Path(p).read_bytes().replace(b"\r\n", b"\n") for p in (WORLD, SPOTS, LOCKS))).hexdigest()


def version_tag():
    return f"{LOGIC_VERSION}-{fingerprint()[:4]}"


def race_code(seed, settings):
    return f"{version_tag()}-{DIFF_CHARS[DIFFS.index(settings.difficulty)]}{settings.flags():X}-{_b36(seed)}"


def parse_race_code(code):
    parts = code.strip().upper().split("-")
    if len(parts) != 4:
        raise ValueError("a race code looks like 1-52DA-A1-2F4KXQ9")
    tag = f"{parts[0]}-{parts[1]}"
    if tag.lower() != version_tag().lower():
        raise ValueError(f"this code is for randomizer version {tag}, this copy is {version_tag().upper()}")
    d, flags = parts[2][0], int(parts[2][1:] or "0", 16)
    if flags >> 25:
        raise ValueError("this code has settings this copy doesn't know: both racers need the same version")
    if d not in DIFF_CHARS or (flags >> 1) & 3 == 3 or (flags >> 13) & 3 == 3:
        raise ValueError("this code has settings this copy doesn't know: both racers need the same version")
    s = Settings(difficulty=DIFFS[DIFF_CHARS.index(d)], bonus=bool(flags & 1), tier=TIERS[(flags >> 1) & 3],
                 containers=bool(flags & 8), show_handover=bool(flags & 16),
                 new_locks=(flags >> 5) & 15, glow_items=not flags & 512,
                 carriers=("greyer", "same")[(flags >> 10) & 1], placement=PLACEMENTS[(flags >> 11) & 1],
                 goal=GOALS[(flags >> 12) & 1], mirror=("off", "on", "all")[(flags >> 13) & 3],
                 drop_ammo=(flags >> 15) & 31, armor_respawn=bool(flags >> 20 & 1),
                 jp_armor=bool(flags >> 21 & 1), jp_autoaim=bool(flags >> 22 & 1), ammo_crates=bool(flags >> 23 & 1),
                 keep_ammo=bool(flags >> 24 & 1))
    return int(parts[3], 36), s


def check_words(blob):
    h = hashlib.sha256(blob).digest()
    return " ".join(CHECK_WORDS[b % len(CHECK_WORDS)] for b in h[:4])


# ------------------------------------------------------------------ spots

@dataclass(frozen=True)
class Spot:
    level: str
    kind: str          # level / inside object / objective object / guard / guard (script) / handover (ally)
    idx: int           # props command index of the original object
    note: str
    skip: tuple = ()   # gate items of its level this spot is NOT behind
    needs: tuple = ()  # extra requirements of this spot (logic.SPOT_NEEDS)
    okind: str = ""    # setup kind of the object originally there (weapon, key, shield...)
    oweapon: str = ""  # the original item's weapon name (DISGUISE41, CROSSBOW, KEYCARD45...)
    filler: bool = False   # only filler goes here (a script may keep it out of reach, or take it away)

    @property
    def guardlike(self):
        return self.kind in ("guard", "guard (script)", "handover (ally)", "guard (any)")


# Spots a level script fills by tag (a guard it picks, an ally's handover).
# Shuffled like any spot ("items you can collect should be
# randomized too, like the stewardess uniform"): the game runtime gives the new
# item a fresh tag and points the script's handover at it (rando.c).
SCRIPT_CATS = {"guard (script)", "handover (ally)"}
FIXED_CATS = set()     # nothing pinned any more

# Real guns. A script guard who fights with his item (Mr Blonde's DY357, G5's
# crossbow, Defense's Devastator) gets a gun; one who just carries it (a
# keycard, the stewardess uniform) gets anything but a gun, body armor or a crate.
GUNS = PLAIN_START | {"LASER"}


def original_spots(pool, diff, enabled, settings):
    """Every original place of a pooled item that has one on this difficulty
    (start items have none: they take other items' places)."""
    world = json.load(open(WORLD, encoding="utf-8"))
    d = {v: k for k, v in DIFF_OF.items()}[diff]
    spots, own = [], {}
    for it in pool:
        if it.idx < 0 or not it.home or it.home not in enabled:
            continue
        setup = levels.BY_KEY[it.home].setup
        row = next(o for o in world[setup]["objects"] if o["idx"] == it.idx)
        cat = row["cat"].get(d)
        if cat is None and settings.jp_armor and row["kind"] == "shield":
            cat = next((c for c in row["cat"].values() if c in SPOT_CATS), None)   # on every difficulty
        if cat not in SPOT_CATS:
            continue
        if it.ammo_crate and not settings.ammo_crates:
            continue
        place = (it.home, it.idx)
        if diff in logic.SHUT_SPOTS.get(place, ()):
            continue
        sp = Spot(it.home, cat, it.idx, f"where {it.label} is in the original game",
                  tuple(logic.SKIP_GATES.get(place, ())), logic.spot_needs(*place, diff), row["kind"],
                  oweapon=row["item"], filler=place in logic.FILLER_SPOTS)
        spots.append(sp)
        own[it.key] = sp
    return spots, own


def key_items(level):
    """[(lock bits, item key)] for the key items of a level."""
    world = json.load(open(WORLD, encoding="utf-8"))
    setup = levels.BY_KEY[level].setup
    by_idx = {it.idx: it.key for it in POOL if it.home == level}
    out = []
    for o in world.get(setup, {}).get("objects", []):
        if o["kind"] == "key" and o["idx"] in by_idx:
            try:
                bits = int(o["args"][6], 0)
            except ValueError:
                continue
            if bits:
                out.append((bits, by_idx[o["idx"]]))
    return out


def lock_needs(level, locks):
    """Items a spot behind these door locks needs, or None when a script opens
    one of them (then the spot only gets filler)."""
    keys = key_items(level)
    needs = set()
    for lock in locks:
        if lock == "script":
            return None
        one = [k for bits, k in keys if bits & lock == lock]
        if one:
            needs.add(sorted(one)[0])
            continue
        cover = [(bits, k) for bits, k in keys if bits & lock]
        if not cover or (sum(b for b, _ in cover) & lock) != lock:
            return None          # no key item opens it: the level's script does
        needs |= {k for _, k in cover}
    return tuple(sorted(needs))


def new_spots(diff, enabled, settings, kinds):
    """Hiding spots from randomizer/data/spots.json (randomizer/survey/spots.py)."""
    data = json.loads(SPOTS.read_text(encoding="utf-8"))
    out = []
    for lv in enabled:
        d = data.get(levels.BY_KEY[lv].setup, {})
        if "pad" in kinds:
            for s in d.get("pads", []):
                needs = lock_needs(lv, s["locks"][diff])
                out.append(Spot(lv, "pad", s["pad"], f"on the floor in room {s['room']} (pad {s['pad']})",
                                needs=needs or (), filler=needs is None))
        if "inside" in kinds:
            for s in d.get("inside", []):
                if diff in s["locks"]:       # it exists on this difficulty
                    needs = lock_needs(lv, s["locks"][diff])
                    out.append(Spot(lv, "inside", s["idx"], f"inside a {s['model'].replace('_', ' ')} (#{s['idx']})",
                                    needs=needs or (), filler=needs is None))
        if "guard (any)" in kinds:
            for s in d.get("guards", []):
                if diff in s["locks"]:
                    needs = lock_needs(lv, s["locks"][diff])
                    out.append(Spot(lv, "guard (any)", s["idx"], f"carried by a guard (character {s['chrnum']})",
                                    needs=needs or (), filler=True))
    return out


# ------------------------------------------------------------------ logic

class World:
    def __init__(self, diff, enabled, start, bonus_parent, goal, extra_gates=None, tier="easy"):
        self.diff, self.enabled, self.goal = diff, enabled, goal
        self.base = {logic.TRICK} if tier == "advanced" else set()   # Advanced: every known trick
        self.start, self.bonus_parent = set(start), bonus_parent
        extra = extra_gates or {}
        # an extra lock's key gates its whole level, like a keycard (as in the GoldenEye randomizer)
        self.req = {lv: logic.requirements(lv, diff) | set(extra.get(lv, ())) for lv in enabled}
        self.gates = {lv: logic.gates(lv, diff) | set(extra.get(lv, ())) for lv in enabled}
        self.nobeat = frozenset()

    def goal_met(self, caps, beaten):
        if self.goal == "letters":
            return all(k in caps for k in LETTER_KEYS)
        return all(lv in beaten for lv in self.enabled if lv != GOAL)

    def progress(self, caps):
        """Levels unlocked and beaten with capabilities `caps`. Skedar Ruins is
        playable like any level, but beating it (the King) needs the goal."""
        beaten = set()
        while True:
            unlocked = self.unlocked(beaten, caps)
            new = {lv for lv in unlocked - beaten - self.nobeat if logic.satisfied(self.req[lv], caps)
                   and (lv != GOAL or self.goal_met(caps, beaten))}
            if not new:
                return unlocked, beaten
            beaten |= new

    def unlocked(self, beaten, caps):
        out = set(self.start)
        for lv in beaten:
            if lv in CHAIN and lv != CHAIN[-1]:
                out.add(CHAIN[CHAIN.index(lv) + 1])
        for bonus, parent in self.bonus_parent.items():
            if parent in beaten:
                out.add(bonus)
        out |= {lv for lv in self.enabled if f"clear_{lv}" in caps}
        return out & set(self.enabled)

    def reachable(self, spot, caps, unlocked):
        gates = self.gates[spot.level] - set(spot.skip)
        return spot.level in unlocked and logic.satisfied(gates, caps) and logic.satisfied(spot.needs, caps)

    def sweep(self, start_caps, placement):
        caps, got, spheres = set(start_caps) | self.base, set(), []
        while True:
            unlocked, beaten = self.progress(caps)
            step = [it for spot, it in placement.items() if it.key not in got and self.reachable(spot, caps, unlocked)]
            if not step:
                return caps, beaten, spheres
            spheres.append([it.key for it in step])
            for it in step:
                got.add(it.key)
                caps |= set(it.capabilities())

    def levels_to_visit(self, placement, prog_keys):
        def wins(p):
            return GOAL in self.sweep(set(), p)[1]
        need = {s: it for s, it in placement.items() if it.key in prog_keys}
        for spot, it in sorted(need.items(), key=lambda kv: kv[1].key):
            trial = {k: v for k, v in need.items() if k != spot}
            if wins(trial):
                need = trial
        for lv in sorted(self.enabled):
            self.nobeat = self.nobeat | {lv}
            if lv == GOAL or not wins(need):
                self.nobeat = self.nobeat - {lv}
        beaten = self.sweep(set(), need)[1]
        self.nobeat = frozenset()
        return {s.level for s in need} | beaten | {GOAL}


# ------------------------------------------------------------------ generation

def pick_new_locks(seed, settings, enabled, room=NEW_LOCKS_MAX):
    """Extra locks: up to `new_locks` normally open doors get locked, one per
    level, spread over random levels (randomizer/data/locks.json). Each gets a
    key, "the <Level> key", shuffled like any item; the lock gates its level.
    Never more than `room`: the keys need places to lie in.
    From its own random stream: the same seed and count lock the same doors.
    Returns ([(level, door cmd idx, lock bit)], [key items])."""
    count = min(settings.new_locks, room)
    if count <= 0:
        return [], []
    data = json.loads(LOCKS.read_text(encoding="utf-8"))
    rng = SeedRNG(seed ^ 0x4C4F434B53)
    eligible = [lv for lv in enabled if data.get(levels.BY_KEY[lv].setup, {}).get("doors")]
    chosen = rng.sample(eligible, min(count, len(eligible)))
    locks, keys = [], []
    for lv in sorted(chosen, key=lambda k: levels.BY_KEY[k].stage):
        d = data[levels.BY_KEY[lv].setup]
        door = rng.choice(d["doors"])
        bit = next(1 << b for b in range(31) if not d["used_bits"] & (1 << b))
        locks.append((lv, door["idx"], bit))
        keys.append(Item(f"newkey_{lv}", f"the {levels.BY_KEY[lv].name} key", lv, "NEWKEY",
                         diffs=frozenset(DIFF_OF.values()), progression=True, kind_hint="key", newlock=lv))
    return locks, keys


def pick_mirrored(seed, settings, enabled):
    """Mirror mode: which levels are mirrored, every time they're entered. From
    its own random stream, so turning it on doesn't move any item."""
    if settings.mirror == "all":
        return list(enabled)
    if settings.mirror != "on":
        return []
    rng = SeedRNG(seed ^ 0x4D4952524F52)
    return [lv for lv in enabled if rng.random() < MIRROR_SHARE]


def pick_start(rng, enabled):
    bonus = [b for b in BONUS if b in enabled]
    parents = {b: rng.choice([lv for lv in CHAIN if lv != GOAL]) for b in bonus}

    def neighbours(a, b):
        if a in CHAIN and b in CHAIN:
            return abs(CHAIN.index(a) - CHAIN.index(b)) == 1
        if a in parents and parents[a] == b or b in parents and parents[b] == a:
            return True
        return a in bonus and b in bonus

    pool = [lv for lv in enabled if lv != GOAL]
    for _ in range(1000):
        pick = rng.sample(pool, START_LEVELS)
        if not any(neighbours(a, b) for i, a in enumerate(pick) for b in pick[i + 1:]):
            return pick, parents
    raise GenerationError("no valid start levels")


def allowed(item, spot, own, prog_keys):
    if spot.filler and item.key in prog_keys:
        return False      # a needed item only goes where it's sure to be reachable
    if item.key in spot.needs:
        return False      # never behind itself
    if item.clearance == spot.level or item.newlock == spot.level:
        return False      # a level's clearance (or new lock's key) inside it could never open it
    if spot.guardlike and not can_guard(item, spot):
        return False      # a guard wields a weapon (only in place of one) and carries the rest
    if own.get(item.key) == spot and item.key in prog_keys:
        return False      # a needed item never stays where it was
    return True


def is_weapon_object(item):
    """Items the game spawns as a weapon object (a guard would wield it)."""
    if item.weapon in ("CLEARANCE", "LETTER", "NEWKEY"):
        return False          # spawned as keys
    return item.kind_hint == "weapon" or item.idx < 0   # loadout gadgets spawn as weapons


def can_guard(item, spot=None):
    if item.weapon in ("AMMO CRATE",):
        return False
    if spot is None:
        return True
    if spot.kind == "handover (ally)":
        return True                         # handed to Joanna: anything goes
    if spot.kind == "guard (script)":
        if spot.oweapon in GUNS:
            return item.weapon in GUNS      # he fights with it
        return item.weapon not in GUNS and item.weapon not in EXPLOSIVE and item.kind_hint != "shield"
    if spot.kind == "guard (any)":
        return not is_weapon_object(item)   # his hands are full: he carries it, like a keycard
    return is_weapon_object(item) == (spot.okind == "weapon")


def weight(item, spot, anywhere=False):
    if anywhere:
        w = KIND_WEIGHT.get(spot.kind, 1.0)
        return w * SAME_LEVEL_WEIGHT if spot.level == item.home else w
    w = 4.0 if spot.guardlike else 1.0
    return w * ORIGINAL_SAME_LEVEL_WEIGHT if spot.level == item.home else w


def generate(seed, settings):
    diff = world_diff(settings.difficulty)
    rng = SeedRNG(seed)
    enabled = CHAIN + (BONUS if settings.bonus else [])

    pool = [it for it in POOL if (not it.home or it.home in enabled)
            and (diff in it.diffs or (settings.jp_armor and it.weapon == "BODY ARMOR"))
            and (it.letter < 0 or settings.goal == "letters") and (not it.ammo_crate or settings.ammo_crates)
            and diff not in logic.SHUT_SPOTS.get((it.home, it.idx), ())]
    needed = logic.required_capabilities(diff, enabled) | {it.key for it in pool if it.clearance or it.letter >= 0}
    must = [it for it in pool if it.key in needed]      # needed as this very object
    shared = sorted(c for c in needed if not any(c in it.capabilities() for it in must))
    providers = {c: [it for it in pool if c in it.capabilities()] for c in shared}
    for cap, its in providers.items():
        if not its:
            raise GenerationError(f"nothing provides {cap}")

    all_spots, own = original_spots(pool, diff, enabled, settings)
    anywhere = settings.placement == "anywhere"
    kinds = ({"pad", "guard (any)"} if anywhere else set()) | ({"inside"} if settings.containers else set())
    all_spots += new_spots(diff, enabled, settings, kinds)
    # Extra locks: as many as there are sure places for their keys. Perfect Agent
    # with original locations only has room for two or three, plus some when there are no letters.
    room = sum(not s.filler for s in all_spots) - (len(must) - START_LEVELS + len(shared))
    locks, lock_keys = pick_new_locks(seed, settings, enabled, room)
    pool += lock_keys
    must += lock_keys
    extra_gates = {it.newlock: [it.key] for it in lock_keys}
    fixed = {own[it.key]: it for it in pool if it.key in own and own[it.key].kind in FIXED_CATS}
    all_spots = [s for s in all_spots if s not in fixed]
    fixed_keys = {it.key for it in fixed.values()}
    for attempt in range(MAX_TRIES):
        # a capability many items give (any explosive, any data uplink...) needs
        # one of them placed by the logic; the others go wherever, as spares
        prog = list(must)
        for cap in shared:
            if not any(cap in it.capabilities() for it in prog):
                prog.append(rng.choice(providers[cap]))
        prog_keys = {it.key for it in prog}
        filler = [it for it in pool if it.key not in prog_keys and it.key not in fixed_keys]
        start, parents = pick_start(rng, enabled)
        state = World(diff, enabled, start, parents, settings.goal, extra_gates, settings.tier)
        placement = dict(fixed)
        order = [it for it in prog if it.clearance not in start and it.key not in fixed_keys]
        rng.shuffle(order)

        def room_without(item):
            caps = set().union(*(set(o.capabilities()) for o in prog if o is not item))
            caps, _, _ = state.sweep(caps, {})
            opened, _ = state.progress(caps)
            return sum(1 for s in all_spots if state.reachable(s, caps, opened))
        order.sort(key=room_without, reverse=True)
        order.sort(key=lambda it: it.letter >= 0)
        letters_in = collections.Counter()
        caps0, _, _ = state.sweep(set(), {})
        open0, _ = state.progress(caps0)
        opening = {s for s in all_spots if state.reachable(s, caps0, open0)}
        try:
            while order:
                item = order.pop()
                assumed = set().union(*(set(o.capabilities()) for o in order)) if order else set()
                caps, _, _ = state.sweep(assumed, placement)
                unlocked, _ = state.progress(caps)
                free = [s for s in all_spots if s not in placement and allowed(item, s, own, prog_keys)
                        and state.reachable(s, caps, unlocked)]
                if not free:
                    raise GenerationError(f"no room for {item.key}")
                spot = rng.weighted(free, [weight(item, s, anywhere) * (0.1 if s in opening else 1.0)
                                           * (LETTER_CROWD ** letters_in[s.level] if item.letter >= 0 else 1.0)
                                           for s in free])
                placement[spot] = item
                if item.letter >= 0:
                    letters_in[spot.level] += 1
        except GenerationError as e:
            FAILS[str(e)] += 1
            continue

        caps, beaten, spheres = state.sweep(set(), placement)
        if set(enabled) - beaten:
            FAILS["unbeatable"] += 1
            continue
        if len(spheres) < MIN_SPHERES:
            FAILS["too flat"] += 1
            continue

        rest = [s for s in all_spots if s not in placement]
        rng.shuffle(filler)
        # ammo crates first (when they're on, they ARE the shuffle: the option
        # must not just pull in more guns), then one of each gadget; body armor,
        # guns and spare gadgets share what's left, as in the GoldenEye randomizer
        # (health never comes back on its own, so a run needs some armor)
        have, rank = {it.weapon for it in prog}, {}
        for it in filler:
            spare = it.weapon == "BODY ARMOR" or it.weapon in GUNS or it.weapon in have
            rank[it.key] = 0 if it.weapon == "AMMO CRATE" else 2 if spare else 1
            have.add(it.weapon)
        filler.sort(key=lambda it: rank[it.key])
        left_out = []
        for item in filler:
            free = [s for s in rest if allowed(item, s, own, prog_keys)]
            if not anywhere and any(s.kind not in NEW_KINDS for s in free):
                # original locations: those all get an item; crates (boxsanity) take the extra ones
                free = [s for s in free if s.kind not in NEW_KINDS]
            if not free:
                left_out.append(item)
                continue
            spot = rng.weighted(free, [weight(item, s, anywhere) for s in free])
            placement[spot] = item
            rest.remove(spot)
        _, _, collected = state.sweep(set(), placement)
        if sum(len(step) for step in collected) < len(placement):
            FAILS["unreachable item"] += 1
            continue
        if settings.goal == "letters" and len(state.levels_to_visit(placement, prog_keys)) < MIN_LEVELS:
            FAILS["too short"] += 1
            continue
        loadout = rng.sample(LIGHT_WEAPONS, 1 + rng.below(2))
        return dict(seed=seed, code=race_code(seed, settings), settings=settings, start=start, parents=parents,
                    placement=placement, left_out=left_out, spheres=spheres, enabled=enabled,
                    loadout=loadout, mirrored=pick_mirrored(seed, settings, enabled), locks=locks,
                    attempts=attempt + 1)
    raise GenerationError("could not build a balanced seed")


FAILS = collections.Counter()


# ------------------------------------------------------------------ output

def seed_json(result):
    """What the game will need: per level, each original spot (cmd idx) -> the
    item that goes there (home level + cmd idx, or intro gadget). Binary format
    comes with the runtime."""
    s = result["settings"]
    out = {"code": result["code"], "difficulty": s.difficulty, "goal": s.goal, "start": result["start"],
           "bonus_parents": result["parents"], "spots": []}
    for spot, it in sorted(result["placement"].items(), key=lambda kv: (kv[0].level, kv[0].idx)):
        out["spots"].append({"level": spot.level, "idx": spot.idx, "item": it.key, "weapon": it.weapon,
                             "home": it.home, "home_idx": it.idx})
    return out


def spoiler(result):
    s = result["settings"]
    lines = [f"Perfect Dark randomizer  {result['code']}", "",
             f"Difficulty: {s.difficulty}   Placement: {s.placement}   Goal: {s.goal}",
             f"Start levels: {', '.join(levels.BY_KEY[l].name for l in result['start'])}",
             f"Start weapons: {', '.join(result['loadout'])}",
             "Mirrored levels: " + (", ".join(levels.BY_KEY[l].name for l in result["mirrored"]) or "none"),
             "Extra locks in: " + (", ".join(levels.BY_KEY[l].name for l, _, _ in result.get("locks", [])) or "none"),
             "Special missions open after: " + ", ".join(f"{levels.BY_KEY[b].name} <- {levels.BY_KEY[p].name}"
                                                       for b, p in result["parents"].items()), ""]
    by_level = collections.defaultdict(list)
    for spot, it in result["placement"].items():
        by_level[spot.level].append((spot, it))
    for lv in result["enabled"]:
        lines.append(f"== {levels.BY_KEY[lv].name}")
        for spot, it in sorted(by_level[lv], key=lambda kv: kv[0].idx):
            lines.append(f"   {it.label:40} {spot.note}")
        lines.append("")
    lines.append("Playthrough (spheres):")
    for i, sph in enumerate(result["spheres"], 1):
        lines.append(f"  {i}: " + ", ".join(sph))
    return "\n".join(lines) + "\n"


def describe(settings):
    """The settings in one line, for the launcher's current-seed box."""
    s = settings
    onoff = lambda b: "on" if b else "off"
    return (f"{DIFF_LABELS[s.difficulty]}, "
            f"logic {s.tier}, item locations: {PLACEMENT_LABELS[s.placement].lower()}, "
            f"ammo crates {onoff(s.ammo_crates)}, crates/barrels {onoff(s.containers)}, "
            f"mirror mode: {MIRROR_LABELS[s.mirror].lower()}, "
            f"extra locks {s.new_locks}, glowing items {onoff(s.glow_items)}, announce carried items {onoff(s.show_handover)}, "
            f"guards carrying items: {CARRIER_LABELS[s.carriers].lower()}, "
            f"ammo in dropped guns: {'normal' if not s.drop_ammo else 'random' if s.drop_ammo == DROP_AMMO_RANDOM else s.drop_ammo}, "
            + ("body armors respawn, " if s.armor_respawn else "")
            + ("ammo comes back if a level isn't beaten, " if s.keep_ammo else "")
            + ("JP body armors, " if s.jp_armor else "") + ("JP auto-aim, " if s.jp_autoaim else "") +
            f"special missions {onoff(s.bonus)}, "
            f"goal: {GOAL_LABELS[s.goal][:1].lower()}{GOAL_LABELS[s.goal][1:]}")


def seed_bytes(result):
    from . import seedfile
    return seedfile.pack(result, json.load(open(WORLD, encoding="utf-8")))


def write(result, out):
    """seed.bin (read by the game), seed.json, the spoiler and current.txt
    (race code + check words, for the launcher). Returns (seed bytes, words)."""
    from . import seedfile
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    world = json.load(open(WORLD, encoding="utf-8"))
    blob = seedfile.write(out / "seed.bin", result, world)
    words = check_words(blob)
    (out / "seed.json").write_text(json.dumps(seed_json(result), indent=1), encoding="utf-8")
    (out / f"spoiler-{result['code']}.txt").write_text(spoiler(result), encoding="utf-8", newline="\n")
    (out / "current.txt").write_text(f"{result['code']}\n{words}\n", encoding="utf-8", newline="\n")
    return blob, words


def new_seed():
    return secrets.randbits(40)


def main(argv=None):
    ap = argparse.ArgumentParser(prog="randomizer.generate")
    ap.add_argument("--seed", type=int)
    ap.add_argument("--difficulty", choices=DIFFS, default="agent")
    ap.add_argument("--placement", choices=PLACEMENTS, default="original")
    ap.add_argument("--goal", choices=GOALS, default="letters")
    ap.add_argument("--no-bonus", action="store_true")
    ap.add_argument("--ammo-crates", action="store_true")
    ap.add_argument("--containers", action="store_true", help="boxsanity: also hide items inside crates and barrels")
    ap.add_argument("--mirror", choices=MIRRORS, default="off", help="on: about half the levels; all: every level")
    ap.add_argument("--new-locks", type=int, default=0, help="extra locks on normally open doors (0-10)")
    ap.add_argument("--drop-ammo", default="normal", help="ammo in a gun a guard drops: normal, random or 1-30")
    ap.add_argument("--keep-ammo", action="store_true", help="a level you don't beat gives back the ammo you came in with")
    ap.add_argument("--armor-respawn", action="store_true", help="body armors lie there again on every visit")
    ap.add_argument("--jp-armor", action="store_true", help="every body armor on every difficulty (Japanese version)")
    ap.add_argument("--jp-autoaim", action="store_true", help="the Japanese version's stronger auto-aim")
    ap.add_argument("--race")
    ap.add_argument("--out", default="build/rando")   # the game reads <its folder>/rando
    a = ap.parse_args(argv)
    if a.race:
        seed, settings = parse_race_code(a.race)
    else:
        seed = a.seed if a.seed is not None else new_seed()
        settings = Settings(difficulty=a.difficulty, placement=a.placement, goal=a.goal,
                            bonus=not a.no_bonus, ammo_crates=a.ammo_crates, containers=a.containers, mirror=a.mirror,
                            new_locks=min(max(a.new_locks, 0), NEW_LOCKS_MAX), keep_ammo=a.keep_ammo,
                            armor_respawn=a.armor_respawn, jp_armor=a.jp_armor, jp_autoaim=a.jp_autoaim,
                            drop_ammo=DROP_AMMO if a.drop_ammo == "normal" else DROP_AMMO_RANDOM
                            if a.drop_ammo == "random" else min(max(int(a.drop_ammo), 1), 30))
    result = generate(seed, settings)
    _, words = write(result, a.out)
    print(f"{result['code']}  ({words})  attempts {result['attempts']}")


if __name__ == "__main__":
    main()
