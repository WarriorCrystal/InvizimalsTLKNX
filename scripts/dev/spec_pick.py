"""spec_pick.py <glsl_cache.bin> <progs.bin> <out spec.bin> <log with [fpk] lines>...: which copies of the pixel programs to make.

[fpk] lines come from FPK_LOG=1 GPU_PROF=<from>:<secs> SPEC=0: pixels, program, which constants are 0 and which 1.
Each program gets a copy for what the patterns that matter have in common, and one that needs no constants at all, for
materials not met yet. With --copies=<n> a program gets up to n copies for its different materials, as long as one more
saves at least --worth=<w> million constants times pixels a frame (1) in all the logs together (
one measured log a level). A copy is only used where the constants of a draw fit it (d3d12_gl.c, spec_of)."""
import collections, re, struct, sys
PLAIN = {int(h, 16) for a in sys.argv if a.startswith('--plain=') for h in a[8:].split(',')}      # only the copy without constants
opt = {a[2:].split('=')[0]: float(a.split('=')[1]) for a in sys.argv if a.startswith('--') and not a.startswith('--plain=')}
sys.argv = [a for a in sys.argv if not a.startswith('--')]
NC = int(opt.get('copies', 1)); WORTH = opt.get('worth', 1)
def bits(k): return bin(k[0] | k[1]).count('1')
def fits(c, k): return not (c[0] & ~k[0] or c[1] & ~k[1]) and (not c[2] or k[2]) and (not c[3] or c[3] == k[3])
def pick(pat):
    """{pattern: pixels} -> copies: each time the one that saves most, taken from what groups of patterns share"""
    top = [k for k, v in pat.most_common(48) if v > 1e-4]; cand = set(top)
    for _ in range(3):
        new = {(a[0] & b[0], a[1] & b[1], min(a[2], b[2]), a[3] if a[3] == b[3] else 0) for a in cand for b in top} - cand
        cand |= set(sorted(new, key=lambda c: -bits(c) * sum(v for k, v in pat.items() if fits(c, k)))[:400])
    best = dict.fromkeys(pat, 0); got = []
    while len(got) < NC:
        g, c = max(((sum(v * max(bits(c) - best[k], 0) for k, v in pat.items() if fits(c, k)), c) for c in cand), default=(0, None), key=lambda x: (x[0], x[1]))
        if not c or g < WORTH: break
        got.append(c)
        for k in pat:
            if fits(c, k): best[k] = max(best[k], bits(c))
    return got
M = (1 << 64) - 1
def fnv(b, h):
    for x in b: h = ((h ^ x) * 1099511628211) & M
    return h
def used(t):
    u = 0
    for m in re.finditer(r'\w+\.fp_k\[(\d+)\](?:\.([xyzw]+))?', t):
        for c in m[2] or 'xyzw': u |= 1 << (int(m[1]) * 4 + 'xyzw'.index(c))
    return u
d = open(sys.argv[1], 'rb').read(); T = {}; p = 0
while p + 12 <= len(d):
    k, l = struct.unpack_from('<QI', d, p); t = d[p + 12:p + 12 + l]; p += 12 + l
    if b'.fp_k[' in t: h = fnv(t + b'\0', 77); T[h] = T[h ^ 0xA1FA0000000000FE] = (h, t.decode())
P = collections.defaultdict(collections.Counter)
for f in sys.argv[4:]:
    for l in open(f, errors='replace'):
        m = re.search(r'\[fpk\] ([\d.]+) Mpx (\w+) z (\w+) (\w+) o (\w+) (\w+) unorm (\d) size (\d+)x(\d+)', l)
        if not m or int(m[2], 16) not in T: continue
        h, t = T[int(m[2], 16)]; u = used(t) & (1 << 128) - 1
        z = (int(m[3], 16) | int(m[4], 16) << 64) & u; o = (int(m[5], 16) | int(m[6], 16) << 64) & u
        P[h][z, o, int(m[7]), int(m[8]) | int(m[9]) << 16] += float(m[1]) + 1e-6
wh0 = collections.Counter(); [wh0.update({k[3]: v}) for c in P.values() for k, v in c.items() if k[3]]; wh0 = wh0.most_common(1)[0][0] if wh0 else 0
L = open(sys.argv[2], 'rb').read()      # programs of the list that no log shows: the copy that needs no constants
for i in range(0, len(L) - 15, 16):
    h = struct.unpack_from('<Q', L, i + 8)[0]
    if h in T and T[h][0] == h and h not in P: P[h][0, 0, 1, wh0 if 'textureSize' in T[h][1] else 0] = 0
out = b''; n = 0
for h, c in sorted(P.items(), key=lambda x: -sum(x[1].values())):
    t = T[h][1]
    az = ao = (1 << 128) - 1
    un = min(k[2] for k in c); wh = {k[3] for k in c}; wh = wh.pop() if len(wh) == 1 else 0
    # one copy each: more of them save a few instructions and cost a change of program between draws
    s = sum(c.values()); main = [k for k, v in c.items() if v >= .02 * s or s < 1e-4]
    for z, o, _, _ in main: az &= z; ao &= o
    if NC > 1: some = [] if h in PLAIN else pick(c)
    keep = [k for k in dict.fromkeys((some if NC > 1 else [(az, ao, un, wh)]) + [(0, 0, un, wh)]) if any(k) or '/ vec4(sqrt(abs(' in t]
    keep.sort(key=lambda k: -bin(k[0] | k[1]).count('1'))
    for z, o, u, w in keep: out += struct.pack('<9Q2I', h, z & M, z >> 64, 0, 0, o & M, o >> 64, 0, 0, u, w); n += 1
    print('%016x %.3f Mpx, %d patterns -> %d copies, up to %d of %d constants fixed' % (h, sum(c.values()), len(c), len(keep), max(map(bits, keep), default=0), bin(used(T[h][1])).count('1')))
open(sys.argv[3], 'wb').write(out); print(n, 'copies')
