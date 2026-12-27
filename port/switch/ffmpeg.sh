#!/usr/bin/env bash
# ffmpeg.sh <FFmpeg source dir> <out dir> <llvm-mingw dir> [jobs]: FFmpeg for the Switch, cut down to what the game's movies need
# (MPEG-4 video, MP3 sound), as static libraries under the LGPL 2.1. Runs in MSYS2 with devkitPro in $DEVKITPRO.
set -e; S=$(cd "$1" && pwd); mkdir -p "$2"; O=$(cd "$2" && pwd); H=$(cd "$3" && pwd); J=${4:-6}; D=${DEVKITPRO:-/opt/devkitpro}; export PATH=$D/devkitA64/bin:$PATH:$H/bin
A="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -ffunction-sections -fdata-sections -D__SWITCH__ -D_GNU_SOURCE -I$D/libnx/include"
mkdir -p "$O/obj"; cd "$O/obj"
[ -f ffbuild/config.mak ] || "$S/configure" --prefix="$O" --enable-cross-compile --cross-prefix=aarch64-none-elf- --arch=aarch64 --cc="aarch64-none-elf-gcc" --host-cc=x86_64-w64-mingw32-clang --target-os=none \
  --extra-cflags="$A" --extra-ldflags="-specs=$D/libnx/switch.specs -march=armv8-a+crc+crypto -mtp=soft -fPIE -L$D/libnx/lib" --extra-libs=-lnx \
  --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample \
  --disable-network --disable-shared --enable-static --enable-pthreads --disable-debug --disable-runtime-cpudetect --enable-decoder=mpeg4,mp3float
make -j"$J" install
