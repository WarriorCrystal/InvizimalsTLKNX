/* spu_mixskip.c -- Story's sound: buses with nothing on them are not mixed.
 *
 * The mixer (job module 9936, function 0x24990) runs once per bus and sound block: effects over the
 * bus, then its sum into the main mix. There are eight buses and the game plays on two or three of
 * them; for the rest it filters 6 KB of zeros and writes the mix back as it was. The last step, code
 * at 0x15860, is half of what such a job costs.
 *
 * That one function is answered from memory when a run of it is certain to do nothing. All it can
 * read is compared: the bus (must be zeros), the parameters and the state, the module's data and the
 * job's own stack frame. Apart from clocks (block time and number, output address) every byte must be
 * what it was in earlier runs of the same bus that left the mix and the state as they were, LEARN of
 * them in a row (new parameters carry a time and may wait a block or two for it). The few words of
 * bookkeeping it leaves in the module's data are put there; the job around it (its transfers, its
 * signals to the job manager) runs as always. Anything new, or a tail still ringing out, and the real
 * code runs; every REFRESH-th call it does so anyway.
 * And with strike(), most of such jobs do not run at all.
 * SPU_MIXSKIP=0: off. SPU_STRIKE=0: every job runs, only the function is answered. =2: always run, and report the calls the shortcut would have got wrong. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_dma.h"

#define IMAGE 201                  /* jobmods_register.c's number for the module */
#define FN_BUS 0x24990u
#define BUS_LS 0x28000u            /* the bus in local store */
#define BUS_N 6144u
#define PAR_N 384u
#define STA_N 2816u
#define DAT_LS 0x24C00u            /* the module's variables */
#define DAT_N 0x13C0u
#define SP 0x3F640u                /* the job's stack frame; what is above belongs to its callers */
#define STK_N 0x2C0u
/* A word of a caller's own, 0 or 1 by where the job's blocks lie. The function is given fixed addresses in the module's
 * data only, never this one's; taken as something it reads, it kept half of all silent buses from ever being learnt.
 * With =2 it holds a different value in every run compared. */
#define OWN 0x78u
#define ALL_N (DAT_N + STK_N + PAR_N + STA_N)
#define LEARN 8
#define REFRESH 64

void jobmod_9936a9a1c359_e16B00_spu_func_00015860(spu_context* ctx);
void spu_begin_image(int image_id);
void spu_register_function(uint32_t addr, void (*fn)(spu_context*));
extern uint8_t* vm_base;

typedef struct { uint32_t bus, odd, r3; int expect; unsigned good, since, used; uint8_t in[ALL_N], out[DAT_N + STK_N]; } Slot;
static Slot s_slot[16];
static spu_context* s_owner;
static int s_mode = -1;
static unsigned s_jobs, s_silent, s_skipped, s_struck, s_checked, s_wrong, s_fresh;
static void strike(const spu_context* ctx);
static void clocks(void);
static unsigned k_checked, k_wrong;
static void new_block(uint8_t* ls, uint32_t sta);
static uint32_t s_line;            /* the line of the list looked through last in this block */
static unsigned l_first, l_later, l_wait, l_at[16], l_no[6];   /* l_no: why a line was left alone; for the log */

