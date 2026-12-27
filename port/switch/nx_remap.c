/* nx_remap.c -- the program moves itself into 2 MB pages before anything else runs.
 *
 * A homebrew loader maps a program at a random address that is only 4 KB aligned. The kernel uses
 * large pages where the virtual and the physical address agree in their low bits (KPageTable::
 * MapContiguous), so there every 4 KB of these 38 MB of code and of the variables is a translation
 * of its own, and the CPU holds about a thousand. So: copy the program as the loader left it to
 * 2 MB aligned heap memory, map that at a 2 MB aligned address, correct the pointers in it, and go
 * on from there. The first copy stays where it is, unused; leaving always ends the whole process.
 *
 * Runs in place of __libnx_init (--wrap): relocated, with .bss cleared, but without a heap, thread
 * locals or files. Whatever fails, the program goes on where it is. nx_remap_note says what happened.
 */
#include <switch.h>
#include <elf.h>
#include <string.h>

#define BLK 0x200000ull
extern char _start[], __end__[];   /* the linker script's __start__ is a plain 0 */ extern Elf64_Dyn _DYNAMIC[];
void __real___libnx_init(void* ctx, Handle main_thread, void* saved_lr);
void nx_init_moved(void* ctx, Handle main_thread, void* saved_lr);
/* In the first copy only: how far away the running one is. The system reports a crash to the place the loader
 * started, so to the first copy, whose log was never opened: nx_posix.c passes it on. */
__attribute__((section(".data"))) u64 nx_moved_by = 0;
const char* nx_remap_note = "not tried"; u32 nx_remap_rc; u64 nx_remap_base;

typedef struct { u32 magic, version, size, flags; struct { u32 off, size; } seg[3]; u32 bss, pad; } nro_header;

/* No loader (the emulator starts an .nro like an installed title): what one would have handed over. */
static ConfigEntry s_ctx[6];
static u8 s_stk[0x4000] __attribute__((aligned(0x1000))); static Handle s_srv, s_self;
static void self_thread(void* arg)
{
    s32 ix; u32* tls = (u32*)armGetTls(); (void)arg;
    tls[0] = tls[1] = 0;
    if (R_SUCCEEDED(svcReplyAndReceive(&ix, &s_srv, 1, INVALID_HANDLE, UINT64_MAX))) s_self = tls[3];
    svcCloseHandle(s_srv);
    svcExitThread();
}
static int make_ctx(Handle main_thread)
{
    Handle cli, t; s32 ix; void* heap = NULL; u64 total = 0, used = 0;
    if (R_FAILED(svcCreateSession(&s_srv, &cli, 0, 0))) return 0;
    if (R_FAILED(svcCreateThread(&t, (void*)self_thread, NULL, s_stk + sizeof s_stk, 0x2C, -2))) return 0;
    svcStartThread(t);
    u32* tls = (u32*)armGetTls();
    tls[0] = 0; tls[1] = 1u << 31; tls[2] = 1u << 1; tls[3] = CUR_PROCESS_HANDLE;
    svcSendSyncRequest(cli); svcWaitSynchronization(&ix, &t, 1, UINT64_MAX);
    svcCloseHandle(t); svcCloseHandle(cli);
    if (!s_self) return 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    if (total < used + BLK) return 0;
    u64 size = (total - used - BLK) & ~(BLK - 1);
    if (R_FAILED(svcSetHeapSize(&heap, size))) return 0;
    s_ctx[0].Key = EntryType_MainThreadHandle; s_ctx[0].Value[0] = main_thread;
    s_ctx[1].Key = EntryType_ProcessHandle; s_ctx[1].Value[0] = s_self;
    s_ctx[2].Key = EntryType_OverrideHeap; s_ctx[2].Value[0] = (u64)heap; s_ctx[2].Value[1] = size;
    s_ctx[3].Key = EntryType_AppletType; s_ctx[3].Value[0] = AppletType_Application;
    s_ctx[4].Key = EntryType_EndOfList;
    return 1;
}

static int hits(u64 at, u64 size, InfoType a, InfoType s)
{
    u64 x = 0, n = 0; svcGetInfo(&x, a, CUR_PROCESS_HANDLE, 0); svcGetInfo(&n, s, CUR_PROCESS_HANDLE, 0);
    return at < x + n && at + size > x;
}
static u64 find_place(u64 size)
{
    u64 lo = 0, len = 0;
    svcGetInfo(&lo, InfoType_AslrRegionAddress, CUR_PROCESS_HANDLE, 0); svcGetInfo(&len, InfoType_AslrRegionSize, CUR_PROCESS_HANDLE, 0);
    for (u64 at = ((lo + BLK - 1) & ~(BLK - 1)) + BLK; at + size + BLK <= lo + len;) {
        MemoryInfo mi; u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at - BLK))) return 0;
        const u64 end = mi.addr + mi.size;
        if (mi.type == MemType_Unmapped && end >= at + size + BLK   /* free with a gap on either side */
            && !hits(at - BLK, size + 2 * BLK, InfoType_AliasRegionAddress, InfoType_AliasRegionSize)
            && !hits(at - BLK, size + 2 * BLK, InfoType_HeapRegionAddress, InfoType_HeapRegionSize)
            && !hits(at - BLK, size + 2 * BLK, InfoType_StackRegionAddress, InfoType_StackRegionSize)) return at;
        const u64 next = mi.type == MemType_Unmapped && end >= at + size + BLK ? at + BLK * 32 : ((end + BLK - 1) & ~(BLK - 1)) + BLK;
        at = next > at ? next : at + BLK;
    }
    return 0;
}

