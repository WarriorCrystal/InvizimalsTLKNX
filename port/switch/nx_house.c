/* nx_house.c -- one thread that looks after the rest, ahead of all others and nearly always asleep.
 *
 * - The log: printing puts a line in memory, this thread takes it to the SD card, whose writes
 *   would otherwise stop the game's own threads for milliseconds.
 * - The clocks, at the values Nintendo's own games get: graphics 460.8 MHz in the hands and 768
 *   docked, the CPU 1785 MHz while loading and 1020 otherwise. Asked for again whenever the system
 *   has set its own (docking, waking up), and given back at the end. NX_CPU_MHZ=<n> keeps the CPU
 *   at n all the time, NX_GPU_MHZ=<n> the graphics chip; 0 leaves either alone. The memory keeps
 *   the system's own speed. NX_MEM_MHZ=1600: Nintendo's other mode for the hands with the same CPU
 *   and graphics speeds (performance configuration 0x92220007; the usual 0x92220008 has 1331).
 * - Features of the graphics chip that the driver leaves off (nx_gm20b.h): NX_GPU=<bits>, 1 early
 *   depth culling, 2 tiled drawing, 4 no cache flush per draw (default 5); NX_RT_COMP=1 compressed
 *   render targets. NX_GPU_AB=<s> goes through them twice, so many seconds each, in the first scene
 *   with 200 draws or more, and logs what a frame costs with each. If two starts in a
 *   row drew something but never got to 300 frames, they are off for the next one (gpu_state.txt).
 * - Hangs: 10 s (NX_HANG_S) without a frame and the log says where every thread is.
 */
#include <switch.h>
#include <malloc.h>
#include <sys/iosupport.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "nx_port.h"

volatile unsigned g_nx_frames; volatile int nx_preparing;   /* shaders before the first frame: loading as well */
extern volatile unsigned nx_gpu_want; extern int nx_rt_comp; extern unsigned long long nx_fence_ns; extern unsigned g_gl_draws, g_gl_frames;

/* ---- log ---- */
#define RING (512u << 10)
static char s_ring[RING]; static size_t s_in, s_out; static unsigned s_lost;
static pthread_mutex_t s_ring_mu = PTHREAD_MUTEX_INITIALIZER, s_file_mu = PTHREAD_MUTEX_INITIALIZER;
static int s_fd = -1;
volatile int nx_log_safe;   /* on the card for good every second: a freeze of the whole console took the last lines with it */
static void put(const char* p, size_t n)
{
    pthread_mutex_lock(&s_ring_mu);
    if (n > RING - (s_in - s_out)) s_lost++;
    else for (size_t i = 0; i < n;) {
        const size_t at = s_in % RING, k = n - i < RING - at ? n - i : RING - at;
        memcpy(s_ring + at, p + i, k); s_in += k; i += k;
    }
    pthread_mutex_unlock(&s_ring_mu);
}
static void say(const char* l) { put(l, strlen(l)); }
void nx_log_say(const char* l) { say(l); }   /* no stdio: for the crash report */
void nx_log_card(void) { nx_log_sync(); if (s_fd >= 0) fsync(s_fd); }
static int dev_open(struct _reent* r, void* f, const char* path, int flags, int mode) { (void)r; (void)f; (void)path; (void)flags; (void)mode; return 0; }
static int dev_close(struct _reent* r, void* f) { (void)r; (void)f; return 0; }
static ssize_t dev_write(struct _reent* r, void* f, const char* p, size_t n) { (void)r; (void)f; put(p, n); return (ssize_t)n; }
static const devoptab_t s_dev = { .name = "nxlog", .open_r = dev_open, .close_r = dev_close, .write_r = dev_write };
void nx_log_sync(void)
{
    static char out[32768];
    pthread_mutex_lock(&s_file_mu);
    for (;;) {
        pthread_mutex_lock(&s_ring_mu);
        size_t at = s_out % RING, n = s_in - s_out;
        if (n > RING - at) n = RING - at;
        if (n > sizeof out) n = sizeof out;
        memcpy(out, s_ring + at, n); s_out += n;
        pthread_mutex_unlock(&s_ring_mu);
        if (!n) break;
        if (s_fd >= 0) write(s_fd, out, n);
    }
    pthread_mutex_unlock(&s_file_mu);
}

