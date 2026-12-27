/* d3d12_gl.c -- the D3D12 subset of d3d12_gl.h on OpenGL 4.3 core plus
 * ARB_clip_control, ARB_buffer_storage (Mesa on the Switch has both).
 *
 * Commands run in the order they are recorded: the renderer records one list,
 * on one thread, and submits it at once. The GL calls themselves are made by a
 * second thread (d3d12_gl_thread.h), or where they are recorded (GL_THREAD=0).
 *
 * glClipControl(UPPER_LEFT, ZERO_TO_ONE) gives D3D's conventions: row 0 of a
 * render target is its top, depth is 0..1, gl_FragCoord counts from the top.
 * Only the last blit to the window turns the picture over.
 *
 * Upload heaps are persistently mapped coherent buffers. Texture staging and
 * readback go through plain memory (UPLOAD_CPU, READBACK).
 */
#ifdef RSX_D3D12_ON_GL
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include "win32_compat.h"
#endif
#include "d3d12_gl.h"
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <pthread.h>
#include "GL/glcorearb.h"
#include "gl_funcs.h"

#define F(T, N) static PFNGL##T##PROC gl##N;
GL_FUNCS(F)
#undef F
#define LOGE(...) do { fprintf(stderr, "[gl] " __VA_ARGS__); fputc('\n', stderr); } while (0)

/* ---- context -------------------------------------------------------------- */
#ifdef _WIN32
static HDC s_dc; static HGLRC s_rc; static HWND s_win;
static BOOL (WINAPI* s_swap_interval)(int);
static void* gl_sym(const char* n)
{
    void* p = (void*)wglGetProcAddress(n);
    if (p && p != (void*)1 && p != (void*)2 && p != (void*)3 && p != (void*)-1) return p;
    return (void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), n);
}
static int ctx_make(HWND w)
{
    s_win = w; s_dc = GetDC(w);
    PIXELFORMATDESCRIPTOR pf = { sizeof pf, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    pf.cAlphaBits = 8;
    if (!SetPixelFormat(s_dc, ChoosePixelFormat(s_dc, &pf), &pf)) return 0;
    HGLRC t = wglCreateContext(s_dc);
    if (!t || !wglMakeCurrent(s_dc, t)) return 0;
    HGLRC (WINAPI* mk)(HDC, HGLRC, const int*) = (void*)wglGetProcAddress("wglCreateContextAttribsARB");
    const int at[] = { 0x2091, 4, 0x2092, 3, 0x9126, 1, 0x2094, getenv("GL_DEBUG") ? 1 : 0, 0 };
    s_rc = mk ? mk(s_dc, 0, at) : t;
    if (s_rc && s_rc != t) { wglMakeCurrent(s_dc, s_rc); wglDeleteContext(t); }
    s_swap_interval = (void*)wglGetProcAddress("wglSwapIntervalEXT");
    return s_rc != 0;
}
static void ctx_size(int* w, int* h) { RECT r; GetClientRect(s_win, &r); *w = r.right; *h = r.bottom; }
static void ctx_interval(int n) { if (s_swap_interval) s_swap_interval(n); }
static void ctx_swap(void) { SwapBuffers(s_dc); }
#else
#include <switch.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
static EGLDisplay s_dpy; static EGLSurface s_surf; static EGLContext s_ctx;
static void* gl_sym(const char* n) { return (void*)eglGetProcAddress(n); }
static int ctx_make(HWND w)
{
    (void)w;
    NWindow* nw = nwindowGetDefault();
    nwindowSetDimensions(nw, 1280, 720);
    s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(s_dpy, 0, 0)) return 0;
    eglBindAPI(EGL_OPENGL_API);
    static const EGLint cfg[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                  EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0, EGL_NONE };
    EGLConfig c; EGLint n = 0;
    if (!eglChooseConfig(s_dpy, cfg, &c, 1, &n) || !n) { LOGE("no EGL config"); return 0; }
    s_surf = eglCreateWindowSurface(s_dpy, c, nw, 0);
    static const EGLint at[] = { EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,
                                 EGL_CONTEXT_MAJOR_VERSION_KHR, 4, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE };
    s_ctx = eglCreateContext(s_dpy, c, EGL_NO_CONTEXT, at);
    if (!s_surf || !s_ctx) { LOGE("EGL surface/context failed 0x%X", eglGetError()); return 0; }
    return eglMakeCurrent(s_dpy, s_surf, s_surf, s_ctx);
}
static void ctx_size(int* w, int* h) { *w = 1280; *h = 720; }
static void ctx_interval(int n)
{
    eglSwapInterval(s_dpy, n);
#ifdef __SWITCH__
    static int set = 1;                /* EGL here knows 0 and 1; back to 1 has to be said too */
    if (n >= 1 && (n > 1 || set > 1)) nwindowSetSwapInterval(nwindowGetDefault(), (u32)n);
    set = n;
#endif
}
static void ctx_swap(void) { eglSwapBuffers(s_dpy, s_surf); }
#endif

/* ---- objects --------------------------------------------------------------- */
typedef struct { const void* vt; LONG ref; } Obj;
static HRESULT STD_SetName(ID3D12Object* o, LPCWSTR n) { (void)o; (void)n; return 0; }
#define SETNAME (void*)STD_SetName
static ULONG rel_free(void* o) { Obj* b = (Obj*)o; if (--b->ref > 0) return (ULONG)b->ref; free(b); return 0; }
static void* obj_new(size_t n, const void* vt) { Obj* o = (Obj*)calloc(1, n); if (o) { o->vt = vt; o->ref = 1; } return o; }

typedef struct { GLenum ifmt, fmt, type; int bpp, block; } Fmt;
static int fmt_of(DXGI_FORMAT f, Fmt* o)
{
    switch ((int)f) {
#define C(d, i, f2, t, b) case d: *o = (Fmt){ i, f2, t, b, 0 }; return 1;
    C(DXGI_FORMAT_R32G32B32A32_FLOAT, GL_RGBA32F, GL_RGBA, GL_FLOAT, 16)
    C(DXGI_FORMAT_R16G16B16A16_FLOAT, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8)
    C(DXGI_FORMAT_R32G32_FLOAT, GL_RG32F, GL_RG, GL_FLOAT, 8)
    C(DXGI_FORMAT_R8G8B8A8_TYPELESS, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4)
    C(DXGI_FORMAT_R8G8B8A8_UNORM, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4)
    C(DXGI_FORMAT_B8G8R8A8_UNORM, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4)     /* R and B change places in the view */
    C(DXGI_FORMAT_B8G8R8A8_TYPELESS, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4)
    C(DXGI_FORMAT_R16G16_FLOAT, GL_RG16F, GL_RG, GL_HALF_FLOAT, 4)
    C(DXGI_FORMAT_R16G16_UNORM, GL_RG16, GL_RG, GL_UNSIGNED_SHORT, 4)
    C(DXGI_FORMAT_R32_FLOAT, GL_R32F, GL_RED, GL_FLOAT, 4)
    C(DXGI_FORMAT_R8G8_UNORM, GL_RG8, GL_RG, GL_UNSIGNED_BYTE, 2)
    C(DXGI_FORMAT_R16_FLOAT, GL_R16F, GL_RED, GL_HALF_FLOAT, 2)
    C(DXGI_FORMAT_R16_UNORM, GL_R16, GL_RED, GL_UNSIGNED_SHORT, 2)
    C(DXGI_FORMAT_R8_UNORM, GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1)
    C(DXGI_FORMAT_D24_UNORM_S8_UINT, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 4)
    C(DXGI_FORMAT_R24G8_TYPELESS, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 4)
#undef C
    case DXGI_FORMAT_BC1_UNORM: *o = (Fmt){ 0x83F1, 0x83F1, 0, 8, 4 }; return 1;
    case DXGI_FORMAT_BC2_UNORM: *o = (Fmt){ 0x83F2, 0x83F2, 0, 16, 4 }; return 1;
    case DXGI_FORMAT_BC3_UNORM: *o = (Fmt){ 0x83F3, 0x83F3, 0, 16, 4 }; return 1;
    }
    return 0;
}

typedef struct { GLuint tex; uint32_t key; } View;
typedef struct Res {
    Obj o;
    int buffer;            /* 1 = buffer */
    GLuint gl;             /* buffer or texture name; 0 for plain memory */
    uint8_t* cpu;          /* mapping, or the plain memory itself */
    int own_cpu;
    UINT64 size; UINT index;
    UINT w, h, layers, mips; DXGI_FORMAT fmt; Fmt f; GLenum target;
    View* views; int nviews; struct Res* next;
    int shown;             /* a picture of the swap chain */
    unsigned gen;          /* counts the trades of storage (stor_swap) */
} Res;
static Res* s_texres;

#define MAX_BUF 4096
static Res* s_buf[MAX_BUF];

typedef struct { int kind;                 /* 0 none, 1 texture, 2 texel buffer, 3 sampler, 4 rtv, 5 dsv */
                 GLuint gl; GLenum target; Res* res; GLuint tbo; unsigned gen; DXGI_FORMAT fmt; UINT map; /* of a texture: desc_gl */ } Desc;
typedef struct { Obj o; UINT n; Desc* d; } Heap;
typedef struct { Obj o; UINT np; D3D12_ROOT_PARAMETER p[32]; D3D12_DESCRIPTOR_RANGE r[32][2]; UINT ns; D3D12_STATIC_SAMPLER_DESC s[8]; GLuint sgl[8]; } RootSig;
typedef struct { Obj o; SIZE_T n; char* p; } Blob;
typedef struct { Obj o; UINT64 done, pend_v[16]; GLsync pend[16]; int np; } Fence;

/* What a program binds, parsed from the translator's //@ lines. */
typedef struct { int unit, t, s, vs; char kind; } TexRef;
typedef struct { int bind, b, vs; } CbRef;
typedef struct { TexRef t[40]; int nt; CbRef c[8]; int nc; int clip; struct { int loc, ix; char sem[16]; } a[16]; int na; } Meta;
typedef struct Prog { uint64_t hv, hp; GLuint gl; Meta m;
    int rule;                       /* its row in alpha_rules.h, -1: it drops pixels in ways not proven, -2: it drops none */
    struct Prog *full, *depth;      /* the same without the alpha test; the vertex shader alone. NULL: none */
    int sizeu;                      /* the unit whose size it asks for, or -1 */
    struct Spec *spec; int nspec;   /* the same made for constants that are 0 or 1 (spec_of), the narrowest first */
} Prog;
typedef struct Spec { Prog* pr; uint64_t z[4], o[4]; uint32_t unorm, wh; int unit; } Spec;
typedef struct Pso {
    Obj o; Prog* pr; GLuint vao; D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
    uint32_t slots; D3D12_VERTEX_BUFFER_VIEW vb[16];   /* input slots read, and what the VAO has bound to them */
    struct { int param, offs; int sparam, soffs, sstatic; } tb[40];
    int cparam[8]; int unorm;                          /* unorm: 1 all targets hold 0..1, 2 not, 0 not looked yet */
} Pso;

static struct {
    pthread_t thread; int started;
    /* cached GL state */
    GLuint prog, vao, fbo, ibuf; int fbo_n; GLuint fbo_rt[4], fbo_ds;
    Pso* pso; const Pso* applied; int pso_dirty, clip_on;
    GLuint utex[48]; GLenum utgt[48]; GLuint usmp[48]; int active;
    struct { GLuint b; GLintptr o; } ub[16];
    int vp_dirty, sc_dirty; D3D12_VIEWPORT vp; D3D12_RECT sc; UINT sref; int sref_dirty;
    D3D12_VERTEX_BUFFER_VIEW vb[16]; int vb_dirty; D3D12_INDEX_BUFFER_VIEW ib;
    GLenum mode;
    RootSig* rs;
    struct { UINT64 table; UINT64 cbv; uint32_t k[32]; int nk, dirty; GLintptr koff; } root[32];
    Res* kring; UINT kpos;
    GLuint null2d; int bufalign;
    unsigned long long draws, texb;
    int zmask, no_colour, mask_dirty;                /* depth writes as set (-1: unknown); colour writes held off for a depth pass */
} S = { .zmask = -1 };
static void later_flush(void);
/* Whole-picture copies that wait until somebody needs them. d is to hold what s holds. Reading d, or drawing to
 * either, makes the copy; if d is overwritten nobody wanted it; and if s is about to be overwritten as a whole, the
 * two trade their storage, and no copy is ever made. The renderer passes each finished picture through several
 * surfaces (the game's own round trip through main memory, the swap chain, one kept for whoever asks).
 * COPY_LAZY=0: every copy at once. COPY_LAZY=2 (PC): what a trade leaves behind is painted magenta, and what a
 * waiting copy came to is compared with one made at once. */
#define MAX_PEND 4
static struct Pend { Res *d, *s; } s_pend[MAX_PEND]; static int s_npend, s_nhit; static Res* s_hit[MAX_PEND];   /* hit: this draw reads it */
static Res* s_traded[16]; static int s_ntraded;   /* resources that ever traded: a descriptor may hold an old name */
static void pend_read(Res* r); static void pend_part(Res* r); static void pend_full(Res* r); static void pend_gone(Res* r);
static inline void pend_draw(GLuint t) { for (int i = 0; i < s_npend; i++) { Res* r = t == s_pend[i].d->gl ? s_pend[i].d : t == s_pend[i].s->gl ? s_pend[i].s : NULL; if (r) { pend_part(r); return; } } }

static void chk_thread(void)
{
    static int said;
    if (!pthread_equal(S.thread, pthread_self()) && !said) { said = 1; LOGE("WARNING: a second thread is rendering; GL has one context"); }
}
static void bind_unit(int u, GLenum target, GLuint tex)
{
    if (S.utex[u] == tex && S.utgt[u] == target) return;
    if (S.active != u) { glActiveTexture(GL_TEXTURE0 + (GLenum)u); S.active = u; }
    glBindTexture(target, tex);
    S.utex[u] = tex; S.utgt[u] = target;
}
/* Unit 47 is for work outside draws. */
static void edit_tex(GLenum target, GLuint tex) { bind_unit(47, target, tex); if (S.active != 47) { glActiveTexture(GL_TEXTURE0 + 47); S.active = 47; } }

/* ---- framebuffers ------------------------------------------------------------ */
typedef struct { GLuint fbo; int n; GLuint rt[4], ds; } Fb;
static Fb s_fb[512]; static int s_nfb;
static void tex_forget(GLuint t)
{
    for (int i = 0; i < s_nfb; i++) {
        int hit = s_fb[i].ds == t;
        for (int k = 0; k < s_fb[i].n; k++) hit |= s_fb[i].rt[k] == t;
        if (!hit) continue;
        if (S.fbo == s_fb[i].fbo) { glBindFramebuffer(GL_FRAMEBUFFER, 0); S.fbo = 0; }
        glDeleteFramebuffers(1, &s_fb[i].fbo);
        s_fb[i--] = s_fb[--s_nfb];
    }
    for (int u = 0; u < 48; u++) if (S.utex[u] == t) S.utex[u] = 0;
}
static GLuint fb_get(int n, const GLuint* rt, GLuint ds)
{
    for (int i = 0; i < s_nfb; i++)
        if (s_fb[i].n == n && s_fb[i].ds == ds && !memcmp(s_fb[i].rt, rt, sizeof(GLuint) * (size_t)n)) return s_fb[i].fbo;
    if (s_nfb == 512) { glDeleteFramebuffers(1, &s_fb[0].fbo); s_fb[0] = s_fb[--s_nfb]; }
    Fb* f = &s_fb[s_nfb++]; memset(f, 0, sizeof *f);
    f->n = n; f->ds = ds; memcpy(f->rt, rt, sizeof(GLuint) * (size_t)n);
    glGenFramebuffers(1, &f->fbo); glBindFramebuffer(GL_FRAMEBUFFER, f->fbo); S.fbo = f->fbo;
    GLenum db[4];
    for (int i = 0; i < n; i++) {
        db[i] = GL_COLOR_ATTACHMENT0 + (GLenum)i;
        glFramebufferTexture2D(GL_FRAMEBUFFER, db[i], GL_TEXTURE_2D, rt[i], 0);
    }
    if (ds) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, ds, 0);
    if (n) glDrawBuffers(n, db); else { GLenum none = GL_NONE; glDrawBuffers(1, &none); glReadBuffer(GL_NONE); }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) LOGE("framebuffer incomplete 0x%X (n=%d ds=%u)", st, n, ds);
    return f->fbo;
}
static void bind_fb(GLuint f) { if (S.fbo != f) { glBindFramebuffer(GL_FRAMEBUFFER, f); S.fbo = f; } }
static void bind_targets(void) { bind_fb(fb_get(S.fbo_n, S.fbo_rt, S.fbo_ds)); }

/* ---- measuring --------------------------------------------------------------------
 * GPU_PROF=<from s>:<secs>: shaded pixels and GPU time of each shader, by the targets it draws to
 * (one query pair per draw: slow, for the PC). GPU_PASS=<s>: every so many seconds, GPU time per
 * pass (run of draws on the same targets) of one frame; cheap enough to leave on. */
#ifdef __SWITCH__
#define GPU_NS(t) ((double)(t) * 625.0 / 384.0)   /* the chip counts at 614.4 MHz and Mesa hands that out as nanoseconds (as in deko3d's dkTimestampToNs) */
#else
#define GPU_NS(t) ((double)(t))
#endif
static double s_hc[4], s_hm[3], s_hb; static unsigned s_hn[3];   /* hitch() */
unsigned g_gl_draws, g_gl_frames;   /* counted always, for whoever times frames */
typedef struct { GLuint q[4]; int row; } PQ;
typedef struct { uint64_t hv, hp; GLuint rt, ds; int n, w, h; char f[40]; unsigned long long px, ns, draws, ix, vs, tri; uint64_t z[4], o[4]; uint32_t ph, un, wh; } PRow;
static PQ* s_pq; static int s_npq, s_cpq; static PRow s_prow[2048]; static int s_nprow, s_prof_on, s_pframes; static double s_pt0, s_pfrom, s_psecs;
static PFNGLGENQUERIESPROC pGenQ; static PFNGLBEGINQUERYPROC pBegQ; static PFNGLENDQUERYPROC pEndQ; static PFNGLGETQUERYOBJECTUI64VPROC pGetQ; static PFNGLQUERYCOUNTERPROC pCntQ;
static double ms_now(void);
static void tgt_name(GLuint rt0, GLuint ds, int n, char* f, int* w, int* h);
static int prof_init(void)
{
    static int st = -1; if (st >= 0) return st; st = 0;
    const char* e = getenv("GPU_PROF"); const char* p = getenv("GPU_PASS");
    if (!e && !p) return 0;
    pGenQ = (PFNGLGENQUERIESPROC)gl_sym("glGenQueries"); pBegQ = (PFNGLBEGINQUERYPROC)gl_sym("glBeginQuery"); pEndQ = (PFNGLENDQUERYPROC)gl_sym("glEndQuery");
    pGetQ = (PFNGLGETQUERYOBJECTUI64VPROC)gl_sym("glGetQueryObjectui64v"); pCntQ = (PFNGLQUERYCOUNTERPROC)gl_sym("glQueryCounter");
    if (!pGenQ || !pBegQ || !pEndQ || !pGetQ || !pCntQ) return 0;
    s_pt0 = ms_now(); if (e) { sscanf(e, "%lf:%lf", &s_pfrom, &s_psecs); st = 1; } else { s_psecs = atof(p); if (s_psecs <= 0) s_psecs = 10; st = 2; }
    return st;
}
static void prof_frame(void);
static int prof_draw_begin(uint64_t hv, uint64_t hp); static unsigned s_draw_n;
static void prof_draw_end(void);
static void pass_note(const char* what); static int s_seg_on;
static void pass_frame(void);
static void gpu_time(int end);

/* Uniform memory is rewritten between submissions, and by the ring when it comes round. The
 * console's driver flushes its caches when this has changed, not for every draw (nx_gm20b.h). */
#ifdef __SWITCH__
extern volatile unsigned nx_cb_epoch;
#define CB_REWRITTEN() ((void)nx_cb_epoch++)
#else
#define CB_REWRITTEN() ((void)0)
#endif

/* ---- resources ------------------------------------------------------------------ */
static ULONG res_release(ID3D12Resource* s)
{
    Res* r = (Res*)s;
    if (--r->o.ref > 0) return (ULONG)r->o.ref;
    later_flush();
    pend_gone(r);
    if (r->buffer) {
        s_buf[r->index] = NULL;
        if (r->gl) glDeleteBuffers(1, &r->gl);
        if (S.ibuf == r->gl) S.ibuf = 0;
        for (int i = 0; i < 16; i++) if (S.ub[i].b == r->gl) S.ub[i].b = 0;
        if (r->own_cpu) free(r->cpu);
    } else {
        for (int i = 0; i < r->nviews; i++) { tex_forget(r->views[i].tex); glDeleteTextures(1, &r->views[i].tex); }
        free(r->views);
        for (Res** q = &s_texres; *q; q = &(*q)->next) if (*q == r) { *q = r->next; break; }
        tex_forget(r->gl); glDeleteTextures(1, &r->gl);
    }
    free(r);
    return 0;
}
static HRESULT res_map(ID3D12Resource* s, UINT sub, const D3D12_RANGE* rr, void** out) { (void)sub; (void)rr; *out = ((Res*)s)->cpu; return *out ? 0 : E_FAIL; }
static void res_unmap(ID3D12Resource* s, UINT sub, const D3D12_RANGE* rr) { (void)s; (void)sub; (void)rr; }
static D3D12_GPU_VIRTUAL_ADDRESS res_va(ID3D12Resource* s) { return ((UINT64)((Res*)s)->index << 40); }
static Res* va_res(UINT64 va, UINT64* off) { *off = va & ((1ull << 40) - 1); return s_buf[(va >> 40) % MAX_BUF]; }
static ID3D12ResourceVtbl s_res_vt = { res_release, SETNAME, res_map, res_unmap, res_va };

