// Debug-only function coverage for lifted code (FCOV_AT=<seconds>). After the
// given time, the first entry of every guest function never entered before is
// logged with its thread -- the path a single input event takes.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "win32_compat.h"
static uint8_t s_seen[0x400000 / 4];
static int s_state = -1; static ULONGLONG s_t0, s_at; static int s_n;
extern "C" void fcov_hit(uint32_t a)
{
    if (s_state == 0) return;
    if (s_state < 0) { const char* e = getenv("FCOV_AT"); if (!e) { s_state = 0; return; }
                       s_at = (ULONGLONG)(atof(e) * 1000.0); s_t0 = GetTickCount64(); s_state = 1; }
    uint32_t i = (a >> 2) & (sizeof s_seen - 1);
    if (s_seen[i]) return;
    s_seen[i] = 1;
    ULONGLONG t = GetTickCount64() - s_t0;
    if (t >= s_at && s_n < 200000) { s_n++;
        fprintf(stderr, "[FCOV] t=%.2f tid=%lu new fn 0x%08X\n", t / 1000.0, GetCurrentThreadId(), a); }
}
