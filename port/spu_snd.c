/* spu_snd.c: the hottest loops of Story's sound engine, written for the Switch's processor.
 *
 * The engine is an SPU program (jobmod_9936a9a1c359). Lifted, half its time goes into a handful of
 * small loops whose arithmetic is a third or less of what is executed: the rest is SPU addressing,
 * shuffles and registers that do not fit. These are the same loops with the same operations in the
 * same order, on the same local store, so the results are the same bits: the thread runs with
 * round-toward-zero and flush-to-zero like an SPU (SPU_FLOAT_INRANGE in spu_helpers.h).
 * scripts/spu_snd_hook.py puts the calls in, Switch builds only.
 *
 * Every function takes the SPU's argument registers and returns 1, or 0 with nothing changed for
 * arguments it does not cover (the lifted code runs then).
 * NATIVE_SND=0: the lifted code. SND_CHECK=1: run both and compare the whole local store. */
#ifdef __SWITCH__
#include <arm_neon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_snd.h"

#define LS 0x40000u
#define R(n) (ctx->gpr[n]._u32[0])
static inline float32x4_t ld(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
static inline void st(uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
static inline float32x4_t bits(uint32_t v) { return vreinterpretq_f32_u32(vdupq_n_u32(v)); }
static inline float32x4_t reg(const spu_context* ctx, int n) { return vreinterpretq_f32_u32(vld1q_u32(ctx->gpr[n]._u32)); }
static inline float32x4_t splat(const spu_context* ctx, int n) { return bits(R(n)); }
/* a range of whole quadwords inside the local store */
static inline int in(uint32_t a, uint32_t n) { return !(a & 15) && a < LS && n <= LS - a; }
/* an output that an input overlaps without being the same one: the order of loads and stores matters */
static inline int clash(uint32_t o, uint32_t no, uint32_t i, uint32_t ni) { return o < i + ni && i < o + no; }

/* dst += src * gain, the gain rising by a step a sample. r3 src, r4 dst, r5 samples, r6 gain, r7 step;
 * returns the gain after them: callers begin the next ramp there */
static int k_19300(spu_context* ctx, uint32_t t)
{
    const uint32_t s = R(3), d = R(4), n = R(5);
    if (!s || !d || (!(R(6) & 0x7F800000u) && !(R(7) & 0x7F800000u))) {
        vst1q_u32(ctx->gpr[3]._u32, vreinterpretq_u32_f32(vfmaq_f32(splat(ctx, 6), splat(ctx, 7), ld(ctx->ls + t)))); return 1; }
    if (!n || (n & 15) || n > 0x10000 || !in(s, 4 * n) || !in(d, 4 * n) || (s != d && clash(d, 4 * n, s, 4 * n))) return 0;
    uint8_t* const ls = ctx->ls; const uint8_t* p = ls + s; uint8_t* q = ls + d;
    const float32x4_t g = splat(ctx, 6), dg = splat(ctx, 7), up = vmulq_f32(bits(0x41800000u), dg);
    float32x4_t g0 = vfmaq_f32(g, dg, ld(ls + t)), g1 = vfmaq_f32(g, ld(ls + t + 16), dg), g2 = vfmaq_f32(g, ld(ls + t + 32), dg), g3 = vfmaq_f32(g, ld(ls + t + 48), dg);
    for (uint32_t i = 0; i < n; i += 16, p += 64, q += 64) {
        const float32x4_t a = vfmaq_f32(ld(q), ld(p), g0), b = vfmaq_f32(ld(q + 16), ld(p + 16), g1), c = vfmaq_f32(ld(q + 32), ld(p + 32), g2), e = vfmaq_f32(ld(q + 48), ld(p + 48), g3);
        st(q, a); st(q + 16, b); st(q + 32, c); st(q + 48, e);
        g0 = vaddq_f32(g0, up); g1 = vaddq_f32(g1, up); g2 = vaddq_f32(g2, up); g3 = vaddq_f32(g3, up); }
    vst1q_u32(ctx->gpr[3]._u32, vreinterpretq_u32_f32(g0));
    return 1;
}
/* 4 channels (0: silence) into one stream of 4-channel samples, its quads 16 << r9 bytes apart (the
 * places between belong to other channels). r3..r6 in, r7 out, r8 samples */
static inline uint32x4_t lo2(uint32x4_t a, uint32x4_t b) { return vreinterpretq_u32_u64(vzip1q_u64(vreinterpretq_u64_u32(a), vreinterpretq_u64_u32(b))); }
static inline uint32x4_t hi2(uint32x4_t a, uint32x4_t b) { return vreinterpretq_u32_u64(vzip2q_u64(vreinterpretq_u64_u32(a), vreinterpretq_u64_u32(b))); }
#define Q(p) ((uint32_t*)(void*)(p))
static int k_1F000(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t o = R(7), n = R(8) & ~3u, sh = R(9), gap = 16u << (sh & 7);
    if (sh > 4 || !n || n > 0x4000 || !in(o, n * gap)) return 0;
    const uint8_t* p[4]; uint32_t up[4];
    for (int c = 0; c < 4; c++) { const uint32_t a = R(3 + c); up[c] = a ? 16 : 0; if (a && (!in(a, 4 * n) || clash(o, n * gap, a, 4 * n))) return 0; p[c] = ls + (a ? a : t); }
    uint8_t* q = ls + o;
    for (uint32_t i = 0; i < n; i += 4, q += 4 * gap) {
        const uint32x4_t a = vld1q_u32(Q(p[0])), b = vld1q_u32(Q(p[1])), c = vld1q_u32(Q(p[2])), d = vld1q_u32(Q(p[3]));
        const uint32x4_t ab = vzip1q_u32(a, b), cd = vzip1q_u32(c, d), AB = vzip2q_u32(a, b), CD = vzip2q_u32(c, d);
        vst1q_u32(Q(q), lo2(ab, cd)); vst1q_u32(Q(q + gap), hi2(ab, cd)); vst1q_u32(Q(q + 2 * gap), lo2(AB, CD)); vst1q_u32(Q(q + 3 * gap), hi2(AB, CD));
        p[0] += up[0]; p[1] += up[1]; p[2] += up[2]; p[3] += up[3]; }
    return 1;
}
/* and back. r3 in, r4..r7 out (0: nowhere), r8 samples, r9 as above */
static int k_1F100(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t s = R(3), n = R(8) & ~3u, sh = R(9), gap = 16u << (sh & 7);
    if (sh > 4 || !n || n > 0x4000 || !in(s, n * gap)) return 0;
    uint8_t* q[4]; uint32_t up[4];
    for (int c = 0; c < 4; c++) { const uint32_t a = R(4 + c); up[c] = a ? 16 : 0; if (a && (!in(a, 4 * n) || clash(a, 4 * n, s, n * gap))) return 0; q[c] = ls + (a ? a : t); }
    const uint8_t* p = ls + s;
    for (uint32_t i = 0; i < n; i += 4, p += 4 * gap) {
        const uint32x4_t a = vld1q_u32(Q(p)), b = vld1q_u32(Q(p + gap)), c = vld1q_u32(Q(p + 2 * gap)), d = vld1q_u32(Q(p + 3 * gap));
        const uint32x4_t ab = vzip1q_u32(a, b), cd = vzip1q_u32(c, d), AB = vzip2q_u32(a, b), CD = vzip2q_u32(c, d);
        /* a, b, c, d are quads over time here: the first zip pairs samples 0 and 1 of channels 1, 2 */
        vst1q_u32(Q(q[0]), lo2(ab, cd)); vst1q_u32(Q(q[2]), lo2(AB, CD));   /* the SPU's order: 1, 3, 2, 4 */
        vst1q_u32(Q(q[1]), hi2(ab, cd)); vst1q_u32(Q(q[3]), hi2(AB, CD));
        q[0] += up[0]; q[1] += up[1]; q[2] += up[2]; q[3] += up[3]; }
    return 1;
}
/* The compressor. Its gain for a level: 3.01 * log2(level) - threshold, times the ratio where it is
 * on the ratio's side of 0, as a power of two. r3 level, r4 gain, r5 quads << r6 spacing, r7 threshold,
 * r8 ratio (one word), r9 level is an amplitude, not a power */
static int k_052B0(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t s = R(3), d = R(4), sh = R(6), n = R(5);
    if (sh > 4 || (int32_t)n <= 0 || n > 0x4000 || (n & 3) || !in(s, (16 * n) << sh) || !in(d, (16 * n) << sh) || (s != d && clash(d, (16 * n) << sh, s, (16 * n) << sh))) return 0;
    if ((R(7) | R(8)) & 15 || R(7) >= LS || R(8) >= LS) return 0;
    const float32x4_t half = bits(R(9) & 0xFF ? 0x3E2A152Du : 0x3EAA152Du), ratio = vmulq_f32(ld(ls + R(8)), half);
    const float32x4_t under = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(ld(ls + R(7))), vreinterpretq_u32_f32(ld(ls + t)))), zero = vdupq_n_f32(0);
    const uint32x4_t up = vcgtq_f32(ratio, zero), man = vdupq_n_u32(0x7FFFFF); const float32x4_t one = bits(0x3F800000u), low = bits(0xC2FDFFFEu);
    const float32x4_t c0 = bits(0x3E515A4Bu), c1 = bits(0xBF8649E8u), c2 = bits(0x401221A2u), db = bits(0x4040A8C1u);
    const float32x4_t e0 = bits(0x3D9FCB51u), e1 = bits(0x3E677E26u), e2 = bits(0x3F322225u), e3 = bits(0x3F7FFB19u);
    const uint32_t gap = 16u << sh;
    for (uint32_t i = 0; i < n; i++) {
        const uint32x4_t x = vreinterpretq_u32_f32(ld(ls + s + i * gap));
        const float32x4_t m = vreinterpretq_f32_u32(vbslq_u32(man, x, vreinterpretq_u32_f32(one)));
        const float32x4_t e = vcvtq_f32_s32(vsubq_s32(vreinterpretq_s32_u32(vandq_u32(vshrq_n_u32(x, 23), vdupq_n_u32(0xFF))), vdupq_n_s32(127)));
        const float32x4_t lg = vfmaq_f32(e, vfmaq_f32(c2, vfmaq_f32(c1, m, c0), m), vsubq_f32(m, one));
        const float32x4_t over = vfmaq_f32(under, lg, db);
        float32x4_t h = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(over), veorq_u32(up, vcgtq_f32(zero, over))));
        h = vmulq_f32(h, ratio); h = vbslq_f32(vcgtq_f32(h, low), h, low);
        const int32x4_t k = vaddq_s32(vcvtq_s32_f32(h), vreinterpretq_s32_u32(vcgtq_f32(zero, h)));
        const float32x4_t f = vsubq_f32(h, vcvtq_f32_s32(k));
        const float32x4_t r = vfmaq_f32(e3, vfmaq_f32(e2, vfmaq_f32(e1, f, e0), f), f);
        st(ls + d + i * gap, vmulq_f32(r, vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(k, vdupq_n_s32(127)), 23)))); }
    return 1;
}
/* Its level follower: up and down at their own speed. r3 in, r4 out, r5 quads << r6 spacing, r7 speed
 * up, r8 down, r9 the level kept, r10 and r11 (0: not wanted) highest and lowest. square: of the power */
