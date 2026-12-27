/* Native skinning loops against the lifted ones: same local store, same live registers.
 * Build: see port/tests/test_spu_skin.sh */
#include "spu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef spu_drain_call     /* the stubs below stand in for the runtime's own */
#undef spu_img_restore
#undef spu_wrch
#undef spu_rdch
extern int g_spu_skin_host;
void spujob_eboot_46BB80_spu_func_00000C60(spu_context*);
void spujob_eboot_46BB80_spu_func_00000D58(spu_context*);
void spujob_eboot_46BB80_spu_func_00000E74(spu_context*);
void spujob_eboot_46BB80_spu_func_00000EF0(spu_context*);
void spujob_eboot_46BB80_spu_func_000010AC(spu_context*);
void spujob_eboot_46BB80_spu_func_00001138(spu_context*);
/* As much of the runtime as the loops touch. */
volatile int g_spu_direct; int g_spu_ls_watch_n;
unsigned char g_spu_stack_reset_hint[1024];
SPU_THREAD_LOCAL void (*g_spu_trampoline_fn)(spu_context*);
void spu_drain_call(spu_context* c, uint32_t ret) {
    (void)ret;
    while (g_spu_trampoline_fn) { void (*f)(spu_context*) = g_spu_trampoline_fn; g_spu_trampoline_fn = 0; f(c); }
}
void spu_img_restore(spu_context* c, int32_t i) { c->image_id = i; }
static void never(const char* w) { printf("unexpected call: %s\n", w); exit(2); }
void spu_halt(spu_context* c) { (void)c; never("halt"); }
void spu_indirect_branch(spu_context* c) { (void)c; never("indirect branch"); }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; never("wrch"); }
u128 spu_rdch(spu_context* c, uint32_t ch) { u128 r = {0}; (void)c; (void)ch; never("rdch"); return r; }
u128 spu_rchcnt(spu_context* c, uint32_t ch) { u128 r = {0}; (void)c; (void)ch; never("rchcnt"); return r; }
void spu_stop(spu_context* c, uint32_t code) { (void)c; (void)code; never("stop"); }
void spu_register_function(uint32_t a, void (*f)(spu_context*)) { (void)a; (void)f; }
void spu_ls_watch_slow(uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)a; (void)w; (void)p; (void)pc; (void)lr; }
static uint64_t S = 88172645463325252ull;
static uint32_t rnd(void) { S ^= S << 13; S ^= S >> 7; S ^= S << 17; return (uint32_t)(S >> 16); }
static uint32_t flt(int wild) {
    if (wild && !(rnd() % 40)) { static const uint32_t odd[] = { 0, 0x80000000u, 1, 0x7F800000u, 0xFFC00000u, 0x7F7FFFFFu, 0x00800000u, 0x807FFFFFu };
                                 return odd[rnd() & 7]; }
    return (rnd() & 0x807FFFFFu) | ((wild ? 90 + rnd() % 90 : 117 + rnd() % 14) << 23);
}
static void put(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static void reg(spu_context* c, int r, uint32_t v) { for (int i = 0; i < 4; i++) c->gpr[r]._u32[i] = v; }
int main(void) {
    static spu_context a, b, o;
    static uint8_t la[SPU_LS_MASK + 1 + 64], lb[SPU_LS_MASK + 1 + 64];
    long done = 0, bad = 0;
    for (int t = 0; t < 3000; t++) {
        const int bones = 1 + t % 3, wild = t & 1;
        spu_context_init(&a, 0);
        uint8_t* ls = a.ls;
        const uint32_t sp = 0x30000 - 16 * (rnd() % 64);
        for (uint32_t i = 0; i < SPU_LS_MASK + 1; i += 4) put(ls + i, flt(wild));
        for (int r = 0; r < 128; r++) for (int i = 0; i < 4; i++) a.gpr[r]._u32[i] = rnd();
        const uint32_t in = 4 * (rnd() % 159), out = 3 * (rnd() % 255);
        uint32_t room = (640 - in) / 4, r2 = (768 - out) / 3; if (r2 < room) room = r2;
        const uint32_t n = 1 + rnd() % room, at = bones == 1 ? 0 : rnd() % 500;
        reg(&a, 1, sp); reg(&a, 83, at); reg(&a, 81, 0x1000); reg(&a, 88, sp + 80); reg(&a, 87, sp + 128); reg(&a, 107, sp + 112);
        put(ls + sp + 0x90, in); put(ls + sp + 0x20, out);
        g_spu_direct = 0;                      /* a lifted function returns where it would go on */
        reg(&a, 86, at + n); reg(&a, 108, at + n); reg(&a, 102, at + n);
        if (bones == 1) {                      /* the pointers 0xC60 sets up */
            static const int p[][2] = {{116,144},{98,432},{96,416},{97,400},{95,384},{117,448},{114,64},{113,48},{115,96},{93,464},
                                       {94,480},{112,528},{92,320},{91,304},{89,288},{90,272}};
            for (unsigned i = 0; i < sizeof p / sizeof *p; i++) reg(&a, p[i][0], sp + p[i][1]);
            reg(&a, 80, sp + 32 + 512); reg(&a, 82, 23088);
        } else if (bones == 2) spujob_eboot_46BB80_spu_func_00000E74(&a);
        else spujob_eboot_46BB80_spu_func_000010AC(&a);
        o = a; memcpy(la, ls, SPU_LS_MASK + 1);
        for (int k = 0; k < 2; k++) {
            g_spu_trampoline_fn = 0;
            g_spu_skin_host = k; a = o; if (a.ls != ls) abort(); memcpy(ls, la, SPU_LS_MASK + 1);
            if (bones == 1) spujob_eboot_46BB80_spu_func_00000D58(&a);
            else if (bones == 2) spujob_eboot_46BB80_spu_func_00000EF0(&a);
            else spujob_eboot_46BB80_spu_func_00001138(&a);
            if (!k) { b = a; memcpy(lb, ls, SPU_LS_MASK + 1); }
        }
        int e = memcmp(lb, ls, SPU_LS_MASK + 1) || memcmp(a.gpr, b.gpr, sizeof a.gpr) || a.gpr[83]._u32[0] != at + n;
        if (e && bad++ < 5) {
            uint32_t i = 0; while (i < SPU_LS_MASK && lb[i] == ls[i]) i++;
            int r = 0; while (r < 127 && !memcmp(&a.gpr[r], &b.gpr[r], 16)) r++;
            printf("case %d bones %d n %u: first byte sp+0x%X, register %d, r83 %u want %u\n", t, bones, n, i - sp, r, a.gpr[83]._u32[0], at + n);
        }
        done += n;
    }
    printf("%ld vertices, %ld of 3000 cases differ\n", done, bad);
    return bad != 0;
}
