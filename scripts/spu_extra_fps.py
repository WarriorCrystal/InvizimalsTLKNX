"""Add registrations for SPU images whose guest-visible fingerprint covers only a
prefix of the lifted image (policy modules that DMA the rest of themselves in as
an overlay). Usage: spu_extra_fps.py port/spu/spu_workloads.c"""
import re, sys
# image name -> (fingerprint the game hands SPURS, comment)
EXTRA = {
    'spupm_jobqueue': (0x176499270D9C012A, 'libspurs_jq PM: AddWorkload size 16 KB, overlay 0x3B00 @ LS 0x4A00'),
}
p = sys.argv[1]; s = open(p).read()
for img, (fp, why) in EXTRA.items():
    m = re.search(r'( *)spu_workload_register_img\(0x[0-9A-F]+ULL, (\w+), (\d+), "%s\.text"\);\n' % img, s)
    if not m: sys.exit(f'no registration for {img}')
    tag = f'"{img}.prefix"'
    if tag in s: continue
    line = f'{m.group(1)}spu_workload_register_img(0x{fp:016X}ULL, {m.group(2)}, {m.group(3)}, {tag}); /* {why} */\n'
    s = s[:m.end()] + line + s[m.end():]
open(p, 'w').write(s)
print('ok')