static Res* res_buffer(UINT64 size, int type)
{
    Res* r = (Res*)obj_new(sizeof *r, &s_res_vt);
    if (!r) return NULL;
    r->buffer = 1; r->size = size;
    UINT i = 1; while (i < MAX_BUF && s_buf[i]) i++;
    if (i == MAX_BUF) { free(r); LOGE("out of buffer slots"); return NULL; }
    r->index = i;
    if (type == D3D12_HEAP_TYPE_UPLOAD) {
        const GLbitfield fl = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        while (glGetError()) {}
        glGenBuffers(1, &r->gl);
        glBindBuffer(GL_COPY_WRITE_BUFFER, r->gl);
        glBufferStorage(GL_COPY_WRITE_BUFFER, (GLsizeiptr)size, NULL, fl);
        r->cpu = (uint8_t*)glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, (GLsizeiptr)size, fl);
        if (!r->cpu) { LOGE("upload buffer of %llu KB failed (0x%X)", (unsigned long long)size >> 10, glGetError()); glDeleteBuffers(1, &r->gl); free(r); return NULL; }
    } else {
        r->cpu = (uint8_t*)calloc(1, (size_t)size); r->own_cpu = 1;
        if (!r->cpu) { free(r); return NULL; }
    }
    s_buf[i] = r;
    return r;
}
/* The GL half of a new texture. */
static int tex_storage(Res* r)
{
    glGenTextures(1, &r->gl); r->next = s_texres; s_texres = r;
    edit_tex(r->target, r->gl);
    while (glGetError()) {}
    const double h0 = ms_now();
    glTexStorage2D(r->target, (GLsizei)r->mips, r->f.ifmt, (GLsizei)r->w, (GLsizei)r->h);
    GLenum e = glGetError(); s_hn[2]++; s_hm[2] += ms_now() - h0;
    if (e) { LOGE("texture %ux%u fmt %d: 0x%X", r->w, r->h, (int)r->fmt, e); glDeleteTextures(1, &r->gl); r->gl = 0; S.utex[47] = 0; s_texres = r->next; return 0; }
    glTexParameteri(r->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(r->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return 1;
}
static HRESULT dev_CreateCommittedResource(ID3D12Device* dv, const D3D12_HEAP_PROPERTIES* hp, int fl, const D3D12_RESOURCE_DESC* d,
    D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE* cv, REFGLIID iid, void** out)
{
    (void)dv; (void)fl; (void)st; (void)cv; (void)iid; if (hp) chk_thread();
    *out = NULL;
    if (d->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) return (*out = res_buffer(d->Width, hp->Type)) ? 0 : E_FAIL;
    Res* r = (Res*)obj_new(sizeof *r, &s_res_vt);
    if (!r) return E_FAIL;
    r->w = (UINT)d->Width; r->h = d->Height; r->layers = d->DepthOrArraySize ? d->DepthOrArraySize : 1; r->fmt = d->Format; r->mips = d->MipLevels ? d->MipLevels : 1;
    if (!fmt_of(d->Format, &r->f)) { LOGE("texture format %d", (int)d->Format); free(r); return E_FAIL; }
    r->target = r->layers == 6 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    *out = r;
    return hp ? tex_storage(r) ? 0 : (free(r), *out = NULL, E_FAIL) : 0;   /* no hp: the storage comes later (d3d12_gl_thread.h) */
}

/* A texture name whose swizzle (and depth/stencil plane) is this view's. */
static GLuint res_view(Res* r, DXGI_FORMAT fmt, UINT map)
{
    const int stencil = fmt == DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    const int bgra = r->fmt == DXGI_FORMAT_B8G8R8A8_UNORM || r->fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS;
    if ((map & 0xFFF) == 0x688 && !stencil && !bgra) return r->gl;
    if (stencil) {   /* GL_NO_STENCIL_VIEW=1: zeros, for the emulator, which cannot sample a stencil plane */
        static int off = -1; static GLuint none;
        if (off < 0) { const char* e = getenv("GL_NO_STENCIL_VIEW"); off = e && *e == '1'; }
        if (off) {
            if (!none) { const uint32_t z = 0; glGenTextures(1, &none); edit_tex(GL_TEXTURE_2D, none); glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8UI, 1, 1);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_BYTE, &z);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); }
            return none;
        }
    }
    const uint32_t key = (map & 0xFFF) | (stencil ? 0x1000u : 0);
    for (int i = 0; i < r->nviews; i++) if (r->views[i].key == key) return r->views[i].tex;
    View* nv = (View*)realloc(r->views, sizeof(View) * (size_t)(r->nviews + 1));
    if (!nv) return r->gl;
    r->views = nv;
    GLuint t; glGenTextures(1, &t);
    glTextureView(t, r->target, r->gl, r->f.ifmt, 0, r->mips, 0, r->target == GL_TEXTURE_CUBE_MAP ? 6 : 1);
    edit_tex(r->target, t);
    static const GLint sw[6] = { GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA, GL_ZERO, GL_ONE };
    GLint s[4];
    for (int i = 0; i < 4; i++) {
        UINT c = (map >> (3 * i)) & 7;
        if (bgra) c = c == 0 ? 2 : c == 2 ? 0 : c;
        s[i] = c < 6 ? sw[c] : GL_ZERO;
        if (stencil) s[i] = c == 1 ? GL_RED : c == 5 || c == 3 ? GL_ONE : GL_ZERO;   /* D3D has stencil in green */
    }
    glTexParameteriv(r->target, GL_TEXTURE_SWIZZLE_RGBA, s);
    if (stencil) glTexParameteri(r->target, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
    glTexParameteri(r->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(r->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    r->views[r->nviews].tex = t; r->views[r->nviews++].key = key;
    return t;
}

/* ---- descriptors --------------------------------------------------------------------- */
static D3D12_CPU_DESCRIPTOR_HANDLE* heap_cpu(ID3D12DescriptorHeap* h, D3D12_CPU_DESCRIPTOR_HANDLE* o) { o->ptr = (SIZE_T)((Heap*)h)->d; return o; }
static D3D12_GPU_DESCRIPTOR_HANDLE* heap_gpu(ID3D12DescriptorHeap* h, D3D12_GPU_DESCRIPTOR_HANDLE* o) { o->ptr = (UINT64)(uintptr_t)((Heap*)h)->d; return o; }
static ULONG heap_release(ID3D12DescriptorHeap* s) { Heap* h = (Heap*)s; if (--h->o.ref > 0) return 1; free(h->d); free(h); return 0; }
static ID3D12DescriptorHeapVtbl s_heap_vt = { heap_release, SETNAME, heap_cpu, heap_gpu };
static HRESULT dev_CreateDescriptorHeap(ID3D12Device* dv, const D3D12_DESCRIPTOR_HEAP_DESC* d, REFGLIID iid, void** out)
{
    (void)dv; (void)iid;
    Heap* h = (Heap*)obj_new(sizeof *h, &s_heap_vt);
    h->n = d->NumDescriptors; h->d = (Desc*)calloc(h->n, sizeof(Desc)); *out = h;
    return 0;
}
static UINT dev_GetInc(ID3D12Device* d, D3D12_DESCRIPTOR_HEAP_TYPE t) { (void)d; (void)t; return sizeof(Desc); }
static void dev_CreateSRV(ID3D12Device* dv, ID3D12Resource* rs, const D3D12_SHADER_RESOURCE_VIEW_DESC* v, D3D12_CPU_DESCRIPTOR_HANDLE h)
{
    (void)dv; Desc* d = (Desc*)h.ptr; Res* r = (Res*)rs;
    if (!r) { d->kind = 0; d->res = NULL; return; }
    if (v->ViewDimension == D3D12_SRV_DIMENSION_BUFFER) {
        Fmt f; if (!fmt_of(v->Format, &f) || !r->gl) { d->kind = 0; return; }
        if (!d->tbo) glGenTextures(1, &d->tbo);
        edit_tex(GL_TEXTURE_BUFFER, d->tbo);
        UINT64 off = v->Buffer.FirstElement * (UINT)f.bpp, n = (UINT64)v->Buffer.NumElements * (UINT)f.bpp;
        glTexBufferRange(GL_TEXTURE_BUFFER, f.ifmt, r->gl, (GLintptr)off, (GLsizeiptr)n);
        d->kind = 2; d->gl = d->tbo; d->target = GL_TEXTURE_BUFFER; d->res = r;
        return;
    }
    d->kind = 1; d->res = r; d->target = r->target; d->gl = res_view(r, v->Format, v->Shader4ComponentMapping);
    d->fmt = v->Format; d->map = v->Shader4ComponentMapping; d->gen = r->gen;
}
/* The texture a descriptor means now. (d->res may be long gone: only looked into when it is known to have traded.) */
static GLuint desc_gl(const Desc* c)
{
    Desc* d = (Desc*)c; if (d->kind != 1 && d->kind != 4) return d->gl;
    for (int i = 0; i < s_ntraded; i++) if (s_traded[i] == d->res) {
        if (d->gen != d->res->gen) { d->gl = d->kind == 1 ? res_view(d->res, d->fmt, d->map) : d->res->gl; d->gen = d->res->gen; }
        break; }
    return d->gl;
}
static void dev_CreateRTV(ID3D12Device* dv, ID3D12Resource* rs, const void* v, D3D12_CPU_DESCRIPTOR_HANDLE h)
{ (void)dv; (void)v; Desc* d = (Desc*)h.ptr; d->kind = 4; d->res = (Res*)rs; d->gl = rs ? ((Res*)rs)->gl : 0; d->gen = rs ? ((Res*)rs)->gen : 0; }
static void dev_CreateDSV(ID3D12Device* dv, ID3D12Resource* rs, const D3D12_DEPTH_STENCIL_VIEW_DESC* v, D3D12_CPU_DESCRIPTOR_HANDLE h)
{ (void)dv; (void)v; Desc* d = (Desc*)h.ptr; d->kind = 5; d->res = (Res*)rs; d->gl = rs ? ((Res*)rs)->gl : 0; }
static GLuint sampler_make(GLuint g, int filter, int au, int av, int aw, float bias, UINT aniso, const float* border, float lo, float hi)
{
    static const GLint wr[6] = { GL_REPEAT, GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER, GL_MIRROR_CLAMP_TO_EDGE };
    if (!g) glGenSamplers(1, &g);
    const int an = filter == D3D12_FILTER_ANISOTROPIC;
    static const GLint mn[4] = { GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR };
    glSamplerParameteri(g, GL_TEXTURE_MIN_FILTER, an ? GL_LINEAR_MIPMAP_LINEAR : mn[(filter & 0x10 ? 2 : 0) | (filter & 1)]);
    glSamplerParameteri(g, GL_TEXTURE_MAG_FILTER, an || (filter & 4) ? GL_LINEAR : GL_NEAREST);
    glSamplerParameteri(g, GL_TEXTURE_WRAP_S, wr[au < 6 ? au : 0]);
    glSamplerParameteri(g, GL_TEXTURE_WRAP_T, wr[av < 6 ? av : 0]);
    glSamplerParameteri(g, GL_TEXTURE_WRAP_R, wr[aw < 6 ? aw : 0]);
    if (an) glSamplerParameterf(g, 0x84FE, (float)(aniso ? aniso : 1));
    if (border) glSamplerParameterfv(g, GL_TEXTURE_BORDER_COLOR, border);
    glSamplerParameterf(g, GL_TEXTURE_LOD_BIAS, bias);
    glSamplerParameterf(g, GL_TEXTURE_MIN_LOD, lo);
    glSamplerParameterf(g, GL_TEXTURE_MAX_LOD, hi > 1000.f ? 1000.f : hi);
    return g;
}
static void dev_CreateSampler(ID3D12Device* dv, const D3D12_SAMPLER_DESC* s, D3D12_CPU_DESCRIPTOR_HANDLE h)
{
    (void)dv; Desc* d = (Desc*)h.ptr; d->kind = 3;
    d->gl = sampler_make(d->gl, (int)s->Filter, (int)s->AddressU, (int)s->AddressV, (int)s->AddressW, s->MipLODBias, s->MaxAnisotropy, s->BorderColor, s->MinLOD, s->MaxLOD);
}

/* ---- blobs, root signatures --------------------------------------------------------------- */
static void* blob_ptr(ID3DBlob* b) { return ((Blob*)b)->p; }
static SIZE_T blob_size(ID3DBlob* b) { return ((Blob*)b)->n; }
static ULONG blob_release(ID3DBlob* s) { Blob* b = (Blob*)s; if (--b->o.ref > 0) return 1; free(b->p); free(b); return 0; }
static const ID3DBlobVtbl s_blob_vt = { blob_release, SETNAME, blob_ptr, blob_size };
static ID3DBlob* blob_take(char* p, SIZE_T n) { Blob* b = (Blob*)obj_new(sizeof *b, &s_blob_vt); b->p = p; b->n = n; return (ID3DBlob*)b; }

static ID3D12RootSignatureVtbl s_rs_vt = { (void*)rel_free, SETNAME };
/* "Serialised" is simply the finished object: it never leaves the process. */
HRESULT D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC* d, int ver, ID3DBlob** out, ID3DBlob** err)
{
    (void)ver; if (err) *err = NULL;
    RootSig* r = (RootSig*)calloc(1, sizeof *r);
    r->o.vt = &s_rs_vt; r->o.ref = 1; r->np = d->NumParameters; r->ns = d->NumStaticSamplers;
    for (UINT i = 0; i < d->NumParameters && i < 32; i++) {
        r->p[i] = d->pParameters[i];
        for (UINT k = 0; k < 2 && k < d->pParameters[i].DescriptorTable.NumDescriptorRanges && r->p[i].ParameterType == D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; k++)
            r->r[i][k] = d->pParameters[i].DescriptorTable.pDescriptorRanges[k];
    }
    for (UINT i = 0; i < d->NumStaticSamplers && i < 8; i++) r->s[i] = d->pStaticSamplers[i];
    *out = blob_take((char*)r, sizeof *r);
    return 0;
}
static HRESULT dev_CreateRootSignature(ID3D12Device* dv, UINT m, const void* p, SIZE_T n, REFGLIID iid, void** out)
{
    (void)dv; (void)m; (void)iid;
    RootSig* r = (RootSig*)malloc(n); memcpy(r, p, n);
    for (UINT i = 0; i < r->ns; i++)
        r->sgl[i] = sampler_make(0, (int)r->s[i].Filter, (int)r->s[i].AddressU, (int)r->s[i].AddressV, (int)r->s[i].AddressW, r->s[i].MipLODBias, r->s[i].MaxAnisotropy, NULL, r->s[i].MinLOD, r->s[i].MaxLOD);
    *out = r;
    return 0;
}

/* ---- shader translation cache ----------------------------------------------------------------- */
static uint64_t fnv(const void* p, size_t n, uint64_t h) { const uint8_t* b = (const uint8_t*)p; while (n--) { h ^= *b++; h *= 1099511628211ull; } return h; }
#define XLAT_VERSION 1u
typedef struct { uint64_t key; uint32_t len; uint32_t off; const char* base; } Ent;
static Ent* s_ent; static uint32_t s_ent_cap, s_ent_n; static char s_cache_path[512];
static pthread_mutex_t s_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static void ent_put(uint64_t key, const char* base, uint32_t off, uint32_t len)
{
    if ((s_ent_n + 1) * 2 > s_ent_cap) {
        Ent* old = s_ent; uint32_t oc = s_ent_cap;
        s_ent_cap = oc ? oc * 2 : 4096; s_ent = (Ent*)calloc(s_ent_cap, sizeof(Ent)); s_ent_n = 0;
        for (uint32_t i = 0; i < oc; i++) if (old[i].key) ent_put(old[i].key, old[i].base, old[i].off, old[i].len);
        free(old);
    }
    uint32_t i = (uint32_t)key & (s_ent_cap - 1);
    while (s_ent[i].key && s_ent[i].key != key) i = (i + 1) & (s_ent_cap - 1);
    if (!s_ent[i].key) s_ent_n++;
    s_ent[i] = (Ent){ key, len, off, base };
}
static const Ent* ent_get(uint64_t key)
{
    if (!s_ent) return NULL;
    uint32_t i = (uint32_t)key & (s_ent_cap - 1);
    while (s_ent[i].key) { if (s_ent[i].key == key) return &s_ent[i]; i = (i + 1) & (s_ent_cap - 1); }
    return NULL;
}
/* File: records of { u64 key, u32 len, text }. A cut-off last record is ignored. */
static void cache_load(const char* path)
{
    FILE* f = path && *path ? fopen(path, "rb") : NULL;
    if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1); size_t got = b ? fread(b, 1, (size_t)n, f) : 0; fclose(f);
    uint32_t cnt = 0;
    for (size_t p = 0; p + 12 <= got;) {
        uint64_t k; uint32_t l; memcpy(&k, b + p, 8); memcpy(&l, b + p + 8, 4);
        if (p + 12 + l > got) break;
        ent_put(k, b, (uint32_t)(p + 12), l); p += 12 + l; cnt++;
    }
    fprintf(stderr, "[gl] %u translated shaders from %s\n", cnt, path);
}
static void cache_init(void)   /* under s_cache_lock */
{
    static int init; if (init) return; init = 1;
    const char* c = getenv("RSX_GLSL_CACHE"); snprintf(s_cache_path, sizeof s_cache_path, "%s", c ? c : "glsl_cache.bin");
    cache_load(getenv("RSX_GLSL_PACK")); cache_load(s_cache_path);
}
HRESULT D3DCompile(const void* src, SIZE_T len, const char* name, const void* defs, void* inc, const char* entry, const char* target,
                   UINT f1, UINT f2, ID3DBlob** out, ID3DBlob** err)
{
    (void)defs; (void)inc; (void)entry; (void)f1; (void)f2;
    if (err) *err = NULL;
    *out = NULL;
    const int ps = target[0] == 'p';
    uint64_t key = fnv(src, len, 14695981039346656037ull + XLAT_VERSION * 2654435761ull + (uint64_t)ps); if (!key) key = 1;
    pthread_mutex_lock(&s_cache_lock);
    cache_init();
    const Ent* e = ent_get(key);
    char* txt = NULL; uint32_t tl = 0;
    if (e) { tl = e->len; txt = (char*)malloc((size_t)tl + 1); memcpy(txt, e->base + e->off, tl); txt[tl] = 0; }
    pthread_mutex_unlock(&s_cache_lock);
    if (!txt) {
        char* em = NULL;
        txt = hlsl_to_glsl((const char*)src, len, ps, &em);
        if (!txt) {
            LOGE("%s: %s", name, em ? em : "?");
            { const char* dd = getenv("GL_FAIL_DIR"); if (dd) { char fn[600]; snprintf(fn, sizeof fn, "%s/%s_%016llx.hlsl", dd, name, (unsigned long long)key);
                FILE* f = fopen(fn, "wb"); if (f) { fwrite(src, 1, len, f); fclose(f); } } }
            if (err) *err = blob_take(em, em ? strlen(em) + 1 : 0); else free(em);
            return E_FAIL;
        }
        tl = (uint32_t)strlen(txt);
        pthread_mutex_lock(&s_cache_lock);
        FILE* f = fopen(s_cache_path, "ab");
        if (f) { fwrite(&key, 1, 8, f); fwrite(&tl, 1, 4, f); fwrite(txt, 1, tl, f); fclose(f); }
        { char* keep = (char*)malloc(tl); memcpy(keep, txt, tl); ent_put(key, keep, 0, tl); }
        pthread_mutex_unlock(&s_cache_lock);
    }
    *out = blob_take(txt, (SIZE_T)tl + 1);
    return 0;
}

/* ---- programs and pipelines ----------------------------------------------------------------------- */
typedef struct { uint64_t h; GLuint gl; } Sh;
static Sh* s_sh; static int s_nsh; static Prog** s_pr; static int s_npr;
static void meta_parse(Meta* m, const char* t, int vs)
{
    while (!strncmp(t, "//@", 3)) {
        if (t[3] == 'T' && m->nt < 40) { TexRef* r = &m->t[m->nt]; if (sscanf(t + 4, "%d %d %d %c", &r->unit, &r->t, &r->s, &r->kind) == 4) { r->vs = vs; m->nt++; } }
        else if (t[3] == 'B' && m->nc < 8) { CbRef* r = &m->c[m->nc]; if (sscanf(t + 4, "%d %d", &r->bind, &r->b) == 2) { r->vs = vs; m->nc++; } }
        else if (t[3] == 'A' && m->na < 16) { if (sscanf(t + 4, "%d %15s %d", &m->a[m->na].loc, m->a[m->na].sem, &m->a[m->na].ix) == 3) m->na++; }
        else if (t[3] == 'C') m->clip = atoi(t + 4);
        t = strchr(t, '\n'); if (!t) break; t++;
    }
}
/* ALPHA_FREE=0: every draw with its alpha test. DEPTH_FIRST=0: no depth pass, =1: always; otherwise timed (df_frame). See later_flush. */
static int alpha_free_on(void) { static int on = -1; if (on < 0) { const char* e = getenv("ALPHA_FREE"); on = !(e && *e == '0'); } return on; }
static int s_sp_now = 1, s_sp_seen;  /* this frame uses the copies of spec_of; how many draws had one */
static int sp_auto(void) { static int a = -1; if (a < 0) a = !getenv("SPEC") && !getenv("SPEC_CHECK"); return a; }
static int s_df_now, s_df_seen;     /* this frame draws depth first; how many draws could have */
static int df_auto(void) { static int a = -1; if (a < 0) a = !getenv("DEPTH_FIRST") && !getenv("DEPTH_CHECK"); return a; }
static int depth_first_on(void) { static int on = -1; if (on < 0) { const char* e = getenv("DEPTH_FIRST"); on = !(e && *e == '0') && alpha_free_on(); } return on; }
#include "alpha_rules.h"
static char* text_swap(char* t, const char* from, const char* upto, const char* with)   /* the part from `from` up to before `upto` */
{
    char* a = strstr(t, from); char* b = a ? strstr(a, upto) : NULL; if (!b) return t;
    const size_t n = (size_t)(a - t), w = strlen(with), r = strlen(b) + 1; char* o = (char*)malloc(n + w + r);
    memcpy(o, t, n); memcpy(o + n, with, w); memcpy(o + n + w, b, r); free(t); return o;
}
/* The same picture for less (SHADER_CHEAP=0: the texts as they are). Done here, after the hash, so
 * lists and caches of texts stay valid; prog_pack.bin has to be made anew when this changes.
 * - Shadows compare four neighbouring depths: one gather brings what were four reads.
 * - Switch: the RSX's "zero times anything is zero" is a mode of the chip's multiplier (FMZ), which
 *   nx_shader_cache.c asks for in vertex shaders, instead of two comparisons for each product. */
