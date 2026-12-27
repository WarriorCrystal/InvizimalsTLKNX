"""record.py: let the PC (OpenGL) builds play every Story level and a battle in every arena by themselves, and keep what they met.

Out: work/pack/glsl_pack.bin (the games' shaders as OpenGL text) and ahead_story.bin (which textures a level draws with
first). The Switch version compiles and loads these ahead of time; without them it does so in the middle of play.
Runs of an earlier, interrupted call are kept. record.py [how many at once]"""
import os, re, shutil, struct, subprocess, sys, threading, time
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')); R = os.getcwd().replace('\\', '/')
AT_ONCE = int(sys.argv[1]) if len(sys.argv) > 1 else 4
LEVELS = sorted(set(re.findall(r'"(\d\d_[A-Z0-9_]+)"', open('port/switch/nx_test.c').read())))
ARENAS = 'jungle fire desert ice air ocean rock metal dark custom slam'.split()
USR = '/dev_bdvd/PS3_GAME/USRDIR/'
ENV = dict(PS3_VERBOSE='0', PS3_DEV_FLASH=R + '/firmware/dev_flash', FIRMWARE_LLE_DIR=R + '/firmware_lift', SPU_INTERP_UNLIFTED='1',
           SPURS_PM_REAL_ADDR='1', GCM_BLIT_GPU='1', GCM_FLIP_QDEPTH='1', SPURS_IDLE_PROBE='0', DISP_SURF='1', GCM_SEMA_ACQUIRE='1', GCM_SEMA_ACQUIRE_MS='40',
           GCM_PARK_GRACE_MS='1000', ZOCC_SKIP='1', FS_ALIAS='DIALOG/EN/=DIALOG/UK/', PS3_PRIO_START_NAMES='_cellsurMixer', FPS_LOG='1', TEX_LIST='1',
           RSX_GLSL_CACHE='glsl_cache.bin', RSX_PROG_LIST='pairs.bin')
PRESS = '22:0x4000,27:0x8,33:0x4000,39:0x4000,46:0x4000,52:0x4000,' + ','.join(f'{t}:{(0x1000, 0x8000, 0x4000, 0x2000)[t // 2 % 4]}' for t in range(62, 162, 2))

def play(kind, name):
    d = f'work/record/{name}'; done = d + '/done'
    if os.path.exists(done): return
    shutil.rmtree(d, ignore_errors=True); os.makedirs(d); env = {**os.environ, **ENV, 'PS3_HDD1_ROOT': f'{R}/{d}/hdd1'}
    if kind == 'story':
        exe, elf, secs = 'gl-story/InvizimalsStory.exe', 'EBOOT.elf', 50
        env.update(PS3_BOOT_PATH=USR + 'STORY.SELF', PS3_ARGV=f'--save_path;BLES00000_1;--skipbootseq;--level;{name}')
    else:
        exe, elf, secs = 'gl-arena/InvizimalsArena.exe', 'ARENA.elf', 100
        env.update(PS3_BOOT_PATH=USR + 'ARENA.SELF', PS3_ARGV=f'--exit_eboot;{USR}STORY.SELF;--save_path;BLES00000_1', PAD_SCRIPT=PRESS, PAD_SCRIPT_HOLD='6', ARENA_PICK=name)
    with open(d + '/run.log', 'w') as log:
        p = subprocess.Popen([f'{R}/build/{exe}', f'{R}/game/dev_bdvd{USR[9:]}{elf}'], cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT)
        try: p.wait(secs); print(f'{name}: ended by itself (code {p.returncode}), see {d}/run.log', flush=True)
        except subprocess.TimeoutExpired: p.kill(); p.wait(); open(done, 'w').close(); print(f'{name}: recorded', flush=True)
    shutil.rmtree(d + '/hdd1', ignore_errors=True)       # the game's own copy of what it loads

jobs = [('arena', a) for a in ARENAS] + [('story', l) for l in LEVELS]; names = [n for _, n in jobs]; lock = threading.Lock()
def worker():
    while True:
        with lock:
            if not jobs: return
            j = jobs.pop(0)
        play(*j)
t = [threading.Thread(target=worker) for _ in range(AT_ONCE)]
for x in t: x.start(); time.sleep(2)
for x in t: x.join()

texts = {}
for n in names:
    p = f'work/record/{n}/glsl_cache.bin'
    if not os.path.exists(p): continue
    d = open(p, 'rb').read(); o = 0
    while o + 12 <= len(d):
        k, size = struct.unpack_from('<QI', d, o)
        if o + 12 + size > len(d): break
        texts.setdefault(k, d[o:o + 12 + size]); o += 12 + size
if not texts: sys.exit('nothing was recorded: do the PC builds start? (work/record/*/run.log)')
os.makedirs('work/pack', exist_ok=True)
open('work/pack/glsl_pack.bin', 'wb').write(b''.join(texts[k] for k in sorted(texts)))
subprocess.check_call([sys.executable, 'scripts/tex_ahead.py', 'work/pack/ahead_story.bin'] + [f'work/record/{l}/run.log' for l in LEVELS if os.path.exists(f'work/record/{l}/run.log')], stdout=open('work/tex_ahead.log', 'w'))
print(len(texts), 'shaders')
