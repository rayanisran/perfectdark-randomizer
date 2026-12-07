"""What each Perfect Dark level needs, per difficulty, in capabilities (see items.py).

Easy logic: no glitches, clips, out-of-bounds or speedrun
tricks; any obvious way of doing something counts (e.g. any gun for Villa's
hostage takers, the canyon strafe in Skedar Ruins). An item is required only
when the game mechanically blocks you without it.

Advanced logic = Easy + known tricks. A trick is written as an
alternative to an item: (item, TRICK). Advanced seeds start with TRICK, so
every such alternative is met; Easy seeds never have it.

Playing levels out of order, all levels: Defection / Extraction / Crash
Site fully open; Investigation needs only the uplink for the ending; Villa
only the basement key to exit; Chicago: both items from the drop point; G5:
keycard 2 skippable, CamSpy required; Rescue: no uplink on PA; Air Base:
suitcase check works without the disguise (no per-area spots, so no change);
AF1: combat boost not needed, timed mine IS; Pelagic II: no X-ray scanner;
Deep Sea: Farsight on PA only; Defense: no Devastator; Skedar Ruins: no
Devastator for the canyon. Trick (Advanced): Cassandra's office without the
keycard.

gates : capabilities that open parts of the level. Every spot in a level
        assumes ALL of its gates (conservative: it can only narrow where items
        go, never strand one), except those in SKIP_GATES.
needs : what the objectives use, per difficulty.
Beating a level requires its gates plus its needs. A tuple is a set of
alternatives (any one will do).

The doors were checked against the game itself on every difficulty
(survey/spots.py's level dumps) and against every level's scripts; see
SPOT_NEEDS, FILLER_SPOTS and SHUT_SPOTS below.
"""

A, S, P = "agent", "special", "perfect"
ALL = (A, S, P)
SP = (S, P)
TIERS = ("easy", "advanced")
TRICK = "trick"     # Advanced seeds start with it (see above)

