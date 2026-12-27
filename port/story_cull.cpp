/* Story EBOOT: what the camera sees. func_002A7098 walks a tree of areas (a sphere each, 0x20 bytes) against the six planes
 * of the view, tests the objects of those partly inside, and calls the engine back for each it keeps. It was a fifth of the
 * game thread in the first temple boss; this is the same walk in plain C, decision for decision.
 * CULL_CHECK=1 (a build with -DCULL_ORIG=<file>, made by scripts/cull_orig.py): the lifted one runs too, and both
 * must call back the same objects with the same arguments. */
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "ppu_recomp.h"
extern "C" void ps3_indirect_call(ppu_context* ctx);
void func_002C8488(ppu_context* ctx);     /* a sphere against the planes one by one: which ones cut it */
void func_002E080C(ppu_context* ctx);
#define PLANES 0x013172D0u
static const uint32_t TOC = 0x0051E370u;
static inline float rdf(uint32_t a) { const uint32_t v = vm_read32(a); float f; memcpy(&f, &v, 4); return f; }
/* rounded once, as vmaddfp and fmadds do */
#if defined(__aarch64__)
static inline float mad(float a, float b, float c) { return __builtin_fmaf(a, b, c); }
#else
static inline float mad(float a, float b, float c) { return (float)((double)a * b + c); }
#endif

struct View { float x[6], y[6], z[6], w[6]; };
struct Call { uint32_t r[8], at; };
static std::vector<Call>* s_dry;           /* CULL_CHECK: note the calls instead of making them */

