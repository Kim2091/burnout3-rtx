#!/usr/bin/env bash
# setup_build.sh OUT [linux|windows]: builds the setup program (src/b3setup). windows: needs LLVM_MINGW=<llvm-mingw> and MSYS2=<folder with mingw64/: SDL3, zlib> as tools/native/build_win_cross.py.
# The program holds none of the game's code: neither gen/ nor src/libs/ is compiled into it (checked at the end).
set -euo pipefail
cd "$(dirname "$0")/.."; OUT=$(realpath -m "${1:?folder}"); T=${2:-linux}; mkdir -p "$OUT/obj-$T"
SRC="src/b3setup/main.cpp src/b3setup/setup.cpp src/b3launcher/draw.cpp src/b3launcher/font.cpp src/b3launcher/gameart.cpp src/b3launcher/update_net.cpp src/b3launcher/update.cpp src/b3launcher/spawn.cpp
 src/b3asset/discfs.cpp src/b3asset/enviro.cpp src/b3asset/gs_memory.cpp src/b3asset/raster.cpp src/b3asset/bc.cpp src/b3asset/png.cpp src/b3asset/hdpack.cpp src/b3asset/export.cpp src/b3mod/mods.cpp src/b3settings/page.cpp src/b3settings/settings.cpp"
if [ "$T" = windows ]; then
  B=$LLVM_MINGW/bin; CXX=$B/x86_64-w64-mingw32-clang++; CC=$B/x86_64-w64-mingw32-clang; S=$MSYS2/mingw64; INC=-I$S/include
  LINK="-mwindows -static $S/lib/libSDL3.a -L$S/lib -lz -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32 -lsetupapi -lshell32 -ldinput8 -lwinhttp -lcomdlg32"; EXE=$OUT/burnout3-rtx.exe
else
  CXX=${CXX:-g++}; CC=${CC:-gcc}; INC=$(pkg-config --cflags sdl3); LINK="$(pkg-config --libs sdl3) -lz -ldl -lpthread"; EXE=$OUT/burnout3-rtx
fi
export CXX CC INC OUT T; F="-O2 -DNDEBUG -MMD -Iinclude -Isrc -ffile-prefix-map=$PWD=."; export F
one(){ o=$OUT/obj-$T/$(echo "$1" | tr / _).o; [ "$o" -nt "$1" ] && ! sed 's/^[^:]*://; s/\\$//' "${o%.o}.d" | tr ' ' '\n' | sed '/^$/d' | xargs -r -I{} find {} -newer "$o" 2>/dev/null | grep -q . && return 0
  case $1 in *.c) $CC $F -std=gnu11 -w $INC -c "$1" -o "$o";; *) $CXX $F -std=c++20 -Wall -Wextra $INC ${LISTDEF:-} -c "$1" -o "$o";; esac; }
export -f one; printf '%s\n' $SRC src/b3asset/chd_libchdr.c | xargs -P "${JOBS:-6}" -I{} bash -c 'one {} || exit 255'
objs=$(for s in $SRC src/b3asset/chd_libchdr.c; do echo "$OUT/obj-$T/$(echo "$s" | tr / _).o"; done)
$CXX -s $objs $LINK -o "$EXE"; ! cat "$OUT/obj-$T"/*.d | tr ' ' '\n' | grep -E '(^|/)(gen|src/libs)/' || { echo "game code in the setup program" >&2; exit 1; }
ls -la "$EXE"
