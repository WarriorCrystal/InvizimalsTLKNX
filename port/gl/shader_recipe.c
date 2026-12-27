/* shader_recipe <recipe.txt> <USRDIR> <out glsl_pack.bin>: the games' shaders as OpenGL text, straight from the
 * player's own files, for the Switch version to compile before play. Nothing is run or drawn.
 *
 * A line of the recipe is a shader the games use (scripts/make_recipe.py wrote it from recordings):
 *   V|P <file> <offset> <bytes> <settings> <key>
 * file: E = EBOOT.elf, A = ARENA.elf, M = ARENA.MPK; settings: word:value,... in hex, "-" for none (P: RsxFpText; V: the
 * vertex textures, the attributes in use, the register of rsx_text_vs_object). Vertex programs (V) lie in the files as
 * little-endian words, pixel programs (P) as the RSX reads them. The key is the hash the renderer looks the text up by;
 * a text that comes out with another one means a wrong disc or changed code.
 *   T vs|ps <key> <bytes>, then that many bytes: a shader of the renderer itself, as text. */
#include "d3d12_gl_xlat.h"
#include "ps3emu/ps3types.h"
#include "rsx_shader_text.h"
#ifdef _WIN32
#define seek _fseeki64
#else
#define seek fseeko
#endif
static char hlsl[RSX_FP_HLSL_BUFFER_SIZE];
static void words(char* s, u32* w, u32 n)
{
    if (*s == '-') return;
    for (char* p = s; *p;) { const u32 i = (u32)strtoul(p, &p, 16); if (*p++ != ':') break; const u32 v = (u32)strtoul(p, &p, 16);
        if (i < n) w[i] = v; if (*p == ',') p++; }
}
int main(int c, char** v)
{
    const int keys = c == 5 && !strcmp(v[4], "keys");   /* for make_recipe.py: say what each line's hashes are */
    if (c != 4 && !keys) { fprintf(stderr, "shader_recipe <recipe.txt> <USRDIR> <out>\n"); return 2; }
    FILE* in = fopen(v[1], "rb"); FILE* src[3]; static const char* const nm[3] = { "EBOOT.elf", "ARENA.elf", "ARENA.MPK" };
    if (!in) { fprintf(stderr, "no %s\n", v[1]); return 1; }
    for (int i = 0; i < 3; i++) { char p[1024]; snprintf(p, sizeof p, "%s/%s", v[2], nm[i]); if (!(src[i] = fopen(p, "rb"))) { fprintf(stderr, "no %s\n", p); return 1; } }
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s.part", v[3]); FILE* out = fopen(tmp, "wb"); if (!out) { fprintf(stderr, "cannot write %s\n", tmp); return 1; }
    static char l[65536], set[32768]; static u32 uc[4096]; unsigned n = 0, bad = 0;
    while (fgets(l, sizeof l, in)) {
        char kind, file; unsigned long long off, key; unsigned len; char st[4]; char* text = NULL; char* err = NULL; int ps;
        if (*l == '#' || *l == '\n' || *l == '\r') continue;
        if (sscanf(l, "T %3s %llx %u", st, &key, &len) == 3) {
            text = (char*)calloc(1, len + 1); if (fread(text, 1, len, in) != len) { fprintf(stderr, "the recipe is cut off\n"); return 1; }
        } else {
            if (sscanf(l, "%c %c %llx %x %32767s %llx", &kind, &file, &off, &len, set, &key) != 6 || len > sizeof uc || (len & 15)) { fprintf(stderr, "bad line: %.80s\n", l); return 1; }
            FILE* f = src[file == 'E' ? 0 : file == 'A' ? 1 : 2]; memset(uc, 0, sizeof uc);
            if (seek(f, (long long)off, SEEK_SET) || fread(uc, 1, len, f) != len) { fprintf(stderr, "%016llx: outside its file\n", key); bad++; continue; }
            ps = kind == 'P'; int ok;
            if (ps) { RsxFpText k; memset(&k, 0, sizeof k); words(set, (u32*)&k, sizeof k / 4); ok = rsx_text_fs((const u8*)uc, len, &k, hlsl, sizeof hlsl); }
            else {
                u32 s[3] = { 0 }; words(set, s, 3);
                for (u32 i = 0; i < len / 4; i++) uc[i] = __builtin_bswap32(uc[i]);
                ok = rsx_text_vs((const u8*)uc, len, s[0], hlsl, sizeof hlsl); if (ok > 0) rsx_text_vs_object(hlsl, sizeof hlsl, (int)s[2], s[1]);
            }
            if (keys) { if (ok > 0) printf("%016llx %016llx\n", rsx_text_hash(hlsl, strlen(hlsl)), (unsigned long long)xlat_key(hlsl, strlen(hlsl), ps)); else printf("- -\n"); continue; }
            if (ok <= 0 || xlat_key(hlsl, strlen(hlsl), ps) != key) { fprintf(stderr, "%016llx: comes out differently\n", key); bad++; continue; }
            text = hlsl_to_glsl(hlsl, strlen(hlsl), ps, &err);
            if (!text) { fprintf(stderr, "%016llx: %s\n", key, err ? err : "?"); bad++; continue; }
        }
        const uint64_t k = key; const u32 tl = (u32)strlen(text); fwrite(&k, 1, 8, out); fwrite(&tl, 1, 4, out); fwrite(text, 1, tl, out); free(text); n++;
    }
    if (keys) { fclose(out); remove(tmp); return 0; }
    if (fclose(out) || bad) { fprintf(stderr, "%u of %u shaders failed\n", bad, n + bad); remove(tmp); return 1; }
    remove(v[3]); if (rename(tmp, v[3])) { fprintf(stderr, "cannot write %s\n", v[3]); return 1; }
    printf("%u shaders\n", n); return 0;
}
