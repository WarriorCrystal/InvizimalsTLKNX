#!/usr/bin/env python3
"""spu_merge.py [--exact] [--poison] [--out NAME] <image dir>...      (default out: spu_recomp_rc.c in each)

Rebuilds whole guest functions from the lifter's pieces and keeps their registers in C locals.

The lifter (spu_lifter.py) starts a new C function at every address anything jumps to, so one SPU
function comes out as dozens of pieces that tail-call each other, each reading its registers from
ctx->gpr[] and writing them back. Here all pieces joined by direct jumps become one C function with
an entry per piece (any of them may still be called from outside), and:
  - code two pieces both contain is emitted once;
  - `ila $2,next; bie/bid $2` (interrupts on/off) is a jump to a known address, not a lookup;
  - a register is read from the context where it is first used after an entry or a call, and before
    a loop that uses it rather than inside;
  - it is written back only where something outside may read it: before calls, channel waits, exits.
What "may read it" means is worked out over all the images given together (a job module and the
policy module that runs it call each other): a callee's own reads, what callers go on to use, and
for calls nobody can see the SPU ABI (arguments and results in $3-$15, $80-$127 preserved; none for the hand-written policy modules).
A register is two units: the whole of it (rN), and its first word alone (sN, bit N+128 of the masks), which is
all that addresses, counts, loop counters and branches ever look at. Each is computed only where it is wanted,
so that code comes out in ordinary integer registers; a vector one costs a slow move at every such use.
--exact assumes everything is read (port/tests/test_spu_merge.sh compares registers with the plain
lift at every call); --poison writes a marker over each register it leaves out, for a test run.
"""
import re, sys, os, collections
GPR = re.compile(r'ctx->gpr\[(\d+)\]')
LAB = re.compile(r'^\s*loc_([0-9A-Fa-f]+):\s*;?\s*$')
GOTO = re.compile(r'\bgoto loc_([0-9A-Fa-f]+);')
FN = re.compile(r'^(static )?void (\w+_spu_func_[0-9A-Fa-f]+)\(spu_context\* ctx\) \{\s*$')
SETS = re.compile(r'ctx->gpr\[(\d+)\] = ')
CALL = re.compile(r'ctx->host_depth\+\+; (\w+)\(ctx\);')
DIR = re.compile(r'SPU_DIRECT\(ctx, 0x[0-9A-Fa-f]+, (\w+)\)')
TRF = re.compile(r'g_spu_trampoline_fn = (\w+);')
IBR = re.compile(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;')
RW0 = re.compile(r'ctx->gpr\[(\d+)\]\._u32\[0\]')
PURE = re.compile(r'spu_ls_read128\(ctx,|spu_ls_write128\(ctx,')
LEAVES = re.compile(r'SPU_DIRECT\(|SPU_RET\(|SPU_RET_REG\(|\breturn;')
PEND = 'ctx->int_enable && (ctx->event_status & ctx->event_mask)'
ALL = (1 << 128) - 1                   # every whole register
ALLU = (1 << 256) - 1
EXACT = POISON = NOWORD = False
rset = lambda it: sum(1 << r for r in set(it))
def bits(m):
    r = []
    while m: b = m & -m; r.append(b.bit_length() - 1); m ^= b
    return r
W = lambda r: 1 << (r + 128)                # the first word of $r
D = lambda r: 1 << r | 1 << (r + 128)       # all of it
RWH = re.compile(r'ctx->gpr\[(\d+)\]\._u(?:32|16)\[0\]')
def mask(t):
    m = 0
    for x in RWH.findall(t): m |= W(int(x))
    for x in GPR.findall(RWH.sub('', t)): m |= 1 << int(x)
    return m
norm = lambda m: m & ~((m & ALL) << 128)    # what has to be in the context: a whole register has its first word
clean = lambda l: re.sub(r'/\*.*?\*/', '', l).strip()
ABI = rset([0, 1] + list(range(3, 16)) + list(range(80, 128)))      # after a return nobody can see
ARGS = rset(range(1, 16))                                           # a call to an unknown function
image = lambda f: f.split('_spu_func')[0]
addr = lambda f: int(f.rsplit('_', 1)[1], 16)

def split_if(t):
    if not t.startswith('if ('): return None
    d = 0
    for i in range(3, len(t)):
        d += (t[i] == '(') - (t[i] == ')')
        if t[i] == ')' and d == 0: break
    r = t[i+1:].strip()
    return (t[4:i], r[1:-1].strip()) if r.startswith('{') and r.endswith('}') else None

def loc(s):
    s = re.sub(r'ctx->gpr\[(\d+)\]\._u16\[0\]', r'(uint16_t)s\1', RW0.sub(r's\1', s))
    s = re.sub(r'(spu_wrch\(ctx, \w+, )ctx->gpr\[(\d+)\]\)', r'\1RC_N(s\2))', s)
    s = s.replace('spu_ls_read128(ctx,', 'SPU_LSR(').replace('spu_ls_write128(ctx,', 'SPU_LSW(')
    return GPR.sub(r'RC_U(r\1)', s)

# operations on each word by itself: (arguments that are registers, the first word of the result)
WORD = {}
def word(names, n, f):
    for x in names.split(): WORD[x] = (n, f)
for op, e in dict(a='A + B', sf='B - A', andc='A & ~B', orc='A | ~B', nor='~(A | B)', nand='~(A & B)', eqv='~(A ^ B)', xor='A ^ B',
                  ceq='0u - (A == B)', cgt='0u - ((int32_t)A > (int32_t)B)', clgt='0u - (A > B)', cg='(uint32_t)(A + B < A)', bg='(uint32_t)(B >= A)',
                  mpy='(uint32_t)((int32_t)(int16_t)A * (int16_t)B)', mpyu='(A & 0xFFFFu) * (B & 0xFFFFu)', mpyh='((A >> 16) * (B & 0xFFFFu)) << 16',
                  mpyhh='(uint32_t)((int32_t)(int16_t)(A >> 16) * (int16_t)(B >> 16))', mpyhhu='(A >> 16) * (B >> 16)',
                  shl='rc_shl(A, B)', rot='rc_rot(A, B)', rotm='rc_shr(A, 0u - B)', rotma='rc_sar(A, 0u - B)', **{'and': 'A & B', 'or': 'A | B'}).items(): WORD[op] = (2, e)
for op, e in dict(ai='A + (uint32_t)I', sfi='(uint32_t)I - A', andi='A & (uint32_t)I', ori='A | (uint32_t)I', xori='A ^ (uint32_t)I', ceqi='0u - (A == (uint32_t)I)',
                  cgti='0u - ((int32_t)A > (int32_t)I)', clgti='0u - (A > (uint32_t)I)', shli='rc_shl(A, (uint32_t)I)', roti='rc_rot(A, (uint32_t)I)',
                  rotmi='rc_shr(A, 0u - (uint32_t)I)', rotmai='rc_sar(A, 0u - (uint32_t)I)', iohl='A | (uint16_t)I', xshw='(uint32_t)(int32_t)(int16_t)A', clz='rc_clz(A)',
                  mpyi='(uint32_t)((int32_t)(int16_t)A * (int16_t)I)', mpyui='(A & 0xFFFFu) * (uint16_t)I', xsbh='rc_xsbh(A)',
                  andbi='A & (uint8_t)I * 0x01010101u', orbi='A | (uint8_t)I * 0x01010101u', xorbi='A ^ (uint8_t)I * 0x01010101u',
                  andhi='A & (uint16_t)I * 0x00010001u', orhi='A | (uint16_t)I * 0x00010001u', xorhi='A ^ (uint16_t)I * 0x00010001u',
                  ceqbi='rc_ceqb(A, (uint8_t)I * 0x01010101u)', ceqhi='rc_ceqh(A, (uint16_t)I * 0x00010001u)', fsm='0u - (A >> 3 & 1u)').items(): WORD[op] = (1, e)
WORD['selb'] = (3, '(A & ~C) | (B & C)'); WORD['addx'] = (3, 'A + B + (C & 1u)'); WORD['mpya'] = (3, '(uint32_t)((int32_t)(int16_t)A * (int16_t)B) + C')
WORD['ceqb'] = (2, 'rc_ceqb(A, B)'); WORD['ceqh'] = (2, 'rc_ceqh(A, B)')
CONST = dict(il='(uint32_t)(int32_t)I', ila='(uint32_t)I', ilhu='(uint32_t)(I) << 16', ilh='(uint16_t)I * 0x00010001u')
# operands of which only the first word counts (a shift count, an address)
FIRST = {**{x: (1,) for x in 'rotqby rotqbi rotqbybi shlqby shlqbi shlqbybi rotqmby rotqmbi rotqmbybi'.split()},
         **{x: (0,) for x in 'cwd cbd chd cdd fsm fsmh fsmb'.split()}, **{x: (0, 1) for x in 'cwx cbx chx cdx'.split()}}
REGA = re.compile(r'^ctx->gpr\[(\d+)\]$')
IMM = re.compile(r'^-?(0x[0-9A-Fa-f]+|\d+)u?$')
def split_args(t):
    r = ['']; d = 0
    for c in t:
        d += (c == '(') - (c == ')')
        if c == ',' and not d: r.append('')
        else: r[-1] += c
    return [x.strip() for x in r]
def operation(n, t):
    """how to compute $d = t whole and its first word alone: n.v, n.s = (units read, text)"""
    m = re.match(r'^(\w+)\((.*)\)$', t); op = m[1][4:] if m and m[1].startswith('spu_') else None; a = split_args(m[2]) if m else []
    n.s = None; vt = t
    if op in FIRST:
        for i in FIRST[op]:
            r = REGA.match(a[i])
            if r: a[i] = f'RC_N(ctx->gpr[{r[1]}]._u32[0])'
        vt = f'spu_{op}({", ".join(a)})'
    n.v = (mask(vt), f'RC_V({loc(vt)})')
    if op == 'ls_read128': n.s = (mask(a[1]), f'RC_LW(ls_, {loc(a[1])}, 0u)')
    elif op == 'pref_u32' and 'ctx' not in a[0]: n.s = (0, f'(uint32_t)({a[0]})')
    elif op in CONST and len(a) == 1 and IMM.match(a[0]): n.s = (0, CONST[op].replace('I', f'({a[0]})'))
    elif op in ('rotqbyi', 'shlqbyi') and IMM.match(a[1]) and REGA.match(a[0]):
        k = int(a[1].rstrip('u'), 0); r = int(REGA.match(a[0])[1]); k = k & 15 if op == 'rotqbyi' else k & 31
        if k == 0: n.s = (W(r), f's{r}')
        elif k >= 16: n.s = (0, '0u')
        elif k % 4 == 0: n.s = (1 << r, f'RC_LANE(r{r}, {k//4})')
    elif op in WORD:
        k, e = WORD[op]; x = [REGA.match(q) for q in a[:k]]
        a = [re.sub(r'^RC_N\((.*)\._u32\[0\]\)$', r'\1', q) for q in a]; x = [REGA.match(q) for q in a[:k]]
        if all(x) and (len(a) == k or (len(a) == k + 1 and IMM.match(a[k]))) and ('I' in re.findall(r'\b[A-Z]\b', e)) == (len(a) == k + 1):
            g = dict(zip('ABC', (f's{q[1]}' for q in x)))
            if len(a) == k + 1: g['I'] = f'({a[k]})'
            n.s = (rset(int(q[1]) for q in x) << 128, re.sub(r'\b[ABCI]\b', lambda q: g[q[0]], e))
def words_in_memory(S):
    """a word picked out of a quadword just loaded: from memory, instead of out of a vector register"""
    q = {}; ins = 0                         # register -> address it was loaded from; those that hold an insertion control
    for n in S:
        if n.k == 'L' or n.k in 'CIXls': ins = 0
        elif n.d is not None:
            x = re.match(r'^ctx->gpr\[\d+\] = spu_shufb\(.*, ctx->gpr\[(\d+)\]\);', n.t)
            if x and ins >> int(x[1]) & 1: n.v = (n.v[0], n.v[1].replace('spu_shufb(', 'spu_shufb_plain('))
            ins = ins | 1 << n.d if re.match(r'^ctx->gpr\[\d+\] = spu_c[bhwd][dx]\(', n.t) else ins & ~(1 << n.d)
        else: ins &= ~n.df
        if n.k in 'bic': continue
        if n.k != 'p': q = {}; continue
        m = SETS.match(n.t)
        if not m: q = {}; continue          # a store
        d = int(m[1]); t = n.t[m.end():].rstrip('; ')
        x = re.match(r'^spu_rotqby\(ctx->gpr\[(\d+)\], ctx->gpr\[(\d+)\]\)$', t); y = re.match(r'^spu_(rot|shl)qbyi\(ctx->gpr\[(\d+)\], (\d+)\)$', t)
        if x and int(x[1]) in q:
            b = int(x[2]); n.s = (q[int(x[1])][0] | W(b), f'RC_LROT(ls_, {q[int(x[1])][1]}, s{b})')
        elif y and int(y[2]) in q and int(y[3]) % 4 == 0 and int(y[3]) < 16:
            n.s = (q[int(y[2])][0], f'RC_LW(ls_, {q[int(y[2])][1]}, {y[3]}u)')
        for r in [r for r, v in q.items() if r == d or v[0] & D(d)]: del q[r]
        m = re.match(r'^spu_ls_read128\(ctx, (.*)\)$', t)
        if m and not mask(m[1]) & D(d): q[d] = (mask(m[1]), loc(m[1]))

class N:                      # one step of a function
    __slots__ = ('k', 't', 'use', 'df', 'to', 'cond', 'ex', 'chk', 'live', 'ant', 'dirty', 'av', 'pos', 'v', 's', 'd')
    def __init__(s, k, t='', use=0, df=0, to=None, cond=None, ex=None, chk=False):
        s.k, s.t, s.use, s.df, s.to, s.cond, s.ex, s.chk = k, t, use, df, to, cond, ex, chk
        s.d = s.v = s.s = None              # an operation on registers alone: which it sets, and how
    def want(s, o):
        """the units read for those of the result in o"""
        r = 0; v = o >> s.d & 1; w = o >> (s.d + 128) & 1
        if v or (w and not s.s): r |= s.v[0]
        if w and s.s: r |= s.s[0]
        return r

def leave(t):
    """what a transfer out reads: (kind, target)"""
    m = DIR.search(t)
    if m: return ('jump', m[1])
    m = TRF.search(t)
    if m and m[1] != 'spu_indirect_branch': return ('jump', m[1])
    if 'SPU_RET(ctx)' in t or 'SPU_RET_REG(' in t: return ('ret', None)
    if 'spu_stop' in t or 'spu_halt' in t: return ('stop', None)
    return ('all', None)

link = lambda t: D(int(re.search(r'ctx->gpr\[(\d+)\] = spu_link\(', t)[1]))
FLUSH = re.compile(r'SPU_RdInMbox|SPU_WrOut|SPU_RdEvent|SPU_WrEvent|SPU_RdSig')
def parse(name, body):
    """the lifter's lines -> steps; labels are addresses"""
    S = [N('L', to=addr(name))]; ila = {}
    for l in body:
        m = LAB.match(l); t = clean(l)
        if m:
            ila = {}
            if int(m[1], 16) != addr(name) or len(S) > 1: S.append(N('L', to=int(m[1], 16)))
            continue
        if t in ('', ';'): continue
        q = split_if(t)
        if q:
            assert LEAVES.search(q[1]), l
            ex = leave(q[1])
            if ex[0] == 'jump': S.append(N('i' if q[0] == PEND else 'b', q[1], mask(q[0]), to=ex[1], cond=q[0]))
            else: S.append(N('c', q[1], mask(q[0]), cond=q[0], ex=ex))
            continue
        m = GOTO.search(t)
        if m:
            assert re.match(r'^(if \(.*\) )?goto loc_\w+;$', t), l
            c = t[:t.rindex('goto')].strip(); c = c[4:-1] if c else None
            S.append(N('b', '', mask(c or ''), to=int(m[1], 16), cond=c)); continue
        u = PURE.sub('LS(', GPR.sub('R', t))
        if 'ctx' not in u and re.match(r'^(R = [^{}]*;|LS\([^{}]*\);)\s*;?$', u):
            m = SETS.match(t); d = int(m[1]) if m else None
            S.append(N('p', t, mask(t), D(d) if m else 0))
            if m:
                S[-1].d = d; S[-1].use = 0; operation(S[-1], t[m.end():].rstrip('; '))
                m = re.match(r'ctx->gpr\[\d+\] = spu_ila\(0x([0-9A-Fa-f]+)\);', t)
                ila.pop(d, None)
                if m: ila[d] = int(m[1], 16)
            continue
        m = CALL.search(t)
        if m and m[1] != 'spu_indirect_branch': S.append(N('C', t, 0, link(t), ex=m[1])); ila = {}; continue
        if 'host_depth' in t: S.append(N('I', t, mask(re.sub(r'ctx->gpr\[\d+\] = spu_link', '', t)), link(t))); ila = {}; continue
        if re.match(r'^(spu_wrch\(ctx, \w+, ctx->gpr\[\d+\]\);|spu_arch_fence\(\);)$', t):
            S.append(N('w', t, mask(re.sub(r'(spu_wrch\(ctx, \w+, ctx->gpr\[\d+\])\)', r'\1._u32[0])', t)), chk=bool(FLUSH.search(t)))); continue
        m = SETS.match(t)
        if m and re.match(r'^ctx->gpr\[\d+\] = (spu_rdch\(ctx, \w+\)|spu_pref_u32\(spu_rchcnt\(ctx, \w+\)\));$', t):
            S.append(N('w', t, 0, D(int(m[1])), chk=bool(FLUSH.search(t)))); ila.pop(int(m[1]), None); continue
        if LEAVES.search(t):
            if m:                                   # $r = link; branch
                assert re.match(r'^ctx->gpr\[\d+\] = spu_link\(0x[0-9A-Fa-f]+\);', t), l
                a, t = t.split(';', 1); t = t.strip(); S.append(N('p', a + ';', 0, D(int(m[1])))); S[-1].d = int(m[1]); operation(S[-1], a[m.end():].strip())
            ex = leave(t); m = IBR.search(t)
            if ex[0] == 'jump': S.append(N('b', t, to=ex[1])); assert re.match(r'^\{? ?SPU_DIRECT\(ctx, \w+, \w+\); ?\}?$', t), l
            elif m and int(m[1]) in ila:
                pre = t[:m.start()].strip()
                if pre: S.append(N('w', pre))
                S.append(N('b', '', to=image(name) + '_spu_func_%08X' % ila[int(m[1])], chk='int_enable = 1' in pre))
                S[-1].ex = 'const'
            else:
                if m: S.append(N('s', '', W(int(m[1])), to=[]))
                S.append(N('l', t, mask(t), ex=ex))
            continue
        S.append(N('X', t))                         # anything else sees the whole context
    if not NOWORD: words_in_memory(S)
    else:
        for n in S: n.s = None
    return S

class Image: pass
def load(d):
    im = Image(); im.dir = d; L = open(os.path.join(d, 'spu_recomp.c'), encoding='utf-8', newline='').read().replace('\r\n', '\n').split('\n')
    im.head = []; im.tail = []; im.f = collections.OrderedDict(); im.stat = collections.Counter(); i = 0; inc = False
    while i < len(L):
        m = FN.match(L[i])
        if not m:
            (im.tail if im.f else im.head).append(L[i])
            if not inc and L[i].startswith('#include "spu_recomp.h"'):
                inc = True; im.head.append('#include "spu_reg_cache.h"   /* scripts/spu_merge.py wrote this file from spu_recomp.c */')
            i += 1; continue
        assert not m[1], 'static function'
        j = i + 1
        while L[j] != '}': j += 1
        im.f[m[2]] = (parse(m[2], L[i+1:j]), L[i+1:j]); i = j + 1
    assert inc
    return im

def components(im):
    P = {f: f for f in im.f}
    def find(x):
        while P[x] != x: P[x] = P[P[x]]; x = P[x]
        return x
    for f, (S, _) in im.f.items():
        for n in S:
            if n.k in 'bi' and isinstance(n.to, str) and n.to in P: P[find(f)] = find(n.to)
    C = collections.OrderedDict()
    for f in sorted(im.f, key=addr): C.setdefault(find(f), []).append(f)
    return [Comp(im, v) for v in C.values()]

class Comp:
    def __init__(s, im, fs):
        s.im, s.fs = im, fs; own = set(fs); at = {addr(f): f for f in fs}
        # where each address's code is emitted: its first copy, if the copies agree
        def block(S, i):
            r = []
            for n in S[i+1:]:
                if n.k in 'bclsi' and n.k != 'i': break
                if n.k not in 'Li': r.append(n.t)
            return r
        occ = {}
        for f in fs:
            for i, n in enumerate(im.f[f][0]):
                if n.k == 'L': occ.setdefault(n.to, []).append((f, i))
        canon = {}
        for a, o in occ.items():
            keep = []
            for f, i in o:
                b = block(im.f[f][0], i)
                for (g, j, c) in keep:
                    if c[:len(b)] == b[:len(c)]: canon[f, a] = (g, a); break
                else: keep.append((f, i, b)); canon[f, a] = (f, a)
            im.stat['variants'] += len(keep) - 1
        name = lambda f, a: canon[f, a]
        out = []
        preds = collections.Counter(addr(n.to) for f in fs for n in im.f[f][0] if n.k == 'b' and isinstance(n.to, str))
        orph = [a for a in at if not preds[a]]
        # addresses the function loads as constants: targets of its computed jumps (a decoder's loop picks its next
        # step that way), and what a register-relative load of one looks like
        const = {int(x, 16) for f in fs for n in im.f[f][0] if n.k == 'p' for x in re.findall(r'spu_ila\(0x([0-9A-Fa-f]+)\)', n.t)} & set(at)
        for f in fs:
            cut = False
            for i, n in enumerate(im.f[f][0]):
                if n.k == 'L':
                    c = name(f, n.to)
                    if c != (f, n.to):
                        if not cut and i: out.append(N('b', to=c))
                        cut = True; continue
                    cut = False; out.append(N('L', to=c)); continue
                if cut: continue
                m = N(n.k, n.t, n.use, n.df, n.to, n.cond, n.ex, n.chk); m.d, m.v, m.s = n.d, n.v, n.s
                if n.k == 'b':
                    if isinstance(n.to, str):
                        if n.to not in own:          # no such piece: leave as the lifter did
                            assert n.ex != 'const', n.to
                            m = N('c' if n.cond else 'l', n.t, n.use, cond=n.cond, ex=('all', None))
                        else:
                            m.to = name(n.to, addr(n.to)); m.chk = (addr(n.to), n.chk)
                    else: m.to = name(f, n.to); m.chk = None
                elif n.k == 'i': assert n.to in own; m.to = name(n.to, addr(n.to))
                elif n.k == 's': m.to = [name(at[a], a) for a in sorted(const | set(sorted(set(orph + [addr(f)]) - const)[:max(0, 40 - len(const))]))]
                out.append(m)
        s.entry = {f: name(f, addr(f)) for f in fs}
        s.S = s.prune(out)
        # a policy module is hand-written: its callers and helpers keep to no convention
        s.hand = EXACT or 'spupm_' in im.prefix; s.ret = ALL if s.hand else ABI
        s.name = im_name(im) + '_spu_whole_%08X' % addr(fs[0])
    def prune(s, S):
        for i, n in enumerate(S): n.pos = i
        lab = {n.to: i for i, n in enumerate(S) if n.k == 'L'}; seen = set(); wk = [lab[e] for e in s.entry.values()]
        while wk:
            i = wk.pop()
            if i in seen: continue
            seen.add(i); wk += succ(S, lab, i)
        S = [n for i, n in enumerate(S) if i in seen]
        s.lab = {n.to: i for i, n in enumerate(S) if n.k == 'L'}
        for i, n in enumerate(S): n.pos = i; n.live = 0
        # a backward jump that was a tail call looked for a pending interrupt first; so does this one
        for i, n in enumerate(S):
            if n.k == 'b' and n.chk:
                j = s.lab[n.to]; a, force = n.chk
                n.chk = a if (force or j <= i) and not (j + 1 < len(S) and S[j+1].k == 'i') else None
        return S
    def need(s, n):
        """registers something reads after leaving at n"""
        if n.k in 'iCb': raise ValueError
        if s.hand and n.ex[0] != 'jump': return ALL
        k = n.ex[0]
        return norm((s.ret if k == 'ret' else ABI if k == 'stop' else s.ret | ABI | s.swlive()) | mask(n.t) | (W(0) if 'SPU_RET(' in n.t else 0) | rset(int(x) for x in re.findall(r'SPU_RET_REG\(ctx, (\d+)\)', n.t)) << 128)
    def swlive(s):
        # a computed jump: into this function's own pieces that nothing jumps to directly (a switch) or whose
        # address it loads,
        # back to a caller, or on to another function
        return rset(r for n in s.S if n.k == 's' for t in n.to for r in bits(s.S[s.lab[t]].live))
    def liveness(s, grew):
        S, lab = s.S, s.lab; ch = True; n0 = len(S)
        while ch:
            ch = False
            for i in range(n0-1, -1, -1):
                n = S[i]; o = S[i+1].live if i + 1 < n0 else 0
                if n.k == 'L': v = o
                elif n.d is not None: v = (o & ~D(n.d)) | n.want(o)
                elif n.k in 'pw': v = (o & ~n.df) | n.use
                elif n.k == 'b': v = S[lab[n.to]].live | (o if n.cond else 0) | n.use
                elif n.k == 'i': v = o | S[lab[n.to]].live
                elif n.k == 's':
                    v = o | n.use
                    for t in n.to: v |= S[lab[t]].live
                elif n.k == 'c': v = o | n.use | s.need(n)
                elif n.k == 'l': v = s.need(n) | n.use
                elif n.k == 'X': v = ALL
                else:
                    g = None if n.k == 'I' else WHO.get(n.ex)
                    o = norm(o)
                    if g and (g.ret | o) != g.ret: g.ret |= o; grew.add(g)
                    if EXACT: v = ALL
                    else: v = norm((g.S[g.lab[g.entry[n.ex]]].live if g else ALL if s.hand else ARGS | n.use) & ~n.df | (o & ~n.df)) | n.use
                if v != n.live: n.live = v; ch = True
    def place(s):
        """soon-used registers, unsaved ones, and which are in locals at each step"""
        S, lab, n0 = s.S, s.lab, len(s.S)
        for i, n in enumerate(S):
            if n.d is not None: o = S[i+1].live if i + 1 < n0 else 0; n.use, n.df = n.want(o), o & D(n.d)
            n.ant = 0; n.dirty = None; n.av = ALLU
        ch = True
        while ch:
            ch = False
            for i in range(n0-1, -1, -1):
                n = S[i]; o = S[i+1].ant if i + 1 < n0 else 0
                if n.k in 'CIX': v = 0
                elif n.k == 'l': v = n.use if n.k != 'l' else 0
                elif n.k == 'b': v = S[lab[n.to]].ant | (o if n.cond else 0) | n.use
                elif n.k == 's':
                    v = o | n.use
                    for t in n.to: v |= S[lab[t]].ant
                else: v = (o & ~n.df) | n.use
                if v != n.ant: n.ant = v; ch = True
        s.full = [0]*n0; wk = collections.deque(range(n0))       # the same without regard to who reads them
        while wk:
            i = wk.popleft(); n = S[i]; d = 0 if n.k in 'CIX' else s.full[i] | n.df
            for j in succ(S, lab, i):
                if s.full[j] | d != s.full[j]: s.full[j] |= d; wk.append(j)
        # loops: registers used inside come in before the top
        pred = [[] for _ in S]
        for i in range(n0):
            for j in succ(S, lab, i): pred[j].append(i)
        ent = {lab[e] for e in s.entry.values()}
        use = [n.use if n.k not in 'l' else 0 for n in S]
        s.want = [0]*n0
        for j, n in enumerate(S):
            if n.k != 'L': continue
            back = [i for i in pred[j] if i >= j]
            if back:
                u = 0
                for i in range(j, max(back) + 1): u |= use[i]
                s.want[j] = u & n.ant & n.live
        s.flush = [0]*n0
        for rnd in range(3):
            while True:
                s.dirt(); s.avail(pred, ent); more = False
                # unsaved on one way in, not in a local on another: load it there if it is used soon,
                # else save it on the first (loading everything on each pass of a loop costs more)
                for j, n in enumerate(S):
                    if n.k != 'L' or not s.din[j]: continue
                    v = 0
                    for i in pred[j]: v |= s.din[j] & ~s.aout(i)
                    v &= ~s.want[j]
                    if v: s.flush[j] |= v; more = True
                if not more: break
            if rnd == 2: break
            for j, n in enumerate(S):
                if n.k != 'L' or len(pred[j]) + (j in ent) < 2: continue
                c = collections.Counter()
                for i in pred[j]:
                    for r in bits(s.aout(i) & n.ant & n.live): c[r] += 1
                s.want[j] |= rset(r for r, k in c.items() if 2*k >= len(pred[j]))
    def aout(s, i):
        n = S_av = s.S[i]
        return (0 if n.k in 'CIX' else n.av | n.use | n.df)
    def dirt(s):
        S, lab, n0 = s.S, s.lab, len(s.S)
        s.din = [0]*n0; wk = collections.deque(range(n0))
        while wk:
            i = wk.popleft(); d = s.dout(i)
            for j in succ(S, lab, i):
                v = (s.din[j] | d) & S[j].live & ~s.flush[j]
                if v != s.din[j]: s.din[j] = v; wk.append(j)
    def dout(s, i):
        n = s.S[i]; return 0 if n.k in 'CIX' else s.din[i] | n.df
    def avail(s, pred, ent):
        S = s.S
        for n in S: n.av = ALLU
        ch = True
        while ch:
            ch = False
            for j, n in enumerate(S):
                v = ALLU
                for i in pred[j]: v &= s.aout(i)
                if j in ent: v = 0
                if n.k == 'L': v |= s.want[j] | s.din[j]
                if v != n.av: n.av = v; ch = True
    def emit(s):
        S, lab, o = s.S, s.lab, []
        st = lambda m: ' '.join(f'RC_ST({r});' if r < 128 else f'RC_STW({r-128});' for r in bits(norm(m))); used = set()
        def ST(i, need, skip=0):
            d = s.din[i] & need; no = s.full[i] & ~need & ~skip; used.update(bits(d)); im = s.im.stat; k = S[i].k; im['st ' + k] += len(bits(d)); im['left out ' + k] += len(bits(no))
            if not POISON: return st(d)
            f = s.full[i]; f = (f | f >> 128) & ALL & ~(skip | skip >> 128) & ~need; w = need >> 128 & ALL       # left behind: all of it, or all but the first word
            return ' '.join([f'RC_POISON({r});' for r in bits(f & ~w)] + [f'RC_POISON3({r});' for r in bits(f & w)]) + ' ' + st(d)
        def LD(m): used.update(bits(m)); s.im.stat['ld'] += len(bits(m)); return ' '.join(f'RC_LD({r});' if r < 128 else f'RC_LDW({r-128});' for r in bits(m))
        lname = lambda t: 'L_%05X' % t[1] + ('' if t[0] == s.first[t[1]] else '_' + t[0][-5:])
        def into(j, have, d):
            d &= s.flush[j] & S[j].live; used.update(bits(d)); s.im.stat['st edge'] += len(bits(d))
            return ' '.join(x for x in (st(d), LD(S[j].av & ~have)) if x)
        def edge(have, t, cond=None, d=0):
            l = into(lab[t], have, d)
            g = f'{l} goto {lname(t)};' if l else f'goto {lname(t)};'
            return (f'if ({cond}) {{ {g} }}' if l else f'if ({cond}) {g}') if cond else g
        s.first = {}
        for n in S:
            if n.k == 'L': s.first.setdefault(n.to[1], n.to[0])
        stale = lambda n: f'ctx->pc = 0x{n:X}; g_spu_trampoline_fn = {im_name(s.im)}_spu_func_{n:08X}; return;'
        for i, n in enumerate(S):
            if n.k == 'L':
                prev = S[i-1] if i else None
                if prev and falls(prev):
                    x = into(i, s.aout(i-1), s.dout(i-1))
                    if x: o.append(x)
                o.append(lname(n.to) + ':;'); continue
            if n.k not in 'liCIX':
                x = LD(n.use & ~n.av)
                if x: o.append(x)
            used.update(bits(n.use | n.df)) if n.k in 'pbcsw' else None
            have = s.aout(i); dn = s.dout(i)
            if n.k == 'p':
                s.im.stat['ops'] += 1
                if n.d is None: o.append(loc(n.t)); continue
                if not n.df: s.im.stat['dead ops'] += 1; continue
                v, w = n.df >> n.d & 1, n.df >> (n.d + 128) & 1
                z = [f'r{n.d} = {n.v[1]};'] if v else []
                if w:
                    s.im.stat['word ops' if n.s else 'moves'] += 1
                    x = f's{n.d} = {n.s[1]};' if n.s else f's{n.d} = RC_W0({"r%d" % n.d if v else n.v[1]});'
                    if v and n.s and n.s[0] >> n.d & 1:       # its word comes out of the register it replaces
                        z = [x] + z if not n.v[0] & W(n.d) else [f'{{ const uint32_t t_ = {n.s[1]};'] + z + [f's{n.d} = t_; }}']
                    else: z.append(x)
                o += z
            elif n.k == 'w':
                if n.chk:
                    x = ST(i, S[i].live)
                    if x: o.append(x)
                if n.df: r = bits(n.df)[0]; o.append(f'r{r} = RC_V({n.t[n.t.index("= ")+2:-1]}); s{r} = RC_W0(r{r});')
                else: o.append(loc(n.t))
            elif n.k == 'b':
                if n.chk is not None and n.chk is not False:
                    a = n.chk; c = f'({loc(n.cond)}) && ' if n.cond else ''
                    o.append(f'if ({c}RC_PEND(ctx)) {{ {ST(i, S[lab[n.to]].live)} {stale(a)} }}')
                o.append(edge(have, n.to, loc(n.cond) if n.cond else None, dn))
            elif n.k == 'i':
                o.append(f'if (RC_PEND(ctx)) {{ {ST(i, S[lab[n.to]].live)} {n.t} }}')
            elif n.k == 's':
                r = bits(n.use)[0] - 128
                o.append(f'if (SPU_RC_STAY(ctx)) switch (s{r} & SPU_LS_MASK) {{ ' + ' '.join(f'case 0x{t[1]:X}: {edge(have, t, None, dn)}' for t in n.to) + ' default: break; }')
            elif n.k == 'c': o.append(f'if ({loc(n.cond)}) {{ {ST(i, s.need(n))} {n.t} }}')
            elif n.k == 'l': o.append(ST(i, s.need(n))); o.append(n.t)
            else:
                nx = S[i+1].live if i + 1 < len(S) else 0
                if EXACT or n.k == 'X': nd = ALL
                else:
                    g = None if n.k == 'I' else WHO.get(n.ex)
                    nd = (g.S[g.lab[g.entry[n.ex]]].live if g else ALL if s.hand else ARGS | n.use) | nx
                o.append(ST(i, nd & ~(n.df & ~n.use), n.use)); o.append(n.t)
        body = [x for x in o if x.strip()]
        ents = collections.OrderedDict()
        for f in s.fs: ents.setdefault(s.entry[f], []).append(f)
        head = []; res = []
        for ty, c, u in (('rc_reg', 'r', [r for r in used if r < 128]), ('uint32_t', 's', [r - 128 for r in used if r > 127])):
            if u: head.append(ty + ' ' + ', '.join(f'{c}{r}' for r in sorted(u)) + ';')
        head.append('uint8_t* const ls_ = ctx->ls; (void)ls_;')
        if any(n.k == 'b' for n in S): head.append('if (!ctx->steps) ctx->steps = 1;')
        if len(s.fs) == 1:
            res.append(f'void {s.fs[0]}(spu_context* ctx) {{')
            head.append(edge(0, s.entry[s.fs[0]]))
        else:
            res.append(f'static __attribute__((noinline)) void {s.name}(spu_context* ctx, uint32_t e_) {{')
            head.append('switch (e_) {')
            for k, t in enumerate(ents): head.append(f'case {k}: {edge(0, t)}')
            head.append('default: __builtin_unreachable(); }')
        ind = lambda x: x if x.startswith('L_') else '        ' + x
        res += [ind(x) for x in head + body] + ['}']
        if len(s.fs) > 1:
            for k, t in enumerate(ents):
                for f in ents[t]: res.append(f'void {f}(spu_context* ctx) {{ {s.name}(ctx, {k}); }}')
        return res

def falls(n): return not (n.k == 'l' or (n.k == 'b' and not n.cond))
def succ(S, lab, i):
    n = S[i]; r = []
    if falls(n) and i + 1 < len(S): r.append(i + 1)
    if n.k == 'b': r.append(lab[n.to])
    elif n.k == 's': r += [lab[t] for t in n.to]
    elif n.k == 'i' and n.to not in lab: raise KeyError
    return r
im_name = lambda im: im.prefix
WHO = {}

def main():
    global EXACT, POISON, NOWORD
    a = sys.argv[1:]; NOWORD = '--no-words' in a; EXACT = '--exact' in a; POISON = '--poison' in a
    out = a[a.index('--out')+1] if '--out' in a else 'spu_recomp_rc.c'
    dirs = [x for k, x in enumerate(a) if not x.startswith('--') and (k == 0 or a[k-1] != '--out')]
    dirs = [d for d in dirs if os.path.exists(os.path.join(d, 'spu_recomp.c'))]
    ims = [load(d) for d in dirs]; comps = []
    for im in ims:
        im.prefix = image(next(iter(im.f))); im.c = components(im); comps += im.c
        for c in im.c:
            for f in c.fs: WHO[f] = c
    if not EXACT:
        callers = collections.defaultdict(set)
        for c in comps:
            for n in c.S:
                if n.k == 'C' and n.ex in WHO: callers[WHO[n.ex]].add(c)
        work = set(comps)
        while work:
            grew = set(); nx = set()
            for c in [c for c in comps if c in work]:      # in a fixed order: any order is right, but each leaves other needless loads
                old = [c.S[c.lab[t]].live for t in c.entry.values()]; c.liveness(grew)
                if old != [c.S[c.lab[t]].live for t in c.entry.values()]: nx |= callers[c]
            work = nx | grew
    else:
        for c in comps: c.liveness(set())
    for im in ims:
        body = []
        for c in im.c: c.place(); body += c.emit()
        p = os.path.join(im.dir, out)
        open(p, 'w', encoding='utf-8', newline='\n').write('\n'.join(im.head + body + im.tail))
        if '--why' in a:
            z = sorted(len(bits(c.S[c.lab[c.entry[f]]].live)) for c in im.c for f in c.fs); y = sorted(len(bits(c.ret)) for c in im.c)
            print('  live in', z[::max(1, len(z)//10)], 'at return', y[::max(1, len(y)//10)])
        print(im.dir, len(im.f), 'pieces', len(im.c), 'functions', dict(im.stat))
main()