static char* shader_cheap(const char* src, GLenum type)
{
    char* t = strdup(src);
    static int on = -1; if (on < 0) { const char* e = getenv("SHADER_CHEAP"); on = !(e && *e == '0'); }
    if (!on) return t;
#ifdef __SWITCH__
    if (type == GL_VERTEX_SHADER) t = text_swap(t, "return ((a == 0.0) || (b == 0.0)) ? 0.0 : (a * b);", "\n}", "return a * b;");
#endif
    if (type == GL_VERTEX_SHADER && depth_first_on()) {   /* the depth pass and the colour pass must agree to the bit */
        char* v = strstr(t, "#version"); char* e = v ? strchr(v, 10) : NULL;
        if (e) { static const char w[] = "\ninvariant gl_Position;\n"; const size_t at = (size_t)(e - t), n = strlen(e + 1) + 1; char* o = (char*)malloc(at + sizeof w - 1 + n);
                 memcpy(o, t, at); memcpy(o + at, w, sizeof w - 1); memcpy(o + at + sizeof w - 1, e + 1, n); free(t); t = o; } }
    if (type == GL_FRAGMENT_SHADER && strstr(t, "float _rsx_sdepth(vec4 v)\n{\n    return v.x;"))
        for (unsigned u = 0; u < 16; u++) {
            char k[64]; snprintf(k, sizeof k, "vec4 _rsx_shadow%u(vec3 coordinate)", u);
            char* f = strstr(t, k); if (!f) continue;
            char* e = strstr(f, "\n}\n"); char* m = strstr(f, "vec4 param = textureLod("); char* r = strstr(f, "return vec4(mix(mix("); int tx, n = 0;
            if (!e || !m || !r || m > e || r > e || sscanf(m, "vec4 param = textureLod(tex%d", &tx) != 1) continue;
            for (char* q = m; (q = strstr(q, "textureLod(")) && q < r; q++) n++;
            if (n != 4) continue;
            char w[512]; snprintf(w, sizeof w, "vec4 g4 = textureGather(tex%d, (base + vec2(1.0)) / size);\n    float c0 = _rsx_shadow_cmp%u(reference, g4.w), c1 = _rsx_shadow_cmp%u(reference, g4.z);\n"
                "    float c2 = _rsx_shadow_cmp%u(reference, g4.x), c3 = _rsx_shadow_cmp%u(reference, g4.y);\n    ", tx, u, u, u, u);
            const size_t at = (size_t)(m - t), wl = strlen(w), rl = strlen(r) + 1; char* o = (char*)malloc(at + wl + rl);
            memcpy(o, t, at); memcpy(o + at, w, wl); memcpy(o + at + wl, r, rl); free(t); t = o;
        }
    return t;
}
static GLuint shader_get(const char* txt, uint64_t h, GLenum type)
{
    for (int i = 0; i < s_nsh; i++) if (s_sh[i].h == h) return s_sh[i].gl;
    GLuint g = glCreateShader(type);
    char* t = shader_cheap(txt, type);
    glShaderSource(g, 1, (const char* const*)&t, NULL); glCompileShader(g); free(t);
    GLint ok = 0; glGetShaderiv(g, GL_COMPILE_STATUS, &ok);
    if (!ok) { char l[2048]; GLsizei n = 0; glGetShaderInfoLog(g, sizeof l - 1, &n, l); l[n] = 0; LOGE("shader %016llx: %s", (unsigned long long)h, l); }
    s_sh = (Sh*)realloc(s_sh, sizeof(Sh) * (size_t)(s_nsh + 1)); s_sh[s_nsh++] = (Sh){ h, g };
    return g;
}
#define HASH_VS 1469598103934665603ull
#define HASH_PS 77ull
#ifdef __SWITCH__
static int s_prog_loaded;
#endif
static void pair_note(uint64_t hv, uint64_t hp, double ms);
static int s_variant;   /* programs made from another one: not for the lists */
static double ms_now(void);
static Prog* prog_make(const char* vt, const char* pt, const uint64_t hv, const uint64_t hp)
{
    for (int i = 0; i < s_npr; i++) if (s_pr[i]->hv == hv && s_pr[i]->hp == hp) return s_pr[i];
#ifdef __SWITCH__
    { extern uint64_t nx_pair[2]; nx_pair[0] = hv; nx_pair[1] = hp; }
#endif
    const double t0 = ms_now();
    Prog* p = (Prog*)calloc(1, sizeof *p); p->hv = hv; p->hp = hp;
    p->gl = glCreateProgram();
    GLint ok = 0;
#ifdef __SWITCH__   /* a finished program from an earlier run or from the build (nx_shader_cache.c) */
    extern const void* nx_prog_find(uint64_t, uint64_t, int*); extern int nx_prog_keeps(void); extern void nx_prog_save(uint64_t, uint64_t, const void*, int);
    int bn = 0; const void* bin = nx_prog_find(hv, hp, &bn);
    if (bin) { glProgramBinary(p->gl, 0x875F, bin, bn); glGetProgramiv(p->gl, GL_LINK_STATUS, &ok); s_prog_loaded += ok != 0;
               if (!ok) { while (glGetError()) {} glDeleteProgram(p->gl); p->gl = glCreateProgram(); } }
#endif
    if (!ok) {
        glAttachShader(p->gl, shader_get(vt, hv, GL_VERTEX_SHADER));
        glAttachShader(p->gl, shader_get(pt, hp, GL_FRAGMENT_SHADER));
        glLinkProgram(p->gl); glGetProgramiv(p->gl, GL_LINK_STATUS, &ok);
#ifdef __SWITCH__
        GLint n = 0; if (ok && !bin && nx_prog_keeps()) glGetProgramiv(p->gl, 0x8741, &n);   /* GL_PROGRAM_BINARY_LENGTH */
        if (n > 0) { void* b = malloc((size_t)n); GLenum fmt = 0; GLsizei got = 0;
                     if (b) { glGetProgramBinary(p->gl, n, &got, &fmt, b); if (got > 0 && fmt == 0x875F) nx_prog_save(hv, hp, b, got); free(b); } }
#endif
    }
    if (!ok) { char l[2048]; GLsizei n = 0; glGetProgramInfoLog(p->gl, sizeof l - 1, &n, l); l[n] = 0;
        LOGE("link %016llx/%016llx: %s", (unsigned long long)hv, (unsigned long long)hp, l); glDeleteProgram(p->gl); p->gl = 0; }
    meta_parse(&p->m, vt, 1);
    meta_parse(&p->m, pt, 0); { const char* a = strstr(pt, "uvec2(textureSize(tex"); p->sizeu = a ? atoi(a + 21) : -1; }
    p->rule = -1;
    s_pr = (Prog**)realloc(s_pr, sizeof(*s_pr) * (size_t)(s_npr + 1)); s_pr[s_npr++] = p;
    s_hn[1]++; s_hm[1] += ms_now() - t0;
    if (p->gl && !s_variant) pair_note(hv, hp, ms_now() - t0);
    return p;
}
/* A material of the RSX is one long program for everything it might do: glow, tint, fog, reflection; what a surface
 * does not use is multiplied by a constant 0, what it leaves alone by 1. A copy of the program with those constants
 * written into it (spec_text) lets the compiler drop that work and the textures read for it. Which copies are made is a
 * list, spec.bin (RSX_SPEC_LIST), made by scripts/spec_pick.py: {pixel program, components that are 0,
 * components that are 1, targets that hold 0..1 only, size of the shadow map (width | height << 16)}. A draw takes a copy
 * only if its own state, looked at each time, is what was written into it; else the program as it was. The copies also
 * do without what cannot show (spec_text). SPEC=0: off, SPEC_CHECK=<n>: every n-th draw both ways, compared to the bit. */
typedef struct { uint64_t hp, z[4], o[4]; uint32_t unorm, wh; } SpecRow;
static SpecRow* s_spec; static int s_nspec = -1;
static int spec_load(void)
{
    if (s_nspec >= 0) return s_nspec;
    s_nspec = 0;
    const char* e = getenv("SPEC"); if (e && *e == '0') return 0;
    e = getenv("RSX_SPEC_LIST"); FILE* f = fopen(e && *e ? e : "spec.bin", "rb"); if (!f) return 0;
    SpecRow w; while (fread(&w, sizeof w, 1, f) == 1) { s_spec = (SpecRow*)realloc(s_spec, sizeof w * (size_t)(s_nspec + 1)); s_spec[s_nspec++] = w; }
    fclose(f); return s_nspec;
}
static char* spec_text(const char* t, const SpecRow* w)
{
    const char* dot = "xyzw"; size_t n = 0, cap = strlen(t) * 4 + 1024; char* o = (char*)malloc(cap);
    for (;;) {
        const char* a = strstr(t, ".fp_k["); int i = -1;
        if (!a) { strcpy(o + n, t); return o; }
        const char* b = a; while (b > t && (isalnum((unsigned char)b[-1]) || b[-1] == '_')) b--;
        const char* e = strchr(a, ']'); if (e) i = atoi(a + 6);
        if (!e || i < 0 || i > 63) { memcpy(o + n, t, (size_t)(a + 6 - t)); n += (size_t)(a + 6 - t); t = a + 6; continue; }
        memcpy(o + n, t, (size_t)(b - t)); n += (size_t)(b - t);
        n += (size_t)snprintf(o + n, cap - n, "vec4(");
        for (int c = 0; c < 4; c++) { const int k = i * 4 + c; const char* sep = c < 3 ? ", " : ")";
            if (w->z[k >> 6] >> (k & 63) & 1) n += (size_t)snprintf(o + n, cap - n, "0.0%s", sep);
            else if (w->o[k >> 6] >> (k & 63) & 1) n += (size_t)snprintf(o + n, cap - n, "1.0%s", sep);
            else n += (size_t)snprintf(o + n, cap - n, "%.*s.%c%s", (int)(e + 1 - b), b, dot[c], sep); }
        t = e + 1;
        if (cap - n < strlen(t) * 4 + 512) { cap = n + strlen(t) * 4 + 4096; o = (char*)realloc(o, cap); }
    }
}
/* a / sqrt(dot(a, a)), 0 where a is 0: with the length kept off 0 the second part comes by itself. Only where the length
 * is that of the same vector (`from` looks for its dot). */
static char* spec_norm(char* t)
{
    for (char* q = t; (q = strstr(q, " / vec4(sqrt(abs("));) {
        const size_t at = (size_t)(q - t); char R[24], D[24], A[24], B[24], T[24], k[160]; char* l = q; while (l > t && l[-1] != '\n') l--;
        int n = 0; if (sscanf(l, " vec4 %23s = %23s / vec4(sqrt(abs(%23[a-z0-9_.])));\n bvec4 %23s = greaterThan(abs(%23[a-z0-9_])%n", A, R, D, B, T, &n) != 5 || !n || strcmp(R, T)) { q++; continue; }
        char* e = l + n; if (strncmp(e, ", vec4(0.0));\n", 14)) { q++; continue; } e += 14;
        /* where the length came from: "<D> = <V>.<c>;" right after "vec4 <V> = vec4(dot(R.xyz, R.xyz));" */
        snprintf(k, sizeof k, "\n    %s = ", D); char *a = NULL, *f = t; while ((f = strstr(f, k)) && f < l) { a = f; f++; }
        char V[24]; if (!a || sscanf(a + strlen(k), "%23[a-z0-9_]", V) != 1) { q++; continue; }
        snprintf(k, sizeof k, "\n    vec4 %s = vec4(dot(%s.xyz, %s.xyz));", V, R, R); if (strlen(k) > 150 || a - t < (ptrdiff_t)strlen(k) || strncmp(a - strlen(k), k, strlen(k))) { q++; continue; }
        /* R.xyz is written between the two only by the length itself */
        int bad = 0; for (const char* c = "xyzw"; *c; c++) { snprintf(k, sizeof k, "\n    %s.%c = ", R, *c); const char* w = strstr(a + 1, k); if (w && w < l) bad = 1; }
        if (bad) { q++; continue; }
        /* "vec4 v = vec4(B.x ? A.x : vec4(0.0).x, ...);" -> the quotient */
        char* le = strstr(e, ";\n"); char* c = strstr(e, " = vec4("); if (!le || !c || c > le || strncmp(c + 8, B, strlen(B))) { q++; continue; }
        const size_t lead = (size_t)(l - t), mid = (size_t)(c - e); char* o = (char*)malloc(strlen(t) + 256);
        memcpy(o, t, lead); size_t m = lead + (size_t)sprintf(o + lead, "    vec4 %s = %s * inversesqrt(max(%s, 1e-37));\n", A, R, D);
        memcpy(o + m, e, mid); m += mid; m += (size_t)sprintf(o + m, " = %s", A); strcpy(o + m, le); free(t); t = o; q = t + at + 1;
    }
    return t;
}
/* Targets that hold 0..1 clamp anyway, and what is not a number becomes 0 by the same clamp: no comparison needed. */
static char* spec_unorm(char* t)
{
    for (char* q = t; (q = strstr(q, "_out.t"));) {
        const size_t at = (size_t)(q - t); int k, n = 0; char B[24], O[24];
        if (sscanf(q, "_out.t%d = vec4(%23[a-z0-9_].x ? %23[a-z0-9_].x : vec4(0.0).x%n", &k, B, O, &n) != 3 || !n) { q++; continue; }
        char* le = strstr(q, ";\n"); if (!le) break;
        char* o = (char*)malloc(strlen(t) + 64); memcpy(o, t, at); const size_t m = at + (size_t)sprintf(o + at, "_out.t%d = clamp(%s, vec4(0.0), vec4(1.0))", k, O);
        strcpy(o + m, le); free(t); t = o; q = t + at + 1;
    }
    return t;
}
/* (i - 128) / 127 of a whole number is one fused multiply-add, equal to the bit because 128 k has no rounding of its own
 * (k: 1/127 as the compiler writes it). Packing two halves in one step instead of two is NOT the same everywhere: one
 * character shader of Battle Mode came out different (SPEC_CHECK). */
static char* spec_same(char* t)
{
    return text_swap(t, "(floor((v * 255.0) + vec4(0.5)) - vec4(128.0)) / vec4(127.0)", ";", "(floor((v * 255.0) + vec4(0.5)) * uintBitsToFloat(0x3c010204u)) + vec4(uintBitsToFloat(0xbf810204u))");
}
static int spec_unit(const char* t) { const char* a = strstr(t, "uvec2(textureSize(tex"); return a ? atoi(a + 21) : -1; }
static char* spec_size(char* t, uint32_t wh)
{
    char w[64]; snprintf(w, sizeof w, "uvec2(%uu, %uu)", wh & 65535, wh >> 16);
    const int u = spec_unit(t); char k[48]; snprintf(k, sizeof k, "uvec2(textureSize(tex%d, 0))", u);
    for (char* a; (a = strstr(t, k));) t = text_swap(t, k, ";", w);
    return t;
}
#ifndef __SWITCH__
/* SPEC_TEST=1 (PC, with RSX_PROG_LIST and RSX_GLSL_PACK): every copy against its program on made-up textures, constants
 * and inputs, so that materials of places nobody has walked to are compared as well. */
static float spec_rnd(void) { static uint32_t x = 2463534242u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return (float)(x >> 8) / 16777216.0f; }
static GLuint spec_link(const char* vs, const char* fs)
{
    const GLuint g = glCreateProgram(); const char* t[2] = { vs, fs };
    for (int i = 0; i < 2; i++) { const GLuint h = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); glShaderSource(h, 1, (const char* const*)&t[i], NULL); glCompileShader(h); glAttachShader(g, h); glDeleteShader(h); }
    glLinkProgram(g); GLint ok = 0; glGetProgramiv(g, GL_LINK_STATUS, &ok); if (!ok) { char l[512]; GLsizei n = 0; glGetProgramInfoLog(g, 511, &n, l); l[n] = 0; fprintf(stderr, "[spectest] link: %s\n", l); glDeleteProgram(g); return 0; }
    return g;
}
/* SPEC_TEST=2: both with logarithms that are always numbers. log2 of a negative number makes the original's whole pixel
 * invalid (black) even where the highlight it belongs to is multiplied by a constant 0; the copy has no such term left. */
