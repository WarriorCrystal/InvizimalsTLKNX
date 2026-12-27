/* nx_vm.c -- guest memory on Horizon.
 *
 * The runtime needs one 4 GB window whose base has its low 32 bits clear (host
 * pointers are truncated back to guest addresses). The heap offers neither the
 * alignment nor holes, so heap pages are mapped a second time inside a free,
 * aligned stretch of address space with svcMapProcessCodeMemory, the call a
 * homebrew loader itself uses, 2 MB at a time as the guest commits memory.
 *
 * There is no commit on a fault here. The blocks a title touches without
 * committing (VM_TOUCH_LOG on the PC finds them) are mapped at boot.
 */
#include <switch.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nx_port.h"

#define BLK 0x200000ull
#define NBLK 2049          /* 4 GB and the guard */
static uintptr_t s_base; static uint64_t s_size;
static uint8_t s_have[NBLK]; static unsigned s_used;
static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;
static Handle s_proc;

/* A real handle to this process: from the loader, else sent to ourselves over
 * a session (a pseudo handle turns real when it is copied). */
static void handle_thread(void* arg)
{
    Handle srv = *(Handle*)arg; s32 ix;
    u32* tls = (u32*)armGetTls();
    tls[0] = tls[1] = 0;
    if (R_SUCCEEDED(svcReplyAndReceive(&ix, &srv, 1, INVALID_HANDLE, UINT64_MAX))) {
        s_proc = tls[3];      /* header, handle descriptor, then the copied handle */
    }
    svcCloseHandle(srv);
}
static Handle own_process(void)
{
    Handle h = envGetOwnProcessHandle();
    if (h != INVALID_HANDLE) return h;
    Handle srv, cli; Thread t;
    if (R_FAILED(svcCreateSession(&srv, &cli, 0, 0))) return CUR_PROCESS_HANDLE;
    if (R_FAILED(threadCreate(&t, handle_thread, &srv, NULL, 0x4000, 0x2C, -2))) return CUR_PROCESS_HANDLE;
    threadStart(&t);
    u32* tls = (u32*)armGetTls();
    tls[0] = 0; tls[1] = 1u << 31; tls[2] = 1u << 1; tls[3] = CUR_PROCESS_HANDLE;
    svcSendSyncRequest(cli);
    threadWaitForExit(&t); threadClose(&t); svcCloseHandle(cli);
    return s_proc && s_proc != INVALID_HANDLE ? s_proc : CUR_PROCESS_HANDLE;
}

static int map_block(unsigned b)
{
    if (s_have[b]) return 1;
    static unsigned aside;   /* memory a screen before the game has used (nx_test.c) can still be the graphics driver's: left alone, another piece is taken */
again:;
    void* src = memalign(BLK, BLK);
    if (!src) { fprintf(stderr, "[vm] out of memory at block %u (%u MB in use)\n", b, s_used * 2); return 0; }
    memset(src, 0, BLK);
    armDCacheFlush(src, BLK);
    const uintptr_t dst = s_base + (uintptr_t)b * BLK;
    Result r = svcMapProcessCodeMemory(s_proc, dst, (u64)src, BLK);
    if (R_SUCCEEDED(r)) {
        r = svcSetProcessMemoryPermission(s_proc, dst, BLK, Perm_Rw);
        if (R_FAILED(r)) svcUnmapProcessCodeMemory(s_proc, dst, (u64)src, BLK);
    }
    if (r == 0xD401 && aside < 32) { fprintf(stderr, "[vm] %p is still in use, set aside (%u)\n", src, ++aside); goto again; }
    if (R_FAILED(r)) { fprintf(stderr, "[vm] map block %u failed: 0x%X\n", b, r); free(src); return 0; }
    __atomic_store_n(&s_have[b], 1, __ATOMIC_RELEASE); s_used++;
    return 1;
}
int nx_vm_owns(uintptr_t a) { return s_base && a >= s_base && a < s_base + s_size; }
int nx_vm_commit(uintptr_t a, size_t len)
{
    if (!len) return 1;
    if (!nx_vm_owns(a) || len > s_size - (a - s_base)) return 0;
    const unsigned first = (unsigned)((a - s_base) / BLK), last = (unsigned)((a - s_base + len - 1) / BLK);
    unsigned b = first; int ok = 1;
    while (b <= last && __atomic_load_n(&s_have[b], __ATOMIC_ACQUIRE)) b++;
    if (b > last) return 1;                          /* the usual case, no lock: every SPU transfer asks */
    pthread_mutex_lock(&s_mu);
    for (; b <= last && ok; b++) ok = map_block(b);
    pthread_mutex_unlock(&s_mu);
    return ok;
}
void nx_vm_stats(void) { fprintf(stderr, "[vm] %u MB of guest memory mapped\n", s_used * 2); }

void* nx_vm_reserve(uint64_t size)
{
    s_proc = own_process();
    u64 lo = 0, len = 0, al = 0, alen = 0, he = 0, hlen = 0;
    svcGetInfo(&lo, InfoType_AslrRegionAddress, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&len, InfoType_AslrRegionSize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&al, InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&alen, InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&he, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&hlen, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
    fprintf(stderr, "[vm] aslr %llx+%llx alias %llx+%llx heap %llx+%llx process %x\n", (unsigned long long)lo, (unsigned long long)len,
            (unsigned long long)al, (unsigned long long)alen, (unsigned long long)he, (unsigned long long)hlen, s_proc);
    const u64 A = 0x100000000ull;
    for (u64 at = (lo + A - 1) & ~(A - 1); at + size <= lo + len; at += A) {
        if (at < al + alen && at + size > al) continue;
        if (at < he + hlen && at + size > he) continue;
        int is_free = 1;
        for (u64 q = at; q < at + size && is_free;) {
            MemoryInfo mi; u32 pi;
            if (R_FAILED(svcQueryMemory(&mi, &pi, q)) || mi.type != MemType_Unmapped) is_free = 0;
            else q = mi.addr + mi.size;
        }
        if (!is_free) continue;
        s_base = (uintptr_t)at; s_size = size;
        virtmemLock(); virtmemAddReservation((void*)at, size); virtmemUnlock();
        /* {first, end}: what the guest uses without committing it first */
        static const uint32_t up[][2] = {
#include "nx_vm_touch.h"
        };
        for (unsigned i = 0; i < sizeof up / sizeof *up; i++)
            if (!nx_vm_commit(s_base + up[i][0], up[i][1] - up[i][0])) return NULL;
        nx_vm_stats();
        return (void*)at;
    }
    fprintf(stderr, "[vm] no free 4 GB window\n");
    return NULL;
}
