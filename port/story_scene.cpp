/* Story EBOOT: the engine's one way to an indexed draw (func_002D37E8 -> cellGcm's SetDrawIndexArray). */
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include "ppu_recomp.h"
extern "C" int g_frame_dump;
void func_002D37E8(ppu_context* ctx)
{
    if (__builtin_expect(g_frame_dump >= 2, 0)) {   /* FRAME_DUMP: who draws */
        static FILE* f = fopen("bt.txt", "w");
        const uint32_t cb = vm_read32(0x0130u * 65536u - 0xE40);
        fprintf(f, "%X %X %X %X %X %X @%X :", (unsigned)ctx->gpr[3], (unsigned)ctx->gpr[4], (unsigned)ctx->gpr[5], (unsigned)ctx->gpr[6], (unsigned)ctx->gpr[7], (unsigned)ctx->gpr[8], vm_read32(cb + 8));
        fprintf(f, " %X", (unsigned)ctx->lr);
        uint32_t sp = vm_read64((uint32_t)ctx->gpr[1]);
        for (int i = 0; i < 9 && sp > 0x10000; i++) { fprintf(f, " %X", (unsigned)vm_read64(sp + 0x10)); sp = (uint32_t)vm_read64(sp); }
        fputc('\n', f); fflush(f);
    }
    /* the wrapper as it was */
    vm_write64(ctx->gpr[1] - 0x70, ctx->gpr[1]); ctx->gpr[1] -= 0x70;
    vm_write64(ctx->gpr[1] + 0x80, ctx->lr);
    const uint64_t prim = ctx->gpr[3] & 0xFF, a4 = ctx->gpr[4], a5 = ctx->gpr[5] & 0xFF, a6 = ctx->gpr[6] & 0xFF, a7 = ctx->gpr[7];
    ctx->gpr[3] = vm_read32(0x012FF1C0u); ctx->gpr[4] = prim; ctx->gpr[5] = a4; ctx->gpr[6] = a5; ctx->gpr[7] = a6; ctx->gpr[8] = a7;
    ctx->lr = 0x002D381C; func_003E156C(ctx);
    ctx->lr = ctx->gpr[0] = vm_read64(ctx->gpr[1] + 0x80);
    ctx->gpr[1] += 0x70;
}

extern "C" void ps3_indirect_call(ppu_context* ctx);

#define DRAIN_TRAMPOLINE(ctx) do { \
    while (__builtin_expect((ctx)->trampoline != 0, 0)) { \
        void(*_tf)(void*) = (ctx)->trampoline; \
        (ctx)->trampoline = 0; \
        _tf((void*)(ctx)); \
    } \
} while(0)
void func_002E2430(ppu_context* ctx);
#define CALL(f) do { f(ctx); } while (0)
static FILE* s_items;
static void item_log(uint32_t it)
{
    if (g_frame_dump < 2) return;
    if (!s_items) s_items = fopen("items.txt", "w");
    const uint32_t mesh = vm_read32(it + 8), rec = vm_read32(mesh), inst = vm_read32(it + 0x4C);
    for (int i = 0; i < 0x60; i += 4) fprintf(s_items, "%X ", vm_read32(it + i));
    fprintf(s_items, "| ");  for (int i = 0; i < 0x20; i += 4) fprintf(s_items, "%X ", vm_read32(mesh + i));
    fprintf(s_items, "| ");  for (int i = 0; i < 0x20; i += 4) fprintf(s_items, "%X ", vm_read32(rec + i));
    fprintf(s_items, "| ");  if (inst) for (int i = 0; i < 0x100; i += 4) fprintf(s_items, "%X ", vm_read32(inst + i));
    fprintf(s_items, "| %X\n", vm_read32(vm_read32(0x012FF1C0u) + 8));
}