static char* spec_safelog(char* t)
{
    const char* e = getenv("SPEC_TEST"); char* v = strstr(t, "#version"); v = v ? strchr(v, 10) : NULL; if (!e || *e != '2' || !v) return t;
    size_t n = 0; for (const char* q = t; (q = strstr(q, "log2(")); q++) n++;
    static const char d[] = "\nfloat nx_lg(float x) { return log2(max(x, 1e-20)); }\n"; char* o = (char*)malloc(strlen(t) + sizeof d + n * 8); size_t m = (size_t)(v - t); memcpy(o, t, m); strcpy(o + m, d); m += sizeof d - 1;
    const char* q = v + 1; for (const char* f; (f = strstr(q, "log2(")); q = f + 5) { memcpy(o + m, q, (size_t)(f - q)); m += (size_t)(f - q); memcpy(o + m, "nx_lg(", 6); m += 6; }
    strcpy(o + m, q); free(t); return o;
}
static void spec_try(uint64_t hp, const char* base, const char* copy, const SpecRow* w)
{
    enum { N = 256 }; static GLuint fbo, vao, ubo, rt[4], t2, tc, big; static uint32_t bwh; static void* map; static uint8_t pic[2][N * N * 4 * 4]; static unsigned good, off;
    if (!fbo) {
        const uint32_t save = 0; (void)save; uint8_t* px = (uint8_t*)malloc(N * N * 4); for (int i = 0; i < N * N * 4; i++) px[i] = (uint8_t)(spec_rnd() * 256.0f);
        glGenVertexArrays(1, &vao); glGenBuffers(1, &ubo); glBindBuffer(GL_UNIFORM_BUFFER, ubo); glBufferStorage(GL_UNIFORM_BUFFER, 176 * 16, NULL, 0xC2); map = glMapBufferRange(GL_UNIFORM_BUFFER, 0, 176 * 16, 0xC2);   /* write, persistent, coherent */ glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        GLenum at[4]; for (int i = 0; i < 4; i++) { glGenTextures(1, &rt[i]); glBindTexture(GL_TEXTURE_2D, rt[i]); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, N, N); glFramebufferTexture2D(GL_FRAMEBUFFER, at[i] = GL_COLOR_ATTACHMENT0 + (GLenum)i, GL_TEXTURE_2D, rt[i], 0); }
        glDrawBuffers(4, at);
        glGenTextures(1, &t2); glBindTexture(GL_TEXTURE_2D, t2); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glGenTextures(1, &tc); glBindTexture(GL_TEXTURE_CUBE_MAP, tc); glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_RGBA8, 64, 64); for (int f = 0; f < 6; f++) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)f, 0, 0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px + f * 1024);
        free(px);
    }
    const uint32_t wh = w->wh ? w->wh : 64 | 64 << 16;
    if (bwh != wh) { glDeleteTextures(1, &big); glGenTextures(1, &big); bwh = wh; const int W = (int)(wh & 65535), H = (int)(wh >> 16); uint8_t* px = (uint8_t*)malloc((size_t)W * H * 4); for (size_t i = 0; i < (size_t)W * H * 4; i++) px[i] = (uint8_t)(spec_rnd() * 256.0f);
        glBindTexture(GL_TEXTURE_2D, big); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); free(px); }
    char vs[4096]; int n = sprintf(vs, "#version 430\nlayout(binding = 13, std140) uniform KB { vec4 k[48]; };\n"); for (int i = 0; i < 16; i++) n += sprintf(vs + n, "layout(location = %d) out vec4 v%d;\n", i, i);
    n += sprintf(vs + n, "void main() { vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0); gl_Position = vec4(p, 0.5, 1.0);\n"); for (int i = 0; i < 16; i++) n += sprintf(vs + n, "v%d = k[%d] + p.x * k[%d] + p.y * k[%d];\n", i, i * 3, i * 3 + 1, i * 3 + 2);
    strcpy(vs + n, "}\n");
    const GLuint g[2] = { spec_link(vs, base), spec_link(vs, copy) }; Meta m; memset(&m, 0, sizeof m); meta_parse(&m, base, 0);
    if (g[0] && g[1]) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo); glBindVertexArray(vao); glViewport(0, 0, N, N); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_RASTERIZER_DISCARD); glScissor(0, 0, N, N); glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        const char* sz = strstr(base, "vec4 _rsx_shadow"); int most = 0; unsigned px = 0, alive = 0; char where[900] = "";
        for (int i = 0; i < m.nt; i++) { const int cube = m.t[i].kind == 'C'; char k[64]; snprintf(k, sizeof k, "uvec2(textureSize(tex%d, 0))", m.t[i].unit); int sh = 0;
            if (sz) { sh = strstr(base, k) != NULL; for (int j = 0; j < m.nt; j++) if (!sh && m.t[j].t == m.t[i].t && j != i) { snprintf(k, sizeof k, "uvec2(textureSize(tex%d, 0))", m.t[j].unit); sh = strstr(base, k) != NULL; } }
            glActiveTexture(GL_TEXTURE0 + (GLenum)m.t[i].unit); glBindTexture(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, cube ? tc : sh ? big : t2);
            glTexParameteri(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glBindSampler((GLuint)m.t[i].unit, 0); }
        for (int go = 0; go < 6; go++) {
            float c[128 + 48][4], (*k)[4] = c + 128; for (int i = 0; i < 69 * 4; i++) c[0][i] = spec_rnd() * 2.0f - (go & 1 ? 1.0f : 0.0f);
            if (!getenv("SPEC_CHECK_LIE")) for (int i = 0; i < 256; i++) { if (w->z[i >> 6] >> (i & 63) & 1) c[5][i] = 0.0f; if (w->o[i >> 6] >> (i & 63) & 1) c[5][i] = 1.0f; }
            for (int i = 0; i < 48; i++) for (int j = 0; j < 4; j++) k[i][j] = i % 3 ? (spec_rnd() - 0.5f) * 0.4f : j == 3 ? 1.0f : spec_rnd() * 2.0f - (go & 2 ? 1.0f : 0.0f);
            glBindBuffer(GL_UNIFORM_BUFFER, ubo); memcpy(map, c, sizeof c); glBindBufferRange(GL_UNIFORM_BUFFER, 13, ubo, 128 * 16, 48 * 16); for (int i = 0; i < m.nc; i++) glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)m.c[i].bind, ubo, 0, 69 * 16);
            for (int v = 0; v < 2; v++) { glUseProgram(g[v]); { static const float zero[4]; for (int t = 0; t < 4; t++) glClearBufferfv(GL_COLOR, t, zero); } glDrawArrays(GL_TRIANGLES, 0, 3);
                for (int t = 0; t < 4; t++) { char o[16]; snprintf(o, sizeof o, "_out.t%d =", t); if (t && !strstr(base, o)) { memset(pic[v] + t * N * N * 4, 0, N * N * 4); continue; } glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)t); glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, pic[v] + t * N * N * 4); } }
            unsigned here = 0; int hm = 0; for (size_t i = 0; i < sizeof pic[0]; i++) { alive += pic[0][i] > 0 && pic[0][i] < 255; const int e = abs(pic[0][i] - pic[1][i]); if (e) here++; if (e > hm) hm = e; }
            if (hm > 1) {   /* made-up numbers also make infinities; where the original's own result is no number, there is nothing to agree with */
                static GLuint ffb, frt[4]; static float* fp; if (!ffb) { glActiveTexture(GL_TEXTURE0 + 31); fp = (float*)malloc(N * N * 16); glGenFramebuffers(1, &ffb); glBindFramebuffer(GL_FRAMEBUFFER, ffb); GLenum at[4]; for (int t = 0; t < 4; t++) { glGenTextures(1, &frt[t]); glBindTexture(GL_TEXTURE_2D, frt[t]); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, N, N); glFramebufferTexture2D(GL_FRAMEBUFFER, at[t] = GL_COLOR_ATTACHMENT0 + (GLenum)t, GL_TEXTURE_2D, frt[t], 0); } glDrawBuffers(4, at);
                    glBindTexture(GL_TEXTURE_2D, 0); }
                glBindFramebuffer(GL_FRAMEBUFFER, ffb); glUseProgram(g[0]); { static const float zero[4]; for (int t = 0; t < 4; t++) glClearBufferfv(GL_COLOR, t, zero); } glDrawArrays(GL_TRIANGLES, 0, 3);
                unsigned real = 0, rm = 0; float ex[3] = { 0, 0, 0 };
                for (int t = 0; t < 4; t++) { glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)t); glReadPixels(0, 0, N, N, GL_RGBA, GL_FLOAT, fp);
                    for (int i = 0; i < N * N * 4; i++) { const size_t a = (size_t)t * N * N * 4 + (size_t)i; const int e = abs(pic[0][a] - pic[1][a]); if (e <= 1 || !(fp[i] - fp[i] == 0.0f)) continue; real++; if ((unsigned)e > rm) { rm = (unsigned)e; ex[0] = fp[i]; ex[1] = pic[0][a]; ex[2] = pic[1][a]; } } }
                glBindFramebuffer(GL_FRAMEBUFFER, fbo); snprintf(where + strlen(where), sizeof where - strlen(where), " [%u where the original is a number, by %u: %g -> %g/%g]", real, rm, ex[0], ex[1], ex[2]); }
            px += here; if (hm > most) most = hm; if (hm > 1) snprintf(where + strlen(where), sizeof where - strlen(where), " set %d: %u by %d;", go, here, hm);
        }
        glScissor(0, 0, 0, 0);
        static unsigned blank; if (!alive) blank++; else if (most > 1) off++; else good++;
        fprintf(stderr, "[spectest] %016llx %s: %u of %u values differ, by %d at most;%s so far %u fine, %u not, %u blank\n", (unsigned long long)hp, w->z[0] | w->z[1] | w->o[0] | w->o[1] ? "constants" : "general  ", px, alive, most, where, good, off, blank);
        while (glGetError()) {}
        for (int i = 0; i < m.nt; i++) { glActiveTexture(GL_TEXTURE0 + (GLenum)m.t[i].unit); glBindTexture(GL_TEXTURE_2D, 0); glBindTexture(GL_TEXTURE_CUBE_MAP, 0); } glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0); glEnable(GL_DEPTH_TEST);
    }
    glDeleteProgram(g[0]); glDeleteProgram(g[1]);
}
#endif
static void spec_make(Prog* p, const char* vt, const char* pt)
{
    Prog* base = p->full ? p->full : p;
    for (int i = 0; i < spec_load(); i++) if (s_spec[i].hp == p->hp && p->nspec < 16) {
        char* t = p->full ? text_swap(strdup(pt), "discard;", "\n", ";") : strdup(pt);
        char* u = spec_text(t, &s_spec[i]); const int unit = s_spec[i].wh ? spec_unit(u) : -1;
        u = spec_same(spec_norm(u)); if (s_spec[i].unorm) u = spec_unorm(u); if (s_spec[i].wh && unit >= 0) u = spec_size(u, s_spec[i].wh);
        const uint64_t h = base->hp ^ fnv(s_spec[i].z, sizeof(SpecRow) - 8, 0x5bec5bec5bec5beeull);
        { static int say = -1; if (say < 0) say = getenv("SPEC_DUMP") != NULL; if (say) { char f[64]; snprintf(f, sizeof f, "spec_%016llx_%016llx.glsl", (unsigned long long)p->hp, (unsigned long long)h); FILE* o = fopen(f, "wb"); if (o) { fputs(u, o); fclose(o); } } }
#ifndef __SWITCH__
        { static int on = -1; if (on < 0) on = getenv("SPEC_TEST") != NULL; if (on) { char* b = spec_safelog(shader_cheap(t, GL_FRAGMENT_SHADER)); char* k = spec_safelog(shader_cheap(u, GL_FRAGMENT_SHADER)); spec_try(p->hp, b, k, &s_spec[i]); free(b); free(k); } }
#endif
        free(t); s_variant++; Prog* q = prog_make(vt, u, p->hv, h); s_variant--; free(u);
        if (!q->gl) continue;
        p->spec = (Spec*)realloc(p->spec, sizeof(Spec) * (size_t)(p->nspec + 1));
        Spec* x = &p->spec[p->nspec++]; x->pr = q; memcpy(x->z, s_spec[i].z, 32); memcpy(x->o, s_spec[i].o, 32);
        x->unorm = s_spec[i].unorm; x->wh = s_spec[i].wh; x->unit = unit;
    }
}
static Prog* prog_get(const D3D12_SHADER_BYTECODE* vs, const D3D12_SHADER_BYTECODE* ps)
{
    const char *vt = (const char*)vs->pShaderBytecode, *pt = (const char*)ps->pShaderBytecode;
    const uint64_t hv = fnv(vt, vs->BytecodeLength, HASH_VS), hp = fnv(pt, ps->BytecodeLength, HASH_PS);
    for (int i = 0; i < s_npr; i++) if (s_pr[i]->hv == hv && s_pr[i]->hp == hp) return s_pr[i];
    Prog* p = prog_make(vt, pt, hv, hp);
    if (!p->gl) return p;
    if (!alpha_free_on()) { spec_make(p, vt, pt); return p; }
    if (!strstr(pt, "discard;")) p->rule = -2;
    else for (int i = 0; i < (int)(sizeof s_alpha_rule / sizeof *s_alpha_rule); i++) if (s_alpha_rule[i].hp == hp) p->rule = i;
    if (p->rule == -1) { spec_make(p, vt, pt); return p; }
    s_variant = 1;
    if (p->rule >= 0) {
        char* t = text_swap(strdup(pt), "discard;", "\n", ";");
        Prog* q = prog_make(vt, t, hv, hp ^ 0xA1FA0000000000FEull); free(t);
        if (q->gl) p->full = q; else p->rule = -1;
    }
    if (depth_first_on() && p->rule != -1) {
        Prog* q = NULL;
        for (int i = 0; i < s_npr; i++) if (s_pr[i]->hv == hv && s_pr[i]->hp == 0xDE97) q = s_pr[i];
        if (!q) q = prog_make(vt, "#version 430\nvoid main() { }\n", hv, 0xDE97);
        if (q->gl) p->depth = q;
    }
    s_variant = 0;
    spec_make(p, vt, pt);
    return p;
}
/* RSX_PROG_LIST (default glsl_progs.bin): the shader pairs this game has used, {vs, ps} hashes of
 * their GLSL. All are compiled before the first frame: at first use a pair costs 30 ms and more,
 * in the middle of a fight. A driver may leave the real work to the first draw, so each gets one,
 * with an empty scissor. Pairs not in the list are added when they come up. GL_PRELOAD=0: off.
 * On the Switch finished programs come with the build (port/switch/nx_shader_cache.c). */
static uint64_t (*s_pair)[2]; static int s_npair, s_preloading;
static double ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
/* With FPS_LOG: a frame of a level that takes over 60 ms says what it was spent on. The first second of a level ran at
 * 10 to 12 fps, at the loading clock as well. s_hc: this thread's work, present, idle, GPU (gl_mark). */
unsigned g_gl_late;   /* frames later than a second vblank and a half: nx_test.c */
static void hitch(void)
{
    static int on = -1; static double t0, c0[4]; static unsigned d0; if (on < 0) on = getenv("FPS_LOG") != NULL; if (!on) return;
    const double t = ms_now(), ms = t - t0; const unsigned dr = g_gl_draws - d0; if (t0 && ms > 41) g_gl_late++;
    if (t0 && ms > 60 && dr > 80)
        fprintf(stderr, "[hitch] frame %u: %.0f ms, %u draws; GL thread: work %.0f, present %.0f, idle %.0f, GPU %.0f; in it: textures %u in %.0f ms (%.1f MB), shaders %u in %.0f ms, storage %u in %.0f ms%c", g_gl_frames, ms, dr,
            s_hc[0] - c0[0], s_hc[1] - c0[1], s_hc[2] - c0[2], s_hc[3] - c0[3], s_hn[0], s_hm[0], s_hb / 1048576., s_hn[1], s_hm[1], s_hn[2], s_hm[2], 10);
    t0 = t; d0 = g_gl_draws; memcpy(c0, s_hc, sizeof c0); memset(s_hn, 0, sizeof s_hn); memset(s_hm, 0, sizeof s_hm); s_hb = 0;
}
static const char* pair_path(void) { const char* e = getenv("RSX_PROG_LIST"); return e && *e ? e : "glsl_progs.bin"; }
static void pair_note(uint64_t hv, uint64_t hp, double ms)
{
    if (s_preloading) return;
    for (int i = 0; i < s_npair; i++) if (s_pair[i][0] == hv && s_pair[i][1] == hp) return;
    s_pair = (uint64_t(*)[2])realloc(s_pair, sizeof *s_pair * (size_t)(s_npair + 1));
    s_pair[s_npair][0] = hv; s_pair[s_npair++][1] = hp;
    FILE* f = fopen(pair_path(), "ab");
    if (f) { fwrite(s_pair[s_npair - 1], sizeof *s_pair, 1, f); fclose(f); }
    fprintf(stderr, "[gl] new shader pair %016llx/%016llx, %.1f ms\n", (unsigned long long)hv, (unsigned long long)hp, ms);
}
static void progs_preload(void)
{
    static int done; if (done) return; done = 1;
    FILE* f = fopen(pair_path(), "rb");
    if (f) { uint64_t v[2]; while (fread(v, sizeof v, 1, f) == 1) {
        s_pair = (uint64_t(*)[2])realloc(s_pair, sizeof *s_pair * (size_t)(s_npair + 1)); memcpy(s_pair[s_npair++], v, sizeof v); } fclose(f); }
    const char* e = getenv("GL_PRELOAD");
    if (!s_npair || (e && *e == '0')) return;
    const double t0 = ms_now();
#ifdef __SWITCH__
    extern volatile int nx_preparing; nx_preparing = 1;
#endif
    /* The texts by the hashes prog_get makes of them. */
    typedef struct { char* t; uint32_t n; uint64_t v, p; } Txt;
    pthread_mutex_lock(&s_cache_lock); cache_init();
    Txt* tx = (Txt*)calloc(s_ent_n + 1, sizeof *tx); uint32_t nt = 0;
    for (uint32_t i = 0; i < s_ent_cap; i++) if (s_ent[i].key) {
        Txt* x = &tx[nt++]; x->n = s_ent[i].len + 1; x->t = (char*)malloc(x->n);
        memcpy(x->t, s_ent[i].base + s_ent[i].off, x->n - 1); x->t[x->n - 1] = 0;
        x->v = fnv(x->t, x->n, HASH_VS); x->p = fnv(x->t, x->n, HASH_PS); }
    pthread_mutex_unlock(&s_cache_lock);
    GLuint vao; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 0, 0);
    int got = 0; s_preloading = 1;
    for (int i = 0; i < s_npair; i++) {
        const Txt *v = NULL, *p = NULL;
        for (uint32_t k = 0; k < nt; k++) { if (tx[k].v == s_pair[i][0]) v = &tx[k]; if (tx[k].p == s_pair[i][1]) p = &tx[k]; }
        if (!v || !p) continue;
        const D3D12_SHADER_BYTECODE bv = { v->t, v->n }, bp = { p->t, p->n };
        const Prog* pr = prog_get(&bv, &bp);
        if (pr->gl) { glUseProgram(pr->gl); glDrawArrays(GL_TRIANGLES, 0, 3); got++; }
        if (pr->full) { glUseProgram(pr->full->gl); glDrawArrays(GL_TRIANGLES, 0, 3); }
        if (pr->depth) { glUseProgram(pr->depth->gl); glDrawArrays(GL_TRIANGLES, 0, 3); }
        for (int k = 0; k < pr->nspec; k++) { glUseProgram(pr->spec[k].pr->gl); glDrawArrays(GL_TRIANGLES, 0, 3); }
    }
    s_preloading = 0; glFinish();
    glUseProgram(0); glBindVertexArray(0); glDeleteVertexArrays(1, &vao);
    S.prog = S.vao = S.fbo = S.ibuf = 0; S.applied = NULL; S.pso_dirty = S.sc_dirty = S.vp_dirty = S.vb_dirty = 1;
    for (uint32_t k = 0; k < nt; k++) free(tx[k].t);
    free(tx);
    fprintf(stderr, "[gl] %d of %d shader pairs ready in %.0f ms\n", got, s_npair, ms_now() - t0);
#ifdef __SWITCH__
    nx_preparing = 0;
    { extern void nx_shader_cache_report(void); fprintf(stderr, "[gl] %d programs taken as they were\n", s_prog_loaded); nx_shader_cache_report(); }
#endif
}
static int visible(const D3D12_ROOT_PARAMETER* p, int vs)
{ return p->ShaderVisibility == D3D12_SHADER_VISIBILITY_ALL || p->ShaderVisibility == (vs ? D3D12_SHADER_VISIBILITY_VERTEX : D3D12_SHADER_VISIBILITY_PIXEL); }
static int find_table(const RootSig* rs, int type, int reg, int vs, int* offs)
{
    for (UINT i = 0; i < rs->np; i++) {
        if (rs->p[i].ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || !visible(&rs->p[i], vs)) continue;
        const D3D12_DESCRIPTOR_RANGE* r = &rs->r[i][0];
        if ((int)r->RangeType == type && reg >= (int)r->BaseShaderRegister && reg < (int)(r->BaseShaderRegister + r->NumDescriptors)) { *offs = reg - (int)r->BaseShaderRegister; return (int)i; }
    }
    return -1;
}
static ULONG pso_release(ID3D12PipelineState* s)
{
    Pso* p = (Pso*)s; if (--p->o.ref > 0) return 1;
    later_flush();
    if (S.pso == p) S.pso = NULL;
    if (S.applied == p) { S.applied = NULL; S.pso_dirty = 1; }
    if (S.vao == p->vao) { glBindVertexArray(0); S.vao = 0; }
    glDeleteVertexArrays(1, &p->vao); free(p);
    return 0;
}
static ID3D12PipelineStateVtbl s_pso_vt = { pso_release, SETNAME };
static int pso_fill(Pso* p, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d)
{
    chk_thread(); progs_preload();
    Prog* pr = prog_get(&d->VS, &d->PS);
    if (!pr->gl) return 0;
    p->pr = pr; p->d = *d;
    const RootSig* rs = (const RootSig*)d->pRootSignature;
    for (int i = 0; i < pr->m.nt; i++) {
        const TexRef* t = &pr->m.t[i];
        p->tb[i].param = find_table(rs, D3D12_DESCRIPTOR_RANGE_TYPE_SRV, t->t, t->vs, &p->tb[i].offs);
        p->tb[i].sparam = p->tb[i].sstatic = -1;
        if (t->s >= 0) {
            p->tb[i].sparam = find_table(rs, D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, t->s, t->vs, &p->tb[i].soffs);
            for (UINT k = 0; k < rs->ns; k++) if ((int)rs->s[k].ShaderRegister == t->s) p->tb[i].sstatic = (int)k;
        }
    }
    for (int i = 0; i < pr->m.nc; i++) {
        p->cparam[i] = -1;
        for (UINT k = 0; k < rs->np; k++) {
            const D3D12_ROOT_PARAMETER* q = &rs->p[k];
            const int reg = q->ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV ? (int)q->Descriptor.ShaderRegister :
                            q->ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS ? (int)q->Constants.ShaderRegister : -1;
            if (reg == pr->m.c[i].b && visible(q, pr->m.c[i].vs)) p->cparam[i] = (int)k;
        }
    }
    glGenVertexArrays(1, &p->vao);
    glBindVertexArray(p->vao); S.vao = p->vao; S.ibuf = 0; S.vb_dirty = 1;
    for (int i = 0; i < pr->m.na; i++)
        for (UINT k = 0; k < d->InputLayout.NumElements; k++) {
            const D3D12_INPUT_ELEMENT_DESC* e = &d->InputLayout.pInputElementDescs[k];
            if (strcasecmp(e->SemanticName, pr->m.a[i].sem) || (int)e->SemanticIndex != pr->m.a[i].ix) continue;
            Fmt f; if (e->Format == DXGI_FORMAT_R32G32B32_FLOAT) f = (Fmt){ 0, GL_RGB, GL_FLOAT, 12, 0 }; else if (!fmt_of(e->Format, &f)) break;
            const GLint n = f.fmt == GL_RED ? 1 : f.fmt == GL_RG ? 2 : f.fmt == GL_RGB ? 3 : 4;
            const GLuint loc = (GLuint)pr->m.a[i].loc;
            glEnableVertexAttribArray(loc);
            glVertexAttribFormat(loc, n, f.type, f.type == GL_UNSIGNED_BYTE || f.type == GL_UNSIGNED_SHORT, e->AlignedByteOffset);
            glVertexAttribBinding(loc, e->InputSlot); if (e->InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA) glVertexBindingDivisor(e->InputSlot, 1); p->slots |= 1u << (e->InputSlot & 15u);
        }
    return 1;
}
static HRESULT dev_CreatePSO(ID3D12Device* dv, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, REFGLIID iid, void** out)
{
    (void)dv; (void)iid;
    Pso* p = (Pso*)obj_new(sizeof *p, &s_pso_vt); *out = p;
    if (p && pso_fill(p, d)) return 0;
    free(p); *out = NULL; return E_FAIL;
}

static void enable(GLenum c, int on) { if (on) glEnable(c); else glDisable(c); }
static void set_zmask(int on) { if (S.zmask != on) { glDepthMask((GLboolean)on); S.zmask = on; } }
static unsigned s_nprog;            /* changes of program (SPEC_STAT) */
static void apply_pso(Pso* p, const Prog* pr, int zwrite)
{
    static const GLenum bf[16] = { GL_ONE, GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA,
        GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE, GL_ONE, GL_ONE, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR };
    static const GLenum bo[8] = { GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX, GL_FUNC_ADD, GL_FUNC_ADD };
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d = &p->d;
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC* o = S.applied && !S.pso_dirty ? &S.applied->d : NULL;
    if (S.prog != pr->gl) { glUseProgram(pr->gl); S.prog = pr->gl; s_nprog++; }
    set_zmask(zwrite && p->d.DepthStencilState.DepthEnable && p->d.DepthStencilState.DepthWriteMask);
    if (S.vao != p->vao) { glBindVertexArray(p->vao); S.vao = p->vao; S.ibuf = 0; S.vb_dirty = 1; }
    if (S.clip_on != p->pr->m.clip) {
        for (int i = 0; i < 8; i++) if ((i < S.clip_on) != (i < p->pr->m.clip)) enable(GL_CLIP_DISTANCE0 + (GLenum)i, i < p->pr->m.clip);
        S.clip_on = p->pr->m.clip;
    }
    if (o == d && !S.mask_dirty) return;
    if (!o || memcmp(&o->RasterizerState, &d->RasterizerState, sizeof d->RasterizerState)) {
        const D3D12_RASTERIZER_DESC* r = &d->RasterizerState;
        enable(GL_CULL_FACE, r->CullMode != D3D12_CULL_MODE_NONE && r->CullMode != 0);
        glCullFace(r->CullMode == D3D12_CULL_MODE_FRONT ? GL_FRONT : GL_BACK);
        glFrontFace(r->FrontCounterClockwise ? GL_CCW : GL_CW);
        enable(GL_POLYGON_OFFSET_FILL, r->DepthBias || r->SlopeScaledDepthBias != 0);
        glPolygonOffset(r->SlopeScaledDepthBias, (float)r->DepthBias);
        enable(GL_DEPTH_CLAMP, !r->DepthClipEnable);
    }
    if (!o || memcmp(&o->BlendState, &d->BlendState, sizeof d->BlendState) || o->NumRenderTargets != d->NumRenderTargets || S.mask_dirty) {
        S.mask_dirty = 0;
        for (UINT i = 0; i < 4; i++) {
            const D3D12_RENDER_TARGET_BLEND_DESC* b = &d->BlendState.RenderTarget[d->BlendState.IndependentBlendEnable ? i : 0];
            if (i >= d->NumRenderTargets) { glColorMaski(i, 0, 0, 0, 0); glDisablei(GL_BLEND, i); continue; }
            const UINT8 m = S.no_colour ? 0 : b->RenderTargetWriteMask;
            glColorMaski(i, m & 1, (m >> 1) & 1, (m >> 2) & 1, (m >> 3) & 1);
            if (b->BlendEnable) {
                glEnablei(GL_BLEND, i);
                glBlendFuncSeparatei(i, bf[b->SrcBlend & 15], bf[b->DestBlend & 15], bf[b->SrcBlendAlpha & 15], bf[b->DestBlendAlpha & 15]);
                glBlendEquationSeparatei(i, bo[b->BlendOp & 7], bo[b->BlendOpAlpha & 7]);
            } else glDisablei(GL_BLEND, i);
        }
    }
    if (!o || memcmp(&o->DepthStencilState, &d->DepthStencilState, sizeof d->DepthStencilState)) {
        const D3D12_DEPTH_STENCIL_DESC* z = &d->DepthStencilState;
        enable(GL_DEPTH_TEST, z->DepthEnable);
        if (z->DepthEnable) glDepthFunc(GL_NEVER + (GLenum)z->DepthFunc - 1);
        enable(GL_STENCIL_TEST, z->StencilEnable);
        glStencilMask(z->StencilWriteMask);
        S.sref_dirty = 1;
        if (z->StencilEnable) {
            static const GLenum so[9] = { GL_KEEP, GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP };
            glStencilOpSeparate(GL_FRONT, so[z->FrontFace.StencilFailOp & 15], so[z->FrontFace.StencilDepthFailOp & 15], so[z->FrontFace.StencilPassOp & 15]);
            glStencilOpSeparate(GL_BACK, so[z->BackFace.StencilFailOp & 15], so[z->BackFace.StencilDepthFailOp & 15], so[z->BackFace.StencilPassOp & 15]);
        }
    }
    S.applied = p; S.pso_dirty = 0;
}

