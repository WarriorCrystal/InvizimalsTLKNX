/* nx_posix.c -- the POSIX calls newlib/libnx lack and the runtime uses, thread
 * placement, and the crash report. */
#include <switch.h>
#include <sys/mman.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "nx_port.h"

/* Where the program's text starts: subtract it to get an address in the ELF. */
static u64 text_base(void) { MemoryInfo mi; u32 pi; return R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)text_base)) ? mi.addr : 0; }

/* ---- memory: the guest window goes to nx_vm.c, the rest is heap ---- */
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off)
{
    (void)prot; (void)fd; (void)off;
    if (addr && nx_vm_owns((uintptr_t)addr)) return nx_vm_commit((uintptr_t)addr, len) ? addr : MAP_FAILED;
    if ((flags & MAP_FIXED) || !(flags & MAP_ANONYMOUS)) { errno = ENOMEM; return MAP_FAILED; }
    void* p = memalign(0x1000, (len + 0xFFF) & ~(size_t)0xFFF);
    if (!p) { fprintf(stderr, "[nx] mmap of %zu KB failed\n", len >> 10); errno = ENOMEM; return MAP_FAILED; }
    memset(p, 0, len);
    return p;
}
int munmap(void* a, size_t len) { (void)len; if (!nx_vm_owns((uintptr_t)a)) free(a); return 0; }
int mprotect(void* a, size_t len, int prot)
{
    /* No access (stack guards) is not enforced; a block is far larger. */
    if (nx_vm_owns((uintptr_t)a) && prot != PROT_NONE && !nx_vm_commit((uintptr_t)a, len)) { errno = ENOMEM; return -1; }
    return 0;
}
int madvise(void* a, size_t len, int adv) { (void)a; (void)len; (void)adv; return 0; }

int nx_mem_region(uintptr_t a, uintptr_t* base, size_t* size, int* prot, uintptr_t* next)
{
    MemoryInfo mi; u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, a))) return 0;
    if (mi.type == MemType_Unmapped || mi.type == MemType_Reserved) { *next = mi.addr + mi.size; return 0; }
    *base = mi.addr; *size = mi.size;
    *prot = (mi.perm & Perm_R ? PROT_READ : 0) | (mi.perm & Perm_W ? PROT_WRITE : 0) | (mi.perm & Perm_X ? PROT_EXEC : 0);
    return 1;
}

