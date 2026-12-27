/* spu_mp3.c: Story's MP3 decoding in native code.
 *
 * The game's sound mixer decodes its music and voices with an SPU program (jobmod_5f3feee35d8b).
 * Lifted, that was a third of the sound thread, more than the Switch has to give. The MP3 format is
 * public and the function at 0x12F08 decodes exactly one frame inside the local store, so that one
 * is done here by minimp3 (minimp3.h, CC0). scripts/spu_mp3_hook.py puts the call in.
 *
 *   r3  decoder: [0] main data, [1] bit in it, [2] filter bank state, [3] channel state,
 *       [6] MPEG-1, [7] channels, [8] 2: middle/side stereo, [9] sample rate, [14] granule count
 *   r4  side information: per channel 256 bytes from 0x20 on, 128 a granule (Side below)
 *   r5  where each channel's samples go, 16 bit big-endian; returns their number
 *
 * The channel state (3456 bytes a channel, zero at the start of a stream) is only ever read by that
 * function, so it holds minimp3's own: 288 floats of overlap and 480 of filter bank a channel.
 * NATIVE_MP3=0: the lifted decoder. MP3_REC=<first>,<calls>: record it, for port/tests/test_mp3.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"
#ifndef SPU_MP3_TEST
#include "spu_context.h"
#endif

typedef struct { uint32_t scfsi, bits, big_values, scf_compress, block_type, gain, switched, mixed, table[3], sub_gain[3], pad[5], region[2], preflag, scf_scale, count1; } Side;
static uint32_t be(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static void put(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
#define LS_MAX 0x40000u

/* The band tables are inside L3_read_side_info: ask it for them with a made-up side information. */
static const uint8_t* bands(const uint8_t* hdr, int kind)   /* 0 long, 1 short, 2 mixed */
{
    static const uint8_t* tab[8][3];
    int sr = HDR_GET_MY_SAMPLE_RATE(hdr); sr -= sr != 0;
    if (!tab[sr][kind]) {
        uint8_t raw[40] = { 0 }, h[4]; memcpy(h, hdr, 4); h[3] = 0xC0;
        const int mpeg1 = HDR_TEST_MPEG1(h) != 0; int at = (mpeg1 ? 18 : 9) + 12 + 9 + 8 + (mpeg1 ? 4 : 9);
        const int per = 12 + 9 + 8 + (mpeg1 ? 4 : 9) + 1 + 22 + (mpeg1 ? 3 : 2);
        for (int g = 0; g < (mpeg1 ? 2 : 1); g++, at += per) if (kind) {   /* window switching, block type 2, mixed */
            const int v[4] = { 1, 1, 0, kind == 2 }; for (int i = 0; i < 4; i++) if (v[i]) raw[(at + i) >> 3] |= 0x80 >> ((at + i) & 7); }
        L3_gr_info_t gr[4]; bs_t bs; bs_init(&bs, raw, sizeof raw); L3_read_side_info(&bs, gr, h);
        tab[sr][kind] = gr[0].sfbtab;
    }
    return tab[sr][kind];
}
static int side(const uint8_t* p, L3_gr_info_t* g, const uint8_t* hdr, int mpeg1)
{
    Side s; for (unsigned i = 0; i < sizeof s / 4; i++) ((uint32_t*)&s)[i] = be(p + 4 * i);
    if (s.bits > 4095 || s.big_values > 288 || s.scf_compress > 511 || s.gain > 255 || s.block_type > 3) return 0;
    memset(g, 0, sizeof *g);
    const int sh = s.switched && s.block_type == 2, mixed = sh && s.mixed;
    g->sfbtab = bands(hdr, mixed ? 2 : sh);
    g->part_23_length = (uint16_t)s.bits; g->big_values = (uint16_t)s.big_values; g->scalefac_compress = (uint16_t)s.scf_compress;
    g->global_gain = (uint8_t)s.gain; g->block_type = (uint8_t)(s.switched ? s.block_type : 0); g->mixed_block_flag = (uint8_t)(s.switched && s.mixed);
    g->n_long_sfb = !sh ? 22 : mixed ? (mpeg1 ? 8 : 6) : 0; g->n_short_sfb = !sh ? 0 : mixed ? 30 : 39;
    for (int i = 0; i < 3; i++) { g->table_select[i] = (uint8_t)(s.table[i] & 31); g->subblock_gain[i] = (uint8_t)(s.sub_gain[i] & 7); }
    if (s.switched) { g->region_count[0] = sh && !mixed ? 8 : 7; g->region_count[1] = 255; }
    else {   /* given as the pair each region ends with */
        const uint8_t* b = g->sfbtab; uint32_t at = 0; int k = 0;
        for (int r = 0; r < 2; r++) { int n = 0; while (b[k] && at < s.region[r]) { at += b[k++] / 2u; n++; } if (!n) return 0; g->region_count[r] = (uint8_t)(n - 1); }
        g->region_count[2] = 255; }
    g->preflag = mpeg1 ? s.preflag & 1 : s.scf_compress >= 500; g->scalefac_scale = s.scf_scale == 2;   /* kept as 1 or 2 */ g->count1_table = s.count1 & 1;
    return 1;
}
/* Samples per channel, or 0: not something this can do; nothing has been touched then. */
int spu_mp3_frame(uint8_t* ls, uint32_t dec, uint32_t info, uint32_t outs)
{
    static __thread mp3dec_t h; static __thread mp3dec_scratch_t s; static __thread int16_t pcm[2 * 576];
    if ((dec | info | outs) & 3 || dec > LS_MAX - 64 || info > LS_MAX - 544 || outs > LS_MAX - 8) return 0;
    uint8_t* const d = ls + dec;
    const uint32_t main = be(d), bit = be(d + 4), synth = be(d + 8), state = be(d + 12), mpeg1 = be(d + 24), nch = be(d + 28), ms = be(d + 32), hz = be(d + 36);
    static const uint32_t rate[9] = { 11025, 12000, 8000, 22050, 24000, 16000, 44100, 48000, 32000 };
    int r = 0; while (r < 9 && rate[r] != hz) r++;
    if (r == 9 || (r >= 6) != (mpeg1 == 1) || nch < 1 || nch > 2 || bit > 7 || main >= LS_MAX || synth > LS_MAX - 516 || state > LS_MAX - 3456 * nch || (state & 3)) return 0;
    const int ngr = mpeg1 ? 2 : 1; uint32_t out[2];
    for (uint32_t c = 0; c < nch; c++) { out[c] = be(ls + outs + 4 * c); if (out[c] > LS_MAX - 1152u * (uint32_t)ngr || (out[c] & 1)) return 0; }
    h.header[0] = 0xFF; h.header[1] = r >= 6 ? 0xFB : r >= 3 ? 0xF3 : 0xE3; h.header[2] = (uint8_t)(r % 3 << 2); h.header[3] = nch == 1 ? 0xC0 : ms == 2 ? 0x60 : 0;
    uint32_t bits = bit;
    for (int g = 0; g < ngr; g++) for (uint32_t c = 0; c < nch; c++) {
        L3_gr_info_t* q = &s.gr_info[g * (int)nch + (int)c];
        if (!side(ls + info + 32 + 256 * c + 128u * (uint32_t)g, q, h.header, mpeg1 != 0)) return 0;
        bits += q->part_23_length;
        if (g && !q->n_short_sfb && !s.gr_info[c].n_short_sfb) q->scfsi = (uint8_t)(be(ls + info + 32 + 256 * c + 128) & 15); }
    if (main + (bits + 7) / 8 > LS_MAX) return 0;

    bs_init(&s.bs, ls + main, (int)((bits + 7) / 8 + 16 < LS_MAX - main ? (bits + 7) / 8 + 16 : LS_MAX - main)); s.bs.pos = (int)bit;
    for (uint32_t c = 0; c < nch; c++) {
        const uint8_t* st = ls + state + 3456 * c; memcpy(h.mdct_overlap[c], st, sizeof h.mdct_overlap[c]); const float* q = (const float*)(const void*)(st + 1152);
        for (int i = 0; i < 480; i++) h.qmf_state[2 * i + (int)c] = q[i]; }
    if (nch == 1) for (int i = 0; i < 480; i++) h.qmf_state[2 * i + 1] = 0;
    for (int g = 0; g < ngr; g++) {
        memset(s.grbuf, 0, sizeof s.grbuf);
        L3_decode(&h, &s, s.gr_info + g * (int)nch, (int)nch);
        mp3d_synth_granule(h.qmf_state, s.grbuf[0], 18, (int)nch, pcm, s.syn[0]);
        for (uint32_t c = 0; c < nch; c++) {
            uint16_t* o = (uint16_t*)(void*)(ls + out[c] + 1152u * (uint32_t)g); const int16_t* q = pcm + c;
            if (nch == 1) for (int i = 0; i < 576; i++) o[i] = __builtin_bswap16((uint16_t)q[i]); else for (int i = 0; i < 576; i++) o[i] = __builtin_bswap16((uint16_t)q[2 * i]); }
    }
    for (uint32_t c = 0; c < nch; c++) {
        uint8_t* st = ls + state + 3456 * c; memcpy(st, h.mdct_overlap[c], sizeof h.mdct_overlap[c]); float* q = (float*)(void*)(st + 1152);
        for (int i = 0; i < 480; i++) q[i] = h.qmf_state[2 * i + (int)c]; }
    put(d, main + bits / 8); put(d + 4, bits & 7); put(d + 56, be(d + 56) + nch * (uint32_t)ngr);
    put(ls + synth + 512, (be(ls + synth + 512) - 2u * (uint32_t)ngr) & 15);
    return ngr * 576;
}

