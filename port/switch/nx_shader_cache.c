/* nx_shader_cache.c: the graphics chip's code for a shader, kept from one start to the next.
 *
 * Mesa's nouveau driver turns every shader (TGSI) into chip code with nv50_ir_generate_code, up to
 * half a second each on the console's CPU, and has no cache on this platform. Its result depends
 * only on the TGSI and on the fields the driver fills in before the call, so those are the key,
 * and the filled-in struct with the code is the value. The linker sends the calls here (--wrap).
 *
 * nv_pack.bin comes with a build (merged from what Eden and the console have written);
 * nv_cache.bin takes what comes up on the console. NV_CACHE=0: off; NV_CACHE=2: generate as well
 * and compare. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pipe/p_defines.h"
#include "codegen/nv50_ir_driver.h"

/* codegen/nv50_ir.h (C++) */
#define NV50_IR_INTERP_MODE_MASK   0x3
#define NV50_IR_INTERP_LINEAR      (0 << 0)
#define NV50_IR_INTERP_PERSPECTIVE (1 << 0)
#define NV50_IR_INTERP_FLAT        (2 << 0)
#define NV50_IR_INTERP_SC          (3 << 0) // what exactly is that ?
#define NV50_IR_INTERP_SAMPLE_MASK 0xc
#define NV50_IR_INTERP_DEFAULT     (0 << 2)
#define NV50_IR_INTERP_CENTROID    (1 << 2)
#define NV50_IR_INTERP_OFFSET      (2 << 2)
#define NV50_IR_INTERP_SAMPLEID    (3 << 2)

int __real_nv50_ir_generate_code(struct nv50_ir_prog_info*);

/* The two patches the chip's code can get when it is bound (codegen/nv50_ir_target.h and
 * nv50_ir_emit_gm107.cpp, MIT). The driver's own are functions of an address that changes with
 * every build, so a loaded shader uses these. */
typedef struct { bool persample, flat; uint8_t alphatest; } FixData;
typedef struct FixEntry FixEntry;
typedef void (*FixApply)(const FixEntry*, uint32_t*, const FixData*);
struct FixEntry { FixApply apply; uint32_t val; };   /* ipa:4, reg:8, loc:20 */
typedef struct { uint32_t count; FixEntry entry[]; } FixInfo;
typedef struct { uint32_t code_pos, lib_pos, data_pos, count; struct { uint32_t data, mask, offset; int8_t bit; int type; } entry[]; } Reloc;
static void fix_sel(const FixEntry* e, uint32_t* code, const FixData* d)
{ const uint32_t loc = e->val >> 12; if (d->persample) code[loc + 1] |= 1u << 10; else code[loc + 1] &= ~(1u << 10); }
static void fix_interp(const FixEntry* e, uint32_t* code, const FixData* d)
{
    uint32_t ipa = e->val & 15u, reg = e->val >> 4 & 255u; const uint32_t loc = e->val >> 12;
    if (d->flat && (ipa & NV50_IR_INTERP_MODE_MASK) == NV50_IR_INTERP_SC) { ipa = NV50_IR_INTERP_FLAT; reg = 0xff; }
    else if (d->persample && (ipa & NV50_IR_INTERP_SAMPLE_MASK) == NV50_IR_INTERP_DEFAULT && (ipa & NV50_IR_INTERP_MODE_MASK) != NV50_IR_INTERP_FLAT) ipa |= NV50_IR_INTERP_CENTROID;
    code[loc + 1] &= ~(0xfu << 0x14); code[loc + 1] |= (ipa & 3u) << 0x16; code[loc + 1] |= (ipa & 0xcu) << (0x14 - 2);
    code[loc] &= ~(0xffu << 0x14); code[loc] |= reg << 0x14;
}

typedef struct { uint32_t magic, size; uint64_t k0, k1, sum; uint32_t info, code, reloc, nfix; } Head;   /* size: of all that follows the head */
#define MAGIC 0x3143564Eu   /* NVC1: change it when the driver or the layout above changes */
typedef struct { uint64_t k0, k1; const uint8_t* p; } Ent;   /* p: at its Head */
static Ent* s_e; static uint32_t s_n, s_cap, s_hit, s_made, s_same, s_diff; static double s_ms; static int s_mode = -1;

