#!/usr/bin/env bash
# Native skinning loops against the lifted job, bit for bit. Needs the lifted port/spu.
set -euo pipefail
cd "$(dirname "$0")/../.."; source env.sh; mkdir -p runs/skintest
clang -O2 -w ${TEST_CFLAGS:-} -DSPU_USE_DISPATCH_MT -Itools/ps3recomp/runtime/spu -Itools/ps3recomp/include -Itools/ps3recomp/runtime/platform -o runs/skintest/t.exe \
  port/tests/test_spu_skin.c port/spu_skin_host.c port/spu/spujob_eboot_46BB80/spu_recomp.c
runs/skintest/t.exe
