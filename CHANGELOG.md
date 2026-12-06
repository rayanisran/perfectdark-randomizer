# Changelog

All notable changes to the Perfect Dark Randomizer, newest first.
Downloads are on the [releases page](https://github.com/rayanisran/perfectdark-randomizer/releases).

**Versions.** Releases are named **rMAJOR** or **rMAJOR.MINOR**:

- **r1, r2, …** Normal releases. Race codes may change, so everyone in a race
  needs the same major number.
- **r1.1, r1.2, …** Hotfixes. They keep every race code and save working, so
  r1.1 can race r1.

## [r2.1](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r2.1) (2026-12-06)

Race codes and saves from r2 keep working.

- **N64:** the mission list was very slow, about 9 frames a second. It now runs
  at about 30 (measured in an emulator). Build the base ROM again and save your
  seed's ROM again to get this.

Nothing else changed. On PC, r2 and r2.1 play the same.

## [r2](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r2) (2026-12-06)

**Most r1 seeds can't be finished.** Needed items could lie where you can't get
them. Start a new seed with r2. Race codes from r1 don't work in it.

### Fixed

- Needed items no longer go to places that are locked for good, that open only
  once the goal is met, or that you can miss. The launcher's logic now also
  knows places that need the data uplink, a disguise, the CamSpy or an
  explosive. Its door data now comes from the running game, per difficulty.
- Items some levels can't be beaten without are now guaranteed:
  - **Chicago:** both items from the drop point.
  - **G5 Building:** a remote mine on Special and Perfect Agent.
  - **Area 51: Rescue:** the medlab 2 keycard, now told apart from the
    operating room's.
  - **Air Force One:** the equipment case on Agent too.
  - **Carrington Institute: Defense:** the data uplink.
- **Deep Sea** on Perfect Agent asked for its own backup disk, but the logic
  took the G5 Building's disk for it.
- **G5 Building:** carrying the backup disk in from another level failed the
  meeting objective.
- **Area 51: Rescue:** carrying the lab coat in from another level started the
  disguise's countdown.
- Windows and Linux could give the same seed different race codes.

### Changed

- **Extra locks** are limited to the number of places left for their keys. With
  original locations only, Perfect Agent has room for about 3, or 8-9 with the
  goal "beat every level". All 10 fit with ammo crates, crates and barrels, or
  items anywhere.
- **N64:** the fixes are in the game too, so build the base ROM again.

A separate program checked 3,600 generated seeds (nine mixes of settings on four
difficulties), following doors, scripts and items, and could finish all of them. Nobody has played a full run on r2 yet, so please
report anything that gets one stuck.

## [r1](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r1) (2026-12-06)

The first release. You need your own *Perfect Dark* US V1.1 ROM
(md5 `e03b088b6ac9e0080440efed07c1e40f`).

- Keycards, gadgets, objective items, guns and body armor are shuffled between
  all 21 levels, special missions included. Each level has a clearance to find.
- Two goals: find the six SKEDAR letters that open the Skedar King's door, or
  beat every level.
- Items in their original locations only, or anywhere.
- Agent, Special Agent, Perfect Agent, LTK and DLTK.
- Health, shield, guns and ammo carry over from level to level. A keycard only
  opens doors in its own level.
- Handicaps: body armor that respawns, ammo back after a failed try, and the
  Japanese release's body armor and auto-aim.
- Extra locks, crates and barrels that hold items, mirror mode, race codes with
  check words, a run timer, a stats window and a found-items list (press **I**
  in a menu).
- N64: save a seed as a ROM for a flash cart or an emulator. Experimental:
  tested in an emulator only, and the base ROM has to be built once on Linux or
  WSL (see the README).

Most of this has been tested level by level, not in a full playthrough. Please
report anything that gets a run stuck.
