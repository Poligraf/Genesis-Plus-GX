# Genesis Plus GX on Pandory DX

Based on upstream commit `2499cd3e3d1d8b7d0130d8b2825adb4cc608b2c0` (see `UPSTREAM_COMMIT`). Only new files; no core or upstream
front-end file is changed, so upstream updates merge cleanly.

| File | What |
|---|---|
| `sdl/pandory/pdx_main.c` | the front end (replaces `sdl/sdl2/main.c` for this build) |
| `sdl/pandory/startfilter.h`, `tests/start_test.c` | cabinet Start keys + 1+2 chord (unit-tested) |
| `sdl/pandory/font8x13.h` | menu font (X11 misc-fixed 8x13, public domain) |
| `sdl/Makefile.pandory` | derived from `Makefile.sdl2` |
| `sdl/pandory/build.sh` | cross-build with the pandorydx-toolchain |
| `sdl/pandory/genesis.sh`, `README.txt` | launcher and the cabinet README that go in the zip |

## Build
```sh
git clone --depth 1 https://github.com/Poligraf/pandorydx-toolchain ~/pandorydx-toolchain
git clone --depth 1 --branch release-2.0.7 https://github.com/libsdl-org/SDL ~/SDL-2.0.7     # headers only
PDX=~/pandorydx-toolchain SDL207=~/SDL-2.0.7 sdl/pandory/build.sh      # -> sdl/genesis_plus_gx
```
Host build for testing (x86, any SDL2): `make -f Makefile.pandory ARCH="" CC=gcc NAME=gpgx_host OBJDIR=/tmp/obj` in `sdl/`.
Start-key test: `gcc -std=c99 -Isdl/pandory sdl/pandory/tests/start_test.c && ./a.out` prints `start keys ok`.

## Speed notes
Genesis Plus GX has no dynamic recompiler or ARM-assembly CPU core in this commit (the 68000 and Z80 are C interpreters), so
nothing of that kind is used. What the port does instead: `-O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4`; 32-bit core output uploaded
straight to an SDL ARGB8888 texture (no per-frame pixel conversion); texture upload + `SDL_RenderPresent` on a second thread
(one GL context hand-over; falls back to one thread if the hand-over fails); a frame that ends more than half a frame late
leaves the next picture undrawn (never two in a row, `noskip` file turns it off); the Nuked YM2612/YM2413 cores are not built
in; the core's own sound-quality settings are untouched. `GPGX_PROFILE=1` (the `debug` file) prints emu / sound / picture / wait
milliseconds per frame, so the next step can be chosen from numbers.

## Environment
`GPGX_PROFILE=1`, `GPGX_FRAMESKIP=0`, `GPGX_RENDER_THREAD=0`, `GPGX_VOLUME=0..100`, `GPGX_ROM_DIR=<folder>`, `GPGX_WINDOWED=1`.