/* 0 outside, 1 inside, 2 cut by a plane */
static int sphere(const View& v, uint32_t p)
{
    const float x = rdf(p), y = rdf(p + 4), z = rdf(p + 8), r = rdf(p + 12);
    float d[6];
    for (int i = 0; i < 6; i++) d[i] = mad(z, v.z[i], mad(y, v.y[i], mad(x, v.x[i], 0.0f))) + v.w[i];
    const float a = d[2] >= d[3] ? d[3] : d[2], b = d[4] >= d[5] ? d[5] : d[4], c = d[0] >= d[1] ? d[1] : d[0];
    if (!(a >= -r) || !(b >= -r) || !(c >= -r)) return 0;
    return a >= r && b >= r && c >= r ? 1 : 2;
}
/* func_00111C70: is this object switched on? */
static int shown(uint32_t id)
{
    const uint32_t S = 0x01330A80u;
    if (vm_read32(S + 0xF8) && vm_read32(S + 0xB4) < 0x14u) return 1;
    if (!vm_read32(S + 0x94) || !vm_read32(S + 0xF0) || vm_read32(S + 0xAC) == 0xFFFFFFFFu) return 1;
    return (vm_read32(vm_read32(S + 0xB0) + ((id >> 3) & 0x1FFFFFFCu)) >> (id & 31)) & 1;
}
/* The precomputed visibility of the place the camera is in: a bit for each area. */
static uint32_t pvs_row(void)
{
    const uint32_t T = 0x0137B730u;
    return vm_read32(0x0137B750u + vm_read32(T + 0x608) * 48u) + ((uint32_t)vm_read16(T + 0x60C) << 7);
}
static inline int pvs_bit(uint32_t row, uint32_t id) { return (vm_read8(row + (id >> 3)) >> (id & 7)) & 1; }
static int pvs_one(uint32_t id)                       /* func_002A5AB8 */
{
    if (vm_read32(0x0137BDB0u)) return 1;
    if (vm_read32(0x010D4D5Cu)) return 0;
    return id == 0xFFFF || pvs_bit(pvs_row(), id);
}
static int pvs_list(uint32_t l)                       /* func_002A5B68 */
{
    if (!l || vm_read32(0x0137BDB0u)) return 1;
    if (vm_read32(0x010D4D5Cu)) return 0;
    uint32_t id = vm_read16(l); if (id == 0xFFFF) return 1;
    const uint32_t row = pvs_row();
    for (; id != 0xFFFF; id = vm_read16(l += 2)) if (pvs_bit(row, id)) return 1;
    return 0;
}
static int wanted(uint32_t o)
{
    if (!shown(vm_read16(o + 0x44))) return 0;
    if (vm_read32(0x010D4D60u) && pvs_one(vm_read16(o + 0x46))) return 1;
    return !vm_read32(0x010D4D60u) && pvs_list(vm_read32(o + 0x30));
}
/* An object with a box: only the planes its sphere is cut by matter. */
static int box(ppu_context* ctx, uint32_t o)
{
    const uint32_t out = (uint32_t)ctx->gpr[1] + 0x70;
    ctx->gpr[3] = o; ctx->gpr[5] = PLANES; ctx->gpr[6] = out; ctx->fpr[1] = rdf(o + 0xC); ctx->lr = 0x002A7638; func_002C8488(ctx);
    const int in = (int)(uint32_t)ctx->gpr[3]; uint32_t cut = vm_read32(out);
    if (in != 2 || !(cut >> 31)) return in;
    cut &= 0x7FFFFFFFu;
    for (uint32_t i = vm_read32(0x010D5218u) ? 1 : 2; cut; i++) {
        if (i > 31) break;
        if (!(cut >> i & 1)) continue;
        const uint32_t p = PLANES + i * 16; const float a = rdf(p), b = rdf(p + 4), c = rdf(p + 8);
        const float d = mad(rdf(o + 0x18), c, mad(rdf(o + 0x10), a, rdf(o + 0x14) * b)) + rdf(p + 12);
        const float r = mad(rdf(o + 0x28), fabsf(c), mad(rdf(o + 0x20), fabsf(a), rdf(o + 0x24) * fabsf(b)));
        if (!(fabsf(d) < r)) return 0;
        cut &= ~(1u << i);
    }
    return 2;
}
static void call(ppu_context* ctx, uint32_t opd, uint32_t lr)
{
    if (s_dry) { Call c; for (int i = 0; i < 8; i++) c.r[i] = (uint32_t)ctx->gpr[3 + i]; c.at = lr; s_dry->push_back(c); return; }
    vm_write64((uint32_t)ctx->gpr[1] + 0x28, TOC);
    ctx->ctr = vm_read32(opd); ctx->gpr[2] = vm_read32(opd + 4); ctx->lr = lr; ps3_indirect_call(ctx);
    while (__builtin_expect(ctx->trampoline != 0, 0)) { void (*f)(void*) = ctx->trampoline; ctx->trampoline = 0; f((void*)ctx); }
    ctx->gpr[2] = TOC;
}
static void keep(ppu_context* ctx, uint32_t o, int in, uint32_t eye, int whole)
{
    const uint32_t m = vm_read32(o + 0x34), list = vm_read32(o + 0x30);
    if (m) {
        ctx->gpr[3] = m; ctx->gpr[4] = eye; ctx->gpr[5] = 0; ctx->lr = whole ? 0x002A7300 : 0x002A7744; func_002E080C(ctx);
        const uint32_t opd = vm_read32(0x00644890u);
        ctx->gpr[6] = ctx->gpr[3]; ctx->gpr[3] = vm_read32(0x00644898u); ctx->gpr[4] = m; ctx->gpr[5] = (uint32_t)in;
        ctx->gpr[7] = o; ctx->gpr[8] = list; ctx->gpr[9] = o; ctx->gpr[10] = opd;
        call(ctx, opd, whole ? 0x002A7340 : 0x002A7784);
    } else if (const uint32_t a = vm_read32(o + 0x40)) {
        ctx->gpr[3] = vm_read32(0x00644898u); ctx->gpr[4] = a; ctx->gpr[5] = o; ctx->gpr[6] = (uint32_t)in; ctx->gpr[7] = vm_read32(a) + 4;
        ctx->gpr[8] = (uint32_t)ctx->gpr[1] + (whole ? 0x74 : 0x8C); ctx->gpr[9] = o; ctx->gpr[10] = list;
        call(ctx, vm_read32(0x00644894u), whole ? 0x002A739C : 0x002A77DC);
    }
}
static void walk(ppu_context* ctx, const View& v, uint32_t node, uint32_t eye)
{
    const int in = sphere(v, node); if (!in) return;
    const uint32_t kids = vm_read16(node + 0x1A), sp = (uint32_t)ctx->gpr[1];
    vm_write64(sp - 0x110, sp); ctx->gpr[1] = sp - 0x110;      /* the frame the callbacks find below theirs */
    if (in == 2 && kids) for (uint32_t k = 0, c = vm_read32(node + 0x14); k < kids; k++) walk(ctx, v, c + k * 0x20, eye);
    else for (uint32_t k = 0, n = vm_read16(node + 0x18), l = vm_read32(node + 0x10); k < n; k++) {
        const uint32_t o = vm_read32(l + k * 4); if (!wanted(o)) continue;
        const int t = in == 1 ? 1 : vm_read32(o + 0x2C) ? box(ctx, o) : sphere(v, o);
        if (t) keep(ctx, o, t, eye, in == 1);
    }
    ctx->gpr[1] = sp;
}
static void cull(ppu_context* ctx)
{
    View v; const uint64_t lr = ctx->lr; const uint32_t sp = (uint32_t)ctx->gpr[1], node = (uint32_t)ctx->gpr[3];
    for (int i = 0; i < 6; i++) { const uint32_t p = PLANES + i * 16; v.x[i] = rdf(p); v.y[i] = rdf(p + 4); v.z[i] = rdf(p + 8); v.w[i] = rdf(p + 12); }
    vm_write64(sp + 0x10, lr);
    walk(ctx, v, node, vm_read32(0x0137B730u + 0x604) + 4);
    ctx->lr = lr;
}

