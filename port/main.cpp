/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows, macOS and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#ifdef __SWITCH__
extern "C" void ppu_page_guard_init(void);
#endif
#include <chrono>
#include <thread>
#include <cstdlib>
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"

#include "port_extension.h"   /* optional build extensions (PORT_EXTENSIONS) */

#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SWITCH__
#include "switch/nx_port.h"
#include <strings.h>
#define _stricmp strcasecmp
#endif
#ifndef _WIN32
#include "guest_arena.h"   /* the 4 GB aligned guest arena, see alloc_guest_vm */
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>   /* the main thread's run loop, see run_guest */
#include <pthread.h>
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */
void     ps3_host_quit(const char* why);      /* cellSysutil.c: REQUEST_EXITGAME, then exit 0 */

/* sys_ppu_thread.c: the main thread's stack, as sys_ppu_thread_get_stack_information
 * reports it. Left at 0 it names VM_STACK_BASE, the first created thread's stack. */
extern uint32_t g_ppu_main_stack_addr;
extern uint32_t g_ppu_main_stack_size;

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
extern void (*g_fs_opened)(const char* path);
void     cellGcm_fifo_kick_wait(unsigned ms); /* idle wait, woken by a kick */
unsigned cellGcm_flip_request_count(void);
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* D3D12 on Windows, Metal on Apple, and the null backend's headless software
 * path anywhere else -- the same selection runtime/host/host_posix.c and the
 * toolkit's boot harness make. All three expose the same three entry points,
 * so the frame clock below is backend-agnostic. */
#if defined(_WIN32) || defined(RSX_D3D12_ON_GL)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
#ifdef __SWITCH__
extern "C" void nx_thread_front(void);
#endif
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
extern "C" void rsx_d3d12_backend_idle(void);
extern "C" void rsx_d3d12_file_opened(const char* path);
#  define rsx_backend_idle    rsx_d3d12_backend_idle
#  define rsx_file_opened     rsx_d3d12_file_opened
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#elif defined(PS3RECOMP_RSX_VULKAN)
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif
#ifndef rsx_backend_idle
#  define rsx_backend_idle()  ((void)0)
#  define rsx_file_opened     nullptr
#endif

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define STACK_SIZE    0x00100000u      /* what the main thread is told it has */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: a host thread calls cellGcmTickVBlank/TickFlip, which invoke the
 * handlers the guest registered, and drains the GCM FIFO. Without this the
 * title initialises, registers its handlers and then waits forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