static uint64_t mix(uint64_t h, const void* d, size_t n)
{ const uint8_t* p = (const uint8_t*)d; for (; n >= 8; n -= 8, p += 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; } for (; n; n--) h = (h ^ *p++) * 0x100000001B3ull; return h ^ h >> 32; }
static void add(uint64_t k0, uint64_t k1, const uint8_t* p)
{ if (s_n == s_cap) { s_cap = s_cap ? s_cap * 2 : 512; s_e = (Ent*)realloc(s_e, s_cap * sizeof *s_e); } s_e[s_n++] = (Ent){ k0, k1, p }; }
static const uint8_t* find(uint64_t k0, uint64_t k1)
{ for (uint32_t i = 0; i < s_n; i++) if (s_e[i].k0 == k0 && s_e[i].k1 == k1) return s_e[i].p; return NULL; }
/* The file ends in something of an older version, or cut off: what is written after that would never
 * be read again, so only the good part stays. (A pack is never touched.) */
static void trim(const char* name, const uint8_t* d, size_t good, size_t all)
{
    if (good == all || !strstr(name, "_cache")) return;
    FILE* f = fopen(name, "wb"); if (f) { if (good) fwrite(d, 1, good, f); fclose(f); }
    fprintf(stderr, "[nvcache] %s: %u of %u bytes were usable\n", name, (unsigned)good, (unsigned)all);
}
static void load(const char* name)
{
    FILE* f = fopen(name, "rb"); if (!f) return;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 ? (uint8_t*)malloc((size_t)n) : NULL; const size_t got = d ? fread(d, 1, (size_t)n, f) : 0; fclose(f);
    size_t at = 0; unsigned k = 0;
    while (at + sizeof(Head) <= got) {
        Head h; memcpy(&h, d + at, sizeof h); const uint8_t* b = d + at + sizeof h;
        if (h.magic != MAGIC || h.size > got - at - sizeof h) break;   /* another version, or cut off while written */
        if (h.info == sizeof(struct nv50_ir_prog_info) && (uint64_t)h.info + h.code + h.reloc + 8ull * h.nfix == h.size && h.sum == mix(1, b, h.size) && !find(h.k0, h.k1)) { add(h.k0, h.k1, d + at); k++; }
        at += sizeof h + h.size;
    }
    trim(name, d, at, got);
    fprintf(stderr, "[nvcache] %u shaders from %s\n", k, name);
}
static void clear_ptrs(struct nv50_ir_prog_info* i)
{ i->bin.code = NULL; i->bin.source = NULL; i->bin.relocData = i->bin.fixupData = NULL; i->bin.syms = NULL; i->immd.buf = i->immd.data = NULL; i->immd.type = NULL; i->assignSlots = NULL; i->driverPriv = NULL; }