/* What a draw's constants and textures are, by the tables and addresses set now. */
static int cb_of(const Pso* p, int i, GLuint* b, GLintptr* o, GLsizeiptr* n)
{
    const int k = p->cparam[i]; if (k < 0) return 0;
    if (S.rs->p[k].ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV) {
        UINT64 off; Res* r = va_res(S.root[k].cbv, &off);
        if (!r) return 0;
        const UINT64 left = r->size - off; *b = r->gl; *o = (GLintptr)off; *n = left > 65536 ? 65536 : (GLsizeiptr)left;
    } else {
        if (S.root[k].dirty) {
            if (S.kpos + 256 > S.kring->size) { S.kpos = 0; CB_REWRITTEN(); }
            memcpy(S.kring->cpu + S.kpos, S.root[k].k, sizeof S.root[k].k);
            S.root[k].koff = S.kpos; S.kpos += 256; S.root[k].dirty = 0;
        }
        *b = S.kring->gl; *o = S.root[k].koff; *n = 256;
    }
    return 1;
}
static void bind_cb(int bind, GLuint b, GLintptr o, GLsizeiptr n)
{ if (S.ub[bind].b != b || S.ub[bind].o != o) { glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)bind, b, o, n); S.ub[bind].b = b; S.ub[bind].o = o; } }
static void tex_of(const Pso* p, int i, GLenum* target, GLuint* tex, GLuint* smp)
{
    const Desc* d = p->tb[i].param >= 0 && S.root[p->tb[i].param].table ? (const Desc*)(uintptr_t)S.root[p->tb[i].param].table + p->tb[i].offs : NULL;
    if (d && d->kind && d->gl) { *target = d->target; *tex = desc_gl(d); for (int k = 0; k < s_npend; k++) if (d->res == s_pend[k].d && s_nhit < MAX_PEND) { s_hit[s_nhit++] = d->res; break; } } else { *target = GL_TEXTURE_2D; *tex = S.null2d; }
    *smp = 0;
    if (p->tb[i].sparam >= 0 && S.root[p->tb[i].sparam].table) *smp = ((const Desc*)(uintptr_t)S.root[p->tb[i].sparam].table + p->tb[i].soffs)->gl;
    else if (p->tb[i].sstatic >= 0) *smp = S.rs->sgl[p->tb[i].sstatic];
}
static const Res* tex_res(GLuint t);
static void bind_smp(int u, GLuint s) { if (S.usmp[u] != s) { glBindSampler((GLuint)u, s); S.usmp[u] = s; } }
/* Targets, pipeline, viewport, vertex buffers. */
static void state_fixed(Pso* p, const Prog* pr, int zwrite)
{
    if (s_npend) for (int i = 0; i < S.fbo_n; i++) pend_draw(S.fbo_rt[i]);
    bind_targets();
    apply_pso(p, pr, zwrite);
    if (S.sref_dirty && p->d.DepthStencilState.StencilEnable) {
        const D3D12_DEPTH_STENCIL_DESC* z = &p->d.DepthStencilState;
        glStencilFuncSeparate(GL_FRONT, GL_NEVER + (GLenum)z->FrontFace.StencilFunc - 1, (GLint)S.sref, z->StencilReadMask);
        glStencilFuncSeparate(GL_BACK, GL_NEVER + (GLenum)z->BackFace.StencilFunc - 1, (GLint)S.sref, z->StencilReadMask);
        S.sref_dirty = 0;
    }
    if (S.vp_dirty) {
        /* D3D takes fractional viewports; only the whole pixel can go here. */
        glViewport((GLint)S.vp.TopLeftX, (GLint)S.vp.TopLeftY, (GLsizei)S.vp.Width, (GLsizei)S.vp.Height);
        glDepthRangef(S.vp.MinDepth, S.vp.MaxDepth); S.vp_dirty = 0;
    }
    if (S.sc_dirty) {
        glEnable(GL_SCISSOR_TEST);
        LONG l = S.sc.left < 0 ? 0 : S.sc.left, t = S.sc.top < 0 ? 0 : S.sc.top;
        glScissor(l, t, S.sc.right > l ? S.sc.right - l : 0, S.sc.bottom > t ? S.sc.bottom - t : 0); S.sc_dirty = 0;
    }
    if (S.vb_dirty) {
        for (uint32_t m = p->slots; m; m &= m - 1) {      /* the VAO keeps them: only what changed */
            const int i = __builtin_ctz(m);
            if (p->vb[i].BufferLocation == S.vb[i].BufferLocation && p->vb[i].StrideInBytes == S.vb[i].StrideInBytes) continue;
            UINT64 off; Res* r = va_res(S.vb[i].BufferLocation, &off);
            if (r) { glBindVertexBuffer((GLuint)i, r->gl, (GLintptr)off, (GLsizei)S.vb[i].StrideInBytes); p->vb[i] = S.vb[i]; }
        }
        S.vb_dirty = 0;
    }
}
typedef struct { UINT n, first; INT base; GLuint ib; UINT64 at; UINT inst; const RsxRunDraw* run; UINT nrun; } Call;   /* ib 0: not indexed */
static void call_make(const Call* c)
{
    if (!c->ib) { if (c->inst) glDrawArraysInstancedBaseInstance(S.mode, (GLint)c->first, (GLsizei)c->n, 1, c->inst); else glDrawArrays(S.mode, (GLint)c->first, (GLsizei)c->n); }
    else {
        if (S.ibuf != c->ib) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, c->ib); S.ibuf = c->ib; }
        if (c->run) for (UINT i = 0; i < c->nrun; i++) { const RsxRunDraw* r = &c->run[i];
            glDrawElementsInstancedBaseVertexBaseInstance(S.mode, (GLsizei)r->n, GL_UNSIGNED_INT, (const void*)(uintptr_t)(c->at + (UINT64)r->first * 4), 1, r->base, r->inst); }
        else if (c->inst) glDrawElementsInstancedBaseVertexBaseInstance(S.mode, (GLsizei)c->n, GL_UNSIGNED_INT, (const void*)(uintptr_t)(c->at + (UINT64)c->first * 4), 1, c->base, c->inst);
        else glDrawElementsBaseVertex(S.mode, (GLsizei)c->n, GL_UNSIGNED_INT, (const void*)(uintptr_t)(c->at + (UINT64)c->first * 4), c->base);
    }
}

/* Depth first. Story's scenery is up to 200 draws in a row into the same targets, near and far in any order, each
 * writing depth: pixels were shaded by the dearest programs there are and then covered. Such a draw now leaves
 * its depth at once, through a program with no pixel shader, and its colours later, when the row ends, with depth
 * writes off. The picture is the same to the bit: of all the pixels drawn to a place the last one at the least depth
 * stays, in both orders (which is why the test must be less-or-equal, without blending or stencil, and why
 * the draw must be known not to drop pixels: alpha_rules.h). Anything but such draws makes the waiting ones first. */
typedef struct { Pso* p; const Prog* pr; D3D12_VIEWPORT vp; D3D12_RECT sc; D3D12_VERTEX_BUFFER_VIEW vb[16]; GLenum mode; Call c;
                 struct { GLuint b; GLintptr o; GLsizeiptr n; } cb[8]; struct { GLenum tg; GLuint t, s; } tx[40]; } Later;
#define MAX_LATER 512
static Later* s_later; static int s_nlater; unsigned g_gl_later;
static void later_draws(int n, int plain)
{
    for (int i = 0; i < n; i++) {
        const Later* l = &s_later[i]; Pso* p = l->p; S.pso = p;
        if (memcmp(&S.vp, &l->vp, sizeof l->vp)) { S.vp = l->vp; S.vp_dirty = 1; }
        if (memcmp(&S.sc, &l->sc, sizeof l->sc)) { S.sc = l->sc; S.sc_dirty = 1; }
        for (uint32_t m = p->slots; m; m &= m - 1) { const int k = __builtin_ctz(m); S.vb[k] = l->vb[k]; }
        S.vb_dirty = 1; S.mode = l->mode;
        state_fixed(p, plain ? p->pr : l->pr, plain);
        for (int k = 0; k < p->pr->m.nc; k++) if (l->cb[k].b) bind_cb(p->pr->m.c[k].bind, l->cb[k].b, l->cb[k].o, l->cb[k].n);
        for (int k = 0; k < p->pr->m.nt; k++) { bind_unit(p->pr->m.t[k].unit, l->tx[k].tg, l->tx[k].t); bind_smp(p->pr->m.t[k].unit, l->tx[k].s); }
        s_draw_n = l->c.n; const int q = prof_draw_begin(l->pr->hv, l->pr->hp);
        call_make(&l->c);
        if (q) prof_draw_end();
    }
}
/* DEPTH_CHECK=<n>: every n-th row is made again the plain way, from the same start, and compared to the bit.
 * In Eden the top 180 lines always differ: it loses that strip of the depth when it is saved and put back. */
static GLuint s_ck[5]; static unsigned s_ck_n, s_ck_bad, s_ck_ok;
static int ck_every(void) { static int n = -1; if (n < 0) { const char* e = getenv("DEPTH_CHECK"); n = e ? atoi(e) : 0; } return n; }
static void ck_copy(int back)
{
    for (int i = 0; i <= 4; i++) { const GLuint t = i < 4 ? S.fbo_rt[i] : S.fbo_ds; if (!t) continue; const Res* r = tex_res(t); if (!r) continue;
        if (!back) { glDeleteTextures(1, &s_ck[i]); glGenTextures(1, &s_ck[i]); edit_tex(GL_TEXTURE_2D, s_ck[i]); glTexStorage2D(GL_TEXTURE_2D, 1, r->f.ifmt, (GLsizei)r->w, (GLsizei)r->h); }
        glCopyImageSubData(back ? s_ck[i] : t, GL_TEXTURE_2D, 0, 0, 0, 0, back ? t : s_ck[i], GL_TEXTURE_2D, 0, 0, 0, 0, (GLsizei)r->w, (GLsizei)r->h, 1); }
}
#ifndef __SWITCH__
/* LIGHT_CHECK (rsx_d3d12_backend.c): 0: keep the picture; 1: keep what was drawn, take the picture back; 2: compare. */
static void light_same(const Res* r, int step, unsigned lights)
{
    static GLuint tmp[2]; static unsigned runs, off, seen; static unsigned long long px, changed; later_flush();
    if (r->f.fmt != GL_RGBA || r->f.type != GL_UNSIGNED_BYTE) { if (!seen++) fprintf(stderr, "[lights] check: format %x %x\n", r->f.fmt, r->f.type); }
    for (int i = step; step < 2 && i <= step; i++) {
        if (!tmp[i]) { glGenTextures(1, &tmp[i]); edit_tex(GL_TEXTURE_2D, 0); edit_tex(GL_TEXTURE_2D, tmp[i]); glTexStorage2D(GL_TEXTURE_2D, 1, r->f.ifmt, (GLsizei)r->w, (GLsizei)r->h); }
        glCopyImageSubData(r->gl, GL_TEXTURE_2D, 0, 0, 0, 0, tmp[i], GL_TEXTURE_2D, 0, 0, 0, 0, (GLsizei)r->w, (GLsizei)r->h, 1); }
    if (step == 1) glCopyImageSubData(tmp[0], GL_TEXTURE_2D, 0, 0, 0, 0, r->gl, GL_TEXTURE_2D, 0, 0, 0, 0, (GLsizei)r->w, (GLsizei)r->h, 1);
    if (step < 2) return;
    const size_t n = (size_t)r->w * r->h; uint32_t* d[3]; const GLuint t[3] = { tmp[0], tmp[1], r->gl }; glPixelStorei(GL_PACK_ROW_LENGTH, 0); glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    static GLuint fb; if (!fb) glGenFramebuffers(1, &fb);
    for (int i = 0; i < 3; i++) { d[i] = (uint32_t*)malloc(n * 4); glBindFramebuffer(GL_READ_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t[i], 0); glReadBuffer(GL_COLOR_ATTACHMENT0); glReadPixels(0, 0, (GLsizei)r->w, (GLsizei)r->h, GL_RGBA, GL_UNSIGNED_BYTE, d[i]); }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, S.fbo);
    unsigned bad = 0; for (size_t i = 0; i < n; i++) { changed += d[0][i] != d[1][i]; bad += d[1][i] != d[2][i]; }
    for (int i = 0; i < 3; i++) free(d[i]);
    runs++; px += bad; off += bad != 0;
    if (bad && off < 12) fprintf(stderr, "[lights] check: %u lights, %u pixels differ\n", lights, bad);
    if (!(runs % 20)) fprintf(stderr, "[lights] check: %u passes drawn both ways, %u differ (%llu pixels); the lights changed %llu pixels\n", runs, off, px, changed);
}
#endif
static uint8_t* ck_read(size_t* n)
{
    const Res* r = tex_res(S.fbo_ds); const size_t a = (size_t)r->w * r->h * 4; uint8_t* d = (uint8_t*)malloc(*n = a * ((size_t)S.fbo_n + 1)); bind_targets();
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    for (int i = 0; i < S.fbo_n; i++) { glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)i); glReadPixels(0, 0, (GLsizei)r->w, (GLsizei)r->h, GL_RGBA, GL_UNSIGNED_BYTE, d + a * (size_t)i); }
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, (GLsizei)r->w, (GLsizei)r->h, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, d + a * (size_t)S.fbo_n);
    return d;
}
static void ck_compare(int n)
{
    static int self = -1; if (self < 0) self = getenv("DEPTH_CHECK_SELF") != NULL;   /* control: the plain way against itself */
    if (self) { ck_copy(1); later_draws(n, 1); }
    size_t la, lb; uint8_t* a = ck_read(&la); ck_copy(1); later_draws(n, 1); uint8_t* b = ck_read(&lb);
    size_t bad = 0, most = 0; const size_t one = la / ((size_t)S.fbo_n + 1); size_t in[5] = { 0 };
    for (size_t i = 0; i < la; i += 4) if (memcmp(a + i, b + i, 4)) { bad++; in[i / one]++; for (int k = 0; k < 4; k++) { const size_t e = (size_t)abs(a[i + k] - b[i + k]); if (i < one && e > most) most = e; } }
    if (bad) s_ck_bad++; else s_ck_ok++;
    if (bad && s_ck_bad < 8) for (int t = 0; t <= S.fbo_n; t++) if (in[t]) {
        const Res* q = tex_res(t < S.fbo_n ? S.fbo_rt[t] : S.fbo_ds); const Res* z = tex_res(S.fbo_ds); const size_t W = z->w, H = z->h; size_t x0 = W, y0 = H, x1 = 0, y1 = 0; const uint8_t *fa = NULL, *fb = NULL;
        for (size_t y = 0; y < H; y++) for (size_t x = 0; x < W; x++) { const size_t i = one * (size_t)t + (y * W + x) * 4; if (memcmp(a + i, b + i, 4)) { if (!fa) { fa = a + i; fb = b + i; } if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; } }
        fprintf(stderr, "[depthcheck]   target %d is %ux%u fmt %d (depth %ux%u), viewport %g %g %g %g: off within %zu,%zu..%zu,%zu, first %02x%02x%02x%02x / %02x%02x%02x%02x, shaders %016llx/%016llx\n", t, (unsigned)q->w, (unsigned)q->h, (int)q->fmt, (unsigned)W, (unsigned)H,
                S.vp.TopLeftX, S.vp.TopLeftY, S.vp.Width, S.vp.Height, x0, y0, x1, y1, fa[0], fa[1], fa[2], fa[3], fb[0], fb[1], fb[2], fb[3], (unsigned long long)s_later[0].p->pr->hv, (unsigned long long)s_later[0].p->pr->hp);
    }
    if (bad ? s_ck_bad < 40 : !(s_ck_ok & 31)) fprintf(stderr, "[depthcheck] %d draws: %zu places differ (targets %zu %zu %zu, by %zu at most); so far %u same, %u not\n", n, bad, in[0], in[1], in[2], most, s_ck_ok, s_ck_bad);
    free(a); free(b);
}
static void later_flush(void)
{
    if (!s_nlater) return;
    const int n = s_nlater; s_nlater = 0;
    const D3D12_VIEWPORT vp = S.vp; const D3D12_RECT sc = S.sc; D3D12_VERTEX_BUFFER_VIEW vb[16]; memcpy(vb, S.vb, sizeof vb); const GLenum mode = S.mode; Pso* pso = S.pso;
    S.no_colour = 0; S.mask_dirty = 1;
    later_draws(n, 0);
    if (s_ck_n) { s_ck_n = 0; ck_compare(n); }
    S.vp = vp; S.sc = sc; S.vp_dirty = S.sc_dirty = S.vb_dirty = 1; memcpy(S.vb, vb, sizeof vb); S.mode = mode; S.pso = pso;
}
/* This draw's pixel constants (they come after five vectors), or NULL. */
static const float* fpk_of(const Pso* p)
{
    for (int i = 0; i < p->pr->m.nc; i++) {
        const int k = p->cparam[i];
        if (p->pr->m.c[i].vs || k < 0 || S.rs->p[k].ParameterType != D3D12_ROOT_PARAMETER_TYPE_CBV) continue;
        UINT64 off; const Res* b = va_res(S.root[k].cbv, &off); return b && b->cpu ? (const float*)(b->cpu + off) + 20 : NULL;
    }
    return NULL;
}
unsigned g_gl_spec, g_gl_nospec;
static int unorm_of(Pso* p)
{
    if (!p->unorm) { p->unorm = 1; for (UINT i = 0; i < p->d.NumRenderTargets; i++) switch (p->d.RTVFormats[i]) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8G8_UNORM: break;
        default: p->unorm = 2; } }
    return p->unorm == 1;
}
static uint32_t unit_wh(const Pso* p, int unit)      /* the size of the texture a pixel program has on this unit; 0: do not know */
{
    for (int i = 0; i < p->pr->m.nt; i++) if (!p->pr->m.t[i].vs && p->pr->m.t[i].unit == unit) {
        const Desc* d = p->tb[i].param >= 0 && S.root[p->tb[i].param].table ? (const Desc*)(uintptr_t)S.root[p->tb[i].param].table + p->tb[i].offs : NULL;
        return d && d->kind && d->res && d->res->mips == 1 && d->res->w < 65536 && d->res->h < 65536 ? d->res->w | d->res->h << 16 : 0; }
    return 0;
}
/* Constants no copy was made for go to the log once ([fpk], as spec_pick.py reads them): the next list knows them. */
static void spec_note(const Pso* p, const float* f, int un, const Spec* x)
{
    static struct { uint64_t hp; uint32_t ph; } seen[400]; static int n;
    if (x && (x->z[0] | x->z[1] | x->o[0] | x->o[1])) return;
    static unsigned turn; if (n == 400 || s_preloading || (++turn & 15u)) return;     /* a list for later: one draw in 16 will do */
    uint64_t z[2] = { 0, 0 }, o[2] = { 0, 0 };
    for (int c = 0; c < 128; c++) { if (f[c] == 0.0f) z[c >> 6] |= 1ull << (c & 63); if (f[c] == 1.0f) o[c >> 6] |= 1ull << (c & 63); }
    const uint32_t ph = (uint32_t)fnv(o, 16, fnv(z, 16, 1)); for (int i = 0; i < n; i++) if (seen[i].hp == p->pr->hp && seen[i].ph == ph) return;
    seen[n].hp = p->pr->hp; seen[n++].ph = ph; const uint32_t wh = p->pr->sizeu >= 0 ? unit_wh(p, p->pr->sizeu) : 0;
    fprintf(stderr, "[fpk] 0.0000 Mpx %016llx z %016llx %016llx o %016llx %016llx unorm %d size %ux%u\n", (unsigned long long)p->pr->hp, (unsigned long long)z[0], (unsigned long long)z[1], (unsigned long long)o[0], (unsigned long long)o[1], un, wh & 65535, wh >> 16);
}
static const Prog* spec_of(Pso* p, const Prog* pr)
{
    const float* f = fpk_of(p); if (!f) return pr;
    const int un = unorm_of(p);
    for (int i = 0; i < p->pr->nspec; i++) {
        const Spec* x = &p->pr->spec[i]; int ok = (un || !x->unorm) && (!x->wh || (x->unit >= 0 && unit_wh(p, x->unit) == x->wh));
        for (int w = 0; w < 4 && ok; w++) {
            for (uint64_t m = x->z[w]; m && ok; m &= m - 1) ok = f[w * 64 + __builtin_ctzll(m)] == 0.0f;
            for (uint64_t m = x->o[w]; m && ok; m &= m - 1) ok = f[w * 64 + __builtin_ctzll(m)] == 1.0f;
        }
        { static int lie = -1; if (lie < 0) lie = getenv("SPEC_CHECK_LIE") != NULL; if (lie) ok = 1; }   /* the check must find this */
        if (ok) { g_gl_spec++; spec_note(p, f, un, x); static int dry = -1; if (dry < 0) dry = getenv("SPEC_DRY") != NULL; s_sp_seen++; return dry || !s_sp_now ? pr : x->pr; }
    }
    g_gl_nospec++; spec_note(p, f, un, NULL); return pr;
}
/* Does this draw keep every pixel? Its alpha test's constants say so. */
static int keeps_all(const Pso* p)
{
    const int r = p->pr->rule; if (r < 0) return r == -2;
    { static int lie = -1; if (lie < 0) lie = getenv("DEPTH_CHECK_LIE") != NULL; if (lie) return 1; }   /* the check must find this */
    for (int i = 0; i < p->pr->m.nc; i++) {
        const int k = p->cparam[i];
        if (p->pr->m.c[i].vs || k < 0 || S.rs->p[k].ParameterType != D3D12_ROOT_PARAMETER_TYPE_CBV) continue;
        UINT64 off; const Res* b = va_res(S.root[k].cbv, &off); if (!b || !b->cpu) return 0;
        const float* f = (const float*)(b->cpu + off) + 20;      /* fp_k comes after five vectors */
        int j = 0;
        for (; j < s_alpha_rule[r].nle; j++) if (!(f[s_alpha_rule[r].k[j]] <= 0.0f)) return 0;
        for (; j < s_alpha_rule[r].nle + s_alpha_rule[r].nge; j++) if (!(f[s_alpha_rule[r].k[j]] >= 0.0f)) return 0;
        return 1;
    }
    return 0;
}
static int opaque_nearest(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d)
{
    if (!d->DepthStencilState.DepthEnable || !d->DepthStencilState.DepthWriteMask || d->DepthStencilState.DepthFunc != D3D12_COMPARISON_FUNC_LESS_EQUAL || d->DepthStencilState.StencilEnable) return 0;
    for (UINT i = 0; i < d->NumRenderTargets && i < 4; i++) if (d->BlendState.RenderTarget[d->BlendState.IndependentBlendEnable ? i : 0].BlendEnable) return 0;
    return 1;
}
static int sck_every(void) { static int n = -1; if (n < 0) { const char* e = getenv("SPEC_CHECK"); n = e ? atoi(e) : 0; } return n; }
/* This draw as it is and with the program it stands for, from the same start. SPEC_CHECK_SELF: twice as it is. */
static void spec_check(Pso* p, const Prog* pr, const Prog* plain, const Call* c)
{
    static unsigned same, off; static struct { uint64_t hp; unsigned n, bad, px, most; } row[128]; static int nr;
    if (getenv("SPEC_CHECK_SELF")) plain = pr;
    size_t la, lb; ck_copy(0); state_fixed(p, plain, 1); call_make(c); uint8_t* a = ck_read(&la);
    ck_copy(1); state_fixed(p, pr, 1); call_make(c); uint8_t* b = ck_read(&lb); ck_copy(1);
    const size_t one = la / ((size_t)S.fbo_n + 1); unsigned px = 0, most = 0;
    if (memcmp(a, b, la)) for (size_t i = 0; i < la; i += 4) if (memcmp(a + i, b + i, 4)) { px++; if (i < one * (size_t)S.fbo_n) for (int k = 0; k < 4; k++) { const unsigned e = (unsigned)abs(a[i + k] - b[i + k]); if (e > most) most = e; } }
    if (px) off++; else same++;
    int i = 0; while (i < nr && row[i].hp != p->pr->hp) i++; if (i == nr && nr < 127) { nr++; row[i].hp = p->pr->hp; }
    row[i].n++; row[i].bad += px != 0; row[i].px += px; if (most > row[i].most) row[i].most = most;
    if (px && row[i].bad < 4) fprintf(stderr, "[speccheck] %016llx/%016llx: %u places differ, by %u at most\n", (unsigned long long)p->pr->hv, (unsigned long long)p->pr->hp, px, most);
    if (!((same + off) % 100)) { fprintf(stderr, "[speccheck] %u draws the same, %u not\n", same, off);
        for (i = 0; i < nr; i++) fprintf(stderr, "[speccheck]  %016llx: %u draws, %u differ, %u places, by %u at most\n", (unsigned long long)row[i].hp, row[i].n, row[i].bad, row[i].px, row[i].most); }
    free(a); free(b);
}
/* One draw. */
static void draw(const Call* c)
{
    Pso* p = S.pso;
    if (!p || !S.rs) return;
    const Prog* pr = p->pr; const int all = pr->rule != -1 && p->d.DepthStencilState.DepthWriteMask && keeps_all(p);
    if (all && pr->full) pr = pr->full;
    if (p->pr->nspec && (pr == p->pr->full || !p->pr->full)) pr = spec_of(p, pr);
    int first = all && p->pr->depth && S.fbo_n && S.fbo_ds && opaque_nearest(&p->d);
    if (first) { s_df_seen++; if (df_auto() && !s_df_now) first = 0; }
    Later* l = NULL;
    if (first) {
        if (!s_later) s_later = (Later*)malloc(sizeof(Later) * MAX_LATER);
        if (!s_later) first = 0; else { if (s_nlater == MAX_LATER) later_flush(); l = &s_later[s_nlater]; }
    }
    if (!first) later_flush();
    { static unsigned row; if (first && !s_nlater && ck_every() && S.fbo_ds && tex_res(S.fbo_ds) && !(++row % (unsigned)ck_every())) { s_ck_n = 1; ck_copy(0); } }
    if (S.no_colour != first) { S.no_colour = first; S.mask_dirty = 1; }
    state_fixed(p, first ? p->pr->depth : pr, 1);
    for (int i = 0; i < p->pr->m.nc; i++) {
        GLuint b = 0; GLintptr o = 0; GLsizeiptr n = 0; const int ok = cb_of(p, i, &b, &o, &n);
        if (first) { l->cb[i].b = ok ? b : 0; l->cb[i].o = o; l->cb[i].n = n; }
        if (ok && (!first || p->pr->m.c[i].vs)) bind_cb(p->pr->m.c[i].bind, b, o, n);
    }
    for (int i = 0; i < p->pr->m.nt; i++) {
        GLenum tg; GLuint t, s; tex_of(p, i, &tg, &t, &s);
        if (first) { l->tx[i].tg = tg; l->tx[i].t = t; l->tx[i].s = s; if (!p->pr->m.t[i].vs) continue; }
        bind_unit(p->pr->m.t[i].unit, tg, t); bind_smp(p->pr->m.t[i].unit, s);
    }
    if (s_nhit) { while (s_nhit) pend_read(s_hit[--s_nhit]); state_fixed(p, first ? p->pr->depth : pr, 1); }
    { static unsigned row; if (pr != p->pr && !first && sck_every() && S.fbo_ds && S.fbo_n && tex_res(S.fbo_ds) && !(++row % (unsigned)sck_every())) spec_check(p, pr, p->pr->full && all ? p->pr->full : p->pr, c); }
    S.draws++; g_gl_draws++; s_draw_n = c->n;
    const int q = prof_draw_begin(pr->hv, first ? 0xDE97 : pr->hp);
    call_make(c);
    if (q) prof_draw_end();
    if (first) {
        l->p = p; l->pr = pr; l->vp = S.vp; l->sc = S.sc; l->mode = S.mode; l->c = *c;
        for (uint32_t m = p->slots; m; m &= m - 1) { const int k = __builtin_ctz(m); l->vb[k] = S.vb[k]; }
        s_nlater++; g_gl_later++;
    }
}

