/* d3d12_gl_thread.h -- part of d3d12_gl.c: the GL calls on a thread of their own.
 *
 * D3D12 only promises that a list runs after it was submitted, in order, and that
 * memory it reads stays as it is until a fence says so; the renderer keeps to that.
 * So its calls are written down here and a second thread, which has the GL context,
 * makes them in the same order through the functions above. A new texture or pipeline
 * is handed out at once and gets its GL part in its turn (GL_ASK=1: waits for it, which
 * is up to a frame of work each); what gives back more (a mapped buffer) waits.
 *
 * One writer (the renderer's thread), one reader. The writer shows new work every
 * 64 calls (and wakes it for 32 KB of them), at a submission and before it waits. GL_THREAD=0: no thread, each call
 * is made where it is recorded.
 */
typedef struct { void (*run)(const void*); uint32_t size, pad; } Op;
#define RING (4u << 20)
static struct {
    uint8_t* mem; uint64_t put, get;               /* bytes ever shown to the reader, and done by it */
    uint64_t at; unsigned fresh;                   /* writer's own: end of the call being written, calls not shown */
    uint64_t want; Fence* wf;                      /* the writer waits for this fence value (0: no) */
    int asleep, waiting, ready; pthread_mutex_t m; pthread_cond_t work, back; pthread_t id;
    HWND win; ID3D12Device* dev; HRESULT made;
} T = { .m = PTHREAD_MUTEX_INITIALIZER, .work = PTHREAD_COND_INITIALIZER, .back = PTHREAD_COND_INITIALIZER };

/* ---- the writer's side ---- */
static void gt_show_more(uint64_t enough)
{
    T.fresh = 0;
    __atomic_store_n(&T.put, T.at, __ATOMIC_SEQ_CST);
    /* Waking the reader costs both of us: not for a handful of calls. */
    if (T.at - __atomic_load_n(&T.get, __ATOMIC_ACQUIRE) > enough && __atomic_load_n(&T.asleep, __ATOMIC_SEQ_CST)) { pthread_mutex_lock(&T.m); pthread_cond_signal(&T.work); pthread_mutex_unlock(&T.m); }
}
static void gt_show(void) { gt_show_more(0); }
/* Until the reader is past `upto`. */
static void gt_wait(uint64_t upto)
{
    gt_show();
    if (__atomic_load_n(&T.get, __ATOMIC_ACQUIRE) >= upto) return;
    pthread_mutex_lock(&T.m); __atomic_store_n(&T.waiting, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&T.get, __ATOMIC_SEQ_CST) < upto) pthread_cond_wait(&T.back, &T.m);
    __atomic_store_n(&T.waiting, 0, __ATOMIC_SEQ_CST); pthread_mutex_unlock(&T.m);
}
static void op_wrap(const void* p) { (void)p; }
static void* gt_put(void (*run)(const void*), size_t n)
{
    if (++T.fresh > 64) gt_show_more(32u << 10);
    const uint32_t sz = (uint32_t)((sizeof(Op) + n + 15) & ~(size_t)15);
    const uint32_t left = RING - (uint32_t)(T.at % RING), need = sz > left ? sz + left : sz;
    if (T.at + need - __atomic_load_n(&T.get, __ATOMIC_ACQUIRE) > RING) gt_wait(T.at + need - RING);
    if (sz > left) { Op* w = (Op*)(T.mem + T.at % RING); w->run = op_wrap; w->size = left; T.at += left; }
    Op* o = (Op*)(T.mem + T.at % RING); o->run = run; o->size = sz; T.at += sz;
    return o + 1;
}
static void gt_sync(void) { gt_wait(T.at); }