static void present_guest_frame(void)
{
    rsx_backend_present();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

static DWORD WINAPI frame_clock(LPVOID)
{
    const char* title = getenv("PS3_TITLE");
#ifndef GAME_TITLE
#define GAME_TITLE "Invizimals: The Lost Kingdom"
#endif
    if (!title || !*title) title = GAME_TITLE;
#ifdef __SWITCH__
    nx_thread_front();
#endif

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");

    unsigned  last_flip = 0;
    /* VBLANK_HZ: the synthesized vblank rate (default 62.5, a 16 ms tick, what
     * this clock always ran at). Counted in QPC microseconds so a shorter
     * period is exact: GetTickCount64 only moves in ~15.6 ms steps. */
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    auto now_us = [&qf]() -> unsigned long long {
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        return (unsigned long long)((double)t.QuadPart * 1e6 / (double)qf.QuadPart);
    };
    unsigned long long tick_us = 16000;
    { const char* e = getenv("VBLANK_HZ"); const double hz = e ? atof(e) : 0.0;
      if (hz >= 10.0 && hz <= 1000.0) { tick_us = (unsigned long long)(1e6 / hz);
          fprintf(stderr, "[rsx] vblank %.1f Hz\n", hz); } }
    unsigned long long next_tick = now_us();

    for (;;) {
        /* Wait on the FIFO kick event, not a flat Sleep(4): the runtime
         * signals it when the guest needs the walker now (a dry fence queue,
         * a ring recycle, and, opted in, an SPU write of put). Nothing kicks:
         * the same 4 ms. GCM_FIFO_KICK=0 restores the plain sleep. */
        cellGcm_fifo_kick_wait(4);
        rsx_backend_idle();
        /* RSX_CHAOS=<ms>: stall this thread now and then for up to that long, at
         * any point of a guest frame, as a shader compile or a burst of texture
         * uploads does. Shakes out frames that only go wrong after a stall. */
        { static int cm = -1; static unsigned rs = 12345;
          if (cm < 0) { const char* e = getenv("RSX_CHAOS"); cm = e ? atoi(e) : 0; }
          if (cm > 0) { rs = rs * 1103515245u + 12345u;
              if (((rs >> 16) & 15u) == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1 + (rs >> 20) % cm)); } }
        unsigned long long now = now_us();

        int fired = 0;
        while ((long long)(now - next_tick) >= 0 && fired < 240) {
            cellGcmTickVBlank();
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) cellGcm_rsx_process_fifo();
            next_tick += tick_us;        /* ~60 Hz */
            fired++;
        }
        if (fired >= 240) next_tick = now;   /* fell too far behind -- resync */
        if (auto poll = port_extension()->frame_poll) poll();

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            if (cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            cellGcm_rsx_process_fifo();

            if (rsx_backend_pump() != 0) {
                rsx_ok = 0;              /* window closed */
                /* ...so quit, as the console's Quit Game does, instead of
                 * leaving the game running with no window. */
                ps3_host_quit("window closed");
                continue;
            }
            /* Present on a guest flip. A present on a fixed clock can catch the
             * drain mid-frame and flash a partial one. Before the first flip
             * present freely, so the window is not blank during boot. */
            unsigned fc = cellGcm_flip_request_count();
            if (fc != last_flip) {
                present_guest_frame();
                last_flip = fc;
            } else if (fc == 0) {
                rsx_backend_present();
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE)) {
                /* VM_TOUCH_LOG=1: which 2 MB blocks are only ever committed by
                 * being touched. The Switch cannot commit on a fault, so
                 * port/switch/nx_vm.c maps these up front. */
                static uint8_t seen[2049]; static int on = -1;
                const uint32_t blk = (uint32_t)((fault - base) >> 21);
                if (on < 0) on = getenv("VM_TOUCH_LOG") ? 1 : 0;
                if (on && blk < 2049 && !seen[blk]) { seen[blk] = 1; fprintf(stderr, "[touch] %08X by %llX\n", blk << 21,
                    (unsigned long long)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - (uintptr_t)GetModuleHandleA(NULL))); }
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = (uint8_t*)VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE);
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#else
    /* No vectored exception handlers off Windows, so the arena is mapped up
     * front and lazily backed by the OS: only pages the title touches cost
     * anything. It spans the whole 32-bit space plus the guard, as on Windows.
     * It used to stop below 0xE0000000, but the raw SPU windows (local store
     * and problem-state registers, runtime/spu/spu_raw.c) live from there up.
     * Every load and store a title made into one was reported as an
     * out-of-bounds access and dropped, so a raw SPU was never loaded or
     * started, and sys_raw_spu_create, which clears the registers through
     * vm_base directly, wrote past the end of the mapping. With the whole
     * space backed, ppu_vm_size 0 also gives the loader's bounds check the
     * one-compare fast path Windows already has.
     *
     * mmap, not calloc: vm_commit() hands vm_base + addr to mprotect, which
     * takes page-aligned addresses only. glibc serves an allocation this big
     * from its own mmap chunk and returns a pointer 16 bytes past the page
     * start, so every commit failed with EINVAL and sys_memory_allocate
     * answered ENOMEM to every call. And 4 GB aligned, not merely page
     * aligned: the HLE recovers guest addresses by truncating host pointers
     * to 32 bits, as vm_init() guarantees for the toolkit's own arena (see
     * guest_arena.h). */
#ifdef __SWITCH__
    vm_base = (uint8_t*)nx_vm_reserve(VM_SIZE);   /* port/switch/nx_vm.c */
    ppu_page_guard_init();   /* runtime/spu/spu_coherency.c */
#else
    vm_base = guest_arena_map(VM_SIZE);
#endif
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
    if (vm_base && ((uintptr_t)vm_base & 0xFFFFFFFFu)) {
        fprintf(stderr, "guest arena at %p is not 4 GB aligned\n", (void*)vm_base);
        guest_arena_unmap(vm_base, VM_SIZE);
        vm_base = nullptr;
    }