static void save(const struct nv50_ir_prog_info* in, uint64_t k0, uint64_t k1)
{
    static FixApply interp;   /* the driver's own, known by the values only it is given */
    const FixInfo* fx = (const FixInfo*)in->bin.fixupData; const Reloc* rl = (const Reloc*)in->bin.relocData;
    const uint32_t nf = fx ? fx->count : 0, rs = rl ? (uint32_t)(sizeof *rl + rl->count * sizeof rl->entry[0]) : 0;
    for (uint32_t i = 0; i < nf; i++) if (fx->entry[i].val & 0xFFFu) interp = fx->entry[i].apply;
    const uint32_t size = (uint32_t)sizeof *in + in->bin.codeSize + rs + 8u * nf;
    uint8_t* d = (uint8_t*)calloc(1, sizeof(Head) + size); if (!d) return;
    Head* h = (Head*)d; uint8_t* b = d + sizeof *h;
    *h = (Head){ MAGIC, size, k0, k1, 0, (uint32_t)sizeof *in, in->bin.codeSize, rs, nf };
    struct nv50_ir_prog_info* c = (struct nv50_ir_prog_info*)malloc(sizeof *c); memcpy(c, in, sizeof *c); clear_ptrs(c); memcpy(b, c, sizeof *c); free(c); b += sizeof *in;
    memcpy(b, in->bin.code, in->bin.codeSize); b += in->bin.codeSize; if (rs) { memcpy(b, rl, rs); b += rs; }
    for (uint32_t i = 0; i < nf; i++, b += 8) {
        const uint32_t v[2] = { (fx->entry[i].val & 0xFFFu) != 0, fx->entry[i].val };
        if (!v[0] && (!interp || fx->entry[i].apply == interp)) { free(d); return; }   /* which of the two cannot be told */
        memcpy(b, v, 8); }
    h->sum = mix(1, d + sizeof *h, size);
    FILE* f = fopen("nv_cache.bin", "ab"); if (f) { fwrite(d, 1, sizeof *h + size, f); fclose(f); }
    add(k0, k1, d);
}
static int restore(struct nv50_ir_prog_info* o, const uint8_t* p)
{
    Head h; memcpy(&h, p, sizeof h); p += sizeof h;
    uint32_t* code = (uint32_t*)malloc(h.code); void* rl = h.reloc ? malloc(h.reloc) : NULL;
    FixInfo* fx = h.nfix ? (FixInfo*)calloc(1, sizeof *fx + h.nfix * sizeof fx->entry[0]) : NULL;
    if (!code || (h.reloc && !rl) || (h.nfix && !fx)) { free(code); free(rl); free(fx); return 0; }
    const struct nv50_ir_prog_info was = *o; memcpy(o, p, sizeof *o); p += sizeof *o;
    o->bin.source = was.bin.source; o->assignSlots = was.assignSlots; o->driverPriv = was.driverPriv;
    memcpy(code, p, h.code); p += h.code; if (rl) { memcpy(rl, p, h.reloc); p += h.reloc; }
    if (fx) { fx->count = h.nfix; for (uint32_t i = 0; i < h.nfix; i++, p += 8) { uint32_t v[2]; memcpy(v, p, 8); fx->entry[i].apply = v[0] ? fix_interp : fix_sel; fx->entry[i].val = v[1]; } }
    o->bin.code = code; o->bin.relocData = rl; o->bin.fixupData = fx; return 1;
}
/* ---- whole programs ----
 * Before that step Mesa compiles and links the GLSL, four times the work of the step above. Its
 * library can write a linked program out and take it back (glGetProgramBinary), but has that turned
 * off here: the number of formats is 0 because there is no disk cache. This sets it to 1, at the
 * place _mesa_ProgramBinary in devkitPro's libEGL.a (Mesa 20.1.0-rc3) reads it from, and keeps that
 * only if glGetIntegerv then says 1. prog_pack.bin and prog_cache.bin, as above. */
