/* nx_test.c -- while test.txt lies in the game's folder (gone once the test is through), or with L or ZL held as Story starts: a list of its levels to go straight into, and a test that visits heavy
 * scenes by itself. All of it plays on a copy of the saves (testsave/); the real ones (gamedata/) are only read.
 * The scenes of the test are separate starts of the program: spawn.txt carries NX_SELFTEST=<scene> to the next one.
 * selftest/results.txt: a line for each; selftest/scene<n>.log: their logs.
 * For Eden: NX_MENU=<entry> in env.txt picks without buttons, NX_MENU=m opens the list. */
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <stdarg.h>
#include <sys/iosupport.h>
#include <malloc.h>
#include <pthread.h>
#include <sys/stat.h>
#include "nx_port.h"
extern unsigned g_gl_draws, g_gl_frames, g_gl_late; extern volatile int nx_loading;
#define SAVES "/dev_hdd0/home/00000001/savedata"
#define STORY "/dev_bdvd/PS3_GAME/USRDIR/STORY.SELF"
#define ARENA "/dev_bdvd/PS3_GAME/USRDIR/ARENA.SELF"
#define ARENA_ARGS "--exit_eboot;" STORY ";--save_path;BLES00000_1"

static const char* const s_levels[] = {
    "01_L1_TEMPLE_S_01", "01_L1_TEMPLE_S_02", "01_L1_TEMPLE_S_03", "01_L1_TEMPLE_S_05", "02_L2_JUNGLE_S_01", "02_L2_JUNGLE_S_03",
    "02_L2_JUNGLE_S_04", "02_L2_JUNGLE_S_05", "03_DRAGON1", "04_L3_SKYROCKS_S_01", "04_L3_SKYROCKS_S_03", "04_L3_SKYROCKS_S_04",
    "04_L3_SKYROCKS_S_05", "05_BOSS1_LOADER", "06_DRAGON2", "07_L4_SWAMP_S_01", "07_L4_SWAMP_S_02", "07_L4_SWAMP_S_03", "07_L4_SWAMP_S_05",
    "08_L5_BEACH_S_01", "08_L5_BEACH_S_03", "08_L5_BEACH_S_04", "08_L5_BEACH_S_05", "09_DRAGON3", "10_L6_FINAL_S_01", "10_L6_FINAL_S_02",
    "10_L6_FINAL_S_04", "10_L6_FINAL_S_05", "11_BOSS2_MAX_BLACK" };
#define NLEV ((int)(sizeof s_levels / sizeof *s_levels))
static const struct { const char* level; int secs; } s_scene[] = {      /* NULL: a battle */
    { "01_L1_TEMPLE_S_03", 90 }, { "03_DRAGON1", 90 }, { "04_L3_SKYROCKS_S_01", 90 }, { "10_L6_FINAL_S_01", 90 }, { "02_L2_JUNGLE_S_03", 90 }, { NULL, 170 },
    { NULL, 170 }, { NULL, 170 }, { NULL, 170 } };                       /* and by itself: the battle three times (is it free of freezes?) */
#define BATTLES 6
#define TEST_OF(k) ((k) < BATTLES ? (k) + 1 : (k) - BATTLES + 1), ((k) < BATTLES ? BATTLES : NSCENE - BATTLES)
#define M_BATTLES (NLEV + 2)
#define NSCENE ((int)(sizeof s_scene / sizeof *s_scene))

/* NX_TEST_SECS=<n>: shorter scenes, to try the test itself */
static int secs(int k) { const char* e = getenv("NX_TEST_SECS"); return e ? atoi(e) : s_scene[k].secs; }
static void story_args(char* o, size_t n, const char* level) { snprintf(o, n, "--save_path;BLES00000_1;--skipbootseq;--level;%s", level); }
static void copy_tree(const char* from, const char* to)
{
    DIR* d = opendir(from); struct dirent* e; if (!d) return;
    mkdir(to, 0777);
    while ((e = readdir(d))) {
        char a[600], b[600]; struct stat st; if (e->d_name[0] == '.') continue;
        snprintf(a, sizeof a, "%s/%s", from, e->d_name); snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        if (stat(a, &st)) continue;
        if (S_ISDIR(st.st_mode)) { copy_tree(a, b); continue; }
        FILE* i = fopen(a, "rb"); FILE* o = i ? fopen(b, "wb") : NULL; static char buf[65536]; size_t k;
        if (o) { while ((k = fread(buf, 1, sizeof buf, i))) fwrite(buf, 1, k, o); fclose(o); }
        if (i) fclose(i);
    }
    closedir(d);
}
static void fresh_saves(void)
{
    static const char* const up[] = { "testsave", "testsave/dev_hdd0", "testsave/dev_hdd0/home", "testsave/dev_hdd0/home/00000001" };
    for (int i = 0; i < 4; i++) mkdir(up[i], 0777);
    copy_tree("gamedata" SAVES, "testsave" SAVES);
}
/* A text screen's picture and driver memory can stay locked after it closes. The game takes its own memory and its
 * threads' stacks from the same heap and would run into it, so a screen gets a stretch of its own, never given back.
 * libnx asks these three for all of its memory (they are weak there). */
