#ifndef D3D12_GL_XLAT_H
#define D3D12_GL_XLAT_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
char* hlsl_to_glsl(const char* src, size_t len, int ps, char** err);
#ifdef __cplusplus
}
#endif
#endif
