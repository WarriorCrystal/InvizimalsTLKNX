/*
 * Edge MLAA without its SPU tasks (both executables link the same library).
 *
 * Each frame the game stores the pass's parameters (Story func_00412014, Arena
 * func_0026AC50), and an RSX user command then calls the kick replaced here,
 * which signals five SPU tasks. They filter the colour buffer in place, write
 * a label the RSX waits on and set a word the next frame's setup polls.
 *
 * With GCM_BLIT_GPU=1 the renderer keeps the picture on the GPU and never
 * reads that buffer back, so the tasks only copy memory onto itself, while the
 * game waits for them. The kick then reports the pass done at once. SPU_MLAA=1
 * runs the tasks as shipped.
 *
 * Handler: +0x00 task count, +0x08 taskset, +0x0C task ids, +0x14 parameter
 * blocks (0x40 each). Block 0: +0 label value, +4 label EA, +8 done EA; an EA
 * of 0 means none.
 */
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include "ppu_recomp.h"

extern "C" void ps3_hle_call(uint32_t nid, ppu_context* ctx);

void MLAA_KICK_FUNC(ppu_context* ctx)
{
    static int skip = -1;
    if (skip < 0) {
        const char* g = getenv("GCM_BLIT_GPU"); const char* m = getenv("SPU_MLAA");
        skip = g && *g == '1' && !(m && *m == '1');
    }
    const uint32_t h = (uint32_t)ctx->gpr[3], n = vm_read32(h);
    if (!skip) {
        for (uint32_t i = 0; i < n; i++) {
            ctx->gpr[3] = vm_read32(h + 0x08);
            ctx->gpr[4] = vm_read32(vm_read32(h + 0x0C) + 4 * i);
            ps3_hle_call(0xE0A6DBE4u, ctx);   /* _cellSpursSendSignal */
        }
        return;
    }
    const uint32_t p = vm_read32(h + 0x14);
    const uint32_t value = vm_read32(p), label = vm_read32(p + 4), done = vm_read32(p + 8);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (label) vm_write32(label, value);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (done) vm_write32(done, 1);
}
