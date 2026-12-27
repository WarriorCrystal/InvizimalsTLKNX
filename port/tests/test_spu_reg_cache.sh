#!/usr/bin/env bash
# test_spu_reg_cache.sh [cases] [dir...]: original lift against spu_recomp_rc.c. Needs the lifted port/spu.
set -euo pipefail
cd "$(dirname "$0")/../.."; source env.sh
N=${1:-20}; shift || true; [ $# -gt 0 ] || set -- port/spu/*/ arena/spu/spu_0000_at_003E1D80/ arena/spu/spu_0001_at_003F2C00/
I="-Itools/ps3recomp/runtime/spu -Itools/ps3recomp/include -Itools/ps3recomp/runtime/platform -Iport"
one() { d=${1%/}; [ -f $d/spu_recomp_rc.c ] || return 0; n=$(basename $d); w=runs/rctest/$n; mkdir -p $w
  B='s/goto (loc_[0-9A-Fa-f]+|rc_top);/{ t_tick(); goto \1; }/; s#\.\./\.\./runtime/spu/##; s/__attribute__\(\(constructor\)\)//'
  sed -E "$B; s/${n}_spu_(func|recomp)/OLD_spu_\1/g" $d/spu_recomp.c > $w/old.c
  # (a loop back to the own entry leaves ctx->pc, which nothing reads inside a function, as it was)
  sed -E "$B; s/== (0x[0-9A-F]+u) \&\& SPU_RC_STAY\(ctx\)/== \1 \&\& ((ctx->pc = \1), 1)/" $d/spu_recomp_rc.c > $w/new.c
  sed -E "s/${n}_spu_(func|recomp)/OLD_spu_\1/g; s#\.\./\.\./runtime/spu/##" $d/spu_recomp.h > $w/old.h; sed -i 's/"spu_recomp.h"/"old.h"/' $w/old.c
  printf 'void t_tick(void);\n' > $w/b.h
  printf 'void OLD_spu_recomp_register(void); void %s_spu_recomp_register(void);\nvoid t_reg_old(void){OLD_spu_recomp_register();} void t_reg_new(void){%s_spu_recomp_register();}\n' $n $n > $w/reg.c
  clang -O2 -w '-DSPU_RC_STAY(c)=1' ${TEST_CFLAGS:-} -include $w/b.h -I$w -I$d $I -o $w/t.exe port/tests/test_spu_reg_cache.c $w/old.c $w/new.c $w/reg.c 2> $w/err.txt || { echo "$n: build failed"; head -5 $w/err.txt; return 1; }
  echo "$n: $(timeout ${LIMIT:-60} $w/t.exe $N 2>/dev/null || true)"; }
for d in "$@"; do one $d & while [ $(jobs -rp | wc -l) -ge 6 ]; do wait -n || true; done; done; wait