/* ---- the reader's side ---- */
static void gt_tell(void)
{
    if (!__atomic_load_n(&T.waiting, __ATOMIC_SEQ_CST)) return;
    pthread_mutex_lock(&T.m); pthread_cond_broadcast(&T.back); pthread_mutex_unlock(&T.m);
}
static void gt_fence(int block)
{
    const uint64_t v = __atomic_load_n(&T.want, __ATOMIC_ACQUIRE);
    if (!v) return;
    Fence* f = T.wf;
    if (!block) fence_poll(f, 0); else for (int i = 0; i < 8 && f->done < v && f->np; i++) fence_poll(f, v);
    /* A value nobody will signal is not waited for, as without the thread. */
    if (f->done >= v || block) { __atomic_store_n(&T.want, 0, __ATOMIC_SEQ_CST); gt_tell(); }
}
/* GL_THREAD_LOG=1: every 5 s, how this thread's time goes: at work, in the present, idle, waiting for the GPU. */
static double s_gl_t[4]; static int s_gl_on = -1, s_gl_k = 2; static double s_gl_last;
static void gl_mark(int k)
{
    static double t0; static unsigned f0;
    const double t = ms_now(); if (s_gl_last) { s_gl_t[s_gl_k] += t - s_gl_last; s_hc[s_gl_k] += t - s_gl_last; }
    s_gl_last = t; s_gl_k = k;
    if (!t0) { t0 = t; f0 = g_gl_frames; }
    if (t - t0 < 5000 || g_gl_frames == f0 || s_gl_on != 1) return;
    const double n = g_gl_frames - f0;
    fprintf(stderr, "[glthread] a frame %.1f ms: working %.1f, present %.1f, idle %.1f, GPU %.1f%c", (t - t0) / n, s_gl_t[0] / n, s_gl_t[1] / n, s_gl_t[2] / n, s_gl_t[3] / n, 10);
    memset(s_gl_t, 0, sizeof s_gl_t); t0 = t; f0 = g_gl_frames;
}
static void op_Present(const void*);
static inline void gt_log(const Op* o)
{
    if (s_gl_on < 0) s_gl_on = getenv("GL_THREAD_LOG") ? 1 : getenv("FPS_LOG") ? 2 : 0;   /* 2: for hitch() */
    if (!s_gl_on) return;
    const int k = o->run == op_Present; if (s_gl_k != k) gl_mark(k);
}
static void* gt_main(void* arg)
{
    (void)arg;
#ifdef __SWITCH__
    { extern void nx_thread_helper(int); extern void nx_thread_front(void); nx_thread_helper(0); nx_thread_front(); }
#endif
    T.made = gl_device_now(T.win, &T.dev);
    pthread_mutex_lock(&T.m); T.ready = 1; pthread_cond_broadcast(&T.back); pthread_mutex_unlock(&T.m);
    if (T.made) return NULL;
    uint64_t at = 0;
    for (;;) {
        const uint64_t end = __atomic_load_n(&T.put, __ATOMIC_ACQUIRE);
        for (unsigned n = 1; at < end; n++) {
            const Op* o = (const Op*)(T.mem + at % RING);
            gt_log(o); o->run(o + 1); at += o->size;
            if (!(n & 15) || at == end) { __atomic_store_n(&T.get, at, __ATOMIC_SEQ_CST); gt_tell(); gt_fence(0); }
        }
        if (__atomic_load_n(&T.put, __ATOMIC_SEQ_CST) != at) continue;
        if (__atomic_load_n(&T.want, __ATOMIC_SEQ_CST)) { if (s_gl_on > 0) gl_mark(3); gt_fence(1); continue; }
        if (s_gl_on > 0) gl_mark(2);
        pthread_mutex_lock(&T.m); __atomic_store_n(&T.asleep, 1, __ATOMIC_SEQ_CST);
        while (__atomic_load_n(&T.put, __ATOMIC_SEQ_CST) == at && !__atomic_load_n(&T.want, __ATOMIC_SEQ_CST)) pthread_cond_wait(&T.work, &T.m);
        __atomic_store_n(&T.asleep, 0, __ATOMIC_SEQ_CST); pthread_mutex_unlock(&T.m);
    }
}

