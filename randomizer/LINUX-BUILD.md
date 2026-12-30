# Building the Linux package

The *Linux package* workflow on GitHub (Actions, run it by hand) does all of
this on Ubuntu 22.04 and keeps the result as a download. By hand, on an x86-64
machine:

```sh
sudo apt install build-essential cmake git patchelf libsdl2-dev zlib1g-dev libgl1-mesa-dev \
                 python3 python3-venv python3-tk
python3 -m venv .venv && . .venv/bin/activate && pip install pyinstaller certifi
cmake -G"Unix Makefiles" -Bbuild . && cmake --build build -j4     # -> build/pd.x86_64
python -m randomizer.package                                       # -> dist/PerfectDark-Randomizer-<version>-linux.tar.gz
```

SDL2 goes into the package next to the game; zlib and OpenGL come from the
player's system. The build machine's glibc is the oldest one the package runs
on, so build on an older distribution.

## Publishing

One GitHub release holds both platforms, and every package must come from the
release's own tag. `python -m randomizer.release --platform linux` (or
`win64`) creates the release with the notes from `CHANGELOG.md`, or adds to the
one that exists. `--dry-run` shows what it would do. It needs the GitHub CLI,
logged in to the repo's account.

It goes up as a **pre-release**, which players' launchers skip. A launcher with
test updates on (Ctrl+click on its version) offers it, so it can be tried
through the real update. Once it's good:

```sh
python -m randomizer.release --publish      # same files, now for everyone
```

If it isn't, fix it, build again and add `--replace`: the test launchers offer
the new build of the same version. `--withdraw` pulls a public
version: launchers that have it go back to the one before by themselves.