/* ---- command list ------------------------------------------------------------------------------------- */
typedef ID3D12GraphicsCommandList CL;
static HRESULT cl_Close(CL* c) { (void)c; return 0; }
static HRESULT cl_Reset(CL* c, ID3D12CommandAllocator* a, ID3D12PipelineState* p) { (void)c; (void)a; chk_thread(); later_flush(); CB_REWRITTEN(); gpu_time(0); S.pso = (Pso*)p; return 0; }
/* GL keeps track of states itself. The one that means something (type UAV): what was drawn to a target so far may be read
 * from it by the next draw while it stays bound (the renderer's fb_own). */
static void cl_Barrier(CL* c, UINT n, const D3D12_RESOURCE_BARRIER* b)
{
    (void)c;
    for (UINT i = 0; i < n; i++) if (b[i].Type == D3D12_RESOURCE_BARRIER_TYPE_UAV) {
        static void (APIENTRY *tb)(void); static int got;
        if (!got) { got = 1; tb = (void*)gl_sym("glTextureBarrier"); if (!tb) tb = (void*)gl_sym("glTextureBarrierNV"); if (!tb) LOGE("no texture barrier"); }
        later_flush(); pass_note("barrier"); if (tb) tb();
    }
}
static void copy_now(Res* d, UINT dsub, UINT dx, UINT dy, Res* s, UINT ssub, UINT sx, UINT sy, UINT w, UINT h)
{
    if (dx >= d->w || dy >= d->h || sx >= s->w || sy >= s->h) return;
    if (w > d->w - dx) w = d->w - dx;
    if (w > s->w - sx) w = s->w - sx;
    if (h > d->h - dy) h = d->h - dy;
    if (h > s->h - sy) h = s->h - sy;
    s_draw_n = w * h; { static int cl = -1; if (cl < 0) cl = getenv("COPY_LOG") != NULL; if (cl && s_seg_on) fprintf(stderr, "[copy] tex%u -> tex%u fmt %d->%d %ux%u at %u,%u of %ux%u\n", s->gl, d->gl, (int)s->fmt, (int)d->fmt, w, h, sx, sy, (unsigned)s->w, (unsigned)s->h); }
    pass_note("copy");
#ifdef __SWITCH__
    /* A colour surface goes through the drawing engine: glCopyImageSubData is a
     * raw memory copy on this driver, and Eden then lost the image once
     * something was blended over it (the level, black under its HUD). */
    if (s->target == GL_TEXTURE_2D && d->target == GL_TEXTURE_2D && s->fmt == d->fmt && !s->f.block && s->f.fmt != GL_DEPTH_STENCIL && s != d) {
        const GLuint from = fb_get(1, &s->gl, 0), to = fb_get(1, &d->gl, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, from); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
        glDisable(GL_SCISSOR_TEST); S.sc_dirty = 1;
        glColorMaski(0, 1, 1, 1, 1); S.pso_dirty = 1;
        glBlitFramebuffer((GLint)sx, (GLint)sy, (GLint)(sx + w), (GLint)(sy + h), (GLint)dx, (GLint)dy, (GLint)(dx + w), (GLint)(dy + h), GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, to); S.fbo = to;
        return;
    }
#endif
    glCopyImageSubData(s->gl, s->target, 0, (GLint)sx, (GLint)sy, (GLint)ssub, d->gl, d->target, 0, (GLint)dx, (GLint)dy, (GLint)dsub, (GLsizei)w, (GLsizei)h, 1);
}
static int lazy_mode(void) { static int v = -1; if (v < 0) { const char* e = getenv("COPY_LAZY"); v = e && *e ? atoi(e) : 1; } return v; }
static struct { unsigned made, unread, traded, shown; } s_pst;
#ifndef __SWITCH__
/* COPY_LAZY=2 */
static struct { const Res* r; GLuint t; } s_shad[16]; static unsigned s_shad_n, s_shad_bad;
static void sh_tex(const Res* r, GLuint* t) { glGenTextures(1, t); edit_tex(GL_TEXTURE_2D, 0); edit_tex(GL_TEXTURE_2D, *t); glTexStorage2D(GL_TEXTURE_2D, 1, r->f.ifmt, (GLsizei)r->w, (GLsizei)r->h); }
static void sh_put(const Res* d, const Res* from)
{
    int i = 0; while (i < 15 && s_shad[i].r && s_shad[i].r != d) i++;
    if (s_shad[i].r != d) { if (s_shad[i].t) { const GLuint o = s_shad[i].t; edit_tex(GL_TEXTURE_2D, 0); glDeleteTextures(1, &o); } s_shad[i].r = d; sh_tex(d, &s_shad[i].t); }
    glCopyImageSubData(from->gl, GL_TEXTURE_2D, 0, 0, 0, 0, s_shad[i].t, GL_TEXTURE_2D, 0, 0, 0, 0, (GLsizei)d->w, (GLsizei)d->h, 1);
}
static void sh_check(const Res* d, const Res* at, const char* what)
{
    if (d->f.fmt != GL_RGBA || d->f.type != GL_UNSIGNED_BYTE) return;
    for (int i = 0; i < 16; i++) if (s_shad[i].r == d) {
        const size_t n = (size_t)d->w * d->h; uint32_t *a = malloc(n * 4), *b = malloc(n * 4); static void (APIENTRY *gti)(GLenum, GLint, GLenum, GLenum, void*); if (!gti) gti = (void*)gl_sym("glGetTexImage");
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        edit_tex(GL_TEXTURE_2D, s_shad[i].t); gti(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, a); edit_tex(GL_TEXTURE_2D, at->gl); gti(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, b);
        unsigned df = 0, mag = 0; for (size_t k = 0; k < n; k++) { df += a[k] != b[k]; mag += b[k] == 0xFFFF00FFu; }
        free(a); free(b); s_shad_n++; if ((df || mag > 64) && s_shad_bad++ < 20) fprintf(stderr, "[swap] WRONG: %s, %u pixels differ, %u magenta\n", what, df, mag);
        if (!(s_shad_n % 500)) fprintf(stderr, "[swap] %u compared, %u wrong\n", s_shad_n, s_shad_bad);
        return; }
}
#endif
static void pend_cut(int i) { s_npend--; for (; i < s_npend; i++) s_pend[i] = s_pend[i + 1]; }
static int pend_of(const Res* d) { for (int i = 0; i < s_npend; i++) if (s_pend[i].d == d) return i; return -1; }
static void pend_do(int i)
{
    Res *d = s_pend[i].d, *s = s_pend[i].s; pend_cut(i); pend_read(s); s_pst.made++;
    copy_now(d, 0, 0, 0, s, 0, 0, 0, s->w, s->h);
#ifndef __SWITCH__
    if (lazy_mode() == 2) sh_check(d, d, "made later");
#endif
}
/* a and b trade the textures behind them, and all that is known by their names */
static void stor_swap(Res* a, Res* b)
{
    for (int k = 0; k < 2; k++) { Res* r = k ? b : a; int i = 0; while (i < s_ntraded && s_traded[i] != r) i++; if (i == s_ntraded) s_traded[s_ntraded++] = r; }
    for (int i = 0; i < S.fbo_n; i++) if (S.fbo_rt[i] == a->gl) S.fbo_rt[i] = b->gl; else if (S.fbo_rt[i] == b->gl) S.fbo_rt[i] = a->gl;
    const GLuint g = a->gl; a->gl = b->gl; b->gl = g;
    View* v = a->views; a->views = b->views; b->views = v; const int n = a->nviews; a->nviews = b->nviews; b->nviews = n;
    a->gen++; b->gen++; s_pst.traded++;
}
static int stor_same(const Res* a, const Res* b)
{ return a != b && a->target == GL_TEXTURE_2D && b->target == GL_TEXTURE_2D && a->fmt == b->fmt && a->w == b->w && a->h == b->h && a->mips == 1 && b->mips == 1 && !a->f.block && a->f.fmt != GL_DEPTH_STENCIL && s_ntraded + 2 <= 16; }
/* what a trade left behind (r is to be overwritten) */
static void stor_junk(const Res* r)
{
#ifndef __SWITCH__
    if (lazy_mode() == 2) { static const float m[4] = { 1, 0, 1, 1 }; const GLuint f = fb_get(1, &r->gl, 0); glBindFramebuffer(GL_FRAMEBUFFER, f); S.fbo = f; glColorMaski(0, 1, 1, 1, 1); S.pso_dirty = 1; glDisable(GL_SCISSOR_TEST); S.sc_dirty = 1; glClearBufferfv(GL_COLOR, 0, m); }
#else
    (void)r;
#endif
}
/* d becomes what s was; s holds nothing any more */
static void stor_move(Res* d, Res* s)
{
    stor_swap(d, s); stor_junk(s);
#ifndef __SWITCH__
    if (lazy_mode() == 2) sh_check(d, d, "traded");
#endif
}
static void pend_read(Res* r) { const int i = pend_of(r); if (i >= 0) pend_do(i); }                                       /* its content is needed */
static void pend_part(Res* r) { pend_read(r); for (int i = 0; i < s_npend; ) if (s_pend[i].s == r) pend_do(i), i = 0; else i++; }   /* part of it will change */
static void pend_full(Res* r)                                                                                             /* all of it will be overwritten */
{
    int k = -1; for (int i = 0; i < s_npend; i++) if (s_pend[i].s == r) k = i;
    const int i = pend_of(r);
    if (i >= 0) { if (k < 0) { pend_cut(i); s_pst.unread++; return; } Res* from = s_pend[i].s; pend_cut(i); for (int q = 0; q < s_npend; q++) if (s_pend[q].s == r) s_pend[q].s = from; return; }
    if (k < 0) return;
    Res* d = s_pend[k].d; pend_cut(k); if (!stor_same(d, r)) { copy_now(d, 0, 0, 0, r, 0, 0, 0, r->w, r->h); pend_part(r); return; }
    stor_move(d, r); for (int q = 0; q < s_npend; q++) if (s_pend[q].s == r) s_pend[q].s = d;
}
static void pend_gone(Res* r)
{
    pend_full(r); for (int i = 0; i < s_ntraded; i++) if (s_traded[i] == r) { s_traded[i] = s_traded[--s_ntraded]; break; }
#ifndef __SWITCH__
    for (int i = 0; i < 16; i++) if (s_shad[i].r == r) s_shad[i].r = NULL;
#endif
}
/* dead: the renderer knows that s is overwritten before anything reads it again */
static void copy_tex(Res* d, UINT dsub, UINT dx, UINT dy, Res* s, UINT ssub, UINT sx, UINT sy, UINT w, UINT h, int dead)
{
    const int full = !dx && !dy && !dsub && w >= d->w && h >= d->h && d->mips == 1 && d != s;
    if (full && !sx && !sy && !ssub && lazy_mode() && stor_same(d, s)) {
        const int back = pend_of(s); if (back >= 0 && s_pend[back].s == d) return;   /* what it came from: the same already */
#ifndef __SWITCH__
        if (lazy_mode() == 2) { const Res* f = s; for (int i; (i = pend_of(f)) >= 0; ) f = s_pend[i].s; sh_put(d, f); }
#endif
        pend_full(d);
        if (dead) {
            const int i = pend_of(s); int k = -1; for (int q = 0; q < s_npend; q++) if (s_pend[q].s == s) k = q;
            Res* now = i >= 0 ? s_pend[i].s : k >= 0 ? s_pend[k].d : NULL;   /* who else has it, or gets it */
            pend_full(s);
            if (!now) { stor_move(d, s); return; }
            s = now; }
        if (s_npend == MAX_PEND) pend_do(0);
        s_pend[s_npend++] = (struct Pend){ d, s }; return;
    }
    pend_read(s); if (full) pend_full(d); else pend_part(d);
    copy_now(d, dsub, dx, dy, s, ssub, sx, sy, w, h);
}
static void cl_CopyResource(CL* c, ID3D12Resource* d, ID3D12Resource* s)
{ (void)c; later_flush(); Res *a = (Res*)d, *b = (Res*)s; if (!a->buffer && !b->buffer) copy_tex(a, 0, 0, 0, b, 0, 0, 0, b->w, b->h, 0); }
static void cl_CopyTextureRegion(CL* c, const D3D12_TEXTURE_COPY_LOCATION* dl, UINT dx, UINT dy, UINT dz, const D3D12_TEXTURE_COPY_LOCATION* sl, const D3D12_BOX* box)
{
    (void)c; (void)dz;
    Res *d = (Res*)dl->pResource, *s = (Res*)sl->pResource;
    if (!d || !s) return;
    later_flush();
    if (!d->buffer && !s->buffer) {
        UINT x0 = box ? box->left : 0, y0 = box ? box->top : 0, w = box ? box->right - x0 : s->w, h = box ? box->bottom - y0 : s->h;
        #ifndef __SWITCH__
        if (dz >= 0x5A40u && dz <= 0x5A42u) { pend_part(s); light_same(s, (int)(dz - 0x5A40u), dx); return; }
#endif
        copy_tex(d, dl->SubresourceIndex, dx, dy, s, sl->SubresourceIndex, x0, y0, w, h, dz == 0x5A50u);
#ifndef __SWITCH__
        if (dz == 0x5A3Eu && s->w == d->w && s->h == d->h) {   /* FB_PART=2: is all of it the same by now? */
            static unsigned n, bad; static uint8_t *a, *b; static void (APIENTRY *gti)(GLenum, GLint, GLenum, GLenum, void*); if (!gti) gti = (void*)gl_sym("glGetTexImage"); const size_t z = (size_t)s->w * s->h * 4; a = realloc(a, z); b = realloc(b, z);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); glPixelStorei(GL_PACK_ALIGNMENT, 1);
            pend_read(d); pend_read(s); edit_tex(GL_TEXTURE_2D, s->gl); gti(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, a);
            edit_tex(GL_TEXTURE_2D, d->gl); gti(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, b);
            size_t k = 0; unsigned df = 0; for (; k < z; k += 4) df += memcmp(a + k, b + k, 4) != 0;
            n++; if (df) { if (bad++ < 20) fprintf(stderr, "[fbpart] copy %u: %u pixels differ, patch %ux%u at %u,%u\n", n, df, w, h, x0, y0); }
            if (n % 500 == 0) fprintf(stderr, "[fbpart] %u patched copies compared, %u differ; last patch %ux%u\n", n, bad, w, h);
        }
#endif
    } else if (!d->buffer) {                       /* staging memory -> texture */
        pend_part(d); const double h0 = ms_now();
        const uint8_t* src = s->cpu + sl->PlacedFootprint.Offset;
        const UINT pitch = sl->PlacedFootprint.Footprint.RowPitch;
        UINT w = sl->PlacedFootprint.Footprint.Width, h = sl->PlacedFootprint.Footprint.Height;
        const UINT lvl = dl->SubresourceIndex % d->mips, face = dl->SubresourceIndex / d->mips;
        const UINT lw = d->w >> lvl ? d->w >> lvl : 1, lh = d->h >> lvl ? d->h >> lvl : 1;
        if (w > lw) w = lw;
        if (h > lh) h = lh;
        edit_tex(d->target, d->gl);
        const GLenum tg = d->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : GL_TEXTURE_2D;
        if (d->f.block) {
            const UINT bw = (w + 3) / 4, bh = (h + 3) / 4, row = bw * (UINT)d->f.bpp;
            if (row == pitch) glCompressedTexSubImage2D(tg, (GLint)lvl, (GLint)dx, (GLint)dy, (GLsizei)w, (GLsizei)h, d->f.fmt, (GLsizei)(row * bh), src);
            else {
                uint8_t* t = (uint8_t*)malloc((size_t)row * bh);
                for (UINT y = 0; y < bh; y++) memcpy(t + (size_t)y * row, src + (size_t)y * pitch, row);
                glCompressedTexSubImage2D(tg, (GLint)lvl, (GLint)dx, (GLint)dy, (GLsizei)w, (GLsizei)h, d->f.fmt, (GLsizei)(row * bh), t);
                free(t);
            }
        } else {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)(pitch / (UINT)d->f.bpp));
            glTexSubImage2D(tg, (GLint)lvl, (GLint)dx, (GLint)dy, (GLsizei)w, (GLsizei)h, d->f.fmt, d->f.type, src);
        }
        s_hn[0]++; s_hm[0] += ms_now() - h0; s_hb += (double)pitch * (d->f.block ? (h + 3) / 4 : h);
    } else if (!s->buffer) {                       /* texture -> readback memory */
        pend_read(s);
        const UINT pitch = dl->PlacedFootprint.Footprint.RowPitch;
        const int ds = s->f.fmt == GL_DEPTH_STENCIL;
        GLuint none[4] = { 0 };
        bind_fb(ds ? fb_get(0, none, s->gl) : fb_get(1, &s->gl, 0));
        glPixelStorei(GL_PACK_ROW_LENGTH, (GLint)(pitch / (UINT)s->f.bpp));
        UINT x0 = box ? box->left : 0, y0 = box ? box->top : 0, w = box ? box->right - x0 : s->w, h = box ? box->bottom - y0 : s->h;
        glReadPixels((GLint)x0, (GLint)y0, (GLsizei)w, (GLsizei)h, s->f.fmt, s->f.type, d->cpu + dl->PlacedFootprint.Offset);
    }
}
static void cl_OMSetRenderTargets(CL* c, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* h, BOOL range, const D3D12_CPU_DESCRIPTOR_HANDLE* z)
{
    (void)c; if (n > 4) n = 4;
    GLuint rt[4] = { 0 }; const GLuint ds = z ? ((const Desc*)z->ptr)->gl : 0;
    for (UINT i = 0; i < n; i++) rt[i] = desc_gl(range ? (const Desc*)h->ptr + i : (const Desc*)h[i].ptr);
    if ((int)n != S.fbo_n || ds != S.fbo_ds || memcmp(rt, S.fbo_rt, sizeof rt)) later_flush();
    memcpy(S.fbo_rt, rt, sizeof rt); S.fbo_n = (int)n; S.fbo_ds = ds;
}
static void cl_OMSetStencilRef(CL* c, UINT r) { (void)c; if (S.sref != r) { S.sref = r; S.sref_dirty = 1; } }
static void cl_OMSetBlendFactor(CL* c, const float* f) { (void)c; glBlendColor(f[0], f[1], f[2], f[3]); }
static void clear_scissor(UINT nr, const D3D12_RECT* r)
{
    if (nr && r) { glEnable(GL_SCISSOR_TEST); glScissor(r->left, r->top, r->right - r->left, r->bottom - r->top); }
    else glDisable(GL_SCISSOR_TEST);
    S.sc_dirty = 1;
}
static void cl_ClearRTV(CL* c, D3D12_CPU_DESCRIPTOR_HANDLE h, const float* col, UINT nr, const D3D12_RECT* r)
{
    (void)c; later_flush(); if (s_npend && ((const Desc*)h.ptr)->kind == 4) { Res* q = ((const Desc*)h.ptr)->res; if (nr) pend_part(q); else pend_full(q); }
    const GLuint t = desc_gl((const Desc*)h.ptr); int at = 0; pass_note("clear");
    for (int i = 0; i < S.fbo_n; i++) if (S.fbo_rt[i] == t) at = i + 1;
    if (at) bind_targets(); else { bind_fb(fb_get(1, &t, 0)); at = 1; }
    glColorMaski((GLuint)at - 1, 1, 1, 1, 1); S.pso_dirty = 1;
    clear_scissor(nr, r);
    glClearBufferfv(GL_COLOR, at - 1, col);
}
static void cl_ClearDSV(CL* c, D3D12_CPU_DESCRIPTOR_HANDLE h, int fl, float d, UINT8 s, UINT nr, const D3D12_RECT* r)
{
    (void)c; later_flush(); const GLuint t = ((const Desc*)h.ptr)->gl; GLuint none[4] = { 0 }; pass_note("clearz");
    if (S.fbo_ds == t) bind_targets(); else bind_fb(fb_get(0, none, t));
    set_zmask(1); glStencilMask(0xFF); S.pso_dirty = 1;
    clear_scissor(nr, r);
    const GLint si = s;
    if ((fl & 3) == 3) glClearBufferfi(GL_DEPTH_STENCIL, 0, d, si);
    else if (fl & 1) glClearBufferfv(GL_DEPTH, 0, &d);
    else if (fl & 2) glClearBufferiv(GL_STENCIL, 0, &si);
}
static void cl_RSSetViewports(CL* c, UINT n, const D3D12_VIEWPORT* v) { (void)c; (void)n; if (memcmp(&S.vp, v, sizeof *v)) { S.vp = *v; S.vp_dirty = 1; } }
static void cl_RSSetScissorRects(CL* c, UINT n, const D3D12_RECT* r) { (void)c; (void)n; if (memcmp(&S.sc, r, sizeof *r)) { S.sc = *r; S.sc_dirty = 1; } }
static void cl_SetRootSig(CL* c, ID3D12RootSignature* r) { (void)c; if (S.rs != (RootSig*)r) { S.rs = (RootSig*)r; memset(S.root, 0, sizeof S.root); } }
static void cl_SetPipelineState(CL* c, ID3D12PipelineState* p) { (void)c; S.pso = p && ((Pso*)p)->pr ? (Pso*)p : NULL; }   /* no program: one that failed (t_Pso) */
static void cl_SetDescriptorHeaps(CL* c, UINT n, ID3D12DescriptorHeap* const* h) { (void)c; (void)n; (void)h; }
static void cl_SetTable(CL* c, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE h) { (void)c; S.root[i].table = h.ptr; }
static void cl_SetCBV(CL* c, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { (void)c; S.root[i].cbv = a; }
static void cl_SetConstants(CL* c, UINT i, UINT n, const void* p, UINT off) { (void)c; if (off + n > 32) return; memcpy(S.root[i].k + off, p, n * 4); S.root[i].dirty = 1; }
static void cl_Topology(CL* c, D3D12_PRIMITIVE_TOPOLOGY t)
{ (void)c; static const GLenum m[6] = { GL_TRIANGLES, GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP }; S.mode = m[(int)t < 6 ? t : 0]; }
static void cl_SetVB(CL* c, UINT s, UINT n, const D3D12_VERTEX_BUFFER_VIEW* v) { (void)c; for (UINT i = 0; i < n && s + i < 16; i++) S.vb[s + i] = v[i]; S.vb_dirty = 1; }
static void cl_SetIB(CL* c, const D3D12_INDEX_BUFFER_VIEW* v) { (void)c; S.ib = *v; }
static void cl_Draw(CL* c, UINT n, UINT inst, UINT first, UINT fi) { (void)c; (void)inst; if (n) { const Call k = { n, first, 0, 0, 0, fi, NULL, 0 }; draw(&k); } }
static void cl_DrawIndexed(CL* c, UINT n, UINT inst, UINT first, INT base, UINT fi)
{
    (void)c; (void)inst;
    UINT64 off; Res* r = n ? va_res(S.ib.BufferLocation, &off) : NULL; if (!r) return;
    const Call k = { n, first, base, r->gl, off, fi, NULL, 0 }; draw(&k);
}
static void cl_DrawRun(const RsxRunDraw* d, UINT n)
{
    UINT64 off; Res* r = n ? va_res(S.ib.BufferLocation, &off) : NULL; if (!r) return;
    UINT all = 0; for (UINT i = 0; i < n; i++) all += d[i].n;
    const Call k = { all, d->first, d->base, r->gl, off, d->inst, d, n }; draw(&k);
}
static ID3D12GraphicsCommandListVtbl s_cl_vt = { (void*)rel_free, SETNAME, cl_Close, cl_Reset, cl_Barrier, cl_CopyResource, cl_CopyTextureRegion,
    cl_OMSetRenderTargets, cl_OMSetStencilRef, cl_OMSetBlendFactor, cl_ClearRTV, cl_ClearDSV, cl_RSSetViewports, cl_RSSetScissorRects, cl_SetRootSig,
    cl_SetPipelineState, cl_SetDescriptorHeaps, cl_SetTable, cl_SetCBV, cl_SetConstants, cl_Topology, cl_SetVB, cl_SetIB, cl_Draw, cl_DrawIndexed };

/* ---- measuring: the rest ---- */
static const Res* tex_res(GLuint t) { for (const Res* r = s_texres; r && t; r = r->next) if (r->gl == t) return r; return NULL; }
static void tgt_name(GLuint rt0, GLuint ds, int n, char* f, int* w, int* h)
{
    const Res* a = tex_res(rt0); const Res* z = tex_res(ds); const Res* m = a ? a : z;
    *w = m ? (int)m->w : 0; *h = m ? (int)m->h : 0;
    snprintf(f, 40, "%dx fmt%d%s", n, a ? (int)a->fmt : 0, z ? "+z" : "");
}
/* DRAW_LOG=1: the draws of the frames GPU_PASS looks at, in order, with their depth and blend state and the pixel shader's first constants. */
static void draw_log(void)
{
    static int on = -1; if (on < 0) on = getenv("DRAW_LOG") != NULL;
    if (!on || !s_seg_on) return;
    const Pso* p = S.pso; const D3D12_DEPTH_STENCIL_DESC* z = &p->d.DepthStencilState; const D3D12_RENDER_TARGET_BLEND_DESC* b = p->d.BlendState.RenderTarget;
    fprintf(stderr, "[draw] %016llx/%016llx n %u rt%u ds%u z %d%d f%d st %d b %d m %x%x cull %d bias %d vp %.0f,%.0f %.0fx%.0f", (unsigned long long)p->pr->hv, (unsigned long long)p->pr->hp, s_draw_n, S.fbo_rt[0], S.fbo_ds,
            z->DepthEnable, z->DepthWriteMask, (int)z->DepthFunc, z->StencilEnable, b[0].BlendEnable, b[0].RenderTargetWriteMask, S.fbo_n > 1 ? b[p->d.BlendState.IndependentBlendEnable ? 1 : 0].RenderTargetWriteMask : 0,
            (int)p->d.RasterizerState.CullMode, (int)p->d.RasterizerState.DepthBias, S.vp.TopLeftX, S.vp.TopLeftY, S.vp.Width, S.vp.Height);
    for (int i = 0; i < p->pr->m.nc; i++) { const int k = p->cparam[i]; UINT64 off; if (p->pr->m.c[i].vs || k < 0 || S.rs->p[k].ParameterType != D3D12_ROOT_PARAMETER_TYPE_CBV) continue;
        const Res* r = va_res(S.root[k].cbv, &off); if (!r || !r->cpu) continue;
        const float* f = (const float*)(r->cpu + off) + 20; for (int c = 0; c < 6; c++) fprintf(stderr, " | %g %g %g %g", f[c * 4], f[c * 4 + 1], f[c * 4 + 2], f[c * 4 + 3]); }
    for (int i = 0; i < p->pr->m.nt; i++) if (!p->pr->m.t[i].vs) fprintf(stderr, " t%d=%u", p->pr->m.t[i].unit, S.utex[p->pr->m.t[i].unit]);
    fputc(10, stderr);
}
/* FPK_LOG=1 with GPU_PROF: rows by which of the pixel program's constants are 0 and which 1. */
static void fpk_pat(uint64_t z[4], uint64_t o[4], uint32_t* ph, uint32_t* un, uint32_t* wh)
{
    *un = *wh = 0;
    static int on = -1; if (on < 0) on = getenv("FPK_LOG") != NULL;
    memset(z, 0, 32); memset(o, 0, 32); *ph = 0; Pso* p = S.pso; if (!on) return;
    *un = (uint32_t)unorm_of(p); if (p->pr->sizeu >= 0) *wh = unit_wh(p, p->pr->sizeu);
    for (int i = 0; i < p->pr->m.nc; i++) { const int k = p->cparam[i]; UINT64 off; if (p->pr->m.c[i].vs || k < 0 || S.rs->p[k].ParameterType != D3D12_ROOT_PARAMETER_TYPE_CBV) continue;
        const Res* r = va_res(S.root[k].cbv, &off); if (!r || !r->cpu) continue;
        const float* f = (const float*)(r->cpu + off) + 20;
        for (int c = 0; c < 128; c++) { if (f[c] == 0.0f) z[c >> 6] |= 1ull << (c & 63); if (f[c] == 1.0f) o[c >> 6] |= 1ull << (c & 63); } }
    for (int i = 0; i < 4; i++) { *ph = (*ph ^ (uint32_t)(z[i] ^ z[i] >> 32)) * 16777619u; *ph = (*ph ^ (uint32_t)(o[i] ^ o[i] >> 32)) * 16777619u; }
    *ph = ((*ph ^ *un) * 16777619u ^ *wh) * 16777619u | 1;
}
static int prof_draw_begin(uint64_t hv, uint64_t hp)
{
    draw_log();
    /* SAMP_LOG=1: how each pixel shader's textures are filtered, once per kind */
    { static int on = -1; if (on < 0) on = getenv("SAMP_LOG") != NULL;
      static void (APIENTRY *gsf)(GLuint, GLenum, float*); static void (APIENTRY *gsi)(GLuint, GLenum, GLint*); static void (APIENTRY *gtl)(GLenum, GLint, GLenum, GLint*);
      if (on && !gsf) { gsf = (void*)gl_sym("glGetSamplerParameterfv"); gsi = (void*)gl_sym("glGetSamplerParameteriv"); gtl = (void*)gl_sym("glGetTexLevelParameteriv"); }
      if (on) for (int i = 0; i < S.pso->pr->m.nt; i++) { const TexRef* t = &S.pso->pr->m.t[i]; const GLuint sm = S.usmp[t->unit]; if (t->vs || !sm) continue;
          const Desc* d = S.pso->tb[i].param >= 0 ? (const Desc*)(uintptr_t)S.root[S.pso->tb[i].param].table + S.pso->tb[i].offs : NULL;
          float an = 0, bias = 0; GLint mn = 0, w = 0, h = 0, f = 0; gsf(sm, 0x84FE, &an); gsi(sm, GL_TEXTURE_MIN_FILTER, &mn); gsf(sm, GL_TEXTURE_LOD_BIAS, &bias);
          if (d && d->gl) { glActiveTexture(GL_TEXTURE0 + (GLenum)t->unit); S.active = (GLuint)t->unit; gtl(d->target, 0, GL_TEXTURE_WIDTH, &w); gtl(d->target, 0, GL_TEXTURE_HEIGHT, &h); gtl(d->target, 0, GL_TEXTURE_INTERNAL_FORMAT, &f); }
          static uint64_t seen[4096]; static int ns; const uint64_t k = hp * 31 + (uint64_t)t->unit * 7919 + (uint64_t)an * 104729 + (uint64_t)mn * 1299709 + (uint64_t)f * 15485863; int j = 0; while (j < ns && seen[j] != k) j++;
          if (j == ns && ns < 4096) { seen[ns++] = k; fprintf(stderr, "[samp] %016llx unit %d aniso %g min %04x bias %g %dx%d fmt %04x\n", (unsigned long long)hp, t->unit, an, mn, bias, w, h, f); } } }
    const int m = prof_init(); if (!m) return 0;
    if (m == 2) { pass_note(NULL); return 0; }
    if (!s_prof_on) return 0;
    uint64_t z[4], o[4]; uint32_t ph, un, wh; fpk_pat(z, o, &ph, &un, &wh);
    int i = 0;
    while (i < s_nprow && !(s_prow[i].ph == ph && s_prow[i].hv == hv && s_prow[i].hp == hp && s_prow[i].rt == S.fbo_rt[0] && s_prow[i].ds == S.fbo_ds)) i++;
    if (i == s_nprow) { if (i == 2048) return 0; PRow* p = &s_prow[s_nprow++]; memset(p, 0, sizeof *p); p->hv = hv; p->hp = hp; p->ph = ph; p->un = un; p->wh = wh; memcpy(p->z, z, 32); memcpy(p->o, o, 32); p->rt = S.fbo_rt[0]; p->ds = S.fbo_ds; p->n = S.fbo_n;
        tgt_name(p->rt, p->ds, p->n, p->f, &p->w, &p->h); }
    if (s_npq == s_cpq) { s_cpq = s_cpq ? s_cpq * 2 : 4096; s_pq = (PQ*)realloc(s_pq, sizeof(PQ) * (size_t)s_cpq); memset(s_pq + s_npq, 0, sizeof(PQ) * (size_t)(s_cpq - s_npq)); }
    PQ* q = &s_pq[s_npq++]; if (!q->q[0]) pGenQ(4, q->q);
    s_prow[i].ix += s_draw_n; q->row = i; pBegQ(0x82F4 /* FRAGMENT_SHADER_INVOCATIONS */, q->q[0]); pBegQ(GL_TIME_ELAPSED, q->q[1]); pBegQ(0x82F0 /* VERTEX_SHADER_INVOCATIONS */, q->q[2]); pBegQ(0x82F7 /* CLIPPING_OUTPUT_PRIMITIVES */, q->q[3]);
    return 1;
}
static void prof_draw_end(void) { pEndQ(0x82F4); pEndQ(GL_TIME_ELAPSED); pEndQ(0x82F0); pEndQ(0x82F7); }
static void prof_frame(void)
{
    const double t = (ms_now() - s_pt0) / 1e3;
    for (int i = 0; i < s_npq; i++) { GLuint64 a = 0, b = 0; pGetQ(s_pq[i].q[0], GL_QUERY_RESULT, &a); pGetQ(s_pq[i].q[1], GL_QUERY_RESULT, &b);
        PRow* p = &s_prow[s_pq[i].row]; p->px += a; p->ns += b; p->draws++; pGetQ(s_pq[i].q[2], GL_QUERY_RESULT, &a); pGetQ(s_pq[i].q[3], GL_QUERY_RESULT, &b); p->vs += a; p->tri += b; }
    s_npq = 0; if (s_prof_on) s_pframes++;
    const int on = t >= s_pfrom && t < s_pfrom + s_psecs;
    if (s_prof_on && !on && s_pframes) {
        unsigned long long px = 0, ns = 0; for (int i = 0; i < s_nprow; i++) { px += s_prow[i].px; ns += s_prow[i].ns; }
        fprintf(stderr, "[gpuprof] %d frames: %.2f Mpixels shaded, %.3f ms a frame\n", s_pframes, px / 1e6 / s_pframes, ns / 1e6 / s_pframes);
        for (int i = 0; i < s_nprow; i++) { const PRow* p = &s_prow[i];
            fprintf(stderr, "[gpuprof] %8.3f Mpx %7.3f ms %6.1f draws  %4dx%-4d %-14s rt%u ds%u  %016llx/%016llx vs %.0f tri %.0f ix %.0f\n", p->px / 1e6 / s_pframes, p->ns / 1e6 / s_pframes, (double)p->draws / s_pframes,
                    p->w, p->h, p->f, p->rt, p->ds, (unsigned long long)p->hv, (unsigned long long)p->hp, (double)p->vs / s_pframes, (double)p->tri / s_pframes, (double)p->ix / s_pframes);
            if (p->ph) fprintf(stderr, "[fpk] %.4f Mpx %016llx z %016llx %016llx o %016llx %016llx unorm %u size %ux%u\n", p->px / 1e6 / s_pframes, (unsigned long long)p->hp, (unsigned long long)p->z[0], (unsigned long long)p->z[1], (unsigned long long)p->o[0], (unsigned long long)p->o[1], p->un, p->wh & 65535, p->wh >> 16); }
        fflush(stderr);
    }
    s_prof_on = on;
}
/* GPU_PASS=<s>: one frame every so many seconds, each draw, clear and copy with a time stamp of its
 * own; read four frames later and logged by kind (shaders and targets), the dearest first. The times
 * add up to the frame; what the chip does side by side goes to whichever ends last. */
typedef struct { GLuint q; char what[10], f[40]; int w, h; unsigned ix; GLuint rt, ds; uint64_t hv, hp; } PSeg;
#define NSEG 4096
static PSeg* s_seg; static int s_nseg, s_seg_wait; static double s_seg_next; static GLuint s_seg_end;
static void pass_note(const char* what)
{
    if (!s_seg_on || s_nseg == NSEG) return;
    PSeg* p = &s_seg[s_nseg++]; if (!p->q) pGenQ(1, &p->q);
    snprintf(p->what, sizeof p->what, "%s", what ? what : "draw"); p->rt = S.fbo_rt[0]; p->ds = S.fbo_ds; p->ix = what && *what == 'c' && what[1] == 'l' ? 0 : s_draw_n;
    p->hv = what || !S.pso ? 0 : S.pso->pr->hv; p->hp = what || !S.pso ? 0 : S.pso->pr->hp;
    tgt_name(p->rt, p->ds, S.fbo_n, p->f, &p->w, &p->h); pCntQ(p->q, GL_TIMESTAMP);
}
static void pass_frame(void)
{
    const double t = (ms_now() - s_pt0) / 1e3;
    if (!s_seg) { s_seg = (PSeg*)calloc(NSEG, sizeof *s_seg); pGenQ(1, &s_seg_end); }
    if (s_seg_on) { pCntQ(s_seg_end, GL_TIMESTAMP); s_seg_on = 0; s_seg_wait = 4; }
    else if (s_seg_wait && !--s_seg_wait && s_nseg) {
        typedef struct { double ms; int n, at; unsigned ix; } Row; static Row r[NSEG]; int nr = 0; GLuint64 a = 0, b = 0, first = 0;
        for (int i = 0; i <= s_nseg; i++) {
            pGetQ(i < s_nseg ? s_seg[i].q : s_seg_end, GL_QUERY_RESULT, &b);
            if (!i) first = b;
            else { const PSeg* p = &s_seg[i - 1]; int k = 0;
                while (k < nr) { const PSeg* o = &s_seg[r[k].at]; if (o->hv == p->hv && o->hp == p->hp && o->rt == p->rt && o->ds == p->ds && !strcmp(o->what, p->what)) break; k++; }
                if (k == nr) r[nr++] = (Row){ 0, 0, i - 1, 0 };
                r[k].ms += b > a ? GPU_NS(b - a) / 1e6 : 0; r[k].n++; r[k].ix += p->ix; }
            a = b; }
        fprintf(stderr, "[gpupass] a frame of %.2f ms on the GPU, %d steps\n", GPU_NS(b - first) / 1e6, s_nseg);
        for (int c = 0; c < 28 && c < nr; c++) {
            int m = c; for (int k = c; k < nr; k++) if (r[k].ms > r[m].ms) m = k;
            const Row x = r[m]; r[m] = r[c]; r[c] = x; const PSeg* p = &s_seg[x.at];
            fprintf(stderr, "[gpupass] %7.3f ms %-7s %4d x %7u vertices %4dx%-4d %s rt%u %016llx/%016llx\n", x.ms, p->what, x.n, x.ix, p->w, p->h, p->f, p->rt, (unsigned long long)p->hv, (unsigned long long)p->hp); }
        s_nseg = 0; s_seg_next = t + s_psecs;
    }
    if (!s_seg_wait && !s_seg_on && t >= s_seg_next) { s_seg_on = 1; s_nseg = 0; }
}

/* Depth first saves the chip pixels and costs it vertices; which weighs more depends on the chip and the scene, the picture
 * is the same. So both are timed: 48 frames as ABBA (what drifts or comes every other frame cancels out), the median of
 * the twelve differences decides for the next 600 frames; four that agree by over a millisecond are enough, as half the
 * frames of a trial are the slow ones. Frames with little such scenery are left alone. A trial that a loading screen cut
 * short is due again soon, whatever the other one does: sharing one wait left depth first off for most of a level that
 * gains 5 ms a frame from it. The console starts with it on (gains there up to 5.5 ms, loses 1 at most).
 * The copies made for constants (spec_of) are timed the same way, in turn with it: they are on unless they cost time.
 * df_frame: a frame starts, which way? df_time: what frame `f` of the trial took. */
#define DF_TRIAL 48
#ifdef __SWITCH__
#define DF_FIRST 1
#else
#define DF_FIRST 0
#endif
static int s_df_at = -1, s_df_got, s_df_best = DF_FIRST, s_df_kind, s_sp_best = 1; static float s_df_ms[DF_TRIAL];
static unsigned s_df_frame, s_df_due[2], s_df_idle;   /* when each kind is to be timed (again); since when nothing is */
static void df_rest(int n) { s_df_at = -1; s_df_idle = s_df_frame; s_df_due[s_df_kind] = s_df_frame + (unsigned)n; }
static int df_log(void) { static int l = -1; if (l < 0) { const char* e = getenv("GPU_TIME"); if (!e) e = getenv("FPS_LOG"); l = e && *e != '0'; } return l; }
static void spec_stat(void)
{
    static int on = -1; static unsigned f, pg, sp, ns, dr; if (on < 0) on = getenv("SPEC_STAT") != NULL;
    if (!on || ++f % 120) return;
    fprintf(stderr, "[spec] a frame: %.0f draws, %.0f changes of program, %.0f draws with a copy, %.0f without\n", (S.draws - dr) / 120., (s_nprog - pg) / 120., (g_gl_spec - sp) / 120., (g_gl_nospec - ns) / 120.);
    pg = s_nprog; sp = g_gl_spec; ns = g_gl_nospec; dr = S.draws;
}
static int df_frame(void)         /* -> its number in the trial, or -1 */
{
    spec_stat();
    const int seen = s_df_kind ? s_sp_seen : s_df_seen, df = depth_first_on() && df_auto(), sp = sp_auto() && spec_load() > 0; s_df_seen = s_sp_seen = 0;
    if (!df && !sp) return -1;
    if (df) s_df_now = s_df_best;
    s_sp_now = s_sp_best;
    s_df_frame++;
    if (s_df_at < 0) {                                                                                            /* holding: is one due? */
        const int d0 = df && (int)(s_df_frame - s_df_due[0]) >= 0, d1 = sp && (int)(s_df_frame - s_df_due[1]) >= 0;
        if ((d0 || d1) && s_df_frame - s_df_idle > 8) {   /* the last one's times are all in */
            s_df_kind = !d0 ? 1 : !d1 ? 0 : (int)(s_df_due[1] - s_df_due[0]) < 0; s_df_at = s_df_got = 0; }   /* the one that waited longer */
        return -1; }
    if (seen < 20 && s_df_at < DF_TRIAL) { df_rest(30); return -1; }                                              /* nothing to gain here: look again soon */
    if (s_df_at < DF_TRIAL) { const int f = s_df_at++; *(s_df_kind ? &s_sp_now : &s_df_now) = (f & 3) == 1 || (f & 3) == 2; return f; }
    if (++s_df_at > DF_TRIAL + 8) df_rest(30);                                                                    /* the last times are on their way */
    return -1;
}
static void df_time(int f, double ms)
{
    if (f < 0 || s_df_at < 0) return;
    static float lie = -1e9f; if (lie < -1e8f) { const char* e = getenv("DEPTH_FIRST_LIE"); lie = e ? (float)atof(e) : 0.0f; }   /* a test: depth first takes this much longer */
    static float slie = -1e9f; if (slie < -1e8f) { const char* e = getenv("SPEC_LIE"); slie = e ? (float)atof(e) : 0.0f; }
    s_df_ms[f] = (float)ms + ((f & 3) == 1 || (f & 3) == 2 ? s_df_kind ? slie : lie : 0.0f); if (f != s_df_got) { s_df_got = -1000; return; }
    const int nq = ++s_df_got / 4; if (s_df_got & 3 || nq < 4) return;
    float d[DF_TRIAL / 4];
    for (int i = 0; i < nq; i++) { const float* m = s_df_ms + i * 4, v = (m[1] + m[2] - m[0] - m[3]) * 0.5f; int j = i; for (; j && d[j - 1] > v; j--) d[j] = d[j - 1]; d[j] = v; }
    const float v = (d[(nq - 1) / 2] + d[nq / 2]) * 0.5f;
    if (s_df_got < DF_TRIAL && !(d[0] > 1.0f || d[nq - 1] < -1.0f)) return;
    df_rest(600);
    if (s_df_kind) { s_sp_now = s_sp_best = v < (s_sp_best ? 0.3f : 0.0f); if (df_log()) fprintf(stderr, "[spec] %+.2f ms a frame on the GPU: %s\n", v, s_sp_best ? "on" : "off"); return; }
    s_df_best = v < (s_df_best ? 0.0f : -0.3f); s_df_now = s_df_best;
    if (df_log()) fprintf(stderr, "[depthfirst] %+.2f ms a frame on the GPU: %s (%u draws so far, %d frames timed)\n", v, s_df_best ? "on" : "off", g_gl_later, s_df_got);
}

/* GPU_TIME=1 (or FPS_LOG): every 10 s, how long the GPU worked on a frame (first command to last) and how long this thread waited
 * for it. A time is read three frames later, when it is there without a wait. */
static double s_gt_wait;
static void gpu_time(int end)
{
    static int on = -1; static GLuint q[4][2]; static int n, live[4], tr[4], cnt; static double sum, top, t0;
    if (on < 0) { on = df_log() || (depth_first_on() && df_auto()) || (sp_auto() && spec_load() > 0);
        if (on) { pGenQ = (PFNGLGENQUERIESPROC)gl_sym("glGenQueries"); pCntQ = (PFNGLQUERYCOUNTERPROC)gl_sym("glQueryCounter"); pGetQ = (PFNGLGETQUERYOBJECTUI64VPROC)gl_sym("glGetQueryObjectui64v");
            if (!pGenQ || !pCntQ || !pGetQ) on = 0; else pGenQ(8, q[0]); t0 = ms_now(); } }
    if (!on) return;
    const int k = n & 3;
    if (!end) {
        if (live[k] == 2) { GLuint64 a = 0, b = 0; pGetQ(q[k][0], GL_QUERY_RESULT, &a); pGetQ(q[k][1], GL_QUERY_RESULT, &b);
            const double m = b > a ? GPU_NS(b - a) / 1e6 : 0; df_time(tr[k], m); sum += m; if (m > top) top = m; cnt++; live[k] = 0; }
        if (live[k] != 1) { tr[k] = df_frame(); pCntQ(q[k][0], GL_TIMESTAMP); live[k] = 1; }
        const double t = ms_now();
        if (t - t0 >= 10000 && cnt) { if (df_log()) fprintf(stderr, "[gpu] %.1f ms a frame on the GPU (most %.1f), %.1f ms waited for it, %.1f ms a frame%c", sum / cnt, top, s_gt_wait / cnt, (t - t0) / cnt, 10);
            t0 = t; sum = top = s_gt_wait = 0; cnt = 0; }
    } else if (live[k] == 1) { pCntQ(q[k][1], GL_TIMESTAMP); live[k] = 2; n++; }
}

/* ---- queue, fence, swap chain, device ---------------------------------------------------------------------- */
/* Take in what the GPU has finished, waiting only for values up to `want` (0: for none). It must stop there: a wait for
 * the frame before that went on to the frame just queued left the GPU with nothing to do (44 ms of every third frame). */
static UINT64 fence_poll(Fence* f, UINT64 want)
{
    while (f->np) {
        GLenum r = glClientWaitSync(f->pend[0], GL_SYNC_FLUSH_COMMANDS_BIT, f->done < want ? 2000000000ull : 0);
        if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) break;
        glDeleteSync(f->pend[0]); f->done = f->pend_v[0]; f->np--;
        memmove(f->pend, f->pend + 1, sizeof(GLsync) * (size_t)f->np); memmove(f->pend_v, f->pend_v + 1, sizeof(UINT64) * (size_t)f->np);
    }
    return f->done;
}
static UINT64 fence_get(ID3D12Fence* f) { return fence_poll((Fence*)f, 0); }
static HRESULT fence_event(ID3D12Fence* s, UINT64 v, HANDLE ev) { Fence* f = (Fence*)s; const double t0 = ms_now(); for (int i = 0; i < 8 && f->done < v && f->np; i++) fence_poll(f, v); s_gt_wait += ms_now() - t0; SetEvent(ev); return 0; }
static ID3D12FenceVtbl s_fence_vt = { (void*)rel_free, SETNAME, fence_get, fence_event };
static HRESULT q_signal(ID3D12CommandQueue* q, ID3D12Fence* s, UINT64 v)
{
    (void)q; Fence* f = (Fence*)s;
    if (f->np == 16) fence_poll(f, f->pend_v[0]);
    if (f->np == 16) { glFinish(); f->done = f->pend_v[15]; for (int i = 0; i < 16; i++) glDeleteSync(f->pend[i]); f->np = 0; }
    f->pend_v[f->np] = v; f->pend[f->np++] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    return 0;
}
static void q_exec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) { (void)q; (void)n; (void)l; later_flush(); glFlush(); CB_REWRITTEN(); }
static ID3D12CommandQueueVtbl s_q_vt = { (void*)rel_free, SETNAME, q_signal, q_exec };
static HRESULT a_reset(ID3D12CommandAllocator* a) { (void)a; return 0; }
static const ID3D12CommandAllocatorVtbl s_a_vt = { (void*)rel_free, SETNAME, a_reset };