/* ---- calls written down ---- */
#define DEF(name, fields, call) typedef struct { fields } A_##name; static void op_##name(const void* q) { const A_##name* a = (const A_##name*)q; (void)a; call; }
#define PUT(name) A_##name* a = (A_##name*)gt_put(op_##name, sizeof(A_##name))
DEF(Reset, ID3D12PipelineState* p;, cl_Reset(NULL, NULL, a->p))
static HRESULT t_Reset(CL* c, ID3D12CommandAllocator* al, ID3D12PipelineState* p) { (void)c; (void)al; PUT(Reset); a->p = p; return 0; }
DEF(Barrier, D3D12_RESOURCE_BARRIER b;, cl_Barrier(NULL, 1, &a->b))
static void t_Barrier(CL* c, UINT n, const D3D12_RESOURCE_BARRIER* b) { (void)c; for (UINT i = 0; i < n; i++) if (b[i].Type == D3D12_RESOURCE_BARRIER_TYPE_UAV) { PUT(Barrier); a->b = b[i]; } }
DEF(CopyResource, ID3D12Resource* d; ID3D12Resource* s;, cl_CopyResource(NULL, a->d, a->s))
static void t_CopyResource(CL* c, ID3D12Resource* d, ID3D12Resource* s) { (void)c; PUT(CopyResource); a->d = d; a->s = s; }
DEF(CopyRegion, D3D12_TEXTURE_COPY_LOCATION d; D3D12_TEXTURE_COPY_LOCATION s; UINT x; UINT y; UINT z; int hb; D3D12_BOX b;, cl_CopyTextureRegion(NULL, &a->d, a->x, a->y, a->z, &a->s, a->hb ? &a->b : NULL))
static void t_CopyRegion(CL* c, const D3D12_TEXTURE_COPY_LOCATION* d, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* s, const D3D12_BOX* b)
{
    (void)c; { PUT(CopyRegion); a->d = *d; a->s = *s; a->x = x; a->y = y; a->z = z; a->hb = b != NULL; if (b) a->b = *b; }
    /* A texture that did not fit the upload ring comes from a buffer of its own, and its next picture is written there whether
     * or not this one was taken: take it now. (The ring keeps each frame's part until the fence.) */
    const Res* r = (const Res*)s->pResource;
    if (r && r->buffer && r->size < (32u << 20)) gt_sync();
}
DEF(Targets, UINT n; BOOL range; int hz; D3D12_CPU_DESCRIPTOR_HANDLE h[4]; D3D12_CPU_DESCRIPTOR_HANDLE z;, cl_OMSetRenderTargets(NULL, a->n, a->h, a->range, a->hz ? &a->z : NULL))
static void t_Targets(CL* c, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* h, BOOL range, const D3D12_CPU_DESCRIPTOR_HANDLE* z)
{ (void)c; if (n > 4) n = 4; PUT(Targets); a->n = n; a->range = range; for (UINT i = 0; i < (range ? (n ? 1u : 0u) : n); i++) a->h[i] = h[i]; a->hz = z != NULL; if (z) a->z = *z; }
DEF(StencilRef, UINT r;, cl_OMSetStencilRef(NULL, a->r))
static void t_StencilRef(CL* c, UINT r) { (void)c; PUT(StencilRef); a->r = r; }
DEF(BlendFactor, float f[4];, cl_OMSetBlendFactor(NULL, a->f))
static void t_BlendFactor(CL* c, const float* f) { (void)c; PUT(BlendFactor); if (f) memcpy(a->f, f, sizeof a->f); else for (int i = 0; i < 4; i++) a->f[i] = 1.f; }
/* The callers pass one rectangle at most, and only the first was ever used. */
DEF(ClearRTV, D3D12_CPU_DESCRIPTOR_HANDLE h; float c[4]; UINT nr; D3D12_RECT r;, cl_ClearRTV(NULL, a->h, a->c, a->nr, a->nr ? &a->r : NULL))
static void t_ClearRTV(CL* c, D3D12_CPU_DESCRIPTOR_HANDLE h, const float* col, UINT nr, const D3D12_RECT* r)
{ (void)c; PUT(ClearRTV); a->h = h; memcpy(a->c, col, sizeof a->c); a->nr = r ? nr : 0; if (a->nr) a->r = *r; }
DEF(ClearDSV, D3D12_CPU_DESCRIPTOR_HANDLE h; int fl; float d; UINT8 s; UINT nr; D3D12_RECT r;, cl_ClearDSV(NULL, a->h, a->fl, a->d, a->s, a->nr, a->nr ? &a->r : NULL))
static void t_ClearDSV(CL* c, D3D12_CPU_DESCRIPTOR_HANDLE h, int fl, float d, UINT8 s, UINT nr, const D3D12_RECT* r)
{ (void)c; PUT(ClearDSV); a->h = h; a->fl = fl; a->d = d; a->s = s; a->nr = r ? nr : 0; if (a->nr) a->r = *r; }
DEF(Viewports, D3D12_VIEWPORT v;, cl_RSSetViewports(NULL, 1, &a->v))
static void t_Viewports(CL* c, UINT n, const D3D12_VIEWPORT* v) { (void)c; (void)n; PUT(Viewports); a->v = *v; }
DEF(Scissors, D3D12_RECT r;, cl_RSSetScissorRects(NULL, 1, &a->r))
static void t_Scissors(CL* c, UINT n, const D3D12_RECT* r) { (void)c; (void)n; PUT(Scissors); a->r = *r; }
DEF(SetRootSig, ID3D12RootSignature* r;, cl_SetRootSig(NULL, a->r))
static void t_SetRootSig(CL* c, ID3D12RootSignature* r) { (void)c; PUT(SetRootSig); a->r = r; }
DEF(SetPso, ID3D12PipelineState* p;, cl_SetPipelineState(NULL, a->p))
static void t_SetPso(CL* c, ID3D12PipelineState* p) { (void)c; PUT(SetPso); a->p = p; }
DEF(SetTable, UINT i; D3D12_GPU_DESCRIPTOR_HANDLE h;, cl_SetTable(NULL, a->i, a->h))
static void t_SetTable(CL* c, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE h) { (void)c; PUT(SetTable); a->i = i; a->h = h; }
DEF(SetCBV, UINT i; D3D12_GPU_VIRTUAL_ADDRESS v;, cl_SetCBV(NULL, a->i, a->v))
static void t_SetCBV(CL* c, UINT i, D3D12_GPU_VIRTUAL_ADDRESS v) { (void)c; PUT(SetCBV); a->i = i; a->v = v; }
DEF(SetConsts, UINT i; UINT n; UINT off; uint32_t k[];, cl_SetConstants(NULL, a->i, a->n, a->k, a->off))
static void t_SetConsts(CL* c, UINT i, UINT n, const void* p, UINT off)
{ (void)c; if (off + n > 32) return; A_SetConsts* a = (A_SetConsts*)gt_put(op_SetConsts, sizeof *a + n * 4u); a->i = i; a->n = n; a->off = off; memcpy(a->k, p, n * 4u); }
DEF(Topology, D3D12_PRIMITIVE_TOPOLOGY t;, cl_Topology(NULL, a->t))
static void t_Topology(CL* c, D3D12_PRIMITIVE_TOPOLOGY t) { (void)c; PUT(Topology); a->t = t; }
DEF(SetVB, UINT s; UINT n; D3D12_VERTEX_BUFFER_VIEW v[];, cl_SetVB(NULL, a->s, a->n, a->v))
static void t_SetVB(CL* c, UINT s, UINT n, const D3D12_VERTEX_BUFFER_VIEW* v)
{ (void)c; if (n > 16) n = 16; A_SetVB* a = (A_SetVB*)gt_put(op_SetVB, sizeof *a + n * sizeof *v); a->s = s; a->n = n; memcpy(a->v, v, n * sizeof *v); }
DEF(SetIB, D3D12_INDEX_BUFFER_VIEW v;, cl_SetIB(NULL, &a->v))
static void t_SetIB(CL* c, const D3D12_INDEX_BUFFER_VIEW* v) { (void)c; PUT(SetIB); a->v = *v; }
DEF(Draw, UINT n; UINT i; UINT f; UINT fi;, cl_Draw(NULL, a->n, a->i, a->f, a->fi))
static void t_Draw(CL* c, UINT n, UINT i, UINT f, UINT fi) { (void)c; PUT(Draw); a->n = n; a->i = i; a->f = f; a->fi = fi; }
DEF(DrawIndexed, UINT n; UINT i; UINT f; INT b; UINT fi;, cl_DrawIndexed(NULL, a->n, a->i, a->f, a->b, a->fi))
DEF(DrawRun, const RsxRunDraw* r; UINT n;, cl_DrawRun(a->r, a->n))
void d3d12_gl_draw_run(CL* c, const RsxRunDraw* r, UINT n) { (void)c; if (!T.dev) { cl_DrawRun(r, n); return; } PUT(DrawRun); a->r = r; a->n = n; }
static void t_DrawIndexed(CL* c, UINT n, UINT i, UINT f, INT b, UINT fi) { (void)c; PUT(DrawIndexed); a->n = n; a->i = i; a->f = f; a->b = b; a->fi = fi; }

