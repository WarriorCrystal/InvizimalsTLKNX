#!/usr/bin/env bash
# build.sh story|arena: the Switch program of one of the two games, as dist/switch/sd/switch/invizimals/<story|battle>.nro.
# JOBS=<n>: how many files to compile at once.
set -euo pipefail
cd "$(dirname "$0")/../.."; source env.sh; unset CC CXX; R="$(pwd -W)"; export DEVKITPRO="$R/tools/devkitpro"
case "$1" in
  story) N=InvizimalsStory O=story Z=ON SPU=port/spu T="Invizimals: The Lost Kingdom";;
  arena) N=InvizimalsArena O=battle Z=OFF SPU=arena/spu T="Invizimals: Battle Mode";;
  *) echo "story or arena"; exit 1;; esac
B=build/switch-$1; T_=tools/devkitpro/tools/bin; D=dist/switch/sd/switch/invizimals
# profiles/<game>.profdata: how often each piece of the recompiled code ran in play. The compiler lays the code out by it,
# which the console's small caches need. Counts only, no game code.
cmake -S port -B $B -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$R/port/switch/toolchain.cmake" -DPORT_NAME=$N -DPORT_EDGE_ZLIB=$Z \
  -DPS3RECOMP_DIR="$R/tools/ps3recomp" -DRECOMP_DIR="$R/$1/recompiled_rc" -DSPU_DIR="$R/$SPU" -DPython3_EXECUTABLE="$R/tools/python/python.exe" \
  -DSDL2_DIR="$R/tools/devkitpro/portlibs/switch/lib/cmake/SDL2" -DPS3RECOMP_FFMPEG_RUNTIME=ON -DPS3RECOMP_FFMPEG_INCLUDE_DIR="$R/build/ffmpeg-switch/include" \
  -DPS3RECOMP_FFMPEG_STATIC_DIR="$R/build/ffmpeg-switch/lib" -DPPU_CLANG=ON -DLIFT_PROFILE="$R/profiles/$1.profdata"
cmake --build $B -j"${JOBS:-4}"
E=$B/$N; [ ! -f $E.elf ] || E=$E.elf
mkdir -p $D
$T_/nacptool.exe --create "$T" "PC/Switch port" "1.0.1" $B/app.nacp
$T_/elf2nro.exe $E $D/$O.nro --nacp=$B/app.nacp --icon=game/icon.jpg