long syscall(long n, ...)
{
    if (n == 178) { u64 id = 0; svcGetThreadId(&id, CUR_THREAD_HANDLE); return (long)id; }
    errno = ENOSYS; return -1;
}
time_t timegm(struct tm* t)
{
    static const int dm[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    long y = t->tm_year + 1900L + t->tm_mon / 12; int m = t->tm_mon % 12;
    if (m < 0) { m += 12; y--; }
    const long yy = m < 2 ? y - 1 : y;
    long d = 365 * (y - 1970) + (yy / 4 - 1969 / 4) - (yy / 100 - 1969 / 100) + (yy / 400 - 1969 / 400) + dm[m] + t->tm_mday - 1;
    return (time_t)d * 86400 + t->tm_hour * 3600L + t->tm_min * 60L + t->tm_sec;
}
int pthread_mutex_timedlock(pthread_mutex_t* m, const struct timespec* abs)
{
    for (;;) {
        int r = pthread_mutex_trylock(m);
        if (r != EBUSY) return r;
        struct timespec n; clock_gettime(CLOCK_REALTIME, &n);
        if (n.tv_sec > abs->tv_sec || (n.tv_sec == abs->tv_sec && n.tv_nsec >= abs->tv_nsec)) return ETIMEDOUT;
        svcSleepThread(200000);
    }
}

/* ---- threads ----
 * libnx starts every pthread on the creator's core and at its priority, and
 * Horizon only shares a core between equals at priority 0x3B. So: any of cores
 * 0-2, priority 0x3B; whoever must be prompt raises itself. Stacks come out of
 * the heap whole, so the desktop's 256 MB ones are cut down. */
typedef struct { void* (*fn)(void*); void* arg; } Start;
static size_t s_stack_max = 2u << 20;
/* NX_THREADS=<s>: every <s> seconds, the CPU share of each thread. */
typedef struct { Handle h; void* fn; int live; u64 last, ticks; u32 sleeps, waits, ls, lw; } Seen;
static int s_count; static Seen s_seen[128]; static int s_nseen;
static int s_thread_all;   /* NX_THREADS_ALL=1: also the idle ones, and those that never block (their share reads 0) */
static void thread_report(void* arg)
{
    const int every = (int)(intptr_t)arg;
    const u64 base = text_base();
    for (;;) {
        u64 t0 = armGetSystemTick();
        svcSleepThread(every * 1000000000ll);
        const double span = (double)(armGetSystemTick() - t0);
        const int n = s_nseen < 128 ? s_nseen : 128;
        for (int i = 0; i < n; i++) {
            Seen* q = &s_seen[i];
            if (!__atomic_load_n(&q->live, __ATOMIC_ACQUIRE)) continue;
            const u64 v = q->ticks; const u32 sl = q->sleeps, wa = q->waits;
            const double pc = 100.0 * (double)(v - q->last) / span; q->last = v;
            if (s_thread_all || pc >= 1.0 || sl - q->ls + wa - q->lw > 100u * (u32)every)
                fprintf(stderr, "[threads] %3d +0x%llX %.0f%% sleeps %u/s waits %u/s\n", i, (unsigned long long)((u64)q->fn - base), pc, (sl - q->ls) / every, (wa - q->lw) / every);
            q->ls = sl; q->lw = wa;
        }
        { u64 us = 0, all = 0; svcGetInfo(&us, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&all, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); const struct mallinfo mi = mallinfo(); fprintf(stderr, "[threads] -- heap %llu MB in use; process %llu of %llu MB\n", (unsigned long long)mi.uordblks >> 20, (unsigned long long)(us >> 20), (unsigned long long)(all >> 20)); }
    }
}
/* NX_PROF=<thread>:<from s>:<secs>: sample one thread of the NX_THREADS list
 * about 2000 times a second; prints the most common places, as program offsets
 * for addr2line ("pc" where it is, "lr" who called, "up0".. the frames above).
 * To see only the slow passes of some code, put nx_prof_section(1) before it and
 * nx_prof_section(0) after it and set NX_PROF_SLOW=<ms>: samples of shorter passes,
 * and all taken outside, are dropped. */
#define PROF_UP 9
static volatile int s_prof_n, s_prof_in, s_prof_mark; static int s_prof_slow; static u64 s_prof_t0;
void nx_prof_section(int begin)
{
    if (!s_prof_slow) return;
    if (begin) { s_prof_mark = s_prof_n; s_prof_t0 = armGetSystemTick(); s_prof_in = 1; return; }
    s_prof_in = 0;
    if ((armGetSystemTick() - s_prof_t0) * 1000 / armGetSystemTickFreq() < (u64)s_prof_slow) s_prof_n = s_prof_mark;
}
static void prof_report(const char* what, u32* v, int n)
{
    typedef struct { u32 at; int n; } Hit; static Hit h[4096]; int nh = 0;
    for (int i = 0; i < n; i++) {
        int k = 0; while (k < nh && h[k].at != v[i]) k++;
        if (k == nh) { if (nh == 4096) continue; h[nh].at = v[i]; h[nh++].n = 0; }
        h[k].n++;
    }
    for (int r = 0; r < (*what == 'p' ? 1500 : 60) && r < nh; r++) {
        int m = r; for (int k = r; k < nh; k++) if (h[k].n > h[m].n) m = k;
        const Hit t = h[r]; h[r] = h[m]; h[m] = t;
        fprintf(stderr, "[prof] %s +0x%X %d\n", what, h[r].at, h[r].n);
    }
}
static void thread_prof(void* arg)
{
    int id = 0, from = 60, secs = 10; (void)arg;
    sscanf(getenv("NX_PROF"), "%d:%d:%d", &id, &from, &secs);
    svcSleepThread(from * 1000000000ll);
    if (getenv("NX_PROF_SLOW")) s_prof_slow = atoi(getenv("NX_PROF_SLOW"));
    static u32 pc[32768], lr[32768], up[PROF_UP][32768]; int bad = 0; const u64 base = text_base();
    const u64 end = armGetSystemTick() + (u64)secs * armGetSystemTickFreq();
    while (armGetSystemTick() < end && s_prof_n < 32768 && id < s_nseen && id < 128) {
        ThreadContext c; const Handle h = s_seen[id].h;
        svcSleepThread(500000);
        if (s_prof_slow && !s_prof_in) continue;
        const int n = s_prof_n;
        if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) { bad++; continue; }
        const Result rc = svcGetThreadContext3(&c, h);
        u64 fp = R_SUCCEEDED(rc) ? c.fp : 0;   /* callers further up, while its stack stands still */
        for (int k = 0; k < PROF_UP; k++) {
            const int ok = fp && !(fp & 7) && fp >= c.sp && fp < c.sp + (1u << 20);
            up[k][n] = ok ? (u32)(((u64*)fp)[1] - base) : 0; fp = ok ? ((u64*)fp)[0] : 0;
        }
        svcSetThreadActivity(h, ThreadActivity_Runnable);
        if (R_FAILED(rc)) { bad++; continue; }
        pc[n] = (u32)(c.pc.x - base); lr[n] = (u32)(c.lr - base); s_prof_n = n + 1;
    }
    const int n = s_prof_n;
    fprintf(stderr, "[prof] thread %d: %d samples, %d failed\n", id, n, bad);
    prof_report("pc", pc, n); prof_report("lr", lr, n);
    for (int k = 0; k < PROF_UP; k++) { char w[8]; snprintf(w, sizeof w, "up%d", k); prof_report(w, up[k], n); }
}
/* NX_CAPTURE=<n>: what the busiest threads do in real play, for scripts/nx_capture.py. Once a
 * second of 200 draws a frame or more has lasted 8 s, the six busiest threads are sampled for 10 s,
 * once a millisecond in turn: running time, place and callers. n times, 40 s apart, each into
 * prof_<game>_<k>.bin. A stopped thread is stopped for some 20 us.
 * Only for measuring: the one freeze of the whole console (update 19, first fight) came in the second this
 * began. Not proven to be it, but it is not for playing with. */
