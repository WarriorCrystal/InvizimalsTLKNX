#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."; source env.sh; mkdir -p runs
clang -O2 -w ${TEST_CFLAGS:-} -DSPU_USE_DISPATCH_MT -Itools/ps3recomp/runtime/spu -Itools/ps3recomp/include -Itools/ps3recomp/runtime/platform -o runs/dmafast.exe port/tests/test_spu_dma_fast.c
runs/dmafast.exe
