#!/usr/bin/env python3
"""spu_reg_cache.py <spu_recomp.c> [out.c]   (default out: spu_recomp_rc.c next to it)

Rewrites lifted SPU functions so guest registers live in C locals between calls.

The lifter keeps every register in ctx->gpr[]. A local-store write goes through
a byte pointer, which may alias the context, so the compiler reloads all of them
(and ctx->ls) after each one. Here a function loads the registers it uses, works
on locals, writes back the ones that may have changed (forward dataflow) before
anything that can see the context (calls, channels, transfers, returns), and
loads them again after a call.

Many hot loops end in `bi` to a register that holds the loop's top or its exit
(selb, then bi). When the top is the function's own entry that jump becomes a
goto; through the dispatcher each pass wrote back and reloaded everything.
port/tests/test_spu_reg_cache.py compares the
result with the original.
"""
import re, sys, os
GPR = re.compile(r'ctx->gpr\[(\d+)\]')
LAB = re.compile(r'^\s*(loc_[0-9A-Fa-f]+):\s*;?\s*$')
GOTO = re.compile(r'\bgoto (loc_[0-9A-Fa-f]+);')
FN = re.compile(r'^(static )?void (\w+_spu_func_[0-9A-Fa-f]+)\(spu_context\* ctx\) \{\s*$')
SETS = re.compile(r'ctx->gpr\[(\d+)\] = ')
LEAVES = re.compile(r'SPU_DIRECT\(|SPU_RET\(|SPU_RET_REG\(|\breturn;')

def split_if(s):
    """'if (COND) { BODY }' -> (cond, body) or None"""
    t = s.strip()
    if not t.startswith('if ('): return None
    d = 0
    for i in range(3, len(t)):
        if t[i] == '(': d += 1
        elif t[i] == ')':
            d -= 1
            if d == 0: break
    rest = t[i+1:].strip()
    if not (rest.startswith('{') and rest.endswith('}')): return None
    return t[4:i], rest[1:-1].strip()

PURE = re.compile(r'spu_ls_read128\(ctx,|spu_ls_write128\(ctx,')
def classify(l):
    s = re.sub(r'/\*.*?\*/', '', l).strip()
    if s in ('', ';'): return 'nop'
    m = split_if(s)
    if m:
        assert LEAVES.search(m[1]), l          # a conditional block always leaves
        return 'cleave'
    if 'goto' in s:
        t = GPR.sub('R', s)
        assert 'ctx' not in t and re.match(r'^(if \(.*\) )?goto loc_\w+;$', t), l
        return 'goto'
    t = PURE.sub('LS(', GPR.sub('R', s))
    if 'ctx' not in t and re.match(r'^(R = [^{}]*;|LS\([^{}]*\);)$', t) and 'rdch' not in t: return 'pure'
    if re.match(r'^(ctx->|\{ SPU_DIRECT|SPU_RET)', s) and LEAVES.search(s) and 'spu_drain_call' not in s: return 'leave'
    return 'call'

RW0 = re.compile(r'ctx->gpr\[(\d+)\]\._u32\[0\]')
def loc(s):
    s = RW0.sub(r'RC_W0(r\1)', s).replace('spu_ls_read128(ctx,', 'SPU_LSR(').replace('spu_ls_write128(ctx,', 'SPU_LSW(')
    m = re.match(r'^(\s*)ctx->gpr\[(\d+)\] = (.*);(\s*(?:/\*.*\*/)?\s*;?)$', s)
    if m: return f'{m[1]}r{m[2]} = RC_V({GPR.sub(lambda g: "RC_U(r" + g[1] + ")", m[3])});'
    return GPR.sub(r'RC_U(r\1)', s)