#ifndef NX_GAME
#define NX_GAME "story"
#endif
#define CAP_T 6
#define CAP_N 12000
typedef struct { u32 id, ticks, now, pc, lr, up[10]; } CapS;   /* ticks: the thread's own running time */
extern unsigned g_gl_draws, g_gl_frames;
static u64 ticks_of(int i) { u64 v = 0; if (R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, s_seen[i].h, UINT64_MAX)) || !v) v = s_seen[i].ticks; return v; }
static void thread_capture(void* arg)
{
    const int want = (int)(intptr_t)arg; const u64 base = text_base(); int heavy = 0;
    CapS* v = (CapS*)malloc(sizeof(CapS) * CAP_N); if (!v) return;
    for (int k = 0; k < want; ) {
        const unsigned f0 = g_gl_frames, d0 = g_gl_draws; svcSleepThread(1000000000ll);
        const unsigned f = g_gl_frames - f0; heavy = f && (g_gl_draws - d0) / f >= 200 ? heavy + 1 : 0;
        if (heavy < 8) continue;
        heavy = 0;
        static u64 was[128]; int id[CAP_T], nid = 0; const int n = s_nseen < 128 ? s_nseen : 128;
        for (int i = 0; i < n; i++) was[i] = __atomic_load_n(&s_seen[i].live, __ATOMIC_ACQUIRE) ? ticks_of(i) : 0;
        svcSleepThread(1000000000ll);
        for (int i = 0; i < n; i++) was[i] = was[i] && s_seen[i].live ? ticks_of(i) - was[i] : 0;
        for (; nid < CAP_T; nid++) { int m = -1; for (int i = 0; i < n; i++) if (was[i] && (m < 0 || was[i] > was[m])) m = i; if (m < 0) break; id[nid] = m; was[m] = 0; }
        const unsigned cf = g_gl_frames; const u64 t0 = armGetSystemTick(), end = t0 + 10 * armGetSystemTickFreq(); int c = 0, bad = 0;
        while (nid && c < CAP_N && armGetSystemTick() < end) {
            svcSleepThread(1000000);
            const int i = id[c % nid]; const Handle h = s_seen[i].h; ThreadContext x; CapS* q = &v[c];
            memset(q, 0, sizeof *q); q->id = (u32)i; c++;
            if (!s_seen[i].live || R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) { bad++; continue; }
            q->ticks = (u32)ticks_of(i); q->now = (u32)armGetSystemTick();
            if (R_SUCCEEDED(svcGetThreadContext3(&x, h))) {
                q->pc = (u32)(x.pc.x - base); q->lr = (u32)(x.lr - base); u64 fp = x.fp;
                for (int u = 0; u < 10 && fp && !(fp & 7) && fp >= x.sp && fp < x.sp + (1u << 20); u++) { q->up[u] = (u32)(((u64*)fp)[1] - base); fp = ((u64*)fp)[0]; }
            } else bad++;
            svcSetThreadActivity(h, ThreadActivity_Runnable);
        }
        const double secs = (double)(armGetSystemTick() - t0) / (double)armGetSystemTickFreq(); const unsigned fr = g_gl_frames - cf;
        char nm[64]; snprintf(nm, sizeof nm, "prof_%s_%d.bin", NX_GAME, k++);
        FILE* o = fopen(nm, "wb"); if (o) { fwrite(v, sizeof *v, (size_t)c, o); fclose(o); }
        fprintf(stderr, "[capture] %s: %d samples (%d failed), %.1f s, %u frames, threads", nm, c, bad, secs, fr);
        for (int i = 0; i < nid; i++) fprintf(stderr, " %d=+0x%llX", id[i], (unsigned long long)((u64)s_seen[id[i]].fn - base));
        fprintf(stderr, "\n");
        svcSleepThread(40000000000ll);
    }
    free(v);
}
static void thread_seen(void* fn, Seen** out)
{
    const int i = __atomic_fetch_add(&s_nseen, 1, __ATOMIC_ACQ_REL);
    if (i == 0 && getenv("NX_THREADS")) { s_thread_all = getenv("NX_THREADS_ALL") != NULL;
        s_count = 1;
        static Thread t;
        if (R_SUCCEEDED(threadCreate(&t, thread_report, (void*)(intptr_t)atoi(getenv("NX_THREADS")), NULL, 0x4000, 0x20, 2))) threadStart(&t);
    }
    if (i == 0 && getenv("NX_PROF")) {
        static Thread t;
        if (R_SUCCEEDED(threadCreate(&t, thread_prof, NULL, NULL, 0x4000, 0x1F, 2))) threadStart(&t);
    }
    if (i == 0 && getenv("NX_CAPTURE")) {
        static Thread t; s_count = 1;
        if (R_SUCCEEDED(threadCreate(&t, thread_capture, (void*)(intptr_t)atoi(getenv("NX_CAPTURE")), NULL, 0x8000, 0x1F, 2))) threadStart(&t);
    }
    *out = NULL;
    if (i >= 128) return;
    s_seen[i].h = threadGetCurHandle(); s_seen[i].fn = fn; *out = &s_seen[i];
    __atomic_store_n(&s_seen[i].live, 1, __ATOMIC_RELEASE);
}
/* The compat layer starts everything through one trampoline: name the real one. */
static __thread Seen* t_seen;
/* A thread can only ask for its own time on an emulator, so it notes it here,
 * whenever it is about to stop running. */