/* ---- clocks ---- */
static ClkrstSession s_cpu, s_gpu, s_mem; static int s_clk; static u32 s_cpu_was, s_cpu_want;
static u32 s_gpu_was, s_gpu_want, s_mem_was; static int s_mem_1600; static int s_gpu_auto, s_cpu_auto;
/* Loading: much read from the card, and for a moment after (it is being unpacked). */
static volatile u64 s_io;
Result __real_fsFileRead(FsFile* f, s64 off, void* buf, u64 n, u32 opt, u64* got);
/* While the system fills a buffer from the card (or writes one to it), the buffer's whole pages are lent to it:
 * any other thread that touches them faults. The guest's threads and the renderer, which looks at textures in
 * guest memory while a level or a movie streams in, know nothing of that (update 42: closed as the opening movie
 * began). So nothing in the guest's window is ever lent; it goes through blocks of our own. The emulator lends nothing
 * and cannot show the fault. */
#define IO_BLOCK (1u << 20)
#define IO_N 4
static u8* s_iob[IO_N]; static int s_iob_used[IO_N];
static volatile u32 s_io_through;
static int io_take(void)
{
    for (;;) {
        for (int i = 0; i < IO_N; i++) if (!__atomic_exchange_n(&s_iob_used[i], 1, __ATOMIC_ACQUIRE)) {
            if (s_iob[i] || (s_iob[i] = (u8*)memalign(0x1000, IO_BLOCK))) return i;
            __atomic_store_n(&s_iob_used[i], 0, __ATOMIC_RELEASE); return -1;
        }
        svcSleepThread(200000);
    }
}
static void io_give(int i) { __atomic_store_n(&s_iob_used[i], 0, __ATOMIC_RELEASE); }
/* Only what is there to be read or written: anything else keeps the system's own error. */
static int io_guest(const void* p, u64 n, u32 perm)
{
    if (!n || !nx_vm_owns((uintptr_t)p)) return 0;
    for (u64 at = (u64)p; at < (u64)p + n;) {
        MemoryInfo mi; u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at)) || (mi.perm & perm) != perm) return 0;
        at = mi.addr + mi.size;
    }
    return 1;
}
Result __wrap_fsFileRead(FsFile* f, s64 off, void* buf, u64 n, u32 opt, u64* got)
{
    int b = -1; Result r = 0; u64 have = 0;
    if (io_guest(buf, n, Perm_Rw) && (b = io_take()) >= 0) {
        while (have < n) {
            const u64 want = n - have < IO_BLOCK ? n - have : IO_BLOCK; u64 g = 0;
            r = __real_fsFileRead(f, off + (s64)have, s_iob[b], want, opt, &g);
            if (R_FAILED(r)) break;
            memcpy((u8*)buf + have, s_iob[b], g); have += g;
            if (g < want) break;
        }
        io_give(b); s_io_through++;
        if (R_FAILED(r) && have) r = 0;   /* a part came: the caller asks for the rest and gets the error then */
        if (got) *got = have;
    } else { u64 g = 0; r = __real_fsFileRead(f, off, buf, n, opt, &g); if (got) *got = g; have = g; }
    if (R_SUCCEEDED(r)) __atomic_fetch_add(&s_io, have, __ATOMIC_RELAXED);
    return r;
}
Result __real_fsFileWrite(FsFile* f, s64 off, const void* buf, u64 n, u32 opt);
Result __wrap_fsFileWrite(FsFile* f, s64 off, const void* buf, u64 n, u32 opt)
{
    int b;
    if (!io_guest(buf, n, Perm_R) || (b = io_take()) < 0) return __real_fsFileWrite(f, off, buf, n, opt);
    Result r = 0;
    for (u64 at = 0; at < n && R_SUCCEEDED(r);) {
        const u64 k = n - at < IO_BLOCK ? n - at : IO_BLOCK;
        memcpy(s_iob[b], (const u8*)buf + at, k); r = __real_fsFileWrite(f, off + (s64)at, s_iob[b], k, opt); at += k;
    }
    io_give(b); return r;
}
volatile int nx_loading;   /* nx_test.c leaves these seconds out */
static int loading(void)   /* asked every 100 ms */
{
    static u64 was; static int hold = 50;   /* the start is loading too */
    const u64 now = s_io, d = now - was; was = now;
    /* After a level's worth of reading, its first full frames are still to be prepared: 10 to 12 fps for a second at the
     * regular clock, 27 at the loading one. So on until it has run well for a second, for 4 s at most. */
    static u64 sum; static int tail, good; static unsigned f0, d0;
    const unsigned fr = g_gl_frames - f0, dr = g_gl_draws - d0; f0 += fr; d0 += dr;
    if (d > (512u << 10)) { if (hold < 15) hold = 15; sum += d; if (sum > (24u << 20)) tail = 40; good = 0; }
    else if (hold) hold--;
    else if (tail) { tail--; if (fr >= 2 && dr / fr >= 100) good++; else good = 0; if (good >= 10) tail = 0; }
    if (!hold) sum = 0;
    nx_loading = hold > 0 || tail > 0;
    return nx_loading;
}
static void clocks_open(void)
{
    char l[160]; const char* e = getenv("NX_CPU_MHZ");
    s_cpu_auto = !(e && *e); s_cpu_want = (s_cpu_auto ? 1785u : (u32)atoi(e)) * 1000000u;
    e = getenv("NX_GPU_MHZ"); s_gpu_auto = !(e && *e); s_gpu_want = s_gpu_auto ? 1 : (u32)(atof(e) * 1e6);
    e = getenv("NX_MEM_MHZ"); s_mem_1600 = e && atoi(e) == 1600;
    Result rc = clkrstInitialize();
    if (R_SUCCEEDED(rc)) rc = clkrstOpenSession(&s_cpu, PcvModuleId_CpuBus, 3);
    if (R_FAILED(rc)) { snprintf(l, sizeof l, "[nx] no access to the clocks: 0x%X\n", rc); say(l); return; }
    s_clk = 1 | (R_SUCCEEDED(clkrstOpenSession(&s_gpu, PcvModuleId_GPU, 3)) ? 2 : 0) | (R_SUCCEEDED(clkrstOpenSession(&s_mem, PcvModuleId_EMC, 3)) ? 4 : 0);
}
static void clocks_tick(void)
{
    static u32 last[3]; u32 now[3] = { 0 }; char l[160]; Result rc = 0;
    if (!s_clk) return;
    if (R_FAILED(rc = clkrstGetClockRate(&s_cpu, &now[0]))) { snprintf(l, sizeof l, "[nx] the CPU clock cannot be read: 0x%X\n", rc); say(l); s_clk = 0; return; }
    if (s_cpu_want && now[0] && now[0] != s_cpu_want && !(s_cpu_auto && now[0] > 1785000000u)) {   /* a faster one set by the owner stays */
        if (!s_cpu_was) s_cpu_was = now[0];
        rc = clkrstSetClockRate(&s_cpu, s_cpu_want); clkrstGetClockRate(&s_cpu, &now[0]);
    }
    if (s_clk & 2) {
        clkrstGetClockRate(&s_gpu, &now[1]);
        if (s_gpu_auto) s_gpu_want = appletGetOperationMode() == AppletOperationMode_Console ? 768000000u : 460800000u;
        if (s_gpu_want && now[1] && now[1] < s_gpu_want) {
            if (!s_gpu_was) s_gpu_was = now[1];
            const Result g = clkrstSetClockRate(&s_gpu, s_gpu_want); if (R_FAILED(g)) { rc = g; s_gpu_want = s_gpu_auto = 0; }
            clkrstGetClockRate(&s_gpu, &now[1]);
        }
    }
    if (s_clk & 4) {
        clkrstGetClockRate(&s_mem, &now[2]);
        if (s_mem_1600 && now[2] && now[2] < 1600000000u) {
            if (!s_mem_was) s_mem_was = now[2];
            const Result g = clkrstSetClockRate(&s_mem, 1600000000u); if (R_FAILED(g)) { rc = g; s_mem_1600 = 0; }
            clkrstGetClockRate(&s_mem, &now[2]);
        }
    }
    if (memcmp(now, last, sizeof now) || R_FAILED(rc)) {
        snprintf(l, sizeof l, "[nx] clocks: CPU %u MHz (was %u), GPU %u, memory %u, 0x%X\n", now[0] / 1000000, s_cpu_was / 1000000, now[1] / 1000000, now[2] / 1000000, rc);
        say(l); memcpy(last, now, sizeof now);
    }
}

