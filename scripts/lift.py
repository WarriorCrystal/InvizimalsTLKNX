"""lift.py: the games' and the firmware modules' machine code -> C, all inside this folder.

In: exe/EBOOT.elf, exe/ARENA.elf (your disc), firmware/prx/*.prx and tools/rpcs3/dev_flash (your PS3 firmware).
Out: story/, arena/ (PowerPC and SPU code of the two programs), port/spu (Story's SPU programs), firmware_lift/.
What each step is for is in docs/NOTES.md. Logs go to work/."""
import glob, json, os, shutil, struct, subprocess, sys, threading
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
T = 'tools/ps3recomp/tools/'; S = 'scripts/'; PORT = 'port/spu'; ARENA = 'arena/spu'
def run(log, *a):
    with open(f'work/{log}.log', 'a') as f:
        f.write('\n> ' + ' '.join(a) + '\n'); f.flush()
        if subprocess.call([sys.executable, *a], stdout=f, stderr=subprocess.STDOUT): raise SystemExit(f'{a[0]} failed, see work/{log}.log')
def together(*jobs):
    bad = []
    def go(j):
        try: j()
        except BaseException as e: bad.append(e)
    t = [threading.Thread(target=go, args=(j,)) for j in jobs]
    for x in t: x.start()
    for x in t: x.join()
    if bad: raise SystemExit('\n'.join(str(e) for e in bad))
def fresh(*dirs):
    for d in dirs: shutil.rmtree(d, ignore_errors=True); os.makedirs(d)

def ppu(game, elf, end):
    fresh(f'{game}/out', f'{game}/recompiled', f'{game}/recompiled_rc'); os.rmdir(f'{game}/recompiled_rc'); os.rmdir(f'{game}/recompiled'); n = elf[:-4]; log = f'lift_{game}'
    run(log, T + 'ppu_loader.py', f'exe/{elf}', '-o', f'{game}/out/')
    run(log, T + 'ppu_lifter.py', f'exe/{elf}', '--functions', f'{game}/out/{n}.functions.json', '--hle-stubs', f'{game}/out/{n}.imports.json',
        '--code-end', end, '--chunks', '48', '--weak', '-o', f'{game}/recompiled/')
    run(log, S + 'ppu_regs.py', f'{game}/recompiled', f'{game}/recompiled_rc')
    run(log, S + 'ppu_vsplat.py', f'{game}/recompiled_rc')
    run(log, S + 'ppu_fast.py', f'{game}/recompiled_rc')

def firmware():
    fresh('firmware_lift'); F = 'firmware_lift/'
    for m, base, toc, pre in (('libspurs_jq', '0x03100000', '0x03117E80', 'jq_'), ('libsre', '0x03000000', '0x03039AB0', 'sre_')):
        run('lift_firmware', T + 'lift_prx.py', f'firmware/prx/{m}.prx', '--base', base, '--output', F)
        imp = json.load(open(f'{F}{m}_imports.json'))
        json.dump([{'library': l, 'nid': n.lower(), 'stub': a.lower()} for l, d in imp.items() for n, a in d.items()], open(f'{F}{m}_hlestubs.json', 'w'), indent=1)
        run('lift_firmware', T + 'ppu_lifter.py', f'{F}{m}_image.bin', '--raw', '--base', base, '--toc', toc, '--functions', f'{F}{m}_functions.json',
            '--hle-stubs', f'{F}{m}_hlestubs.json', '--symbol-prefix', pre, '--weak', '-o', f'{F}recomp_{m}/')