static int s_count;
static void note(int sleep)
{
    Seen* q = t_seen; if (!s_count || !q) return;
    if (sleep) q->sleeps++; else q->waits++;
    if (((q->sleeps + q->waits) & 7) == 0) { u64 v = 0; if (R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX)) || R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCountDeprecated, CUR_THREAD_HANDLE, UINT64_MAX))) q->ticks = v; }
}
void __real_svcSleepThread(s64 ns);
static __thread int t_prompt;
void __wrap_svcSleepThread(s64 ns)
{
    note(1);
    if (ns <= 0 && t_prompt) ns = 20000;   /* a yield only reaches equals: whom we wait for may be below us */
    __real_svcSleepThread(ns);
}
void nx_nap_us(unsigned us) { note(1); __real_svcSleepThread((s64)us * 1000); }
/* One turn of a spin loop. The lock's holder may have lost this very core to us, for a 10 ms
 * slice or, below a prompt thread, for good: let go of it every so often. */
void nx_spin(void)
{
    static __thread unsigned n;
    __asm__ __volatile__("yield" ::: "memory");
    if ((++n & 63) == 0) __real_svcSleepThread(20000);
}
Result __real_svcWaitProcessWideKeyAtomic(u32* a, u32* k, u32 t, s64 ns);
Result __wrap_svcWaitProcessWideKeyAtomic(u32* a, u32* k, u32 t, s64 ns) { note(0); return __real_svcWaitProcessWideKeyAtomic(a, k, t, ns); }
static int s_core3;
void nx_thread_front(void);
static void core_report(void* arg);
void nx_main_thread(void)
{
    /* The game spins on yields here: above the others it would own its core. */
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, 7);
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
    Seen* me; thread_seen((void*)nx_boot, &me); t_seen = me; 
    u64 cm = 0, id = 0; svcGetInfo(&cm, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0); svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    s_core3 = (cm & 8) && !(getenv("NX_CORE3") && *getenv("NX_CORE3") == '0');
    printf("[nx] title %016llX, core mask 0x%llX, core 3 %s\n", (unsigned long long)id, (unsigned long long)cm, s_core3 ? "used" : "not used");
    nx_thread_front();
    if (getenv("NX_CORES")) { static Thread t; if (R_SUCCEEDED(threadCreate(&t, core_report, NULL, NULL, 0x4000, 0x20, 0))) threadStart(&t); }
}
/* For threads with a deadline that mostly sleep (sound): ahead of the 0x3B crowd, which
 * they would otherwise queue behind for a 10 ms slice each. */
