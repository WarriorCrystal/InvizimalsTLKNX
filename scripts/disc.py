"""disc.py <image.iso> <folder>: unpack a decrypted PS3 disc image (ISO 9660 with the long names of its Joliet part)."""
import os, struct, sys
f = open(sys.argv[1], 'rb'); out = sys.argv[2]
def sector(n, size): f.seek(n * 2048); return f.read(size)
root = joliet = None
for n in range(16, 40):
    d = sector(n, 2048)
    if d[1:6] != b'CD001' or d[0] == 255: break
    if d[0] == 1: root = d[156:190]
    if d[0] == 2 and d[88:91] in (b'%/@', b'%/C', b'%/E'): root, joliet = d[156:190], True
if not root: sys.exit('this is not a disc image')
u = lambda b, o: struct.unpack_from('<I', b, o)[0]
count = total = 0
def walk(at, size, to):
    global count, total
    d = sector(at, size); o = 0; parts = []
    while o < len(d):
        n = d[o]
        if n == 0: o = (o // 2048 + 1) * 2048; continue      # a record never crosses a sector
        r = d[o:o + n]; o += n; name = r[33:33 + r[32]]
        if name in (b'\0', b'\1'): continue
        name = (name.decode('utf-16-be') if joliet else name.decode('ascii')).split(';')[0].rstrip('.')
        if name in ('', '..') or any(c in name for c in '/\\:'): sys.exit('bad file name in the image')
        if to == out and name not in ('PS3_GAME', 'PS3_DISC.SFB'): continue      # the update on the disc is an older firmware
        p = os.path.join(to, name)
        if r[25] & 2: walk(u(r, 2), u(r, 10), p); continue
        parts.append((u(r, 2), u(r, 10)))
        if r[25] & 0x80: continue                              # more pieces of this file follow
        size_ = sum(s for _, s in parts); count += 1; total += size_
        if not (os.path.exists(p) and os.path.getsize(p) == size_):
            os.makedirs(to, exist_ok=True)
            with open(p + '.part', 'wb') as g:
                for a, s in parts:
                    f.seek(a * 2048)
                    while s:
                        b = f.read(min(s, 8 << 20))
                        if not b: sys.exit(f'the image ends inside {name}')
                        g.write(b); s -= len(b)
            os.replace(p + '.part', p)
        parts = []
walk(u(root, 2), u(root, 10), out)
print(f'{count} files, {total / 2**30:.1f} GB')
