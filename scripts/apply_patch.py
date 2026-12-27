"""apply_patch.py <file.diff> <folder>: apply a git diff to a source tree of exactly the version it was made from.
No fuzz: a line that differs stops the build. Files keep the line endings of the diff (LF)."""
import os, re, sys
lines = open(sys.argv[1], encoding='utf-8', errors='surrogateescape', newline='').read().split('\n'); root = sys.argv[2]
i = n = 0; done = []
while i < len(lines):
    if not lines[i].startswith('diff --git '): i += 1; continue
    new = lines[i].split(' b/', 1)[1]; i += 1; fresh = False; hunks = []
    while i < len(lines) and not lines[i].startswith('diff --git '):
        if lines[i].startswith('new file'): fresh = True
        m = re.match(r'@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@', lines[i]); i += 1
        if not m: continue
        a, b = int(m[2] or 1), int(m[4] or 1); body = []
        while a > 0 or b > 0 or (i < len(lines) and lines[i].startswith('\\')):
            l = lines[i]; i += 1; k = l[:1] or ' '; body.append((k, l[1:]))
            if k in ' -': a -= 1
            if k in ' +': b -= 1
        hunks.append((int(m[1]), body))
    p = os.path.join(root, new)
    old = [] if fresh else open(p, encoding='utf-8', errors='surrogateescape', newline='').read().replace('\r\n', '\n').split('\n')
    out, at = [], 0; end_nl = True
    for start, body in hunks:
        s = max(start - 1, 0); out += old[at:s]; at = s
        for j, (k, t) in enumerate(body):
            if k == '\\': end_nl = body[j - 1][0] == '-'; continue
            if k in ' -':
                if at >= len(old) or old[at].rstrip('\r') != t.rstrip('\r'): sys.exit(f'{new}: line {at + 1} is not the one the patch expects')
                at += 1
            if k in ' +': out.append(t)
    out += old[at:]
    if fresh and end_nl: out.append('')
    os.makedirs(os.path.dirname(p) or '.', exist_ok=True)
    done.append((p, '\n'.join(out)))
for p, t in done: open(p, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(t)
print(len(done), 'files patched')
