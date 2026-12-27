"""Find every SPURS job image embedded in the EBOOT and write each out as a raw blob.

The engine's job binaries sit loose in the EBOOT's data, between the embedded SPU
ELFs. Each starts with the same entry stub (instruction words 4401285032000x80 at
+0x10). JOBCRT-built ones carry a header at +0x30 ("JOBCRT Ver14", then the code
size; the image is that + 0x40). For the others the image runs up to the next image.

A job image the build does not lift is dropped at dispatch, and whatever it should
have written (vertex buffers, for one) keeps stale data. Lifting them all up front
avoids finding them one visual bug at a time.

usage: spu_embedded_jobs.py <EBOOT.elf> <blob dir>
         writes spujob_<fp>_<size>.bin per job, prints "<name> <blob path>" (name spujob_eboot_<vaddr>)
       spu_embedded_jobs.py --heads <spu_workloads.c> <EBOOT.elf>
         adds spu_workload_register_head() for each job image after its ".text" registration
"""
import os, struct, sys

def fnv64(b):
    h = 1469598103934665603
    for x in b:
        h = ((h ^ x) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h

def elf_ranges(d):
    out, i = [], 0
    while True:
        i = d.find(b'\x7fELF\x01\x02\x01', i + 1)
        if i < 0: return out
        if struct.unpack('>H', d[i + 0x12:i + 0x14])[0] != 0x17: continue   # EM_SPU
        phoff = struct.unpack('>I', d[i + 0x1C:i + 0x20])[0]; phn = struct.unpack('>H', d[i + 0x2C:i + 0x2E])[0]
        end = 0
        for k in range(phn):
            ph = d[i + phoff + k * 32:i + phoff + k * 32 + 32]
            end = max(end, struct.unpack('>I', ph[4:8])[0] + struct.unpack('>I', ph[16:20])[0])
        out.append((i, i + end))

def find_jobs(d):
    elfs = elf_ranges(d)
    starts, i = [], 0
    while True:
        i = d.find(bytes.fromhex('44012850320000'), i + 1)
        if i < 0: break
        o = i - 0x10
        if o % 16 or d[o + 0x16:o + 0x18] not in (b'\x00\x80',) or d[o + 0x18:o + 0x1C] != bytes.fromhex('44012850'): continue
        if any(a <= o < b for a, b in elfs): continue
        starts.append(o)
    bounds = sorted(starts + [a for a, _ in elfs])
    jobs = []
    for o in starts:
        nxt = next((b for b in bounds if b > o), len(d))
        if d[o + 0x30:o + 0x3C] == b'JOBCRT Ver14':
            size = struct.unpack('>I', d[o + 0x3C:o + 0x40])[0] + 0x40
        else:
            # Up to the next image. Trimming the trailing zeros undercuts: the
            # engine's 2192- and 272-byte jobs end in real zero words. The few
            # padding bytes this keeps are harmless, and the dispatcher matches
            # these by their first 256 bytes anyway (spu_workload_register_head).
            size = nxt - o
        jobs.append((o, min(size, nxt - o)))
    return jobs

VADDR = 0x10000   # EBOOT file offset -> vaddr of the text segment

def add_heads(c_path, d):
    import re
    s = open(c_path).read(); n = 0
    for o, size in find_jobs(d):
        name = 'spujob_eboot_%X' % (o + VADDR)
        m = re.search(r'( *)spu_workload_register_img\(0x[0-9A-F]+ULL, (\w+), (\d+), "%s\.text"\);\n' % name, s)
        if not m: sys.exit('no registration for ' + name)
        tag = '"%s.head"' % name
        if tag in s: continue
        line = '%sspu_workload_register_head(0x%016XULL, %s, %s, %s);\n' % (
            m.group(1), fnv64(d[o:o + 256]), m.group(2), m.group(3), tag)
        s = s[:m.end()] + line + s[m.end():]; n += 1
    open(c_path, 'w').write(s)
    print('head registrations added:', n)

if __name__ == '__main__':
    if sys.argv[1] == '--heads':
        add_heads(sys.argv[2], open(sys.argv[3], 'rb').read()); sys.exit(0)
    d = open(sys.argv[1], 'rb').read()
    os.makedirs(sys.argv[2], exist_ok=True)
    for o, n in find_jobs(d):
        b = d[o:o + n]
        p = os.path.join(sys.argv[2], 'spujob_%016X_%d.bin' % (fnv64(b), n))
        open(p, 'wb').write(b)
        print('spujob_eboot_%X %s' % (o + VADDR, p.replace(os.sep, '/')))