#endif
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

/* ---------------------------------------------------------------------------
 * Running the guest
 * -----------------------------------------------------------------------*/
#if defined(__APPLE__)
/* AppKit only runs on the process's main thread. The Metal backend creates
 * its window and pumps its events with dispatch_sync onto the main queue
 * when it is called from any other thread, as it is from the frame clock.
 * With the guest on the main thread nothing ever serviced that queue: the
 * frame clock blocked in its first rsx_backend_init, no vblank or flip was
 * ever delivered and the FIFO never drained. A title that waits for a flip
 * hangs there. So the guest runs on a thread of its own, with the same
 * 256 MB host stack every guest thread gets (sys_ppu_thread.c), and the
 * main thread turns the run loop until ppu_run returns. Headless runs never
 * touch the main queue, which is why CI does not see the difference. */
struct guest_run { uint32_t entry, stack_top; int rc; volatile int done; };

static void* guest_thread(void* arg)
{
    guest_run* g = (guest_run*)arg;
    g->rc = ppu_run(g->entry, g->stack_top);
    __atomic_store_n(&g->done, 1, __ATOMIC_RELEASE);
    CFRunLoopStop(CFRunLoopGetMain());
    return nullptr;
}

static int run_guest(uint32_t entry, uint32_t stack_top)
{
    static guest_run g;
    g.entry = entry; g.stack_top = stack_top; g.rc = 0; g.done = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256u * 1024u * 1024u);
    pthread_t th;
    int err = pthread_create(&th, &attr, guest_thread, &g);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        fprintf(stderr, "[boot] could not start the guest thread (%d)\n", err);
        return -1;
    }
    /* Short slices: CFRunLoopStop only ends a run that is already going. */
    while (!__atomic_load_n(&g.done, __ATOMIC_ACQUIRE))
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    pthread_join(th, nullptr);
    return g.rc;
}
#else
static int run_guest(uint32_t entry, uint32_t stack_top) { return ppu_run(entry, stack_top); }
#endif

/* Registered with atexit when an extension has a stop callback; the flag keeps
 * it to one call even if exit is reached twice. */
static void port_extension_stop_once(void)
{
    static std::atomic<bool> stopped{false};
    if (stopped.exchange(true)) return;
    if (auto stop = port_extension()->stop) stop();
}

