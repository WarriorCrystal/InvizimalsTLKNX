/*
 * Story EBOOT: the movie player's display thread (vdispStart, 0x00343234) spins until a picture is due.
 *
 * It takes its lock, sees that a picture is waiting, lets go of the lock (return address 0x00343400), compares the
 * picture's time stamp with the clock and starts over: a whole core for as long as a movie runs. The PS3 had one to
 * spare next to its SPUs; the Switch has three, and decoding, colours and sound want them.
 * Coming round to that unlock again within half a millisecond is the spin: sleep for one. A picture is
 * shown at the next 60 Hz frame anyway. MOVIE_SPIN=1: as the game does it.
 */
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include "port_extension.h"
#include "lv2_syscall_table.h"

static lv2_syscall_fn s_unlock;
static int64_t movie_unlock(ppu_context* ctx)
{
    const bool spin = (uint32_t)ctx->lr == 0x00343400u;
    const int64_t rc = s_unlock(ctx);
    if (spin) {
        using namespace std::chrono;
        static thread_local steady_clock::time_point last;
        if (steady_clock::now() - last < microseconds(500)) std::this_thread::sleep_for(milliseconds(1));
        last = steady_clock::now();
    }
    return rc;
}
static void movie_start(const char*)
{
    if (getenv("MOVIE_SPIN") || !g_lv2_syscalls.handlers[104]) return;
    s_unlock = g_lv2_syscalls.handlers[104];
    g_lv2_syscalls.handlers[104] = movie_unlock;
}
namespace { struct Reg { Reg() { PortExtensionCallbacks cb{}; cb.start = movie_start; port_extension_register(&cb); } } s_reg; }
