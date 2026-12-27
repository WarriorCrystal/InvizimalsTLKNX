/*
 * Edge zlib inflate queue, done on the host.
 *
 * On PS3 the game hands each compressed block to an SPU task through a SPURS
 * lock-free queue (edgeZlibAddInflateQueueElement). Here the two lifted entry
 * points are replaced by strong definitions that inflate the block at once
 * with host code, then do what the SPU task does when it finishes: decrement
 * the work-to-do counter and set the event flag bits.
 *
 * Signature (from the EBOOT's asserts and the element it builds):
 *   r3  CellSpursLFQueue* pQueue                   (ignored)
 *   r4  const void* pInputCompressed
 *   r5  uint32_t    inputCompressedSize
 *   r6  void*       pOutputUncompPartialBuf
 *   r7  uint16_t    outputUncompSkipBeginSize
 *   r8  uint32_t    outputUncompPartialBufSize
 *   r9  uint16_t    outputUncompSkipEndSize
 *   r10 uint32_t*   pWorkToDoCounter            (may be 0)
 *   sp+0x74 CellSpursEventFlag* pEventFlag      (may be 0)
 *   sp+0x7E uint16_t eventFlagBits
 *   sp+0x84 uint32_t processing mode (1 for ordinary compressed data; the
 *           block is inflated unless it fails and is already full size)
 *
 *   0x0040FEEC  edgeZlibAddInflateQueueElement (blocking push)
 *   0x00410434  same, other push variant
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <atomic>
#include <chrono>
#include "third_party/libdeflate/libdeflate.h"
#include <vector>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <thread>
#include "ppu_recomp.h"

extern "C" uint8_t* vm_base;
extern "C" int stbi_zlib_decode_noheader_buffer(char* obuffer, int olen, const char* ibuffer, int ilen);
extern "C" int stbi_zlib_decode_buffer(char* obuffer, int olen, const char* ibuffer, int ilen);
struct CellSpursEventFlag;
extern "C" int32_t cellSpursEventFlagSet(CellSpursEventFlag* eventFlag, uint16_t bits);

static inline uint32_t rd32(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint16_t rd16(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return (uint16_t)(p[0] << 8 | p[1]);
}

static std::mutex s_counter_lock;

struct EdgeJob {
    uint32_t in_ea, in_size, out_ea, skip_beg, out_size, skip_end, counter, eflag, process;
    uint16_t ebits;
};

extern "C" volatile uint32_t g_vram_stamp[0x1000];
static void edge_inflate_job(const EdgeJob& j)
{
    const uint32_t in_ea = j.in_ea, in_size = j.in_size, out_ea = j.out_ea, skip_beg = j.skip_beg,
                   out_size = j.out_size, skip_end = j.skip_end, counter = j.counter,
                   eflag = j.eflag, process = j.process;
    const uint16_t ebits = j.ebits;
    const uint32_t total = skip_beg + out_size + skip_end;

    static int trace = -1;
    if (trace < 0) trace = getenv("EDGE_ZLIB_TRACE") ? 1 : 0;

    /* EDGE_ZLIB_STATS=1: how long unpacking took in each stretch of it (40 MB, or a second without any, ends one). */
    static int stats = -1; if (stats < 0) stats = getenv("EDGE_ZLIB_STATS") ? 1 : 0;
    using clk = std::chrono::steady_clock; clk::time_point t0; if (stats) t0 = clk::now();
    /* libdeflate, straight to its place: Story asks for whole blocks. EDGE_ZLIB_CHECK=1 has stb unpack it too and compares. */
    struct Ld { libdeflate_decompressor* d = libdeflate_alloc_decompressor(); ~Ld() { libdeflate_free_decompressor(d); } };
    static thread_local Ld ld; size_t made = 0;
    /* The game unpacks in place, the packed block at the end of where it goes: then from a copy of it. */
    static int check = -1; if (check < 0) check = getenv("EDGE_ZLIB_CHECK") ? 1 : 0;
    static thread_local std::vector<uint8_t> aside;
    const uint8_t* in = vm_base + in_ea;
    if (check || (in_ea < out_ea + out_size && out_ea < in_ea + in_size)) { aside.assign(in, in + in_size); in = aside.data(); }
    const bool done = ld.d && out_size && !skip_beg && !skip_end &&
        libdeflate_deflate_decompress(ld.d, in, in_size, vm_base + out_ea, out_size, &made) == LIBDEFLATE_SUCCESS && made == out_size;
    static thread_local std::vector<uint8_t> tmp;
    int got = (int)total;
    if (!done || check) {
    if (tmp.size() < total + 1u) tmp.resize(total + 1u);
    got = stbi_zlib_decode_noheader_buffer((char*)tmp.data(), (int)total,
                                           (const char*)in, (int)in_size);
    if (got < 0)   /* not raw deflate: try a zlib-wrapped stream */
        got = stbi_zlib_decode_buffer((char*)tmp.data(), (int)total,
                                      (const char*)in, (int)in_size);
    if (got < 0 && in_size >= total) {   /* stored uncompressed */
        got = (int)total;
        memcpy(tmp.data(), in, total);
    }
    if (got != (int)total) {
        fprintf(stderr, "[edge-zlib] in=0x%08X+%u -> %d bytes, expected %u (proc=%u)\n",
                in_ea, in_size, got, total, process);
        if (const char* d = getenv("EDGE_ZLIB_DUMP")) {   /* EDGE_ZLIB_DUMP=<folder>: the blocks that fail */
            char fn[300]; snprintf(fn, sizeof fn, "%s/%08X_%u_%u.bin", d, in_ea, in_size, total);
            if (FILE* f = fopen(fn, "wb")) { fwrite(in, 1, in_size, f); fclose(f); }
        }
    }
    }
    if (done && check) {
        static std::atomic<unsigned> n, bad; if (got != (int)total || memcmp(tmp.data(), vm_base + out_ea, total)) bad++;
        if (++n % 1000 == 0) fprintf(stderr, "[unpack] %u blocks compared, %u differ\n", n.load(), bad.load());
    }
    if (!done && got > 0) {
        uint32_t avail = (uint32_t)got > skip_beg ? (uint32_t)got - skip_beg : 0;
        uint32_t n = avail < out_size ? avail : out_size;
        memcpy(vm_base + out_ea, tmp.data() + skip_beg, n);
    }
    if (out_ea >> 28 == 0xC && out_size)      /* local memory: meshes there are new (rsx_mesh_cache.h) */
        for (uint32_t k = (out_ea >> 16) & 0xFFF, e = ((out_ea + out_size - 1) >> 16) & 0xFFF; k <= e; k++) __atomic_fetch_add(&g_vram_stamp[k], 1u, __ATOMIC_RELEASE);
    if (stats) {
        static std::mutex m; static clk::time_point beg, last; static double busy; static uint64_t bi, bo; static unsigned nb;
        const auto t1 = clk::now(); std::lock_guard<std::mutex> g(m);
        auto sec = [](clk::duration d) { return std::chrono::duration<double>(d).count(); };
        if (nb && (sec(t0 - last) > 1.0 || bo > 40000000u)) { fprintf(stderr, "[unpack] %u blocks, %.1f -> %.1f MB in %.2f s, %.2f s of it unpacking\n", nb, bi / 1e6, bo / 1e6, sec(last - beg), busy); nb = 0; bi = bo = 0; busy = 0; }
        if (!nb) beg = t0;
        nb++; bi += in_size; bo += out_size; busy += sec(t1 - t0); last = t1;
    }
    if (trace)
        fprintf(stderr, "[edge-zlib] in=0x%08X+%u out=0x%08X+%u skip=%u/%u ctr=0x%08X ef=0x%08X bits=0x%04X\n",
                in_ea, in_size, out_ea, out_size, skip_beg, skip_end, counter, eflag, ebits);

    bool fire = true;
    if (counter) {
        std::lock_guard<std::mutex> g(s_counter_lock);
        uint32_t v = __builtin_bswap32(*(uint32_t*)(vm_base + counter));
        v = v ? v - 1 : 0;
        *(uint32_t*)(vm_base + counter) = __builtin_bswap32(v);
        fire = (v == 0);
    }
    if (fire && eflag)
        cellSpursEventFlagSet((CellSpursEventFlag*)(uintptr_t)eflag, ebits);
}


