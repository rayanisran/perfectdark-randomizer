"""The item pool, built from data/world.json (randomizer/survey/survey.py --export).

Every original spot's item, plus the gadgets levels used to hand you at the
start, becomes one Item:
  idx    props command index in its home level's setup (a spot or a start item)
  intro  the level's intro_weapon entry (start loadout with no setup object)

Plain start guns are not items (guards drop guns anyway; same rule as the
GoldenEye randomizer). Items give capabilities to the logic (logic.py): most
gadgets are checked by TYPE by the game, so every data uplink gives
"data_uplink"; objective items checked as "this object" give their own key.
"""

import json
import os
from dataclasses import dataclass

from . import levels

WORLD = os.path.join(os.path.dirname(__file__), "data", "world.json")

DIFF_OF = {"A": "agent", "SA": "special", "PA": "perfect"}
SPOT_CATS = {"level", "inside object", "objective object", "guard", "guard (script)", "handover (ally)"}

# Weapon type -> capability (the game checks these by type).
TYPE_CAPS = {
    "DATAUPLINK": "data_uplink", "EYESPY": "camspy", "ECMMINE": "ecm_mines",
    "DOORDECODER": "door_decoder", "XRAYSCANNER": "xray_scanner", "COMMSRIDER": "comms_rider",
    "EXPLOSIVES": "explosives", "AUTOSURGEON": "autosurgeon", "TRACERBUG": "tracer_bug",
    "LASER": "laser", "BACKUPDISK": "backup_disk", "TARGETAMPLIFIER": "target_amplifier",
    "SKEDARBOMB": "skedar_bomb",
    # needed by type: G5 (remote mine), Air Force One (timed mine), Deep Sea PA (Farsight)
    "REMOTEMINE": "remote_mine", "TIMEDMINE": "timed_mine", "FARSIGHT": "farsight",
}
# Weapons that blow things up, big or small: Extraction's office wall, Chicago's
# dumpster, Rescue's hangar wall. The Dragon (proximity self-destruct), the Super Dragon (grenade
# launcher) and the Phoenix (explosive shells) do it with their second function.
EXPLOSIVE = {"GRENADE", "REMOTEMINE", "TIMEDMINE", "PROXIMITYMINE", "ROCKETLAUNCHER", "DEVASTATOR", "SLAYER",
             "DRAGON", "SUPERDRAGON", "PHOENIX"}

# (setup, cmd idx) -> (key, label): objective items the game checks as "this object",
# and keys/keycards (gates).
KEY_ITEMS = {
    ("ame", 391): ("defection_necklace", "Cassandra's keycode necklace"),
    ("ear", 265): ("investigation_k7", "the K7 Avenger prototype"),
    ("ear", 443): ("investigation_irspecs", "the IR specs prototype"),
    ("ear", 446): ("investigation_shieldtech", "the shield tech prototype"),
    ("ark", 328): ("extraction_keycard", "the Extraction keycard"),
    ("eld", 543): ("villa_keycard", "the Villa basement keycard"),
    ("pete", 95): ("chicago_remote_mine", "the drop point remote mine"),
    ("pete", 106): ("chicago_reprogrammer", "the taxi reprogrammer"),
    ("depo", 39): ("g5_keycard_1", "G5 keycard 1 of 2"),
    ("depo", 52): ("g5_keycard_2", "G5 keycard 2 of 2"),
    ("depo", 140): ("g5_backup", "Dr. Caroll's backup disk"),
    ("lue", 102): ("infiltration_keycard", "the hangar lift keycard"),
    ("lip", 164): ("rescue_labcoat", "the lab technician disguise"),
    ("lip", 349): ("rescue_medlab_keycard", "the medlab 2 keycard"),
    ("lip", 352): ("rescue_keycard", "the operating room keycard"),
    ("cave", 159): ("airbase_suitcase", "the equipment suitcase"),
    ("cave", 164): ("airbase_uniform", "the stewardess uniform"),
    ("cave", 346): ("airbase_flightplans", "the flight plans"),
    ("rit", 124): ("af1_keycard", "the Air Force One lift keycard"),
    ("rit", 290): ("af1_equipment", "Jo's equipment case"),
    ("azt", 115): ("medical_scanner", "the President's medical scanner"),
    ("dam", 397): ("pelagic_research_1", "research data 1 of 3"),
    ("dam", 400): ("pelagic_research_2", "research data 2 of 3"),
    ("dam", 403): ("pelagic_research_3", "research data 3 of 3"),
    ("imp", 247): ("defense_rcp120", "the RCP-120 prototype"),
    ("lee", 140): ("attackship_necklace", "De Vries' necklace"),
}

