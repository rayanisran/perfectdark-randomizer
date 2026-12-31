# Perfect Dark Randomizer

A randomizer for *Perfect Dark* (N64), running on the native
[Perfect Dark PC port](https://github.com/fgsfdsfgs/perfect_dark)
(built from the [decompilation](https://github.com/n64decomp/perfect_dark); no
emulator), and on a real N64 as a ROM. Every seed shuffles the campaign's
keycards, gadgets, objective items, guns and shields between levels, and
hides a clearance for each level, so any check can open new levels. The goal is
to find the six letters of **SKEDAR**, which unlock the door to the Skedar
King. The generator checks every seed before you play it, so it can always be
beaten, and seeds can be shared as short race codes.

It is the sister project of the
[GoldenEye 007 Randomizer](https://github.com/rayanisran/goldeneye-randomizer).

What's new in each release: [CHANGELOG.md](CHANGELOG.md).

No ROM and no game data are included. You need your own *Perfect Dark*
**US V1.1 (NTSC final)** ROM, md5 `e03b088b6ac9e0080440efed07c1e40f`.

---

## How a run works

- **Start:** three random levels are open. You start with a random light
  loadout: one or two of the Falcon 2, MagSec 4, CMP150 and Cyclone.
- **Unlocking:** every other level has a **clearance** hidden somewhere.
  Finding it opens that level right away. Beating a level still opens the next
  one in the normal order too, so either way works. Each special mission opens
  when you beat the level it follows.
- **The goal (SKEDAR letters, the default):** find the six letters
  **S K E D A R**. The door to the Skedar King in Skedar Ruins stays locked
  until you have them all; beat Skedar Ruins to win. You don't have to play
  every level, but every seed takes you through at least 10.
- **The other goal:** beat every level.
- **Where items go:** lying in a level, carried by a guard (take them down to
  get it), handed to you by a character, in your start loadout for that level,
  or inside crates and barrels if that option is on.
- **Every seed is beatable.** Each needed item is placed only where it can be
  reached without it, and the generator plays the whole seed through on paper
  before writing it.
- **Items stay found.** An item counts the moment you pick it up, even if you
  then die or quit the level, so you can go in for one check and leave.
- **You keep what you carry.** Health, shield, guns and ammo carry over from
  level to level. If you die, you come back with the health you entered the
  level with. Shields are the only way to get better, and Perfect Agent has
  none in the original game: *Use JP shields* (below) puts them back.
- **No resupply.** Ammo is yours to manage. The gadgets and mines a level's
  objectives use up are topped up when you enter that level, once you own them.
- **Keys open their own level's doors.** A keycard from one level does nothing
  in another.
- **Progress is saved per seed.** You can switch seeds and come back to one
  later.

## Settings

All settings are in the launcher, and all but the timer are part of the race
code.

| Setting | Options | What it does |
|---|---|---|
| **Difficulty** | Agent / Special Agent / Perfect Agent / LTK / DLTK | The game difficulty. Harder ones have more objectives and so need more items. **LTK** and **DLTK** are the game's Perfect Dark difficulty on Perfect Agent's levels, with fixed enemy settings so every racer plays the same: LTK has enemy health at the minimum and enemy damage, accuracy and reaction speed at the maximum; DLTK has all four at the maximum. |
| **Logic** | Easy / Advanced | Which tricks a seed is allowed to *require*. **Easy:** none. **Advanced:** known tricks, such as getting into Cassandra's office without the keycard. |
| **Item locations** | Anywhere / Original locations only (default) | **Original:** items go only where the original game has an item (about 110 places on Agent, 94 on Special Agent, 83 on Perfect Agent). **Anywhere:** hiding spots all over each level, and any armed guard. |
| **Shuffle ammo crates too** | on / off | Ammo crates join the shuffle. |
| **Hide items inside crates and barrels (boxsanity)** | on / off | Crates and barrels can hold items too. Shoot them open. |
| **Ammo in dropped guns** | Normal / 1-30 / Random | Rounds in a gun picked up from a guard. |
| **Shields respawn** | on / off | A shield you already picked up is there again each time you enter the level. |
| **Restart a level with the ammo you entered with** | on / off | Die in a level or quit it, and you get back the ammo you used there. |
| **Use JP shields** | on / off | Every shield is in the level on every difficulty, as in the Japanese release. |
| **Use JP auto-aim** | on / off | The Japanese release's more generous auto-aim on the harder difficulties. |
| **Goal** | Find the SKEDAR letters / Beat every level | See above. |
| **Include the special missions** | on / off | Adds the four special missions and their items to the run. |
| **Extra locks** | 0-10 | Locks doors that are normally open. Each gets a new key, hidden like any other item. You get fewer when there aren't enough places for the keys: about 3 on Perfect Agent with original locations and the letters goal. |
| **Mirror mode** (PC only) | Off / 50% of levels / Every level | Flips the world left to right. |
| **Keys and gadgets glow gold** (PC only) | on / off | Items still to find glow until you pick them up. |
| **Announce carried items** | on / off | When a level starts, tells you which items it hands you. |
| **Guards carrying an item** (PC only) | Slightly greyer / Look the same | Whether a guard holding an item looks a little different. |
| **Display seed timer in game** | on / off | A run timer in the corner. Stops and turns green when the run is won. |

**Stats** (Current seed): run time, deaths, items found, levels beaten, the
SKEDAR letters on a timeline and the time spent in each level. It opens by
itself when you close the game after winning.

**Found-items list, in the game:** press **I** in any menu (the pause menu
included) to see every item found so far.

---

## Playing (Windows)

Download `PerfectDark-Randomizer-<version>-win64.zip` from the
[releases](https://github.com/rayanisran/perfectdark-randomizer/releases), then:

1. Extract it anywhere, like the Desktop.
2. Put your own US V1.1 ROM in the `data` folder, named exactly
   `pd.ntsc-final.z64`.
3. Run **Perfect Dark Randomizer.exe**. Windows SmartScreen may warn about an
   unsigned app: click *More info*, then *Run anyway*.
4. Generate a seed (or paste a race code), then press **PLAY**.

No Python and nothing else to install. To check your ROM:
`certutil -hashfile pd.ntsc-final.z64 MD5` should print
`e03b088b6ac9e0080440efed07c1e40f`.

## Playing (Linux)

The same steps with `PerfectDark-Randomizer-<version>-linux.tar.gz`: extract
it, put the ROM in `data`, run `./Perfect\ Dark\ Randomizer`. If a release has
no Linux package, [randomizer/LINUX-BUILD.md](randomizer/LINUX-BUILD.md) says
how to make one.

## Playing on an N64 (flash cart) - experimental

The randomizer also builds as a real N64 ROM, for a flash cart or an emulator.
It is the original game built from the decompilation with the randomizer
compiled in, so it plays like the cartridge.

> Every level is checked in an emulator (Mupen64Plus); on a console it has been
> played, but not tested level by level.

- **Needs an Expansion Pak**, like the original's campaign.
- **Save type: 16K EEPROM.** The ROM keeps Perfect Dark's own game ID, from
  which a flash cart should know this by itself. If it doesn't, set it by
  hand. Mupen64Plus-based emulators need a different header: pick *ROM for:
  Emulator* in the N64 settings.
- **Progress is saved on the cartridge**, for one seed at a time. Starting
  another seed's ROM on the same save replaces it. To make room for it, the
  cartridge holds 3 Combat Simulator characters and 2 setups instead of 4 of
  each. The 4 agents stay.
- **Found-items list:** press **L** in any menu, or **R** in the main menu and the
  pause menu. **A**: next page, **B**: previous page, **L**: close.
- **N64 Controller Settings...** in the launcher sets the options every new
  agent starts with. Mission time and cutscene subtitles are always on.
- Items don't glow, guards carrying an item aren't greyer and levels aren't
  mirrored on the N64. Everything else is the same, race codes included.

Building it needs Linux or WSL. Once, the base ROM from your own ROM (about
1.5 GB of disk space):

```bash
sudo apt install binutils-mips-linux-gnu gcc-mips-linux-gnu build-essential python3 git cmake
git clone https://github.com/rayanisran/perfectdark-randomizer.git && cd perfectdark-randomizer
bash randomizer/n64/build_base.sh pd.ntsc-final.z64      # -> randomizer/n64/build/pd-rando-base.z64
```

Then a ROM per seed: in the launcher, **Save Seed as ROM** saves the current
seed as a `.z64`. It asks for the base ROM the first time, or finds it in the
`data` folder. Or from the command line:

```bash
python -m randomizer.n64rom --base randomizer/n64/build/pd-rando-base.z64 --out rando.z64 --race <race code>
```

`python -m randomizer.n64.validate --base ... --emulator <mupen64plus folder>`
boots every level in Mupen64Plus and checks that each one runs.

## Racing

1. One player sets up a seed, presses **Copy race code** and sends the code.
2. The other pastes it under *Race code* and presses **Load race seed**.
3. Both should see the same four **check words**. If they differ, you are not
   on the same seed: check that both have the same release.

## Building from source

[PC-PORT.md](PC-PORT.md) says how to build the game. Then start the launcher
with `python -m randomizer.launcher` (Python 3.10 or newer with tkinter).
`python -m randomizer.package` makes the download.

## Credits

The port and the decompilation are the work of their own authors (see
[LICENSE](LICENSE) and [PC-PORT.md](PC-PORT.md)). This is a fan project, not
affiliated with or endorsed by Rare, Nintendo or Microsoft.
