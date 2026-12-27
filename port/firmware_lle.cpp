/*
 * Firmware LLE: run Sony's own SPURS job-queue library (libspurs_jq) and the
 * SPURS lock-free queue functions (from libsre) for the NIDs ps3recomp's HLE
 * does not implement. See docs in tools/ps3recomp/docs/FIRMWARE_LLE.md.
 *
 * Build inputs (generated locally from the user's own firmware, never shipped):
 *   firmware_lift/<mod>_image.bin       relocated image, loaded at its base
 *   firmware_lift/recomp_<mod>/          lifted C++ (symbol prefixes jq_ / sre_)
 *   firmware_lift/<mod>_exports.json     NID -> OPD; turned into firmware_lle_binds.inc
 *
 * The images are read at start from FIRMWARE_LLE_DIR (default: next to the exe,
 * then <project>/firmware_lift).
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <utility>
#include "ppu_recomp.h"
#include "port_extension.h"

extern "C" uint8_t* vm_base;
extern "C" void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" void ps3_indirect_call(ppu_context* ctx);

extern const func_entry jq_function_table[];
extern const uint64_t  jq_function_table_count;
extern const func_entry sre_function_table[];
extern const uint64_t  sre_function_table_count;

struct LleBind { uint32_t nid; uint32_t opd; const char* name; };
static const LleBind kBinds[] = {
#include "firmware_lle_binds.inc"
};
static constexpr size_t kBindCount = sizeof(kBinds) / sizeof(kBinds[0]);

static inline uint32_t be32(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* Call the lifted export through its OPD: the module's own TOC in r2, the
 * caller's restored afterwards (the game's stub would have done the same). */
template <size_t I>
static void lle_thunk(ppu_context* ctx)
{
    const LleBind& b = kBinds[I];
    uint64_t saved_r2 = ctx->gpr[2];
    uint64_t saved_lr = ctx->lr;
    ctx->gpr[2] = be32(b.opd + 4);
    ctx->ctr = be32(b.opd);
    ps3_indirect_call(ctx);
    ctx->gpr[2] = saved_r2;
    ctx->lr = saved_lr;
    static int trace = -1;
    if (trace < 0) trace = getenv("LLE_TRACE") ? 1 : 0;
    if (trace)
        fprintf(stderr, "[lle] %s -> r3=0x%08X\n", b.name, (uint32_t)ctx->gpr[3]);
}

template <size_t... I>
static void register_all(std::index_sequence<I...>)
{
    ((ps3_hle_register_ctx(kBinds[I].nid, kBinds[I].name, &lle_thunk<I>)), ...);
}

static bool load_image(const char* file, uint32_t base)
{
    std::string dirs[2];
    if (const char* e = getenv("FIRMWARE_LLE_DIR")) dirs[0] = e;
    dirs[1] = ".";
    for (auto& d : dirs) {
        if (d.empty()) continue;
        std::string p = d + "/" + file;
        FILE* f = fopen(p.c_str(), "rb");
        if (!f) continue;
        /* Read into host memory first: the guest arena is reserved and
         * committed on first touch, which fread's kernel writes don't do. */
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        std::string buf((size_t)sz, '\0');
        size_t n = fread(&buf[0], 1, (size_t)sz, f);
        fclose(f);
        memcpy(vm_base + base, buf.data(), n);
        fprintf(stderr, "[lle] %s -> 0x%08X (%zu bytes)\n", p.c_str(), base, n);
        return true;
    }
    fprintf(stderr, "[lle] ERROR: %s not found (set FIRMWARE_LLE_DIR)\n", file);
    return false;
}

/* cellSpursLFQueueAttachLv2EventQueue / Detach. The real ones connect an lv2
 * event queue to the SPURS SPU thread group, which the HLE SPURS does not back
 * with a real lv2 group (ESRCH). The queue only uses it to sleep a pusher when
 * full; mark it attached (port byte != 0xFF) and succeed. */
static void hle_lfqueue_attach(ppu_context* ctx)
{
    uint32_t q = (uint32_t)ctx->gpr[3];
    if (q) { vm_base[q + 0x20] = 0x3D; vm_base[q + 0x21] = 0x3D; }
    ctx->gpr[3] = 0;
}
static void hle_lfqueue_detach(ppu_context* ctx)
{
    uint32_t q = (uint32_t)ctx->gpr[3];
    if (q) { vm_base[q + 0x20] = 0xFF; vm_base[q + 0x21] = 0xFF; }
    ctx->gpr[3] = 0;
}

static void lle_start(const char*)
{
    bool ok = load_image("libspurs_jq_image.bin", 0x03100000u);
    ok &= load_image("libsre_image.bin", 0x03000000u);
    if (!ok) return;
    for (uint64_t i = 0; i < jq_function_table_count; i++)
        ppu_register_function(jq_function_table[i].addr, jq_function_table[i].func);
    for (uint64_t i = 0; i < sre_function_table_count; i++)
        ppu_register_function(sre_function_table[i].addr, sre_function_table[i].func);
    register_all(std::make_index_sequence<kBindCount>{});
    ps3_hle_register_ctx(0x1656D49Fu, "cellSpursLFQueueAttachLv2EventQueue", hle_lfqueue_attach);
    ps3_hle_register_ctx(0x73E06F91u, "cellSpursLFQueueDetachLv2EventQueue", hle_lfqueue_detach);
    fprintf(stderr, "[lle] %zu firmware exports bound\n", kBindCount);
}

static struct LleInit {
    LleInit() {
        static PortExtensionCallbacks cb{};
        cb.start = lle_start;
        port_extension_register(&cb);
    }
} s_lle_init;
