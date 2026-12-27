#!/usr/bin/env bash
# pgo.sh story|arena <run1.profraw> ...: merge the recordings of a PC build with -DPORT_RSX_GL=ON -DPORT_PROFILE_GEN=ON
# (run with LLVM_PROFILE_FILE=<file>) into profiles/<game>.profdata, which build.sh compiles the console's code with.
# Record again after ppu_regs.py or spu_merge.py changes the lifted code: functions that changed are compiled without a profile.
set -euo pipefail
cd "$(dirname "$0")/../.."; source env.sh; g=$1; shift
tools/llvm-mingw/bin/llvm-profdata.exe merge -o profiles/$g.profdata "$@"
tools/llvm-mingw/bin/llvm-profdata.exe show profiles/$g.profdata | tail -4