void nx_thread_prompt(void)
{
    static __thread int done;
    if (!done) { done = 1; t_prompt = !(getenv("NX_PROMPT") && *getenv("NX_PROMPT") == '0');
        svcSetThreadPriority(CUR_THREAD_HANDLE, t_prompt ? 0x30 : 0x3B); }
}
/* The system keeps core 3 for itself but leaves most of it idle. The installed title may use it
 * (launcher/npdm.json); a homebrew start through another title usually may not. Only helper
 * threads go there, at 0x3B (the mixer at 0x30): what the system has to do comes first. */
int nx_core3(void) { return s_core3; }
void nx_thread_helper(int prefer3)
{
    if (s_core3) { svcSetThreadCoreMask(CUR_THREAD_HANDLE, prefer3 ? 3 : -1, 15); svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B); }
    /* The sound mixer has a deadline every 5 ms: among equals it lost its core for 10 ms at a time. */
    if (prefer3) nx_thread_prompt();
}
static void core_report(void* arg)
{
    const double f = (double)armGetSystemTickFreq(); u64 was[4] = {0}, t0 = 0; (void)arg;
    for (;;) {
        u64 v[4] = {0}, t = armGetSystemTick();
        for (int c = 0; c < (s_core3 ? 4 : 3); c++) { svcSetThreadCoreMask(CUR_THREAD_HANDLE, c, 1u << c); svcGetInfo(&v[c], InfoType_IdleTickCount, INVALID_HANDLE, (u64)-1); }
        if (t0) { const double d = (double)(t - t0) / 100.0; printf("[nx] cores idle:");
            for (int c = 0; c < (s_core3 ? 4 : 3); c++) printf(" %d=%.0f%%", c, (double)(v[c] - was[c]) / d);
            printf(" of %.0f s\n", (double)(t - t0) / f); }
        memcpy(was, v, sizeof v); t0 = t; svcSleepThread(10000000000ll);
    }
}
/* The threads a frame waits for: the game's own, the renderer's and the one with the GL calls. Among equals the renderer
 * stood ready without a core for 7 ms of each frame. One step ahead of the helpers (0x3B), behind the sound.
 * NX_FRONT=0: as the others. */
void nx_thread_front(void)
{
    const char* e = getenv("NX_FRONT");
    if (e && *e == '0') return;
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3A); t_prompt = 1;   /* its yields become short sleeps */
}

