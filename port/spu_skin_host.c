/* Native inner loops of the vertex skinning job (spujob_eboot_46BB80, Story).
 *
 * The job is compiled without inlining: each vertex makes seven calls that pass every vector
 * through local store, so the lifted code moved a few thousand instructions per vertex and was
 * the busiest thread on the Switch while walking around in Story. The lifted loops (0xD58, 0xEF0, 0x1138: one, two
 * and three bones per vertex) call spu_skin_run() at their head (scripts/spu_skin_hook.py
 * inserts the call). It does as many vertices as it can and leaves to the lifted code
 *   - the last vertex of the loop, which leaves every register and stack temporary as the
 *     program expects them, and
 *   - each vertex that must first fetch input or flush output (DMA).
 * Arithmetic goes through the same spu_fm/spu_fma/spu_fa, in the same order, so the result is
 * the same to the bit (port/tests/test_spu_skin.c). SPU_SKIN_HOST=0 turns it off. */
#include "spu_context.h"
#include "spu_helpers.h"
#include <stdlib.h>
#include <string.h>

/* Offsets from the job's stack pointer inside the loops. */
enum { OUT_IDX = 0x20,                 /* quads written to OUT */
       IN_IDX  = 0x90,                 /* quads read from IN */
       IN      = 0x250,                /* 640 quads, 4 a vertex */
       OUT     = 0x20 + 10800,         /* 768 quads, 3 a vertex */
       BONES   = 0x20 + 23088 };       /* 4x4 matrices, one row a quad */

#define INL static inline __attribute__((always_inline))
INL u128 rd(const uint8_t* p) {
    u128 v;
#if defined(__ARM_NEON)
    vst1q_u8(v._u8, vrev32q_u8(vld1q_u8(p)));
#else
    for (int i = 0; i < 4; i++) { uint32_t w; memcpy(&w, p + 4 * i, 4); v._u32[i] = __builtin_bswap32(w); }
#endif
    return v;
}
INL void wr(uint8_t* p, u128 v) {
#if defined(__ARM_NEON)
    vst1q_u8(p, vrev32q_u8(vld1q_u8(v._u8)));
#else
    for (int i = 0; i < 4; i++) { uint32_t w = __builtin_bswap32(v._u32[i]); memcpy(p + 4 * i, &w, 4); }
#endif
}
/* Lane shuffles; the scalar forms say what each does. On ARM they must stay in vector registers. */
#if defined(__ARM_NEON)
INL uint32x4_t V(u128 a) { return vld1q_u32(a._u32); }
INL u128 U(uint32x4_t v) { u128 r; vst1q_u32(r._u32, v); return r; }
#define splat(v, i) U(vdupq_laneq_u32(V(v), i))
INL u128 tail1(u128 a, u128 b)  { return U(vsetq_lane_u32(0, vextq_u32(V(a), V(b), 3), 3)); }
INL u128 tail2(u128 a, u128 b)  { return U(vsetq_lane_u32(0, vextq_u32(V(a), V(b), 2), 3)); }
INL u128 tail3(u128 a)          { return U(vsetq_lane_u32(0, vextq_u32(V(a), V(a), 1), 3)); }
INL u128 xyz_x(u128 p, u128 a)  { return U(vcopyq_laneq_u32(V(p), 3, V(a), 0)); }
INL u128 yz_xy(u128 a, u128 c)  { return U(vcombine_u32(vget_low_u32(vextq_u32(V(a), V(a), 1)), vget_low_u32(V(c)))); }
INL u128 z_xyz(u128 c, u128 e)  { return U(vcopyq_laneq_u32(vextq_u32(V(e), V(e), 3), 0, V(c), 2)); }
#else
INL u128 mk(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    u128 r; r._u32[0] = a; r._u32[1] = b; r._u32[2] = c; r._u32[3] = d; return r;
}
INL u128 splat(u128 v, int i)   { return mk(v._u32[i], v._u32[i], v._u32[i], v._u32[i]); }
INL u128 tail1(u128 a, u128 b)  { return mk(a._u32[3], b._u32[0], b._u32[1], 0); }
INL u128 tail2(u128 a, u128 b)  { return mk(a._u32[2], a._u32[3], b._u32[0], 0); }
INL u128 tail3(u128 a)          { return mk(a._u32[1], a._u32[2], a._u32[3], 0); }
INL u128 xyz_x(u128 p, u128 a)  { return mk(p._u32[0], p._u32[1], p._u32[2], a._u32[0]); }
INL u128 yz_xy(u128 a, u128 c)  { return mk(a._u32[1], a._u32[2], c._u32[0], c._u32[1]); }
INL u128 z_xyz(u128 c, u128 e)  { return mk(c._u32[2], e._u32[0], e._u32[1], e._u32[2]); }
#endif
INL uint32_t word(const uint8_t* p) { uint32_t w; memcpy(&w, p, 4); return __builtin_bswap32(w); }
INL void put_word(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }

