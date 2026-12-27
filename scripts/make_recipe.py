"""make_recipe.py <shader_recipe program> <USRDIR> <out recipe.txt> <glsl pack or cache>... -- <RSX_RECIPE file>...

Writes port/switch/shaders/recipe.txt, from which shader_recipe (port/gl/shader_recipe.c) makes the Switch's shader pack
without running the games. Not part of the build; needed again only when a shader turns up that is not listed. What the file
holds already stays.
RSX_RECIPE=<file> makes the PC programs with the OpenGL renderer record each shader's microcode and settings; this finds that
microcode in EBOOT.elf, ARENA.elf and ARENA.MPK and keeps only where it is. The packs supply the renderer's own shaders and
say which of the games' are still missing."""
import re, struct, subprocess, sys, os
from concurrent.futures import ProcessPoolExecutor
FILES = {'E': 'EBOOT.elf', 'A': 'ARENA.elf', 'M': 'ARENA.MPK'}; PART = 64 << 20

def rw(b, o): v = struct.unpack_from('>I', b, o)[0]; return (v >> 16 | v << 16) & 0xffffffff
def le(b): return b''.join(b[i:i + 4][::-1] for i in range(0, len(b), 4))
def pieces(kind, uc):
    """What must be the same in the file: [(offset, bytes)]."""
    if kind == 'V': return [(0, le(uc))]
    out, o = [], 0
    while o + 16 <= len(uc):
        w = [rw(uc, o + 4 * i) for i in range(4)]; out.append((o, uc[o:o + 16])); o += 16
        if not w[2] >> 31 and any((x & 3) == 2 for x in w[1:]): o += 16      # an inline constant, filled in while playing
        if w[0] & 1: break
    return out
def scan(job):
    path, at, need = job
    with open(path, 'rb') as f: f.seek(at); d = f.read(PART + 16384)
    hit = []
    for i, pc in need:
        p = d.find(pc[0][1])
        while p >= 0 and any(d[p + o:p + o + len(x)] != x for o, x in pc): p = d.find(pc[0][1], p + 1)
        if p >= 0: hit.append((i, at + p))
    return path, hit
def nz(b): return ','.join(f'{i:x}:{w:x}' for i, w in enumerate(struct.unpack(f'<{len(b) // 4}I', b)) if w) or '-'

def main():
    a = sys.argv[1:]; cut = a.index('--'); tool, usr, out = os.path.abspath(a[0]), a[1], a[2]; packs, recs = a[3:cut], a[cut + 1:]
    seen = {}
    for p in recs:
        b = open(p, 'rb').read(); o = 0
        while o + 24 <= len(b):
            kind, ns, nu, ln, h = struct.unpack_from('<IIIIQ', b, o); o += 24
            if o + ns + nu > len(b): break
            seen.setdefault((chr(kind), h), (b[o:o + ns], b[o + ns:o + ns + nu])); o += ns + nu
    prog = {}
    for (kind, h), (s, uc) in seen.items(): prog.setdefault((kind, uc), []).append((h, s))
    need = []
    for i, (kind, uc) in enumerate(prog): need.append((i, pieces(kind, uc)))
    jobs = [(f'{usr}/{n}', o, need) for n in FILES.values() for o in range(0, os.path.getsize(f'{usr}/{n}'), PART)]
    where = {}
    with ProcessPoolExecutor(3) as e:
        for path, hit in e.map(scan, jobs):
            for i, at in hit: where.setdefault(i, (next(k for k, v in FILES.items() if path.endswith(v)), at))
    lines, plain, lost = [], [], 0
    for i, (kind, uc) in enumerate(prog):
        if i not in where: lost += 1; print('not on the disc:', kind, len(uc) // 16, 'instructions'); continue
        k, at = where[i]
        for h, s in prog[kind, uc]: lines.append(f'{kind} {k} {at:x} {len(uc):x} {nz(s)}'); plain.append(h)
    tmp = out + '.tmp'
    open(tmp, 'w', newline='\n').write(''.join(f'{l} 0\n' for l in lines))
    got = [x.split() for x in subprocess.run([tool, tmp, usr, 'x', 'keys'], capture_output=True, text=True, check=True).stdout.splitlines()]
    os.remove(tmp); keep, own, wrong = {}, {}, 0
    if os.path.exists(out):
        b = open(out, 'rb').read(); o = 0
        while o < len(b):
            e = b.index(b'\n', o) + 1; l = b[o:e].decode(); w = l.split(); o = e
            if w[0] == 'T': own[w[2]] = b[o:o + int(w[3])]; o += int(w[3]) + 1
            elif w[0] in 'PV': keep[w[5]] = l
    for l, h, (g, key) in zip(lines, plain, got):
        if g != f'{h:016x}': wrong += 1; print('comes out differently:', l[:100]); continue
        keep.setdefault(key, f'{l} {key}\n')
    texts = {}
    for p in packs:
        b = open(p, 'rb').read(); o = 0
        while o + 12 <= len(b):
            k, n = struct.unpack_from('<QI', b, o)
            if o + 12 + n > len(b): break
            texts.setdefault(f'{k:016x}', b[o + 12:o + 12 + n]); o += 12 + n
    print(len(lines), 'texts,', len(prog), 'programs;', lost, 'not found,', wrong, 'wrong;', len(keep), 'in the recipe')
    for k in OWN: own[k] = texts[k]
    with open(out, 'wb') as f:
        f.write(b'# Which shaders the games use and where they lie on the disc; written by scripts/make_recipe.py, read by port/gl/shader_recipe.c.\n')
        for k in sorted(keep): f.write(keep[k].encode())
        for k, t in sorted(own.items()): f.write(f'T {"vs" if b"gl_Position" in t else "ps"} {k} {len(t)}\n'.encode() + t + b'\n')
    have = set(own); print(len(texts), 'texts in the packs; not in the recipe:')
    for k, t in texts.items():
        if k not in keep and k not in have: print('  missing', k, 'vs' if b'gl_Position' in t else 'ps', len(t))
OWN = os.environ.get('OWN', '').split()     # keys of the renderer's own shaders, taken from the packs
if __name__ == '__main__': main()
