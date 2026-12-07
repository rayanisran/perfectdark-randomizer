#!/bin/bash
# The randomizer's N64 base ROM, built on Linux or WSL:
#   the original decompilation (the commit the PC port branched from)
#   + game.patch (the randomizer's hooks into the game),
#   + src/game/rando.c and rando.h from this repo, shared with the PC version,
# compiled with gcc.
#
#   bash randomizer/n64/build_base.sh BASEROM.z64 [OUT.z64]
#
# BASEROM is your own Perfect Dark US V1.1 ROM. Needs (Debian, Ubuntu):
#   apt install binutils-mips-linux-gnu gcc-mips-linux-gnu build-essential python3 git cmake
# armips is built from source when it isn't installed.
# The source tree (1.3 GB) lives in $PD_N64_WORK (default ~/pd-n64).
# Seeds are added to the base ROM afterwards: the launcher, or python -m randomizer.n64rom.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
ROM=$1
OUT=${2:-$HERE/build/pd-rando-base.z64}
WORK=${PD_N64_WORK:-$HOME/pd-n64}
UPSTREAM=0235a971d6fb1a0d4421856d5a65aa8067bd4658
ROM_MD5=e03b088b6ac9e0080440efed07c1e40f

if [ -z "$ROM" ] || [ ! -f "$ROM" ]; then
    echo "usage: build_base.sh BASEROM.z64 [OUT.z64]"; exit 1
fi
if [ "$(md5sum < "$ROM" | cut -c1-32)" != "$ROM_MD5" ]; then
    echo "$ROM is not the Perfect Dark US V1.1 ROM (.z64, md5 $ROM_MD5)"; exit 1
fi
ROM=$(realpath "$ROM"); OUT=$(realpath -m "$OUT")
for t in mips-linux-gnu-gcc mips-linux-gnu-ld gcc make python3 git; do
    command -v $t > /dev/null || { echo "$t is missing (see the packages at the top of this script)"; exit 1; }
done
mkdir -p "$WORK"

if ! command -v armips > /dev/null; then
    if [ ! -x "$WORK/bin/armips" ]; then
        echo "building armips..."
        git clone -q --recursive --depth 1 -b v0.11.0 https://github.com/Kingcom/armips.git "$WORK/armips"
        cmake -S "$WORK/armips" -B "$WORK/armips/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 > "$WORK/armips.log" 2>&1
        make -C "$WORK/armips/build" >> "$WORK/armips.log" 2>&1 || { tail -5 "$WORK/armips.log"; exit 1; }
        mkdir -p "$WORK/bin"; cp "$WORK/armips/build/armips" "$WORK/bin/"
    fi
    export PATH="$WORK/bin:$PATH"
fi

# the original decompilation: its history is in the randomizer's repo
SRC=$WORK/src
if [ ! -d "$SRC/.git" ]; then
    if git -C "$REPO" cat-file -e "$UPSTREAM" 2> /dev/null; then FROM=$REPO; else FROM=https://github.com/rayanisran/perfectdark-randomizer.git; fi
    echo "getting the decompilation..."
    git clone -q --no-checkout -c core.autocrlf=false "$FROM" "$SRC"
fi
cd "$SRC"
git checkout -q -f "$UPSTREAM"

# the game's assets, extracted from your ROM once
if [ ! -f .rando-assets-extracted ]; then
    echo "extracting the assets..."
    cp "$ROM" pd.ntsc-final.z64
    make extract ROMID=ntsc-final > "$WORK/extract.log" 2>&1 || { tail -5 "$WORK/extract.log"; exit 1; }
    touch .rando-assets-extracted
fi

# the randomizer
git apply "$HERE/game.patch"
tr -d '\r' < "$REPO/src/game/rando.c" > src/game/rando.c
tr -d '\r' < "$REPO/src/include/game/rando.h" > src/include/game/rando.h

echo "building (a few minutes the first time)..."
make -j"${JOBS:-$(nproc)}" ROMID=ntsc-final MATCHING=0 COMPILER=gcc > "$WORK/build.log" 2>&1 \
    || { grep -E "error|too big|Error [0-9]" "$WORK/build.log" | head -20; exit 1; }

mkdir -p "$(dirname "$OUT")"
cp build/ntsc-final/pd.z64 "$OUT"
# which version it's for
(cd "$REPO" && python3 -c 'import sys; from randomizer import n64rom; n64rom.stamp(sys.argv[1])' "$OUT")
rm -f src/game/rando.c src/include/game/rando.h
git checkout -q -f "$UPSTREAM"
echo "$OUT"
