/* mfc_submit_fast against the full route: random commands (valid, malformed, reserved lines,
 * repeats, tiny sizes), two contexts and two memories; local store, memory, tags and every
 * notification must come out the same. Run: port/tests/test_spu_dma_fast.sh */
#define SPU_DMA_FAST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_dma.h"
#define MEM 0x80000u
static uint8_t *mem[2]; uint8_t* vm_base; static uint8_t bits[2][(1u << 25) / 8];
static uint32_t log_[2][64]; static int nlog[2], cur;
static void note(uint32_t v) { if (nlog[cur] < 64) log_[cur][nlog[cur]++] = v; }
int g_spu_ls_watch_n = 0; uint32_t g_barrier_sync_watch; volatile uint32_t g_dma_ring_on;
unsigned* spu_ls_watch_list(int* n) { *n = 0; return 0; }
void spu_dma_ring_note(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {}
static void hook(uint32_t ea, uint32_t size) { note(1); note(ea); note(size); }
void (*g_spu_put_hook)(uint32_t, uint32_t) = hook;
void spu_overlay_note_get(spu_context* c, uint32_t ea, const uint8_t* ls, uint32_t size) { note(2); note(ea); note((uint32_t)(ls - c->ls)); note(size); }
int spu_overlay_reload(spu_context* c, uint32_t ea, uint32_t lsa, const uint8_t* m, uint32_t n) { return 0; }
void spu_lockguard_check(spu_context* c, uint32_t ea, const uint8_t* ls, uint32_t size, const char* w) { note(3); note(ea); note(size); }
int spu_coh_is_reserved(uint32_t a) { return spu_coh_line_reserved(a); }
void spu_coh_notify_write(uint32_t a) { note(4); note(a); }
void spu_coh_notify_write_except(uint32_t a, const void* c) { note(5); note(a); }
void spu_lockline_lock(void) {} void spu_lockline_unlock(void) {}
spu_context* spu_thread_ls_peer(const spu_context* c, uint32_t n) { return 0; }
unsigned long long ps3_ms_now(void) { return 0; }
void spu_halt(spu_context* c) { note(6); }
SPU_THREAD_LOCAL volatile unsigned g_wws_batch_gets; int g_cri_video_dma; uint32_t g_ydkj_real_taskset_ea;
uint32_t g_spu_image_src_ea, g_spu_image_ls_start, g_spu_image_span; int g_spu_dma_log; uint8_t g_vm_page_bitmap[65536 / 8];
void* volatile g_sn_defer_ctx; volatile unsigned g_sn_defer; unsigned spu_sn_defer_ticks(void) { return 0; } void spu_ch_wake(spu_context* c) {}
static uint32_t s = 2463534242u; static uint32_t R(void) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
int main(void) {
    static mfc_engine e[2]; spu_context* c[2]; long fast = 0, bad = 0;
    freopen("NUL", "w", stderr); memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    /* the memories are 4 GB windows of which only the first part is touched */
    for (int k = 0; k < 2; k++) { mem[k] = calloc(1, MEM + 0x10000); c[k] = calloc(1, sizeof(spu_context)); c[k]->ls = c[k]->ls_store;
        mfc_engine_init(&e[k]); c[k]->image_id = 12; c[k]->policy_mode = 1; }
    for (uint32_t i = 0; i < MEM; i++) mem[0][i] = mem[1][i] = (uint8_t)R();
    for (uint32_t i = 0; i < SPU_LS_SIZE; i++) c[0]->ls[i] = c[1]->ls[i] = (uint8_t)R();
    uint32_t ea = 0x10000, lsa = 0;
    for (long t = 0; t < 400000; t++) {
        if (R() % 5) { ea = R() % (MEM - 0x4000); lsa = (R() & 0x3FFF0) | (R() % 16 ? ea & 15 : R() & 15); if (R() % 4) ea &= ~127u, lsa &= ~15u; if (!(R() % 50)) lsa = 0x3FF80; }
        uint32_t size = R() % 4 ? (R() % 40) * 16 : R() % 20; if (!(R() % 30)) size = 0x4000; if (!(R() % 200)) size = 0x4010;
        static const uint32_t cm[] = {0x20, 0x21, 0x22, 0x40, 0x41, 0x42, 0x40, 0x20, 0xC0, 0x30, 0x23};
        uint32_t cmd = cm[R() % 11]; const uint32_t tag = R() & 31;
        uint32_t lea = ea;
        if (!(R() % 6)) {   /* a list of 1..6 elements, now and then with a stall or an empty one */
            const uint32_t n = 1 + R() % 6; cmd = (R() & 1) ? 0x45 : 0x24; lea = 0x100 + (R() & 0x7F8); size = n * 8; lsa = 0x4000 + (lsa & 0xFFF0);
            for (uint32_t i = 0; i < n; i++) { const uint32_t sz = (R() % 9 ? (R() % 60) * 16 : R() % 20) | (R() % 25 ? 0 : 0x80000000u), a = (R() % (MEM - 0x4000)) & (R() & 1 ? ~15u : ~0u);
                for (int k = 0; k < 2; k++) for (int q = 0; q < 4; q++) { c[k]->ls[lea + i * 8 + q] = (uint8_t)(sz >> (24 - 8 * q)); c[k]->ls[lea + i * 8 + 4 + q] = (uint8_t)(a >> (24 - 8 * q)); } }
        }
        if (!(R() % 40)) { const uint32_t a = (R() % MEM) >> 7; bits[0][a >> 3] ^= 1u << (a & 7); }
        g_spu_coh_bits = t % 1000 < 100 ? 0 : bits[0];
        if (!(R() % 20)) c[0]->list_stall_mask = c[1]->list_stall_mask = 0;
        if (!(R() % 300)) c[0]->list_stall_mask ^= 1u << (R() & 31); c[1]->list_stall_mask = c[0]->list_stall_mask;
        for (cur = 0; cur < 2; cur++) { spu_context* x = c[cur]; nlog[cur] = 0; vm_base = mem[cur];
            x->mfc_eal = lea; x->mfc_eah = 0; x->mfc_lsa = lsa; x->mfc_size = size; x->mfc_tag = tag; }
        cur = 0; vm_base = mem[0]; const int f = mfc_submit_fast(&e[0], c[0], cmd); fast += f;
        if (!f) mfc_submit(&e[0], c[0], cmd);
        cur = 1; vm_base = mem[1]; g_dma_ring_on = 1; mfc_submit(&e[1], c[1], cmd); g_dma_ring_on = 0;
        if (e[0].tag_completed != e[1].tag_completed || nlog[0] != nlog[1] || memcmp(log_[0], log_[1], nlog[0] * 4) ||
            c[0]->list_stall_mask != c[1]->list_stall_mask || memcmp(mem[0] + ea, mem[1] + ea, size > 0x4000 ? 0x4000 : size) || ((t & 1023) == 0 && (memcmp(mem[0], mem[1], MEM) || memcmp(c[0]->ls, c[1]->ls, SPU_LS_SIZE)))) {
            if (bad++ < 5) printf("differ: t %ld cmd %X ea %X lsa %X size %X fast %d\n", t, cmd, ea, lsa, size, f); }
    }
    printf("%ld of 400000 took the fast route, %ld differ\n", fast, bad); return bad != 0;
}
