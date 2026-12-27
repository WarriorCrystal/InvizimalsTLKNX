"""nir_lists.py <mesa/src/compiler/nir> <out dir>: nir_opcodes.h and nir_intrinsics.h as Mesa's own generators make them, without needing mako."""
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
from nir_opcodes import opcodes
from nir_intrinsics import INTR_OPCODES
for f, names, pre, end, typ in (('nir_opcodes.h', opcodes, 'nir_op_', ('nir_last_opcode', 'nir_num_opcodes'), 'nir_op'),
                                ('nir_intrinsics.h', INTR_OPCODES, 'nir_intrinsic_', ('nir_last_intrinsic', 'nir_num_intrinsics'), 'nir_intrinsic_op')):
    names = sorted(names)
    open(sys.argv[2] + '/' + f, 'w').write('#pragma once\ntypedef enum {\n' + ''.join(f'   {pre}{n},\n' for n in names)
        + f'   {end[0]} = {pre}{names[-1]},\n   {end[1]} = {end[0]} + 1\n}} {typ};\n')
