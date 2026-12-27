/* test_mp3.c <mp3rec.bin>: spu_mp3.c against frames recorded with MP3_REC. A stream recorded from its
 * start must agree from its first frame on, one joined later from its third (its state is not known
 * here). The two decoders differ by a small noise, 55 to 66 dB below the sound in the recordings made
 * and never over 21 of 32768 steps. Where it comes from is NOT known: neither rounding x^(4/3) by
 * value nor truncating the coefficients explains it. A frame passes with a difference of up to 32. */
#define SPU_MP3_TEST
#include "../spu_mp3.c"
#include <math.h>
#include <time.h>
#define LS 0x40000
static uint8_t a[2048 + LS], b[2048 + LS], w[LS];
typedef struct { uint8_t was[6912], mine[6912]; uint32_t nch; int n; } Stream;
static uint32_t reg(const uint8_t* g, int i) { uint32_t v; memcpy(&v, g + 16 * i, 4); return v; }
int main(int c, char** v)
{
    FILE* f = fopen(v[1], "rb"); static Stream st[64]; int ns = 0, k = 0, fresh = 0, bad = 0, field = 0, cmp = 0; long hist[5] = { 0 }; double err = 0, sig = 0, ms = 0; int worst = 0; (void)c;
    for (; fread(a, 1, sizeof a, f) == sizeof a && fread(b, 1, sizeof b, f) == sizeof b; k++) {
        const uint8_t *l = a + 2048, *m = b + 2048; const uint32_t d = reg(a, 3), nch = be(l + d + 28), at = be(l + d + 12);
        Stream* s = NULL; for (int i = 0; i < ns; i++) if (st[i].nch == nch && !memcmp(st[i].was, l + at, 3456 * nch)) s = &st[i];
        if (!s) { if (ns == 64) return 1; s = &st[ns++]; s->nch = nch; uint32_t z = 0; for (uint32_t i = 0; i < 3456 * nch; i++) z |= l[at + i]; if (!z) { s->n = 2; fresh++; } }
        memcpy(w, l, LS); memcpy(w + at, s->mine, 3456 * nch);
        struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); const int n = spu_mp3_frame(w, d, reg(a, 4), reg(a, 5)); clock_gettime(CLOCK_MONOTONIC, &t1); ms += (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (n != (int)reg(b, 3)) { printf("call %d: %d samples, not %u\n", k, n, reg(b, 3)); bad++; }
        for (int i = 0; i < 16; i++) if (be(w + d + 4 * i) != be(m + d + 4 * i)) { if (field++ < 5) printf("call %d: decoder[%d] %x, not %x\n", k, i, be(w + d + 4 * i), be(m + d + 4 * i)); }
        const uint32_t sy = be(l + d + 8) + 512; if (be(w + sy) != be(m + sy)) field++;
        if (s->n >= 2) { cmp++; for (uint32_t ch = 0; ch < nch; ch++) { const uint32_t o = be(l + reg(a, 5) + 4 * ch); int top = 0;
            for (int i = 0; i < n; i++) { const int x = (int16_t)__builtin_bswap16(*(uint16_t*)(w + o + 2 * i)), y = (int16_t)__builtin_bswap16(*(uint16_t*)(m + o + 2 * i)), e = abs(x - y); hist[e > 4 ? 4 : e]++; if (e > top) top = e; err += (double)e * e; sig += (double)y * y; }
            if (top > worst) worst = top;
            if (top > 32 && bad++ < 12) printf("call %d stream %d frame %d channel %u: off by %d\n", k, (int)(s - st), s->n, ch, top); } }
        memcpy(s->was, m + at, 3456 * nch); memcpy(s->mine, w + at, 3456 * nch); s->n++;
    }
    printf("%d frames, %d streams (%d from their start), %d compared: samples off by 0: %ld, 1: %ld, 2: %ld, 3: %ld, more: %ld (worst %d), signal/difference %.1f dB; %d fields differ; %.3f ms a frame\n", k, ns, fresh, cmp, hist[0], hist[1], hist[2], hist[3], hist[4], worst, 10 * log10(sig / (err + 1e-9)), field, ms / k);
    return bad || field;
}
