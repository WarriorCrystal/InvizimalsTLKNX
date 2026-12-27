"""spu_snd_hook.py: let port/spu_snd.c answer the hot functions of Story's sound programs (Switch only), and step over
their assert function when what it is asked holds (all builds).
Run after lifting (spu_merge.py) and spu_mp3_hook.py; running it again changes nothing."""
import re, os
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'port', 'spu')
# in the order of K[] in spu_snd.c: (first number, addresses)
MODS = {'jobmod_9936a9a1c359_e16B00': [(0, '19300 1F000 1F100 052B0 04F78 05118 04AC0 19D80 1A700 1A280 19C80 1EE80 1EF00')],
        'jobmod_5f3feee35d8b_e11A88': [(13, '14E00 1A080 1A180 14B00 13980 19F00 19F80'), (23, '14400')],
        'jobmod_aae670ee53a2_e0A00': [(20, '08180')], 'jobmod_95db6d272a09_eE430': [(21, '11600'), (24, '11100')], 'jobmod_fb53a8e19094_eAF80': [(22, '0E800'), (25, '0E100')]}
ASSERT = {'jobmod_9936a9a1c359_e16B00': '0001AC50', 'jobmod_5f3feee35d8b_e11A88': '00015BD8'}   # r3: what must not be 0
# These are jumped to from the end of another function, which spu_merge.py joined with them: there too the native one.
TAIL = ['1A280', '14B00', '1EE80', '0E800']

for d, lists in MODS.items():
    P = os.path.join(ROOT, d, 'spu_recomp_rc.c')
    s = open(P, encoding='utf-8', errors='surrogateescape', newline='').read()
    nl = '\r\n' if '\r\n' in s else '\n'; s = s.replace('\r\n', '\n'); hooked = tails = asserts = 0
    for first, addrs in lists:
        for i, a in enumerate(addrs.split()):
            k = first + i; a8 = '000' + a
            if '%s_lifted(' % a8 in s: continue
            m = re.search(r'\nvoid (\w+_spu_func_%s)\(spu_context\* ctx\) \{ (\w+\(ctx, \d+\);) \}' % a8, s)
            assert m, (d, a)
            n = m[1]
            s = s[:m.start()] + ('\n#ifdef __SWITCH__   /* spu_snd_hook.py */\nextern int spu_snd(spu_context* ctx, int k, void (*lifted)(spu_context*));\n'
                'static __attribute__((noinline)) void %s_lifted(spu_context* ctx) { %s }\n'
                'void %s(spu_context* ctx) { if (!spu_snd(ctx, %d, %s_lifted)) %s_lifted(ctx); }\n#else' % (n, m[2], n, k, n, n)) + s[m.start():m.end()] + '\n#endif' + s[m.end():]
            hooked += 1
    L = s.split('\n')
    for i, l in enumerate(L):
        m = re.search(r'goto L_(\w+);$', l)
        if not m or m[1] not in TAIL or ' case ' in l or l.lstrip().startswith('if') or 'spu_snd_hook' in l: continue
        # what the locals hold that the context does not: all assigned since the last call, jump or check, and what that check would store
        regs = set(); j = i - 1
        while not re.search(r'goto |SPU_RET|spu_func_', L[j]):
            r = re.match(r'\s*r(\d+) = ', L[j]); regs |= {int(r[1])} if r else set(); j -= 1
        if 'RC_PEND' in L[j]: regs |= {int(x) for x in re.findall(r'RC_ST\((\d+)\)', L[j])}
        L[i] = '#ifdef __SWITCH__   /* spu_snd_hook.py */\n        ' + ' '.join('RC_ST(%d);' % r for r in sorted(regs)) + \
               ' ctx->pc = 0x%s; %s_spu_func_000%s(ctx); return;\n#else\n%s   /* spu_snd_hook */\n#endif' % (m[1], d, m[1], l)
        tails += 1
    if d in ASSERT:
        f = '%s_spu_func_%s(ctx)' % (d, ASSERT[d])
        for i, l in enumerate(L):
            if f in l and 'spu_link(' in l and '/* assert */' not in l:
                L[i], n = re.subn(r'\{ int32_t _si = ', '/* assert */ if (ctx->gpr[3]._u32[0] == 0) { int32_t _si = ', l, count=1); assert n == 1; asserts += 1
    s = '\n'.join(L)
    open(P, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(s.replace('\n', nl))
    print(d, 'hooked', hooked, 'jumps', tails, 'asserts', asserts)
