"""spu_skin_hook.py <spu_recomp.c>...: call the native skinning loops from the lifted job.

Inserts a call to spu_skin_run (port/spu_skin_host.c) at the head of the three
vertex loops of spujob_eboot_46BB80. Run after lifting; other images and files
already patched are left alone.
"""
import re, sys

LOOPS = [('00000D58', 1, 86), ('00000EF0', 2, 108), ('00001138', 3, 102)]   # head, bones, register with the end
for path in sys.argv[1:]:
    if '46BB80' not in path: continue
    s = open(path, newline='').read()
    if 'spu_skin_run' in s: print(path, 'already patched'); continue
    for pc, bones, reg in LOOPS:
        head = f'loc_{pc}:'
        assert s.count(head) == 1, f'{path}: {head} not found once'
        s = s.replace(head, f'{head}\n        spu_skin_run(ctx, {bones}, ctx->gpr[{reg}]._u32[0]);   /* spu_skin_hook.py */')
    at = s.index('\nvoid ') + 1
    s = s[:at] + 'extern void spu_skin_run(spu_context* ctx, int bones, uint32_t end);   /* spu_skin_hook.py */\n' + s[at:]
    open(path, 'w', newline='').write(s)
    print(path, 'patched')