#define POOL (48u << 20)
static uint8_t* s_pool; static size_t s_pool_at; static Thread* volatile s_pool_for;
void* __libnx_alloc(size_t n) { return malloc(n); }
void* __libnx_aligned_alloc(size_t al, size_t n)
{
    n = (n + al - 1) & ~(al - 1);
    if (s_pool && s_pool_for && s_pool_for == threadGetSelf()) {
        const size_t at = (s_pool_at + al - 1) & ~(al - 1);
        if (at + n <= POOL) { s_pool_at = at + n; return s_pool + at; }
    }
    return aligned_alloc(al, n);
}
void __libnx_free(void* p) { if (s_pool && (uint8_t*)p >= s_pool && (uint8_t*)p < s_pool + POOL) return; free(p); }
static void screen_open(void) { if (!s_pool) s_pool = memalign(0x200000, POOL); s_pool_for = threadGetSelf(); consoleInit(NULL); }
static void screen_close(void) { consoleExit(NULL); s_pool_for = NULL; }

/* stdout is the log by now: straight to the device consoleInit has put in its place. */
static void put_screen(const char* f, ...)
{
    char l[600]; va_list v; va_start(v, f); const int n = vsnprintf(l, sizeof l, f, v); va_end(v);
    const devoptab_t* d = devoptab_list[STD_OUT];
    if (n > 0 && d && d->write_r) d->write_r(_REENT, NULL, l, (size_t)n < sizeof l ? (size_t)n : sizeof l - 1);
}