static int zero(const uint8_t* p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 64) {
        uint64_t q[8]; memcpy(q, p + i, 64);
        if (q[0] | q[1] | q[2] | q[3] | q[4] | q[5] | q[6] | q[7]) return 0;
    }
    return 1;
}
/* equal but for the clock, word 3 */
static int same(const uint8_t* a, const uint8_t* b, uint32_t n) { return !memcmp(a, b, 12) && !memcmp(a + 16, b + 16, n - 16); }
static uint32_t rd(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* everything it reads but the bus; the clocks blanked */
static void gather(const uint8_t* ls, uint32_t par, uint32_t sta, uint8_t* o)
{
    static const uint32_t clocks[] = { 0x25C84u, 0x25C8Cu, 0x25C90u, 0x25CA8u };
    memcpy(o, ls + DAT_LS, DAT_N); memcpy(o + DAT_N, ls + SP, STK_N);
    memcpy(o + DAT_N + STK_N, ls + par, PAR_N); memcpy(o + DAT_N + STK_N + PAR_N, ls + sta, STA_N);
    for (unsigned i = 0; i < sizeof clocks / sizeof *clocks; i++) memset(o + clocks[i] - DAT_LS, 0, 4);
    memset(o + DAT_N + STK_N + 12, 0, 4); memset(o + DAT_N + STK_N + PAR_N + 12, 0, 4);
    memset(o + DAT_N + OWN, 0, 4);
}

static void lines_say(void)
{
    char l[240]; int o = 0; for (int i = 0; i < 16; i++) o += snprintf(l + o, sizeof l - o, " %u", l_at[i]);
    fprintf(stderr, "[mixskip] places%s; left alone: chain %u, bus to bus %u, silent but new %u, sounding %u, reverb %u, no jobs %u\n", l, l_no[0], l_no[1], l_no[2], l_no[3], l_no[4], l_no[5]);
}
static void bus_mix(spu_context* ctx)
{
    if (s_mode < 0) { const char* e = getenv("SPU_MIXSKIP"); s_mode = e && *e ? atoi(e) : 1; }
    uint8_t* const ls = ctx->ls;
    if (!s_mode || (s_owner && s_owner != ctx) || (ctx->gpr[1]._u32[0] & SPU_LS_MASK) != SP || ctx->gpr[3]._u32[0] != 0x25190u ||
        ctx->gpr[4]._u32[0] != 0x25250u || ctx->gpr[5]._u32[0] != 0x25C80u) goto real;
    s_owner = ctx;
    {
    /* whose job this is the module says itself (the manager's place in the list may be a job further, and the next
     * job's two blocks are here already): of the two places a job's blocks can be in, the one that names this bus */
    const uint32_t bus = rd(ls + 0x25280u), odd = rd(ls + 0x26018u) == bus && rd(ls + 0x27428u) == bus;
    if (odd && rd(ls + 0x26418u) == bus) goto real;
    const uint32_t par = odd ? 0x26000u : 0x26400u, sta = odd ? 0x27400u : 0x26800u, mix = rd(ls + par + 32);
    /* laid out as expected: both blocks name the bus */
    if (rd(ls + par + 24) != bus || rd(ls + sta + 40) != bus || (bus | mix) & 127u || bus < 0x10000u || mix < 0x10000u || bus >= 0x40000000u || mix >= 0x40000000u) goto real;
    if (++s_jobs % 10000 == 0)
        fprintf(stderr, "[mixskip] %u buses mixed, %u silent, %u answered without running, %u taken off the list, %u checked, %u wrong (%u places used); lines %u first, %u later, %u waited for\n", s_jobs,
                s_silent, s_skipped, s_struck, s_checked, s_wrong, s_fresh, l_first, l_later, l_wait), lines_say();
    Slot* s = 0;
    for (unsigned i = 0; i < 16; i++) if (s_slot[i].bus == bus && s_slot[i].odd == odd) s = &s_slot[i];
    if (!s) {   /* a new one, in the place of the one longest not seen */
        s = s_slot; for (unsigned i = 1; i < 16; i++) if (s_slot[i].used < s->used) s = &s_slot[i];
        s->bus = bus; s->odd = odd; s->good = s->since = 0; s->expect = 0; s_fresh++;
    }
    s->used = s_jobs;
    new_block(ls, sta);
    if (s_line != rd(ls + 0x14F0u)) strike(ctx);
    /* Which of the two places a job's blocks get does not go by its parity alone (it shifts with the number of voices),
     * so a job struck by what one slot knows may come back in the other: these two count for the bus. */
    int expect = 0; unsigned since = 0;
    for (unsigned i = 0; i < 16; i++) if (s_slot[i].bus == bus) { expect |= s_slot[i].expect; s_slot[i].expect = 0; if (s_slot[i].since > since) since = s_slot[i].since; }
    if (!zero(ls + BUS_LS, BUS_N)) { if (expect && s_wrong++ < 20) fprintf(stderr, "[mixskip] bus %X: not silent after all\n", bus); goto real; }
    s_silent++;
    static uint8_t in[ALL_N], in2[ALL_N], mix0[BUS_N];
    gather(ls, par, sta, in);
    const int known = s->good && !memcmp(in, s->in, ALL_N), would = known && s->good >= LEARN;
    {   /* SPU_MIXWHY=1: what makes a silent bus look new, by place */
        static int why = -1; if (why < 0) why = getenv("SPU_MIXWHY") != NULL;
        if (why && !would) {
            static struct { uint32_t at; unsigned n; uint32_t a, b, bus; } h[64]; static unsigned nh, tot, learn, bad0;
            tot++; if (known) learn++; else if (!s->good) bad0++;
            if (!known) for (uint32_t i = 0, k = 0; i < ALL_N && k < 6; i += 4) if (memcmp(in + i, s->in + i, 4)) {
                unsigned x = 0; while (x < nh && h[x].at != i) x++;
                if (x == nh && nh < 64) h[nh++].at = i;
                if (x < nh) { h[x].n++; h[x].a = rd(s->in + i); h[x].b = rd(in + i); h[x].bus = bus; } k++; }
            if (tot % 2000 == 0) { fprintf(stderr, "[mixwhy] %u not answered: %u learning, %u after a run that did something\n", tot, learn, bad0);
                for (unsigned x = 0; x < nh; x++) if (h[x].n > tot / 100) { const uint32_t i = h[x].at; const char* r = i < DAT_N ? "data" : i < DAT_N + STK_N ? "stack" : i < DAT_N + STK_N + PAR_N ? "param" : "state";
                    fprintf(stderr, "[mixwhy]   %s+%X: %u times, last %08X -> %08X bus %X\n", r, i < DAT_N ? DAT_LS + i : i < DAT_N + STK_N ? i - DAT_N : i < DAT_N + STK_N + PAR_N ? i - DAT_N - STK_N : i - DAT_N - STK_N - PAR_N, h[x].n, h[x].a, h[x].b, h[x].bus); } } } }
    if (would && s_mode == 1 && since + 1 < REFRESH) {
        s->since = since + 1;
        for (uint32_t i = 0; i < DAT_N + STK_N; i += 16)
            if (memcmp(s->in + i, s->out + i, 16)) memcpy(ls + (i < DAT_N ? DAT_LS + i : SP + i - DAT_N), s->out + i, 16);
        ctx->gpr[3] = spu_make_preferred_u32(s->r3);
        s_skipped++;
        SPU_RET(ctx);
    }
    for (unsigned i = 0; i < 16; i++) if (s_slot[i].bus == bus) s_slot[i].since = 0;
    const uint32_t ret = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    const unsigned good = known ? s->good : 0;
    uint8_t clk[16]; memcpy(clk, ls + sta, 16);
    memcpy(mix0, vm_base + mix, BUS_N);
    s->good = 0;
    uint8_t own[4], junk[4]; memcpy(own, ls + SP + OWN, 4); memcpy(junk, own, 4);
    if (s_mode == 2) { static const uint32_t v[4] = { 0, 0x01000000u, 0xFFFFFFFFu, 0x5AA53CC3u }; static unsigned k; memcpy(junk, &v[k++ & 3], 4); memcpy(ls + SP + OWN, junk, 4); }
    jobmod_9936a9a1c359_e16B00_spu_func_00015860(ctx);
    spu_drain_call(ctx, ret);
    const int moved = memcmp(ls + SP + OWN, junk, 4) != 0;
    if (!moved) memcpy(ls + SP + OWN, own, 4);
    if ((ctx->pc & SPU_LS_MASK) != ret) return;
    gather(ls, par, sta, in2);
    int bad = memcmp(mix0, vm_base + mix, BUS_N) ? 1 : 0;                                    /* it was heard */
    if (memcmp(in + DAT_N + STK_N, in2 + DAT_N + STK_N, PAR_N + STA_N) || memcmp(clk, ls + sta, 16)) bad |= 2;   /* its state moved */
    if (!zero(ls + BUS_LS, BUS_N) || !zero(vm_base + bus, BUS_N)) bad |= 4;
    if (known && (memcmp(in2, s->out, DAT_N + STK_N) || ctx->gpr[3]._u32[0] != s->r3)) bad |= 8;        /* other bookkeeping */
    /* a clock and a changed word in one 16-byte piece could not be put back whole */
    for (uint32_t i = 0x25C80u - DAT_LS; i < 0x25CB0u - DAT_LS; i += 16) if (memcmp(in + i, in2 + i, 16)) bad |= 16;
    if (moved || memcmp(in + DAT_N + (OWN & ~15u), in2 + DAT_N + (OWN & ~15u), 16)) bad |= 16;   /* nor could the caller's word */
    if (would || expect) {   /* (the module's variables may differ from what they were; what counts is that nothing came of it) */
        if (!(would ? bad : bad & 7)) s_checked++;
        else if (s_wrong++ < 20) fprintf(stderr, "[mixskip] bus %X: a call the shortcut answers did something (%d)\n", bus, bad);
    }
    { static unsigned bt[32], bn; static int why = -1; if (why < 0) why = getenv("SPU_MIXWHY") != NULL;
      if (why) { bt[bad & 31]++; if (++bn % 2000 == 0) { fprintf(stderr, "[mixwhy] results:"); for (int i = 0; i < 32; i++) if (bt[i]) fprintf(stderr, " %d:%u", i, bt[i]); fprintf(stderr, "\n"); } } }
    if (bad && !(bad == 8)) return;
    s->good = bad ? 1 : good + 1; s->r3 = ctx->gpr[3]._u32[0];
    memcpy(s->in, in, ALL_N); memcpy(s->out, in2, DAT_N + STK_N);
    return;
    }
real:
    jobmod_9936a9a1c359_e16B00_spu_func_00015860(ctx);
}

/* The same for the reverbs (function 0x241E0). The game keeps two, to fade from one place's to the next's,
 * and mostly one of them has nothing in it; it is the dearest job there is. 0x165A8 fetches the echoes from
 * the delay lines, 0x154A0 makes the reverb and stores new ones. A reverb whose input was silent and whose
 * output and stored echoes were zeros for QUIET blocks (2 s; the lines hold less than half of that) has
 * zeros everywhere. It is then left standing: neither function runs, and its state stays as it was, clock
 * apart. What stands still with it is where the lines are being written (all zeros) and the slow swing of
 * the echo times (which moves nothing); it goes on from there with the first sound. */
#define FN_REV 0x241E0u
#define QUIET 375
#define VAR_LS 0x23B00u
#define VAR_N 0x24C0u              /* to 0x25FC0, the module's variables with the reverb's own */
#define REV_N (VAR_N + STK_N)
#define RSTA_N 5632u

void jobmod_9936a9a1c359_e16B00_spu_func_000165A8(spu_context* ctx);
void jobmod_9936a9a1c359_e16B00_spu_func_000154A0(spu_context* ctx);

typedef struct { uint32_t bus, odd; int expect; unsigned quiet, same, since, used; uint8_t par[PAR_N], sta[RSTA_N], in[2][REV_N], out[2][REV_N]; } Rev;
static Rev s_rev[8];
static struct { Rev* r; int would, skip, same; uint32_t par, sta, mix; uint8_t in[2][REV_N], out[2][REV_N]; } s_rr;
static unsigned r_jobs, r_silent, r_skipped, r_struck, r_checked, r_wrong;

static void vars(const uint8_t* ls, uint8_t* o)
{
    static const uint32_t clocks[] = { 0x25C84u, 0x25C8Cu, 0x25C90u, 0x25CA8u };
    memcpy(o, ls + VAR_LS, VAR_N); memcpy(o + VAR_N, ls + SP, STK_N);
    for (unsigned i = 0; i < 4; i++) memset(o + clocks[i] - VAR_LS, 0, 4);
}
/* what a run changes, word by word (a clock may share a register with it) */
static void replay(uint8_t* ls, const uint8_t* in, const uint8_t* out)
{
    for (uint32_t i = 0; i < REV_N; i += 16)
        if (memcmp(in + i, out + i, 16))
            for (uint32_t k = i; k < i + 16; k += 4)
                if (memcmp(in + k, out + k, 4)) memcpy(ls + (k < VAR_N ? VAR_LS + k : SP + k - VAR_N), out + k, 4);
}
static int frame_ok(spu_context* ctx)
{
    return (ctx->gpr[1]._u32[0] & SPU_LS_MASK) == SP && ctx->gpr[3]._u32[0] == 0x25190u && ctx->gpr[4]._u32[0] == 0x25250u &&
           ctx->gpr[5]._u32[0] == 0x25C80u;
}

static void rev_fetch(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    s_rr.r = 0;
    if (s_mode < 0) { const char* e = getenv("SPU_MIXSKIP"); s_mode = e && *e ? atoi(e) : 1; }
    if (s_mode && (!s_owner || s_owner == ctx) && frame_ok(ctx)) {
        s_owner = ctx;
        const uint32_t a = spu_ls_read32(ctx, 0x1360) & SPU_LS_MASK;
        if (spu_ls_read32(ctx, a) == FN_REV) {
            const uint32_t odd = spu_ls_read32(ctx, a + 8) & 1u, par = odd ? 0x26400u : 0x26000u, sta = odd ? 0x26800u : 0x28000u;
            const uint32_t bus = rd(ls + par + 24), mix = rd(ls + par + 32);
            if (rd(ls + sta + 40) == bus && rd(ls + 0x25280u) == bus && !((bus | mix) & 127u) && bus >= 0x10000u && mix >= 0x10000u && bus < 0x40000000u && mix < 0x40000000u) {
                Rev* r = 0;
                for (unsigned i = 0; i < 8; i++) if (s_rev[i].bus == bus && s_rev[i].odd == odd) r = &s_rev[i];
                if (!r) {
                    r = s_rev; for (unsigned i = 1; i < 8; i++) if (s_rev[i].used < r->used) r = &s_rev[i];
                    r->bus = bus; r->odd = odd; r->quiet = r->same = r->since = 0; r->expect = 0; s_fresh++;
                }
                r->used = r_jobs + 1;
                if (++r_jobs % 10000 == 0)
                    fprintf(stderr, "[mixskip] %u reverbs, %u silent, %u left standing, %u taken off the list, %u checked, %u wrong; clocks %u right, %u wrong\n",
                            r_jobs, r_silent, r_skipped, r_struck, r_checked, r_wrong, k_checked, k_wrong);
                new_block(ls, sta);
                strike(ctx);
                const int expect = r && r->expect;
                if (r) r->expect = 0;
                if (r && !zero(ls + 0x29800u, 1024)) { r->quiet = 0; r = 0; }
                if (r) {
                    r_silent++;
                    vars(ls, s_rr.in[0]);
                    s_rr.r = r; s_rr.par = par; s_rr.sta = sta; s_rr.mix = mix;
                    s_rr.same = same(ls + par, r->par, PAR_N) && !memcmp(s_rr.in[0], r->in[0], REV_N);
                    s_rr.would = s_rr.same && r->quiet >= QUIET && r->same >= LEARN && same(ls + sta, r->sta, RSTA_N);
                    if (expect && !s_rr.would && r_wrong++ < 20) fprintf(stderr, "[mixskip] reverb %X: not as it was after all\n", bus);
                    s_rr.skip = s_rr.would && s_mode == 1 && ++r->since < REFRESH;
                    if (s_rr.skip) { replay(ls, r->in[0], r->out[0]); SPU_RET(ctx); }
                    r->since = 0;
                }
            }
        }
    }
    const uint32_t ret = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    jobmod_9936a9a1c359_e16B00_spu_func_000165A8(ctx);
    if (!s_rr.r) return;
    spu_drain_call(ctx, ret);
    if ((ctx->pc & SPU_LS_MASK) != ret) { s_rr.r = 0; return; }
    vars(ls, s_rr.out[0]);
}

static void rev_make(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    Rev* const r = s_rr.r;
    s_rr.r = 0;
    if (!r || s_owner != ctx || !frame_ok(ctx)) { jobmod_9936a9a1c359_e16B00_spu_func_000154A0(ctx); return; }
    vars(ls, s_rr.in[1]);
    const uint32_t ret = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    if (s_rr.skip) {
        /* nothing happens between the two functions; should it ever, the next ones run again */
        if (memcmp(s_rr.in[1], r->in[1], REV_N)) { r_wrong++; r->quiet = r->same = 0; }
        replay(ls, r->in[1], r->out[1]);
        r_skipped++;
        SPU_RET(ctx);
    }
    static uint8_t mix0[BUS_N];
    memcpy(mix0, vm_base + s_rr.mix, BUS_N);
    jobmod_9936a9a1c359_e16B00_spu_func_000154A0(ctx);
    spu_drain_call(ctx, ret);
    if ((ctx->pc & SPU_LS_MASK) != ret) { r->quiet = 0; return; }
    vars(ls, s_rr.out[1]);
    /* The bus, the mix, and the echoes stored: the early line just under the top of the module's scratch memory as the
     * first function left it, the late ones 0x5000 above
     * in steps of 256. That top moves a little with the lines' alignment and is back
     * where it was at the end, so only the variables after both are compared. */
    const uint32_t top = rd(s_rr.in[1] + 0x25E0Cu - VAR_LS);
    const int quiet = top >= 0x33000u && top <= 0x34000u && !(top & 127u) && !memcmp(mix0, vm_base + s_rr.mix, BUS_N) &&
                      zero(ls + 0x29800u, 1024) && zero(ls + top - 0x800u, 0x800) && zero(ls + ((top - 0x80u) & ~0xFFu) + 0x5080u, 0x2000);
    const int as_was = s_rr.same && !memcmp(s_rr.out[1], r->out[1], REV_N);
    if (s_rr.would) {
        if (quiet && as_was) r_checked++;
        else if (r_wrong++ < 20) fprintf(stderr, "[mixskip] reverb %X: one that would have been left standing did something (%d %d)\n", r->bus, quiet, as_was);
    }
    r->quiet = quiet ? r->quiet + 1 : 0;
    r->same = as_was ? r->same + 1 : 0;
    memcpy(r->par, ls + s_rr.par, PAR_N); memcpy(r->sta, ls + s_rr.sta, RSTA_N);
    memcpy(r->in, s_rr.in, sizeof r->in); memcpy(r->out, s_rr.out, sizeof r->out);
}

/* What is left of such a job is still 27,000 SPU instructions: the job manager's bookkeeping, transfers, the state
 * read and stored as it was. So those that are certain to do nothing are taken off the list before the manager
 * gets there. It works through a line of 16 commands in local store (0xD00; the title's own list stays
 * as it is, and should the line be loaded again the jobs simply run): low half 1 is a job, 3 is passed over.
 * A block's list is: decoding, 0x23F50, the two reverbs, the buses, the output. One job runs at a time, so
 * when the first reverb runs, all that writes to a bus is done, and only the reverb after it has been looked at. With
 * many voices the buses are in the line after this one: each line is looked through once, by the first job after it came.
 * The rules are the ones above, on main memory; a job's one lasting trace is its state's clock,
 * in seconds: a block of 256 samples further, cut off as the SPU does. It is put there before anything of the next
 * block looks. */
static uint32_t tick(uint32_t t)
{
    float f; double d; uint32_t u; memcpy(&f, &t, 4);
    d = (double)f + (double)(256.0f / 48000.0f); f = (float)d;
    if ((double)f > d) { memcpy(&u, &f, 4); u--; return u; }
    memcpy(&u, &f, 4); return u;
}
#define LINE 0xD00u
#define CTL 0x80u                  /* the manager's copy of the list's control block */
static int ea_ok(uint32_t ea) { return ea >= 0x10000u && ea < 0x40000000u && !(ea & 15u); }

static struct { uint32_t sta, bus, t, to; } s_late[16];     /* states whose clock t is still the last block's, and what it is to be */
static unsigned s_nlate;

static void strike(const spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    static int on = -1; if (on < 0) { const char* e = getenv("SPU_STRIKE"); on = !e || *e != '0'; }
    if (!on) return;
    /* the next command: line and place in it */
    const uint32_t chain = rd(ls + CTL + 8);
    if (chain > 3u) { l_no[0]++; return; }
    const uint32_t base = rd(ls + CTL + 0x30u + 4u * chain), pos = rd(ls + CTL + 0x40u + 16u * chain) & 0xFFFFu, next = base + 8u * pos;
    if (rd(ls + 0x14F0u) != (next & ~127u)) { l_wait++; return; }   /* the next line is not here yet: asked again by the next job */
    if (s_line == (next & ~127u)) return;
    if (s_line) l_later++; else l_first++;
    s_line = next & ~127u;
    l_at[(next & 127u) >> 3]++;
    struct { uint8_t* cmd; uint32_t sta, bus, sta_t, mix; unsigned* since; int* expect; unsigned* n; int can; } j[16]; unsigned n = 0;
    for (uint32_t c = (next & 127u) >> 3; c < 16; c++) {
        uint8_t* const cmd = ls + LINE + 8u * c;
        const uint32_t job = rd(cmd + 4);
        if (rd(cmd) == 3u) continue;
        if (rd(cmd) != 0x00A00001u || !ea_ok(job)) break;
        const uint8_t* const h = vm_base + job;
        const uint32_t fn = rd(h + 0x70), odd = rd(h + 0x78) & 1u, pea = rd(h + 0x1C), sea = rd(h + 0x2C);
        if ((fn != FN_BUS && fn != FN_REV) || !ea_ok(pea) || !ea_ok(sea)) break;
        const uint8_t* const par = vm_base + pea; const uint8_t* const sta = vm_base + sea;
        const uint32_t bus = rd(par + 24), mix = rd(par + 32);
        if (!ea_ok(bus) || !ea_ok(mix) || rd(sta + 40) != bus) break;
        j[n].cmd = cmd; j[n].sta = sea; j[n].sta_t = rd(sta + 12); j[n].mix = mix; j[n].bus = bus; j[n].can = 0;
        if (fn == FN_BUS) {
            unsigned since = 0;      /* what either slot of the bus knows (see bus_mix) */
            for (unsigned i = 0; i < 16; i++) if (s_slot[i].bus == bus && s_slot[i].since > since) since = s_slot[i].since;
            if (since + 1 < REFRESH && zero(vm_base + bus, BUS_N)) for (unsigned i = 0; i < 16; i++) {
                Slot* const s = &s_slot[i];
                if (s->bus != bus || s->good < LEARN || !same(par, s->in + DAT_N + STK_N, PAR_N) || !same(sta, s->in + DAT_N + STK_N + PAR_N, STA_N)) continue;
                s->since = since; j[n].can = 1;
                j[n].since = &s->since; j[n].expect = &s->expect; j[n].n = &s_struck; break; }
        } else {
            for (unsigned i = 0; i < 8; i++) if (s_rev[i].bus == bus && s_rev[i].odd == odd) {
                Rev* const r = &s_rev[i];
                j[n].can = r->quiet >= QUIET && r->same >= LEARN && r->since + 1 < REFRESH && same(par, r->par, PAR_N) &&
                           same(sta, r->sta, RSTA_N) && zero(vm_base + bus, 1024);
                j[n].since = &r->since; j[n].expect = &r->expect; j[n].n = &r_struck; break; }
        }
        if (!j[n].can) l_no[fn == FN_BUS ? zero(vm_base + bus, BUS_N) ? 2 : 3 : 4]++;
        n++;
    }
    if (!n) l_no[5]++;
    for (unsigned i = 0; i < n; i++) for (unsigned k = 0; k < 16; k++) if (s_slot[k].bus && s_slot[k].bus == j[i].mix) { l_no[1]++; return; }   /* one bus into another */
    for (unsigned i = 0; i < n && s_nlate < 16; i++) {
        if (!j[i].can) continue;
        s_late[s_nlate].sta = j[i].sta; s_late[s_nlate].bus = j[i].bus; s_late[s_nlate].t = j[i].sta_t; s_late[s_nlate++].to = tick(j[i].sta_t);
        if (s_mode != 1) { *j[i].expect = 1; continue; }
        ++*j[i].since; ++*j[i].n;
        j[i].cmd[0] = j[i].cmd[1] = j[i].cmd[2] = 0; j[i].cmd[3] = 3;
    }
}
/* When a block's first job begins, those of the block before are through. */
static void clocks(void)
{
    for (unsigned i = 0; i < s_nlate; i++) {
        uint8_t* const p = vm_base + s_late[i].sta + 12; const uint32_t to = s_late[i].to;
        if (s_mode != 1) { if (rd(p) == to) k_checked++; else if (k_wrong++ < 20) fprintf(stderr, "[mixskip] clock %08X went to %08X, not %08X\n", s_late[i].t, rd(p), to); continue; }
        if (rd(p) != s_late[i].t || rd(p + 28) != s_late[i].bus) continue;   /* no longer that bus's state */
        p[0] = (uint8_t)(to >> 24); p[1] = (uint8_t)(to >> 16); p[2] = (uint8_t)(to >> 8); p[3] = (uint8_t)to;
    }
    s_nlate = 0;
}
/* Asked by each job looked at. The first of a block has fetched its state already: that copy is put right too. */
static void new_block(uint8_t* ls, uint32_t sta)
{
    static uint32_t block; const uint32_t now = rd(ls + 0x25C90u);   /* the block's number */
    if (now == block) return;
    block = now;
    if (s_mode == 1) for (unsigned i = 0; i < s_nlate; i++) {
        uint8_t* const p = ls + sta + 12; const uint32_t to = s_late[i].to;
        if (s_late[i].bus != rd(ls + sta + 40) || s_late[i].t != rd(p) || memcmp(vm_base + s_late[i].sta, ls + sta, 64)) continue;
        p[0] = (uint8_t)(to >> 24); p[1] = (uint8_t)(to >> 16); p[2] = (uint8_t)(to >> 8); p[3] = (uint8_t)to;
    }
    clocks(); s_line = 0;
}

/* before the module's own table: the first entry registered for an address is the one used */
__attribute__((constructor(200))) static void mixskip_register(void)
{
    spu_begin_image(IMAGE); spu_register_function(0x15860u, bus_mix);
    spu_register_function(0x165A8u, rev_fetch); spu_register_function(0x154A0u, rev_make);
    spu_begin_image(0);
}