static inline __attribute__((always_inline)) int follow(spu_context* ctx, int square, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t s = R(3), d = R(4), sh = R(6), n = R(5);
    if (sh > 4 || (int32_t)n <= 0 || n > 0x4000 || (n & 3) || !in(s, (16 * n) << sh) || !in(d, (16 * n) << sh) || (s != d && clash(d, (16 * n) << sh, s, (16 * n) << sh))) return 0;
    if ((R(7) | R(8) | R(9) | R(10) | R(11)) & 15 || R(7) >= LS || R(8) >= LS || R(9) >= LS || R(10) >= LS || R(11) >= LS) return 0;
    const float32x4_t rise = ld(ls + R(7)), fall = ld(ls + R(8)); float32x4_t v = ld(ls + R(9)), hi = vdupq_n_f32(0), lo = bits(0x501502F9u);
    const uint32x4_t sign = vreinterpretq_u32_f32(ld(ls + t)); const uint32_t gap = 16u << sh;
    for (uint32_t i = 0; i < n; i++) {
        float32x4_t x = ld(ls + s + i * gap);
        x = square ? vmulq_f32(x, x) : vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(x), sign));
        const float32x4_t by = vbslq_f32(vcgtq_f32(x, v), rise, fall);
        v = vfmaq_f32(x, by, vsubq_f32(v, x));
        st(ls + d + i * gap, v);
        hi = vbslq_f32(vcgtq_f32(v, hi), v, hi); lo = vbslq_f32(vcgtq_f32(lo, v), v, lo); }
    st(ls + R(9), v); if (R(10)) st(ls + R(10), hi); if (R(11)) st(ls + R(11), lo);
    return 1;
}
static int k_04F78(spu_context* ctx, uint32_t t) { return follow(ctx, 0, t); }
static int k_05118(spu_context* ctx, uint32_t t) { return follow(ctx, 1, t); }
/* out = a * (b * scale + offset). r3 a, r4 b, r5 out, r6 scale (0: 1), r7 offset (0: 0), r8 quads / 4, r9 spacing */
static int k_04AC0(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t a = R(3), b = R(4), o = R(5), sh = R(9);
    if (sh > 4 || (int32_t)R(8) <= 0 || R(8) > 0x2000 || (R(6) | R(7)) & 15 || R(6) >= LS || R(7) >= LS) return 0;
    const uint32_t n = (2 * R(8) + (8u << sh) - 1) / (8u << sh) * 8, gap = 16u << sh, z = n * gap;   /* whole groups of 8 */
    if (!in(a, z) || !in(b, z) || !in(o, z) || (a != o && clash(o, z, a, z)) || (b != o && clash(o, z, b, z))) return 0;
    const float32x4_t k = R(6) ? ld(ls + R(6)) : bits(0x3F800000u), c = R(7) ? ld(ls + R(7)) : vdupq_n_f32(0);
    for (uint32_t i = 0; i < z; i += gap) st(ls + o + i, vmulq_f32(ld(ls + a + i), vfmaq_f32(c, ld(ls + b + i), k)));
    return 1;
}
/* Pitch: each sample from four neighbours by a table of 256 positions between two of them.
 * r3 step, r4 position, r5 in, r6 out, r7 samples; returns the position's fraction after them */