#ifdef PORT_PROFILE_GEN
#include <thread>
#include <chrono>
extern "C" int __llvm_profile_write_file(void);
#endif
extern "C" void spu_overlay_source_readonly(uint32_t lo, uint32_t hi);
extern "C" void spu_overlay_source_text_unread(uint32_t content_ea, uint32_t span);
extern "C" int ppu_prof_snapshot(int idx, unsigned* tid, unsigned* cia, const char** name);
extern "C" void ppu_dump_guest_stack(ppu_context* ctx, const char* tag);
extern "C" ppu_context* volatile g_main_ctx_seen;
struct hang_thread_view { int state; ppu_context ctx; char name[64]; };   /* ppu_thread_info's head */
extern "C" char g_ppu_threads[];
extern "C" size_t ppu_thread_info_size(void);
static DWORD WINAPI hang_dump_thread(LPVOID)
{
    const char* e = getenv("HANG_DUMP_AT");
    unsigned long long t0 = GetTickCount64();
    while (e && *e) {
        char* q; long at = strtol(e, &q, 10); e = (*q == ',') ? q + 1 : q + (*q != 0);
        while (GetTickCount64() - t0 < (unsigned long long)at * 1000ull) Sleep(200);
        fprintf(stderr, "[HANG] ---- guest threads at %lds ----\n", at);
        for (int i = 0; i < 64; i++) {
            unsigned tid = 0, cia = 0; const char* nm = NULL;
            if (!ppu_prof_snapshot(i, &tid, &cia, &nm)) continue;
            fprintf(stderr, "[HANG] tid=%u '%s' last-call-site=0x%08X\n", tid, nm ? nm : "?", cia);
            if (i == 0 && g_main_ctx_seen) {   /* racy read of a running thread: good enough for a stuck loop */
                ppu_context c = *g_main_ctx_seen;
                fprintf(stderr, "[HANG] main live: lr=0x%08X ctr=0x%08X r3=0x%08X\n", (uint32_t)c.lr, (uint32_t)c.ctr, (uint32_t)c.gpr[3]);
                ppu_dump_guest_stack(&c, "hang main");
            }
            if (i > 0) {
                hang_thread_view* t = (hang_thread_view*)(g_ppu_threads + (size_t)i * ppu_thread_info_size());
                char tag[80]; snprintf(tag, sizeof tag, "hang tid=%u", tid);
                ppu_dump_guest_stack(&t->ctx, tag);
            }
        }
        /* HANG_PEEK=<hex address>[,...]: 192 bytes of guest memory at each. */
        for (const char* k = getenv("HANG_PEEK"); k && *k; ) {
            char* kq; const uint32_t a = (uint32_t)strtoul(k, &kq, 16); k = (*kq == ',') ? kq + 1 : kq + (*kq != 0);
            for (uint32_t o = 0; o < 192; o += 32) {
                fprintf(stderr, "[PEEK] %08X:", a + o);
                for (uint32_t b = 0; b < 32; b += 4) fprintf(stderr, " %08X", vm_read32(a + o + b));
                fprintf(stderr, "\n");
            }
        }
        /* HANG_SAVE=<hex address>:<hex length>: that memory as hang_<s>.bin. */
        if (const char* v = getenv("HANG_SAVE")) {
            unsigned a = 0, n = 0; char nm[32]; snprintf(nm, sizeof nm, "hang_%ld.bin", at);
            if (sscanf(v, "%x:%x", &a, &n) == 2) if (FILE* f = fopen(nm, "wb")) {   /* through vm_read8: untouched pages are not committed yet */
                for (uint32_t o = 0; o < n; o++) fputc(vm_read8(a + o), f);
                fclose(f); }
        }
        fflush(stderr);
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * settings.ini
 * -----------------------------------------------------------------------*/
/* Player settings, "name = value" lines (# or ; starts a comment). Looked for
 * next to the exe, then two folders up (the project root, beside play.bat),
 * so Story and Battle Mode read the same file. A friendly name maps to the
 * variable the runtime reads; any other name is set as-is. A variable that is
 * already in the environment wins, so run.sh and the debug scripts still
 * override it. */
static void load_settings_ini(void)
{
#ifdef __SWITCH__
    FILE* f = fopen("settings.ini", "r");   /* nx_boot made the game's folder current */
    if (!f) return;
#elif defined(_WIN32)
    char exe[MAX_PATH]; DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    for (char* p = exe; *p; p++) if (*p == '\\') *p = '/';
    char* slash = strrchr(exe, '/'); if (!slash) return; *slash = 0;
    char path[MAX_PATH + 32]; FILE* f = NULL;
    snprintf(path, sizeof path, "%s/settings.ini", exe); f = fopen(path, "r");
    if (!f) { snprintf(path, sizeof path, "%s/../../settings.ini", exe); f = fopen(path, "r"); }
    if (!f) return;
#endif
#if defined(_WIN32) || defined(__SWITCH__)
    static const struct { const char* key; const char* env; } map[] = {
        { "fullscreen", "FULLSCREEN" }, { "vsync", "D3D12_VSYNC" }, { "fps_cap", "FPS_CAP" },
        { "battle_60fps", "ARENA_60FPS" }, { "show_fps", "SHOW_FPS" },
    };
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* c = line; while (*c == ' ' || *c == '\t') c++;
        if (*c == '#' || *c == ';' || *c == '[' || !*c) continue;
        char* eq = strchr(c, '='); if (!eq) continue;
        char* ke = eq; while (ke > c && (ke[-1] == ' ' || ke[-1] == '\t')) ke--; *ke = 0;
        char* v = eq + 1; while (*v == ' ' || *v == '\t') v++;
        char* ve = v + strlen(v);
        while (ve > v && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) ve--;
        *ve = 0;
        { char* h = strchr(v, '#'); if (h) { *h = 0; ve = h; while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0; } }
        const char* env = c;
        for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
            if (!_stricmp(c, map[i].key)) { env = map[i].env; break; }
        if (!*env || getenv(env)) continue;
#ifdef _WIN32
        _putenv_s(env, v);
#else
        setenv(env, v, 1);
#endif
        printf("[settings] %s = %s\n", env, v);
    }
    fclose(f);
#endif
}

#if defined(_WIN32)
/* Started without arguments, as a player does: everything is beside the program (build.ps1 makes dist\\pc so).
 * What build and debug scripts set themselves is left alone. The other game inherits all of it (exitspawn2). */
static void pc_boot(int* argc, char*** argv)
{
    static char elf[MAX_PATH + 64], dir[MAX_PATH], map[4 * MAX_PATH]; static char* av[3];
    const bool first = *argc < 2;
    if (!first && !getenv("PC_BOOT")) return;
    if (first) {
        const DWORD n = GetModuleFileNameA(NULL, dir, MAX_PATH); char* s = n && n < MAX_PATH ? strrchr(dir, '\\') : NULL;
        if (!s) return;
        *s = 0; for (char* p = dir; *p; p++) if (*p == '\\') *p = '/';
        const bool battle = strstr(GAME_TITLE, "Battle") != NULL;
        snprintf(elf, sizeof elf, "%s/game/dev_bdvd/PS3_GAME/USRDIR/%s.elf", dir, battle ? "ARENA" : "EBOOT");
        if (GetFileAttributesA(elf) == INVALID_FILE_ATTRIBUTES) {
            MessageBoxA(NULL, "The game's files are missing: keep the whole pc folder together.", GAME_TITLE, MB_ICONERROR); ExitProcess(2); }
        SetCurrentDirectoryA(dir);
        const char* env[][2] = {
            { "PC_BOOT", "1" }, { "PS3_VERBOSE", "0" }, { "SPU_INTERP_UNLIFTED", "1" }, { "SPURS_PM_REAL_ADDR", "1" }, { "GCM_BLIT_GPU", "1" },
            { "GCM_FLIP_QDEPTH", "1" }, { "SPURS_IDLE_PROBE", "0" }, { "DISP_SURF", "1" }, { "GCM_SEMA_ACQUIRE", "1" }, { "GCM_SEMA_ACQUIRE_MS", "40" },
            { "GCM_PARK_GRACE_MS", "1000" }, { "ZOCC_SKIP", "1" }, { "FS_ALIAS", "DIALOG/EN/=DIALOG/UK/" }, { "PS3_PRIO_START_NAMES", "_cellsurMixer" },
        };
        for (auto& e : env) if (!getenv(e[0])) _putenv_s(e[0], e[1]);
        if (battle && !getenv("PS3_BOOT_PATH")) {     /* as Story starts it */
            _putenv_s("PS3_BOOT_PATH", "/dev_bdvd/PS3_GAME/USRDIR/ARENA.SELF");
            _putenv_s("PS3_ARGV", "--exit_eboot;/dev_bdvd/PS3_GAME/USRDIR/STORY.SELF;--save_path;BLES00000_1");
        }
        char p[MAX_PATH + 32];
        snprintf(p, sizeof p, "%s/dev_flash", dir); if (!getenv("PS3_DEV_FLASH")) _putenv_s("PS3_DEV_FLASH", p);
        snprintf(p, sizeof p, "%s/game/dev_bdvd/PS3_GAME", dir); if (!getenv("PS3_USRDIR_BASE")) _putenv_s("PS3_USRDIR_BASE", p);     /* the movies */
        snprintf(p, sizeof p, "%s/firmware", dir); if (!getenv("FIRMWARE_LLE_DIR")) _putenv_s("FIRMWARE_LLE_DIR", p);
        snprintf(map, sizeof map, "ARENA.SELF=%s/BattleMode.exe;STORY.SELF=%s/Invizimals.exe;EBOOT.BIN=%s/Invizimals.exe", dir, dir, dir);
        if (!getenv("PS3_SPAWN_MAP")) _putenv_s("PS3_SPAWN_MAP", map);
        av[0] = (*argv)[0]; av[1] = elf; *argv = av; *argc = 2;
    }
    const char* log = strstr(GAME_TITLE, "Battle") ? "run_battle.log" : "run_story.log";
    if (freopen(log, "w", stdout)) { freopen(log, "a", stderr); setvbuf(stderr, NULL, _IONBF, 0); }
}
#endif

int main(int argc, char** argv)
{
#if defined(_WIN32)
    pc_boot(&argc, &argv);
#endif
#ifdef __SWITCH__
    nx_boot(&argc, &argv);   /* folder, log, environment, ELF path (port/switch/nx_boot.c) */
#endif
    load_settings_ini();
    if (argc < 2) {
        printf("usage: %s <PPU ELF>\n", argv[0]);
        return 2;
    }

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
#endif

    printf("=== ps3recomp game runner ===\n");
    { extern void prof_sampler_start(void); prof_sampler_start(); }   /* PROF_SAMPLE */

    /* Both games load over a screen they are still drawing (see fs_disc_seek). */
    if (!getenv("FS_SEEK_MS")) {
#ifdef _WIN32
        _putenv_s("FS_SEEK_MS", "60");
#else
        setenv("FS_SEEK_MS", "60", 0);
#endif
    }
    /* ... but not over their streamed sound. */
    if (!getenv("FS_SEEK_SKIP")) {
#ifdef _WIN32
        _putenv_s("FS_SEEK_SKIP", "/STREAMS/");
#else
        setenv("FS_SEEK_SKIP", "/STREAMS/", 0);
#endif
    }
    /* Build extensions (port_extension.h): null unless one is registered. */
    if (auto prepare = port_extension()->prepare) prepare(argv[1]);

#ifdef PORT_PROFILE_GEN
    std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(10)); __llvm_profile_write_file(); } }).detach();