void nx_thread_is(void* fn) { if (t_seen) t_seen->fn = fn; }
static void* start_thread(void* p)
{
    Start s = *(Start*)p; free(p);
    Seen* me; thread_seen(s.fn, &me); t_seen = me;
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, 7);
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
    void* r = s.fn(s.arg);
    if (me) __atomic_store_n(&me->live, 0, __ATOMIC_RELEASE);
    return r;
}
int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
int __wrap_pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*fn)(void*), void* arg)
{
    pthread_attr_t b; size_t sz = 0; int det = PTHREAD_CREATE_JOINABLE;
    pthread_attr_init(&b);
    if (a) { pthread_attr_getstacksize(a, &sz); pthread_attr_getdetachstate(a, &det); }
    if (sz < 512u << 10) sz = 512u << 10;
    if (sz > s_stack_max) sz = s_stack_max;
    pthread_attr_setstacksize(&b, sz);
    Start* s = (Start*)malloc(sizeof *s); if (!s) return ENOMEM;
    s->fn = fn; s->arg = arg;
    int r = __real_pthread_create(t, &b, start_thread, s);
    pthread_attr_destroy(&b);
    if (r) { fprintf(stderr, "[nx] pthread_create failed (%d), stack %zu KB\n", r, sz >> 10); free(s); }
    else if (det == PTHREAD_CREATE_DETACHED) pthread_detach(*t);
    return r;
}

/* Where every thread stands, for nx_house.c. Each is stopped only while it is read. */
void nx_threads_where(void (*say)(const char* line))
{
    const u64 base = text_base(); char l[400];
    const int n = s_nseen < 128 ? s_nseen : 128;
    for (int i = 0; i < n; i++) {
        Seen* q = &s_seen[i]; ThreadContext c; s32 prio = -1;
        if (!__atomic_load_n(&q->live, __ATOMIC_ACQUIRE)) continue;
        svcGetThreadPriority(&prio, q->h);
        if (R_FAILED(svcSetThreadActivity(q->h, ThreadActivity_Paused))) continue;
        const Result rc = svcGetThreadContext3(&c, q->h);
        u64 up[14]; int k = 0;
        for (u64 fp = R_SUCCEEDED(rc) ? c.fp : 0; k < 14 && fp && !(fp & 7) && fp >= c.sp && fp < c.sp + (1u << 20); fp = ((u64*)fp)[0]) up[k++] = ((u64*)fp)[1] - base;
        svcSetThreadActivity(q->h, ThreadActivity_Runnable);
        int o = snprintf(l, sizeof l, "[hang] %3d fn +0x%llX prio %d pc +0x%llX lr +0x%llX up", i, (unsigned long long)((u64)q->fn - base), (int)prio,
                         (unsigned long long)(R_SUCCEEDED(rc) ? c.pc.x - base : 0), (unsigned long long)(R_SUCCEEDED(rc) ? c.lr - base : 0));
        for (int j = 0; j < k && o < (int)sizeof l - 20; j++) o += snprintf(l + o, sizeof l - o, " +0x%llX", (unsigned long long)up[j]);
        snprintf(l + o, sizeof l - o, "\n"); say(l);
    }
}