INL u128 rotate(const u128 m[4], u128 v) {
    return spu_fma(m[2], splat(v, 2), spu_fma(m[0], splat(v, 0), spu_fm(m[1], splat(v, 1))));
}

INL void skin(uint8_t* restrict sp, uint32_t in, uint32_t out, uint32_t n, const int bones) {
    const uint8_t* s = sp + IN + in * 16;
    uint8_t* d = sp + OUT + out * 16;
    for (; n; n--, s += 64, d += 48) {
        const u128 q0 = rd(s), q1 = rd(s + 16), q2 = rd(s + 32), q3 = rd(s + 48);
        u128 m[4];
        const uint8_t* b = sp + BONES + s[60] * 64u;
        for (int r = 0; r < 4; r++) m[r] = rd(b + 16 * r);
        if (bones > 1) {
            const u128 wa = splat(q3, 0), wb = splat(q3, 1), wc = splat(q3, 2);
            for (int r = 0; r < 4; r++) m[r] = spu_fm(m[r], wa);
            b = sp + BONES + s[61] * 64u;
            for (int r = 0; r < 4; r++) m[r] = spu_fma(wb, rd(b + 16 * r), m[r]);
            if (bones > 2) {
                b = sp + BONES + s[62] * 64u;
                for (int r = 0; r < 4; r++) m[r] = spu_fma(wc, rd(b + 16 * r), m[r]);
            }
        }
        const u128 p = spu_fa(rotate(m, q0), m[3]);
        const u128 a = rotate(m, tail1(q0, q1));
        const u128 c = rotate(m, tail2(q1, q2));
        const u128 e = rotate(m, tail3(q2));
        wr(d,      xyz_x(p, a));
        wr(d + 16, yz_xy(a, c));
        wr(d + 32, z_xyz(c, e));
    }
}

#if defined(__ARM_NEON) && defined(__aarch64__)
/* The same without looking at every operation for the SPU's special cases. With round-toward-zero and
 * flush-to-zero on, the host's own operations give the SPU's results as long as nothing leaves the
 * ordinary range, and it cannot when every input is below 2^30: weight * bone * position + bone stays
 * below 2^95. What is left is the sign of a zero: only another zero shows it, so it is cleared at the
 * end (-0 + 0 = +0). Returns 0 when some input was larger: the vertices are done again by skin(),
 * whose output goes to the same place (input, output and bones do not overlap). */