def spu_story():
    L = 'lift_spu_story'; I = PORT + '/images/'; B = 'work/spu_blobs/'
    fresh(PORT, I, 'work/spu_story', B)
    def wrap(blob, base, name): run(L, T + 'wrap_spu_elf.py', blob, '--base', base, '--entry', base, '--out', f'{I}{name}.elf')
    run(L, T + 'extract_spu_images.py', '--output', 'work/spu_story', 'exe/EBOOT.elf')
    for f in glob.glob('work/spu_story/*.elf'): shutil.copy(f, I)
    for l in subprocess.check_output([sys.executable, S + 'spu_embedded_jobs.py', 'exe/EBOOT.elf', B], text=True).split('\n'):
        if l.strip(): name, blob = l.split(None, 1); wrap(blob.strip(), '0', name)
    d = open('firmware_lift/libspurs_jq_image.bin', 'rb').read(); open(B + 'jobqueue.bin', 'wb').write(d[0x7200:0x7200 + 0x7B00]); wrap(B + 'jobqueue.bin', '0xA00', 'spupm_jobqueue')
    # The sound engine's job manager: 12 KB the game hands to SPURS; the fingerprint is SPURS's (FNV-1a).
    d = open('exe/EBOOT.elf', 'rb').read(); w = 0x4DB700; h = 1469598103934665603
    for x in d[w:w + 12288]: h = ((h ^ x) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    if h != 0xB10194F68CD38498: raise SystemExit('the sound job manager is not where it is in the European EBOOT.elf')
    open(B + 'wwsjob.bin', 'wb').write(d[w:w + 12288]); wrap(B + 'wwsjob.bin', '0xA00', 'spupm_wwsjob')
    os.environ['JOBMOD_ENTRIES'] = os.path.abspath('port/spu_entries.json')
    run(L, T + 'lift_jobmods.py', '--engine-elf', 'exe/EBOOT.elf', '--out', PORT, '--merge-chunks')
    run(L, T + 'build_spu_workloads.py', '--images', PORT + '/images', '--lifted', PORT, '--out', PORT + '/spu_workloads.c', '--register-fn', 'port_spu_register_all',
        '--constructor', '--title', 'invizimals', '--extra-funcs', 'spupm_wwsjob=0xA2C,0x2DB0')
    run(L, S + 'spu_extra_fps.py', PORT + '/spu_workloads.c')
    run(L, S + 'spu_embedded_jobs.py', '--heads', PORT + '/spu_workloads.c', 'exe/EBOOT.elf')

def spu_arena():
    L = 'lift_spu_arena'; fresh(ARENA, ARENA + '/images', 'work/spu_arena')
    run(L, T + 'extract_spu_images.py', '--output', 'work/spu_arena', 'exe/ARENA.elf')
    for f in glob.glob('work/spu_arena/*.elf'): shutil.copy(f, ARENA + '/images')
    run(L, T + 'build_spu_workloads.py', '--images', ARENA + '/images', '--lifted', ARENA, '--out', ARENA + '/spu_workloads.c', '--register-fn', 'port_spu_register_all',
        '--constructor', '--title', 'invizimals_arena')
    run(L, S + 'lift_flash_atrac.py')

def spu_finish():
    L = 'lift_spu_finish'; src = sorted(glob.glob(PORT + '/*/spu_recomp.c')) + sorted(glob.glob(ARENA + '/*/spu_recomp.c'))
    run(L, S + 'spu_skip_mlaa.py', *src); run(L, S + 'spu_skin_hook.py', *src)
    for base in (PORT, ARENA): run(L, S + 'spu_merge.py', *[os.path.dirname(f) for f in src if f.startswith(base)])
    run(L, S + 'spu_mp3_hook.py'); run(L, S + 'spu_snd_hook.py'); run(L, S + 'spu_tail_entry.py', PORT + '/spupm_wwsjob', '3378')

os.makedirs('work', exist_ok=True)
for f in glob.glob('work/lift_*.log'): os.remove(f)
together(lambda: ppu('story', 'EBOOT.elf', '0x414fe0'), lambda: ppu('arena', 'ARENA.elf', '0x3AB1AC'), firmware, spu_arena)
run('lift_firmware', S + 'gen_lle_binds.py')
spu_story(); spu_finish()
print('lifted')