/* ---- crash report ---- */
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof __nx_exception_stack;
extern u64 nx_moved_by;   /* nx_remap.c */
static int s_dying;
static void dl(const char* f, ...) { char l[256]; va_list a; va_start(a, f); vsnprintf(l, sizeof l, f, a); va_end(a); nx_log_say(l); }
static int readable(u64 at) { MemoryInfo mi; u32 pi; return R_SUCCEEDED(svcQueryMemory(&mi, &pi, at)) && (mi.perm & Perm_R); }
static void frames(u64 fp)
{
    const u64 b = text_base();
    for (int i = 0; i < 24 && fp && !(fp & 7) && readable(fp) && readable(fp + 8); i++) { dl("  #%d +0x%llX\n", i, (unsigned long long)(((u64*)fp)[1] - b)); fp = ((u64*)fp)[0]; }
}
void __libnx_exception_handler(ThreadExceptionDump* c)
{
    extern uint8_t* vm_base;
    if (nx_moved_by) ((void (*)(ThreadExceptionDump*))((u64)__libnx_exception_handler + nx_moved_by))(c);
    if (__atomic_exchange_n(&s_dying, 1, __ATOMIC_SEQ_CST)) for (;;) svcSleepThread(1000000000ll);   /* another thread is reporting */
    const u64 b = text_base(), g = (u64)vm_base; MemoryInfo mi = { 0 }; u32 pi;
    svcQueryMemory(&mi, &pi, c->far.x);
    dl("\n[crash] type 0x%X esr 0x%X pc +0x%llX lr +0x%llX far 0x%llX (guest 0x%llX) sp 0x%llX\n", c->error_desc, c->esr,
       (unsigned long long)(c->pc.x - b), (unsigned long long)(c->lr.x - b), (unsigned long long)c->far.x,
       (unsigned long long)(c->far.x - g), (unsigned long long)c->sp.x);
    dl("[crash] there: %llx+%llx type %u attr %u perm %u; instruction %08X\n", (unsigned long long)mi.addr, (unsigned long long)mi.size, mi.type, mi.attr, mi.perm,
       readable(c->pc.x) && !(c->pc.x & 3) ? *(u32*)c->pc.x : 0);
    nx_log_card();   /* that much first */
    for (int i = 0; i < 29; i++) dl("x%-2d %016llX%c", i, (unsigned long long)c->cpu_gprs[i].x, i % 4 == 3 ? '\n' : ' ');
    dl("\n"); frames(c->fp.x);
    nx_log_card();
    svcExitProcess();
}
/* newlib's abort (asserts, uncaught C++ exceptions) ends the process without a word. */
void __wrap_abort(void)
{
    if (__atomic_exchange_n(&s_dying, 1, __ATOMIC_SEQ_CST)) for (;;) svcSleepThread(1000000000ll);
    dl("\n[crash] abort, from +0x%llX\n", (unsigned long long)((u64)__builtin_return_address(0) - text_base())); nx_log_card();
    frames((u64)__builtin_frame_address(0)); nx_log_card();
    svcExitProcess();
    for (;;) {}
}
/* NX_CRASH_TEST=<s>:fault|abort: after <s> seconds, to see that the above works. A fault goes the way the
 * console sends it, through the first copy (the emulator knows no crash handlers). */
static void* crash_test(void* a)
{
    const char* e = (const char*)a; svcSleepThread(atoi(e) * 1000000000ll);
    if (strstr(e, "abort")) abort();
    extern u64 nx_remap_base; static ThreadExceptionDump c; c.error_desc = 0x104; c.pc.x = c.lr.x = (u64)crash_test; c.fp.x = (u64)__builtin_frame_address(0); c.far.x = 0x10;
    if (nx_remap_base) ((void (*)(ThreadExceptionDump*))((u64)__libnx_exception_handler - text_base() + nx_remap_base))(&c);
    return NULL;
}
void nx_crash_test(void) { const char* e = getenv("NX_CRASH_TEST"); pthread_t t; if (e) pthread_create(&t, NULL, crash_test, (void*)e); }

/* ---- the rest newlib leaves out ---- */
long sysconf(int n)
{
    if (n == _SC_PAGESIZE) return 0x1000;
    if (n == _SC_NPROCESSORS_ONLN || n == _SC_NPROCESSORS_CONF) return 3;
    errno = EINVAL; return -1;
}
int posix_memalign(void** out, size_t al, size_t n) { *out = memalign(al, n); return *out ? 0 : ENOMEM; }
int timespec_get(struct timespec* t, int base) { return clock_gettime(CLOCK_REALTIME, t) ? 0 : base; }
int pipe(int fd[2]) { (void)fd; errno = ENOSYS; return -1; }
/* The PC's guest sampler reads other threads' registers; not available here. */
void _Z17ps3_sampler_startv(void) {}   /* C++ name */

/* ---- pads ---- */
int nx_pad_present(int port) { return port < 8 && hidGetNpadStyleSet((HidNpadIdType)(HidNpadIdType_No1 + port)) != 0; }

/* newlib's clock() has nothing behind it here: time since start instead. */
clock_t clock(void)
{
    static u64 t0; const u64 t = armTicksToNs(armGetSystemTick());
    if (!t0) t0 = t;
    return (clock_t)((t - t0) / (1000000000ull / CLOCKS_PER_SEC));
}