LEVELS = {
    # ECM mines: 2 hubs on SA/PA (2 charges, used up). Necklace from Cassandra.
    "defection":     {"needs": {S: ["ecm_mines", "defection_necklace"],
                                P: ["ecm_mines", "defection_necklace", "data_uplink"]}},
    # Uplink PC opens the security door the exit needs (door 0x26), all diffs.
    "investigation": {"needs": {A: ["camspy", "data_uplink"], S: ["camspy", "data_uplink"],
                                P: ["camspy", "data_uplink", "investigation_k7",
                                    "investigation_irspecs", "investigation_shieldtech"]}},
    "extraction":    {},
    # The basement keycard opens the exit double doors (tags 0x08/0x09, lock bit
    # 0x40): Carrington is rescued when one is open. Needed to finish, all diffs.
    "villa":         {"needs": {d: ["villa_keycard"] for d in ALL}},
    # Objective 1, "Retrieve drop point equipment", is on every difficulty and
    # wants these very two objects in your inventory; the level only ends once
    # it's complete. (Using the reprogrammer on the taxi isn't needed.)
    "chicago":       {"needs": {A: ["chicago_remote_mine", "chicago_reprogrammer"],
                                S: ["chicago_remote_mine", "chicago_reprogrammer"],
                                P: ["chicago_remote_mine", "chicago_reprogrammer", "tracer_bug"]}},
    # Keycard 2 can be skipped; the CamSpy is a must. The escape doors only give
    # way to the mines already on them: your people set those off on Agent, you
    # do on SA/PA, and that takes a remote mine (the detonator).
    "g5":            {"gates": ["g5_keycard_1"],
                      "needs": {A: ["camspy", "door_decoder", "g5_backup"],
                                S: ["camspy", "door_decoder", "g5_backup", "remote_mine"],
                                P: ["camspy", "door_decoder", "g5_backup", "remote_mine"]}},
    # Radar terminal takes the explosive (all diffs); comms rider on the antenna SA/PA.
    "infiltration":  {"gates": ["infiltration_keycard"],
                      "needs": {A: ["explosives"], S: ["explosives", "comms_rider"],
                                P: ["explosives", "comms_rider"]}},
    # No data uplink on any difficulty, not even on PA. The wall at the end of
    # the corridor after the second lift (the way into the hangar) is blown up
    # with the explosive crate standing next to you at the start, or with any
    # explosive you have, big or small. The crate is there on every difficulty,
    # so the hangar never needs an item. Two keycards: the medlab 2 one is an
    # objective and opens the way to the guard who has the operating room's.
    "rescue":        {"gates": ["rescue_medlab_keycard", "rescue_keycard"],
                      "needs": {A: ["rescue_labcoat"],
                                S: ["rescue_labcoat", "xray_scanner"],
                                P: ["rescue_labcoat", "xray_scanner"]}},
    # Revive Elvis SA/PA with the autosurgeon (A/SA start item; found in level on PA).
    "escape":        {"needs": {S: ["autosurgeon"], P: ["autosurgeon"]}},
    "airbase":       {"needs": {A: ["airbase_uniform"], S: ["airbase_uniform", "airbase_suitcase"],
                                P: ["airbase_uniform", "airbase_suitcase", "airbase_flightplans"]}},
    # Lift keycard: equipment + hoverbike switches. A timed mine is required
    # on every difficulty; the combat boost isn't. The President asks for the
    # equipment case on every difficulty and calls security without it.
    "af1":           {"gates": ["af1_keycard"],
                      "needs": {A: ["af1_equipment", "timed_mine"], S: ["af1_equipment", "timed_mine"],
                                P: ["af1_equipment", "timed_mine"]}},
    "crashsite":     {"needs": {S: ["medical_scanner"], P: ["medical_scanner"]}},
    "pelagic":       {"needs": {P: ["pelagic_research_1", "pelagic_research_2", "pelagic_research_3"]}},
    # Farsight on PA only; it helps on A/SA but isn't needed.
    "deepsea":       {"needs": {P: ["backup_disk", "farsight"]}},
    # The uplink launches the ship with the bomb, all diffs. Only a laser breaks
    # the PA safe door.
    "defense":       {"needs": {A: ["defense_rcp120", "data_uplink"], S: ["defense_rcp120", "data_uplink"],
                                P: ["defense_rcp120", "data_uplink", "laser"]}},
    # De Vries' necklace (PA only) does nothing in the original game (an Easter egg).
    "attackship":    {},
    # Target amplifiers on the 3 pillars (3 charges, used up). The altar gun is
    # farmable from the level's own Skedar (Maulers, Slayers); the Shrine wall is
    # skippable by the canyon strafe (Easy). The King door is the goal lock.
    "skedarruins":   {"needs": {d: ["target_amplifier"] for d in ALL}},
    "mbr":           {"needs": {S: ["skedar_bomb"], P: ["skedar_bomb"]}},
    "maiansos":      {},
    "war":           {},
    "duel":          {},
}


# Original places: (level, props cmd idx of the original object).
#
# SPOT_NEEDS: what a place needs besides its level's gates; a dict when it
# depends on the difficulty.
SPOT_NEEDS = {
    ("investigation", 446): ["data_uplink"],      # the shield tech: in the last lab, behind the uplink's door
    # The keycard (lock bit 0x40) opens Cassandra's office, where the grenade
    # lies; blowing up the office wall reveals the Dragon.
    ("extraction", 360): [("extraction_keycard", TRICK)],   # Advanced: a trick opens it
    ("extraction", 362): [("extraction_keycard", TRICK), "explosive"],
    ("extraction", 364): ["extraction_keycard"],
    ("extraction", 366): ["extraction_keycard"],
    ("chicago", 157): ["explosive"],              # in the dumpster: bullets do nothing to it
    ("g5", 140): ["camspy", "door_decoder"],      # the safe: the meeting first, then the decoder
    ("g5", 240): ["camspy"],
    # The medlab 2 keycard's guard answers the door to a lab technician; on
    # SA/PA he's only there once the evidence is destroyed (X-ray scanner).
    ("rescue", 349): {A: ["rescue_labcoat"], S: ["rescue_labcoat", "xray_scanner"],
                      P: ["rescue_labcoat", "xray_scanner"]},
    # One door shuts the whole base off; it opens for the disguise.
    ("airbase", 346): ["airbase_uniform"],
    ("airbase", 412): ["airbase_uniform"],
    ("airbase", 414): ["airbase_uniform"],
}