#define SMALL 0x4E800000u              /* 2^30 */
INL float32x4_t rf(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
INL uint32x4_t mag(uint32x4_t mx, float32x4_t v) { return vmaxq_u32(mx, vreinterpretq_u32_f32(vabsq_f32(v))); }
INL void wf(uint8_t* p, uint32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_u32(v))); }
#define ROT(vx, lx, vy, ly, vz, lz) vfmaq_laneq_f32(vfmaq_laneq_f32(vmulq_laneq_f32(m1, vy, ly), m0, vx, lx), m2, vz, lz)
INL uint32x4_t plus0(float32x4_t v) { return vreinterpretq_u32_f32(vaddq_f32(v, vdupq_n_f32(0.0f))); }
INL int skin_plain(uint8_t* restrict sp, uint32_t in, uint32_t out, uint32_t n, const int bones) {
    static __thread float32x4_t pal[256][4];
    uint8_t have[256] = { 0 };
    const uint8_t* s = sp + IN + in * 16;
    uint8_t* d = sp + OUT + out * 16;
    uint32x4_t mx = vdupq_n_u32(0);
    const uint32x4_t wmask = bones == 3 ? (uint32x4_t){ ~0u, ~0u, ~0u, 0 } : (uint32x4_t){ ~0u, ~0u, 0, 0 };
    for (; n; n--, s += 64, d += 48) {
        const float32x4_t q0 = rf(s), q1 = rf(s + 16), q2 = rf(s + 32);
        mx = mag(mag(mag(mx, q0), q1), q2);
        for (int k = 0; k < bones; k++) {
            const uint32_t b = s[60 + k];
            if (__builtin_expect(have[b], 1)) continue;
            have[b] = 1;
            for (int r = 0; r < 4; r++) { pal[b][r] = rf(sp + BONES + b * 64u + 16 * r); mx = mag(mx, pal[b][r]); }
        }
        const float32x4_t* A = pal[s[60]];
        float32x4_t m0 = A[0], m1 = A[1], m2 = A[2], m3 = A[3];
        if (bones > 1) {
            const float32x4_t w = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(rf(s + 48)), wmask));
            mx = mag(mx, w);
            const float32x4_t* B = pal[s[61]];
            m0 = vfmaq_laneq_f32(vmulq_laneq_f32(m0, w, 0), B[0], w, 1); m1 = vfmaq_laneq_f32(vmulq_laneq_f32(m1, w, 0), B[1], w, 1);
            m2 = vfmaq_laneq_f32(vmulq_laneq_f32(m2, w, 0), B[2], w, 1); m3 = vfmaq_laneq_f32(vmulq_laneq_f32(m3, w, 0), B[3], w, 1);
            if (bones > 2) {
                const float32x4_t* C = pal[s[62]];
                m0 = vfmaq_laneq_f32(m0, C[0], w, 2); m1 = vfmaq_laneq_f32(m1, C[1], w, 2);
                m2 = vfmaq_laneq_f32(m2, C[2], w, 2); m3 = vfmaq_laneq_f32(m3, C[3], w, 2);
            }
        }
        const uint32x4_t p = plus0(vaddq_f32(ROT(q0, 0, q0, 1, q0, 2), m3));
        const uint32x4_t a = plus0(ROT(q0, 3, q1, 0, q1, 1));
        const uint32x4_t c = plus0(ROT(q1, 2, q1, 3, q2, 0));
        const uint32x4_t e = plus0(ROT(q2, 1, q2, 2, q2, 3));
        wf(d,      vcopyq_laneq_u32(p, 3, a, 0));
        wf(d + 16, vcombine_u32(vget_low_u32(vextq_u32(a, a, 1)), vget_low_u32(c)));
        wf(d + 32, vcopyq_laneq_u32(vextq_u32(e, e, 3), 0, c, 2));
    }
    return vmaxvq_u32(mx) < SMALL;
}
#define SKIN(b) if (!spu__nv_rz() || !skin_plain(base, in, out, n, b)) skin(base, in, out, n, b)
#else
#define SKIN(b) skin(base, in, out, n, b)
#endif

int g_spu_skin_host = -1;   /* the test switches it */

/* At the head of a loop: r83 = this vertex, `end` = the loop's end. */
void spu_skin_run(spu_context* ctx, int bones, uint32_t end)
{
    if (__builtin_expect(g_spu_skin_host < 0, 0)) {
        const char* e = getenv("SPU_SKIN_HOST");
        g_spu_skin_host = !(e && *e == '0');
    }
    const uint32_t sp = ctx->gpr[1]._u32[0], at = ctx->gpr[83]._u32[0];
    if (!g_spu_skin_host || (sp & 15) || sp > SPU_LS_MASK + 1 - (BONES + 256 * 64) || end <= at + 1) return;
    uint8_t* base = ctx->ls + sp;
    const uint32_t in = word(base + IN_IDX), out = word(base + OUT_IDX);
    if (in > 636 || out > 765) return;
    uint32_t n = end - at - 1;
    if (n > (640 - in) / 4) n = (640 - in) / 4;
    if (n > (768 - out) / 3) n = (768 - out) / 3;
    switch (bones) {
    case 1:  SKIN(1); break;
    case 2:  SKIN(2); break;
    default: SKIN(3); break;
    }
    put_word(base + IN_IDX, in + 4 * n);
    put_word(base + OUT_IDX, out + 3 * n);
    for (int i = 0; i < 4; i++) ctx->gpr[83]._u32[i] += n;   /* ai adds to every word */
}