/* Descriptors are read when a draw is made, so they are written in the same order. */
DEF(SRV, ID3D12Resource* r; D3D12_CPU_DESCRIPTOR_HANDLE h; D3D12_SHADER_RESOURCE_VIEW_DESC v;, dev_CreateSRV(NULL, a->r, &a->v, a->h))
static void t_SRV(ID3D12Device* d, ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* v, D3D12_CPU_DESCRIPTOR_HANDLE h) { (void)d; PUT(SRV); a->r = r; a->h = h; if (v) a->v = *v; }
DEF(RTV, ID3D12Resource* r; D3D12_CPU_DESCRIPTOR_HANDLE h;, dev_CreateRTV(NULL, a->r, NULL, a->h))
static void t_RTV(ID3D12Device* d, ID3D12Resource* r, const void* v, D3D12_CPU_DESCRIPTOR_HANDLE h) { (void)d; (void)v; PUT(RTV); a->r = r; a->h = h; }
DEF(DSV, ID3D12Resource* r; D3D12_CPU_DESCRIPTOR_HANDLE h;, dev_CreateDSV(NULL, a->r, NULL, a->h))
static void t_DSV(ID3D12Device* d, ID3D12Resource* r, const D3D12_DEPTH_STENCIL_VIEW_DESC* v, D3D12_CPU_DESCRIPTOR_HANDLE h) { (void)d; (void)v; PUT(DSV); a->r = r; a->h = h; }
DEF(Sampler, D3D12_SAMPLER_DESC s; D3D12_CPU_DESCRIPTOR_HANDLE h;, dev_CreateSampler(NULL, &a->s, a->h))
static void t_Sampler(ID3D12Device* d, const D3D12_SAMPLER_DESC* s, D3D12_CPU_DESCRIPTOR_HANDLE h) { (void)d; PUT(Sampler); a->s = *s; a->h = h; }