# SKIP_GATES: gates of its level a place is NOT behind (a keycard's carrier is
# met before the door it opens).
SKIP_GATES = {
    ("g5", 39): ["g5_keycard_1"],
    ("infiltration", 102): ["infiltration_keycard"],
    ("rescue", 349): ["rescue_medlab_keycard", "rescue_keycard"],
    ("rescue", 352): ["rescue_keycard"],
    ("af1", 124): ["af1_keycard"],
}

# FILLER_SPOTS: places you can miss, or that nothing guarantees: never a needed
# item. (Escape's and the Ruins' hidden guns aren't here: what takes their place
# lies there from the start, see rando.c makeItem.)
FILLER_SPOTS = {
    ("villa", 39), ("villa", 60),               # only if the first sniper dies within 38 seconds
    ("extraction", 328), ("extraction", 357),   # rooms no script opens for certain
    ("extraction", 275),                        # Mr Blonde: depends on whether you're seen
    ("g5", 34), ("g5", 242),                    # gone with its guard; behind the escape doors
    ("investigation", 497),                     # the weapon cache: only if you aren't seen
    ("airbase", 397),
    ("defense", 359),                           # a hostage: depends on your kills
    ("attackship", 351),
    ("infiltration", 152),                      # in the minefield
    ("escape", 462), ("airbase", 65), ("pelagic", 445),   # a character who may be gone
    # in the King's hall: his door only opens once the goal is met
    ("skedarruins", 93), ("skedarruins", 240), ("skedarruins", 242), ("skedarruins", 244), ("skedarruins", 246),
    ("mbr", 438), ("mbr", 440), ("mbr", 442), ("mbr", 448),   # a door nothing opens
    ("maiansos", 515),
}

# SHUT_SPOTS: locked up for good on these difficulties: no item goes there, and
# the original one isn't part of the shuffle.
SHUT_SPOTS = {
    ("investigation", 476): {A}, ("investigation", 478): {A}, ("investigation", 484): {A}, ("investigation", 486): {A},
    ("af1", 28): {A, S, P},                     # Trent: can't be hurt, then he's gone
    ("pelagic", 397): {A, S}, ("pelagic", 400): {A, S}, ("pelagic", 403): {A, S},
}


def spot_needs(level, idx, diff):
    n = SPOT_NEEDS.get((level, idx), ())
    return tuple(n[diff] if isinstance(n, dict) else n)


def gates(level, diff, tier="easy"):
    spec = LEVELS[level]
    return set(spec.get("gates", [])) | set(spec.get("gates_by_diff", {}).get(diff, []))


def requirements(level, diff, tier="easy"):
    """Requirements to beat `level` on `diff` (names or tuples of alternatives)."""
    return gates(level, diff, tier) | set(LEVELS[level].get("needs", {}).get(diff, []))


def satisfied(reqs, caps):
    return all((any(a in caps for a in r) if isinstance(r, tuple) else r in caps) for r in reqs)


def required_capabilities(diff, levels, tier="easy"):
    out = set()
    for lv, idx in SPOT_NEEDS:
        if lv in levels:
            for r in spot_needs(lv, idx, diff):
                out |= set(r) if isinstance(r, tuple) else {r}
    for lv in levels:
        for r in requirements(lv, diff, tier):
            out |= set(r) if isinstance(r, tuple) else {r}
    return out - {TRICK}   # a tier, not an item