/* EDGE_ZLIB_THREADS=<n>: inflate on n host worker threads, signalling the
 * counter and event flag on completion as the SPU task does, instead of on the
 * calling thread. Off by default (0 = inline): it was written for the jerky
 * boot logos, but those came from unpaced flips (GCM_FLIP_QDEPTH), and level
 * loads measured no faster with it. */
static std::mutex s_q_lock;
static std::condition_variable s_q_cv;
static std::deque<EdgeJob> s_q;
static int s_threads = -1;

static void edge_worker()
{
    for (;;) {
        EdgeJob j;
        { std::unique_lock<std::mutex> g(s_q_lock);
          s_q_cv.wait(g, [] { return !s_q.empty(); });
          j = s_q.front(); s_q.pop_front(); }
        edge_inflate_job(j);
    }
}

static void edge_inflate_now(ppu_context* ctx)
{
    const uint32_t sp = (uint32_t)ctx->gpr[1];
    EdgeJob j;
    j.in_ea    = (uint32_t)ctx->gpr[4];
    j.in_size  = (uint32_t)ctx->gpr[5];
    j.out_ea   = (uint32_t)ctx->gpr[6];
    j.skip_beg = (uint16_t)ctx->gpr[7];
    j.out_size = (uint32_t)ctx->gpr[8];
    j.skip_end = (uint16_t)ctx->gpr[9];
    j.counter  = (uint32_t)ctx->gpr[10];
    j.eflag    = rd32(sp + 0x74);
    j.ebits    = rd16(sp + 0x7E);
    j.process  = rd32(sp + 0x84);
    if (s_threads < 0) {
        static std::mutex init;
        std::lock_guard<std::mutex> g(init);
        if (s_threads < 0) {
            const char* e = getenv("EDGE_ZLIB_THREADS");
            int n = e ? atoi(e) : 0;
            if (n < 0) n = 0; if (n > 16) n = 16;
            for (int i = 0; i < n; i++) std::thread(edge_worker).detach();
            s_threads = n;
        }
    }
    if (!s_threads) { edge_inflate_job(j); return; }
    { std::lock_guard<std::mutex> g(s_q_lock); s_q.push_back(j); }
    s_q_cv.notify_one();
    ctx->gpr[3] = 0;   /* CELL_OK */
}

void func_0040FEEC(ppu_context* ctx) { edge_inflate_now(ctx); }
void func_00410434(ppu_context* ctx) { edge_inflate_now(ctx); }