# Plain guns from intros/start loadouts: not items.
PLAIN_START = {"FALCON2", "FALCON2_SILENCER", "FALCON2_SCOPE", "CMP150", "MAGSEC4", "MAULER", "PHOENIX",
               "DY357MAGNUM", "DY357LX", "CYCLONE", "CALLISTO", "DRAGON", "K7AVENGER", "AR34",
               "SUPERDRAGON", "SHOTGUN", "REAPER", "SNIPERRIFLE", "FARSIGHT", "DEVASTATOR",
               "ROCKETLAUNCHER", "SLAYER", "COMBATKNIFE", "CROSSBOW", "TRANQUILIZER", "LAPTOPGUN",
               "RCP120", "PSYCHOSISGUN"}

LABELS = {
    "DATAUPLINK": "a data uplink", "EYESPY": "a CamSpy", "ECMMINE": "ECM mines", "DOORDECODER": "the door decoder",
    "XRAYSCANNER": "an X-ray scanner", "IRSCANNER": "an IR scanner", "NIGHTVISION": "night vision",
    "HORIZONSCANNER": "a horizon scanner", "RTRACKER": "an R-Tracker", "CLOAKINGDEVICE": "a cloaking device",
    "COMBATBOOST": "combat boosts", "COMMSRIDER": "the comms rider", "EXPLOSIVES": "the explosive",
    "AUTOSURGEON": "the alien medpack", "TRACERBUG": "the tracer bug", "LASER": "the laser",
    "BACKUPDISK": "Dr. Caroll's backup", "TARGETAMPLIFIER": "the target amplifiers", "SKEDARBOMB": "the Skedar bomb",
    "BODY ARMOR": "a shield", "AMMO CRATE": "an ammo crate", "REMOTEMINE": "remote mines",
    "TIMEDMINE": "timed mines", "PROXIMITYMINE": "proximity mines", "GRENADE": "grenades", "NBOMB": "N-bombs",
    "FALCON2": "a Falcon 2", "FALCON2_SILENCER": "a Falcon 2 (silencer)", "FALCON2_SCOPE": "a Falcon 2 (scope)",
    "AR34": "an AR34", "CMP150": "a CMP150", "CROSSBOW": "a Crossbow", "CYCLONE": "a Cyclone",
    "DEVASTATOR": "a Devastator", "DRAGON": "a Dragon", "DY357LX": "a DY357-LX", "DY357MAGNUM": "a DY357 Magnum",
    "FARSIGHT": "a FarSight XR-20", "LAPTOPGUN": "a Laptop Gun", "MAULER": "a Mauler", "PHOENIX": "a Phoenix",
    "PSYCHOSISGUN": "a Psychosis Gun", "ROCKETLAUNCHER": "a Rocket Launcher", "SLAYER": "a Slayer",
    "KEYCARD49": "an Air Force One keycard",
}


@dataclass
class Item:
    key: str
    label: str
    home: str                 # level key
    weapon: str               # game weapon/item name (WEAPON_ without prefix) or BODY ARMOR / AMMO CRATE
    idx: int = -1             # props command index in the home setup (-1: intro loadout)
    start: frozenset = frozenset()    # difficulties where it was a start item
    diffs: frozenset = frozenset()    # difficulties where it exists
    gives: tuple = ()
    progression: bool = False
    clearance: str = None
    letter: int = -1
    ammo_crate: bool = False
    kind_hint: str = ""       # setup kind of its own object (weapon / key / stdobject / shield...)
    newlock: str = None       # extra locks: the level whose new lock this key opens

    def capabilities(self):
        return (self.key,) + tuple(self.gives)


def _level_of(setup):
    return next(lv.key for lv in levels.ALL if lv.setup == setup)


