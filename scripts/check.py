"""check.py <list> <file>...: stop unless each file has the SHA-256 the list gives for its name."""
import hashlib, os, sys
want = dict(l.split()[::-1] for l in open(sys.argv[1]) if l.strip() and l[0] != '#'); bad = 0
for p in sys.argv[2:]:
    n = os.path.basename(p)
    if not os.path.exists(p): print(f'{n}: missing'); bad = 1; continue
    h = hashlib.sha256(open(p, 'rb').read()).hexdigest()
    if h != want[n]: print(f'{n}: not the expected version (SHA-256 {h})'); bad = 1
sys.exit(bad)