#ifdef CULL_ORIG
static std::vector<Call> s_seen; static bool s_mute;
static void rec_call(ppu_context* ctx) { Call c; for (int i = 0; i < 8; i++) c.r[i] = (uint32_t)ctx->gpr[3 + i]; c.at = (uint32_t)ctx->lr; s_seen.push_back(c); if (!s_mute) ps3_indirect_call(ctx); }
#include CULL_ORIG
static int cull_check(ppu_context* ctx)
{
    static int on = -1; if (on < 0) on = getenv("CULL_CHECK") ? 1 : getenv("CULL_LIFTED") ? 2 : 0;
    if (!on) return 0;
    if (getenv("CULL_TIME")) {                                    /* CULL_TIME=1: both without the callbacks, timed */
        using clk = std::chrono::steady_clock; static double a, b; static unsigned k; static std::vector<Call> w; w.clear(); s_seen.clear();
        ppu_context c = *ctx; auto t0 = clk::now(); s_dry = &w; cull(&c); s_dry = nullptr; auto t1 = clk::now();
        c = *ctx; s_mute = true; cull_orig(&c); s_mute = false; auto t2 = clk::now();
        a += std::chrono::duration<double, std::micro>(t1 - t0).count(); b += std::chrono::duration<double, std::micro>(t2 - t1).count();
        if (++k % 1000 == 0) { fprintf(stderr, "[cull] a walk: %.1f us, lifted %.1f us\n", a / 1000, b / 1000); a = b = 0; }
        cull(ctx); return 1;
    }
    if (on == 2) { s_seen.clear(); cull_orig(ctx); return 1; }     /* CULL_LIFTED=1: the lifted one only, to time it */
    static unsigned n, bad, calls; static std::vector<Call> want; want.clear(); s_seen.clear();
    ppu_context c = *ctx; s_dry = &want; cull(&c); s_dry = nullptr;
    cull_orig(ctx);
    int d = want.size() != s_seen.size() ? 100 : 0;
    for (size_t i = 0; i < want.size() && !d; i++) for (int k = 0; k < 8 && !d; k++) if (want[i].r[k] != s_seen[i].r[k] || want[i].at != s_seen[i].at) d = k + 1;
    calls += (unsigned)s_seen.size();
    if (d && bad++ < 20) fprintf(stderr, "[cull] differs %d: %zu objects, %zu expected\n", d, s_seen.size(), want.size());
    if (++n % 2000 == 0) fprintf(stderr, "[cull] %u walks, %u objects, %u walks differ\n", n, calls, bad);
    return 1;
}
#else
static int cull_check(ppu_context*) { return 0; }
#endif
void func_002A7098(ppu_context* ctx)
{
    if (cull_check(ctx)) return;
    cull(ctx);
}
