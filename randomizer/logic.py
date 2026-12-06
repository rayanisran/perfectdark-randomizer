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
only the basement key to exit; Chicago: no uplink, Agent any explosive device
(remote mine or the BombSpy = the eyespy there), SA/PA a remote mine; G5:
keycard 2 skippable, CamSpy required; Rescue: no uplink on PA; Air Base:
suitcase check works without the disguise (no per-area spots, so no change);
AF1: combat boost not needed, timed mine IS; Pelagic II: no X-ray scanner;
Deep Sea: Farsight on PA only; Defense: no Devastator; Skedar Ruins: no
Devastator for the canyon. Trick (Advanced): Cassandra's office without the
keycard.

gates : capabilities that open parts of the level. Until spots carry per-area
        data, every spot in a level assumes ALL of its gates (conservative: it can
        only narrow where items go, never strand one).
needs : what the objectives use, per difficulty.
Beating a level requires its gates plus its needs. A tuple is a set of
alternatives (any one will do).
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
    # The taxi uplink isn't needed. Agent: any explosive device
    # finishes it (a remote mine, or the BombSpy: the eyespy is one in Chicago,
    # playerreset.c); SA/PA: a remote mine for an objective; PA: the tracer bug.
    "chicago":       {"needs": {A: [("remote_mine", "camspy")],
                                S: ["remote_mine"],
                                P: ["remote_mine", "tracer_bug"]}},
    # Keycard 2 can be skipped; the CamSpy is a must.
    "g5":            {"gates": ["g5_keycard_1"],
                      "needs": {d: ["camspy", "door_decoder", "g5_backup"] for d in ALL}},
    # Radar terminal takes the explosive (all diffs); comms rider on the antenna SA/PA.
    "infiltration":  {"gates": ["infiltration_keycard"],
                      "needs": {A: ["explosives"], S: ["explosives", "comms_rider"],
                                P: ["explosives", "comms_rider"]}},
    # No data uplink on any difficulty, not even on PA. The wall at the end of
    # the corridor after the second lift (the way into the hangar) is blown up
    # with the explosive crate standing next to you at the start, or with any
    # explosive you have, big or small. The crate is there on every difficulty,
    # so the hangar never needs an item.
    "rescue":        {"gates": ["rescue_keycard"],
                      "needs": {A: ["rescue_labcoat"],
                                S: ["rescue_labcoat", "xray_scanner"],
                                P: ["rescue_labcoat", "xray_scanner"]}},
    # Revive Elvis SA/PA with the autosurgeon (A/SA start item; found in level on PA).
    "escape":        {"needs": {S: ["autosurgeon"], P: ["autosurgeon"]}},
    "airbase":       {"needs": {A: ["airbase_uniform"], S: ["airbase_uniform", "airbase_suitcase"],
                                P: ["airbase_uniform", "airbase_suitcase", "airbase_flightplans"]}},
    # Lift keycard: equipment + hoverbike switches. A timed mine is required
    # on every difficulty; the combat boost isn't.
    "af1":           {"gates": ["af1_keycard"],
                      "needs": {A: ["timed_mine"], S: ["af1_equipment", "timed_mine"],
                                P: ["af1_equipment", "timed_mine"]}},
    "crashsite":     {"needs": {S: ["medical_scanner"], P: ["medical_scanner"]}},
    "pelagic":       {"needs": {P: ["pelagic_research_1", "pelagic_research_2", "pelagic_research_3"]}},
    # Farsight on PA only; it helps on A/SA but isn't needed.
    "deepsea":       {"needs": {P: ["backup_disk", "farsight"]}},
    # Only a laser breaks the PA safe door.
    "defense":       {"needs": {A: ["defense_rcp120"], S: ["defense_rcp120"],
                                P: ["defense_rcp120", "laser"]}},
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


# Spot-specific needs: (level, props cmd idx of the original object) -> requirements.
# Extraction: the keycard (lock bit 0x40) opens Cassandra's office, where the
# grenade lies; blowing up the office wall reveals the Dragon.
SPOT_NEEDS = {
    ("extraction", 360): [("extraction_keycard", TRICK)],   # Advanced: a trick opens it
    ("extraction", 362): [("extraction_keycard", TRICK), "explosive"],
}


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
    for (lv, _), reqs in SPOT_NEEDS.items():
        if lv in levels:
            for r in reqs:
                out |= set(r) if isinstance(r, tuple) else {r}
    for lv in levels:
        for r in requirements(lv, diff, tier):
            out |= set(r) if isinstance(r, tuple) else {r}
    return out - {TRICK}   # a tier, not an item
