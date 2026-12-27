"""link_tree.py <from> <to> [folder names to leave out]: the same tree again without taking space (hard links; copies on another drive)."""
import os, shutil, sys
src, dst, skip = sys.argv[1], sys.argv[2], set(sys.argv[3:]); n = 0
for d, ds, fs in os.walk(src):
    ds[:] = [x for x in ds if x not in skip]; to = os.path.normpath(os.path.join(dst, os.path.relpath(d, src))); os.makedirs(to, exist_ok=True)
    for f in fs:
        a, b = os.path.join(d, f), os.path.join(to, f)
        if os.path.exists(b):
            if os.path.samefile(a, b) or (os.path.getsize(a) == os.path.getsize(b) and os.path.getmtime(a) == os.path.getmtime(b)): continue
            os.remove(b)
        try: os.link(a, b)
        except OSError: shutil.copy2(a, b)
        n += 1
print(n, 'files')