#ifndef SPU_MP3_TEST
static int rec(spu_context* ctx, void (*lifted)(spu_context*, uint32_t))
{
    static int from = -1, n, at; static FILE* f;
    if (from < 0) { const char* e = getenv("MP3_REC"); from = 0; if (e) sscanf(e, "%d,%d", &from, &n); }
    if (!n) return 0;
    const int k = at++;
    if (k >= from && k < from + n) {
        if (!f) f = fopen("mp3rec.bin", "wb");
        fwrite(ctx->gpr, 16, 128, f); fwrite(ctx->ls, 1, 0x40000, f); }
    lifted(ctx, 0);
    if (k >= from && k < from + n) {
        fwrite(ctx->gpr, 16, 128, f); fwrite(ctx->ls, 1, 0x40000, f);
        if (k == from + n - 1) { fclose(f); fprintf(stderr, "[mp3] recorded\n"); } }
    return 1;
}
int spu_mp3_granule(spu_context* ctx, void (*lifted)(spu_context*, uint32_t))
{
    static int on = -1; if (on < 0) { const char* e = getenv("NATIVE_MP3"); on = !(e && *e == '0') && !getenv("MP3_REC"); }
    if (!on) return rec(ctx, lifted);
    const int n = spu_mp3_frame(ctx->ls, ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[0], ctx->gpr[5]._u32[0]);
    if (!n) { static int told; if (told++ < 8) fprintf(stderr, "[mp3] a frame left to the game's own decoder\n"); return 0; }
    for (int i = 0; i < 4; i++) ctx->gpr[3]._u32[i] = (uint32_t)n;
    ctx->pc = ctx->gpr[0]._u32[0];
    if (ctx->host_depth == 0) g_spu_trampoline_fn = spu_indirect_branch;   /* SPU_RET */
    return 1;
}
#endif
