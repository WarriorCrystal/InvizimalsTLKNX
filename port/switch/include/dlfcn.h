#ifndef NX_DLFCN_H
#define NX_DLFCN_H
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { const char* dli_fname; void* dli_fbase; const char* dli_sname; void* dli_saddr; } Dl_info;
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100
#define RTLD_DEFAULT ((void*)0)
static inline void* dlopen(const char* n, int f) { (void)n; (void)f; return 0; }
static inline void* dlsym(void* h, const char* n) { (void)h; (void)n; return 0; }
static inline int   dlclose(void* h) { (void)h; return 0; }
static inline char* dlerror(void) { return (char*)"no dynamic libraries"; }
static inline int   dladdr(const void* a, Dl_info* i) { (void)a; (void)i; return 0; }
#ifdef __cplusplus
}
#endif
#endif
