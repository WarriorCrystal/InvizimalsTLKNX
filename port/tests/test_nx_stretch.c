/* test_nx_stretch.c <in.f32 stereo 48k> <seconds from> <seconds>: a recording played with every 40th block late.
 * Clicks = second difference far above what the same sound has around it. Old way (silence) against nx_stretch.c. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../switch/nx_stretch.h"
static int clicks(const float* x, int n)
{
    int c = 0; float e = 1e-4f;   /* running level of the second difference */
    for (int i = 2, hold = 0; i < n; i++) {
        const float d = fabsf(x[2 * i] - 2 * x[2 * i - 2] + x[2 * i - 4]);
        if (hold) hold--; else if (d > 8 * e && d > 0.004f) { c++; hold = 200; }
        e += (d - e) * 0.004f; if (e < 1e-4f) e = 1e-4f; }
    return c;
}
int main(int ac, char** av)
{
    FILE* f = fopen(av[1], "rb"); if (!f) return 2; (void)ac;
    const int n = atoi(av[3]) * 48000 / 256 * 256; float* x = malloc(sizeof(float) * 2 * n);
    fseek(f, atol(av[2]) * 48000 * 8, SEEK_SET); if (fread(x, 8, n, f) != (size_t)n) return 3; fclose(f);
    float *a = calloc(n * 8, 4), *b = calloc(n * 8, 4); int na = 0, nb = 0, late = 0;
    double worst = 0;
    for (int k = 0; k < n / 256; k++) {
        const float* in = x + 512 * k; const int gap = k % 40 == 39, low = k % 40 == 20;
        if (gap) { memset(a + 2 * na, 0, 2048); na += 256; late++; int m = nxs_conceal(b + 2 * nb); nb += m; }
        memcpy(a + 2 * na, in, 2048); na += 256;
        struct timespec t0, t1; timespec_get(&t0, TIME_UTC); nb += nxs_block(in, 256, low ? 0.0f : 2.0f, b + 2 * nb); timespec_get(&t1, TIME_UTC);
        const double us = (t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) / 1e3; if (us > worst) worst = us; }
    float pk = 0; for (int i = 0; i < 2 * n; i++) if (fabsf(x[i]) > pk) pk = fabsf(x[i]);
    printf("%s from %s s: peak %.3f, %d late, %d stretched; clicks: recording %d, silence %d, stretched %d; longer by %.1f %%; %.1f us worst\n",
           av[1], av[2], pk, late, late, clicks(x, n), clicks(a, na), clicks(b, nb), 100.0 * (nb - n) / n, worst);
    /* nothing asked for: bit for bit the input */
    nxs_reset(); int bad = 0; float o[NXS_MAX * 2];
    for (int k = 0; k < n / 256; k++) bad += nxs_block(x + 512 * k, 256, 2.0f, o) != 256 || memcmp(o, x + 512 * k, 2048);
    printf("on time: %d of %d blocks changed\n", bad, n / 256);
    f = fopen("runs/stretch_b.f32", "wb"); fwrite(b, 8, nb, f); fclose(f); f = fopen("runs/stretch_a.f32", "wb"); fwrite(a, 8, na, f); fclose(f);
    return bad != 0;
}