static int k_19D80(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t o = R(6), n = R(7), src = R(5) - 12;
    if (!n || (n & 7) || n > 0x4000 || (src & 3) || !in(o, 4 * n)) return 0;
    const float32x4_t step = splat(ctx, 3), at = splat(ctx, 4), four = vmulq_f32(bits(0x40800000u), step);
    const uint32x4_t count = vld1q_u32(ctx->gpr[7]._u32);   /* as it came: only the first word means anything */
    float32x4_t x = vfmaq_f32(at, ld(ls + t), step);
    const float32x4_t end = vfmaq_f32(at, step, vcvtq_f32_u32(vdupq_n_u32(n)));
    { const float p0 = vgetq_lane_f32(at, 0), p1 = vgetq_lane_f32(end, 0), dp = vgetq_lane_f32(step, 0);
      if (!(p0 >= 0 && dp >= 0 && p1 < 65000.0f) || src >= LS) return 0;
      const uint32_t z = 4 * ((uint32_t)p1 + 8) + 16; if (z > LS - src || clash(o, 4 * n, src & ~15u, z + 16)) return 0; }
    const uint8_t *tab = ls + t - 0x1140, *in_ = ls + src;
    for (uint32_t i = 0; i < n; i += 4) {
        const uint32x4_t w = vandq_u32(vcvtq_n_u32_f32(x, 12), vdupq_n_u32(0xFF0)), a = vshlq_n_u32(vcvtq_u32_f32(x), 2);
        const uint64_t w0 = vgetq_lane_u64(vreinterpretq_u64_u32(w), 0), w1 = vgetq_lane_u64(vreinterpretq_u64_u32(w), 1), a0 = vgetq_lane_u64(vreinterpretq_u64_u32(a), 0), a1 = vgetq_lane_u64(vreinterpretq_u64_u32(a), 1);
        const float32x4_t p = vmulq_f32(ld(in_ + (uint32_t)a0), ld(tab + (uint32_t)w0)), q = vmulq_f32(ld(in_ + (a0 >> 32)), ld(tab + (w0 >> 32)));
        const float32x4_t r = vmulq_f32(ld(in_ + (uint32_t)a1), ld(tab + (uint32_t)w1)), t = vmulq_f32(ld(in_ + (a1 >> 32)), ld(tab + (w1 >> 32)));
        /* (0 + 2) + (1 + 3) of the four products, in the SPU's order */
        const float32x4_t pq = vaddq_f32(vreinterpretq_f32_u32(lo2(vreinterpretq_u32_f32(p), vreinterpretq_u32_f32(q))), vreinterpretq_f32_u32(hi2(vreinterpretq_u32_f32(p), vreinterpretq_u32_f32(q))));
        const float32x4_t rt = vaddq_f32(vreinterpretq_f32_u32(lo2(vreinterpretq_u32_f32(r), vreinterpretq_u32_f32(t))), vreinterpretq_f32_u32(hi2(vreinterpretq_u32_f32(r), vreinterpretq_u32_f32(t))));
        const float32x4_t y = vpaddq_f32(pq, rt);
        st(ls + o + 4 * i, y); x = vaddq_f32(x, four); }
    const float32x4_t e4 = vfmaq_f32(at, step, vcvtq_f32_u32(count));
    vst1q_u32(ctx->gpr[3]._u32, vreinterpretq_u32_f32(vsubq_f32(e4, vcvtq_f32_u32(vcvtq_u32_f32(e4)))));
    return 1;
}

