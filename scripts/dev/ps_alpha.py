# ps_alpha.py <glsl_cache.bin> <out.h> <progs.bin>...: which pixel shaders' alpha test can never fail, and when.
#
# The game's material shaders all end a pixel when alpha < reference, and most materials set the reference to 0.
# A shader that may drop pixels makes the chip shade first and compare depths afterwards. This walks each shader's
# text up to its one `discard`, component by component, and proves "alpha is not negative" from: textures hold unorm
# values, constants marked in the rule are >= 0 (checked for each draw), clamps to 0..1, products and sums of
# such, and a blend a + h * (b - a) with h in 0..1. The rule goes to a table the renderer (d3d12_gl.c) uses to take the
# same shader without the test. Not proven: not listed.
import sys, struct, re
M = (1 << 64) - 1
def fnv(b, h):
    for x in b: h = ((h ^ x) * 1099511628211) & M
    return h
TOK = re.compile(r'\s*(\d+\.\d*(?:e[-+]?\d+)?|\d+u?|[A-Za-z_]\w*|\.|\(|\)|\[|\]|,|\+|-|\*|/|<|>|\?|:|=)')
C = 'xyzw'
class No(Exception): pass
U = ('?',)
class P:
    def __init__(s, t, env, k): s.t = TOK.findall(t); s.i = 0; s.env = env; s.k = k
    def pk(s): return s.t[s.i] if s.i < len(s.t) else None
    def nx(s): s.i += 1; return s.t[s.i - 1]
    def ex(s, c):
        if s.nx() != c: raise No()
    def add(s):
        a = s.mul()
        while s.pk() in ('+', '-'):
            o = s.nx(); b = s.mul(); a = s.zip(o, a, b)
        return a
    def mul(s):
        a = s.un()
        while s.pk() in ('*', '/'):
            o = s.nx(); b = s.un(); a = s.zip(o, a, b)
        return a
    def zip(s, o, a, b):
        n = max(len(a), len(b)); a = a * n if len(a) == 1 else a; b = b * n if len(b) == 1 else b
        if len(a) != len(b): raise No()
        return [(o, x, y) for x, y in zip(a, b)]
    def un(s):
        if s.pk() == '-': s.nx(); return [('neg', x) for x in s.un()]
        a = s.pr()
        while s.pk() == '.':
            s.nx(); w = s.nx()
            if not all(c in C for c in w) or max(C.index(c) for c in w) >= len(a): raise No()
            a = [a[C.index(c)] for c in w]
        return a
    def args(s):
        r = []; s.ex('(')
        while s.pk() != ')':
            r.append(s.add())
            if s.pk() == ',': s.nx()
        s.nx(); return r
    def pr(s):
        t = s.nx()
        if t == '(': a = s.add(); s.ex(')'); return a
        if t[0].isdigit(): return [('num', float(t.rstrip('u')))]
        if s.pk() == '(':
            save = s.i
            if t == 'texture':
                d = 0
                while True:
                    q = s.nx(); d += (q == '(') - (q == ')')
                    if not d: break
                return [('tex',)] * 4
            a = s.args()
            if t in ('vec4', 'vec3', 'vec2', 'float'):
                n = {'vec4': 4, 'vec3': 3, 'vec2': 2, 'float': 1}[t]; f = [x for y in a for x in y]
                return f * n if len(f) == 1 else f[:n]
            if t == 'clamp' and a[1][0] == ('num', 0.0) and a[2][0] == ('num', 1.0): return [('unit',)] * len(a[0])
            if t == 'max': return s.zip('max', a[0], a[1])
            return [U] * 4 if t in ('min', 'floor', 'abs', 'log2', 'exp2', '_rsx_up2h', '_rsx_expand_input') else [U] * 4
        if s.pk() == '.' and s.t[s.i + 1] == 'fp_k':
            s.i += 2; s.ex('['); n = int(s.nx()); s.ex(']'); return [('k', n, c) for c in range(4)]
        if s.pk() == '.' and t in ('_input', '_out'): s.i += 2; return [U] * 4
        if t in s.env: return s.env[t]
        raise No()
