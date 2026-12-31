# Changelog

All notable changes to the Perfect Dark Randomizer, newest first.
Downloads are on the [releases page](https://github.com/rayanisran/perfectdark-randomizer/releases).

**Versions.** Releases are named **rMAJOR** or **rMAJOR.MINOR**:

- **r1, r2, …** Normal releases. Race codes may change, so everyone in a race
  needs the same major number.
- **r1.1, r1.2, …** Hotfixes. They keep every race code and save working, so
  r1.1 can race r1.

## [r3.3](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r3.3) (2026-12-30)

Race codes and saves from r3.2 keep working. For an N64 ROM, build the base ROM
again.

- **"Picked up ..." could be missing (PC and N64).** The game drops messages when
  too many are waiting, for example after picking up a lot of guns, so an item
  could be yours without a word. Every item you find now gets its message, also
  when someone hands it to you. It stays up longer and comes before the
  messages for guns and ammo.
- **Elvis without an item (PC and N64).** On Attack Ship, Crash Site and Deep Sea
  he says "take this" even when you found his item on an earlier visit, or when
  the seed gave him none (often with items anywhere). The game now says which of
  the two it is. On Attack Ship it used to say you received an AR34.
- **Mirror mode (PC):** without a controller plugged in, the keyboard's left and
  right went the wrong way on screen.
- **Announce carried items (PC and N64)** shows them one at a time, once the intro
  is over. Before, one could be missing in Chicago, and so could a line of the
  intro's subtitles.
- **Guards carrying an item** look the same on the N64: the option now says
  *(PC only)*.
- *Report a bug* saves the version, seed, settings and logs in one file, in the
  *bug reports* folder, and copies it, ready to paste.
- If a version turns out to be broken and is withdrawn, the launcher goes back
  to the one before by itself.

## [r3.2](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r3.2) (2026-12-29)

Race codes and saves from r3.1 keep working. For an N64 ROM, build the base ROM
again.

- **Picking up an item no longer freezes the game (N64).** Every find was
  written to the save chip at once, which stopped the game for 0.1 to 0.2
  seconds (measured in an emulator). Nothing is written during play anymore:
  the game saves when you pause and when you leave a level (completed, died or
  aborted).
- If the console is switched off in the middle of a level, the items found since
  the last save are back in their spots. An item never counts as found
  without its gun, even if the power goes out while saving.
- **A hidden mine or bug no longer counts as one you threw (PC and N64).**
  Defection said "Badly placed ECM Mine" and failed the objective when the mines
  were hidden there or had just been picked up there. Infiltration could fail the
  same way with the comms rider still hidden.
- ECM mines found on Defection come with enough charges for both hubs.
- **Detonating remote mines no longer blows up the ones still hidden nearby**
  (PC and N64).

## [r3.1](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r3.1) (2026-12-26)

Race codes and saves from r3 keep working. For an N64 ROM, build the base ROM
again.

- **Target amplifiers** vanished from the inventory as soon as you picked them
  up, and Skedar Ruins gave you none of their 3 charges, so its pillars couldn't
  be marked. Once found they now stay in your inventory in every level, with 3
  charges at the start of each.
- **Defense:** the hostage who hands you the Devastator in the original game kept
  what took its place in her hand and ran off with it, when it was a gun. She now
  drops it, whatever it is.
- **Crash Site:** Elvis hands over his item even after you've completed an
  objective. In the original he only does it before the first one.
- **Guards keeping items after death:** when a level handed you one of its own
  items that you'd already found elsewhere, and a guard carried it, he lost track
  of everything else he carried and dropped nothing. Seen on Rescue's medlab
  guard (the keycard found elsewhere, a letter in his pockets).
- **Updates:** a test version like r3.1-alpha is offered r3.1 once it's out,
  never r3.
- **Launcher:** the option that makes keys and gadgets glow now says
  *(PC only)*, like mirror mode: items don't glow on the N64.

## [r3](https://github.com/rayanisran/perfectdark-randomizer/releases/tag/r3) (2026-12-12)

**Some items in r2 and r2.1 couldn't be picked up, and some objectives didn't
register.** Both could end a run. Race codes from r2 don't work in r3. For an N64
ROM, build the base ROM again.

**Items out of reach**

- **Air Base:** what's in the safe can be taken once the safe is open. The same
  goes for Investigation's secret weapons compartment.
- **Guns on tables and in racks** (Defection, Investigation, Mr. Blonde's
  Revenge): what took their place sank into the furniture. It now lies where the
  gun did. Guns no longer float where something else lay on the floor.
- **Dropped items:** an item a guard drops could come to rest just inside the
  floor, where the game won't let you take it.
- **Two of Chicago's items**, the drop point remote mine and the taxi
  reprogrammer, were never dropped by a guard who had one.
- **Anywhere:** Villa and the Area 51 levels each had a hiding spot with no floor
  under it.
- **The Skedar bomb** was as big as the real thing when it lay in a level. It's
  now the size of a briefcase.
- **Guns you already have** with full ammo can be picked up when they're one of
  the seed's items.
- **Crash Site:** Elvis hands you his item even if you found the medical scanner
  in another level. Go to him before you complete an objective, as in the original.
- **Air Force One:** Trent can't be hurt, so he no longer carries an item. Timed
  mines shuffled to another place there no longer stay hidden.

**Objectives**

- **Air Force One, Chicago, Infiltration and Skedar Ruins** only noticed a mine
  or bug in the right place once you had none left, and you can carry more than
  the original game gives you. They now notice it right away.

**New in the shuffle**

- Infiltration's rocket launcher in the minefield, and four more guns and mines
  that characters in Escape, Air Base, Pelagic II and Deep Sea carry for you to find.

**Other fixes**

- Maian SOS keeps your own health instead of starting you at half.
- The stars in the mission list light up for the levels you've beaten.
- **Deep Sea:** the FarSight sees as far as it does in the PAL version on full
  screen, on every screen size. Both canisters of the megaweapon can be shot from
  before the last portal.
- **Villa:** what took the place of the first sniper's CMP150s appears as they do
  in the original, when you kill him within 38 seconds. Nothing you need is there.
- No more pickup sounds when a level starts, and no second alien medpack.
- Attack Ship no longer says you received an AR34 when Elvis hands you something
  else.
- Names match the game: shield, alien medpack. Long names are no longer cut off.
- Mission time and cutscene subtitles are always on.
- **N64:** R opens the item list too, not just L. New agents start with
  widescreen and without head roll. The launcher no longer takes a base ROM built
  with an older version.
- **N64:** no more short stalls while shooting. Ammo is now saved when you pause,
  find an item or leave the level, not during the fight. Items and new guns are
  still saved as soon as you have them.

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
