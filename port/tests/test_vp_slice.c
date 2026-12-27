/* rsx_vp_slice: random straight-line programs, the asked-for outputs with and without the other
 * instructions, and from the decoded form (rsx_vp_compile, rsx_vp_run).
 * clang -O1 -Itools/ps3recomp/include -Itools/ps3recomp/libs/video port/tests/test_vp_slice.c -o t.exe && ./t.exe */
#include <stdio.h>
#include <stdlib.h>
#include "rsx_vp_eval.h"
static u32 r32(void) { static unsigned long long s = 88172645463325252ull; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (u32)(s >> 16); }
int main(void)
{
    static const u32 ops[] = {0,1,2,3,4,5,6,7,9,10}; static float con[512][4]; float in[16][4];
    long ran = 0, kept = 0, total = 0, bad = 0, refused = 0, decoded = 0;
    for (int i = 0; i < 2048; i++) con[i / 4][i & 3] = (float)(int)(r32() % 200) / 50.f - 2.f;
    for (int c = 0; c < 200000; c++) {
        u8 uc[64 * 16]; const u32 n = 1 + r32() % 40;
        for (u32 k = 0; k < n; k++) {
            u32 d[4] = { r32(), r32(), r32(), r32() };
            d[0] |= 7u << 10; d[0] &= ~(1u << 13);
            d[0] = (d[0] & ~(63u << 15)) | (r32() % 3 ? r32() % 6 : 63u) << 15;
            d[1] = (d[1] & 0x3FFFFFu) | ops[r32() % 10] << 22 | (r32() % 5) << 27;
            d[3] = (d[3] & ~(63u << 7)) | (r32() % 3 ? r32() % 6 : 63u) << 7;
            if (r32() % 2) d[3] |= 31u << 2;
            d[3] &= ~3u; if (k == n - 1) d[3] |= 1u;
            /* sources from the first six temporaries when they are temporaries */
            d[1] &= ~(0u); 
            for (int w = 0; w < 4; w++) for (int b = 0; b < 4; b++) uc[k * 16 + w * 4 + b] = (u8)(d[w] >> (8 * b));
        }
        for (int i = 0; i < 64; i++) in[i / 4][i & 3] = (float)(int)(r32() % 200) / 50.f - 2.f;
        const u32 outs = 1u << (7 + r32() % 8) | (r32() % 4 ? 0 : 1u << (r32() % 16)); u32 keep[16]; float a[16][4], b[16][4];
        const int ok = rsx_vp_slice(uc, n * 16, outs, keep), full = rsx_vp_eval(uc, n * 16, NULL, (const float (*)[4])in, (const float (*)[4])con, a);
        if (!ok) { refused++; if (full) bad++; continue; }
        if (!full || !rsx_vp_eval(uc, n * 16, keep, (const float (*)[4])in, (const float (*)[4])con, b)) { bad++; continue; }
        for (int o = 0; o < 16; o++) if ((outs >> o) & 1u) for (int i = 0; i < 4; i++) if (memcmp(&a[o][i], &b[o][i], 4) && !(a[o][i] != a[o][i] && b[o][i] != b[o][i])) { bad++; o = 16; break; }
        static VpeProg pr; vpe_f4 q[16];
        if (!rsx_vp_compile(uc, n * 16, outs, &pr)) { bad++; continue; }
        rsx_vp_run(&pr, (const float (*)[4])in, (const float (*)[4])con, q);
        for (int o = 0; o < 16; o++) if ((outs >> o) & 1u) for (int i = 0; i < 4; i++) { const float y = q[o][i]; if (memcmp(&a[o][i], &y, 4) && !(a[o][i] != a[o][i] && y != y)) { decoded++; o = 16; break; } }
        ran++; total += n; for (u32 k = 0; k < n; k++) kept += (keep[k >> 5] >> (k & 31)) & 1u;
    }
    printf("%ld programs, %ld of %ld instructions kept, %ld refused, %ld wrong, %ld wrong decoded\n", ran, kept, total, refused, bad, decoded);
    return bad || decoded;
}
