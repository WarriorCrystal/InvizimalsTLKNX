#!/usr/bin/env bash
# nsp.sh <path/to/prod.keys>: dist/switch/invizimals.nsp, an installable title (01001a5b1e500000).
# It holds only the launcher; the programs and the game's files are on the SD card (build.sh), so a new
# build needs new .nro files there and no new install.
# The keys are the console's own, needed by hacBrewPack. They are read in place; the filtered list it
# insists on lives in the system's temp folder for the length of the call.
set -euo pipefail
cd "$(dirname "$0")/../.."; R="$(pwd -W)"; D=$R/tools/devkitpro; G=$D/devkitA64/bin/aarch64-none-elf-gcc.exe
export DEVKITPRO=$D
KEYS=$1; TID=01001a5b1e500000
[ -f "$KEYS" ] || { echo "no keys at $KEYS"; exit 1; }
W=build/nsp_$(date +%s); mkdir -p $W/exefs $W/control $W/nsp dist/switch; source env.sh; L=port/switch/launcher
A="-march=armv8-a -mtune=cortex-a57 -mtp=soft -fPIE"
$G $A -g -O2 -Wall -ffunction-sections -D__SWITCH__ -I$D/libnx/include -c $L/main.c -o $W/main.o
$G $A -c $L/trampoline.s -o $W/tramp.o
$G $A -specs=$D/libnx/switch.specs -Wl,-wrap,exit $W/main.o $W/tramp.o -L$D/libnx/lib -lnx -o $W/launcher.elf
T=$D/tools/bin
$T/elf2nso.exe $W/launcher.elf $W/exefs/main > /dev/null
$T/npdmtool.exe $L/npdm.json $W/exefs/main.npdm 2>&1 | grep -v "not present" || true
# A version of its own each time: with the same name-and-icon part as the installed title, DBI skips it
# as present and then deletes it with the old title, which leaves an icon without name or picture.
$T/nacptool.exe --create "Invizimals: The Lost Kingdom" "Switch port" "0.1.$(date +%y%m%d%H%M)" $W/control/control.nacp --titleid=$TID
cp game/icon.jpg $W/control/icon_AmericanEnglish.dat
K=$(mktemp); trap 'rm -f "$K"' EXIT
tr -d '\r' < "$KEYS" | awk -F' *= *' 'length($2) == 32 || length($2) == 64' > "$K"
( cd $W && $R/tools/hacbrewpack.exe -k "$(cygpath -m "$K")" --titleid $TID --exefsdir exefs --noromfs --controldir control \
    --nologo --nspdir nsp --keygeneration 1 ) > $W/pack.log 2>&1 || { tail -5 $W/pack.log; exit 1; }
# A higher version each time (hours since 2026, in the console's steps of 65536): installers skip a title they have in the same one.
V=$(( ($(date +%s) - 1767225600) / 3600 * 65536 ))
echo "${KEYS//\\//}" | python scripts/nsp_version.py $W/nsp/$TID.nsp dist/switch/invizimals.nsp $V
ls -la dist/switch/invizimals.nsp
