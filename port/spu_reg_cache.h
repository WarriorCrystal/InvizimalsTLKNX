/* Local-store access for the files scripts/spu_reg_cache.py writes: the
 * local-store pointer is a local (ls_), and the Switch build leaves out the
 * per-access diagnostics test (SPU_LS_WATCH etc. need a PC build). */
#ifndef SPU_REG_CACHE_H
#define SPU_REG_CACHE_H
/* A jump to the running function's own entry may stay in it when the drain would
 * only call it again: no interrupt to take, none being returned from, and none
 * of the diagnostics that watch each transfer (g_spu_direct, spu_drain.c). */
#ifndef SPU_RC_STAY
#define SPU_RC_STAY(ctx) (g_spu_direct > 0 && !(ctx)->irq_saved && \
    !((ctx)->int_enable && ((ctx)->event_status & (ctx)->event_mask)))
#endif
/* An interrupt to take: rare, so the write-backs before it stay out of the way. */
#define RC_PEND(ctx) __builtin_expect((ctx)->int_enable && ((ctx)->event_status & (ctx)->event_mask), 0)
/* spu_merge.py --poison: a register it proved nobody reads again. */
#define RC_POISON(N) (ctx->gpr[N]._u32[0] = ctx->gpr[N]._u32[1] = ctx->gpr[N]._u32[2] = ctx->gpr[N]._u32[3] = 0xDEAD0000u | (N))
#define RC_POISON3(N) (ctx->gpr[N]._u32[1] = ctx->gpr[N]._u32[2] = ctx->gpr[N]._u32[3] = 0xDEAD0000u | (N))
/* The first word of a register on its own (sN). */
/* volatile: beside a load of the whole quadword the compiler takes the word out of the vector register
 * instead, five cycles on a Cortex-A57 and the very thing sN is there to avoid. */
#define RC_LDW(N) s##N = *(const volatile uint32_t*)&ctx->gpr[N]._u32[0]
#define RC_STW(N) ctx->gpr[N]._u32[0] = s##N
#define RC_INL static inline __attribute__((always_inline, unused))
RC_INL u128 RC_N(uint32_t w) { u128 v = {{0}}; v._u32[0] = w; return v; }
RC_INL uint32_t rc_shl(uint32_t a, uint32_t n) { return (uint32_t)((uint64_t)a << (n & 63u)) & (0u - !(n & 32u)); }
RC_INL uint32_t rc_shr(uint32_t a, uint32_t n) { return (uint32_t)((uint64_t)a >> (n & 63u)); }
RC_INL uint32_t rc_sar(uint32_t a, uint32_t n) { return (uint32_t)((int64_t)(int32_t)a >> (n & 63u)); }
RC_INL uint32_t rc_rot(uint32_t a, uint32_t n) { n &= 31u; return a << n | a >> (-n & 31u); }
RC_INL uint32_t rc_clz(uint32_t a) { return a ? (uint32_t)__builtin_clz(a) : 32u; }
RC_INL uint32_t rc_xsbh(uint32_t a) { return (uint32_t)(uint16_t)(int8_t)(a >> 16) << 16 | (uint16_t)(int8_t)a; }
RC_INL uint32_t rc_ceqb(uint32_t a, uint32_t b)
{ const uint32_t x = a ^ b, m = ~(((x & 0x7F7F7F7Fu) + 0x7F7F7F7Fu) | x) & 0x80808080u; return (m >> 7) * 0xFFu; }
RC_INL uint32_t rc_ceqh(uint32_t a, uint32_t b)
{ const uint32_t x = a ^ b; return (x >> 16 ? 0u : 0xFFFF0000u) | (x & 0xFFFFu ? 0u : 0xFFFFu); }
typedef uint32_t __attribute__((may_alias, aligned(1))) rc_word;
/* Word K/4 of the quadword at A; and the first word of that quadword rotated left by R bytes. */
RC_INL uint32_t RC_LW(const uint8_t* ls, uint32_t a, uint32_t k)
{ return __builtin_bswap32(*(const volatile rc_word*)(ls + (a & SPU_LS_MASK & ~0xFu) + k)); }
RC_INL uint32_t RC_LROT(const uint8_t* ls, uint32_t a, uint32_t r)
{
    r &= 15u;
    if (__builtin_expect(r <= 12u, 1)) return RC_LW(ls, a, r);
    uint64_t h, l; ls += a & SPU_LS_MASK & ~0xFu; __builtin_memcpy(&h, ls, 8); __builtin_memcpy(&l, ls + 8, 8);
    r = (r - 8u) * 8u;
    return (uint32_t)((__builtin_bswap64(l) << r | __builtin_bswap64(h) >> (64u - r)) >> 32);
}
/* A register held in a local. GCC keeps the u128 union in a pair of integer registers wherever
 * it lives across a loop, with a trip through the stack at every use, so on NEON it is a vector. */
#if defined(__ARM_NEON)
typedef uint32x4_t rc_reg;
RC_INL u128 RC_U(rc_reg r) { u128 v; vst1q_u32(v._u32, r); return v; }
RC_INL rc_reg RC_V(u128 v) { return vld1q_u32(v._u32); }
#define RC_W0(R) vgetq_lane_u32((R), 0)
#define RC_LANE(R, K) vgetq_lane_u32((R), (K))
#define RC_LD(N) r##N = vld1q_u32(ctx->gpr[N]._u32)
#define RC_ST(N) vst1q_u32(ctx->gpr[N]._u32, r##N)
RC_INL u128 spu_rc_read(const uint8_t* ls, uint32_t a)
{ u128 v; vst1q_u8(v._u8, vrev32q_u8(vld1q_u8(ls + (a & SPU_LS_MASK & ~0xFu)))); return v; }
RC_INL void spu_rc_write(uint8_t* ls, uint32_t a, u128 v)
{ vst1q_u8(ls + (a & SPU_LS_MASK & ~0xFu), vrev32q_u8(vld1q_u8(v._u8))); }
#define SPU_LSR(A)    spu_rc_read(ls_, (A))
#define SPU_LSW(A, V) spu_rc_write(ls_, (A), (V))
#else
typedef u128 rc_reg;
#define RC_U(R) (R)
#define RC_V(V) (V)
#define RC_W0(R) (R)._u32[0]
#define RC_LANE(R, K) (R)._u32[K]
#define RC_LD(N) r##N = ctx->gpr[N]
#define RC_ST(N) ctx->gpr[N] = r##N
#ifdef PORT_TEXT_CHECK   /* with OVL_POISON=1: name every read of text that was left out of local store */
#include <stdio.h>
static inline u128 rc_checked_read(spu_context* ctx, uint32_t a, const char* fn, int line)
{
    const u128 v = spu_ls_read128(ctx, a); static int seen[8192];
    if ((v._u32[0] == 0x7E7E7E7Eu || v._u32[3] == 0x7E7E7E7Eu) && seen[line & 8191] != line) {
        seen[line & 8191] = line; fprintf(stderr, "[text-check] %s line %d reads left-out text at 0x%05X\n", fn, line, a & 0x3FFFFu); }
    return v;
}
#define SPU_LSR(A)    rc_checked_read(ctx, (A), __func__, __LINE__)
#else
#define SPU_LSR(A)    spu_ls_read128(ctx, (A))
#endif
#define SPU_LSW(A, V) spu_ls_write128(ctx, (A), (V))
#endif
#endif
