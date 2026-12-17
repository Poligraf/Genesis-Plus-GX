#!/bin/sh
# Profile-guided (PGO) cross-build of Genesis Plus GX for Pandory DX.
#   PDX=/path/to/pandorydx-toolchain SDL207=/path/to/SDL-2.0.7 sdl/pandory/pgo.sh --roms <folder> [--games "sonic sor2 ..."] [--prefix md_] [--seconds 30]
# 1. builds an instrumented ARM binary, 2. runs it under qemu-arm with the device's SDL on each ROM (<folder>/<prefix><game>.zip) for
# --seconds, 3. rebuilds with the profile (-fprofile-use). The ROMs are only read in place: nothing is copied, and the profile (.gcda
# counters, in sdl/build_pgo/) is not committed or shipped. Result: sdl/genesis_plus_gx. Needs qemu-arm-static (qemu-user-static).
# The training runs are attract modes and title screens under an emulated CPU: they say which code is hot, not how fast it is.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SDL=$(cd "$HERE/.." && pwd)
PDX=${PDX:-$HOME/pandorydx-toolchain}
ROMS=""; PREFIX="md_"; SECONDS_EACH=30
GAMES="sonic sonic2 sonic3 sor2 sor3u gunstaru contracorps aladdin earthwormJim ssf2j shinobi3u ecco2u columns kid3 mk2 toughman"
while [ $# -gt 0 ]; do
    case "$1" in
        --roms) ROMS=$2; shift 2;;
        --games) GAMES=$2; shift 2;;
        --prefix) PREFIX=$2; shift 2;;
        --seconds) SECONDS_EACH=$2; shift 2;;
        *) echo "unknown option $1"; exit 1;;
    esac
done
[ -d "$ROMS" ] || { echo "usage: pgo.sh --roms <folder with ${PREFIX}<game>.zip files>"; exit 1; }
command -v qemu-arm-static >/dev/null || { echo "qemu-arm-static not found (install qemu-user-static)"; exit 1; }
export PDX
SYSROOT=$(mktemp -d); WORK=$(mktemp -d)
trap 'rm -rf "$SYSROOT" "$WORK"' EXIT
ln -s "$PDX/libraries_from_pandoradx" "$SYSROOT/lib"

rm -rf "$SDL/build_pgo" "$SDL/genesis_plus_gx"
echo "== 1/3 instrumented build"
sh "$HERE/build.sh" OBJDIR=build_pgo EXTRA_CFLAGS="-fprofile-generate" LDFLAGS="-fprofile-generate" >"$WORK/gen.log" 2>&1 \
    || { tail -20 "$WORK/gen.log"; exit 1; }

echo "== 2/3 training ($SECONDS_EACH s a game, qemu-arm; a TERM ends the game cleanly and writes the profile)"
cd "$WORK"
for G in $GAMES; do
    [ -f "$ROMS/$PREFIX$G.zip" ] || { echo "  skip $G (no $PREFIX$G.zip)"; continue; }
    SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE=/dev/null HOME="$WORK" \
    QEMU_LD_PREFIX="$SYSROOT" LD_LIBRARY_PATH="$PDX/libraries_from_pandoradx" \
        timeout -s TERM "$SECONDS_EACH" qemu-arm-static "$SDL/genesis_plus_gx" "$ROMS/$PREFIX$G.zip" >"$WORK/run_$G.log" 2>&1 || true
    echo "  $G: $(grep -c '^system' "$WORK/run_$G.log") started"
done
N=$(find "$SDL/build_pgo" -name '*.gcda' | wc -l)
[ "$N" -gt 0 ] || { echo "no profile data was written"; exit 1; }
echo "  $N profile files"

echo "== 3/3 build with the profile"
find "$SDL/build_pgo" -name '*.o' -delete; rm -f "$SDL/genesis_plus_gx"
sh "$HERE/build.sh" OBJDIR=build_pgo EXTRA_CFLAGS="-fprofile-use -fprofile-correction -Wno-coverage-mismatch" >"$WORK/use.log" 2>&1 \
    || { tail -20 "$WORK/use.log"; exit 1; }
if strings "$SDL/genesis_plus_gx" | grep -q __gcov; then echo "instrumentation left in the binary"; exit 1; fi
ls -l "$SDL/genesis_plus_gx"
echo "PGO build done: $SDL/genesis_plus_gx"
