# Perfect Dark Randomizer

A randomizer for *Perfect Dark* (N64), running on the native
[Perfect Dark PC port](https://github.com/perfect-dark-pc-port/perfect_dark)
(built from the [decompilation](https://github.com/n64decomp/perfect_dark); no
emulator). Every seed shuffles the campaign's keycards, gadgets, objective
items and weapons between levels, and hides a clearance for each level, so any
check can open new levels. The goal is to find the six letters of **SKEDAR**,
which unlock the door to the Skedar King. The generator checks every seed, so
it can always be beaten, and seeds can be shared as short race codes.

It is the sister project of the
[GoldenEye 007 Randomizer](https://github.com/rayanisran/goldeneye-randomizer).

> **Work in progress.** There is no download yet: the first release is being
> prepared. Building it yourself: see [PC-PORT.md](PC-PORT.md) for the game,
> then start the launcher with `python -m randomizer.launcher`.

No ROM and no game data are included. You need your own *Perfect Dark*
**US V1.1 (NTSC final)** ROM, md5 `e03b088b6ac9e0080440efed07c1e40f`.

The port and the decompilation are the work of their own authors (see
[LICENSE](LICENSE) and [PC-PORT.md](PC-PORT.md)). This is a fan project, not
affiliated with or endorsed by Rare, Nintendo or Microsoft.