/* out = in * gain, 4 channels a quad, the gain rising by a step a quad. r3 in, r4 out, r5 quads,
 * r6 gain, r7 step (all four words of both), r8 spacing; returns the gain after them */
static int k_1A700(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t s = R(3), d = R(4), n = R(5), sh = R(8), gap = 16u << (sh & 7);
    if (sh > 4 || !n || (n & 3) || n > 0x4000 || !in(s, n * gap) || !in(d, n * gap) || (s != d && clash(d, n * gap, s, n * gap))) return 0;
    const float32x4_t g = reg(ctx, 6), dg = reg(ctx, 7), up = vmulq_f32(ld(ls + t + 32), dg);
    float32x4_t g0 = g, g1 = vaddq_f32(dg, g), g2 = vfmaq_f32(g, dg, ld(ls + t)), g3 = vfmaq_f32(g, dg, ld(ls + t + 16));
    const uint8_t* p = ls + s; uint8_t* q = ls + d;
    for (uint32_t i = 0; i < n; i += 4, p += 4 * gap, q += 4 * gap) {
        const float32x4_t a = vmulq_f32(ld(p), g0), b = vmulq_f32(ld(p + gap), g1), c = vmulq_f32(ld(p + 2 * gap), g2), e = vmulq_f32(ld(p + 3 * gap), g3);
        st(q, a); st(q + gap, b); st(q + 2 * gap, c); st(q + 3 * gap, e);
        g0 = vaddq_f32(g0, up); g1 = vaddq_f32(g1, up); g2 = vaddq_f32(g2, up); g3 = vaddq_f32(g3, up); }
    vst1q_u32(ctx->gpr[3]._u32, vreinterpretq_u32_f32(g0));
    return 1;
}
/* Second order filter, 4 channels a quad. r3 filter (quads 16 << r7 apart: a1 a2 b0 b1 b2, then the
 * last two inputs, the last two outputs, on), r4 in, r5 out, r6 quads, r7 spacing */
