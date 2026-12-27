"""spu_skip_mlaa.py <spu_recomp.c>...: let the lifted Edge MLAA task skip its pixel kernels.

The renderer replays the game's anti-aliasing round trip on the GPU
(GCM_BLIT_GPU=1), so nobody looks at what these SPU tasks compute, yet the five
of them cost more than a processor core. Three kernels (edge detection, threshold,
edge list) only read and write the task's own memory and return: with the
guard they return at once and the task keeps its signalling. The edge list must
come back empty (its end, r3, = its start, r8): built from pixels nobody
computed it would be nonsense. The kernel that sorts each row into lists (Story
0x7E90) is left alone: the task needs its end pointers and hangs without them.
SPU_MLAA=1 runs everything.

Run after lifting; a file already patched is left alone. The kernels are found by
the instructions they start with, so it works on both games.
"""
import re, sys

SIGS = {   # first operations of each kernel
    'edges':     'ai ls_read128 sf ls_read128 ai ls_read128 ai ls_read128 sf ls_read128 sf ls_read128 ai ls_read128',
    'threshold': 'ls_read128 ls_read128 ls_read128 ls_read128 ls_read128 ls_read128 ls_read128 ls_read128 shufb shufb ai ls_read128 ilhu ls_read128',
    'list':      'ls_read128 ls_read128 ls_read128 ls_read128 ls_read128 shufb ls_read128 il ls_read128 ls_read128 shli ls_read128 ls_read128 ls_read128',
}
GUARD = '''/* spu_skip_mlaa.py */
static int spu_skip_mlaa(void)
{
    static int v = -1;
    if (v < 0) { const char* m = getenv("SPU_MLAA"); const char* g = getenv("GCM_BLIT_GPU");
                 v = !(m && *m == '1') && g && *g == '1'; }
    return v;
}
'''
for path in sys.argv[1:]:
    s = open(path, newline='').read()
    if 'spu_skip_mlaa.py' in s: print(path, 'already patched'); continue
    found = {}
    for m in re.finditer(r'\nvoid (\w+_spu_func_\w+)\(spu_context\* ctx\) \{', s):
        ops = ' '.join(re.findall(r'= spu_(\w+)\(', s[m.end():m.end() + 2500])[:14])
        for k, sig in SIGS.items():
            if ops == sig: found.setdefault(k, []).append(m)
    if sorted(found) != sorted(SIGS) or any(len(v) != 1 for v in found.values()):
        print(path, 'not patched, kernels found:', {k: len(v) for k, v in found.items()}); continue
    for k, m in sorted(((k, v[0]) for k, v in found.items()), key=lambda e: -e[1].end()):
        s = s[:m.end()] + '\n        if (spu_skip_mlaa()) { %sSPU_RET(ctx); }' % ('ctx->gpr[3] = ctx->gpr[8]; ' if k == 'list' else '') + s[m.end():]
    first = min(v[0].start() for v in found.values())
    at = s.index('\nvoid ') + 1
    s = s[:at] + GUARD + s[at:]
    if '<stdlib.h>' not in s: s = '#include <stdlib.h>\n' + s
    open(path, 'w', newline='').write(s)
    print(path, 'patched:', ', '.join(f'{k}={v[0].group(1)[-8:]}' for k, v in sorted(found.items())))