/* ---- Followers: items that differ from the one before in the mesh and the wind's phase only ---- */
static inline float rdf(uint32_t a) { const uint32_t v = vm_read32(a); float f; __builtin_memcpy(&f, &v, 4); return f; }
static inline uint32_t fbits(float f) { uint32_t v; __builtin_memcpy(&v, &f, 4); return v; }
static int windy(uint32_t t) { return t == 0x29 || t == 0x2C || t == 0x2D || t == 0x47 || t == 0x48; }
static uint32_t scene_phase(uint32_t it) { const uint32_t p = vm_read32(it + 0x2C); return fbits((float)((float)(rdf(0x010D5284u) + rdf(p)) + rdf(p + 8))); }
static int scene_follows(uint32_t a, uint32_t b)
{
    static const uint8_t same[] = { 0x04, 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0x5C };
    for (uint8_t o : same) if (vm_read32(a + o) != vm_read32(b + o)) return o;
    const uint32_t ma = vm_read32(a + 8), mb = vm_read32(b + 8);
    if (vm_read32(ma + 4) != vm_read32(mb + 4)) return 0x104; if (vm_read32(ma + 8) != vm_read32(mb + 8)) return 0x108;
    if (vm_read32(ma + 0xC) != vm_read32(mb + 0xC)) return 0x10C;
    const uint32_t ra = vm_read32(ma), rb = vm_read32(mb), xa = vm_read32(ra + 0x18), xb = vm_read32(rb + 0x18);
    if (vm_read32(ra + 8) != vm_read32(rb + 8)) return 0x208; if (vm_read32(xa) != vm_read32(xb)) return 0x300;
    const uint32_t w = vm_read32(b + 0x50);
    if (w && (vm_read16(w + 0x10) & 1) && vm_read32(w + 0x20)) return 0x400;
    return 0;
}
/* SCENE_CHECK=1: the engine draws each predicted follower too, and its commands must be the ones predicted. */
struct Regs { uint32_t r[0x800]; uint32_t c[512][4]; uint32_t idx, first, touched[64], nt, at, was, now; int odd; };
static Regs s_chk;
static int chk_walk(uint32_t from, uint32_t to)
{
    s_chk.nt = 0; s_chk.idx = 0; s_chk.odd = 0; s_chk.first = ~0u;
    if (to <= from || to - from > 0x4000) return 0;
    for (uint32_t p = from; p < to; ) {
        const uint32_t h = vm_read32(p); p += 4;
        if (!h) continue;
        if (h & 0xA0030003u) return 0;
        const uint32_t n = (h >> 18) & 0x7FF, m = (h & 0x1FFC) >> 2, ni = h >> 30 & 1;
        if (m == 0x1EFC >> 2) { const uint32_t lo = vm_read32(p); for (uint32_t i = 1; i < n; i++) { uint32_t* c = &s_chk.c[(lo + (i - 1) / 4) & 511][(i - 1) & 3]; const uint32_t v = vm_read32(p + i * 4); if (lo + (i - 1) / 4 != 181 && *c != v) { s_chk.odd = 0x1EFC; s_chk.at = lo + (i - 1) / 4; s_chk.was = *c; s_chk.now = v; } *c = v; } }
        else for (uint32_t i = 0; i < n; i++) { const uint32_t v = vm_read32(p + i * 4), k = m + (ni ? 0 : i);
            if (k == 0x1824 >> 2) { if (s_chk.first == ~0u) s_chk.first = v & 0xFFFFFF; else if ((v & 0xFFFFFF) != s_chk.first + s_chk.idx) s_chk.odd = 0x1824; s_chk.idx += (v >> 24) + 1; }
            else if (k == 0x1808 >> 2 || k == 0x1710 >> 2 || k == 0x1714 >> 2) {}
            else { if (s_chk.nt < 64) s_chk.touched[s_chk.nt++] = k; s_chk.r[k] = v; } }
        p += n * 4;
    }
    return 1;
}
/* Setting a material up can leave constant 153 (its texture coordinates' scale) cleared; the next item
 * of the material sets it again. That one is no follower yet. */
