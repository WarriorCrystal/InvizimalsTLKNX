"""nsp_version.py <in.nsp> <out.nsp> <version>: give our own title a version number. Keys file path on stdin.

hacBrewPack always writes version 0, and installers skip a title that is there in the same version. The number is in the
.cnmt inside the meta NCA: it is changed there and every checksum above it made anew (the block, the table, the section
head), then the NCA gets its new name, the first half of its own SHA-256. Checks itself by reading the result back."""
import hashlib, struct, sys
from Crypto.Cipher import AES
from Crypto.Util import Counter
sha = lambda b: hashlib.sha256(b).digest()
K = dict(p for p in ([x.strip() for x in l.split('=')] for l in open(sys.stdin.readline().strip()) if '=' in l) if len(p) == 2)
hk, kak = bytes.fromhex(K['header_key']), bytes.fromhex(K['key_area_key_application_00'])
def xts(d, enc):
    a, t = AES.new(hk[:16], AES.MODE_ECB), AES.new(hk[16:], AES.MODE_ECB); o = b''
    for s in range(0, len(d), 512):
        w = int.from_bytes(t.encrypt((s // 512).to_bytes(16, 'big')), 'little')
        for i in range(s, s + 512, 16):
            m = w.to_bytes(16, 'little'); b = bytes(x ^ y for x, y in zip(d[i:i + 16], m)); b = a.encrypt(b) if enc else a.decrypt(b)
            o += bytes(x ^ y for x, y in zip(b, m)); w <<= 1
            if w >> 128: w = (w & (1 << 128) - 1) ^ 0x87
    return o
def pfs0(d):
    assert d[:4] == b'PFS0'; n, st = struct.unpack_from('<2I', d, 4); base = 16 + 24 * n + st; r = []
    for i in range(n):
        o, s, no = struct.unpack_from('<QQI', d, 16 + 24 * i); p = 16 + 24 * n + no; r.append((d[p:d.index(b'\0', p)].decode(), p, base + o, s))
    return r
def meta(nca, version=None):
    """the version in a meta NCA; with a new one also the changed NCA"""
    h = bytearray(xts(nca[:0xC00], 0)); assert h[0x200:0x204] == b'NCA3' and h[0x205] == 1, 'not a meta NCA'
    a, b = (x * 0x200 for x in struct.unpack_from('<2I', h, 0x240)); fh = h[0x400:0x600]
    assert sha(fh) == h[0x280:0x2A0], 'section head'
    assert fh[3] == 2 and fh[4] == 3, 'hash or encryption type'
    key = AES.new(kak, AES.MODE_ECB).decrypt(bytes(h[0x320:0x330])); nonce = bytes(fh[0x140:0x148])[::-1]
    ctr = lambda d: AES.new(key, AES.MODE_CTR, counter=Counter.new(64, prefix=nonce, initial_value=a >> 4)).encrypt(d)
    s = bytearray(ctr(nca[a:b])); bs, _, to, ts, po, ps = struct.unpack_from('<IIQQQQ', fh, 0x28)
    assert sha(s[to:to + ts]) == fh[8:0x28], 'table'
    table = lambda: b''.join(sha(s[po + i:po + min(i + bs, ps)]) for i in range(0, ps, bs))
    assert table() == s[to:to + ts], 'blocks'
    (_, _, o, _), = pfs0(bytes(s[po:po + ps])); o += po; tid, old = struct.unpack_from('<QI', s, o)
    if version is None: return tid, old, None
    struct.pack_into('<I', s, o + 8, version); t = table(); s[to:to + ts] = t; fh[8:0x28] = sha(t)
    h[0x400:0x600] = fh; h[0x280:0x2A0] = sha(fh)
    return tid, old, xts(bytes(h), 1) + nca[0xC00:a] + ctr(bytes(s)) + nca[b:]
src, dst, ver = sys.argv[1], sys.argv[2], int(sys.argv[3], 0)
d = bytearray(open(src, 'rb').read())
for name, p, o, s in pfs0(d):
    if not name.endswith('.cnmt.nca'):
        assert sha(d[o:o + s]).hex()[:32] == name[:32], name; continue
    tid, old, new = meta(bytes(d[o:o + s]), ver); assert len(new) == s
    d[o:o + s] = new; d[p:p + 32] = sha(new).hex()[:32].encode()
for name, p, o, s in pfs0(d):
    assert sha(d[o:o + s]).hex()[:32] == name[:32], name
    if name.endswith('.cnmt.nca'): assert meta(bytes(d[o:o + s]))[:2] == (tid, ver)
open(dst, 'wb').write(d); print(f'title {tid:016x}: version {old} -> {ver}')
