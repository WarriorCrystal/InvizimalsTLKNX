"""spu_tail_entry.py <image dir> <hex address>...: a lifted function for the code after a call.

A call's return point sits in the middle of a lifted function, so when control comes back to it without
the host frame that made the call (the job manager of the Wws sound engine does after every job) nothing
is found there and the rest of the function runs in the interpreter. This copies that rest, as the lifter
wrote it (spu_recomp.c, registers in the context), into spu_recomp_rc.c and registers it."""
import re, sys
d = sys.argv[1]; img = d.replace('\\', '/').rstrip('/').split('/')[-1]
src = open(d + '/spu_recomp.c', encoding='utf-8').read(); p = d + '/spu_recomp_rc.c'; out = open(p, encoding='utf-8', newline='').read()
nl = '\r\n' if '\r\n' in out else '\n'
for a in sys.argv[2:]:
    at = int(a, 16); name = '%s_spu_func_%08X' % (img, at)
    if name in out: print(name, 'is there already'); continue
    m = re.search(r'^.*spu_link\(0x%X\).*$' % at, src, re.M | re.I)
    assert m, 'no call returns to %X' % at
    body = src[m.end() + 1:src.index('\n}\n', m.end())]
    assert 'goto ' not in body and not re.search(r'^\w+:', body, re.M), 'has jumps: not covered'
    fn = 'void %s(spu_context* ctx) {   /* spu_tail_entry.py */\n%s\n}\n\n' % (name, body)
    k = out.index('static const spu_func_entry'); out = out[:k] + fn.replace('\n', nl) + out[k:]
    rows = [(int(x.group(1), 16), x.start()) for x in re.finditer(r'^    \{ 0x([0-9A-F]{8})u, ', out[k:], re.M)]
    pos = k + next((s for v, s in rows if v > at), rows[-1][1])
    out = out[:pos] + ('    { 0x%08Xu, %s, "%s" },\n' % (at, name, name)).replace('\n', nl) + out[pos:]
    print(name, body.count('\n') + 1, 'lines')
open(p, 'w', encoding='utf-8', newline='').write(out)