/* The last use of an object may still be ahead of the reader. */
DEF(Release, ULONG (*f)(void*); void* o;, a->f(a->o))
static ULONG t_release(void* f, void* o) { PUT(Release); a->f = (ULONG (*)(void*))f; a->o = o; return 0; }
static ULONG t_res_release(ID3D12Resource* o) { return t_release((void*)res_release, o); }
static ULONG t_heap_release(ID3D12DescriptorHeap* o) { return t_release((void*)heap_release, o); }
static ULONG t_pso_release(ID3D12PipelineState* o) { return t_release((void*)pso_release, o); }
static ULONG t_any_release(void* o) { return t_release((void*)rel_free, o); }

DEF(Signal, ID3D12Fence* f; UINT64 v;, q_signal(NULL, a->f, a->v))
static HRESULT t_Signal(ID3D12CommandQueue* q, ID3D12Fence* f, UINT64 v) { (void)q; { PUT(Signal); a->f = f; a->v = v; } gt_show(); return 0; }
DEF(Exec, int none;, q_exec(NULL, 0, NULL))
static void t_Exec(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) { (void)q; (void)n; (void)l; { PUT(Exec); a->none = 0; } gt_show(); }
static UINT64 t_fence_get(ID3D12Fence* f) { return __atomic_load_n(&((Fence*)f)->done, __ATOMIC_ACQUIRE); }
/* The reader looks at the fence between calls: the frame before is usually done long before it has made this one's. */
static HRESULT t_fence_event(ID3D12Fence* f, UINT64 v, HANDLE ev)
{
    gt_show();
    if (t_fence_get(f) < v) {
        const double t0 = ms_now();
        pthread_mutex_lock(&T.m); T.wf = (Fence*)f; __atomic_store_n(&T.waiting, 1, __ATOMIC_SEQ_CST); __atomic_store_n(&T.want, v, __ATOMIC_SEQ_CST);
        pthread_cond_signal(&T.work);
        while (__atomic_load_n(&T.want, __ATOMIC_SEQ_CST)) pthread_cond_wait(&T.back, &T.m);
        __atomic_store_n(&T.waiting, 0, __ATOMIC_SEQ_CST); pthread_mutex_unlock(&T.m);
        s_gt_wait += ms_now() - t0;
    }
    SetEvent(ev); return 0;
}
DEF(Present, IDXGISwapChain3* s; UINT sync; UINT fl;, sw_present(a->s, a->sync, a->fl))
static HRESULT t_Present(IDXGISwapChain3* s, UINT sync, UINT fl)
{ { PUT(Present); a->s = s; a->sync = sync; a->fl = fl; } Swap* w = (Swap*)s; w->fcur = (w->fcur + 1) % w->n; gt_show(); return 0; }
static UINT t_sw_cur(IDXGISwapChain3* s) { return ((Swap*)s)->fcur; }

