#!/bin/sh
# Cross-build Genesis Plus GX for Pandory DX (run from anywhere).
#   PDX=/path/to/pandorydx-toolchain  SDL207=/path/to/SDL-release-2.0.7 (only its include/ folder is used)  ./build.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
PDX=${PDX:-$HOME/pandorydx-toolchain}
SDL207=${SDL207:-$HOME/SDL-2.0.7}
T=$PDX/existing_toolchain_gcc_6.3.1_linaro/bin/arm-linux-gnueabihf
L=$PDX/libraries_from_pandoradx
[ -x $T-gcc ] || { echo "toolchain not found at $PDX (set PDX=)"; exit 1; }
[ -f $SDL207/include/SDL.h ] || { echo "SDL 2.0.7 headers not found at $SDL207/include (set SDL207=)"; exit 1; }
cd "$HERE/.."
make -f Makefile.pandory -j"$(nproc)" CC=$T-gcc \
  SDL_INC="-I$SDL207/include -D_REENTRANT" \
  SDL_LIBS="$L/libSDL2-2.0.so.0.7.0 $L/libz.so.1 -Wl,-rpath-link,$L -Wl,--allow-shlib-undefined" \
  "$@"
