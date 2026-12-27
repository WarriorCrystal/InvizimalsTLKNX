/* nx_gpumem.c -- the graphics chip's memory in pages of 64 KB, and how busy the chip really is.
 *
 * The system maps a buffer with large pages only if its nvmap object asks for an alignment of one;
 * otherwise it takes 4 KB pages. Mesa's winsys (libdrm_nouveau) passes 4096 for nearly everything,
 * so a 1280x720 surface was 900 pages for the chip to look up instead of 56. deko3d asks for 64 KB
 * for every block, "as per official software"; so do we now. Which addresses hold what does not
 * change, only how the chip finds them. The CPU address may stay 4 KB aligned (deko3d's do too).
 * NX_GPU_PAGES=4: as before.
 */
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include "nx_port.h"

#define BIG 0x10000u
static int s_big = -1; static unsigned s_nbig, s_nsmall, s_nfail; static u64 s_bytes;
static int big_on(void) { if (s_big < 0) { const char* e = getenv("NX_GPU_PAGES"); s_big = !(e && atoi(e) == 4); } return s_big; }

Result __real_nvAddressSpaceCreate(NvAddressSpace* a, u32 page);
Result __wrap_nvAddressSpaceCreate(NvAddressSpace* a, u32 page)
{
    if (!big_on()) return __real_nvAddressSpaceCreate(a, page);
    const Result r = __real_nvAddressSpaceCreate(a, BIG);
    if (R_SUCCEEDED(r)) return r;
    s_big = 0;
    return __real_nvAddressSpaceCreate(a, page);
}
Result __real_nvMapCreate(NvMap* m, void* p, u32 size, u32 align, NvKind kind, bool cached);
Result __wrap_nvMapCreate(NvMap* m, void* p, u32 size, u32 align, NvKind kind, bool cached)
{
    if (big_on() && size >= 0x4000) {   /* the few small ones share a page's worth of lookups anyway */
        const Result r = __real_nvMapCreate(m, p, size, align > BIG ? align : BIG, kind, cached);
        if (R_SUCCEEDED(r)) { __atomic_fetch_add(&s_nbig, 1, __ATOMIC_RELAXED); __atomic_fetch_add(&s_bytes, size, __ATOMIC_RELAXED); return r; }
        __atomic_fetch_add(&s_nfail, 1, __ATOMIC_RELAXED);
    }
    __atomic_fetch_add(&s_nsmall, 1, __ATOMIC_RELAXED);
    return __real_nvMapCreate(m, p, size, align, kind, cached);
}

/* The chip's own count of the time it is at work, in tenths of a percent (nvgpu's PMU load; what the
 * overlays show). The [gpu] times are from a frame's first command to its last and so hold every
 * wait in between. Asked every 100 ms, said every 10 s. */
void nx_gpu_load_tick(void (*say)(const char*))
{
    static u32 fd; static int st; static u64 sum; static unsigned n, top;
    if (st < 0) return;
    if (!st) { if (R_FAILED(nvOpen(&fd, "/dev/nvhost-ctrl-gpu"))) { st = -1; say("[nx] no load counter on the graphics chip\n"); return; } st = 1; }
    u32 v = ~0u; const Result r = nvIoctl(fd, 0x80044715 /* PMU_GET_GPU_LOAD */, &v);
    if (R_FAILED(r) || v > 1000) { if (n) return; char l[80]; snprintf(l, sizeof l, "[nx] the graphics chip's load cannot be read: 0x%X\n", r); say(l); nvClose(fd); st = -1; return; }
    sum += v; if (v > top) top = v;
    if (++n < 100) return;
    char l[200]; snprintf(l, sizeof l, "[nx] graphics chip at work %.0f%% (most %.0f%%); its memory: %u blocks in 64 KB pages (%llu MB so far), %u in 4 KB, %u refused\n", sum / 10.0 / n, top / 10.0, s_nbig, (unsigned long long)(s_bytes >> 20), s_nsmall, s_nfail);
    say(l); sum = n = top = 0;
}