/* ---- calls with an answer ---- */
#define ASK(name) A_##name v; A_##name* a = &v
#define ANSWER(name) do { *(A_##name**)gt_put(go_##name, sizeof(void*)) = a; gt_sync(); } while (0)
#define DEFQ(name, fields, call) typedef struct { HRESULT hr; fields } A_##name; static void go_##name(const void* q) { A_##name* a = *(A_##name* const*)q; a->hr = call; }
static int gt_ask(void) { static int on = -1; if (on < 0) { const char* e = getenv("GL_ASK"); on = e && *e == '1'; } return on; }
DEF(Storage, Res* r;, tex_storage(a->r))
DEFQ(Committed, const D3D12_HEAP_PROPERTIES* hp; const D3D12_RESOURCE_DESC* d; void** out;, dev_CreateCommittedResource(NULL, a->hp, 0, a->d, 0, NULL, NULL, a->out))
static HRESULT t_Committed(ID3D12Device* dv, const D3D12_HEAP_PROPERTIES* hp, int fl, const D3D12_RESOURCE_DESC* d, D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE* cv, REFGLIID iid, void** out)
{ (void)dv; (void)fl; (void)st; (void)cv; (void)iid;
  if (d->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER && !gt_ask()) {
      const HRESULT hr = dev_CreateCommittedResource(NULL, NULL, 0, d, 0, NULL, NULL, out); if (hr) return hr;
      PUT(Storage); a->r = (Res*)*out; return 0; }
  ASK(Committed); a->hp = hp; a->d = d; a->out = out; ANSWER(Committed); return a->hr; }
DEFQ(RootSig, UINT m; const void* p; SIZE_T n; void** out;, dev_CreateRootSignature(NULL, a->m, a->p, a->n, NULL, a->out))
static HRESULT t_RootSig(ID3D12Device* dv, UINT m, const void* p, SIZE_T n, REFGLIID iid, void** out) { (void)dv; (void)iid; ASK(RootSig); a->m = m; a->p = p; a->n = n; a->out = out; ANSWER(RootSig); return a->hr; }
typedef struct { Pso* p; D3D12_GRAPHICS_PIPELINE_STATE_DESC d; } PsoAsk;
static void pso_asked(PsoAsk* k) { if (!pso_fill(k->p, &k->d)) k->p->pr = NULL; free(k); }
DEF(PsoFill, PsoAsk* k;, pso_asked(a->k))
DEFQ(Pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d; void** out;, dev_CreatePSO(NULL, a->d, NULL, a->out))
static HRESULT t_Pso(ID3D12Device* dv, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, REFGLIID iid, void** out) {
    (void)dv; (void)iid; static int first = 1;   /* the first one prepares every known program: waited for, as ever */
    if (!first && !gt_ask()) {
        const UINT ne = d->InputLayout.NumElements; const size_t nv = d->VS.BytecodeLength, np = d->PS.BytecodeLength;
        Pso* p = (Pso*)obj_new(sizeof *p, &s_pso_vt); PsoAsk* k = (PsoAsk*)malloc(sizeof *k + ne * sizeof(D3D12_INPUT_ELEMENT_DESC) + nv + np + 2);
        if (!p || !k) { free(p); free(k); return E_FAIL; }
        D3D12_INPUT_ELEMENT_DESC* il = (D3D12_INPUT_ELEMENT_DESC*)(k + 1); char *v = (char*)(il + ne), *f = v + nv + 1;
        if (ne) memcpy(il, d->InputLayout.pInputElementDescs, ne * sizeof *il);   /* their names are constants */
        memcpy(v, d->VS.pShaderBytecode, nv); v[nv] = 0; if (np) memcpy(f, d->PS.pShaderBytecode, np); f[np] = 0;
        k->p = p; k->d = *d; k->d.InputLayout.pInputElementDescs = il; k->d.VS.pShaderBytecode = v; if (d->PS.pShaderBytecode) k->d.PS.pShaderBytecode = f;
        PUT(PsoFill); a->k = k; *out = p; return 0;
    }
    first = 0; ASK(Pso); a->d = d; a->out = out; ANSWER(Pso); return a->hr; }
