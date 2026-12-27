/* nx_boot.c -- what run.sh does on the PC: the working folder, the log, the
 * environment and the ELF path. Everything lives in sdmc:/switch/invizimals/:
 *   game/dev_bdvd/PS3_GAME/...   the game's files
 *   settings.ini, env.txt        player settings; extra NAME=value lines
 *   run_<game>.log, saves, glsl_cache.bin
 */
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nx_port.h"
extern volatile int nx_log_safe;

#ifndef NX_GAME
#define NX_GAME "story"
#endif
#define NX_PROGRAM_ID 0x01001a5b1e500000ull   /* launcher/npdm.json */
#define DIR_ "sdmc:/switch/invizimals"

/* Leaving always ends the whole process. Going back to a loader would unmap this
 * program under its own threads, and nx_vm.c still holds the loader's heap. */
u32 __nx_applet_exit_mode = 1;

/* The last of the exit handlers. libnx would now close its services one by one under threads that still
 * use them (fatal 2345-0008, not initialized): have the system end the process as a whole instead. */
static void leave(void)
{
    nx_house_stop();
    if (appletGetAppletType() == AppletType_Application && R_SUCCEEDED(serviceDispatch(appletGetServiceSession_SelfController(), 0)))
        svcSleepThread(10000000000ll);
}

/* What the player has to copy by hand: say which file is missing instead of just dying. */
static void check_files(void)
{
    static const char* const need[] = {
        "game/dev_bdvd/PS3_GAME/USRDIR/EBOOT.elf", "game/dev_bdvd/PS3_GAME/USRDIR/ARENA.elf",
        "dev_flash/sys/external/flashATRAC.pic", "firmware/libsre_image.bin", "firmware/libspurs_jq_image.bin",
        "progs_" NX_GAME ".bin",
    };
    char miss[900] = ""; size_t n = 0; struct stat st;
    for (unsigned i = 0; i < sizeof need / sizeof *need; i++)
        if (stat(need[i], &st)) { n += (size_t)snprintf(miss + n, sizeof miss - n, "%s\n", need[i]); }
    if (!n) return;
    printf("[nx] missing files in " DIR_ ":\n%s", miss); fflush(NULL);
    ErrorApplicationConfig c;
    errorApplicationCreate(&c, "Files are missing on the SD card (details).", miss);
    errorApplicationSetNumber(&c, 1);
    errorApplicationShow(&c);
    nx_house_stop();
    exit(1);
}