typedef struct { Obj o; Res* b[4]; UINT n, cur, fcur; int interval; } Swap;   /* fcur: as the renderer sees it (d3d12_gl_thread.h) */
static HRESULT sw_qi(IDXGISwapChain3* s, REFGLIID iid, void** out) { (void)iid; ((Obj*)s)->ref++; *out = s; return 0; }
static UINT sw_cur(IDXGISwapChain3* s) { return ((Swap*)s)->cur; }
static HRESULT sw_get(IDXGISwapChain3* s, UINT i, REFGLIID iid, void** out) { (void)iid; Res* r = ((Swap*)s)->b[i]; r->o.ref++; *out = r; return 0; }
/* FLASH=1 (costs up to 5 ms a frame on the console, and 1.9 s for each picture kept): does a large part of the picture turn black from one frame to the next? A small copy
 * of each picture is read back three frames later. Such a pair is kept (flash_<n>.bmp: before above, black below) and the
 * log says what was being tried in that frame. */
#define FW 320
#define FH 180
static void flash_look(GLuint from, UINT w, UINT h)
{
    static int on = -1; static GLuint tex, fb, pbo[3]; static unsigned n, kept; static struct { unsigned fr; int df, sp, kind, at; } st[3];
    static uint32_t *old, *now; static unsigned oldfr, last; static const void* map[3];
    if (on < 0) { const char* e = getenv("FLASH"); on = e && *e == '1'; }
    if (!on) return;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    if (!tex) {
        glGenTextures(1, &tex); edit_tex(GL_TEXTURE_2D, 0); edit_tex(GL_TEXTURE_2D, tex); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, FW, FH);
        glGenFramebuffers(1, &fb); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        glGenBuffers(3, pbo); for (int i = 0; i < 3; i++) { glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo[i]); glBufferStorage(GL_PIXEL_PACK_BUFFER, FW * FH * 4, NULL, GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT | GL_CLIENT_STORAGE_BIT);
            map[i] = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, FW * FH * 4, GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT); }
        old = calloc(FW * FH, 4); now = calloc(FW * FH, 4); }
    const unsigned k = n % 3; glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo[k]);
    const void* p = n >= 3 ? map[k] : NULL;   /* three frames old: the renderer has waited for that one */
    if (p) {
        memcpy(now, p, FW * FH * 4);
        unsigned gone = 0, dark = 0;
        for (int i = 0; i < FW * FH; i++) { const uint32_t a = old[i], b = now[i]; const unsigned x = (a & 255) + (a >> 8 & 255) + (a >> 16 & 255), y = (b & 255) + (b >> 8 & 255) + (b >> 16 & 255); dark += y < 24; gone += y < 24 && x > 90; }
        if (oldfr + 1 == st[k].fr && gone > FW * FH / 50) {
            const int all = dark > FW * FH * 9 / 10;
            fprintf(stderr, "[flash] frame %u: %.1f %% of the picture turned black%s; depth first %d, tailored %d, trial of %s at %d\n", st[k].fr, gone * 100. / (FW * FH), all ? " (all dark)" : "", st[k].df, st[k].sp, st[k].kind ? "tailored" : "depth first", st[k].at);
            if (!all && kept < 12 && (!kept || st[k].fr - last > 10)) {
                char nm[64]; snprintf(nm, sizeof nm, "flash_%u.bmp", st[k].fr); last = st[k].fr; kept++; FILE* f = fopen(nm, "wb");
                if (f) { uint8_t hd[54] = { 'B', 'M' }; const uint32_t v[] = { 54 + FW * FH * 8, 0, 54, 40, FW, FH * 2, 1 | 32 << 16 }; memcpy(hd + 2, v, sizeof v); fwrite(hd, 1, 54, f);
                    for (int t = 0; t < 2; t++) for (int y = FH - 1; y >= 0; y--) { uint32_t row[FW]; const uint32_t* q = (t ? old : now) + y * FW; for (int i = 0; i < FW; i++) row[i] = (q[i] & 0xFF00FF00u) | (q[i] & 255) << 16 | (q[i] >> 16 & 255); fwrite(row, 4, FW, f); }
                    fclose(f); } } }
        uint32_t* t = old; old = now; now = t; oldfr = st[k].fr; }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb);
    glBlitFramebuffer(0, 0, (GLint)w, (GLint)h, 0, 0, FW, FH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb); glReadPixels(0, 0, FW, FH, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    st[k].fr = g_gl_frames; st[k].df = s_df_now; st[k].sp = s_sp_now; st[k].kind = s_df_kind; st[k].at = s_df_at; n++;
}
static HRESULT sw_present(IDXGISwapChain3* s, UINT sync, UINT fl)
{
    (void)fl; Swap* w = (Swap*)s; Res* r = w->b[w->cur]; int cw, ch;
    later_flush();
    for (int i; (i = pend_of(r)) >= 0; s_pst.shown++) {   /* shown from where it still is */
#ifndef __SWITCH__
        if (lazy_mode() == 2) { const Res* f = s_pend[i].s; for (int k; (k = pend_of(f)) >= 0; ) f = s_pend[k].s; sh_check(r, f, "shown"); }
#endif
        r = s_pend[i].s; }
    { static int say = -1; static unsigned n; if (say < 0) say = getenv("COPY_STAT") != NULL; if (say && !(++n % 600)) { fprintf(stderr, "[copies] a frame: %.2f made, %.2f unread, %.2f traded, %.2f shown without\n", s_pst.made / 600.0, s_pst.unread / 600.0, s_pst.traded / 600.0, s_pst.shown / 600.0); memset(&s_pst, 0, sizeof s_pst); } }
    ctx_size(&cw, &ch); pass_note("present");
    { const GLuint from = fb_get(1, &r->gl, 0);   /* may bind it, so before the two binds */
      clear_scissor(0, NULL); for (GLuint i = 0; i < 4; i++) glColorMaski(i, 1, 1, 1, 1);
      flash_look(from, r->w, r->h);
      glBindFramebuffer(GL_READ_FRAMEBUFFER, from); }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    clear_scissor(0, NULL);
    for (GLuint i = 0; i < 4; i++) glColorMaski(i, 1, 1, 1, 1);
    S.pso_dirty = 1;
    if (cw > 0 && ch > 0)
        glBlitFramebuffer(0, 0, (GLint)r->w, (GLint)r->h, 0, ch, cw, 0, GL_COLOR_BUFFER_BIT, cw == (int)r->w && ch == (int)r->h ? GL_NEAREST : GL_LINEAR);
    gpu_time(1);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); S.fbo = 0;
    if (w->interval != (int)sync) { w->interval = (int)sync; ctx_interval((int)sync); }
    ctx_swap();
    if (prof_init() == 1) prof_frame(); else if (prof_init() == 2) pass_frame(); g_gl_frames++; hitch();
    w->cur = (w->cur + 1) % w->n;
    return 0;
}
static IDXGISwapChain3Vtbl s_sw_vt = { (void*)rel_free, SETNAME, sw_qi, sw_cur, sw_get, sw_present };
static HRESULT fac_qi(IDXGIFactory4* f, REFGLIID iid, void** out) { (void)f; (void)iid; *out = NULL; return E_NOINTERFACE; }
static HRESULT fac_swap(IDXGIFactory4* f, GLUnknown* q, HWND h, const DXGI_SWAP_CHAIN_DESC1* d, const void* fs, void* o, IDXGISwapChain1** out)
{
    (void)f; (void)q; (void)h; (void)fs; (void)o;
    Swap* s = (Swap*)obj_new(sizeof *s, &s_sw_vt); s->n = d->BufferCount > 4 ? 4 : d->BufferCount; s->interval = -1;
    D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_DEFAULT };
    D3D12_RESOURCE_DESC rd; memset(&rd, 0, sizeof rd);
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = d->Width; rd.Height = d->Height; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Format = d->Format;
    for (UINT i = 0; i < s->n; i++) if (FAILED(dev_CreateCommittedResource(NULL, &hp, 0, &rd, D3D12_RESOURCE_STATE_PRESENT, NULL, NULL, (void**)&s->b[i]))) return E_FAIL; else s->b[i]->shown = 1;
    *out = (IDXGISwapChain1*)s;
    return 0;
}
static HRESULT fac_assoc(IDXGIFactory4* f, HWND h, UINT fl) { (void)f; (void)h; (void)fl; return 0; }
static IDXGIFactory4Vtbl s_fac_vt = { (void*)rel_free, SETNAME, fac_qi, fac_swap, fac_assoc };
HRESULT CreateDXGIFactory1(REFGLIID iid, void** out) { (void)iid; *out = obj_new(sizeof(Obj), &s_fac_vt); return 0; }
HRESULT D3D12GetDebugInterface(REFGLIID iid, void** out) { (void)iid; *out = NULL; return E_NOINTERFACE; }