static int k_1A280(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t f = R(3), s = R(4), d = R(5), n = R(6), sh = R(7), gap = 16u << (sh & 7), z = 10 * gap;
    if (sh > 4 || !n || (n & 7) || n > 0x4000 || !in(f, z) || !in(s, n * gap) || !in(d, n * gap) || (s != d && clash(d, n * gap, s, n * gap)) || clash(d, n * gap, f, z) || clash(s, n * gap, f, z)) return 0;
    uint8_t* const F = ls + f;
    if (s == d) { uint32_t on[4]; memcpy(on, F + 9 * gap, 16); if (!(on[0] | on[1] | on[2] | on[3])) return 1; }
    const float32x4_t a1 = ld(F), a2 = ld(F + gap), b0 = ld(F + 2 * gap), b1 = ld(F + 3 * gap), b2 = ld(F + 4 * gap);
    float32x4_t x2 = ld(F + 5 * gap), x1 = ld(F + 6 * gap), y2 = ld(F + 7 * gap), y1 = ld(F + 8 * gap);
    const uint8_t* p = ls + s; uint8_t* q = ls + d;
    for (uint32_t i = 0; i < n; i++, p += gap, q += gap) {
        const float32x4_t x = ld(p);
        const float32x4_t y = vfmsq_f32(vfmsq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(x, b0), x1, b1), x2, b2), y2, a2), y1, a1);
        st(q, y); x2 = x1; x1 = x; y2 = y1; y1 = y; }
    st(F + 5 * gap, x2); st(F + 6 * gap, x1); st(F + 7 * gap, y2); st(F + 8 * gap, y1);
    return 1;
}