# What each KEY_ITEMS slot must hold (guards against index drift).
KEY_EXPECT = {
    ("ame", 391): "NECKLACE", ("ear", 265): "K7AVENGER", ("ear", 443): "NIGHTVISION", ("ear", 446): "SHIELDTECHITEM",
    ("ark", 328): "KEYCARD4C", ("eld", 543): "KEYCARD4A", ("pete", 95): "REMOTEMINE", ("pete", 106): "DATAUPLINK",
    ("depo", 39): "KEYCARD45", ("depo", 52): "KEYCARD46", ("depo", 140): "BACKUPDISK", ("lue", 102): "KEYCARD4B",
    ("lip", 164): "DISGUISE40", ("lip", 349): "KEYCARD47", ("lip", 352): "KEYCARD48", ("cave", 159): "SUITCASE", ("cave", 164): "DISGUISE41",
    ("cave", 346): "FLIGHTPLANS", ("rit", 124): "KEYCARD49", ("rit", 290): "SUITCASE", ("azt", 115): "PRESIDENTSCANNER",
    ("dam", 397): "RESEARCHTAPE", ("dam", 400): "RESEARCHTAPE", ("dam", 403): "RESEARCHTAPE", ("imp", 247): "RCP120",
    ("lee", 140): "NECKLACE",
}


def build_pool():
    world = json.load(open(WORLD, encoding="utf-8"))
    for (setup, idx), want in KEY_EXPECT.items():
        got = next((o["item"] for o in world[setup]["objects"] if o["idx"] == idx), None)
        if got != want:
            raise RuntimeError(f"world.json drifted: {setup} cmd {idx} holds {got}, expected {want}")
    pool, seen = [], {}
    for setup, lvdata in world.items():
        home = _level_of(setup)
        for o in lvdata["objects"]:
            cats = {DIFF_OF[d]: c for d, c in o["cat"].items() if c != "UNPLACED?"}
            if not cats:
                continue
            w = o["item"]
            start = frozenset(d for d, c in cats.items() if c == "start")
            if start == frozenset(cats) and w in PLAIN_START:
                continue      # plain start gun
            ki = KEY_ITEMS.get((setup, o["idx"]))
            n = seen[(home, w)] = seen.get((home, w), 0) + 1
            key, label = ki if ki else (f"{home}_{w.lower().replace(' ', '_')}_{n}", LABELS.get(w, w.title()))
            caps = tuple(c for c in (TYPE_CAPS.get(w), "explosive" if w in EXPLOSIVE else None) if c)
            if ki and o["kind"] != "weapon":
                caps = ()     # an object, not a gadget: G5's backup disk isn't the one Deep Sea asks for
            pool.append(Item(key, label, home, w, idx=o["idx"], start=start, diffs=frozenset(cats),
                             gives=caps, progression=bool(ki or caps), ammo_crate=(w == "AMMO CRATE"),
                             kind_hint=o["kind"]))
        for i, w in enumerate(lvdata["intro"]):
            if w in PLAIN_START:
                continue
            n = seen[(home, w)] = seen.get((home, w), 0) + 1
            caps = tuple(c for c in (TYPE_CAPS.get(w), "explosive" if w in EXPLOSIVE else None) if c)
            alld = frozenset(DIFF_OF.values())
            pool.append(Item(f"{home}_{w.lower()}_{n}", LABELS.get(w, w.title()), home, w, idx=-1 - i,
                             start=alld, diffs=alld, gives=caps, progression=bool(caps)))
    return pool


POOL = build_pool()

# Mission clearances: finding one opens its level, as beating the level before it does.
# ("the" is left out where the name would be too long for the seed file.)
POOL += [Item(f"clear_{lv.key}", f"the {lv.name.removeprefix('The ')} clearance"[0 if len(lv.name) < 18 else 4:], lv.key, "CLEARANCE",
              diffs=frozenset(DIFF_OF.values()), clearance=lv.key, progression=True, kind_hint="key")
         for lv in levels.ALL]

# The goal word: all its letters open the Skedar King's shrine door.
GOAL_WORD = "SKEDAR"
POOL += [Item(f"letter_{n}_{c.lower()}", f"Skedar letter {c}", None, "LETTER",
              diffs=frozenset(DIFF_OF.values()), letter=n, progression=True, kind_hint="key")
         for n, c in enumerate(GOAL_WORD)]

BY_KEY = {it.key: it for it in POOL}
assert all(len(it.label) <= 31 for it in POOL), "a name is too long for the seed file"