/* ---- the graphics chip's features ---- */
void nx_gpu_load_tick(void (*say)(const char*));
static int s_ab; static int s_try, s_armed; static unsigned s_gpu_w;
/* A hang of the graphics chip takes the whole program down, so a start leaves a mark that 300 good
 * frames remove; two marks in a row turn the features off for one start. The mark is made with the
 * first frame: a start closed before that (on a black screen, say) says nothing about the chip. */
#define GPU_FILE "gpu_state.txt"
static void gpu_mark(int n) { FILE* f = fopen(GPU_FILE, "w"); if (f) { fprintf(f, "%d\n", n); fclose(f); } }
extern int nx_tex_pool;   /* nvc0_transfer.c */
static void gpu_setup(void)   /* before the GL context */
{
    { const char* p = getenv("TEX_POOL"); if (p && *p == '0') nx_tex_pool = 0; }
    const char* e = getenv("NX_GPU"); unsigned w = e && *e ? (unsigned)atoi(e) & 7 : 5u; char l[160];
    e = getenv("NX_RT_COMP"); nx_rt_comp = e && *e == '1';
    e = getenv("NX_GPU_AB"); s_ab = e ? atoi(e) * 10 : 0;
    remove("gpu_try.txt"); FILE* f = fopen(GPU_FILE, "r"); if (f) { if (fscanf(f, "%d", &s_try) != 1) s_try = 0; fclose(f); }
    s_gpu_w = w;
    if (s_try >= 2) { w = 0; nx_rt_comp = 0; s_ab = 0; say("[nx] graphics features off: two starts in a row hung; the next one tries them again\n"); }
    s_armed = 1;
    nx_gpu_want = w;
    { extern int nx_scan_on; e = getenv("NX_SCAN"); nx_scan_on = e ? atoi(e) : 0; }
    snprintf(l, sizeof l, "[nx] graphics features: culling %d, tiles %d, no flush per draw %d, compressed targets %d, compare %d s\n", (int)(w & 1), (int)(w >> 1 & 1), (int)(w >> 2 & 1), nx_rt_comp, s_ab / 10); say(l);
}
static void gpu_tick(void)   /* every 100 ms */
{
    static const unsigned mode[] = { 5, 1, 4, 0 }; static const char* const nm[] = { "culling+flow", "culling", "flow", "plain" };
    static struct { double ms; unsigned fr, dr; } sum[4]; static unsigned t, m = 3, f0, d0, lf, ld, rounds; static u64 t0, n0; static double wait[4];
    if (s_armed == 1 && g_gl_frames && s_try < 2) { gpu_mark(s_try + 1); s_armed = 2; }
    if (s_armed && g_gl_frames > 300) { if (s_try >= 2) gpu_mark(1); else remove(GPU_FILE); s_armed = 0; }
    if (!s_ab || g_gl_frames < 300) return;
    /* only in a real scene: a menu or a loading screen starts the current one again */
    const unsigned lfr = g_gl_frames - lf, ldr = g_gl_draws - ld; static unsigned light;
    if (lfr) { light = ldr / lfr < 200 ? light + 1 : 0; lf = g_gl_frames; ld = g_gl_draws; }
    if (light > 3) { if (t % (unsigned)s_ab) { t -= t % (unsigned)s_ab; m = (m + 3) % 4; } t0 = 0; return; }
    const unsigned at = t++ % (unsigned)s_ab;
    if (at == 0) { m = (m + 1) % 4; nx_gpu_want = mode[m]; }
    if (at == 5) { t0 = armGetSystemTick(); f0 = g_gl_frames; d0 = g_gl_draws; n0 = nx_fence_ns; }
    if (at == (unsigned)s_ab - 1 && t0) {
        const double ms = (double)armTicksToNs(armGetSystemTick() - t0) / 1e6; const unsigned fr = g_gl_frames - f0, dr = g_gl_draws - d0; char l[200];
        if (!fr) return;
        snprintf(l, sizeof l, "[nxgpu] %-13s %5.1f ms a frame, %4u draws, %5.1f ms waited for the GPU\n", nm[m], ms / fr, dr / fr, (double)(nx_fence_ns - n0) / 1e6 / fr); say(l);
        if (dr / fr >= 200) { sum[m].ms += ms; sum[m].fr += fr; sum[m].dr += dr; wait[m] += (double)(nx_fence_ns - n0) / 1e6; }
        if (m == 3) for (unsigned i = 0; i < 4; i++) if (sum[i].fr) {
            snprintf(l, sizeof l, "[nxgpu] so far %-13s %5.1f ms a frame, %4u draws, %5.1f ms waited, %u frames\n", nm[i], sum[i].ms / sum[i].fr, sum[i].dr / sum[i].fr, wait[i] / sum[i].fr, sum[i].fr); say(l); }
        if (m == 3 && ++rounds == 2) { s_ab = 0; nx_gpu_want = s_gpu_w; say("[nxgpu] comparison done\n"); }
    }
}

