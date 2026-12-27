"""tex_ahead.py <out.bin> <log>...: the textures each level draws with first, from Story runs with TEX_LIST=1 FPS_LOG=1.
For rsx_d3d12_backend.c (RSX_TEX_AHEAD): per level name[32], count, rows {offset, w | h << 16,
format | cube << 8 | mips << 16, pitch, checksum, 0, 8 bytes from its middle}."""
import re, struct, sys
MOST = 440          # of the renderer's 512 places
out = open(sys.argv[1], "wb"); total = 0
for path in sys.argv[2:]:
    level, rows, sums, secs = None, [], {}, None
    for l in open(path, encoding="latin1"):
        m = re.search(r"open '[^']*/LEVEL[^/]*/([^/']+)\.PSARC'", l)
        if m:
            if level: break
            level = m[1]; continue
        if not level: continue
        m = re.match(r"\[texl\] (\w+) (\d+) (\d+) (\w+) (\d) (\d+) (\d+) (\w+) (\w+)", l)
        if m:
            key = m.groups()[:7]; sums.setdefault(key, set()).add(m[8])
            if key not in [r[0] for r in rows]: rows.append((key, m[8], m[9]))
        m = re.search(r"FPS: [\d.]+ \| draws: (\d+)", l)
        if m and (secs is not None or int(m[1]) >= 150): secs = (secs or 0) + 1
    if not level or secs is None: print(f"{path}: {'never drew' if level else 'no level'}"); continue
    keep = [r for r in rows if len(sums[r[0]]) == 1][:MOST]      # what changes is not worth it
    out.write(level.encode().ljust(32, b"\0") + struct.pack("<I", len(keep)))
    for (off, w, h, fmt, cube, mips, pitch), cs, sig in keep:
        out.write(struct.pack("<6IQ", int(off, 16), int(w) | int(h) << 16, int(fmt, 16) | int(cube) << 8 | int(mips) << 16, int(pitch), int(cs, 16), 0, int(sig, 16)))
    total += len(keep); print(f"{level}: {len(keep)} of {len(rows)}")
print(total, "textures")
