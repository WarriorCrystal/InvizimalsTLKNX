/* nx_audio.c -- cellAudio's output on the Switch: audout, 48 kHz stereo s16, one
 * buffer per guest block (256 frames). All calls come from the mixing thread
 * (init and exit from the thread that starts and joins it).
 *
 * A device that stops consuming must not stop the guest: its sounds would never
 * end, and the game waits for them (unloading a sound bank). After 250 ms with
 * nothing played nx_audio_queued() answers -1, and the mixer paces on the clock. */
#include <switch.h>
#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <stdlib.h>
#include "nx_stretch.h"

#define FRAMES 256
#define NBUF   32
#define CUSHION 8    /* silent blocks (43 ms) put first into an empty queue, so a late block is not heard as a gap */
static AudioOutBuffer s_buf[NBUF];
static bool s_busy[NBUF];
static int  s_open, s_queued;
static u64  s_moved;      /* tick of the last buffer played, or of the first one queued */
static int  s_stuck;

int nx_audio_init(void)
{
    if (s_open) return 0;
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc) && R_FAILED(rc = audoutStartAudioOut())) audoutExit();
    if (R_FAILED(rc)) { printf("[nx] audout failed: 0x%X\n", rc); return -1; }
    for (int i = 0; i < NBUF; i++) {
        if (!s_buf[i].buffer) s_buf[i].buffer = memalign(0x1000, 0x1000);
        if (!s_buf[i].buffer) { audoutStopAudioOut(); audoutExit(); return -1; }
        s_buf[i].buffer_size = 0x1000; s_buf[i].data_size = FRAMES * 4; s_buf[i].data_offset = 0; s_buf[i].next = NULL;
        s_busy[i] = false;
    }
    s_queued = 0; s_stuck = 0; s_moved = armGetSystemTick(); s_open = 1;
    printf("[nx] audout open: %u Hz, %u channels\n", audoutGetSampleRate(), audoutGetChannelCount());
    return 0;
}
void nx_audio_exit(void)
{
    if (!s_open) return;
    s_open = 0; audoutStopAudioOut(); audoutExit();
}
static void reclaim(void)
{
    for (;;) {
        AudioOutBuffer* b = NULL; u32 n = 0;
        if (R_FAILED(audoutGetReleasedAudioOutBuffer(&b, &n)) || !n || !b) return;
        for (int i = 0; i < NBUF; i++) if (b == &s_buf[i] && s_busy[i]) { s_busy[i] = false; s_queued--; }
        s_moved = armGetSystemTick();
        if (s_stuck) { s_stuck = 0; printf("[nx] audout plays again\n"); }
    }
}
/* Frames waiting in the device, or -1 with no (working) device. */
int nx_audio_queued(void)
{
    if (!s_open) return -1;
    reclaim();
    if (!s_queued) s_moved = armGetSystemTick();
    else if (armTicksToNs(armGetSystemTick() - s_moved) > 250000000ull) {
        if (!s_stuck) { s_stuck = 1; printf("[nx] audout stopped playing (%d buffers queued)\n", s_queued); }
        return -1;
    }
    return s_queued * FRAMES;
}
static void append(const s16* o_)
{
    for (int i = 0; i < NBUF; i++) if (!s_busy[i]) {
        s16* o = s_buf[i].buffer;
        if (o_) memcpy(o, o_, FRAMES * 4); else memset(o, 0, FRAMES * 4);
        armDCacheFlush(o, FRAMES * 4);
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&s_buf[i]))) { s_busy[i] = true; s_queued++; }
        return;
    }
}
/* Any number of frames, handed on in whole buffers of FRAMES (the size audout is known to take); the rest waits
 * for the next call. */
static void put(const float* lr, int frames)
{
    static s16 part[FRAMES * 2]; static int have;
    { static FILE* f = (FILE*)-1; if (f == (FILE*)-1) { const char* e = getenv("AUDIO_OUT_WAV"); f = e ? fopen(e, "wb") : NULL; }
      if (f) fwrite(lr, 8, (size_t)frames, f); }   /* what is played, raw f32 stereo */
    for (int k = 0; k < frames; k++) {
        for (int c = 0; c < 2; c++) { const float v = lr[2 * k + c] * 32767.0f;
            part[2 * have + c] = v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : v == v ? (s16)v : 0; }
        if (++have == FRAMES) { append(part); have = 0; }
    }
}
unsigned nx_audio_stretched, nx_audio_repeated;   /* AUDIO_RATE */
/* How well a place has to suit to stretch the sound there, by the blocks queued (8 to 10 with an engine on time):
 * once there are fewer than AUDIO_STRETCH (7) until 10 are back; the less there is left the less choosy, under 3
 * anywhere. 0: never, and no repeating. */
static int stretching(void) { static int n = -1; if (n < 0) { const char* e = getenv("AUDIO_STRETCH"); n = e ? atoi(e) : 7; } return n; }
static float choosy(int q)
{
    static int late; if (q < stretching()) late = 1; else if (q >= 10) late = 0;
    return !late ? 2.0f : q < 3 ? 0.0f : q < 4 ? 0.6f : q < 5 ? 0.8f : q < 7 ? 0.9f : 0.95f;
}
void nx_audio_submit(const float* lr, unsigned frames)
{
    static float out[NXS_MAX * 2];
    if (!s_open || frames != FRAMES) return;
    reclaim();
    if (!s_queued) { for (int i = 0; i < CUSHION; i++) append(NULL); nxs_reset(); }
    const int n = nxs_block(lr, FRAMES, choosy(s_queued), out);
    if (n > FRAMES) nx_audio_stretched++;
    put(out, n);
}
/* The engine has nothing and the queue is nearly empty: 1 if the sound was carried on for a few milliseconds. */
int nx_audio_conceal(void)
{
    static float out[NXS_MAX * 2];
    if (!s_open || !stretching()) return 0;
    const int n = nxs_conceal(out); if (!n) return 0;
    nx_audio_repeated++; put(out, n); reclaim();
    return 1;
}