/* ---- the thread ---- */
static volatile int s_stop; static Thread s_thread; static int s_up;
extern void __real_svcSleepThread(s64 ns);
static void house(void* arg)
{
    (void)arg; clocks_open();
    unsigned seen = 0, dumps = 0; int still = 0, told = 0;
    const int load = getenv("NX_GPU_LOAD") != NULL;   /* asks a system service ten times a second: only for measuring */
    const char* e = getenv("NX_HANG_S"); const int first = (e && atoi(e) > 0 ? atoi(e) : 10) * 10;
    for (unsigned t = 0; !s_stop; t++) {
        nx_log_sync(); if (nx_log_safe && t % 10 == 5 && s_fd >= 0) fsync(s_fd);
        { const int ld = loading() || nx_preparing; static int was = -1;
          if (s_cpu_auto) s_cpu_want = ld ? 1785000000u : 1020000000u;
          if (t % 10 == 0 || ld != was) { clocks_tick(); was = ld; } }
        gpu_tick(); if (g_gl_frames && load) nx_gpu_load_tick(say);
        if (g_nx_frames != seen || !seen) { if (told) say("[hang] frames again\n"); seen = g_nx_frames; still = told = 0; }
        else if (++still == first || still == first * 5 / 2) {
            char l[80]; snprintf(l, sizeof l, "[hang] no frame for %d s (graphics features %u)\n", still / 10, nx_gpu_want & 7); say(l); told = 1;
            if (dumps++ < 6) { nx_threads_where(say); nx_log_sync(); if (s_fd >= 0) fsync(s_fd); }
        }
        __real_svcSleepThread(100000000);
    }
}
int nx_house_start(const char* log)
{
    char old[80]; snprintf(old, sizeof old, "%s.old", log);   /* the run before stays readable */
    remove(old); rename(log, old);
    s_fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (AddDevice(&s_dev) < 0) return 0;
    return 1;
}
void nx_house_run(void)   /* once env.txt has been read */
{
    gpu_setup();
    if (!s_up && R_SUCCEEDED(threadCreate(&s_thread, house, NULL, NULL, 0x8000, 0x1C, 2))) { s_up = 1; threadStart(&s_thread); }
}
void nx_house_stop(void)
{
    if (s_up == 1) {
        s_up = 2; s_stop = 1; threadWaitForExit(&s_thread); threadClose(&s_thread);
        if (s_armed == 2) remove(GPU_FILE);   /* closed early, not hung */
        if (s_clk && s_cpu_was) clkrstSetClockRate(&s_cpu, s_cpu_was);
        if (s_clk & 2 && s_gpu_was) clkrstSetClockRate(&s_gpu, s_gpu_was);
        if (s_clk & 4 && s_mem_was) clkrstSetClockRate(&s_mem, s_mem_was);
        if (s_clk) { clkrstCloseSession(&s_cpu); if (s_clk & 2) clkrstCloseSession(&s_gpu); if (s_clk & 4) clkrstCloseSession(&s_mem); clkrstExit(); }
    }
    fflush(NULL); nx_log_sync(); if (s_fd >= 0) fsync(s_fd);
}
