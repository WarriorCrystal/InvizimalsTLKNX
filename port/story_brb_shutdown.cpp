/*
 * Story EBOOT: the "brb" client thread could hang the exit to Battle Mode.
 *
 * The brb object (driver thread, client thread, a timer queue, and an event
 * port connected to the client's queue) is shut down by func_003AB650:
 *
 *   state &= ~2              (func_003CC040, below)
 *   join driver              -- it wakes on the timer queue and sees the state
 *   stop/destroy timer, destroy the timer queue
 *   join client              -- waits on the port's queue with no timeout
 *   disconnect/destroy the port, destroy the client's queue
 *
 * The client checks the state only after an event arrives, and events come
 * from the driver only when it has something to send. Nothing sends a final
 * one, so the client sleeps forever unless an ordinary event happens to land
 * after the state change: selecting Battle Mode froze the game on a black
 * screen on some runs and reached Arena on others. The handover
 * (sys_game_process_exitspawn2) comes after this shutdown.
 *
 * The replacement clears the bit as before and then sends the client one
 * empty event (data1 = 0: no messages to handle), so it re-reads the state and
 * returns. BRB_NO_WAKE=1 restores the original behaviour.
 *
 *   0x003CC040  clear bit 1 of *(u32*)r3, return 0
 *   brb object: +0x00 state (3 = running), +0x58 event port id
 */
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include "ppu_recomp.h"

extern "C" int64_t sys_event_port_send(ppu_context* ctx);

void func_003CC040(ppu_context* ctx)
{
    const uint32_t obj = (uint32_t)ctx->gpr[3];
    const uint32_t state = vm_read32(obj);
    vm_write32(obj, state & ~2u);
    ctx->gpr[3] = 0;

    static int off = -1;
    if (off < 0) off = getenv("BRB_NO_WAKE") ? 1 : 0;
    if (off || (state & 3u) != 3u) return;
    const uint32_t port = vm_read32(obj + 0x58);
    if (port == 0xFFFFFFFFu || port == 0) return;
    ppu_context tmp = *ctx;
    tmp.gpr[3] = port;
    tmp.gpr[4] = 0; tmp.gpr[5] = 0; tmp.gpr[6] = 0;
    const int64_t rc = sys_event_port_send(&tmp);
    fprintf(stderr, "[brb] shutdown: woke the client through port %u (rc=%lld)\n",
            port, (long long)rc);
}