/* 0: leave; 1: the test; 2..: a level */
static int menu(void)
{
    PadState pad; int at = 1, r = -1; { char l[64] = ""; FILE* f = fopen("test.txt", "r"); if (f) { if (fgets(l, sizeof l, f) && !strncmp(l, "battle", 6)) at = M_BATTLES; fclose(f); } } screen_open();
    padConfigureInput(1, HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad);
    while (r < 0 && appletMainLoop()) {
        padUpdate(&pad); const u64 k = padGetButtonsDown(&pad); const int n = NLEV + 3;
        if (k & HidNpadButton_AnyDown) at = (at + 1) % n;
        if (k & HidNpadButton_AnyUp) at = (at + n - 1) % n;
        if (k & HidNpadButton_AnyRight) at = at + 10 < n ? at + 10 : n - 1;
        if (k & HidNpadButton_AnyLeft) at = at > 10 ? at - 10 : 0;
        if (k & HidNpadButton_A) r = at;
        if (k & HidNpadButton_B) r = 0;
        put_screen("\x1b[1;1H\x1b[0m  Invizimals: test menu   (up/down, A: go, B: normal game)\n  Plays on a copy of your saves. Your own progress is not touched.\n\n");
        for (int i = 0; i < n; i++)
            put_screen("%s  %s%-62s\x1b[0m\n", i == at ? "\x1b[7m" : "", i == at ? "> " : "  ",
                   i == 0 ? "Normal game" : i == 1 ? "Test: 6 scenes that play by themselves, about 12 minutes" : i == M_BATTLES ? "Test: only the battle, three times, about 10 minutes" : s_levels[i - 2]);
        consoleUpdate(NULL);
    }
    screen_close();
    return r < 0 ? 0 : r;
}
/* Between the scenes (as .nro files the player starts each one): where the test is. */
static void show(const char* t, int secs)
{
    PadState pad; screen_open(); padConfigureInput(1, HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad);
    put_screen("\x1b[3;1H%s", t);
    for (int i = 0; i < secs * 20 && appletMainLoop(); i++) { padUpdate(&pad); if (padGetButtonsDown(&pad) & HidNpadButton_A) break; consoleUpdate(NULL); svcSleepThread(50000000); }
    screen_close();
}
static void between(void)
{
    char l[256], t[400]; int k = -1, arena = 0; FILE* f = fopen("spawn.txt", "r"); if (!f) return;
    while (fgets(l, sizeof l, f)) { if (!strncmp(l, "NX_SELFTEST=", 12)) k = atoi(l + 12); if (!strncmp(l, "PS3_BOOT_PATH=", 14)) arena = strstr(l, "ARENA") != NULL; }
    fclose(f); if (k < 1 || k >= NSCENE) return;
    if (arena && k >= BATTLES && nx_can_restart()) return;
    if (!arena) { snprintf(t, sizeof t, "  Test: scene %d of %d starts now.\n\n  %s\n", TEST_OF(k),
        nx_can_restart() ? "The next one follows by itself. Nothing to press." : "The game closes by itself after it. Then start Story again."); show(t, 3); return; }
    snprintf(t, sizeof t, "  Test: only the battle is left (scene %d of %d).\n\n  Start BATTLE instead of Story. (A closes this.)\n", TEST_OF(k)); show(t, 30);
    nx_house_stop(); exit(0);
}
/* Opened from the album the homebrew menu has a few hundred MB: say so instead of dying somewhere in the middle. */
void nx_check_memory(void)
{
    u64 all = 0; svcGetInfo(&all, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    printf("[nx] applet type %d, %llu MB for the program\n", (int)appletGetAppletType(), (unsigned long long)(all >> 20));
    if (all >= 2500ull << 20 && !getenv("NX_TEST_LOWMEM")) return;
    show("  Not enough memory: the homebrew menu was opened from the Album.\n\n"
         "  Close it and start Invizimals from its own icon on the home screen.\n\n  (A closes this.)\n", 60);
    nx_house_stop(); exit(0);
}
static int held(void)
{
    PadState pad; padConfigureInput(1, HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad);
    for (int i = 0; i < 12; i++) { padUpdate(&pad); if (padGetButtons(&pad) & (HidNpadButton_L | HidNpadButton_ZL)) return 1; svcSleepThread(20000000); }
    return 0;
}
/* Before the log is opened: the last scene's log is kept under its number. */
void nx_test_keep_log(void)
{
    char l[256], to[64]; int k = 0; FILE* f = fopen("spawn.txt", "r"); if (!f) return;
    while (fgets(l, sizeof l, f)) if (!strncmp(l, "NX_SELFTEST=", 12)) k = atoi(l + 12);
    fclose(f); if (k < 1 || k > NSCENE) return;
    snprintf(to, sizeof to, "selftest/scene%d.log", k); remove(to);
    rename(s_scene[k - 1].level ? "run_story.log" : "run_arena.log", to);
}
/* env.txt has been read. `waiting`: another start left what comes next. 1: something was picked here instead. */
int nx_test_menu(int waiting)
{
    const char* e = waiting ? NULL : getenv("NX_MENU"); int r;
    if (e && *e != 'm') r = atoi(e); else if (e) r = menu(); else { if (waiting ? !held() : access("test.txt", F_OK) && !held()) { if (waiting) between(); return 0; } r = menu(); }
    if (r < 1 || r > M_BATTLES) return 1;
    fresh_saves(); setenv("NX_TEST", "1", 1);
    if (r == M_BATTLES) { char n[8]; snprintf(n, sizeof n, "%d", BATTLES); mkdir("selftest", 0777); remove("selftest/results.txt"); setenv("NX_SELFTEST_NEXT", n, 1); nx_exitspawn(ARENA, ARENA_ARGS); exit(0); }
    if (r == 1) { mkdir("selftest", 0777); remove("selftest/results.txt"); setenv("NX_SELFTEST", "0", 1); }
    char a[200]; story_args(a, sizeof a, r == 1 ? s_scene[0].level : s_levels[r - 2]);
    setenv("PS3_BOOT_PATH", STORY, 1); setenv("PS3_ARGV", a, 1);
    printf("[test] %s\n", a);
    return 1;
}
/* What the next start must know (nx_exitspawn). */
void nx_test_hand_over(FILE* f)
{
    if (getenv("NX_TEST")) fprintf(f, "NX_TEST=1\n");
    const char* n = getenv("NX_SELFTEST_NEXT"); if (n) fprintf(f, "NX_SELFTEST=%s\n", n);
}

static void* run(void* arg)
{
    const int k = (int)(intptr_t)arg; unsigned f0 = g_gl_frames, d0 = g_gl_draws; double sum = 0, dsum = 0, low = 999; int n = 0, slow = 0, was = 1, loads = 0; unsigned l0 = g_gl_late, late = 0; char line[240];
    u64 t0 = armGetSystemTick(); const u64 begin = t0;
    while (armTicksToNs(armGetSystemTick() - begin) < (u64)secs(k) * 1000000000ull) {
        svcSleepThread(1000000000);
        const u64 t = armGetSystemTick(); const double s = armTicksToNs(t - t0) / 1e9; const unsigned f = g_gl_frames - f0, d = g_gl_draws - d0;
        const unsigned l = g_gl_late - l0; const int ld = nx_loading, skip = ld | was; l0 += l; if (ld && !was && n) loads++; was = ld;
        t0 = t; f0 += f; d0 += d;
        const double fps = f / s, dr = f ? (double)d / f : 0;
        if (dr < 100) continue;                                /* menus, loading screens */
        if (skip) continue;                                    /* a level that starts, or starts again: nobody plays, so the hero dies */
        late += l; n++; sum += fps; dsum += dr; if (fps < low) low = fps; if (fps < 28.5) slow++;
    }
    if (n) snprintf(line, sizeof line, "%d %s: %.1f fps, lowest second %.1f, %d of %d s below 28.5, %u late frames, %d loads left out, %.0f draws\n", k + 1, s_scene[k].level ? s_scene[k].level : "battle", sum / n, low, slow, n, late, loads, dsum / n);
    else snprintf(line, sizeof line, "%d %s: nothing drawn\n", k + 1, s_scene[k].level ? s_scene[k].level : "battle");
    printf("[test] %s", line);
    FILE* o = fopen("selftest/results.txt", "a"); if (o) { fputs(line, o); fclose(o); }
    if (k + 1 >= NSCENE || k + 1 == BATTLES) { remove("test.txt"); printf("[test] done\n"); fflush(NULL); nx_house_stop(); exit(0); }
    char next[8], a[200]; snprintf(next, sizeof next, "%d", k + 1); setenv("NX_SELFTEST_NEXT", next, 1);
    if (s_scene[k + 1].level) { story_args(a, sizeof a, s_scene[k + 1].level); nx_exitspawn(STORY, a); }
    else nx_exitspawn(ARENA, ARENA_ARGS);
    return NULL;
}
/* All of the environment is there. */
void nx_test_start(void)
{
    if (!getenv("NX_TEST")) return;
    setenv("PS3_GAMEDATA_ROOT", "sdmc:/switch/invizimals/testsave", 1);
    const char* e = getenv("NX_SELFTEST"); const int k = e ? atoi(e) : -1; if (k < 0 || k >= NSCENE) return;
    static char st[2600], ps[2600]; size_t a = 0, b = 0; st[0] = ps[0] = 0;
    if (s_scene[k].level) {      /* round and about, jumping and hitting, as runs/tour.sh on the PC */
        static const char* const way[] = { "128,0,128,128", "128,0,230,128", "60,0,128,90", "128,0,128,128", "200,0,20,128", "128,255,255,140" };
        b += (size_t)snprintf(ps, sizeof ps, "8:0x2000,10:0x2000");
        for (int t = 20, i = 0; t < s_scene[k].secs; t += 4, i++) {
            a += (size_t)snprintf(st + a, sizeof st - a, "%s%d:%s", i ? ";" : "", t, way[i % 6]);
            b += (size_t)snprintf(ps + b, sizeof ps - b, ",%d:0x4000,%d:0x8000,%d:0x4000", t + 1, t + 2, t + 3); }
        setenv("PAD_STICKS", st, 1);
    } else {
        b += (size_t)snprintf(ps, sizeof ps, "30:0x4000,37:0x8,45:0x4000,53:0x4000,62:0x4000,70:0x4000");
        for (int t = 84; t < s_scene[k].secs; t += 4) b += (size_t)snprintf(ps + b, sizeof ps - b, ",%d:0x1000", t);
    }
    setenv("PAD_SCRIPT", ps, 1); setenv("PAD_SCRIPT_HOLD", "6", 1);
    pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 0x20000);
    pthread_create(&th, &at, run, (void*)(intptr_t)k);
    printf("[test] scene %d of %d\n", TEST_OF(k));
}