static const char* const s_env[][2] = {
    { "PS3_VERBOSE", "0" }, { "SPU_INTERP_UNLIFTED", "1" }, { "SPURS_PM_REAL_ADDR", "1" }, { "GCM_BLIT_GPU", "1" },
    { "GCM_FLIP_QDEPTH", "1" }, { "GCM_BLIT_SKIP", "1" }, { "SPURS_IDLE_PROBE", "0" }, { "DISP_SURF", "1" }, { "GCM_SEMA_ACQUIRE", "1" },
    { "GCM_SEMA_ACQUIRE_MS", "500" }, { "GCM_PARK_GRACE_MS", "1000" }, { "ZOCC_SKIP", "1" },
    { "FS_ALIAS", "DIALOG/EN/=DIALOG/UK/" }, { "PS3_PRIO_START_NAMES", "_cellsurMixer" },
    { "PS3_DEV_FLASH", DIR_ "/dev_flash" }, { "PS3_USRDIR_BASE", DIR_ "/game/dev_bdvd/PS3_GAME" }, /* the movies */ { "RSX_GLSL_PACK", DIR_ "/glsl_pack.bin" }, { "RSX_PROG_LIST", DIR_ "/progs_" NX_GAME ".bin" }, { "RSX_SPEC_LIST", DIR_ "/spec_" NX_GAME ".bin" }, { "RSX_TEX_AHEAD", DIR_ "/ahead_" NX_GAME ".bin" },
    /* libnx locks are far dearer than the desktop's when several threads want one (a read lock takes a mutex) */
    { "SPU_MFC_LOOKUP_CACHE", "1" }, { "PS3RECOMP_SPURS_WORKER_WAKE", "1" },
    { "FIRMWARE_LLE_DIR", DIR_ "/firmware" },   /* libsre_image.bin, libspurs_jq_image.bin: without them SPURS queues are only approximated */
};
static void env_file(const char* name)
{
    FILE* f = fopen(name, "r"); char l[1024];
    if (!f) return;
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char* eq = strchr(l, '=');
        if (l[0] == '#' || !eq || eq == l) continue;
        *eq = 0; setenv(l, eq + 1, 1);
    }
    fclose(f);
}
void nx_boot(int* argc, char*** argv)
{
    static char elf[256]; static char* av[3];
    mkdir("sdmc:/switch", 0777); mkdir(DIR_, 0777); chdir(DIR_);
    nx_test_keep_log();
    if (nx_house_start("run_" NX_GAME ".log") && freopen("nxlog:", "w", stdout)) { setvbuf(stdout, NULL, _IOLBF, 1024); dup2(fileno(stdout), fileno(stderr)); }
    setvbuf(stderr, NULL, _IOLBF, 1024);
    for (unsigned i = 0; i < sizeof s_env / sizeof *s_env; i++) setenv(s_env[i][0], s_env[i][1], 0);
    /* Battle Mode's command ring is 64 KB, about a frame: handed out whole, the game waits at every
     * lap until the renderer has read all of it, and the two take turns. */
    if (!strcmp(NX_GAME, "arena")) setenv("GCM_FIFO_SEGMENT", "0x8000", 0);
    else setenv("FPS_LEVEL", "30", 0);   /* Battle Mode keeps to 30 by itself */
    env_file("env.txt");
    nx_check_memory();
    if (!strcmp(NX_GAME, "arena")) { const char* m = getenv("NX_MEM_BATTLE"); setenv("NX_MEM_MHZ", m ? m : "0", 1); }   /* see below */
    nx_house_run();
    check_files();
    { extern void nx_main_thread(void); nx_main_thread(); }
    atexit(leave);
    remove("spawn.txt.used");
    if (!strcmp(NX_GAME, "story") && nx_test_menu(!access("spawn.txt", F_OK))) remove("spawn.txt");
    if (!rename("spawn.txt", "spawn.txt.used")) {   /* left by the other game, for this one only */
        char l[256] = ""; FILE* f = fopen("spawn.txt.used", "r");
        if (f) { if (!fgets(l, sizeof l, f)) l[0] = 0; fclose(f); }
        if (!strstr(l, "ARENA") == !!strcmp(NX_GAME, "arena")) env_file("spawn.txt.used");
    }
    nx_test_start();
    { extern void nx_crash_test(void); nx_crash_test(); }
    /* Every freeze of the whole console in Battle Mode was with the memory at 1600 MHz (three of eight runs or so; none of
     * ten at the system's 1331), the last two with the graphics self-tuning. A fight needs 14 of its 33 ms: it goes without both. */
    if (!strcmp(NX_GAME, "arena")) { setenv("DEPTH_FIRST", "0", 0); setenv("SPEC", "1", 0); if (!getenv("GPU_PASS_BATTLE")) unsetenv("GPU_PASS"); }
    else if (!getenv("NX_TEST")) unsetenv("GPU_PASS");
    /* Story draws the same way throughout; left unset, both would time themselves in the middle of play. */
    if (!strcmp(NX_GAME, "story")) { setenv("DEPTH_FIRST", "1", 0); setenv("SPEC", "1", 0); }
    nx_log_safe = getenv("NX_SELFTEST") != NULL && !strcmp(NX_GAME, "arena");
    snprintf(elf, sizeof elf, DIR_ "/game/dev_bdvd/PS3_GAME/USRDIR/%s", !strcmp(NX_GAME, "arena") ? "ARENA.elf" : "EBOOT.elf");
    av[0] = (*argc > 0 && *argv && (*argv)[0]) ? (*argv)[0] : (char*)"invizimals"; av[1] = elf;
    *argc = 2; *argv = av;
    appletSetAutoSleepDisabled(true);
    {
        extern const char* nx_remap_note; extern u32 nx_remap_rc; extern u64 nx_remap_base; extern char _start[];
        printf("[nx] large pages for the program: %s, 0x%X, %llx -> %p\n", nx_remap_note, nx_remap_rc, (unsigned long long)nx_remap_base, (void*)_start);
    }
    printf("[nx] " NX_GAME ", %s, applet type %d, heap free %llu MB\n", envIsNso() ? "installed title" : "homebrew",
           (int)appletGetAppletType(), ({ u64 a = 0, b = 0; svcGetInfo(&a, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
           svcGetInfo(&b, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0); (unsigned long long)(a >> 20); }));
}
int nx_app_running(void) { g_nx_frames++; return appletMainLoop(); }

/* Story and Battle Mode hand over to each other: leave the boot path and arguments
 * for the other program, then have the system start the title again. The launcher
 * (launcher/main.c) reads spawn.txt and picks the program. */
int nx_can_restart(void) { u64 id = 0; svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0); return id == NX_PROGRAM_ID; }
extern void nx_test_hand_over(FILE* f);
int nx_exitspawn(const char* path, const char* args)
{
    printf("[nx] exitspawn %s (%s)\n", path, args);
    FILE* f = fopen("spawn.txt", "w");
    if (!f) return 0;
    fprintf(f, "PS3_BOOT_PATH=%s\nPS3_ARGV=%s\n", path, args); nx_test_hand_over(f); fclose(f);
    nx_house_stop();
    if (nx_can_restart()) {
        Result r = appletRestartProgram(NULL, 0);
        printf("[nx] restart: 0x%X\n", r); nx_house_stop();
        if (R_SUCCEEDED(r)) svcSleepThread(10000000000ll);   /* the system ends this process */
    }
    /* Not our title, or refused: the next start goes on from spawn.txt. */
    printf("[nx] start %s to go on\n", strstr(path, "ARENA") ? "battle.nro" : "story.nro");
    nx_house_stop();
    exit(0);
}
void __real_SDL_SetWindowSize(void*, int, int);
/* The window is made by the GL layer; SDL's own resize on docking is fatal. */
void __wrap_SDL_SetWindowSize(void* w, int x, int y) { (void)w; (void)x; (void)y; }