static int scene_resends(uint32_t from, uint32_t to)
{
    int n = 0;
    if (to <= from || to - from > 0x4000) return 1;
    for (uint32_t p = from; p < to; ) { const uint32_t h = vm_read32(p); if (!h) { p += 4; continue; } if (h & 0xA0030003u) return 1;
        if (h == 0x00141EFCu && vm_read32(p + 4) == 153) n = !(vm_read32(p + 16) | vm_read32(p + 20)); p += 4 + ((h >> 18) & 0x7FF) * 4; }
    return n;
}
static unsigned s_ok, s_bad, s_heads, s_why[0x500];
static void scene_check(ppu_context* ctx, uint32_t prev, uint32_t it)
{
    static uint32_t head_vb; static int have, resend; const uint32_t mat = vm_read32(it + 0x18);
    const uint32_t gc = vm_read32(0x012FF1C0u), rec = vm_read32(vm_read32(it + 8)), vb = vm_read32(rec + 0x10);
    const int why = prev ? scene_follows(prev, it) : 0x4FF, pred = !why && have && !resend;
    if (why) s_why[why]++;
    const uint32_t phase = scene_phase(it), wind = windy(vm_read32(vm_read32(it + 0x18) + 0xC0));
    static uint32_t before[0x800], cb[4]; if (pred) { __builtin_memcpy(before, s_chk.r, sizeof before); __builtin_memcpy(cb, s_chk.c[181], 16); }
    const uint32_t from = vm_read32(gc + 8);
    ctx->gpr[3] = it; ctx->lr = 0x002E2B60; func_002E2430(ctx);
    const uint32_t to = vm_read32(gc + 8);
    const int parsed = chk_walk(from, to);
    if (pred && parsed) {
        int bad = s_chk.odd; uint32_t det = bad == 0x1EFC ? s_chk.at : 0; if (bad && s_bad < 30) fprintf(stderr, "[scene] c%u %X -> %X, layer items %X\n", s_chk.at, s_chk.was, s_chk.now, vm_read32(it + 0x34));
        const uint32_t ni = vm_read16(rec), ib = vm_read32(vm_read32(rec + 0x18) + 0x14);
        for (uint32_t i = 0; i < s_chk.nt && !bad; i++) {
            const uint32_t k = s_chk.touched[i], v = s_chk.r[k];
            if (k >= 0x1680 / 4 && k < 0x16C0 / 4) { if (v != before[k] + (vb - head_vb)) { bad = 1; det = k; } }
            else if (k == 0x181C / 4) { if (v != (ib & 0x0FFFFFFF)) { bad = 2; det = v ^ ib; } }
            else if (v != before[k]) { bad = 3; det = k * 4; }
        }
        if (!bad && s_chk.idx != ni) bad = 4, det = s_chk.idx;
        if (!bad && wind && s_chk.c[181][0] != phase) bad = 5, det = phase ^ s_chk.c[181][0];
        for (int i = 1; i < 4 && !bad; i++) if (s_chk.c[181][i] != (wind ? vm_read32(mat + 0x30 + i * 4) : cb[i])) bad = 6, det = i;
        if (!bad && !wind && s_chk.c[181][0] != cb[0]) bad = 7;
        if (bad) { if (s_bad++ < 30) fprintf(stderr, "[scene] item %X after %X: differs %X (%X)\n", it, prev, bad, det); } else s_ok++;
    } else s_heads++;
    resend = scene_resends(from, to);
    if (parsed) { have = s_chk.nt > 0 && s_chk.idx; head_vb = vb; } else have = 0;
    if ((s_ok + s_bad + s_heads) % 200000 == 0) {
        fprintf(stderr, "[scene] %u followers as predicted, %u not, %u drawn whole; why:", s_ok, s_bad, s_heads);
        for (int i = 0; i < 0x500; i++) if (s_why[i] > 500) fprintf(stderr, " %X:%u", i, s_why[i]); fputc('\n', stderr); fflush(stderr); }
}

/* A row: followers go into the engine's command buffer as one command of ours (rsx_scene_run), five words each,
 * in place of some forty and all the work of making them. SCENE_ROWS=0: every item the engine's own way. */
extern "C" int rsx_scene_ok(void);
static struct { uint32_t at, n, mat, wind; } s_row;       /* at: the header's place; 0: none open */
static uint32_t s_head_vb;
static void row_close(void)
{
    if (!s_row.at) return;
    const uint32_t gc = vm_read32(0x012FF1C0u), words = 6 + s_row.n * 5, last = s_row.at + 4 + (words - 5) * 4;
    vm_write32(s_row.at, 0x40000000u | words << 18 | 0x1FFCu); vm_write32(s_row.at + 4, words);
    if (s_row.wind) { vm_write32(0x01380970u + 181 * 16, vm_read32(last + 16)); for (int k = 1; k < 4; k++) vm_write32(0x01380970u + 181 * 16 + k * 4, vm_read32(s_row.mat + 0x30 + k * 4)); }
    vm_write32(gc + 8, s_row.at + 4 + words * 4);
    s_row.at = 0;
}
static int row_add(uint32_t it)
{
    const uint32_t gc = vm_read32(0x012FF1C0u), end = vm_read32(gc + 4), rec = vm_read32(vm_read32(it + 8)), x = vm_read32(rec + 0x18), vb = vm_read32(rec + 0x10);
    if (vm_read32(x) & 0xFF) return 0;                    /* not in local memory */
    if (!s_row.at) {
        const uint32_t cur = vm_read32(gc + 8);
        if (cur + (7 + 5) * 4 > end) return 0;
        const uint32_t mat = vm_read32(it + 0x18), wind = windy(vm_read32(mat + 0xC0));
        s_row = { cur, 0, mat, wind };
        vm_write32(cur + 8, wind); for (int k = 1; k < 4; k++) vm_write32(cur + 8 + k * 4, vm_read32(mat + 0x30 + k * 4));
        vm_write32(cur + 24, s_head_vb);
    }
    const uint32_t p = s_row.at + 28 + s_row.n * 20;
    if (p + 20 > end || s_row.n >= 400) return 0;
    vm_write32(p, rec); vm_write32(p + 4, vb); vm_write32(p + 8, vm_read32(x + 0x14) & 0x0FFFFFFFu); vm_write32(p + 12, vm_read16(rec)); vm_write32(p + 16, s_row.wind ? scene_phase(it) : 0);
    s_row.n++; s_head_vb = vb;
    return 1;
}
/* Can the next items follow the one whose commands these are? One draw, of triangles, and nothing left to be sent again. */
static int row_head(uint32_t from, uint32_t to)
{
    if (scene_resends(from, to)) return 0;
    int draws = 0;
    for (uint32_t p = from; p < to; ) { const uint32_t h = vm_read32(p); p += 4; if (!h) continue; const uint32_t n = (h >> 18) & 0x7FF;
        if ((h & 0x1FFC) == 0x1808 && n && vm_read32(p)) { if (vm_read32(p) != 5) return 0; draws++; } p += n * 4; }
    return draws == 1;
}

