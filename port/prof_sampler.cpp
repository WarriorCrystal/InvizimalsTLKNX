/*
 * PROF_SAMPLE=<start s>,<duration s>: a sampling profiler for the host
 * process. A thread wakes every millisecond, suspends each other thread in
 * turn, records its instruction pointer and resumes it. When the window ends
 * it writes prof_samples.txt (in the working directory):
 *     <rva hex> <thread id> <count>
 * Map the addresses to functions with scripts/prof_report.py, which
 * reads the executable's symbol table (llvm-nm). Off unless the variable is
 * set; Windows only.
 */
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <map>
#include <utility>
#include <string>

static DWORD WINAPI prof_thread(LPVOID)
{
    const char* e = getenv("PROF_SAMPLE");
    double start = atof(e), dur = 10.0;
    if (const char* c = strchr(e, ',')) dur = atof(c + 1);
    Sleep((DWORD)(start * 1000.0));
    const uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    std::map<std::pair<uint32_t, DWORD>, uint32_t> hist;
    std::map<DWORD, HANDLE> handles;
    std::map<uintptr_t, std::string> modname; std::map<std::string, uint32_t> modhits;
    uintptr_t exe_size = 0;
    { const IMAGE_DOS_HEADER* dh = (const IMAGE_DOS_HEADER*)base;
      const IMAGE_NT_HEADERS* nh = (const IMAGE_NT_HEADERS*)(base + dh->e_lfanew);
      exe_size = nh->OptionalHeader.SizeOfImage; }
    const ULONGLONG t_end = GetTickCount64() + (ULONGLONG)(dur * 1000.0);
    unsigned rounds = 0;
    fprintf(stderr, "[PROF] sampling for %.1f s%c", dur, 10);
    while (GetTickCount64() < t_end) {
        if ((rounds++ & 63) == 0) {          /* refresh the thread list now and then */
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 te; te.dwSize = sizeof te;
            if (snap != INVALID_HANDLE_VALUE && Thread32First(snap, &te)) do {
                if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
                if (handles.count(te.th32ThreadID)) continue;
                HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                      FALSE, te.th32ThreadID);
                if (h) handles[te.th32ThreadID] = h;
            } while (Thread32Next(snap, &te));
            if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
        }
        for (auto& kv : handles) {
            if (SuspendThread(kv.second) == (DWORD)-1) continue;
            CONTEXT ctx; ctx.ContextFlags = CONTEXT_FULL;
            if (GetThreadContext(kv.second, &ctx)) {
                const uintptr_t ip = (uintptr_t)ctx.Rip;
                const bool in_exe = ip >= base && ip - base < exe_size;
                uint32_t rva = in_exe ? (uint32_t)(ip - base) : 0xFFFFFFFFu;
                if (!in_exe) {
                    /* Outside the exe (a wait in ntdll, driver code): unwind to
                     * the first exe frame and record it with bit 31 set, plus
                     * which module the thread was in. */
                    CONTEXT c = ctx;
                    for (int d = 0; d < 24; d++) {
                        DWORD64 ib = 0;
                        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(c.Rip, &ib, NULL);
                        if (!rf) { c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8; }
                        else { PVOID hd; DWORD64 ef;
                               RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, c.Rip, rf, &c, &hd, &ef, NULL); }
                        if (!c.Rip) break;
                        if (c.Rip >= base && c.Rip - base < exe_size) { rva = 0x80000000u | (uint32_t)(c.Rip - base); break; }
                    }
                    HMODULE m = NULL; char nm[MAX_PATH] = "?";
                    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                           (LPCSTR)ip, &m) && m) {
                        auto it = modname.find((uintptr_t)m);
                        if (it == modname.end()) { GetModuleFileNameA(m, nm, sizeof nm);
                            const char* b = strrchr(nm, '\\'); modname[(uintptr_t)m] = b ? b + 1 : nm; }
                        modhits[modname[(uintptr_t)m]]++;
                    } else modhits["<no module>"]++;
                }
                hist[{rva, kv.first}]++;
            }
            ResumeThread(kv.second);
        }
        Sleep(1);
    }
    FILE* f = fopen("prof_samples.txt", "w");
    if (f) {
        for (auto& kv : hist) fprintf(f, "%08X %lu %u\n", kv.first.first, kv.first.second, kv.second);
        for (auto& kv : modhits) fprintf(f, "# module %s %u\n", kv.first.c_str(), kv.second);
        fclose(f);
    }
    fprintf(stderr, "[PROF] wrote prof_samples.txt (%u rounds)%c", rounds, 10);
    return 0;
}

void prof_sampler_start(void)
{
    if (!getenv("PROF_SAMPLE")) return;
    CreateThread(NULL, 0, prof_thread, NULL, 0, NULL);
}
#else
void prof_sampler_start(void) {}
#endif
