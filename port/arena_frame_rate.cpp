/*
 * Battle Mode (ARENA.elf): optional 60 fps.
 *
 * The main loop (func_00034CB8) runs in one of two modes, picked by the byte
 * at 0x0047AB04:
 *   0  variable step: one update per frame with the measured frame time
 *      (clamped), then a frame -- the rate follows the display;
 *   1  fixed step: an accumulator runs updates of the step at 0x0043022C.
 * func_0003515C(r3 = mode, f1 = step) sets both. Its caller reads the
 * "gpu_mode" / "vsync" setting: 0 or absent and 1 select mode 0 at 1/60 s,
 * 2 selects mode 1 at 1/30 s. The game ships with 2, so battles are 30 fps.
 *
 * ARENA_60FPS=1 (settings.ini: battle_60fps = 1) passes mode 0 at 1/60 s
 * whatever the setting asked for, the game's own 60 Hz path. It is opt-in:
 * the shipped game never ran that way, so gameplay timing is the player's
 * call to check.
 *
 *   0x0003515C  *(u8*)0x0047AB04 = r3; *(float*)0x0043022C = (float)f1
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include "ppu_recomp.h"

void func_0003515C(ppu_context* ctx)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("ARENA_60FPS");
        on = (e && *e && *e != '0') ? 1 : 0;
    }
    uint32_t mode = (uint32_t)ctx->gpr[3] & 0xFF;
    float step = (float)ctx->fpr[1];
    if (on) {
        if (mode != 0 || step != 1.0f / 60.0f)
            fprintf(stderr, "[arena] 60 fps: mode %u step %.4f -> variable step 1/60\n", mode, step);
        mode = 0; step = 1.0f / 60.0f;
    }
    vm_write8(0x0047AB04u, (uint8_t)mode);
    uint32_t w; memcpy(&w, &step, 4);
    vm_write32(0x0043022Cu, w);
}

/*
 * func_00041E14(r3 = &last): seconds since `last` (microseconds, low word), and last = now.
 *
 * In mode 1 the main loop calls this over and over until the accumulator at 0x00430238 passes the step:
 * a third of its time on the Switch went into reading the clock, on a core other threads had work for.
 * Called from that loop (return address 0x00034D1C), sleep until the step is due. What is slept is counted
 * by the clock like any other time, so the steps stay where they were. ARENA_STEP_SLEEP=0: spin as before.
 */
#ifndef _WIN32
#include <time.h>
#endif
extern "C" uint64_t ps3_system_time_us(void);   /* sys_time_get_system_time's clock */
static float vm_f32(uint32_t a) { uint32_t w = (uint32_t)vm_read32(a); float f; memcpy(&f, &w, 4); return f; }

void func_00041E14(ppu_context* ctx)
{
    const uint32_t at = (uint32_t)ctx->gpr[3], last = (uint32_t)vm_read32(at);
    const float unit = vm_f32(0x00483134u);
#ifndef _WIN32
    static int on = -1;
    if (on < 0) { const char* e = getenv("ARENA_STEP_SLEEP"); on = !(e && *e == '0'); }
    if (on && (uint32_t)ctx->lr == 0x00034D1Cu && vm_read8(0x0047AB04u) && unit > 0.5e-6f && unit < 2e-6f) {
        const float left = (vm_f32(0x0043022Cu) - vm_f32(0x00430238u)) / unit;
        const int32_t gone = (int32_t)((uint32_t)ps3_system_time_us() - last);
        /* the step runs once the sum is past it, hence a little more */
        if (gone >= 0 && left > 0 && left < 100000.0f) {
            const int32_t us = (int32_t)left + 5 - gone;
            if (us > 30) { struct timespec t = { 0, us * 1000L }; nanosleep(&t, NULL); }
        }
    }
#endif
    const uint32_t now = (uint32_t)ps3_system_time_us();
    vm_write32(at, now);
    ctx->gpr[3] = now;
    ctx->fpr[1] = (double)((float)(uint32_t)(now - last) * unit);
}