static HRESULT dev_qi(ID3D12Device* d, REFGLIID iid, void** out) { (void)d; (void)iid; *out = NULL; return E_NOINTERFACE; }
static HRESULT dev_queue(ID3D12Device* d, const D3D12_COMMAND_QUEUE_DESC* q, REFGLIID iid, void** out) { (void)d; (void)q; (void)iid; *out = obj_new(sizeof(Obj), &s_q_vt); return 0; }
static HRESULT dev_alloc(ID3D12Device* d, int t, REFGLIID iid, void** out) { (void)d; (void)t; (void)iid; *out = obj_new(sizeof(Obj), &s_a_vt); return 0; }
static HRESULT dev_list(ID3D12Device* d, UINT m, int t, ID3D12CommandAllocator* a, ID3D12PipelineState* p, REFGLIID iid, void** out)
{ (void)d; (void)m; (void)t; (void)a; (void)p; (void)iid; *out = obj_new(sizeof(Obj), &s_cl_vt); return 0; }
static HRESULT dev_fence(ID3D12Device* d, UINT64 v, int fl, REFGLIID iid, void** out)
{ (void)d; (void)fl; (void)iid; Fence* f = (Fence*)obj_new(sizeof *f, &s_fence_vt); f->done = v; *out = f; return 0; }
static HRESULT dev_removed(ID3D12Device* d) { (void)d; return 0; }
static ID3D12DeviceVtbl s_dev_vt = { (void*)rel_free, SETNAME, dev_qi, dev_queue, dev_alloc, dev_list, dev_CreateCommittedResource, dev_CreateDescriptorHeap,
    dev_GetInc, dev_fence, dev_CreateRootSignature, dev_CreatePSO, dev_CreateSRV, dev_CreateRTV, dev_CreateDSV, dev_CreateSampler, dev_removed };

#ifndef _WIN32
#define GLDBG_CALL
#else
#define GLDBG_CALL WINAPI
#endif
static void GLDBG_CALL on_debug(GLenum src, GLenum type, GLuint id, GLenum sev, GLsizei len, const GLchar* m, const void* u)
{
    (void)src; (void)len; (void)u; static int n;
    if (sev == GL_DEBUG_SEVERITY_NOTIFICATION || n > 200) return;
    n++; LOGE("debug type=0x%X id=%u sev=0x%X: %s", type, id, sev, m);
}

static HRESULT gl_device_now(HWND hwnd, ID3D12Device** out)
{
    *out = NULL;
    S.thread = pthread_self();
    if (!ctx_make(hwnd)) { LOGE("no OpenGL 4.3 context"); return E_FAIL; }
    int miss = 0;
#define F(T, N) if (!(gl##N = (PFNGL##T##PROC)gl_sym("gl" #N))) { LOGE("missing gl" #N); miss++; }
    GL_FUNCS(F)
#undef F
    fprintf(stderr, "[gl] %s | %s | %s\n", glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));
    if (miss) return E_FAIL;
    if (getenv("GL_DEBUG")) { glEnable(GL_DEBUG_OUTPUT); glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS); glDebugMessageCallback((GLDEBUGPROC)on_debug, NULL); }
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBlendColor(1, 1, 1, 1);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    S.active = -1; S.mode = GL_TRIANGLES; S.pso_dirty = S.vp_dirty = S.sc_dirty = S.sref_dirty = S.vb_dirty = 1;
    S.kring = res_buffer(4u << 20, D3D12_HEAP_TYPE_UPLOAD);
    if (!S.kring) return E_FAIL;
    glGenTextures(1, &S.null2d); edit_tex(GL_TEXTURE_2D, S.null2d);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
    static const uint8_t z[4]; glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, z);
    *out = (ID3D12Device*)obj_new(sizeof(Obj), &s_dev_vt);
    return 0;
}
#include "d3d12_gl_thread.h"
HRESULT d3d12_gl_create_device(HWND hwnd, ID3D12Device** out)
{
    const char* e = getenv("GL_THREAD");
    if ((!e || *e != '0') && gt_start(hwnd, out)) return T.made;
    return gl_device_now(hwnd, out);
}
#else
typedef int d3d12_gl_not_built;
#endif
