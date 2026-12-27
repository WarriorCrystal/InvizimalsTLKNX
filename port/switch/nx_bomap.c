/* nx_bomap.c: libdrm_nouveau's table from a buffer to its place in the command
 * list being built, in place of its bomap.c. The original has 31 buckets; Story
 * has thousands of buffers, and walking the chains was a tenth of the graphics
 * thread. The table hangs off the client's first bucket, whose struct (and the
 * rest of the library) stays as it is. */
#include <stdlib.h>
#include <string.h>
#include "private.h"

#define BITS 13
typedef struct Ent { struct Ent* next; struct drm_nouveau_gem_pushbuf_bo* kref; struct nouveau_pushbuf* push; uint32_t handle; } Ent;
typedef struct { Ent* b[1u << BITS]; Ent* free_; } Map;

static Map* map_of(struct nouveau_client* c) { return (Map*)(void*)nouveau_client(c)->bomap.buckets[0]; }
static inline uint32_t slot(uint32_t h) { return (h * 2654435761u) >> (32 - BITS); }
static inline Ent* find(Map* m, uint32_t h)
{
    if (!m) return NULL;
    Ent* e = m->b[slot(h)]; while (e && e->handle != h) e = e->next;
    return e;
}
void cli_map_free(struct nouveau_client* c)
{
    Map* m = map_of(c); if (!m) return;
    for (uint32_t i = 0; i < 1u << BITS; i++) for (Ent *e = m->b[i], *n; e; e = n) { n = e->next; free(e); }
    for (Ent *e = m->free_, *n; e; e = n) { n = e->next; free(e); }
    free(m); nouveau_client(c)->bomap.buckets[0] = NULL;
}
struct drm_nouveau_gem_pushbuf_bo* cli_kref_get(struct nouveau_client* c, struct nouveau_bo* bo)
{ const Ent* e = find(map_of(c), bo->handle); return e ? e->kref : NULL; }
struct nouveau_pushbuf* cli_push_get(struct nouveau_client* c, struct nouveau_bo* bo)
{ const Ent* e = find(map_of(c), bo->handle); return e ? e->push : NULL; }
void cli_kref_set(struct nouveau_client* c, struct nouveau_bo* bo, struct drm_nouveau_gem_pushbuf_bo* kref, struct nouveau_pushbuf* push)
{
    Map* m = map_of(c); const uint32_t h = bo->handle;
    if (!kref && !push) {                       /* forget it */
        if (!m) return;
        for (Ent** p = &m->b[slot(h)]; *p; p = &(*p)->next) if ((*p)->handle == h) { Ent* e = *p; *p = e->next; e->next = m->free_; m->free_ = e; return; }
        return;
    }
    if (!m) { m = (Map*)calloc(1, sizeof *m); if (!m) return; nouveau_client(c)->bomap.buckets[0] = (struct nouveau_client_bo_map_entry*)(void*)m; }
    Ent* e = find(m, h);
    if (!e) {
        if ((e = m->free_)) m->free_ = e->next; else if (!(e = (Ent*)malloc(sizeof *e))) return;
        e->handle = h; e->next = m->b[slot(h)]; m->b[slot(h)] = e;
    }
    e->kref = kref; e->push = push;
}
