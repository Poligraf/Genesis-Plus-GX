#!/bin/sh
# Host-native button test (CLAUDE.md 8.7). Builds the front end for this PC with -DPANDORY_TEST (never the device build),
# runs check_buttons.py on it, then breaks the key map on purpose (mutants) and requires the test to FAIL each time.
# Usage (any folder):  sh sdl/pandory/tests/buttons_test.sh      needs gcc, make and sdl2-config (SDL 2 dev files)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SDL=$(cd "$HERE/../.." && pwd)              # sdl/
SRC=$SDL/pandory/pdx_main.c
OBJ=build_host_test
W=$(mktemp -d)
cp "$SRC" "$W/orig_pdx_main.c"
restore() { cp "$W/orig_pdx_main.c" "$SRC"; }
trap 'restore' EXIT INT TERM

build() {
    make -C "$SDL" -f Makefile.pandory ARCH= CC=gcc NAME=gpgx_test OBJDIR=$OBJ \
        EXTRA_CFLAGS=-DPANDORY_TEST SDL_INC="$(sdl2-config --cflags)" SDL_LIBS="$(sdl2-config --libs)" \
        > "$W/build.log" 2>&1 || { echo "BUILD FAILED, see $W/build.log"; tail -20 "$W/build.log"; exit 2; }
}

echo "== build (host, -DPANDORY_TEST)"
build
echo "== buttons on the real key map"
python3 -I "$HERE/check_buttons.py" "$SDL/gpgx_test" || { echo "BUTTON TEST FAILED on the real key map"; exit 1; }

# mutants: each one is the bug class the test must catch (a button on the wrong key, a button with no key)
MUT_OK=1
mutant() {
    name=$1; expr=$2
    sed "$expr" "$W/orig_pdx_main.c" > "$SRC"
    if cmp -s "$SRC" "$W/orig_pdx_main.c"; then echo "MUTANT $name: the sed changed nothing (bad mutant)"; MUT_OK=0; restore; return; fi
    build
    if python3 -I "$HERE/check_buttons.py" "$SDL/gpgx_test" > "$W/mut_$name.log" 2>&1; then
        echo "MUTANT $name SURVIVED (the test passed a broken key map)"; MUT_OK=0
    else
        echo "MUTANT $name caught: $(grep -c '^FAIL' "$W/mut_$name.log") FAIL lines"
    fi
    restore
}
echo "== mutants"
mutant "button3_reads_D" 's/SDL_SCANCODE_A, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D,/SDL_SCANCODE_A, SDL_SCANCODE_B, SDL_SCANCODE_D, SDL_SCANCODE_D,/'
mutant "player2_select_unmapped" 's/SDL_SCANCODE_2, SDL_SCANCODE_9 }/SDL_SCANCODE_2, SDL_SCANCODE_UNKNOWN }/'

restore
build
if [ "$MUT_OK" = 1 ]; then echo "BUTTON TEST OK: real key map passes, every mutant is caught"; exit 0; fi
echo "BUTTON TEST: a mutant survived"; exit 1