/* func_002E2A1C(layer): draws the lists of render items of one layer (0..8), nearest thing to a scene the engine has.
 * A set of buckets (chained by +0x144's neighbours) for each, a chain of items in each bucket. */
void func_002E2A1C(ppu_context* ctx)
{
    const uint32_t layer = (uint32_t)ctx->gpr[3], toc = (uint32_t)ctx->gpr[2];
    if (layer >= 9) return;
    const uint32_t sp = (uint32_t)ctx->gpr[1], fr = sp - 0xF0; const uint64_t lr = ctx->lr;
    vm_write64(fr, sp); vm_write64(sp + 0x10, lr); ctx->gpr[1] = fr;
    const uint32_t S = 0x01381610u, head = S + layer * 12;
    uint32_t left = vm_read32(S + 0x70), sets = vm_read32(S + 0x6C), set = vm_read32(head);
    const int second = layer == 1 || layer == 2;
    const uint32_t again = 0x01381688u + layer * 4;
    static int chk = -1; if (chk < 0) chk = getenv("SCENE_CHECK") ? 1 : 0;
    static int rows = -1; if (rows < 0) { const char* e = getenv("SCENE_ROWS"); rows = !(e && *e == '0') && !chk; }
    const int row = rows && !g_frame_dump && rsx_scene_ok();
    uint32_t prev = 0; int open = 0;
    while (set) {
        sets--;
        uint32_t n = vm_read32(set + 0x144);
        const uint32_t b = set + vm_read32(0x01173EE4u) * 0x6Cu + layer * 12;
        uint32_t it = vm_read32(b); const uint32_t nset = vm_read32(b + 8);
        while (it) {
            const uint32_t next = vm_read32(it), cb = vm_read32(0x008D8178u);
            if (cb) { row_close(); prev = 0; ctx->gpr[3] = it; ctx->gpr[4] = layer; ctx->ctr = vm_read32(cb); ctx->gpr[2] = vm_read32(cb + 4); ctx->lr = 0x002E2B40; ps3_indirect_call(ctx); DRAIN_TRAMPOLINE(ctx); ctx->gpr[2] = toc; }
            if (vm_read32(it + 0x54) || !second) {
                item_log(it);
                if (chk) scene_check(ctx, prev, it);
                else if (row && prev && open && !scene_follows(prev, it) && row_add(it)) {}
                else { row_close(); const uint32_t gc = vm_read32(0x012FF1C0u), from = vm_read32(gc + 8); ctx->gpr[3] = it; ctx->lr = 0x002E2B60; func_002E2430(ctx);
                       if (row) { open = row_head(from, vm_read32(gc + 8)); s_head_vb = vm_read32(vm_read32(vm_read32(it + 8)) + 0x10); } }
                prev = it;
            } else { row_close(); prev = 0; }
            if (second && vm_read32(it + 0x58)) { vm_write32(it, vm_read32(again)); vm_write32(again, it); }
            it = next; left--; n--;
        }
        vm_write32(b + 4, 0); vm_write32(set + 0x144, n); vm_write32(b, 0); set = nset;
    }
    row_close();
    vm_write32(S + 0x6C, sets); vm_write32(S + 0x70, left); vm_write32(head + 4, 0); vm_write32(head + 8, 0); vm_write32(head, 0);
    ctx->gpr[1] = sp; ctx->lr = lr;
}
