"""Perfect Dark solo levels in mission order, with their setup files and stage ids."""

from dataclasses import dataclass


@dataclass(frozen=True)
class Level:
    key: str
    name: str
    setup: str      # src/setups/setup<setup>.c
    stage: int      # STAGE_ id (--boot-stage)
    bonus: bool = False


# Mission order. Neighbours in this list are "adjacent" for the starting-level rule.
CHAIN = [
    Level("defection", "Defection", "ame", 0x30),
    Level("investigation", "Investigation", "ear", 0x33),
    Level("extraction", "Extraction", "ark", 0x22),
    Level("villa", "Villa", "eld", 0x2c),
    Level("chicago", "Chicago", "pete", 0x1d),
    Level("g5", "G5 Building", "depo", 0x1e),
    Level("infiltration", "Infiltration", "lue", 0x2f),
    Level("rescue", "Rescue", "lip", 0x35),
    Level("escape", "Escape", "tra", 0x19),
    Level("airbase", "Air Base", "cave", 0x27),
    Level("af1", "Air Force One", "rit", 0x31),
    Level("crashsite", "Crash Site", "azt", 0x1c),
    Level("pelagic", "Pelagic II", "dam", 0x21),
    Level("deepsea", "Deep Sea", "pam", 0x38),
    Level("defense", "Defense", "imp", 0x2d),
    Level("attackship", "Attack Ship", "lee", 0x34),
    Level("skedarruins", "Skedar Ruins", "sho", 0x2a),
]

# Special missions: playable, opened by clearances like any level.
# The Duel holds nothing but stays playable.
BONUS = [
    Level("mbr", "Mr. Blonde's Revenge", "wax", 0x37, bonus=True),
    Level("maiansos", "Maian SOS", "sev", 0x09, bonus=True),
    Level("war", "WAR!", "stat", 0x16, bonus=True),
    Level("duel", "The Duel", "ate", 0x4f, bonus=True),
]

ALL = CHAIN + BONUS
BY_KEY = {lv.key: lv for lv in ALL}

# The goal level: playable and shuffled like any other, but the door into the
# Skedar King's shrine (cmd idx 211/212, pads 249/250, tags 0x11/0x12) stays
# locked until the goal is met.
GOAL = "skedarruins"