DEFQ(SwapChain, const DXGI_SWAP_CHAIN_DESC1* d; IDXGISwapChain1** out;, fac_swap(NULL, NULL, NULL, a->d, NULL, NULL, a->out))
static HRESULT t_SwapChain(IDXGIFactory4* f, GLUnknown* q, HWND h, const DXGI_SWAP_CHAIN_DESC1* d, const void* fs, void* o, IDXGISwapChain1** out)
{ (void)f; (void)q; (void)h; (void)fs; (void)o; ASK(SwapChain); a->d = d; a->out = out; ANSWER(SwapChain); return a->hr; }

/* From here on objects answer through the calls above. */
static int gt_start(HWND hwnd, ID3D12Device** out)
{
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 4u << 20);   /* shaders are compiled there */
    T.win = hwnd;
    if (!(T.mem = (uint8_t*)malloc(RING)) || pthread_create(&T.id, &at, gt_main, NULL)) { LOGE("no thread for GL"); return 0; }
    pthread_mutex_lock(&T.m); while (!T.ready) pthread_cond_wait(&T.back, &T.m); pthread_mutex_unlock(&T.m);
    *out = T.dev;
    if (T.made) return 1;
    s_res_vt = (ID3D12ResourceVtbl){ t_res_release, SETNAME, res_map, res_unmap, res_va };
    s_heap_vt = (ID3D12DescriptorHeapVtbl){ t_heap_release, SETNAME, heap_cpu, heap_gpu };
    s_pso_vt = (ID3D12PipelineStateVtbl){ t_pso_release, SETNAME };
    s_rs_vt = (ID3D12RootSignatureVtbl){ (void*)t_any_release, SETNAME };
    s_cl_vt = (ID3D12GraphicsCommandListVtbl){ (void*)t_any_release, SETNAME, cl_Close, t_Reset, t_Barrier, t_CopyResource, t_CopyRegion,
        t_Targets, t_StencilRef, t_BlendFactor, t_ClearRTV, t_ClearDSV, t_Viewports, t_Scissors, t_SetRootSig,
        t_SetPso, cl_SetDescriptorHeaps, t_SetTable, t_SetCBV, t_SetConsts, t_Topology, t_SetVB, t_SetIB, t_Draw, t_DrawIndexed };
    s_fence_vt = (ID3D12FenceVtbl){ (void*)t_any_release, SETNAME, t_fence_get, t_fence_event };
    s_q_vt = (ID3D12CommandQueueVtbl){ (void*)t_any_release, SETNAME, t_Signal, t_Exec };
    s_sw_vt = (IDXGISwapChain3Vtbl){ (void*)t_any_release, SETNAME, sw_qi, t_sw_cur, sw_get, t_Present };
    s_fac_vt.CreateSwapChainForHwnd = t_SwapChain;
    s_dev_vt.CreateCommittedResource = t_Committed; s_dev_vt.CreateRootSignature = t_RootSig; s_dev_vt.CreateGraphicsPipelineState = t_Pso;
    s_dev_vt.CreateShaderResourceView = t_SRV; s_dev_vt.CreateRenderTargetView = t_RTV; s_dev_vt.CreateDepthStencilView = t_DSV; s_dev_vt.CreateSampler = t_Sampler;
    fprintf(stderr, "[gl] the GL calls have a thread of their own\n");
    return 1;
}
