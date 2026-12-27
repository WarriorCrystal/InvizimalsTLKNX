"""Write port/firmware_lle_binds.inc: the game's cellSpursJq imports -> lifted libspurs_jq,
and the SPURS LFQueue init/push -> lifted libsre (attach/detach are answered in firmware_lle.cpp)."""
import json
imp = json.load(open('story/out/EBOOT.imports.json'))
jq = json.load(open('firmware_lift/libspurs_jq_exports.json'))['exports']['cellSpursJq']
sre = {}
for d in json.load(open('firmware_lift/libsre_exports.json'))['exports'].values():
    sre.update(d)
SRE = {0x011EE38B: '_cellSpursLFQueueInitialize', 0x8A85674D: '_cellSpursLFQueuePushBody'}
lines = []
for e in imp:
    n = int(e['nid'], 16); k = '0x%08X' % n
    if e['library'] == 'cellSpursJq' and k in jq:
        lines.append((n, int(jq[k], 16), 'jq:' + k))
    elif n in SRE:
        lines.append((n, int(sre[k], 16), 'sre:' + SRE[n]))
open('port/firmware_lle_binds.inc', 'w').write(''.join(f'{{0x{n:08X}u, 0x{o:08X}u, "{nm}"}},\n' for n, o, nm in lines))
print(len(lines), 'bindings')