/* 16 bit samples to floats of -1..1. r3 in, r4 out, r5 samples */
static int k_19C80(spu_context* ctx, uint32_t t)
{
    uint8_t* const ls = ctx->ls; const uint32_t s = R(3), d = R(4), n = R(5); (void)t;
    if (!n) return 1;
    if ((n & 15) || n > 0x8000 || !in(s, 2 * n) || !in(d, 4 * n) || (s < d + 2 * n && clash(d, 4 * n, s, 2 * n))) {
        static int told; if (told++ < 4) fprintf(stderr, "[snd] samples left to the lifted loop: %X %X %u\n", s, d, n); return 0; }   /* from the upper half of its own output is fine: read before written */
    const uint8_t* p = ls + s; uint8_t* q = ls + d;
    for (uint32_t i = 0; i < n; i += 16, p += 32, q += 64) {
        const int16x8_t a = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(p))), b = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(p + 16)));
        st(q, vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(a)), 15)); st(q + 16, vcvtq_n_f32_s32(vmovl_high_s16(a), 15));
        st(q + 32, vcvtq_n_f32_s32(vmovl_s16(vget_low_s16(b)), 15)); st(q + 48, vcvtq_n_f32_s32(vmovl_high_s16(b), 15)); }
    return 1;
}
/* fill and copy, whole blocks of 128 bytes (what is left over their callers do themselves). r3 to, r4 value or from, r5 bytes */
static int k_1EE80(spu_context* ctx, uint32_t t)
{
    const uint32_t d = R(3), n = (int32_t)R(5) > 127 ? R(5) & ~127u : 0; (void)t;
    if (n > LS || !in(d, n + !n)) return 0;
    memset(ctx->ls + d, (int)(R(4) & 0xFF), n); R(3) = d + n; R(5) = n ? 0 : R(5) & ~127u;
    return 1;
}
static int k_1EF00(spu_context* ctx, uint32_t t)
{
    const uint32_t d = R(3), s = R(4), n = (int32_t)R(5) > 127 ? R(5) & ~127u : 0; (void)t;
    if (n > LS || !in(d, n + !n) || !in(s, n + !n) || clash(d, n, s, n)) return 0;
    memcpy(ctx->ls + d, ctx->ls + s, n); R(3) = d + n; R(4) = s + n; R(5) = n ? 0 : R(5) & ~127u;
    return 1;
}

/* Sony's sound library is linked into five of the game's SPU programs: the same functions at other places, with
 * their tables (t) at other places. at, the function, t, and for reports the program it is in. */
#define M 0x9936u
#define D 0x5F3Fu
static const struct { uint32_t at; int (*fn)(spu_context*, uint32_t); uint32_t t, in; } K[SND_COUNT] = {
    { 0x19300, k_19300, 0x22700, M }, { 0x1F000, k_1F000, 0x23DF0, M }, { 0x1F100, k_1F100, 0x23E90, M }, { 0x052B0, k_052B0, 0x22600, M }, { 0x04F78, k_04F78, 0x22600, M },
    { 0x05118, k_05118, 0x22600, M }, { 0x04AC0, k_04AC0, 0, M }, { 0x19D80, k_19D80, 0x23A90, M }, { 0x1A700, k_1A700, 0x23CE0, M }, { 0x1A280, k_1A280, 0x23B10, M },
    { 0x19C80, k_19C80, 0, M }, { 0x1EE80, k_1EE80, 0, M }, { 0x1EF00, k_1EF00, 0, M },
    { 0x14E00, k_19300, 0x1F800, D }, { 0x1A080, k_1F000, 0x1FA80, D }, { 0x1A180, k_1F100, 0x1FB20, D }, { 0x14B00, k_1A280, 0x1F6C0, D },
    { 0x13980, k_19C80, 0, D }, { 0x19F00, k_1EE80, 0, D }, { 0x19F80, k_1EF00, 0, D },
    { 0x08180, k_1F000, 0x08B50, 0xAAE6 }, { 0x11600, k_19300, 0x1BCB0, 0x95DB }, { 0x0E800, k_1A280, 0x17210, 0xFB53 },
    { 0x14400, k_19D80, 0x1F4F0, D }, { 0x11100, k_19D80, 0x1BC00, 0x95DB }, { 0x0E100, k_19D80, 0x17040, 0xFB53 } };
