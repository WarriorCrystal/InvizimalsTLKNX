#ifndef D3D12_GL_XLAT_H
#define D3D12_GL_XLAT_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* What the caches and packs of texts go by. */
#include <stdint.h>
#define XLAT_VERSION 1u
static inline uint64_t xlat_key(const void* text, size_t n, int ps)
{
    uint64_t h = 14695981039346656037ull + XLAT_VERSION * 2654435761ull + (uint64_t)ps; const uint8_t* b = (const uint8_t*)text;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h ? h : 1;
}
char* hlsl_to_glsl(const char* src, size_t len, int ps, char** err);
#ifdef __cplusplus
}
#endif
#endif