def nonneg(x, need):
    o = x[0]
    if o in ('tex', 'unit'): return True
    if o == 'num': return x[1] >= 0
    if o == 'k': need.add(x[1:]); return True
    if o == 'max':
        n = set(need)
        for a in x[1:]:
            m = set(n)
            if nonneg(a, m): need |= m; return True
        return False
    if o == '*': return nonneg(x[1], need) and nonneg(x[2], need)
    if o == '+':
        for m, a in ((x[1], x[2]), (x[2], x[1])):       # h * (b + -a) + a
            if m[0] == '*':
                for h, d in ((m[1], m[2]), (m[2], m[1])):
                    if h == ('unit',) and d[0] == '+' and d[2] == ('neg', a) and nonneg(a, need) and nonneg(d[1], need): return True
        return nonneg(x[1], need) and nonneg(x[2], need)
    return False
def rule(t):
    if t.count('discard;') != 1: return None
    m = re.search(r'cc0(?:\.(\w+))? = (\w+)(?:\.(\w+))?;\n    if \(any\(notEqual\(cc0(?:\.(\w+))?, vec4\(0\.0\)\)\)\)', t)
    if not m: return None
    q = re.search(r'vec4 ' + m.group(2) + r' = vec4\(lessThan\((\w+)\.(\w)\2\2\2, \w+\.fp_k\[(\d+)\](?:\.(\w+))?\)\);', t)
    if not q: return None
    used = {C.index(c) for c in (m.group(4) or C)}
    if m.group(4) and set(m.group(4)) != set(m.group(1) or C): return None
    sw = q.group(4) or C
    refs = {(int(q.group(3)), C.index(sw[i])) for i in used}
    env = {}; body = t[t.index('PSOutput _main('):q.start()]
    for l in body.split('\n')[2:]:
        l = l.strip()
        if not l: continue
        a = re.match(r'(?:(vec4|vec3|vec2|float|uint|bool|bvec4) )?(\w+)(?:\.(\w+))? = (.*);$', l)
        if not a: return None
        ty, n, w, e = a.groups()
        try:
            p = P(e, env, None); v = p.add() if ty not in ('uint', 'bool', 'bvec4') else [U] * 4
            if p.pk() is not None and ty not in ('uint', 'bool', 'bvec4'): v = [U] * 4
        except (No, IndexError, KeyError): v = [U] * 4
        if w:
            if n not in env: return None
            o = list(env[n]); v = v * len(w) if len(v) == 1 else v
            for i, c in enumerate(w): o[C.index(c)] = v[i] if i < len(v) else U
            env[n] = o
        else:
            k = {'vec4': 4, 'vec3': 3, 'vec2': 2, 'float': 1}.get(ty, 4); v = v * k if len(v) == 1 else v
            env[n] = (list(v) + [U] * 4)[:k]
    need = set()
    if not nonneg(env[q.group(1)][C.index(q.group(2))], need): return False
    return refs, need
if __name__ == '__main__':
    want = set()
    for f in sys.argv[3:]:
        d = open(f, 'rb').read(); want |= {struct.unpack_from('<Q', d, i + 8)[0] for i in range(0, len(d) // 16 * 16, 16)}
    d = open(sys.argv[1], 'rb').read(); p = 0; out = {}
    while p + 12 <= len(d):
        _, l = struct.unpack_from('<QI', d, p); t = d[p + 12:p + 12 + l]; p += 12 + l
        if b'PSOutput _main(' not in t: continue
        h = fnv(t + b'\0', 77)
        if h not in want or h in out: continue
        r = rule(t.decode())
        if r is None: continue
        out[h] = r
        if not r: print('%016x not proven' % h)
    with open(sys.argv[2], 'w', newline='\n') as f:
        f.write('/* Made by scripts/ps_alpha.py: pixel shaders whose alpha test cannot fail while these constants\n * (index * 4 + component) are <= 0 (the reference) and >= 0 (factors of alpha). */\n')
        f.write('static const struct { uint64_t hp; uint8_t nle, nge, k[14]; } s_alpha_rule[] = {\n')
        for h, r in sorted(out.items()):
            if not r: continue
            a = sorted(i * 4 + c for i, c in r[0]); b = sorted(i * 4 + c for i, c in r[1])
            assert len(a) + len(b) <= 14
            f.write('    { 0x%016xull, %d, %d, { %s } },\n' % (h, len(a), len(b), ', '.join(map(str, a + b))))
        f.write('};\n')
    print(sum(1 for r in out.values() if r), 'proven of', len(out))
