/* scripts/spu_merge.py --exact against the plain lift: every piece from random states, comparing
 * the whole register file at each call, computed jump, stop and return, the values written to channels,
 * and the local store at the end. Direct jumps between pieces are followed on both sides, since the
 * rewrite makes them inside. Built and run by test_spu_merge.sh; t_tick() on every goto cuts endless runs
 * short, and the events both versions got to are then compared. */
#include "spu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
typedef void (*fn)(spu_context*);
volatile int g_spu_direct; int g_spu_ls_watch_n; unsigned char g_spu_stack_reset_hint[1024];
SPU_THREAD_LOCAL fn g_spu_trampoline_fn;
static int budget, depth, chn; static uint64_t H; static long events;
#define MAXF 3000
static uint32_t ad[2][MAXF]; static fn fs[2][MAXF]; static int nf[2], which;
void spu_register_function(uint32_t a, fn f) { ad[which][nf[which]] = a; fs[which][nf[which]++] = f; }
/* H after each event: two runs cut off at different points must agree as far as both got. */
#define MAXT 20000
static uint64_t trace[2][MAXT]; static int nt[2], side;
static void mix(uint64_t v) { H = (H ^ v) * 0x9E3779B97F4A7C15ull; H ^= H >> 29; }
static void see(spu_context* c, uint32_t tag) {
    events++; mix(tag); if (tag == 3 || (tag == 9 && g_spu_trampoline_fn)) mix(c->pc);
    if (tag < 0x100 || tag >= 0x400)
    for (int r = 0; r < 128; r++) { mix(c->gpr[r]._u64[0]); mix(c->gpr[r]._u64[1]); }
    if (nt[side] < MAXT) trace[side][nt[side]++] = H;
}
static jmp_buf out;
void t_tick(void) { if (--budget < 0) longjmp(out, 1); }
void spu_indirect_branch(spu_context* c);
/* Run f and every piece it goes on to. */
static fn fn_at(uint32_t pc) { for (int i = 0; i < nf[side]; i++) if (ad[side][i] == (pc & SPU_LS_MASK)) return fs[side][i]; return 0; }
static void run(fn f, uint32_t at, spu_context* c) {
    for (;;) { (void)at; f(c);
fn t = g_spu_trampoline_fn; if (t == spu_indirect_branch) t = fn_at(c->pc);
        if (!t) return;
        f = t; g_spu_trampoline_fn = 0; t_tick(); }
}
void spu_drain_call(spu_context* c, uint32_t ret) {
    /* finish what the call started (the plain lift comes back after its first piece), then look */
    t_tick();
    fn f = g_spu_trampoline_fn; if (f == spu_indirect_branch) f = fn_at(c->pc);
    if (f) { g_spu_trampoline_fn = 0; t_tick(); run(f, 0, c); }
    g_spu_trampoline_fn = 0;
    see(c, 0x1000 + ret);
}
void spu_img_restore(spu_context* c, int32_t i) { c->image_id = i; }
void spu_halt(spu_context* c) { see(c, 1); }
void spu_stop(spu_context* c) { see(c, 2); }
void spu_indirect_branch(spu_context* c) { see(c, 3); }
void spu_indirect_branch_mt(spu_context* c) { see(c, 3); }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { see(c, 0x100 + ch); mix(v._u32[0]); }   /* channels are a word wide */
u128 spu_rdch(spu_context* c, uint32_t ch) { see(c, 0x200 + ch); u128 r; for (int i = 0; i < 4; i++) r._u32[i] = (uint32_t)(++chn * 2654435761u); return r; }
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { see(c, 0x300 + ch); return ++chn & 1; }
void spu_ls_watch_slow(uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)a; (void)w; (void)p; (void)pc; (void)lr; }
void spu_skin_run(spu_context* c, int b, uint32_t e) { (void)c; (void)b; (void)e; }
static uint64_t S = 88172645463325252ull;
static uint32_t rnd(void) { S ^= S << 13; S ^= S >> 7; S ^= S << 17; return (uint32_t)(S >> 16); }
static uint32_t here;   /* the function under test, for its own computed loops */
static uint32_t val(void) {
    if (!(rnd() % 6)) return here;
    switch (rnd() % 4) {
    case 0: return rnd() % 64;
    case 1: return (rnd() & 0x3FFFF);
    case 2: return rnd() % 5 - 2;
    default: return (rnd() & 0x807FFFFFu) | ((100 + rnd() % 40) << 23);
    }
}
void t_reg_old(void); void t_reg_new(void);
int main(int argc, char** argv) {
    static spu_context a, b; int bad = 0, cases = argc > 1 ? atoi(argv[1]) : 20; long cut = 0;
    t_reg_old(); which = 1; t_reg_new();
    if (nf[0] != nf[1]) { printf("tables differ\n"); return 1; }
    spu_context_init(&a, 0); spu_context_init(&b, 0);
    for (volatile int f = 0; f < nf[0]; f++) for (volatile int t = 0; t < cases; t++) {
        uint8_t* la = a.ls, *lb = b.ls; here = ad[0][f];
        if (t % 8 == 0) for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) { uint32_t v = __builtin_bswap32(val()); memcpy(la + i, &v, 4); }
        for (int r = 0; r < 128; r++) { uint32_t v = val(); for (int i = 0; i < 4; i++) a.gpr[r]._u32[i] = t & 1 ? v : val(); }
        a.pc = ad[0][f]; a.host_depth = t & 1; a.image_id = 5; a.steps = 1;
        memcpy(lb, la, SPU_LS_SIZE); memcpy(b.gpr, a.gpr, sizeof a.gpr); b.pc = a.pc; b.host_depth = a.host_depth; b.image_id = 5; b.steps = 1;
        uint64_t h[2]; uint32_t e[2]; volatile int late = 0; nt[0] = nt[1] = 0;
        for (volatile int k = 0; k < 2; k++) {
            spu_context* c = k ? &b : &a; H = 1; side = k; budget = 300; depth = chn = 0; g_spu_trampoline_fn = 0;
            if (!setjmp(out)) { run(fs[k][f], ad[k][f], c); see(c, 9); } else { cut += !k; g_spu_trampoline_fn = 0; late = 1; } h[k] = H;
            e[k] = 0; if (g_spu_trampoline_fn) for (int i = 0; i < nf[k]; i++) if (fs[k][i] == g_spu_trampoline_fn) e[k] = ad[k][i];
        }
        const int common = nt[0] < nt[1] ? nt[0] : nt[1];
        if (late ? memcmp(trace[0], trace[1], common * sizeof trace[0][0]) != 0
                 : h[0] != h[1] || e[0] != e[1] || memcmp(la, lb, SPU_LS_SIZE)) {
            if (bad++ < 10) { printf("DIFF %05X case %d next %X/%X ls %d regs:", ad[0][f], t, e[0], e[1], memcmp(la, lb, SPU_LS_SIZE) != 0);
                for (int r = 0; r < 128; r++) if (memcmp(&a.gpr[r], &b.gpr[r], 16)) printf(" %d(%08X/%08X)", r, a.gpr[r]._u32[0], b.gpr[r]._u32[0]);
                printf("\n"); }
        }
    }
    printf("%d functions, %d cases each, %ld events, %ld cut by budget, %d differ\n", nf[0], cases, events, cut, bad);
    return bad != 0;
}