#endif
    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }

    uint32_t entry = ppu_load_elf(argv[1]);
    {   /* the text segment (first PT_LOAD, R+E): code streamed to an SPU from there never changes */
        FILE* f = fopen(argv[1], "rb"); uint8_t h[0x40 + 0x38];
        if (f && fread(h, 1, sizeof h, f) == sizeof h && h[0] == 0x7F && h[0x27] == 0x40 && h[0x43] == 1 && !(h[0x47] & 2)) {
            const uint32_t va = __builtin_bswap32(*(uint32_t*)(h + 0x54)), sz = __builtin_bswap32(*(uint32_t*)(h + 0x64));
            spu_overlay_source_readonly(va, va + sz);
            /* Story's sound modules: none loads a constant from its own code (address, code size). */
            static const uint32_t k[][2] = {{0x477D80, 0xF2B0}, {0x48CC00, 0x1C55C}, {0x4AEC00, 0x177F0}, {0x4CC300, 0x12A88}};
            const char* on = getenv("OVL_TEXT");   /* OVL_TEXT=<one 0 or 1 a module>, for comparing */
            for (int i = 0; i < 4; i++) if (!on || ((int)strlen(on) > i && on[i] == '1')) spu_overlay_source_text_unread(k[i][0], k[i][1]);
        }
        if (f) fclose(f);
    }
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }

    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);

    ppu_recomp_register();   /* lifted function table -> address map */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    if (auto start = port_extension()->start) start(argv[1]);
    /* stop runs once at process exit, whichever path ends the run. */
    if (port_extension()->stop) std::atexit(port_extension_stop_once);
    g_fs_opened = rsx_file_opened;   /* before the title runs: it may open a level sooner than the window is up */
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);
    /* HANG_DUMP_AT=<s>[,<s>...]: at each time, print every guest PPU thread's
     * last syscall site and its guest back-chain. For a run that stalls with
     * nothing in the log (a loading screen that never finishes). */
    if (getenv("HANG_DUMP_AT")) CreateThread(NULL, 0, hang_dump_thread, NULL, 0, NULL);
    /* PS3_SAMPLE=<ms> [PS3_SAMPLE_MAIN=1]: sampling profile of guest functions. */
    { extern void ps3_sampler_start(void); ps3_sampler_start(); }

    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    /* A title that reads its own stack bounds (to find data its parent left
     * below the top, say) gets the stack it really runs on. */
    g_ppu_main_stack_addr = STACK_TOP - STACK_SIZE;
    g_ppu_main_stack_size = STACK_SIZE;

    int rc = run_guest(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    return g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
}