#undef M
#undef D
static unsigned s_only = ~0u;   /* SND_ONLY=<hex>: a bit per entry of K[] */
static int s_mode = -1;   /* 0 off, 1 on, 2 compare */

static __attribute__((noinline)) int compare(spu_context* ctx, int k, void (*lifted)(spu_context*))
{
    static uint8_t *was, *mine; static u128 r_was[128]; static struct { unsigned n, left, bad, bits; } c[SND_COUNT]; static unsigned total;
    if (!was) { was = malloc(LS); mine = malloc(LS); }
    memcpy(was, ctx->ls, LS); memcpy(r_was, ctx->gpr, sizeof r_was);
    const int done = K[k].fn(ctx, K[k].t); const u128 r3 = ctx->gpr[3];
    memcpy(mine, ctx->ls, LS); memcpy(ctx->ls, was, LS); memcpy(ctx->gpr, r_was, sizeof r_was);
    lifted(ctx); c[k].n++;
    if (!done) c[k].left++;
    else {
        /* these three return something (scripts/spu_ret_regs.py: no caller reads any other register) */
        int bad = (K[k].fn == k_19300 || K[k].fn == k_19D80 || K[k].fn == k_1A700) && memcmp(&r3, &ctx->gpr[3], 16);
        if (memcmp(mine, ctx->ls, LS)) for (uint32_t a = 0; a < LS; a += 4) {
            uint32_t x, y; memcpy(&x, mine + a, 4); memcpy(&y, ctx->ls + a, 4); x = __builtin_bswap32(x); y = __builtin_bswap32(y);
            if (x == y || !((x | y) & 0x7FFFFFFFu)) continue;   /* 0 and -0 */
            if (K[k].fn == k_1A280 && a >= K[k].t && a < K[k].t + 0x100) continue;   /* where the lifted loop puts what it has no use for */
            if (!bad && c[k].bad < 3) fprintf(stderr, "[snd] %05X args %X %X %X %X %X %X %X: at %05X %08X, not %08X\n", K[k].at, r_was[3]._u32[0], r_was[4]._u32[0], r_was[5]._u32[0], r_was[6]._u32[0], r_was[7]._u32[0], r_was[8]._u32[0], r_was[9]._u32[0], a, x, y);
            const uint32_t e = x > y ? x - y : y - x; if (e > c[k].bits) c[k].bits = e;
            bad = 1; }
        c[k].bad += (unsigned)bad; }
    if (++total % 20000 == 0) { fprintf(stderr, "[snd] checked %u:", total); for (int i = 0; i < SND_COUNT; i++) fprintf(stderr, " %X:%05X %u/%u bad, %u left, off %u;", K[i].in, K[i].at, c[i].bad, c[i].n, c[i].left, c[i].bits); fprintf(stderr, "\n"); }
    return 1;
}
int spu_snd(spu_context* ctx, int k, void (*lifted)(spu_context*))
{
    if (__builtin_expect(s_mode < 0, 0)) { const char *e = getenv("NATIVE_SND"), *c = getenv("SND_CHECK"), *o = getenv("SND_ONLY"); if (o) s_only = (unsigned)strtoul(o, NULL, 16); s_mode = e && *e == '0' ? 0 : c && *c == '1' ? 2 : 1; }
    if (s_mode != 1) return s_mode ? compare(ctx, k, lifted) : 0;
    if (!((s_only >> k) & 1u) || !K[k].fn(ctx, K[k].t)) return 0;
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) g_spu_trampoline_fn = spu_indirect_branch;   /* SPU_RET */
    return 1;
}
#else
typedef int spu_snd_switch_only;
#endif
