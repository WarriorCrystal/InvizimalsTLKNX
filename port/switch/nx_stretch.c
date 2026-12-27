/* nx_stretch.c -- the sound goes on when the game's sound engine is late.
 *
 * A block that does not come in time used to be played as 5 ms of silence: a click. As voice-over-IP receivers
 * do, make what is there last a little longer instead. While the queue is short, one period of the sound just
 * played is put in before the next block, cut where the wave repeats itself, so nothing jumps and the pitch
 * stays (nxs_block). The seam is heard where the wave does not repeat itself (a consonant, a drum), so with some
 * blocks still queued only good places are taken, and any place only when there is no more time to choose.
 * If the queue is about to run dry with no next block at all, the last period is played
 * again, softer each time (nxs_conceal). Nothing is touched while the engine is on time.
 *
 * Plain C on interleaved stereo float, no Switch calls: port/tests/test_nx_stretch.c. */
#include <math.h>
#include <string.h>
#include "nx_stretch.h"

#define HIST 2048          /* frames remembered */
#define WIN  256           /* frames compared, and crossfaded (5.3 ms) */
#define LMIN 160           /* the shortest and longest period put in: 3.3 to 20 ms */
#define LMAX 960
static float h[HIST * 2];  /* what was played, the newest last */
float nxs_like;            /* how alike the two sides of the last seam were, 1: the same */
static float g = 1.0f;     /* how loud the last repetition ended (1: nothing repeated) */

static void remember(const float* x, int n)
{
    memmove(h, h + 2 * n, sizeof(float) * 2 * (size_t)(HIST - n));
    memcpy(h + 2 * (HIST - n), x, sizeof(float) * 2 * (size_t)n);
}
/* The period L whose WIN frames from `at` (counted back from the end of h, plus L) are most like ref. */
static int period(const float* ref, int at)
{
    static float r[WIN], m[HIST];   /* the two channels added: one pitch for both */
    float best = -2.0f, xx = 1e-7f; int bl = LMAX;
    for (int i = 0; i < WIN; i++) { r[i] = ref[2 * i] + ref[2 * i + 1]; xx += r[i] * r[i]; }
    for (int i = HIST - at - LMAX; i < HIST - at - LMIN + WIN && i < HIST; i++) m[i] = h[2 * i] + h[2 * i + 1];
    for (int step = 8, lo = LMIN > WIN - at ? LMIN : WIN - at, hi = LMAX, l0 = lo; step; step = step == 8 ? 1 : 0) {
        for (int L = lo; L <= hi; L += step) {
            const float* p = m + HIST - at - L; float xy = 0, yy = 1e-7f; const int by = step == 8 ? 4 : 1;
            for (int i = 0; i < WIN; i += by) { xy += r[i] * p[i]; yy += p[i] * p[i]; }
            const float c = xy * (float)by / sqrtf(xx * yy * (float)by);
            if (c > best) { best = c; bl = L; }
        }
        lo = bl - 7 < l0 ? l0 : bl - 7; hi = bl + 7 > LMAX ? LMAX : bl + 7; if (step == 8) best = -2.0f;
    }
    nxs_like = xx < WIN * 1e-7f ? 1.0f : best < 0 ? 0 : best > 1 ? 1 : best;
    return bl;
}
/* a goes over into b, i of WIN: in step a plain crossfade keeps the level, unlike sounds need their powers to add up */
static void fade(int i, float* a, float* b)
{
    const float r = (float)(i + 1) / (WIN + 1), t = r * r * (3 - 2 * r), k = 1.0f / sqrtf(1 - 2 * t * (1 - t) * (1 - nxs_like));
    *a = (1 - t) * k; *b = t * k;
}
/* The next block (n = 256 frames) into out, a period longer where the wave is at least `like` like itself
 * (above 1: never, 0: here in any case). Returns the frames written, n + LMAX at most. */
int nxs_block(const float* in, int n, float like, float* out)
{
    int m = 0; float a, b;
    if (g < 1.0f) {   /* after repetitions: from where they were heading into the block */
        const int L = period(h + 2 * (HIST - WIN), WIN); const float* p = h + 2 * (HIST - L); nxs_like = 0;
        memcpy(out, in, sizeof(float) * 2 * (size_t)n);
        for (int i = 0; i < WIN && i < L; i++) { fade(i, &a, &b);
            out[2 * i] = in[2 * i] * b + p[2 * i] * a * g; out[2 * i + 1] = in[2 * i + 1] * b + p[2 * i + 1] * a * g; }
        g = 1.0f; m = n;
    } else {
        /* x[t-L..t) once more before the block. It ends where the block begins, so only its start needs a
         * seam: from the block's own first frames into the period */
        if (like <= 1.0f && (m = period(in, 0)) && nxs_like < like) m = 0;
        if (m) {
            memcpy(out, h + 2 * (HIST - m), sizeof(float) * 2 * (size_t)m);
            for (int i = 0; i < WIN; i++) { fade(i, &a, &b);
                out[2 * i] = out[2 * i] * b + in[2 * i] * a; out[2 * i + 1] = out[2 * i + 1] * b + in[2 * i + 1] * a; }
        }
        memcpy(out + 2 * m, in, sizeof(float) * 2 * (size_t)n); m += n;
    }
    remember(out + 2 * (m - n), n);
    return m;
}
/* No block: the last period again, going down. Returns the frames written (LMAX at most), 0 when there is
 * nothing to go on with: silence, or repeated often enough. */
int nxs_conceal(float* out)
{
    float pk = 0; for (int i = 2 * (HIST - WIN * 2); i < HIST * 2; i++) { const float a = fabsf(h[i]); if (a > pk) pk = a; }
    if (pk < 0.001f || g < 0.2f) return 0;
    const int L = period(h + 2 * (HIST - WIN), WIN); const float* p = h + 2 * (HIST - L);
    const float d0 = h[2 * HIST - 2] - h[2 * (HIST - L) - 2], d1 = h[2 * HIST - 1] - h[2 * (HIST - L) - 1];   /* what the seam is off by */
    for (int i = 0; i < L; i++) {
        const float f = 1.0f - 0.4f * (float)(i + 1) / (float)L, s = i < 128 ? 1.0f - (float)(i + 1) / 128 : 0.0f;
        out[2 * i] = (p[2 * i] + d0 * s) * f; out[2 * i + 1] = (p[2 * i + 1] + d1 * s) * f; }
    g *= 0.6f; remember(out, L);
    return L;
}
void nxs_reset(void) { memset(h, 0, sizeof h); g = 1.0f; }
