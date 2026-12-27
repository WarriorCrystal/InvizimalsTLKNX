/*
 * Battle Mode (ARENA.elf), for testing: every fight in one arena.
 *
 * func_001781D0(r3 = scenario manager, r4 = number) returns the arena with that number: *(r3 + 0x10) is the array,
 * 0x970 bytes each (+4 number, +8 name), *(r3 + 0x18) how many. ARENA_PICK=<part of the name> (fire, ice, sky ...)
 * answers with that one whatever was asked for, locked or not; ARENA_PICK=list only names them in the log.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include "ppu_recomp.h"

void func_001781D0(ppu_context* ctx)
{
    const uint32_t m = (uint32_t)ctx->gpr[3], id = (uint32_t)ctx->gpr[4], a = (uint32_t)vm_read32(m + 0x10), n = (uint32_t)vm_read32(m + 0x18);
    static const char* pick = getenv("ARENA_PICK"); static bool said;
    uint32_t r = 0;
    for (uint32_t i = 0; i < n && !r; i++) if ((uint32_t)vm_read32(a + i * 0x970 + 4) == id) r = a + i * 0x970;
    if (pick && *pick && r) {
        for (uint32_t i = 0; i < n; i++) {
            char s[64]; const uint32_t p = (uint32_t)vm_read32(a + i * 0x970 + 8); unsigned k = 0;
            for (; p && k < sizeof s - 1 && (s[k] = (char)vm_read8(p + k)); k++) {}
            s[k] = 0; if (!said) fprintf(stderr, "[arena] %u: number %u, %s\n", i, (uint32_t)vm_read32(a + i * 0x970 + 4), s);
            if (strstr(s, pick)) r = a + i * 0x970;
        }
        said = true;
    }
    ctx->gpr[3] = r;
}