/* The pointers in the copy: they were correct for the first place, so each moves by the same distance. */
static int move_pointers(u8* copy, u64 delta)
{
    u64 relr = 0, relrsz = 0, rela = 0, relasz = 0; const u64 base = (u64)_start;
    for (const Elf64_Dyn* d = _DYNAMIC; d->d_tag != DT_NULL; d++) switch (d->d_tag) {
        case 36: relr = d->d_un.d_ptr; break;      /* DT_RELR */
        case 35: relrsz = d->d_un.d_val; break;    /* DT_RELRSZ */
        case DT_RELA: rela = d->d_un.d_ptr; break;
        case DT_RELASZ: relasz = d->d_un.d_val; break;
        case DT_REL: case DT_JMPREL: return 0;     /* never in this program */
    }
    if (relr) {
        u64* w = NULL; const u64* r = (const u64*)(base + relr);
        for (u64 i = 0; i < relrsz / 8; i++) {
            if (!(r[i] & 1)) { w = (u64*)(copy + r[i]); *w++ += delta; }
            else { for (u64 b = r[i] >> 1, k = 0; b; b >>= 1, k++) if (b & 1) w[k] += delta; w += 63; }
        }
    }
    if (rela) {
        const Elf64_Rela* r = (const Elf64_Rela*)(base + rela);
        for (u64 i = 0; i < relasz / sizeof *r; i++) {
            if (ELF64_R_TYPE(r[i].r_info) != 1027) return 0;   /* R_AARCH64_RELATIVE */
            *(u64*)(copy + r[i].r_offset) = base + delta + r[i].r_addend;
        }
    }
    return 1;
}

typedef struct { void* ctx; u64 main_thread; void* saved_lr; u64 delta; } moved;
__attribute__((used)) void nx_remap(moved* m)
{
    const u64 base = (u64)_start; const nro_header* h = (const nro_header*)(base + 0x10);
    if (m->ctx && !(base & (BLK - 1))) {   /* no loader = the emulator: always, to test this */
        nx_remap_note = "already in large pages"; return; }
    if (h->magic != 0x304F524E) { nx_remap_note = "no NRO header"; return; }
    if (!m->ctx) {
        if (!make_ctx((Handle)m->main_thread)) { nx_remap_note = "no process handle"; return; }
        m->ctx = s_ctx; m->main_thread = 0xFFFFFFFFu; m->saved_lr = (void*)svcExitProcess;
    }
    Handle self = 0; ConfigEntry* heap = NULL;
    for (ConfigEntry* e = m->ctx; e->Key != EntryType_EndOfList; e++) {
        if (e->Key == EntryType_ProcessHandle) self = (Handle)e->Value[0];
        if (e->Key == EntryType_OverrideHeap) heap = e;
    }
    if (!self || !heap) { nx_remap_note = "the loader gave no process handle or heap"; return; }
    const u64 image = ((u64)__end__ - base + 0xFFF) & ~0xFFFull, size = (image + BLK - 1) & ~(BLK - 1);
    const u64 h0 = heap->Value[0], h1 = h0 + heap->Value[1];
    if (h1 < h0 + size + BLK + (1ull << 30)) { nx_remap_note = "too little memory"; return; }
    const u64 src = (h1 - size) & ~(BLK - 1), at = find_place(size);
    if (!at) { nx_remap_note = "no free address"; return; }
    memcpy((void*)src, (void*)base, image); memset((void*)(src + image), 0, size - image);
    if (!move_pointers((u8*)src, at - base)) { nx_remap_note = "unknown relocation"; return; }
    /* what the copy says about itself */
    *(const char**)(src + ((u64)&nx_remap_note - base)) = (const char*)((u64)"moved" + (at - base));
    *(u64*)(src + ((u64)&nx_remap_base - base)) = base;
    armDCacheFlush((void*)src, size);
    Result rc = svcMapProcessCodeMemory(self, at, src, size);
    if (R_FAILED(rc)) { nx_remap_rc = rc; nx_remap_note = "mapping refused"; return; }
    /* in the places the segments have; the last one to the end of the block */
    const u64 ro = h->seg[1].off, rw = h->seg[2].off;
    if (R_FAILED(rc = svcSetProcessMemoryPermission(self, at, ro, Perm_Rx)) ||
        R_FAILED(rc = svcSetProcessMemoryPermission(self, at + ro, rw - ro, Perm_R)) ||
        R_FAILED(rc = svcSetProcessMemoryPermission(self, at + rw, size - rw, Perm_Rw))) {
        nx_remap_rc = rc; nx_remap_note = "permissions refused"; svcUnmapProcessCodeMemory(self, at, src, size); return;
    }
    armICacheInvalidate((void*)at, ro);
    heap->Value[1] = src - h0;
    m->delta = at - base; nx_moved_by = at - base;
}
__attribute__((used)) void nx_init_moved(void* ctx, Handle main_thread, void* saved_lr) { __real___libnx_init(ctx, main_thread, saved_lr); }

__asm__(".section .text.__wrap___libnx_init,\"ax\",%progbits\n.align 4\n.global __wrap___libnx_init\n.type __wrap___libnx_init,%function\n"
"__wrap___libnx_init:\n"
"  stp x29, x30, [sp, #-48]!\n  mov w1, w1\n  stp x0, x1, [sp, #16]\n  stp x2, xzr, [sp, #32]\n"
"  add x0, sp, #16\n  bl nx_remap\n"
"  ldp x2, x4, [sp, #32]\n  ldp x0, x1, [sp, #16]\n  ldp x29, x30, [sp], #48\n"
"  add x30, x30, x4\n"               /* back into crt0, the copy's */
"  adrp x5, nx_init_moved\n  add x5, x5, :lo12:nx_init_moved\n  add x5, x5, x4\n  br x5\n"
".size __wrap___libnx_init, .-__wrap___libnx_init\n.text\n");