#define PMAGIC 0x33475250u   /* PRG3: change it with shader_cheap() in d3d12_gl.c too */
typedef struct { uint32_t magic, size; uint64_t hv, hp, sum; } PHead;
typedef struct { uint64_t hv, hp; const uint8_t* p; uint32_t n; } PEnt;
static PEnt* s_p; static uint32_t s_pn, s_pcap; static int s_prog = -1;
extern __thread void* _glapi_tls_Context;
extern void _mesa_GetIntegerv(unsigned, int*);
void __wrap_st_get_program_binary_driver_sha1(void* ctx, uint8_t* sha1) { (void)ctx; memcpy(sha1, "invizimals-gm20b-002", 20); }
static void padd(uint64_t hv, uint64_t hp, const uint8_t* p, uint32_t n)
{ if (s_pn == s_pcap) { s_pcap = s_pcap ? s_pcap * 2 : 256; s_p = (PEnt*)realloc(s_p, s_pcap * sizeof *s_p); } s_p[s_pn++] = (PEnt){ hv, hp, p, n }; }
static void pload(const char* name)
{
    FILE* f = fopen(name, "rb"); if (!f) return;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 ? (uint8_t*)malloc((size_t)n) : NULL; const size_t got = d ? fread(d, 1, (size_t)n, f) : 0; fclose(f);
    size_t at = 0; unsigned k = 0; PHead h;
    while (at + sizeof h <= got) {
        memcpy(&h, d + at, sizeof h); if (h.magic != PMAGIC || h.size > got - at - sizeof h) break;
        at += sizeof h;
        if (h.sum == mix(2, d + at, h.size)) { padd(h.hv, h.hp, d + at, h.size); k++; }
        at += h.size; }
    trim(name, d, at, got);
    fprintf(stderr, "[nvcache] %u programs from %s\n", k, name);
}
static int programs_on(void)
{
    if (s_prog >= 0) return s_prog;
    const char* e = getenv("PROG_CACHE"); int was = -1, is = -1; s_prog = 0;
    if ((e && *e == '0') || !_glapi_tls_Context) return 0;
    int* at = (int*)((char*)_glapi_tls_Context + 0x10000 + 4876);
    _mesa_GetIntegerv(0x87FE, &was);   /* GL_NUM_PROGRAM_BINARY_FORMATS */
    if (was == 0 && *at == 0) { *at = 1; _mesa_GetIntegerv(0x87FE, &is); if (is != 1) *at = 0; }
    if (was != 1 && is != 1) { fprintf(stderr, "[nvcache] this driver keeps no programs\n"); return 0; }
    s_prog = 1; pload("prog_pack.bin"); pload("prog_cache.bin"); return 1;
}
const void* nx_prog_find(uint64_t hv, uint64_t hp, int* n)
{ if (programs_on()) for (uint32_t i = 0; i < s_pn; i++) if (s_p[i].hv == hv && s_p[i].hp == hp) { *n = (int)s_p[i].n; return s_p[i].p; } return NULL; }
int nx_prog_keeps(void) { return programs_on(); }
void nx_prog_save(uint64_t hv, uint64_t hp, const void* d, int n)
{
    const PHead h = { PMAGIC, (uint32_t)n, hv, hp, mix(2, d, (size_t)n) };
    FILE* f = fopen("prog_cache.bin", "ab"); if (f) { fwrite(&h, sizeof h, 1, f); fwrite(d, 1, (size_t)n, f); fclose(f); }
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
void nx_shader_cache_report(void) { fprintf(stderr, "[nvcache] %u from the cache, %u generated in %.0f ms%s", s_hit, s_made, s_ms, s_mode == 2 ? "" : "\n"); if (s_mode == 2) fprintf(stderr, "; compared: %u same, %u different\n", s_same, s_diff); }

void __wrap__debug_vprintf(const char* f, va_list a);
static void nx_print(const char* f, ...) { va_list a; va_start(a, f); __wrap__debug_vprintf(f, a); va_end(a); }
uint64_t nx_pair[2];   /* the shader pair being set up, for NV_LOG=1: what each came to (key as in nv_pack.bin) */
static void tell(const struct nv50_ir_prog_info* i, uint64_t k0)
{ static int on = -1; if (on < 0) on = getenv("NV_LOG") != NULL;
  if (on) fprintf(stderr, "[nvsh] %016llx/%016llx %s %016llx %u bytes %d gprs %u ins\n", (unsigned long long)nx_pair[0], (unsigned long long)nx_pair[1], i->type == PIPE_SHADER_VERTEX ? "vs" : "fs", (unsigned long long)k0, i->bin.codeSize, i->bin.maxGPR + 1, i->bin.instructions); }
static int s_print;
bool __real__ZN7nv50_ir7Program10emitBinaryEP17nv50_ir_prog_info(void* prog, struct nv50_ir_prog_info* info);
void _ZN7nv50_ir7Program5printEv(void* prog);
bool __wrap__ZN7nv50_ir7Program10emitBinaryEP17nv50_ir_prog_info(void* prog, struct nv50_ir_prog_info* info) { if (s_print) _ZN7nv50_ir7Program5printEv(prog); return __real__ZN7nv50_ir7Program10emitBinaryEP17nv50_ir_prog_info(prog, info); }
int __wrap_nv50_ir_generate_code(struct nv50_ir_prog_info* info)
{
    if (s_mode < 0) { const char* e = getenv("NV_CACHE"); s_mode = e && *e ? atoi(e) : 1; if (s_mode) { load("nv_pack.bin"); load("nv_cache.bin"); } }
    if (!s_mode || info->type == PIPE_SHADER_COMPUTE || info->bin.sourceRep != PIPE_SHADER_IR_TGSI || !info->bin.source) {
        const double t = now(); const int r = __real_nv50_ir_generate_code(info); s_ms += now() - t; s_made++; return r; }
    /* x * 0 = 0, the RSX's rule, by the multiplier itself; shader_cheap() leaves the comparisons out */
    { static int cheap = -1; if (cheap < 0) { const char* e = getenv("SHADER_CHEAP"); cheap = !(e && *e == '0'); } if (cheap && info->type == PIPE_SHADER_VERTEX) info->io.mul_zero_wins = true; }
    const struct tgsi_header* th = (const struct tgsi_header*)info->bin.source; const size_t nt = (size_t)(th->HeaderSize + th->BodySize) * sizeof(struct tgsi_token);
    struct nv50_ir_prog_info* k = (struct nv50_ir_prog_info*)malloc(sizeof *k); memcpy(k, info, sizeof *k); clear_ptrs(k);
    const uint64_t k0 = mix(mix(0x243F6A88ull, k, sizeof *k), th, nt), k1 = mix(mix(0x85A308D3ull, k, sizeof *k), th, nt) ^ nt; free(k);
    const uint8_t* p = find(k0, k1);
    /* NV_PRINT=<pixel program>: the chip code of that pair, as text (with PROG_CACHE=0) */
    { static uint64_t want; static int on = -1; if (on < 0) { const char* e = getenv("NV_PRINT"); on = e && *e; if (on) want = strtoull(e, NULL, 16); }
      static int all = -1; if (all < 0) { const char* e = getenv("NV_PRINT"); all = e && !strcmp(e, "vs"); }   /* =vs: every vertex program, each with its pair */
      if (all && info->type == PIPE_SHADER_VERTEX) { nx_print("### %016llx/%016llx\n", (unsigned long long)nx_pair[0], (unsigned long long)nx_pair[1]); s_print = 1; const int r = __real_nv50_ir_generate_code(info); s_print = 0; return r; }
      if (on && nx_pair[1] == want) { s_print = 1; const int r = __real_nv50_ir_generate_code(info); s_print = 0; return r; } }
    if (p && s_mode != 2 && restore(info, p)) { s_hit++; tell(info, k0); return 0; }
    const double t = now(); const int r = __real_nv50_ir_generate_code(info); s_ms += now() - t; s_made++;
    if (r) return r;
    tell(info, k0);
    if (!p) { save(info, k0, k1); p = s_mode == 2 ? find(k0, k1) : NULL; }
    if (p && s_mode == 2) {   /* the driver goes on with its own; the cached one must say the same */
        struct nv50_ir_prog_info* c = (struct nv50_ir_prog_info*)calloc(1, sizeof *c), *a = (struct nv50_ir_prog_info*)malloc(sizeof *a);
        if (restore(c, p)) {
            const FixInfo *x = (const FixInfo*)info->bin.fixupData, *y = (const FixInfo*)c->bin.fixupData; const uint32_t nx = x ? x->count : 0;
            int same = c->bin.codeSize == info->bin.codeSize && !memcmp(c->bin.code, info->bin.code, info->bin.codeSize) && nx == (y ? y->count : 0);
            /* both sets of patches, for each way of binding, on copies of the code */
            for (unsigned m = 0; same && nx && m < 4; m++) {
                const FixData d = { m & 1, m >> 1 & 1, 0 }; uint32_t *u = (uint32_t*)malloc(info->bin.codeSize), *w = (uint32_t*)malloc(info->bin.codeSize);
                memcpy(u, info->bin.code, info->bin.codeSize); memcpy(w, u, info->bin.codeSize);
                for (uint32_t i = 0; i < nx; i++) { x->entry[i].apply(&x->entry[i], u, &d); y->entry[i].apply(&y->entry[i], w, &d); }
                same = !memcmp(u, w, info->bin.codeSize); free(u); free(w); }
            free(c->bin.code); free(c->bin.relocData); free(c->bin.fixupData);
            memcpy(a, info, sizeof *a); clear_ptrs(a); clear_ptrs(c); same = same && !memcmp(a, c, sizeof *a);
            if (same) s_same++; else s_diff++; }
        free(a); free(c); }
    return r;
}

/* What the driver prints (NV_PRINT); it went nowhere. */
#include <stdarg.h>
void __wrap__debug_vprintf(const char* f, va_list a) { static FILE* o; if (!o) o = fopen("nv_print.txt", "w"); if (o) { vfprintf(o, f, a); fflush(o); } }
