# Work log

How the port was made, in the order things were found out: later sections sometimes correct earlier ones. To build or play, see the [README](../README.md).
Names like `runs/`, `build.sh`, `run.sh`, `play.bat`, `port/switch/pack.sh`, `runs/*.sh` and `tools/firmware` belong to the folder the port was developed in; here `build.ps1`, `scripts/lift.py` and `port/switch/build.sh` do their work. Some analysis scripts named below are not included.

The source is the PS3 disc image in `iso/` (Europe release, 13 languages, firmware 4.46, Magenta Software / Novarama, 2013).
The approach is the same as in [ABGoNX](https://github.com/WarriorCrystal/ABGoNX): statically recompile the game's executable to portable C, add a new platform layer, and build for PC first, then Switch.

## Disc survey (2026-12-20)

| Path (PS3_GAME/USRDIR) | What it is | Status |
|---|---|---|
| `EBOOT.BIN` = `STORY.SELF` (17 MB, identical) | Story mode executable, **encrypted SELF** (PPU, 64-bit PowerPC, big-endian) | Must be decrypted to an ELF first |
| `ARENA.SELF` (4.3 MB) | Second executable: Arena (battle) mode, launched from the story game | Same as above |
| `ARENA.MPK` (1.4 GB) | `NPAK` archive (big-endian, 0x40-byte name + offset/size entries) used by Arena | To document |
| `OTHER/*.PSARC`, `LEVELxx/*.PSARC` (33) | Standard Sony PSARC, zlib, 64 KB blocks. Extractor: `scripts/psarc.py` | Works |
| `*.INF` (next to each PSARC) | Big-endian per-archive index (hashes + offsets), used by the game's loader | To document |
| Inside PSARCs | `.bli/.blh` (texture blocks + headers), `.pak/.pac`, `.ldf` (localized text, 17 languages), `.r24` (raw 24-bit splash screens), `.SGT` (UI/timelines), `.EMIT` (particles), `.bnk/.bus/.gmx` (audio banks: Sony Scream) | Formats to document |
| `STREAMS/*.XVAG` (9706) | Sony XVAG audio (music stems, ambience, dialogue in 13 languages) | vgmstream decodes XVAG |
| `STREAMS/*.mid` (67) | MIDI: Scream's interactive music drives the XVAG stems | |
| `MOVIES/*.AVI` (13) | MPEG-4 (DX50, 1280x720, 30 fps) + 16 MP3 tracks, one a language | Play with libavcodec |

## Plan

1. **Decrypt** EBOOT/STORY.SELF and ARENA.SELF to ELF (RPCS3's "Decrypt PS3 Binaries"; disc games need no license file).
2. **Analyse** the ELF in Ghidra (PowerPC 64-32addr, PS3 uses 32-bit pointers): imported firmware modules (cellGcm, cellSpurs, cellFs, cellPad, cellAudio, Scream, ...), SPU programs embedded in the ELF, symbol availability.
3. **Recompiler:** PPU → C. Reference projects: ps3recomp (PowerPC→C++ framework with HLE libraries, used by several PS3 game ports), XenonRecomp (Xbox 360 PowerPC), RPCS3 (behaviour reference for every firmware function and for RSX).
4. **Runtime and HLE:** guest memory (big-endian), lv2 syscalls, threads, the firmware libraries the game imports, SPU jobs (recompile SPU code too, or replace the job with C).
5. **Graphics:** translate the RSX command stream (cellGcm) to OpenGL/Vulkan, with shader translation (RSX vertex/fragment programs).
6. **Audio, video, input:** XVAG/Scream audio, AVI playback, DualShock 3 → SDL gamepad + keyboard/mouse.
7. **PC build**, then the **Switch** build (libnx, controller only) on the same code, as with ABGo.

## Main risks

- The PS3 is much harder than an Android ARM library: the GPU (RSX), the SPUs and the firmware libraries all have to be reimplemented, not only the CPU code.
- No symbols are expected in a retail EBOOT, unlike ABGoNX's libABK.so.
- Switch performance: the game was made for a 3.2 GHz Cell with 6 SPUs. The PC port will tell how much CPU it really needs.

## Status (2026-12-20)

`./build.sh` rebuilds everything and `./run.sh` starts the PC build (D3D12); on Windows, double-click `play.bat` (runs `run.sh` through Git Bash).
Boot, legal, autosave, title, the main menu and level 1 (scene, HUD, bloom, about 34 fps) render on every boot.
Input: XInput controllers plus keyboard and mouse at the same time, bindings in `keymap.ini` (project root; also read from the exe's folder). Defaults: WASD move, mouse camera (cursor captured while the window has focus, F1 toggles), Space cross, RMB/Backspace circle, LMB square, E triangle, Q/F L1/R1, Shift/R L2/R2, C/MMB L3/R3, Enter/Esc start, Tab select, arrows d-pad, left Alt walk. `PAD_MOUSE_LOOK=0` turns mouse look off; `PAD_KB_LEGACY=1` restores the old keyboard-only fallback.

Runtime switches used by `run.sh`:

| Variable | Why |
|---|---|
| `SPURS_PM_REAL_ADDR=1` | SPURS policy module sees real guest addresses |
| `GCM_BLIT_GPU=1` | NV3089 blits (Edge MLAA's main-memory round trip, UI-loop scene copies) are replayed on the GPU in FIFO order |
| `GCM_SEMA_ACQUIRE=1` `GCM_SEMA_ACQUIRE_MS=40` | GPU semaphore waits block (bounded); labels nobody writes stop blocking after three timeouts, live ones are waited for up to `GCM_SEMA_LIVE_MS`. The level's SPU-built batches wait on labels 0x540-0x570 |
| `FS_ALIAS=DIALOG/EN/=DIALOG/UK/` | The game asks for English dialogue in `STREAMS/DIALOG/EN/`; this European disc has it in `DIALOG/UK/`. Substring rewrite of guest paths, `from=to;from=to`. Write it without a leading `/` from Git Bash (MSYS turns `/x` into a Windows path) |
| `PS3_PRIO_START_NAMES=_cellsurMixer` | A new thread with that name runs until it first blocks before its creator goes on (as lv2 priorities would). The movie player reads the SurMixer's event-queue key right after creating it; without this it read 0 and the mixer was never notified |
| `PS3_USRDIR_BASE=<PS3_GAME folder>` | Lets the game find its movies (raw sys_fs opens); set by run.sh unless `FMV=0`, by the players' version and on the Switch. A movie the game cannot open is skipped |
| `ZOCC_SKIP=1` | Skip the level's depth-only occluder quads (they blanked whole regions of the Central Temple) |
| ~~`DS_CLEAR_PER_FRAME=1`~~ | No longer used: the per-present depth reset landed mid-scene about once a second and caused the in-game flash |
| `SPURS_IDLE_PROBE=0` | SPURS admits workloads like the real kernel (ready count kept), so the SCREAM audio mixer workload gets an SPU; the level intro then advances |
| `DISP_SURF=1` | Each PS3 display buffer is its own GPU surface; a flip marker in the record stream picks the buffer to show (stops frames of both buffers mixing in one present) |
| `GCM_FLIP_QDEPTH=1` | A flip waits (at most 100 ms, `GCM_FLIP_QWAIT_MS`) until the previous one has been shown. Without it the boot logos queued ~5000 empty frames a second, stalled ~0.5 s each time the ring filled, and their fades moved in jumps. Flips that wait for a label (the game's usual ones) are held to one more in flight: Story's loading screen drew ~1600 frames a second nobody saw while the level loaded |
| `GCM_BLIT_SKIP=1` | (Switch) A blit whose source exists only on the GPU is not copied in guest memory as well: two full screens a frame of stale bytes |
| `SPU_INTERP_UNLIFTED=1` | SPU code the game loads at run time (Battle Mode's `flashATRAC.pic` decoder, unless `lift_flash_atrac.py` has lifted it) runs in the SPU interpreter. Without either, Battle Mode has no sound and freezes on exit |
| `SPU_DUMP_MISS=spu_missing` | An SPU job with no lifted image is written to `runs/spu_missing/` (and reported once as `[spu_workload] ERROR`). A file there means a program the build does not lift yet: see "SPU jobs" below |

Local changes to ps3recomp are in `patches/ps3recomp.diff`. Lifted firmware (from Sony's PUP) must never be distributed.

Open: a run through the whole game; the cause of the console freezes.

### Audio note

Sound runs through the game's own SPU mixer; no audio HLE was needed. A silent level came from a save written by an early build. That save had its four volume options (SYS-DATA offset 0x160) at 0.0, and the menu plays before the save is applied. The bad save is kept in `runs/savebak/`; delete `runs/gamedata/dev_hdd0/home/00000001/savedata/BLES00000_1` if a level is silent.

### FFmpeg

`tools/ffmpeg` is a portable LGPL shared build (FFmpeg 8.1, BtbN). The runtime is configured with `PS3RECOMP_FFMPEG_RUNTIME=ON` and loads `avcodec-62.dll`/`avutil-60.dll` at run time; build.sh copies the DLLs next to the exe.

### Battle Mode (ARENA.SELF)

A second executable, a different engine build (Novarama's, no Magenta libraries, assets in `ARENA.MPK`). It is lifted into `arena/` and built from the same `port/` sources into `build/arena/InvizimalsArena.exe` (`-DPORT_NAME=InvizimalsArena -DPORT_EDGE_ZLIB=OFF`); build.sh does both.

The two hand over with `sys_game_process_exitspawn2`, which on the host starts the other program (`PS3_SPAWN_MAP` in run.sh, or `<STEM>.exe` beside the running one) with `PS3_BOOT_PATH` and `PS3_ARGV` set, then exits. Arena reads the story save through `cellSaveDataListAutoLoad`/`GetListItem` and writes its own `NOV-DATA` into it.

Runtime fixes it needed: `cellSpursTaskGetContextSaveAreaSize` (1 KB execution context + 2 KB a block: Edge MLAA asserts 3072), `cellSaveDataListAutoSave`, `cellSaveDataGetListItem`, and the GCM ring recycle (a 64 KB ring that wraps once a frame lost whole frames and stalled 2 s when the walker was still at `begin`).

Run it alone: `PS3_BOOT_PATH=/dev_bdvd/PS3_GAME/USRDIR/ARENA.SELF PS3_ARGV="--exit_eboot;/dev_bdvd/PS3_GAME/USRDIR/STORY.SELF;--save_path;BLES00000_1" build/arena/InvizimalsArena.exe game/dev_bdvd/PS3_GAME/USRDIR/ARENA.elf` (from `runs/`).

State (2026-12-21): the main menu renders like on hardware and the menus work (Down moves, Cross opens Catalogue). Its UI is drawn with `INLINE_ARRAY` (NV4097 method 0x1818, vertices inside the command buffer), which the RSX backend now supports: words between BEGIN/END are copied into a 1 MB scratch ring at local offset 0x0FC00000 (above the memory the game is told it has), the enabled attributes are pointed at it for one draw and then restored. `RSX_NO_INLINE=1` turns it off.

Battles run (Quick Battle → arena → fighters → vectors → fight → results, with the 3D arena, effects and HUD). Two RSX fixes made the 3D appear, in Story too:
- The front face defaulted to CW. The reset value is CCW, and neither executable ever writes `FRONT_FACE`, so back-face culling removed the faces to keep: Arena's full-screen scene composite (and every screen behind its menus) and Story's level walls (the "black patches").
- `SET_VERTEX_DATA2F/1F/2S/4UB/4S_M` (constant vertex attributes) are now stored like `DATA4F_M`. `SET_SHADER_WINDOW` (window origin) is tracked; `WINDOW_DBG=1` logs it and the front face.

The battle scene is deferred: shadow map, a G-buffer (fp 0x089EC001 into 0x7500000 albedo, 0x78C0000 normals packed as two halves in an A8R8G8B8 target, 0x7C80000), a shadow mask (0x902B800), then "LightAccumulation" into 0x8040000: a full-screen "ClearDirectionalLight" quad (fp 0x089EDC01), additive light volumes, sky and forward passes, then MLAA and the display composite. The debug marker strings the engine emits (method 0x0100) name the passes; `MTRACE_FP=<fp>[,skip]` prints the 4000 methods before a program's draw. What it took (2026-12-21):
- A depth surface at local offset 0 gets its own key (`ZETA0_KEY`); offset 0 used to mean "no depth".
- The depth copy a shader samples applies the texture's channel remap (Arena reads depth through 0xAA93).
- `SET_COLOR_MASK_MRT` (0x0370; nibble n masks surface n, bits A,R,G,B low to high) and `SET_BLEND_ENABLE_MRT` (0x036C; bit n blends surface n) are honoured. Surfaces B–D used to copy surface A's mask and blend, so the alpha-blended G-buffer smeared the packed normals.
- A Y16X16 float fetch of an 8-bit render target rebuilds the two halves from the bytes in the shader (`fp_apply_h2_from_rgba8`).
- **Workaround, superseded on 2026-12-22 by the half-export rule (see below):** the HUD leaves straight-alpha blending on and nothing in the stream turns it off before the next frame, so the G-buffer and the light clear (which writes alpha 0) blend, the light buffer never resets and the battle went white with ghosted creatures. The console must not blend there, but there is no blend write to explain it, and RPCS3's GL backend has no extra blend conditions. `BLEND_OFF_FP=<fp>,...` draws listed programs unblended; the Arena executable sets `89EDC01,89EC001` unless the variable is already set (`BLEND_OFF_FP=0` shows the raw result).

Story's level lighting (2026-12-21): its forward shaders multiply the sun by a shadow-map comparison (unit 15, a `DEPTH24_D8` texture with zfunc GREATER, fetched by TXP), and the shadow maps are double-buffered at 0x1770000/0x2770000 (2048²). Two fixes:
- A pass with no colour target (the shadow pass) was taken for a display draw, because its colour offset register is 0 and Story's first display buffer is at offset 0. It got size 0, its depth surface was never made, and every lookup read nothing, so the sun term was zero and the temple came out dark and flat. Such a pass is now offscreen at the surface clip size.
- Depth-format textures (0x90, 0x92) are bound, and the D3D12 backend now passes the decompiler's depth comparison state (`rsx_fp_shadow_desc`, part of the PSO key): the program compares in `_rsx_shadowN`, reading depth rebuilt from the backend's byte copy of the depth surface (`RSX_SHADOW_D24_COPY`; A high, R mid, G low).
Arena's battle floor gained its creature shadows from the same change.

Other debug knobs from this: `FP_SUBST=<fp>|<from>|<to>` (edit one program's HLSL, e.g. route an intermediate to the output), `FP_PICK` also writes `duck_fp.ucode`, `BLEND_DBG=1` (blend writes against surface and program changes), `RSX_CAP_ALLRT=1` (dump every live render target), `FRAME_ZS_P=<present>` (with `FRAME_SIG`).

Arena's UI is touch-style: a pad button acts on the layer as a tap, and a button held over about 0.3 s fires `on_tap_timer` (long press) instead of `on_tap`. Scripted input therefore needs short presses: `PAD_SCRIPT_HOLD=<polls>` (default 40) sets how long each `PAD_SCRIPT` press is held; 6 works for menus.

Diagnostics added on the way: `ICALL_WATCH=<lr>` (targets of one indirect call site), `HLE_TRACE_N=<n>` (raise the per-thread HLE trace cap), `PS3_SAMPLE=<ms>` (`PS3_SAMPLE_MAIN=1`) sampling profiler, and `HANG_DUMP_AT` now shows the main thread too; `PPU_RWATCH_UNIQ=1` prints one line per guest function that reads a watched address, and `port/fcov.cpp` (`FCOV_AT=<sec>`) logs functions run for the first time after a moment, when the lifted code is built with `fcov_hit()` calls.

### Flicker, loading and shader fixes (2026-12-21)

- **Black boot screens.** The warning and logo screens are decoded into the same buffers the MLAA composite uses, and the `SCREEN_AS_TEX` fallback replaced them with the previous screen. It now applies only within 8 frames of a main-memory blit.
- **Menu and loading-screen flicker.** When a flip found the ring full it was done immediately, in the middle of the frame, and showed a buffer just cleared for the next one (about once a second). The ring is now wrapped first and the flip queued in order, as libgcm does.
- **Level loads.** `sys_lwcond_wait` was a `Sleep(1)` poll and signals did nothing. FIOS hands every 64 KB read between its scheduler and media threads on lwconds, so the level streamed at about 5 MB/s with every thread idle. Waits now sleep on a host condition variable that signals wake (capped at 4 ms; `LWCOND_POLL=1` restores the poll). Level 1 now loads in about 5 s, and gameplay starts about 25 s sooner.
- **Half/full register aliasing (RSX fragment programs).** On RSX, H(2n) and H(2n+1) are the two halves of R(n). Cg relies on this: Arena's motion-blur pass writes the velocity to `h0.xy` and stores it by `UP4UB r0.x`. With separate register files the velocity buffer was noise, and the whole battle was blurred and overexposed with a noisy sky. The decompiler now mirrors writes between the two files for register pairs a program crosses (`FP_NO_HR_ALIAS=1` turns it off).
- **WPOS window origin (D3D12).** This backend bakes constants into the shader, so `WPOS` was the host position, which counts y from the top. Both games set the window origin to BOTTOM and build screen UVs as `(x/1280, 1 - y/720)`, so the Arena waterfall showed the player's creature upside down, and the Story water refracted the floor below instead of what is behind it. Programs that read WPOS are now compiled with the draw's `SET_SHADER_WINDOW` and keyed on it.
- `PS3_VERBOSE=0` is run.sh's default (about 500k trace lines in 2 minutes otherwise).

Knobs added: `EF_TRACE` (SPURS event flags), `PS3_TIME_SCALE=<n>` (guest clock, diagnostic), `TEX_RAW_DUMP=<hex offset>`, `PS3_SCTID_PROF=<tid,...>` (per-thread syscall times), `HLE_TID_PROF=<tid,...>` (per-thread import times), `FS_READ_ALL=1` with `FS_CALLER=1` (caller, position and time of each read), `VP_DUMP_ALL=1` (every vertex program), and `RSX_DBG_CB` now also prints the guest viewport and window. The `[RSXCAP]` and `[fs]` lines carry a time stamp.

Creature motion blur: fixed on 2026-12-22, see "Battle Mode from the menu, creature smear" below. The `BLEND_OFF_FP` workaround above is still needed for `89EDC01`.

### Disappearing scenery (2026-12-21)

The temple flashed its walls away about twice a second (the red sky behind them showed through), and the player and lily pads went missing with them. While the game waits on a ring wrap the walker does not stop at flips, so a present can hold most of two frames. The D3D12 backend stages a present's vertices in one buffer sized for about a frame (393,216 vertices, ~96 MB), and the second frame's last ~300 draws were cut. A batch about to overflow is now executed without presenting and started again (`BATCH_FLUSH=0` turns that off). `GCM_FRAME_DRAWS=1` prints the draws the walker saw per frame and, at each executed batch, how many were recorded; `FRAME_BUDGET=1` reports truncation.

Also new: `PAD_STICKS="<sec>:lx,ly,rx,ry;..."` (a timed stick schedule for scripted walks), `EDGE_ZLIB_THREADS=<n>` (inflate on host worker threads; off, no gain measured), and the capture manifest lists each draw's depth surface (`z=`).

### SPU jobs: red spikes at the Central Temple (2026-12-21)

The red triangle/band that flared around the central circle was a box mesh (fp 040A6201, 36 vertices) drawn from a vertex buffer nobody had written. The SPURS job that builds it (an 8128-byte engine job, fp 4E03F5D51A0BFD4E) had no lifted image, so the dispatcher dropped it and the draw read stale ring data: other meshes' positions and normals, giving extents out to ±60. The general fix:

- `scripts/spu_embedded_jobs.py` finds every job image loose in the EBOOT by its entry stub. It found seven; the build had listed four by hand. `build.sh spu` now lifts them all as `spujob_eboot_<vaddr>`. Size: JOBCRT header field + 0x40, otherwise up to the next image.
- The dispatcher matches by a hash of the whole image, and a job's size comes from its descriptor, so a scanned image a few bytes off never matched. Lifted job images are now also registered by the hash of their first 256 bytes (`spu_workload_register_head`). On a miss the head is tried, logged once as `matched lifted ... by its first 256 bytes`, and then cached. The two headerless jobs are matched this way.
- `run.sh` sets `SPU_DUMP_MISS`, so a job that is still dropped leaves its image in `runs/spu_missing/` ready to lift.

Verified: two 300-frame walks past the circle with 0 red-spike frames (1-3 before), no dropped jobs, no flashes. Arena's SPU programs are all ELFs and were already lifted.

Diagnostics added: `SPIKE_FP=<hex fp>|all` (per-draw vertex check: zero or non-finite positions, extents), `SPIKE_VDUMP=<n>` with `SPIKE_FROM=<frame>` (dump a draw's attributes and positions), `PPU_WWRING=1` with `PPU_WWATCH`/`PPU_WWATCH_LEN` (record PPU stores and SPU DMAs in a ring; the SPIKE probe reports which ones hit a draw's vertex buffer), `VB_BASE_DBG=1` (vertex base registers at the walker), and a comma list for `FP_KILL`.


### Frozen shader constants: glow pulse, water ghost (2026-12-22)

The game rewrites the inline constants of its fragment programs between draws, the way the Cg runtime does: material tints, fade alphas, an animation clock, world-space light and eye positions for the water. The pipeline cache was keyed on the program code with the constants skipped (`rsx_fp_code_hash`), but the decompiler still wrote the constants into the HLSL as literals. Every program kept the values of the first draw that compiled it.

- The decompiler now emits inline constants as `fp_k[slot]` from the b1 cbuffer (`rsx_fp_kmode`, behind the 5 float4 of texscale/alpha state). The backend already refilled `fp_k[]` from the guest ucode at record time, so each draw gets its own values without a recompile. `FP_KLIT=1` brings back the literals.
- `rsx_fp_extract_consts` now counts slots exactly like the decompiler (an instruction with a CONST source carries a constant, branches included), so the slot numbers line up.

`FPK_VARY=1` found 18 programs whose constants change during a walk. Among them:
- The blue plants' program 0x409A401 has a clock in k[2].w. A still camera now shows the glow pulsing: bright-blue pixel counts swing 535 → 2185 → 660 per cycle, where before they sat flat at 606.
- The water programs 0x408A181, 0x3FD0881 and 0x3FD0481 get their eye/light positions every frame.
- The soft particles (0x3FC1101) get their depth fade per draw.
- Lighting is brighter overall.

In the pool, the old build drew a second, offset creature (two tails); the new one draws one. Frame rate is unchanged (~47 fps in the hub).

Diagnostics added:
- `FPK_VARY=1`: log constant changes per program. `FPK_TRACK=<hex fp>|1` logs every change for one program, or for all.
- `SPIKE_VEL=1`: largest current-vs-previous vertex move per draw, for the motion-blur pass 0x3FD0001 (velocity from vs19, `prev` matched the last frame's `cur` on all 329 camera moves).
- `DRAW_SKIP_AFTER=<arm fp>:<skip fp>`, `MTRACE_ARM=<fp>`, `UCLIP_DBG=1`, `SPIKE_GROW=<factor>`.

### Washed-out lighting: biased textures and cube maps (2026-12-22)

With the per-draw constants in, the hub looked flat and over-lit: pale cream floor, bright walls, soft glow over everything. The reference has an orange floor, dark walls and a vignette. The constants were right (each patch lands before its draw, and the values match the game's materials). Two texture-sampling rules were missing underneath them, and the frozen constants had hidden that. The old build ran every surface with the first draw's reflectivity of 0.1.

- **UNSIGNED_REMAP_BIASED** (TEXTURE_ADDRESS bits 12-15 = 1). The RSX expands such a texture from [0,1] to [-1,1] when it samples it (RPCS3 `RSX_FORMAT_FEATURE_BIASED_NORMALIZATION`). This game sets it on its normal maps (units 8 and 10), on the normals buffer the bloom bright pass and water read (unit 1), and on the water's normal map. Unexpanded, every normal, reflection vector and N·L was wrong. The bloom mask also picked the wrong pixels, so the whole floor bloomed into a haze. The backend now builds each unit's lane mask with `rsx_texture_expand_mask` and passes it to the decompiler (`rsx_fp_decompile_cube_shadow_expand_ex`). The masks of the units a program samples go into its pipeline key. `RSX_NO_EXPAND=1` turns this off; `EXPAND_LOG=1` lists programs that expand.
- **Cube maps.** `dr_cube_mask` covered units 0-3 only, and the HLSL retargeting it fed matched an older decompiler output, so no cube was ever sampled as a cube. This game's ambient/reflection cube is on unit 9. The mask now covers 16 units, and the decompiler declares those units `TextureCube` itself.

Floor bloom (mean of the 320x180 bloom buffer) halved, 41 → 20. Frame rate unchanged (43-45 fps on the hub walk, either way).

Diagnostics added:
- `FP_KLIT_ONLY=<fp>,...`: literal constants for these programs only.
- `FPK_SET=<fp>:<slot>:x,y,z,w;...`: force a constant.
- `FP_PRE_OUT=<hlsl>` with `FP_TEX_FP=<fp>`: insert statements before a multi-output program's outputs, to view one term.
- `PSEQ=<local offset>`: order inline constant patches against draws.
- `MLOG=<method>,...`: distinct values written to methods.
- `CUBEDUMP=1`: cube texture info and faces.
- The capture manifest now lists all 16 texture units.

### Fire haze, creature self-shadow stripes, deferred lights (2026-12-22)

From a clip at the hub stairs: the torch fire looked smeared, a soft blurry patch sat on the wall behind a vine, and the creature had dark blotches over its head and back.

- **Draws that read their own render target.** Three programs sample the scene target 0x780000 while drawing into it:
  - the heat haze over each torch (3FCFD01, unit 1), which refracts the scene behind the flame;
  - the deferred point lights (3FD0881 and 3FD0481, unit 0), which read the scene colour they add to.

  The RSX reads memory, so on the console such a draw sees what was there before it. D3D12 cannot sample a bound render target; the result is undefined, and here it showed up as the smeared flames and the haze patch with no torch in view. The backend now copies the target into a snapshot (key `FB_KEY`) right before each such draw and binds the snapshot instead. Only units the program actually samples count (`dr_fp_units`), so stale bindings cost nothing. `RSX_NO_FBCOPY=1` turns this off; `FB_LOG=1` names each program and unit once. No measurable frame-rate cost.
- **Shadow-map depth decoded with two bytes swapped.** The colour copy of a depth surface stores the 24-bit depth as A = high byte, R = middle, G = low. `_rsx_sdepth` rebuilt it from `.agr`, so the middle and low bytes traded places. Every shadow compare then saw noise at 1/256 of the depth range. The creature (about 1/1000 of the light's depth range thick) was shadowed in zebra stripes. Floor shadows only depend on the high byte, so they had looked right. It is `.arg` now.
- **Polygon offset.** POLY_OFFSET_FILL_ENABLE (0xA68), SCALE (0xA78) and BIAS (0xA7C) were ignored. The shadow pass sets slope 2.4 and bias 4. They now go into the depth-stencil PSO key (bit 48, plus an index into the distinct pairs) and the rasterizer state. `RSX_NO_ZBIAS=1` turns this off.

The floor brightness is now the reference's. The mean floor colour on the hub circle is (160-188, 97-113, 50-57) against the video's (160-187, 101-110, 53-54), and the background is about 20 in both.

Diagnostics added:
- `FP_HLSL_REPL=<from>=><to>[;;...]`, optionally with `FP_TEX_FP`: edit generated HLSL. For example, store an intermediate into a `static` global and show it with `FP_PRE_OUT`.
- `FP_PRE_OUT` now also works on single-output programs.
- `FP_LIST` prints each program's sampled units.
- `DRAW_LOG_FP=<fp>` prints the PSO state of a program's draws.

### Battle Mode from the menu, creature smear (2026-12-22)

- **Selecting Battle Mode sometimes froze on a black screen.** The story program shuts down its "brb" helper before it hands over to Arena (`sys_game_process_exitspawn2`). Shutdown clears a running bit, joins the driver thread, then joins the client thread. The client re-checks that bit only after an event arrives on its queue, and nothing sends one at shutdown, so whether the exit got through depended on a stray event landing in time. `port/story_brb_shutdown.cpp` (story build only) replaces the bit-clear routine `0x003CC040`: it clears the bit as before, then sends the client one empty event through its port, so it re-reads the bit and returns. `BRB_NO_WAKE=1` restores the old behaviour. Several runs in a row through `run.sh` and `play.bat` now all reach Arena.
- **Vertex textures (TXL).** The D3D12 backend compiled every vertex texture fetch as zero. Arena keeps last frame's bone matrices in a 192x1 RGBA32F vertex texture (64 bones, 3 rows each); its velocity pass skins every creature twice, now and one frame ago. With the old position collapsed to a point, every vertex got a huge motion vector. Now each enabled unit's texels are copied when the draw is recorded (byte-swapped, rows packed, into a per-frame upload buffer split by frame parity), because the game rewrites the same buffer for the next creature. The vertex program reads them as a typed `Buffer` at t16-t19, with sizes in root constants at b2, point-sampled with clamped coordinates as on the RSX. The decompiler emits this form when `rsx_vp_vtex_as_buffer` is set; Metal keeps its texture form. `VTEX_OFF=1` disables; `VTEX_LOG=1` lists each unit once.
- **Packed half floats read from an RGBA8 target.** The velocity buffer is an A8R8G8B8 surface that the composite reads as Y16_X16_FLOAT (format 0xBF) and unpacks. Bilinear filtering over the RGBA8 resource blended the bytes of neighbouring halves into garbage, so every creature edge became a wild vector. Such reads are now point-sampled (`PACKED_RT_LINEAR=1` restores filtering). The pre-battle presentation and the fight show crisp creatures again.

- **Blending in the deferred passes: the half-export rule.** After the HUD turns straight-alpha blending on, nothing in the stream turns it off before the next frame (traced with `BLEND_DBG=1`). The light pass 89EDC01 outputs a literal alpha of 0, so on the console it must run unblended. The old `BLEND_OFF_FP` list (89EDC01, 89EC001) missed other programs of the same kind. The fighter preview's G-buffer (89EC401) came out black, and the arena's other G-buffer variants (89F4C01, 89F5C01) left yellow ghost sheets over the scenery. Capture manifests now show the surface format and shader control (`sfmt=`, `fpc=`). Every program that has to overwrite exports half precision (SHADER_CONTROL bit 0x40 clear); every program that blends correctly (HUD, particles) exports 32-bit. With `BLEND_OFF_HALF_EXPORT=1`, which the Arena launcher sets, half-export programs draw unblended. This is an observed rule, not a documented one, and it applies to Arena only. (Removed in update 40: it hid the lava and desert arenas behind their haze.) `BLEND_OFF_HALF_EXPORT=0` shows the raw result; `BLEND_OFF_FP` still works for single programs. Resetting blend at each flip (`BLEND_RESET_AT_FLIP=1`) was tried and does not help.

The battle now shows solid scenery and clean colours, and the fighter preview shows the creature's own colours.

### Performance, frame rate settings, fullscreen (2026-12-22)

**Settings.** `settings.ini` (next to `play.bat`) is read by both executables at start; a variable already set in the environment wins over it. It holds:

- `fullscreen`: start in fullscreen.
- `vsync`.
- `fps_cap`: the default is 60, the most the PS3 ran the game at; 0 removes the cap.
- `battle_60fps`: Battle Mode at 60 fps.

**Fullscreen** is a borderless window over the current monitor. **F11** or **Alt+Enter** toggles it. The 1280x720 swap chain is stretched by DXGI, as for a resized window.

**Frame cap.** `FPS_CAP=<n>` limits presents with a high-resolution waitable timer, finished by a short spin. `D3D12_VSYNC=0` presents without waiting for the display.

**Battle Mode at 60 fps.**
- Arena's main loop has two modes. Mode 1 is fixed steps; mode 0 is one update per frame with the measured frame time.
- The game picks the mode from its own `gpu_mode`/`vsync` setting (`func_0003515C`). The shipped value selects fixed 1/30 s steps, which is why battles run at 30 fps.
- `ARENA_60FPS=1` (`port/arena_frame_rate.cpp`, Arena only) passes mode 0 with a 1/60 s step instead. This is the game's own 60 Hz path, but the shipped game never used it, so it is opt-in.
- `VBLANK_HZ` changes the synthesized vblank rate, for experiments. It does not affect Arena's rate.

**Vertex conversion, the main cost.** Profiling (`PROF_SAMPLE=<start>,<secs>`, then `scripts/prof_report.py`) showed the RSX thread spending most of its time converting guest vertices. Story's hub converts about 9M a second, and the game thread sleeps while it waits.
- **Per-draw fetch plan.** Each draw's attributes are decoded once into a plan: resolved base pointer, stride, format, and the constant registers. Attributes the vertex program does not read are skipped (`rsx_vp_analyze_inputs`, cached per program), and so are their output slots. `VTX_NOPLAN=1` uses the old per-attribute path; `VTX_ALLINPUTS=1` converts every attribute.
- **Worker threads.** Indexed triangle draws pick each distinct vertex's slot on the walker thread. The conversion goes to worker threads (`VTX_WORKERS`, default 3; 0 converts inline).
- **Syncs.** The walker waits for all pending conversions wherever the guest could learn that the RSX has passed a draw: label and semaphore writes, reports, SET_REFERENCE, flips, `get` published at a JUMP or at the end of a pass, and before `render_frame`. The game therefore never rewrites vertex data that has not been read yet.
- **Recycle wait.** Battle Mode's 64 KB command ring holds one frame, so the game waits every frame for the walker to take the jump back to the start. That wait polled with `Sleep(1)`. It now wakes on an event the walker sets (`GCM_RECYCLE_POLL=1` restores polling).

A frame-wide reuse of converted vertices across draws was tried and saved almost nothing, so it was removed.

| Scene | Before | After |
|---|---|---|
| Story hub walk | ~35 fps | 60 (capped); ~72 uncapped on a high refresh display |
| Battle, default | 30 | 30 (the game's own cap) |
| Battle, `battle_60fps = 1` | 47 | ~56 |

Captures from the hub and from battles render the same as before.

### Battle Mode lighting, shadows and effect streaks (2026-12-22)

Compared against Battle Mode running on RPCS3, three bugs, all in the shared RSX runtime:

- **Blending survived the flip.** The HUD turns straight-alpha blending on at the end of a frame and never turns it off. The console resets the register file at a flip (as does RPCS3), so the next frame's deferred passes overwrite. Here they blended, giving striped, outline-only shadows and a washed-out cyan floor. `gcm_fifo_flip_resets_state` now also resets `SET_BLEND_ENABLE` and the MRT blend enables (`FLIP_BLEND_KEEP=1` gives the old behaviour). The half-export rule (`BLEND_OFF_HALF_EXPORT`) is still needed for the G-buffer.
- **Primitive restart was not implemented.** Arena's particle batches end their index lists with `0xFFFF`. Drawn as vertex 65535, every such triangle fanned out to one far point: the blue streaks from the energy orbs, the pale rays near the waterfall, and the long black line across the floor. `SET_RESTART_INDEX_ENABLE`/`SET_RESTART_INDEX` (0x1DAC/0x1DB0) are now tracked, and an indexed draw containing the restart index is split into the runs between restart indices (`PRIM_RESTART=0` disables this).
- ~~Sub-viewports were not mirrored.~~ Wrong diagnosis, since removed: see "Bad frames, holes in creatures, shadow trails" below.

Story renders the same before and after (hub walk compared).

New diagnostics:
- `DRAW_DROP=<fp>:<lo>-<hi>[,<lo>-<hi>...]`: skip those draws of a program, counted per frame.
- `SPIKE_XI=<fp>`: triangles of an instanced draw whose corners belong to different instances, and their indices.
- `RSX_DBG_CB_N=<n>`: how many draws `RSX_DBG_CB` prints.
- `UB_REV=1|2`: reverse UB/UB256 vertex byte order (experiment only; the current order is right).
- `VB_BASE_DBG` now prints to stderr.

### Menu backdrop, leaving Battle Mode, Battle Mode sound (2026-12-22)

- **Black Story title and main menu, white trails behind the highlight.** The `SCREEN_AS_TEX` fallback (a 1280x720 texture stands for the last frame) also matched the menus' own 1280x720 backdrop, so each frame was drawn over the previous one. It now applies only to a surface the game has blitted a frame into (`blit_dst_known`), which in Battle Mode is the MLAA composite. `[SCREENTEX]` logs each surface once.
- **Circle on Battle Mode's main menu froze, and Battle Mode had no sound.** MultiStream (SPU image 1) loads `/dev_flash/sys/external/flashATRAC.pic` into local store and calls it. That code has no lift, so the SPU thread ended at boot, the audio thread waited forever for its next event, and the exit waited forever for the audio thread. `run.sh` now sets `SPU_INTERP_UNLIFTED=1`. That path also had to stop at the calling drain's return point (`drain_ret_pc`): it ran on into the caller's continuation, one host frame deeper per call, until the depth guard halted the SPU after about 23 s of music.
- **Solid boxes for text in Story after coming back from Battle Mode.** Story inherited `BLEND_OFF_HALF_EXPORT=1`, which Battle Mode sets for itself. `main.cpp` drops it again (`BLEND_OFF_HALF_AUTO` marks it as automatic).

Checked: Battle Mode to Story and on to the main menu, Story to Battle Mode, sound through a whole Quick Battle (no silent blocks, no underruns), Story hub walk. The arena-select screen ignores Circle and shows no Back prompt; not known whether the console does the same.

### Bad frames, holes in creatures, shadow trails (2026-12-22)

- **Black or half-drawn frames.** The level's SPU jobs build command buffers and geometry behind GPU labels 0x540-0x570. After three acquires that took over 40 ms, a label was declared dead and never waited for again, so from the first load spike on, any late job gave a frame with missing or stretched scenery. A label that has been seen counting (4 different values) is now waited for up to `GCM_SEMA_LIVE_MS` (2000); a flag nothing services (0x410, Edge MLAA) is still skipped after three tries. `GCM_PARK_GRACE_MS=1000` in `run.sh` does the same for command-buffer holes. Test: `SPU_CHAOS=90` starts one SPU job in 200 late by 90 ms. Before: dozens of bad frames in a 75 s hub walk; after: none with 242 late jobs. Battle Mode does not use these labels.
- **Garbage frame when a screen opens.** The game draws the old screen once more while the next loads over its memory; an SSD is far faster than the disc. The first read after 100 ms idle on a disc file now waits `FS_SEEK_MS` (60).
- **Holes in creatures (Ocelotl's back).** Meshes are one triangle strip sent in 256-index pieces; each piece was restarted, losing two triangles at every joint. Pieces of one BEGIN/END are now joined (`STRIP_JOIN=0`: old).
- **Trails of shadow blobs when the Battle Mode camera moves.** A clear with colour bits on a surface with no colour target was taken for a display clear and dropped, so the shadow atlas was never cleared and kept the creatures of all earlier frames. It is now a depth clear. The earlier "mirrored sub-viewport" change only hid this (the shadows were too big because they were many stamps) and put the cascades in the wrong quadrant; with it removed, each creature has its own tight shadow.
- Shader, pipeline, render-surface and depth caches evict the least recently used entry instead of shifting or freeing slots in use, and textures are pinned to the bytes they had when the draw was recorded (`TEX_PIN=0`: old).

Diagnostics: `FLASH_WATCH=<dir>` (saves any one- or two-frame outlier and its neighbours; `[FLASH]`, `[BLACK]`, `[FEW]`), `RSX_CHAOS=<ms>` (stalls the render thread), `SPU_CHAOS=<ms>`, `TEX_LATE=1`.

## Switch port (2026-12-22)

Same recompiled game code and runtime as the PC build, controller only. It has been run in the Eden emulator (project's own portable copy in `tools/eden`), **not yet on a console**.

**Pieces**
- `port/gl/`: the D3D12 renderer compiled over a small D3D12-on-OpenGL 4.3 layer, with an HLSL to GLSL translator. The same layer builds on the PC (`-DPORT_RSX_GL=ON`), which is how it was checked against D3D12.
- `port/switch/`: guest memory (`nx_vm.c`), threads, crash report and profiler (`nx_posix.c`), sound straight to `audout` (`nx_audio.c`; SDL's backend stopped consuming after a few blocks), boot settings and the hand-over between the two programs (`nx_boot.c`).
- Translated shaders ship as `glsl_pack.bin` (the `runs/glsl_cache.bin` a PC OpenGL run writes). What is missing is translated on the device once and kept in `glsl_cache.bin`; the two have the same format, so new entries can be appended to the pack.
### Story's MP3 decoding in native code

Story's music and voices are MP3, decoded by an SPU program; lifted, that was about 30 % of the sound
thread on the Switch. `port/spu_mp3.c` replaces the one function that decodes a frame, using
`port/minimp3.h` (CC0). After lifting (`spu_merge.py`) run `scripts/spu_mp3_hook.py` again.
`NATIVE_MP3=0` goes back to the lifted code. `MP3_REC=<first>,<calls>` records frames (with
`NATIVE_MP3` off by itself) for `port/tests/test_mp3.c`. The output is not bit-identical: it differs
from the lifted decoder by at most 21 of 32768 steps, 55 to 66 dB below the sound; the reason for
that remainder has not been found.

- **Shaders are compiled before the first frame**, from a list of the pairs each game uses (`progs_story.bin`, `progs_arena.bin`; hashes only, kept in `port/switch/shaders/`). A pair compiled at first use cost 30 ms and more in the middle of play. In Eden it takes 3 to 5 s at startup; Battle Mode's worst second in a fight went from about 10 to 26 fps, and Story's level loads 3 s faster. A pair that is not listed yet is added when it comes up (`[gl] new shader pair` in the log), so it is ready from the next start on. `GL_PRELOAD=0`: off. The finished programs are shipped as well, see "Finished shaders kept between starts".

**Build** (devkitPro lives in `tools/devkitpro`):

```
### Story's sound engine: its hottest loops in native code

The engine that mixes Story's sound is an SPU program too. `port/spu_snd.c` holds ten of its small
loops (volume ramps, resampling, filters, the compressor, channel interleaving) written for the Switch's
processor, Switch builds only. They do the same operations in the same order, so the result is the
same bits: `SND_CHECK=1` runs both versions on every call and compares the whole local store
(600,000 calls in the level, no difference). `NATIVE_SND=0` uses the lifted loops. After lifting the
program again, run `scripts/spu_snd_hook.py`. The shared SPU operations in ps3recomp's
`spu_helpers.h` are NEON now as well; `runtime/spu/tests/test_spu_neon_convert.c` checks them.

# once after lifting the SPU programs:
python scripts/spu_skip_mlaa.py port/spu/*/spu_recomp.c arena/spu/*/spu_recomp.c
python scripts/spu_skin_hook.py port/spu/*/spu_recomp.c arena/spu/*/spu_recomp.c   # skinning kernel -> port/spu_skin_host.c
python scripts/lift_flash_atrac.py        # Battle Mode's music decoder (own firmware)
for f in port/spu/*/spu_recomp.c arena/spu/*/spu_recomp.c; do python scripts/spu_reg_cache.py $f; done
port/switch/configure.sh story && port/switch/pack.sh story     # dist/switch/story.nro
port/switch/configure.sh arena && port/switch/pack.sh arena     # dist/switch/battle.nro
```

**Install on the console** (own use only: it contains the game and firmware files):

```
port/switch/nsp.sh      # dist/switch/invizimals.nsp, title 01001a5b1e500000
port/switch/sd.sh       # dist/sd/switch: copy it to the root of the SD card (about 7 GB)
```

The NSP holds only a launcher (`port/switch/launcher/`, nx-hbloader with its target changed), so a new build needs the new `.nro` files on the card and no new install. For the hand-over between Story and Battle Mode the game writes `spawn.txt` and has the system restart the title; the launcher reads it and picks the program. Leaving always ends the process: going back to a loader would unmap the program under its own threads. Eden accepts the restart request, but its command-line version cannot carry it out. First hardware run still to come (2026-12-23).

What is where, all in `sdmc:/switch/invizimals/`:

| Path | From |
|---|---|
| `story.nro`, `battle.nro` | `dist/switch/` |
| `glsl_pack.bin` | `runs/glsl_cache.bin` |
| `prog_pack.bin`, `nv_pack.bin` | `runs/`, made by `runs/shpack.sh` |
| `progs_story.bin`, `progs_arena.bin` | `dist/switch/` (from `port/switch/shaders/`) |
| `game/dev_bdvd/` | `game/dev_bdvd/` (with `EBOOT.elf`, `ARENA.elf`) |
| `dev_flash/` | `tools/rpcs3/dev_flash/` (own firmware, never distributed) |
| `firmware/libsre_image.bin`, `firmware/libspurs_jq_image.bin` | `firmware_lift/` (same) |
| `settings.ini`, `env.txt` | optional; `env.txt` holds extra `NAME=value` lines |

A missing file is named on screen and in the log. The `.nro` files also start from the homebrew menu, opened by holding R on a game (it needs an application's memory); the hand-over then ends the program, and the other one is started by hand. The log is `run_story.log` / `run_arena.log`.

**What mattered**
- **Locks.** libnx has no cheap shared lock: reading takes a mutex. Every SPU channel access looked its DMA engine up under one, and every SPURS dispatch woke all workers. `SPU_MFC_LOOKUP_CACHE=1` and `PS3RECOMP_SPURS_WORKER_WAKE=1` (defaults on Switch) took Story's menu from 8 to 36 fps in Eden and the first level from 9 to 15, before the changes below.
- **Edge MLAA** (`port/mlaa_host.cpp`, PC too). The renderer keeps the picture on the GPU, so the SPU anti-aliasing tasks only copied memory onto itself while the game waited for them. The kick now reports the pass done at once; `SPU_MLAA=1` runs the tasks. (`spu_skip_mlaa.py` empties their pixel kernels and only matters with that setting off and the kick not replaced.)
- **Strips on the vertex workers** (PC too). Battle Mode's creatures are indexed triangle strips, which the render thread converted itself, one draw per 256 indices. They now use the indexed path of triangle lists: distinct vertices, converted by the workers, pieces of one BEGIN/END in one draw. PC battles with `battle_60fps` and no cap: 41 to 62 fps. `STRIP_IX=0`: old.
- **Shutdown drains first.** `cellSpursShutdownWorkload` dropped pending work. Story shuts down its audio mixer and then waits for the mixer's lists to end, so on a slow host it hung on the way to Battle Mode. A workload may now finish, for up to `SPURS_SHUTDOWN_DRAIN_MS` (300).
- **Texture copies** go through a framebuffer blit: with `glCopyImageSubData` the level turned black behind its HUD in Eden.
- **Late GPU labels.** A label whose value keeps changing is late, not dead, and stays waited for.
- **Memory order.** The recompiled code's PowerPC barriers are real fences; SPU DMA and the command-stream walker have their own on ARM (`GCM_FENCE`, `mfc_do_transfer`). Eden on an x86 PC cannot show a mistake here.
- **Merged SPU signals.** Battle Mode hung in about half the runs when team setup opened. A task's thread that wakes slowly still had its signal bit set when the next signal came, so two became one and the task missed its start. The second is now kept (`spu_sig_owed`). The PC build had the same bug, with less chance of hitting it.

**Speed in Eden** (on the PC the port is made on, 2026-12-23): menus 60 fps; first level 31-38, lowest second 30-31 once it has loaded; battles hold their 30 fps cap, except for dips to about 26 now and then, mostly early in a fight. If the PC is busy with something else, everything drops. **Eden says nothing about a console's speed**, which has not been measured and will be lower.

### Speed and sound (2026-12-23)

Frame rate:
- **Skinning on the host CPU** (`port/spu_skin_host.c`, NEON): the SPU skinning kernel is replaced. `port/tests/test_spu_skin.sh` compares it with the recompiled kernel.
- **SPU registers in C locals** (`spu_reg_cache.py` writes `spu_recomp_rc.c` next to each lift; `-DPORT_SPU_REG_CACHE=OFF`: old). `port/tests/test_spu_reg_cache.sh` runs every function of all 20 programs in both forms from random states: no differences.
- **Compact vertices and mesh cache** in the renderer (`MESH_CACHE_STATS=1`).
- **Battle Mode's command ring in 32 KB segments** (`GCM_FIFO_SEGMENT=0x8000`, set in `nx_boot.c`). The game's ring holds about one frame and was handed out whole, so game and renderer took turns.

Sound (choppy in Eden: the mixer did not finish in time, and every late pass is 43 ms of silence):
- **Battle Mode's music decoder was interpreted.** MultiStream copies `/dev_flash/sys/external/flashATRAC.pic` into its SPU once, at 0x30780; about 90 % of the mixer's time went into the SPU interpreter. `lift_flash_atrac.py` lifts it for that address, and `spu_overlay_register_verified_sig` recognises it by its bytes. Its music is bit-identical to the interpreter's.
- **SPURS workers** take the next requested run themselves (all platforms) and, like guest threads of high priority, run at a prompt host priority on Switch (`SPURS_PROMPT=0`: old).
- **SPU DMA**: a short route for plain transfers (`SPU_DMA_FAST=0`: old; test `port/tests/test_spu_dma_fast.sh`), and job code that is loaded over itself is compared instead of copied and verified again.
- **NEON** for SPU float compares, estimates and conversions (`runtime/spu/tests/test_spu_neon_convert.c`) and for PowerPC vector code (`runtime/ppu/tests/vmx_neon_check.c`).
- **A late block is waited for** while the device still has blocks to play (`AUDIO_WAIT=0`: old), with 8 blocks (43 ms) in reserve.
- Silent gaps in the first level went from 33-50 per 5 s to about none, in a battle from 426 in a run to none.

New diagnostics: `AUDIO_RATE=1` (blocks per second, holes, waits), `AUDIO_WAV=<file>` (32-bit float stereo; an absolute path on the PC, `sdmc:/x.f32` on Switch), `SLOW_FRAME=<ms>`, `NX_THREADS_ALL=1`, `NX_PROF_SLOW=<ms>`.

**Hand-over.** Story and Battle Mode start each other through `envSetNextLoad`, with the boot path and arguments in `spawn.txt`. Where the loader has no such service (Eden, an installed title) the program closes, and the other one carries on when started by hand.

A save whose four volume settings are 0 (one old test save) plays silently on both PC and Switch; that is the save, not the port.

**`port/switch/nx_house.c`** is one high-priority thread that looks after the rest: it writes the log to the SD card (the game's threads only put lines in memory), asks for a 1785 MHz CPU instead of the 1020 MHz games get (`NX_CPU_MHZ=0` in `env.txt` leaves the clock alone; the old value is restored on exit), and after 10 s without a frame (`NX_HANG_S`) logs `[hang]` lines with where every thread is (`addr2line -f -e build/switch-story/InvizimalsStory <offsets>`).

**Spin locks**: Horizon never runs a lower-priority thread while a higher one is busy on its core, so a prompt thread (sound, SPU) spinning on a lock whose holder lost that core would spin forever. Every spin loop goes through `nx_spin()` (`YieldProcessor`), which sleeps 20 us every 64 turns, and yields of prompt threads sleep as well.

**Diagnostics**: `FPS_LOG=1`, `NX_THREADS=<s>` (CPU per thread), `NX_PROF=<thread>:<from>:<secs>` (sampling profiler with callers), `SPURS_PM_STATS=1` (SPU workload times), `AUDIO_PEAK=1`, `HANG_DUMP_AT=<s>` with `HANG_PEEK` / `HANG_SAVE=<addr>:<len>` (guest memory). In the FPS line a frame that is split because its buffers filled up (loading screens) counts more than once.

### Graphics chip, clocks and Story's mixer (2026-12-23, night)

First console tests: Battle Mode waits for the graphics chip (62-80 ms a frame at 307 MHz), Story is held up by its sound mixer (one core 97-99 % busy).

Graphics:
- **Original texture detail levels.** Textures are uploaded with all the mip levels the game made (`TEX_MIPS=0`: level 0 only; `MIP_LOG=1` lists them). Before, distant surfaces read the full-size picture.
- **Depth read directly** where a pass only samples the depth buffer (`RSX_DS_DIRECT=0`: old).
- **No copies for textures that are not read** (`dr_unit_unused`; `RSX_DS_UNUSED=0`: old). Battle Mode's effects leave the scene depth bound to a unit their program never samples; each got a full copy of the depth buffer. 12 copies a frame -> 1; shaded pixels 18.3 -> 7.9 million a frame, Story 8.3 -> 6.5 million (`GPU_PROF`, OpenGL build on the PC).
- **Lights copy only their own rectangle** (`dr_fb_box`, `rsx_vp_eval.h`). Story's lights read the scene they add to, so each copied the whole screen, about 14 times a frame. The vertex program of such a small draw is run on the CPU for its corners, and only what they span is copied; anything unusual still copies everything. `FB_BOX=0`: old; `FB_BOX=2` paints what was not copied magenta, to check.
- **Driver patch** (`patches/mesa-nouveau.diff`, against devkitPro's mesa branch `switch-20.1.0-rc3`, unpacked in `tools/src/mesa`; nine driver files are compiled into the program ahead of `libEGL.a`): hidden-surface culling by the chip (zcull) and, off by default, colour compression and the tiled cache. Mesa never sets these up for this chip. Register names: NVIDIA open-gpu-doc `clb197.h`; order of use as in deko3d. `NX_GPU=<bits>` 1 culling, 2 tiles, 4 no stop per draw (default 5); `NX_RT_COMP=1` compression. If two starts in a row draw something but never get to 300 frames (`gpu_state.txt`), they are off for the next start, then tried again.
- **No stop for every draw** (same patch, `NX_GPU_FLOW`, on by default; `NX_GPU=1` is without). For uniform buffers mapped persistent and coherent, as ours are, Mesa sends `INVALIDATE_SHADER_CACHES` (0x021c) before each draw: the chip waits until it is idle, then loads shaders and constants again, about 1,000 times a frame. It is now sent once whenever the renderer has rewritten uniform memory (`nx_cb_epoch`, `CB_REWRITTEN` in `d3d12_gl.c`). On the console, handheld, same battle: 53 -> 38 ms a frame, and 17 -> 5 ms spent waiting for the chip, which now needs about 13 ms for a battle frame (62-80 before).
- **Comparison on the console**: `NX_GPU_AB=<s>` runs all four combinations twice in the first heavy scene, logs `[nxgpu] so far ...` and returns to the normal setting.
- **After that the processor is the limit** (console, handheld): in a battle the game thread and the render thread run 15 + 27 ms of a 40 ms frame, one after the other; Story's mixer fills a core (0.5 ms a job against 0.17 in Eden).
- **GL calls on their own thread** (`port/gl/d3d12_gl_thread.h`): the renderer writes its calls into a 4 MB ring and a second thread, which owns the GL context, replays them in order. Creating things waits for the answer; everything else is queued. `GL_THREAD=0`: as before. `GL_THREAD_LOG=1`: how that thread's time goes.
- **Waiting for the GPU**: only for the frame before the last one. `fence_poll` used to wait for every queued frame, the one just handed over included, so processor and GPU took turns (11 ms a frame in Story). `GPU_TIME=1` (or `FPS_LOG=1`) logs the GPU's time per frame, `FENCE_LOG=1` each wait.
- **Priorities**: sound first, then the threads a frame waits for (game, renderer, GL), then the helpers. `NX_FRONT=0`: those three like the helpers.
- **Battle Mode's step timer** (`port/arena_frame_rate.cpp`): the main loop read the clock over and over until the next 1/30 s step was due, a third of its time on the console. It now sleeps until then; the steps stay where they were. `ARENA_STEP_SLEEP=0`: spin. The lifted `func_00041E14` must be marked weak, like the other replaced functions.
- **Skinning without special cases** (`skin_plain` in `port/spu_skin_host.c`): in round-toward-zero, flush-to-zero mode plain NEON gives the SPU's bits while all inputs are below 2^30; that is checked once per batch, and a batch that fails is done again the careful way. 6-10 times fewer nanoseconds a vertex in Eden, a third of the job thread's time in play. `port/tests/test_spu_skin.c` compares it bit for bit (it must be built for ARM to test this path).
- **Vertex workers** nap 50 us (`VTX_NAP`) while idle, for 2 ms at most, instead of a system call every few microseconds; arrays in main memory are looked up once per mesh; floats and colour bytes are decoded by NEON.
- **Recorder**: `NX_CAPTURE=<n>` samples the six busiest threads in heavy scenes, running and waiting, into `prof_<game>_<k>.bin`; read with `scripts/nx_capture.py <file> <elf>` (the ELF of the very same build).
- **Clocks** (`nx_house.c`): only the values Nintendo's own games use. Graphics chip 460.8 MHz handheld, 768 MHz docked; processor 1785 MHz while loading, 1020 MHz in play. `NX_GPU_MHZ`, `NX_CPU_MHZ` override; the original clocks come back on exit.

Story's mixer (3,100 short SPU jobs a second; time per job in Eden 0.27 -> 0.19 ms):
- **Missing entry points** (`port/spu_entries.json`, from `SPU_INTERP_STATS=1`): 20 functions reached only through computed branches ran in the interpreter.
- **Job code is not compared again for every job.** That was 400 MB/s. It comes from the program's read-only segment, so after one full comparison 16 bytes of every 512 are looked at (`OVL_FULL_CHECK=1`: all; 786,000 transfers checked in full, none differed).
- **Branch targets stay cached** when the same job code comes back (`SPU_DISPATCH_CACHE=shadow` checks every answer: no mismatch), and known calls skip the full dispatch loop.
- **Float maths**: the chip's own flush-to-zero mode replaces the per-operation tests in the mixer's modules (`SPU_FLOAT_INRANGE`).
- **SRW locks** on the Switch are a libnx mutex and a reader count; the library's made a system call for every unlock. Both games, all threads.

### Whole SPU functions, less per-draw work (2026-12-23, evening)

Second console recording (`NX_CAPTURE`, handheld): Story's mixer needs 3,100 jobs a second and got 1,400-2,600 (0.4-0.7 ms each, its core full), Battle Mode's sound thread spent half a core asking for its next command, the render thread is the limit in battles.

- **`scripts/spu_merge.py`** replaces `spu_reg_cache.py` as the generator of `spu_recomp_rc.c`: the lifter's pieces are joined into the guest's own functions, registers stay in locals across them, and only what something may read later is written back (whole-program liveness; no calling convention is assumed for the hand-written policy modules). Code size of the mixer's modules 1.3 -> 0.7 MB. Regenerate with `python scripts/spu_merge.py port/spu/*/` and `arena/spu/*/`.
  - Tests: `port/tests/test_spu_merge.sh [cases] [dir...]` (random states, against the plain lift, `--exact`), and a play-through with `--poison`, which fills every register left out with 0xDEAD00nn.
- **clang for the SPU images of the console build** (`SPU_CLANG` in `port/CMakeLists.txt`, empty: GCC), 15-20 % fewer instructions. NEON `shufb` works in host byte order.
- **An SPU program that polls its empty mailbox sleeps** until something arrives, 1 ms at most (`spu_rchcnt`). Battle Mode's sound thread: 12 % of a core in Eden.
- **Textures**: compressed scenery that has not changed for a second has an eighth of its samples checked each frame, in turn (`TEX_QUICK=0`: all). **Render targets and pipelines** are found by hash, not by walking the lists. **The rectangle a light reads** is computed with only the instructions it depends on (`rsx_vp_slice`, `port/tests/test_vp_slice.c`).
- Story in Eden: 0.23 -> 0.17 ms a job, 27 -> 33 fps in the same scene.
- `scripts/merge_shaders.py <folder>` adds the shaders a console met to the shipped lists.

### Game code with registers in locals (2026-12-23, late)

Third console recording (handheld, 1020 MHz, which stays): Story's game thread spends 91 % of its time in lifted PPU code, its sound thread 98 % of a core.

- **`scripts/ppu_regs.py <recompiled> <recompiled_rc>`** (20 s a game) rewrites the lifter's output so that guest registers are C locals: the lifter keeps them in `ppu_context`, and no compiler can drop those loads and stores because every guest store might alias them. A whole-program analysis decides what a call, a return or an indirect jump has to write back or read again; condition bits are single booleans; saves and restores of callee-saved registers disappear; tail jumps are real ones. Program size on the Switch 58 -> 42 MB; the 16 hottest Story functions together have 37 % fewer instructions. `port/switch/configure.sh` uses `<game>/recompiled_rc`.
  - Run it again after every new lift. Functions replaced in `port/` are recognised there; one named by a macro (`MLAA_KICK_FUNC`) is listed in the script.
  - `--poison` spoils every register left behind and compares the callee-saved ones around each call (`[ppu-regs] ... not kept` on stderr). A play-through of both games with it must print none.
- **Cheaper guest memory** (`ppu_recomp.h`, Switch): loads test one bound; a load off the stack pointer none; a store looks up one byte for its 4 KB page (`g_ppu_page_guard`) that stands for SPU reservations, the null page, raw SPU windows and the gcm put word. ARM's NaN rules match the PowerPC's, so the per-operation NaN tests are gone there.
- **Computed jumps inside SPU loops** (`spu_merge.py`): Story's MP3 decoder picks the next step of its Huffman loop from constants. Those addresses were not known as targets, so every symbol went through the dispatcher and saved and loaded about 40 registers.
- **Skinning jobs build their local store in place** (`spurs_job.c`): 1.3 MB of copying per job gone, most of that thread's time.
- **The render thread no longer waits for the graphics chip before it starts a frame** (`GPU_SYNC=1`: old), only for the frame before the last.
- **SPU registers as integers where only their first word matters** (`spu_merge.py`, `sN` beside `rN`): addresses, counts and branches come out in ordinary registers. In a vector register each such use costs a 5-cycle move on the Cortex-A57 (706 -> 288 of them in the MP3 decoder's main function, 1300 -> 180 in the mixer's). Words picked out of a quadword just loaded are read from memory directly. `--no-words` turns it off.
- **Module reloads keep their jump lookups** (`spu_dcache_residency_settle`): a set of resident modules has one number for good, pending or verified; and branches inside an interrupt handler use the lookup too. Slow lookups: 6.8 -> 2.4 million in the same 50 s.
- **NEON**: quadword bit shifts without going through integer registers, insertion controls from a table, `shufb` without the constant selectors where the control is known, float compares with the host's own (job modules only, like `SPU_FLOAT_INRANGE`).
- Tests: `port/tests/test_spu_merge.sh` (19 images, 0 differ), both games with `--poison`, and the recorded sound against the build before (`runs/wavalign.py`: 0.99 and up).
- Story in Eden: 0.17 -> 0.13 ms a mixer job, 33 -> 41 fps in the same scene; a battle holds 30.

### The fourth core and measured code layout (2026-12-23, night)

Fourth console recording (handheld): battles run at a median of 30.0 fps; Story at 25 fps with 300-450 draws and 18 with 600-800; the mixer does 1,960 of the 3,100 jobs a second it needs, at 0.49 ms each. The profile is flat, so what is left is instruction cache, copying, and a core too few.

- **Core 3** (`nx_thread_helper`, `launcher/npdm.json` `highest_cpu_id` 3): the mixer, skinning and vertex threads may also run on the console's system core, below everything the system does there (priority 0x3B; the mixer 0x30, or it lost its core to the others for 10 ms at a time). Only the installed title has the right to; a start through another title says `core 3 not used` in the log and works as before. `NX_CORE3=0` turns it off. `[nx] cores idle` every 10 s with `NX_THREADS`.
- **Code laid out by what really runs** (`port/switch/pgo.sh`): a PC build with `-DPORT_PROFILE_GEN=ON` counts the paths of the lifted code during play (`LLVM_PROFILE_FILE=`), and the console build (clang for the PPU code too, `PPU_CLANG=ON`) uses the counts. Speed only; nothing about the code's results changes. Record again after `ppu_regs.py` or `spu_merge.py`.
- **The sound modules' code stays out of local store** (`spu_overlay_source_text_unread`): 100 KB were copied for every change of module though lifted functions run in their place. Jump tables inside the code are found (words below 0x20000 are never instructions) and still copied. `OVL_TEXT=0` turns it off.
  - The PC build takes another DMA route: test with `-DPORT_SPU_DMA_FAST -DPORT_TEXT_CHECK` in `CMAKE_C_FLAGS` and `OVL_POISON=1`, which fills the code left out with 8.4e37 and names every read of it. The remaining reads are loads made ahead of a loop's end and thrown away: the recorded sound stays at its normal level.
- Eden cannot show what these are worth; the next console recording will.

### Finished shaders kept between starts (2026-12-23, late night)

- The first test of the installer showed a black screen of 22 s: 76 shader pairs compiled before the first frame, on every start. Two starts closed during it also tripped the guard for the graphics features, so the play session after it ran without culling and with a stop per draw (battle 22.6 fps instead of 30.0). Numbers in `runs/hw7` therefore say nothing about that update.
- `port/switch/nx_shader_cache.c` keeps two results: linked programs (`glGetProgramBinary`; devkitPro's Mesa has the code but announces no format, so the count is set from 0 to 1 in the context, checked through `glGetIntegerv`) and the chip code `nv50_ir_generate_code` makes of each shader (the linker's `--wrap`). `prog_pack.bin` and `nv_pack.bin` ship with the build, `prog_cache.bin` and `nv_cache.bin` take what is met in play. Another `libEGL.a` or driver change that alters code: change `MAGIC` and the 20-byte driver name, and run `runs/shpack.sh`.
- Eden: Story's 81 pairs 9.8 s -> 0.34 s, battle's 38 pairs 0.18 s. `NV_CACHE=2 PROG_CACHE=0` generates as well and compares: all the same. `NV_CACHE=0`, `PROG_CACHE=0`: off.
- The guard now marks a start with its first frame, not before, and tries the features again after one start without them. The CPU keeps its loading clock while shaders are prepared.

### Sound freezes, a manager that restarted 3,000 times a second, large pages (2026-12-24, update 13)

Third console recording (update 12, handheld): Story's sound thread still filled 94 % of a core, and the game, drawing and GL threads each stood ready without a core 10-17 % of the time.

- **Freeze when a dialogue starts, part of the crackle**: `FS_SEEK_MS` (the disc's 60 ms seek, needed for one screen change) also applied to streamed sound. `FS_SEEK_SKIP=<text>` leaves out paths with that text; the default is `/STREAMS/`. Looking up a disc path is remembered (`FS_DISC_CACHE=0`: not), and the last six closed disc files stay open for the next reader. `[fs] slow read:` in the log is a read that took long.
- **SPURS poll service**: a policy module asks after every job whether to go on. The answer was always "workload 0", so the sound's job manager (workload 1) quit and was started and loaded again for each job. It now gets its own number and the poll status (`SPURS_POLL_WID=0`: old answer). Runs of the manager on the PC 3,101 -> 101 a second, with the same sound; module loading 388 -> 57 MB/s. `SPU_DMA_LOG=<s>,<file>` lists all transfers of policy modules for 2 s.
- **Game code for the console**: no `errno` (`-fno-math-errno`: 10,073 `fma` library calls in Story were one instruction each), no detour through the GOT for the program's own variables, one branch per checked 32-bit load, conversions to integer without range tests, and vector code without the flushing of denormals, which neither game ever turns on. `scripts/ppu_vsplat.py <recompiled_rc>` (run after `ppu_regs.py`) turns the compiler's "load one float anywhere, copy it to all lanes" into just that. Only `__SWITCH__` code differs; which NaN results from two of them may.
- **The renderer's busy files through clang with the profile** (`HOT_CLANG`, on): the same treatment the game code got. `PORT_PROFILE_GEN` counts them too when built with `PORT_RSX_GL=ON`.
- **Large pages** (`port/switch/nx_remap.c`): a homebrew loader maps a program at a random 4 KB aligned address, and the kernel then uses 4 KB pages for all of it. Samples of Story's game thread fell on 379 of those, with 48 entries in the CPU's first translation cache for code; in 2 MB pages it is 11. The program copies itself to an aligned place before anything else runs and goes on from there; if any step fails it stays where it is. The log says `large pages for the program: moved`. The emulator goes the same way but gains nothing from it.
- `NX_MEM_MHZ=1600`: memory at the speed of Nintendo's other handheld mode with the same processor and graphics clocks. Off by default.
- **Two vertex workers on the console, not three**, looking for work every 150 us (`VTX_WORKERS`, `VTX_NAP`): 16,300 -> 4,700 thread switches a second in Eden at the same frame rate.

### Sound that stretches instead of breaking off, busy code kept together (2026-12-24, update 14)

Fourth console recording (update 13, handheld): Story 31 fps at 400-450 draws, 27 at 500-550, 22 at 600; the sound thread still at 92-97 % of a core with 10-16 gaps every 5 s; all cores 88-95 % busy. `SPURS_LAG=1:170` (that workload takes 170 % longer) makes Eden behave the same, for tests of all this without the console. `SPURS_POLLS=1` showed that none of that time is polling: it is all mixing. Answering "stereo" to the title's question about the output (`AUDIO_OUT_CH=2`) changes nothing, it mixes 8 channels regardless.

- **Periods announced by the clock** (`AUDIO_LEAD`, 3): waiting for a late block also held back the audio event, so the title's thread and the SPU took turns instead of overlapping, and the engine could never catch up. The console sends the event on time whatever is finished; now up to three are sent ahead. At the console's load: 147-172 -> 185-187 blocks/s of 187.5.
- **Stretching** (`port/switch/nx_stretch.c`, `AUDIO_STRETCH=<blocks>`, 0: off): with fewer than 5 blocks queued, one period of the wave is played twice with a crossfade; about to run dry, the last period is repeated, softer. A late block was 5 ms of silence before. On time, the output is the input bit for bit. `port/tests/test_nx_stretch.c`; `AUDIO_OUT_WAV=<file>`: what is really played; `AUDIO_RATE` counts both.
- **Never-run code split off** (`LIFT_SPLIT`, `-fsplit-machine-functions`, `port/switch/nx.ld`): the samples of the sound thread lay on 272 pages and 130 KB of code lines, the A57 holds 48 KB. Busy parts of the main sound module: 548 -> 328 KB. Effect only measurable on the console.
- **The job manager's return point** (`scripts/spu_tail_entry.py port/spu/spupm_wwsjob 3378`, after `spu_reg_cache.py`): 1.5 % of the sound thread was the interpreter.
- `runs/foot.py`, `runs/snd_help.py`, `runs/st.sh <name> <lag %>`: code footprint, helper costs, the slowed sound test.

### Cheaper shaders, a sound stretch that picks its places (2026-12-24, update 15)

Fifth console recording (update 14, memory at 1600 MHz, handheld): Story's median is 28 fps at 300-450 draws, 26 at 450-600, 19 at 600-800, and 14-18 in the heaviest area. Cores are 10-20 % idle.

- **Correction: Story waits for the graphics chip.** `[gpu]` read the chip's 614.4 MHz ticks as nanoseconds, so every GPU time logged on the console up to here is 1.63 times too low (about 37 ms a frame, not 23, and 56 in heavy areas). Fixed (`GPU_NS`).
- **Zero times anything is zero** is a mode of the chip's multiplier (`mul_zero_wins`), asked for in vertex shaders instead of two comparisons a product: the busiest one has 186 instructions instead of 517. **Shadows** read their four depths with one gather. Both in `shader_cheap()` (`port/gl/d3d12_gl.c`), after the text's hash, so lists stay valid; the packs carry a new magic. `SHADER_CHEAP=0` with the packs removed gives the old ones. Not yet measured on the console.
- **`GPU_PASS=<s>`**: a time stamp for each draw, clear and copy of one frame every so many seconds, summed by shader pair and target.
- **A 523 ms freeze** was one shader pair the shipped list lacked; it is in now (82 for Story). A pair nobody has met yet still costs that once.
- **Stretching** (`nx_stretch.c`) starts under 7 queued blocks instead of 5, compares 5.3 ms instead of 2.7, and goes on, choosy, until 10 are back. Simulated on a clean recording with an engine 13 % short: 79 seams with a likeness under 0.75 instead of 221. `AUDIO_STRETCH=<blocks>` is now where it begins.
- Tried and dropped: a second SPU for the mixer's workload. Its jobs depend on their order; 14-36 % of the blocks came out silent.

### Scenery taken from the engine itself, faster unpacking (2026-12-26, update 23)

Console effect not measured yet. Numbers are from this PC, first temple boss (1,832 draws), both ways side by side.

- **Rows of scenery** (`port/story_scene.cpp`, `SCENE_ROWS=0`: off). Story's list walker `func_002E2A1C` is ours now. Items that differ from the one before only in mesh and wind phase (93 % there) are written as five words each in one command of our own (method 0x1FFC, `rsx_scene_run`), not some forty words through the engine's drawing code.
- **The short way** (`rsx_scene_fast`, `ScMesh` in `rsx_mesh_cache.h`): such a mesh is found by its record and goes straight into the row, no look at its vertices. Checked again every 64 batches or so, and at once when something was unpacked over it (`g_vram_stamp`).
- **Material changes stay in the fast loop** of `rsx_process_stream` (`RSX_STREAM_ALL=0`: off).
- **Result**: renderer thread 3.32-3.45 -> 2.57 ms a frame; whole program 158.5 -> 129.4 % of a core at 60 fps, its busiest thread 57.7 -> 51.5 %. Eden 23.4 -> 24.8 fps (held back by its graphics there).
- **Checks**: `SCENE_CHECK=1` lets the engine draw each predicted item too and compares the commands: 0 wrong of 6.6 million in four levels. `SCENE_VERIFY=1` (with `SCENE_STATS=1`) draws each short-way mesh the ordinary way and compares: 0 wrong in all 29 levels.
- **What the camera sees** (`port/story_cull.cpp`): the engine's walk over its tree of areas and objects in plain C, 1.02 -> 0.33 ms a frame without its callbacks; barely visible in the whole program's use on this PC. To compare with the lifted one: `python scripts/cull_orig.py runs/trial/cull_orig.inc`, `cmake -DCULL_ORIG=<that file> build/gl-story`, then `CULL_CHECK=1` (same calls with the same arguments?) or `CULL_LIFTED=1 CULL_TIME=1`.
- **Test menu on the console** (`port/switch/nx_test.c`): with `test.txt` in the game's folder (deleted once the test is through), or L held while Story starts, a list of all levels, or a test of five heavy levels and a battle that plays itself. It uses a copy of the saves (`testsave/`); `gamedata/` is only read. Each scene is a start of its own: the game closes after it and the next start goes on (`spawn.txt`). From the installed icon the system does these starts by itself. Opened from the Album (370 MB) the game now says so instead of crashing. Results: `selftest/results.txt`, `selftest/scene<n>.log`. In Eden: `runs/selftest.sh 6`, `NX_TEST_SECS=28` for a quick pass.
- **Unpacking with libdeflate** (`port/third_party/libdeflate`, MIT): 874 MB/s against stb's 321; 240 MB of a level load 0.74 -> 0.28 s. Story unpacks in place, so an overlapping block is read from a copy. `EDGE_ZLIB_CHECK=1` compares with stb (10,000 blocks, none differ), `EDGE_ZLIB_STATS=1` times it.
- **Levels converted ahead: measured, not worth it as such.** The boss level is 215 MB raw, 118 MB packed as shipped, 107-112 MB with zstd-19 and only about as fast to unpack as the shipped form is now. Geometry needs only its bytes swapped and textures are in the PC's block format already.

### Heavy scenes: rows of alike draws, the commands of a mesh, calm meshes (2026-12-26, update 22)

From update 21 on the console: Battle Mode's progress is kept, Story at 30 fps in nearly all seconds; the renderer's thread takes about 27 us for each draw, so a boss scene with 1,830 draws cannot reach 30. No effect of this update on the console measured yet.

- **Riders**: most draws of a heavy scene are the draw before them with another mesh and another value in vertex constant 181. They no longer get a record of their own: the mesh joins the last record, the value comes as an attribute per instance (`ride_*` in `rsx_d3d12_backend.c`, `d3d12_gl_draw_run`). Boss of the first temple: 1,830 draws, 447 records. `RSX_RIDE=0` turns it off, `RIDE_CHECK=1` records each predicted rider the old way and compares: 3.7 million, none different. `RIDE_WHY=1`: what keeps draws apart.
- **The commands of a mesh in one loop** (`rsx_process_stream`): twelve methods are 90 % of a scene's commands. Pieces of one index list are drawn together: 1,666 calls instead of 4,927. `RSX_STREAM=0`: as before. `RSX_MSTAT=1`: which methods come most.
- **Calm meshes**: geometry unchanged for 120 checks is compared a quarter at a time from then on (it was 21 MB a frame). A change inside one quarter only can show up to three checks late; `MESH_CACHE_VERIFY=1` counts those: none in 3.6 million. `MESH_CACHE_PARTS=0`: always all of it.
- **Vertex constants inside each other** (`cb_place`): a draw used some 100 bytes scattered over 7 KB of its own.
- PC, boss of the first temple, renderer's thread: 5.9 ms a frame before riders, 3.7 after all of this.
- **Alpha test**: grass was drawn as full rectangles in some materials; the pixel program has the test in it now (`RSX_ALPHA_TEST=0`: as before).
- **Any level at once**: Story takes `--level;<name of a PSARC>` in `PS3_ARGV`. `runs/tour.sh` visits all 29 on the PC and collects their shader pairs, which the Switch build then ships compiled.
- **Eden is no measure for heavy scenes**: it charges about 26 us for a first write to each page the emulated chip reads, over half of the renderer's time there. `RSX_TIME=1` prints where the renderer's time goes; it is on in this update's `env.txt` to get the figures from the console. `SLOW_FRAME=<ms>` now tells idle time and waiting for the vertex workers apart. The counter for it is `cntpct_el0`: Eden stops at `cntvct_el0`.
- Diagnostics: `VPC_STAT=1` (how draws differ from the one before), `EDGE_ZLIB_DUMP=<folder>` (blocks that fail to unpack). Several games at once on the PC need a `PS3_HDD1_ROOT` each, or they spoil each other's disk cache.

### Battle Mode keeps its progress, less work a picture (2026-12-25, update 21)

From update 20 on the console: Battle Mode about 30 fps; Story 30 in most places, 21 to 28 in scenes of 600 to 890 draws. No effect of this update on the console measured yet.

- **Battle Mode's saves**: it asks how large the save is before it loads it, and was told 0 KB on the Switch. It took the save for broken and began a new one, which then overwrote the old at each start. `cellSaveData.c` adds up the files now. Eden: `GetListItem -> OK, 175 KB`, a file written by one start is loaded by the next. What was overwritten before is gone.
- **Textures nobody reads**: the games leave many units bound that the pixel program does not sample (Story 3,520 bound a frame, about 1,325 read; Battle Mode 3,776 and 999). Those are no longer looked up or checked. `TEX_UNREAD=1`: as before.
- **Vertices by the block** (`vplan_block`): an attribute at a time over 16 vertices, with the chip's vector instructions. `VPLAN_CHECK=1` compares with the old way: no difference in about 45 million vertices on the PC and 20 million in Eden.
- **Constant and program uploads** are taken as blocks (`RSX_RUN_WORDS=1`: word by word), graphics commands without side effects by a table.
- **Store not cleared before each SPU job**: 8 % of a core on the console. Only for programs seen not to care, known by their print (`job_no_clear` in `spurs_job.c`; `SPURS_JOB_CLEAR=1`: always clear). `SPURS_JOB_CHECK=1` on the PC fills the store with junk before half the jobs, and the same input must give the same output: 11,195 pairs of zeros against junk, none different. `SPURS_JOB_CHECK=2` is the control: it must find differences, and does.
- **Finding graphics buffers** (`port/switch/nx_bomap.c`): libdrm has 31 lists for all of them, 8,192 now; it was about 10 % of the graphics thread.
- **More code built with a profile**: the sound runtime, the SPU channels and `cellGcmSys.c`. `port/switch/tls_fix.cmake` corrects how clang reaches thread variables on the Switch. After changes in these files: `build/pgo-*`, record, `port/switch/pgo.sh`.
- Eden, sound at the console's speed: all Story threads together 209 % of a core instead of 235 %, Battle Mode 66 % instead of 74 %; one run each, so roughly 10 %.
- `SPU_MIXSKIP=2`: 101,808 silent buses, none wrong.

### Even 30 in Story, new areas, measuring off (2026-12-25, update 20)

From update 19 on the console: Story 36 to 42 fps with all four cores 90 to 97 % busy, 19 to 27 fps when a new area comes in, sound short just then; the whole console froze once, at the start of a fight.

- **The freeze**: log and sound stopped in the same second, no crash report. That second is when the recorder (`NX_CAPTURE`) begins to pause threads a thousand times a second. Suspected, not proven; it is out of `env.txt` now. Also off unless asked for: the thread that hops over the cores (`NX_CORES=1`) and the load query ten times a second (`NX_GPU_LOAD=1`). If it freezes again, try in turn `NX_MEM_MHZ=1331`, `NX_GPU_PAGES=4`, `NX_PS_WARPS=0`: new in Battle Mode in the same update.
- **Even 30 in Story's levels** (`FPS_LEVEL=30`, the Switch's default for Story; `FPS_LEVEL=0`: off): a new picture every second screen refresh while scenes of 200 draws and more are shown, every refresh in menus. Game and render threads need about half the processor time (Eden 33 and 37 % instead of 68 and 73 %); the rest is there for loading and sound.
- **New textures** (`TEX_CALM`, was 60, now 2): each was checked in full for its first 60 frames, a thousand samples a time, hundreds at once in a new area. After two full checks an eighth in turn is enough. `TEX_VERIFY=1` does both: about 2,000 frames, no change missed.
- **Silent sound jobs**: the list goes on in further lines when many voices play; each line is looked through now. What was learnt of a bus counts for both places its data can lie in (before, buses fell out of the shortcut after two minutes). The clock is calculated instead of copied, so all silent buses can be left out. `SPU_MIXSKIP=2`: 79,274 buses, 9,410 reverbs, 58,961 clocks, none wrong.
- Eden, sound slowed to the console's speed, walking through the level: 30.00 fps, 187.5 blocks/s but for 182 to 187 around the level load. Not measured on the console yet.

### Silent sound jobs taken off the list (2026-12-25, update 19)

No console recording; contains updates 15 to 18.

- **A silent bus costs nothing now** (`strike()` in `port/spu_mixskip.c`, `SPU_STRIKE=0`: off). With its sum answered from memory such a job still ran about 27,000 SPU instructions, mostly the job manager's bookkeeping. When a block's first reverb runs, everything that writes to a bus is done; the buses certain to do nothing (rules of update 18, on main memory) are then turned into "pass over" in the manager's own copy of the command list. Two thirds of all bus jobs in the test run.
- The one trace such a job leaves is its state's clock. Jobs that start a block with the same clocks end it with the same, so one of each group always runs and the others are given its result before the next block. 59,054 predicted, all right.
- **Correction to update 18**: it took the job from the manager's place in the list, which is mostly one job further. It never answered wrongly (the bus itself was looked at), but it compared the next job's parameters. The module's own record is used now.
- `SPU_MIXSKIP=2` (runs everything, compares): 86,534 buses, none wrong. Loudness over 80 s is within the run-to-run difference of the original's.
- Eden with the sound slowed to about the console's speed (`SPURS_LAG=1:170`): 187.5 blocks/s, all there are, and no stretching in play; left are single gaps at level loads and one short dip (178) at the start of a level. Slower than the console (`1:230`): 177 to 188 blocks/s in the level against 165 to 174 without.

### Graphics memory in large pages, silent sound buses (2026-12-25, update 18)

No console recording for this one; the effect on the console is not measured. Contains updates 15 to 17.

- **64 KB pages for the graphics chip** (`port/switch/nx_gpumem.c`, `NX_GPU_PAGES=4`: as before). The console's driver maps a block in large pages only if the block says it is aligned to them, and Mesa's libdrm always says 4096: every texture, buffer and target was on 4 KB pages, sixteen times the address look-ups. Both calls are wrapped at link time. Eden, same build and scene: 58-60 fps against 37 with 4 KB pages. Part of that may be Eden's own cost of small pages.
- **How busy the chip is**: every 10 s `[nx] graphics chip at work x% (most y%)`, the console's own load counter. Eden has none.
- **Correction**: the `[gpu]` times run from a frame's first command to its last and include waiting, so they do not show by themselves that the chip is the limit.
- **Pixel work batches** (`NX_PS_WARPS=0`: Mesa's default): the watermarks deko3d sets for this chip, in `nx_gm20b.c`.
- **Silence is not computed** (`port/spu_mixskip.c`, `SPU_MIXSKIP=0`: off). Every 5.3 ms Story mixes eight buses and two reverbs; it plays on two or three buses, and mostly one or both reverbs are empty.
  - *Buses*: the step that sums a bus into the mix (0x15860 of the mixer's module) is answered from memory when the bus is all zeros and everything else it can read, clocks apart, is byte for byte what it was in eight earlier runs that changed nothing. 64 % of all buses.
  - *Reverbs*: one whose input was silent and whose output and stored echoes were zeros for two seconds is left standing until the first sound. Over 90 % of the reverbs in the test run. The only thing that differs from the original: the slow swing of the echo times stands still meanwhile.
  - `SPU_MIXSKIP=2` runs everything and compares: 38,578 buses and 9,165 reverbs, none wrong. Every 64th answer is checked in normal play too; `[mixskip]` in the log.
  - Eden with the sound slowed to the console's speed and beyond (`SPURS_LAG=1:230`): 162 blocks/s instead of 149, stretched places 52 instead of 83. The console was up to 13 % short.
- Skipping a whole job looked just as right in the comparison and gave silence: a job also signals the job manager on its way out. A shortcut has to be listened to, not only compared.

### Shaders made for the constants they get (2026-12-25, update 17)

No console recording; the effect on the console is not measured yet, but the game measures it itself (below).

- **Copies of the pixel programs** (`spec_*` in `port/gl/d3d12_gl.c`, `SPEC=0`: off). A PS3 material is one long program for everything it could do; what a surface does not use is multiplied by a constant 0. A third to a half of all constants read are exactly 0 or 1. A copy with those written in lets the compiler drop the work. The lists `port/switch/shaders/spec_*.bin` say which copies to make; a draw takes one only if its own constants, target formats and shadow map size fit, looked at each time. Every listed program also has a general copy that needs no constants, for places not seen yet.
- The copies also leave out what cannot show: comparisons for "not a number" on targets that clamp anyway, zero tests of normalised vectors, asking for the shadow map's size.
- **Result** (instructions of the Switch's own compiler times pixels): Story 356 -> 283 million a frame (20 % less; scenery 311 -> about 250 each pixel), Battle Mode 194 -> 174 (10 % less).
- **Picture**: `SPEC_CHECK=<n>` draws every n-th draw both ways and compares. PC: 11,560 of 11,700 draws the same to the bit, the rest differ in a few pixels by 1/255. `runs/spectest.sh` (`SPEC_TEST=1`) compares every copy on made-up input: at most 0.05 % of the values differ, at rounding edges. Controls: `SPEC_CHECK_SELF`, `SPEC_CHECK_LIE`. Packing two halves in one step looked safe and was not (one Battle Mode shader): left out.
- **The game checks that it pays**: timed on the GPU in turn with depth first, `[spec] -x ms a frame on the GPU: on|off` in the log. This PC: 0.1 to 0.6 ms of 4 less. Eden's own overhead makes it 3 to 5 % slower there (36.6 fps against 37.8), which says nothing about the console.
- **More materials**: the log has a `[fpk]` line for each set of constants without a copy of its own. `python scripts/spec_pick.py runs/glsl_cache.bin port/switch/shaders/progs_story.bin port/switch/shaders/spec_story.bin <logs...>` (give the old logs too: `runs/sp1.log`, `runs/u17a.log`; Battle Mode `runs/sp2.log`, `runs/u17be.log`), then `runs/shpack.sh`.
- `NV_PRINT=<pixel program>` with `PROG_CACHE=0`: the chip code of a shader as text (`nv_print.txt`).

### Fewer pixels moved: lights without copies, scenery depth first when it pays (2026-12-25, update 16)

No console recording for this one; the effect on the console is not measured.

- **Lights read the live picture** (`fb_own_pixel`, `FB_OWN=0`: off, GL only). Each light of Story reads the picture it adds to, so a copy went before it: 45 a frame, 8.2 million pixels. A flat disc whose coordinates are proven to be its own pixels, and which does not lie over itself, needs a texture barrier instead. Five copies are left (4.6 million). Eden: 33.0 fps against 32.0 without it.
- **The end-of-frame copy waits until somebody reads it** (`COPY_LAZY=0`: at once). Nobody does: one full-screen copy less.
- **Alpha tests that drop nothing** are left out (`scripts/ps_alpha.py` proves it for each shader -> `port/gl/alpha_rules.h`, the constants are checked at each draw; `ALPHA_FREE=0`: off). Run the script again when shaders are added.
- **Scenery depth first** (`later_flush`): opaque draws write their depth, then their colours are drawn once where they are seen. 9 % fewer shaded pixels in the level, half for the dearest shader, but 200 more draws; Eden loses 3.6 fps by it. So the game times both ways itself (`df_frame`: 48 frames ABBA, then 600 with the better one; `[depthfirst]` in the log). `DEPTH_FIRST=0|1` fixes it, `DEPTH_FIRST_LIE=<ms>` tests the choice.
- `DEPTH_CHECK=<n>`: every n-th row drawn the plain way again and compared to the bit. PC: 224 rows the same. Eden: the same but for the top 180 lines, where Eden loses the saved depth (the plain way is the one that comes out wrong). `DRAW_LOG=1`: every draw of a `GPU_PASS` frame.

### First self-running test on the console, haze without whole copies (2026-12-26, update 24)

Handheld, update 23, regular clocks (average fps, seconds below 28.5): temple boss 29.7 (1 of 33 s; includes a view of 3,200 draws at 30), dragon 51.3, sky rocks 29.2, final level 29.6, **jungle S_03 25.6 (37 of 48 s)**, battle 39.9 (0 of 118 s; menus at 60, fights at 30).

- **Heat haze** (`fb_patch`, `dr_cov`; `FB_PART=0`: off): puffs drawn one after another each copied the whole picture before reading it (jungle: 8 copies a frame, 6.4 ms of the graphics chip). After the first copy only what the puff before painted is copied, about 28x28 pixels; none for a puff beside the picture. `FB_PART=2` (PC, OpenGL) compares every patched copy with the picture: 17,000 in two levels, none differed.
- **Leaving** no longer takes libnx's services away under running threads (fatal 2345-0008 at the end of the test): the system ends the process.
- **Story's sound mixer is the limit in the jungle** (see update 25). `spurs_pm_worker` (workload 1, one SPU by the game's own setting) uses 93 % of its core there and makes 172 of 187.5 blocks a second, 184 in the final level: the crackle that is left. Its time is spread over the two job modules, the job manager, DMA and the MP3 decoder.

### Silent sound buses recognised everywhere (2026-12-26, update 25)

Console, handheld, regular clocks, self-running test of updates 24 and 25 together: **187.5 blocks/s in every scene, nothing skipped or restarted** (jungle before: 172). Fps in play without reloads: temple boss, sky rocks and final level 30.0, jungle S_03 29.2 (27.2 before; 11 of 60 s below 28.5), battle 39.9. The single seconds at 1 to 9 fps every half minute are the unattended hero dying and the level loading again (`MUS_DEATH` in the log). The test ends without a crash. Only `story.nro` differs from update 24.

- **Why the jungle's mixer was so full**: the shortcut for silent buses (`port/spu_mixskip.c`, updates 18 and 19) compares everything the skipped function could read. One word of that, on the stack at +0x78, belongs to a caller and flips between 0 and 1 with where the job's blocks lie, which in busy scenes changes all the time: most silent buses counted as new and were mixed in full. The function gets fixed addresses in the module's data only, never the stack's, so the word is left out now (`OWN`).
- **Checked**: with `SPU_MIXSKIP=2` that word holds junk in every run compared. All 29 levels (`runs/mixall.sh`, 40 s each) and three for a minute: over 1.2 million silent buses, none wrong. Recorded sound with the shortcut, without it and with it again: same loudness, and as alike as two runs of one setting (`runs/f32cmp.py`; `AUDIO_WAV` is raw f32le stereo without a header).
- **Effect in Eden**, jungle S_03: 11 % less mixing time; slowed to the console's speed and beyond (`SPURS_LAG=1:230`) 185.7 to 187.7 blocks/s after loading, 177.7 to 187.5 before.
- `SPU_MIXWHY=1` says what makes silent buses look new.
- What is left is spread thin: MP3 decoding, the sampler and the buses that do play. Transfers are all needed (`SPU_DMA_LOG`), and 1 % of the samples lie in code the profile calls cold, so recording it again would gain nothing.

### The freeze on entering a level (2026-12-26, update 27)

Update 26 froze on the console in the first drawn frame of 03_DRAGON1; the sound went on. The log's `[hang]` lines had the graphics thread in `free()`, going round a damaged list of free blocks for ever.

- **Cause**, a fault of Mesa 20.1's nouveau driver: the chip code of all shaders lies in one area of 512 KB. When it is full the driver makes one of twice the size, in the middle of preparing a draw. That draw has already listed the old area, without a hold on it. If the command buffer happens to fill up before the draw is sent, the old area is freed, used and freed again. The dragon level passes 1 MB in its first frame with update 26's shaders (about 1054 KB in all; 888 KB before, so update 25 changed areas only once, while loading).
- **Reproduced** in Eden by forcing that flush: the old behaviour hangs, the new one goes on at 60 fps (0 instead of 2 freed areas used).
- **Fix** (`patches/mesa-nouveau.diff`): the draw lists the new area, and the first one is 4 MB, so it is not replaced at all in play (which also loaded every shader again). `[nv] shader code area full` in the log would say so; `NX_TEXT_KB=` sets the first size, for tests.
- Battle Mode has the same driver. Its one freeze on the console, never explained, may have been this.
- The build makes two lists Mesa generates (`scripts/nir_lists.py`), now that `nvc0_program.c` and `nvc0_screen.c` are compiled here.
- `prog_cache.bin` and `nv_cache.bin`: with something of an older version in front, whatever was added later was never read again, and the file grew with every start. Now only the usable part stays.

### Pictures traded instead of copied, lights in groups (2026-12-26, update 28)

**Whole-picture copies.** The game passes each finished picture through several full-size surfaces. In the jungle that was four or five copies a frame, about 3-4 ms of the console's graphics chip together with the one for the screen. `port/gl/d3d12_gl.c` now keeps a list of copies that wait until somebody needs them (`s_pend`): reading or drawing to a surface makes its copy; one that is overwritten first is never made; and if the *source* is about to be overwritten as a whole, the two surfaces trade their storage (`stor_swap`). The screen is shown from wherever the picture still is. The renderer adds what only it can know: that a copy's source is overwritten later in the same batch without being read (`copy_src_dead` in `rsx_d3d12_backend.c`, sent as depth 0x5A50). What is left are the copies the haze needs.

`COPY_LAZY=0` makes every copy at once; `COPY_STAT=1` prints how many were made, unread, traded; `COPY_LAZY=2` (PC only) checks: a traded-away surface is painted magenta and every result is compared with a copy made at once. All 29 levels (`runs/swapall.sh`) and a Battle Mode fight: about 160,000 compared, none wrong.

**Haze.** `dr_cov` gave up on a batch of puffs as soon as one corner lay behind the camera, and each such batch then copied the whole picture (swamp 5, sky rocks 4, beach 3 a frame). It now follows the edges to where they cross (`COV_AT`); puffs wholly behind paint nothing. Those three levels need no whole copy any more; a puff that fills the screen still does. `FB_PART=2` compares the patches, `COV_CHECK=1` (PC) proves that a draw taken to be beside the picture changes no pixel (25,000 in four levels, none did); `runs/hazeall.sh` does both in every level.

**Lights.** A light that reads the target it adds to has to wait for the ones before it only where they overlap. `light_run` puts lights that do not overlap next to each other, so the jungle's 26 lights need about 6 waits instead of 16. `LIGHT_SORT=0` turns it off, `LIGHT_CHECK=<k>` (PC) draws every k-th pass both ways, a negative k draws the recorded order twice as a control. Over the 24 levels that have such lights: 512 of 12,420 passes differed (6,616 of 655 million changed pixels); the control 592 of 12,500 (6,108 pixels), so the few differences are the graphics card's own.

Emulator self-test: all six scenes finish, saves unchanged, speeds about as with update 27 (its graphics chip is the PC's, so it cannot show the gain). On the console: the dragon level runs, no freeze; in the jungle copies went from 4.2 to 0.6 ms a frame and the waits from 26 to 12 (their time stayed at 1.5 ms). The frame rate did not move, for the reason below.

### The self-tuning no longer leaves depth first off (2026-12-26, update 29)

Update 28's jungle ran at 28-31 ms of graphics time a frame although the copies were gone: the scenery was drawn without its depth pass, which is worth 5.3 ms there. `df_frame` timed two settings (depth first, tailored shaders) in turn with one shared wait. A trial cut short by a loading screen passed the turn on, the other setting's result then held both for 600 frames, and depth first was only decided near the end of the scene (update 25 had been lucky). Now each has its own due time (`s_df_due`), a cut-off trial comes again after 30 frames, the console starts with depth first on (`DF_FIRST`), and a trial ends after 16 frames if all four groups agree by more than 1 ms instead of always taking 48, half of them the slow way. `DEPTH_FIRST_LIE=<ms>` tests it: right in both directions on the PC. The emulator's graphics timer always reads 0, so the gain only shows on the console.

### Movies (2026-12-27)

All 13 play, with sound: PC and Switch (the latter only in the emulator so far). They are MPEG-4 (DX50, 1280x720, 30 fps) with 16 MP3 tracks, one a language. What was wrong:

- **The clock never started**: only the first sound unit carries a time stamp (the others say FFFFFFFF:FFFFFFFF), and those were handed on as they came. `cellAdec` now counts on from the samples.
- **Lost sound**: its queue held 16 blocks and dropped the oldest. **A deadlock**: `cellVdec` answered BUSY to a player that then waited for a picture; it now waits a moment for room.
- **Grey blacks**: `cellVpost` had the two quantisation ranges the wrong way round (0 is full, 1 is 16-235).
- **PC: every second block of sound missing** (8 of 15 arrived). The device asks every 10 ms, for one or two blocks; two mixed back to back told libmixer the same read index twice, and it wrote both to one place. The PC's mixer now keeps blocks 4.8 ms apart. The game's own sound counts for itself and never minded.
- **Switch: the movie never opened its decoder**: libmixer's heap (0x50000000) was never mapped, there is no commit on a fault. `yz_heap_alloc` commits what it hands out.
- **Switch: a core lost to waiting**: the player's display thread spins until a picture is due. `port/story_movie_wait.cpp` lets it sleep 1 ms a round (`MOVIE_SPIN=1`: as before): 100 % -> 4 % of a core.
- **FFmpeg on the Switch**: `port/switch/ffmpeg.sh` builds just the MPEG-4 and MP3 decoders as static libraries (LGPL). The colour conversion has a NEON version, 9 -> 3 ms a picture in the emulator; decoding takes 3 ms there. The log has a line with both every 300 pictures.
- **The console closed the game as the opening began** (update 42; update 44 fixes it). While Horizon fills a buffer from the SD card, the buffer's pages are lent to it, and any other thread that touches them faults. The movie streams into guest memory in which the renderer's idle time looks for the coming level's textures (`rsx_d3d12_backend_idle`). `nx_house.c` now sends every read and write of guest memory through blocks of its own. Eden lends nothing, so it cannot show this.
- **Crashes on the console were silent**: `nx_remap.c` moves the program, but the system calls the crash handler of the first copy, whose log is closed. It passes them on now, and `abort` is logged too. `NX_CRASH_TEST=<s>:fault|abort` tries both.
- **Checked**: all 13, each played to its end (the others in the opening's place) and on into the level, PC and Eden. Every 256-sample block of sound equals the file's, but for the last 0.05 s after the first boss, where the player stops with the picture; pictures equal the file's. A capture's manifest notes the sound's position (`sound_blocks`): the picture is about 0.1 s ahead of what is heard, on both alike. Skip checked with the opening. The places in the story that start the other 12 were not played.

### The console freezes in Story too (2026-12-27, update 41)

Update 40 on the console: Story stopped the whole console 83 s in, in the first temple, at a steady 30 fps and 26 ms of graphics time. Log whole to its last line, no `[hang]`, no crash report. Cause still not proven. What is known:

- All four such freezes on record (updates 19, 29, 30, 40) had the memory at 1600 MHz, set by us with clkrst behind the system's back; none of the Battle runs at 1331 since. A game asks for that speed as a whole mode (apm configuration 0x92220007).
- Three of them, this one included, also had the self-timing of `SPEC` at work, two of them that of depth first too (2 s before the end here). Battle Mode lost both at once in update 31, so the two are not told apart.
- The console tested on runs Horizon OC with its own clock driver (`atmosphere/kips/hoc.kip`), at its default settings: on a Mariko console that lowers the graphics chip's voltage (`mariko_gpu_uv=2`, `mariko_gpu_vmin=610`). Every console result in this file was made with it. Not ours to change; a run without it would tell.

Update 41 is update 40 with another `env.txt`: no `NX_MEM_MHZ` (so 1331), `SPEC=1`, `DEPTH_FIRST=1` (both on, not timed any more). Story used 25 to 28 of its 33 ms at 1600; read `[gpu]` and the fps in the next log for what 1331 costs.

### Icon and window title (2026-12-27)

- `python scripts/make_icon.py` makes `game/icon.jpg` (Switch title and programs) and `game/icon.ico` (Windows) from the player's own disc: the Z badge on Battle Mode's orange menu, both out of `ARENA.MPK`. Needs Pillow. Run it before building; the pictures are the game's and stay local. `nsp.sh` and `pack.sh` take the first, `port/app.rc` the second (without it the programs have no icon).
- The installer (`nsp.sh`) now has a higher version number each time (`scripts/nsp_version.py`): Sphaira skips a title it has in the same version, and hacBrewPack always writes 0. Over MTP, send it under a file name that is not in the Install folder yet: a copy with the same name is dropped.
- The PC windows are called "Invizimals: The Lost Kingdom" and "... - Battle Mode". Frames per second and draws show in the title only with `show_fps = 1` in `settings.ini`.

### The orange arena, and every arena's shaders (2026-12-27, update 40)

In a play test, fights in the lava arena showed one flat orange screen with only the HUD on it.

- **Cause: our own rule from 2026-12-22, `BLEND_OFF_HALF_EXPORT`.** It drew every half-precision program of Battle Mode unblended, because the deferred passes blended with what the HUD had left switched on. The real reason, blending not reset at the flip, was found the same day, and since then those passes ask for no blending themselves. Logged over all arenas and the menus, the rule still changed two programs, both wrongly: the distance haze of the lava and desert arenas (0x09553001: depth to distance, 180 to 300 units, at most 55 %) covered the picture whole, and the arena's picture on the select screen (0x09555C01, a mask texture for alpha) had square edges. The rule is gone, in the backend and in `main.cpp`. `BLEND_OFF_FP` is still there for tests.
- **Every arena at once**: `ARENA_PICK=<part of a name>` (`port/arena_pick.cpp`; jungle fire desert ice air ocean rock metal dark; `list` names them) makes any fight take place there, locked or not. `arena_custom` (the editor's) and `arena_slam` (the Vita's camera arena, no scenery) are never offered on the PS3. `runs/arall.sh <tag> <build>` fights in all of them with pictures; none had been looked at before but the few that came up by chance.
- **Two seconds of standstill at the start of a fight in a new arena**: shader pairs nobody had met before, compiled on the spot (1.4 s for five on the console). All arenas were played with the OpenGL build and their 9 missing pairs now ship compiled.
- Update 39 on the console: a new Story area sent 510 textures in 20 ms (255 in 109 ms before), and the 60 to 90 ms frames after it are gone.

### What a texture cost to send, and two things that were not faults (2026-12-27, update 39)

From an ordinary session with update 38 (Story level 29.97 fps, Battle 29.99, one second below 28.5 in each):

- **A new area in Story, four frames of 62 to 92 ms:** 177 uploads took 142 ms, 0.8 ms each whatever their size. Mesa makes a memory block for each one (allocate, register, map, clear, and all of it back). `nvc0_miptree_transfer_map` takes a part of the screen's kept blocks now (up to 1 MB, writing only). Eden, 247 uploads at the start of a fight: 29 -> 3 ms. Read back 48 at a time: every texture as sent (what differs are 1280x720 targets drawn over later, with the old way too). `TEX_POOL=0`: as before.
- **Holes in Battle's sound were silence that is meant** in the recording made in Eden: faded to 0.00003 before. The counter leaves them out now. Not waiting for a block there was tried and taken out: one run had 4 holes instead of 1 where a level starts.
- **Two hitches of 0.1 s in fights are the game's own step:** 60 ms of work in Eden, spread over dozens of its functions, no hot spot.
- 19 and 54 s without a picture: main thread stopped, sound going on. Very likely the console's controller screen, which SDL opens (`SWITCH_JoystickUpdate`) and waits for.

### The renderer's switch that made stutter out of spare time (2026-12-27, update 38)

Update 37 on the console: main thread in the jungle 86 -> 70 % of a core, but the test still said 28.5 fps. Second by second:

- **The average counted level restarts.** Nobody plays the test, so the hero dies; the level starts again (music and intro line are opened anew) with about 1.5 s of standing still. Without those seconds, frames missing in a minute of jungle: 30 (update 32), 22 (33), 10 (34), 1 (37). `nx_test.c` leaves seconds with the loading clock out now and says how many loads there were and how many frames came late (over 41 ms, `g_gl_late`).
- **`frame_deep` kept switching itself off** (6 to 13 times a scene): it took waiting for the GPU as having time to spare, and came back only after two late frames, so the faster the rest got the more often it did so. On until the next menu now.
- Eden, new test: jungle 30.0, no second below 28.5, 1 late frame in 72 s; final 30.0, 3 in 80 s.

### What every load and store paid for (2026-12-27, update 37)

The game's main thread sets the pace of a slow frame (85 % of a core in the jungle on the console) and has no function worth rewriting: the largest is 5 %. So: what does all of the lifted code pay for? Counted over its profile, tests around loads and stores were about a fifth of the instructions it ran.

- **`scripts/ppu_fast.py <recompiled_rc>`**, after `ppu_regs.py`, for both games; running it again changes nothing.
  - **Loads** kept two addresses off the plain path: the raw SPU windows and the gcm ref-poll word. Both games ask for no raw SPU, and neither contains the system call that makes one (160). The ref word is read at displacement 8. 120,848 of Story's 124,348 loads (Battle 109,675 of 116,390) are now a plain load; a probe build saw no read of the ref word at all through menu and jungle.
  - **Stores** off one base register with no call, label or jump between them ask the page guard once. For this the page before a marked one is marked too (`spu_coherency.c`).
  - **`fmadds`** with three single operands (known by a forward pass over the function; 9,125 of 9,935) is one single precision `fma` instead of a double one and conversions. 60 million random cases: 5 differ from the old way, by the last bit, and there the new one is the correctly rounded one, as in the hardware.
- **Indirect calls** (`ppu_loader.cpp`, `icall_fast`): ps3_indirect_call_impl asks a dozen diagnostics each time. With none armed, the console takes a short way.
- **Result** (Eden, jungle, main thread, `runs/mainms.sh` twice in turn): 44.7 -> 30.7 and 41.8 -> 29.3 % of a core. story.nro 40.5 -> 31.9 MB.
- Looked at and left: byte swaps around vector lane copies, 1.3 %.
- The PC build takes the old way everywhere (the macros fall back).

### One sound library, five programs (2026-12-26, update 36)

Story's mixer thread again (55 to 90 % of a core in the jungle on the console).

- **The native sound loops serve every program that has them.** The game's five sound SPU programs were linked with the same library: the same functions at other addresses, with their tables at other addresses. `spu_snd.c` answered them in the mixer (9936) only; `K[]` now lists 26 places in five programs, each with its table's address. New: 16 bit samples to float, the 128 byte fill and copy; the decoder's pitch function (0x14400) is the mixer's 0x19D80 with another beginning.
- **Jumps from the end of a function.** `spu_merge.py` joins a function with one it ends by jumping to, and that copy never asked for the native loop (the filter at 0x1A280, the busiest loop of the mixer). `spu_snd_hook.py` sends those jumps through it (`TAIL`).
- **Asserts** (0x1AC50, 0x15BD8 in the decoder; 164 calls in the code) are only called when what they check is 0.
- `SND_CHECK=1` runs both and compares all 256 KB after each call: 2.2 million calls in the jungle and the sky rocks, not a bit differs. The places in 95DB and FB53 did not run in those scenes: not checked.
- Eden, jungle, against update 35, twice in turn: 1.28 -> 1.18 and 1.37 -> 1.25 ms a run of the mixer, 8 % less. Six scenes passed. What is left: imitated DMA and calls 33 %, the two programs 35, the job manager 11, native loops and MP3 19.
- Tried: no interrupt test at the loops' ends (`RC_PEND`). The mixer stops: it depends on interrupts arriving there.
- Run `spu_mp3_hook.py` and `spu_snd_hook.py` after `spu_merge.py`, as before.

### Quads by the block (2026-12-26, update 35)

Update 34 on the console: no freeze (sixth clean battle at 1331 MHz); temple 29.8 fps, dragon 48.0, sky rocks 29.7, final level 30.0, jungle 28.9 (8 of 75 s under 28.5), battle 39.9. In the jungle's slow seconds the graphics chip is waited for 1 to 2 ms only; the threads together ask for up to 3.5 cores (game 89 %, sound mixer 55 to 90, renderer 60, GL 48, jobs 35), so each stands ready without a core some of the time. Any work saved counts, on whichever thread.

- **Quads** (particles, grass, text; about 1,000 a frame in the jungle, 2,300 in the final level) were converted corner by corner on the renderer's thread. They go through `vplan_block` now, from 16 quads a draw on by a vertex worker (`quads_put`). `QUAD_CHECK=1` compares the bytes: 8.1 million quads in four levels, all the same. `QUAD_BLOCKS=0`: as before. Eden, jungle, on and off twice: array draws 7.4 -> 6.0 ms a frame, walk 15.7 -> 14.7. The console spends 2.4 ms on them in all, so expect less there.
- `scripts/nx_prof.py <log> <llvm-nm -n output>` adds `NX_PROF` samples up by function. `NX_PROF` works in Eden, on the console's own program. The PC's `PS3_SAMPLE` names a helper's neighbour instead of the helper: do not trust its function names.
- The game's own thread has no hot spot left: the busiest function takes 5.5 % of its work.

### One more frame under way when a level runs late (2026-12-26, update 34)

Update 33 on the console, six scenes, handheld, regular clocks: no freeze; temple 30.0 fps, dragon 48.1, sky rocks 29.1, final level 30.0, jungle 28.8, battle 39.9 (0 of 118 s under 28.5). The sky rocks run at 30.00 all the time but for restarts after the unattended hero falls; frames over 60 ms in the jungle went from 22 to 7, three of them restarts and one the first load. Left:

- **The jungle hovers between 28.4 and 29.9**: processor and graphics chip (25 ms, at most 38) are both near the 33 ms they have, and the renderer waited until the frame before was done with completely, so any frame that took longer missed its place on the screen. `FRAME_COUNT` is 3 with OpenGL now, and `frame_deep` lets it run one frame further ahead, only while frames come late: two within 3 s turn it on (until update 38 waiting for more than a quarter of the frame turned it off again; now it stays on until a menu). It costs one frame of delay from the pad to the screen while it is on. `RSX_DEEP=0`: never, `1`: always; `[deep]` in the log with `SLOW_FRAME`.
- The console's vertex buffer has 55 MB a part instead of 99 (the busiest frames write 2), so the third part costs next to nothing. `[threads] --` now says how much memory is in use.
- `[slow]` also says how long the renderer waited for the graphics chip.
- **Restarts after a fall take 1.7 to 2.4 s**: the renderer has nothing to do in that time, the title builds the level anew. The loading clock is already on. Not changed.

### Waiting for the graphics thread (2026-12-26, update 33)

Update 32 on the console, six scenes: no freeze; temple 30.0 fps, final level 30.1 (0 of 78 s under 28.5), battle 39.9 (0 of 118), jungle 28.6. `[slow]` named what was left:

- **A new texture cost about 7 ms and a new pipeline up to 27, neither of them for its own work**: the renderer asked the GL thread for it and waited until that thread had made every call queued before, up to a frame of them. Both are now handed out at once and get their GL part in their turn (`d3d12_gl_thread.h`; `GL_ASK=1`: as before). Only mapped buffers still wait.
- **256 texture places were too few for the jungle**: the same few textures were thrown out and uploaded again each time the camera came round. 512 now (`VP_TEX_SLOTS`), and the lists of `tex_ahead.py` hold all a level draws with in its first half minute.
- **A new target whose memory is all zeros is cleared** instead of filled by hand: the two 2048x2048 shadow maps took 60 ms in every level's second frame.
- In the emulator no frame after loading spends more than 8 ms on textures and pipelines (jungle on the console before: 25 frames in 75 s).
- Open: one PC start of the final level of about 150 came up without its opening scene, 273 draws a frame and 18 small icon textures more (a menu?). Not seen again in 72 starts with the new handover and 72 with the old; cause unknown. Start, Cross, Circle, Select, Triangle or Square alone do not give it.

### A level's textures while it loads (2026-12-26, update 32)

Update 31 on the console: three battles in a row without a freeze, 0 of 354 seconds under 28.5 fps, memory at 1331 MHz. A good sign, not a proof: the freeze came in some battles only.

- **Textures ahead** (`RSX_TEX_AHEAD=<list>`, `TEX_AHEAD=0`: off): a level's first frames brought up to 50 textures each (100 in the first second; the 570 named under update 31 were their size levels), after seconds in which the renderer had nothing to do. What a level draws with first lies at the same address with the same bytes in every run, on the PC as on the Switch, so a list says what to look for. Once the bytes are there (same checksum twice, 80 ms apart) the texture goes to the graphics chip while the title still loads. A draw takes it only if the bytes still have that checksum, as with any texture held from an earlier frame.
- The lists: `scripts/texall.sh tx 32 TEX_LIST=1` plays every level on the PC, `scripts/tex_ahead.py` makes `ahead_story.bin` from the logs (game-derived, stays local; 240 a level at most).
- Checked with `TEX_AHEAD_CHECK=1` (every byte compared when first drawn with): all 29 levels, 0 wrong. In the emulator texture work in the long first frames went from 98 ms to 0.1 ms; the frames still take 50 to 100 ms: geometry prepared for the first time, and the title itself. `SLOW_FRAME=50` in the console's `env.txt` will say how it divides there.

### The freeze again, stutters of our own making (2026-12-26, update 31)

Update 30 on the console: Battle Mode froze the whole console again, 100 s in, in a fight running at a steady 30 fps. The log lost only its last 122 bytes. So neither `GPU_PASS` nor depth first was the cause.

- **The freeze** (cause still not proven): all three on record (updates 19, 29, 30) had the memory at 1600 MHz; the battles logged at the system's 1331 MHz never froze, but those were older versions too. A fight uses about 14 of its 33 ms of graphics time, so Battle Mode now keeps 1331 (`NX_MEM_BATTLE=1600` brings the other back) and takes the tailored shaders without timing them again and again (`SPEC=1`; every trial said they win 0.8 ms).
- **Stutters in Battle Mode's menus and slower Story scenes**: the black-flash recorder of update 30. Each picture it kept stopped the game for about 1.9 s (11 pictures, 11 stops), and the jungle fell from about 30 to 25 fps. Only with `FLASH=1` now. In Story it saw nothing but whole fades to black.
- **The dip after loading**: update 30's longer loading clock did not help (10.7 fps in that second, at 1785 MHz). With `FPS_LOG`, `[hitch]` now says what a frame over 60 ms went on: in the emulator the final level's first frames prepare about 570 textures, up to 227 in one, and no shaders. Not fixed yet.
- The test menu's last entry plays only the battle, three times (`NX_MENU=31`).

### A console freeze in Battle Mode, black flashes, the dip after loading (2026-12-26, update 30)

Update 29 on the console: jungle graphics time 30 -> 25 ms, 28.0 fps with the hero's deaths in it. But the whole console froze in Battle Mode's menus, and large black parts flashed in the sky rocks.

- **The freeze** (cause suspected, not proven): no `[hang]` line, so the whole system stopped. The log's size on the card counted 2,640 bytes whose text was lost; laid against the run before, that is a `GPU_PASS` report and about one line more, so it died within a second of one. Also new in that run: depth first on from the start (`DF_FIRST`), which Battle Mode had never drawn with. It gains nothing there, so it is off now (`nx_boot.c`), and `GPU_PASS` runs only when asked for in the test's Story scenes, never while playing. During the test the log is written through every second (`nx_log_safe`).
- **Black flashes** (not explained yet): not a rounding difference between the depth and the colour pass. `NV_PRINT=vs` writes out the chip code of every vertex program and `scripts/vs_invariance.py` follows how each works out its position: the same steps in all pairs, freshly compiled and from the pack. `flash_look` (`FLASH=1`, always in the test) keeps a small picture before and after whenever over 2 % of it turns black, with what the self-tuning was doing. In the emulator it only caught the camera swinging under a dark mushroom and the fade of a reload.
- **10 to 12 fps in the first second of a level**: the loading clock ended when the card had been read, just before the first full frames. It now stays until the level has run well for a second, 4 s at most, after a real load only (`loading()`).

### Tailored shaders for every level (2026-12-26, update 26)

Only `spec_story.bin`, `prog_pack.bin` and `nv_pack.bin` differ from update 25. On the console the temple boss ran at 29.9 fps, then the test froze entering the dragon level: see update 27.

- **Before**, the copies of the pixel programs made for their constants (update 17) had been picked from the temple. In the other levels most scenery ran the general copy: of what could be left out, weighted by pixels, 37 % was in the jungle, 2 % in the sky rocks, 22 % in the final level. Now 71 to 98 %, mostly above 90.
- `spec_pick.py --copies=10 --worth=.5 --plain=<programs>`: several copies a program, each time the one that saves most. `runs/fpkall.sh` records all 29 levels, `runs/speccov.py <spec.bin>` says what a list covers. 236 copies instead of 163.
- **Picture** (`runs/speccheckall.sh`, before two programs were taken out): 104,000 real draws of all levels made both ways, 99 % the same to the bit, nearly all others off by 1/255 in a few pixels. The two programs with more than that keep only their general copy (`--plain`: 3dc6568541ee9c3c, cc50bf211ae8a8be).
- **Made-up input** (`SPEC_TEST=1`) shows large differences for some copies: where a highlight takes the logarithm of a negative number the original's pixel is invalid and black, though the highlight is multiplied by a constant 0; the copy has no highlight left and keeps the colour. `SPEC_TEST=2` (logarithms that are always numbers, on both sides) brings the copies with more than 0.05 % differing from about 27 to 5, three of them general ones.

### Shaders from a list instead of from play (2026-12-27)

The public build used to play every level and arena in four windows for about 15 minutes to collect the shaders for the console (`record.py`, gone now), and still met only 221 of the 278. Now `port/switch/shaders/recipe.txt` says where each one lies on the disc and with which settings the games draw with it, and `shader_recipe` (`port/gl/shader_recipe.c`) makes `glsl_pack.bin` from that in a second.

- All shader programs of both games lie readable in `EBOOT.elf` and `ARENA.MPK`: 890 pixel and 197 vertex programs, of which the games were seen to use the ones listed.
- The renderer and the tool make the text with the same code (`rsx_shader_text.h` in ps3recomp), as the caches go by the text's hash. Each line holds that hash; one that does not match stops the build.
- **Checked**: the 278 are byte for byte those of the pack of update 44. The other 24 texts of that pack were copies of these under the names of older versions.
- `ahead_story.bin` (which textures a level draws with first: addresses, sizes, checksums) comes with the source too.
- **A shader that is missing** is translated by the console when it first appears, as before. To add it: a PC build with `-DPORT_RSX_GL=ON`, `RSX_RECIPE=<file>` while playing, then `make_recipe.py`. `WINDOW_HIDDEN=1` runs without a window.