def func(name, body, st):
    entry = int(name.rsplit('_', 1)[1], 16)
    IND = re.compile(r'^ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;$')
    own = re.compile(r'^\{? ?SPU_DIRECT\(ctx, 0x0*%X, %s\); ?\}?$' % (entry, re.escape(name)))
    clean = lambda l: re.sub(r'/\*.*?\*/', '', l).strip()
    top = {}                                   # line -> register that may hold our entry, or -1: always does
    n = len(body); kind = []; lab = {}
    for i, l in enumerate(body):
        m = LAB.match(l)
        if m: lab[m[1]] = i; kind.append('label')
        else: kind.append(classify(l))
    for i, l in enumerate(body):
        t = clean(l)
        if kind[i] == 'leave':
            m = IND.match(t)
            if m: top[i] = int(m[1])
            elif own.match(t): top[i] = -1
        elif kind[i] == 'cleave' and own.match(split_if(t)[1]): top[i] = -1
    regs = set()
    for i, l in enumerate(body):
        if kind[i] in ('pure', 'goto'): regs |= {int(x) for x in GPR.findall(l)}
        if kind[i] == 'cleave': regs |= {int(x) for x in GPR.findall(split_if(re.sub(r'/\*.*?\*/', '', l).strip())[0])}
    npure = sum(k == 'pure' for k in kind)
    if npure < 2: st['skipped'] += 1; return body
    # successors
    succ = []
    for i, l in enumerate(body):
        s = []
        if kind[i] == 'goto':
            s.append(lab[GOTO.search(l)[1]])
            if re.sub(r'/\*.*?\*/', '', l).strip().startswith('if'): s.append(i+1)
        elif kind[i] != 'leave': s.append(i+1)
        if i in top: s.append(0)
        succ.append([x for x in s if x <= n])
    # forward may-dirty
    din = [None]*(n+1); din[0] = 0; work = [0]
    while work:
        i = work.pop()
        if i == n: continue
        d = din[i]
        if kind[i] == 'pure':
            m = SETS.match(body[i].strip())
            if m: d |= 1 << int(m[1])
        elif kind[i] == 'call': d = 0
        for j in succ[i]:
            nd = d if din[j] is None else din[j] | d
            if nd != din[j]: din[j] = nd; work.append(j)
    # backward liveness of the locals (a write-back reads them)
    def fl(i): return din[i] or 0
    lout = [0]*(n+1); lin = [0]*(n+1)
    lin[n] = fl(n)
    ch = True
    while ch:
        ch = False
        for i in range(n-1, -1, -1):
            o = 0
            for j in succ[i]: o |= lin[j]
            k = kind[i]
            if k == 'pure':
                b = body[i].strip(); m = SETS.match(b); u = 0
                for x in GPR.findall(b[m.end():] if m else b): u |= 1 << int(x)
                v = (o & ~(1 << int(m[1])) if m else o) | u
            elif k in ('goto', 'cleave'):
                t = re.sub(r'/\*.*?\*/', '', body[i]).strip()
                t = split_if(t)[0] if k == 'cleave' else t
                v = o
                for x in GPR.findall(t): v |= 1 << int(x)
                if k == 'cleave': v |= fl(i)
            elif k == 'call': v = fl(i)
            elif k == 'leave': v = fl(i) | o | (1 << top[i] if top.get(i, -1) >= 0 else 0)
            else: v = o
            lout[i] = o
            if v != lin[i]: lin[i] = v; ch = True
    bits = lambda m: [r for r in range(128) if m >> r & 1]
    wb = lambda m: ' '.join(f'RC_ST({r});' for r in bits(m))
    ld = lambda m: ' '.join(f'RC_LD({r});' for r in bits(m))
    allr = 0
    out = []
    for i, l in enumerate(body):
        k = kind[i]
        if k in ('label', 'nop'): out.append(l)
        elif din[i] is None: continue                         # unreachable
        elif k in ('pure', 'goto'): out.append(loc(l))
        elif k == 'cleave':
            c, b = split_if(re.sub(r'/\*.*?\*/', '', l).strip())
            again = 'if (SPU_RC_STAY(ctx)) goto rc_top; ' if i in top else ''
            out.append(f'        if ({loc(c)}) {{ {again}{wb(fl(i))} {b} }}')
        elif k == 'leave':
            if i in top:
                c = f'(RC_W0(r{top[i]}) & SPU_LS_MASK) == 0x{entry:X}u && ' if top[i] >= 0 else ''
                out.append(f'        if ({c}SPU_RC_STAY(ctx)) goto rc_top;'); st['loops'] += 1
            out.append(f'        {wb(fl(i))}'.rstrip()); out.append(l)
        else:
            out.append(f'        {wb(fl(i))}'.rstrip()); out.append(l); out.append(f'        {ld(lout[i])}'.rstrip())
    if din[n] is not None: out.append(f'        {wb(fl(n))}')
    used = set()
    for x in out: used |= {int(y) for y in re.findall(r'(?<![\w.])r(\d+)\b|RC_(?:LD|ST)\((\d+)\)', x) for y in y if y}
    head = []
    if used: head.append('        rc_reg ' + ', '.join(f'r{r}' for r in sorted(used)) + ';')
    head.append('        uint8_t* const ls_ = ctx->ls; (void)ls_;')
    head.append(f'        {ld(lin[0])}'.rstrip())
    if any('goto rc_top;' in x for x in out): head.append('rc_top:;')
    st['done'] += 1
    return [x for x in head + out if x.strip()]

def main():
    src = sys.argv[1]; dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(src), 'spu_recomp_rc.c')
    L = open(src, encoding='utf-8', newline='').read().replace('\r\n', '\n').split('\n')
    st = dict(done=0, skipped=0, loops=0); out = []; i = 0; inc = False
    while i < len(L):
        m = FN.match(L[i])
        if not m:
            out.append(L[i])
            if not inc and L[i].startswith('#include "spu_recomp.h"'):
                out.append('#include "spu_reg_cache.h"   /* scripts/spu_reg_cache.py wrote this file from spu_recomp.c */'); inc = True
            i += 1; continue
        j = i + 1
        while L[j] != '}': j += 1
        out.append(L[i]); out += func(m[2], L[i+1:j], st); out.append('}'); i = j + 1
    assert inc, 'no spu_recomp.h include'
    open(dst, 'w', encoding='utf-8', newline='\n').write('\n'.join(out))
    print(src, st)
main()
