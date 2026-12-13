/* Queries. Order and merging of world, static props and entities: engine/enginetrace.cpp CEngineTrace::TraceRay,
 * ClipTraceToTrace, GetPointContents; world part: engine/cmodel.cpp CM_BoxTrace. */
#include "collision_internal.h"
#include <emmintrin.h>
#include <float.h>
#include <math.h>

/* Calls visit(user, item, h) for items whose box the sweep may touch before h->fraction, nearest nodes first.
 * Inlined with a constant `visit`, so there is no indirect call. Stops when visit returns false. */
typedef bool (*visit_fn)(const void *user, uint32_t item, const cl_ray *r, cl_hit *h);
static inline __attribute__((always_inline)) void
bvh_visit(const cl_bvh *b, const cl_ray *r, cl_hit *h, visit_fn visit, const void *user)
{
    if (!b->num_items)
        return;
    __m128 lo_off[3], hi_off[3], inv[3];
    for (int a = 0; a < 3; a++) {
        float s = cl_axis(&r->start, a), e = cl_axis(&r->ext, a) + CL_BROAD_EPSILON;
        lo_off[a] = _mm_set1_ps(s + e);
        hi_off[a] = _mm_set1_ps(s - e);
        inv[a] = _mm_set1_ps(cl_axis(&r->inv, a));
    }
    struct { int32_t node; float in; } stack[256];
    int top = 0;
    stack[top].node = 0;
    stack[top++].in = 0.0f;
    while (top) {
        top--;
        if (stack[top].in > h->fraction)
            continue;
        const cl_bvh_node *n = &b->nodes[stack[top].node];
        __m128 in = _mm_setzero_ps(), out = _mm_set1_ps(h->fraction);
        for (int a = 0; a < 3; a++) {
            __m128 t0 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(n->lo[a]), lo_off[a]), inv[a]);
            __m128 t1 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(n->hi[a]), hi_off[a]), inv[a]);
            in = _mm_max_ps(in, _mm_min_ps(t0, t1));
            out = _mm_min_ps(out, _mm_max_ps(t0, t1));
        }
        int mask = _mm_movemask_ps(_mm_cmple_ps(in, out));
        float t[4];
        _mm_storeu_ps(t, in);
        int base = top;
        for (int i = 0; i < 4; i++) {
            if (!(mask >> i & 1) || n->child[i] == CL_NO_CHILD)
                continue;
            if (n->child[i] < 0) {
                const uint32_t *it = b->items + ~n->child[i];
                for (uint32_t k = 0; k < n->count[i]; k++)
                    if (!visit(user, it[k], r, h))
                        return;
                continue;
            }
            int p = top++;
            while (p > base && stack[p - 1].in < t[i]) {
                stack[p] = stack[p - 1];
                p--;
            }
            stack[p].node = n->child[i];
            stack[p].in = t[i];
        }
    }
}

/* ---- world ---- */
static bool visit_world(const void *user, uint32_t item, const cl_ray *r, cl_hit *h)
{
    const nm_world *w = user;
    if (item >= w->num_world_brushes) {
        cl_clip_disp_cell(&w->disps, item - w->num_world_brushes, r, h);
        return true;
    }
    const cl_brush *b = &w->brushes.v[item];
    if (b->contents & r->mask)
        cl_clip_brush(&w->brushes, b, r, NM_HIT_WORLD, b->index, h);
    return !h->startsolid;
}

static bool visit_world_static(const void *user, uint32_t item, const cl_ray *r, cl_hit *h)
{
    const nm_world *w = user;
    if (item >= w->num_world_brushes) {
        if (!cl_test_disp_cell(&w->disps, item - w->num_world_brushes, r))
            return true;
        const cl_disp_cell *c = &w->disps.cells[item - w->num_world_brushes];
        h->startsolid = h->allsolid = true;
        h->fraction = 0.0f;
        h->contents = w->disps.v[c->disp].contents;
        h->kind = NM_HIT_DISPLACEMENT;
        h->index = c->disp;
        return false;
    }
    const cl_brush *b = &w->brushes.v[item];
    if (b->contents & r->mask)
        cl_test_brush(&w->brushes, b, r, NM_HIT_WORLD, b->index, h);
    return !h->startsolid;
}

/* CM_UnsweptBoxTrace: a box that only touches solid leafs (outside the map) is in solid. */
static bool touches_open_leaf(const nm_bsp *b, nm_vec3 c, nm_vec3 e, int32_t node)
{
    while (node >= 0) {
        const nm_bsp_plane *p = &b->planes[b->nodes[node].plane];
        float d = nm_dot(p->normal, c) - p->dist;
        float rad = fabsf(p->normal.x) * e.x + fabsf(p->normal.y) * e.y + fabsf(p->normal.z) * e.z;
        if (d >= rad)
            node = b->nodes[node].children[0];
        else if (d < -rad)
            node = b->nodes[node].children[1];
        else {
            if (touches_open_leaf(b, c, e, b->nodes[node].children[0]))
                return true;
            node = b->nodes[node].children[1];
        }
    }
    return !(b->leafs[-1 - node].contents & NM_CONTENTS_SOLID);
}

static void hit_inside(cl_hit *h)
{
    h->startsolid = h->allsolid = true;
    h->fraction = 0.0f;
    h->left = 1.0f;
    h->kind = NM_HIT_WORLD;
}

void cl_world_fast(const nm_world *w, const cl_ray *r, cl_hit *h)
{
    cl_hit_init(h);
    if (!r->swept) {
        bvh_visit(&w->world_bvh, r, h, visit_world_static, w);
        if (!h->startsolid && w->bsp && w->bsp->num_nodes &&
            !touches_open_leaf(w->bsp, r->start, nm_add(r->ext, nm_v3(1, 1, 1)), 0))
            hit_inside(h);
        return;
    }
    bvh_visit(&w->world_bvh, r, h, visit_world, w);
    if (!h->startsolid)
        return;
    if (w->bsp && w->bsp->num_nodes) {
        cl_world_bsp(w, r, h);
        return;
    }
    cl_hit_init(h);                  /* test world: one leaf, brushes in order */
    for (uint32_t i = 0; i < w->num_world_brushes && h->fraction != 0.0f; i++)
        if (w->brushes.v[i].contents & r->mask)
            cl_clip_brush(&w->brushes, &w->brushes.v[i], r, NM_HIT_WORLD, w->brushes.v[i].index, h);
}

static void bsp_leaf(const nm_world *w, int32_t leaf, const cl_ray *r, cl_hit *h)
{
    const nm_bsp *b = w->bsp;
    const nm_bsp_leaf *l = &b->leafs[leaf];
    for (uint32_t i = 0; i < l->num_leafbrushes; i++) {
        int32_t slot = w->brush_slot[b->leafbrushes[l->first_leafbrush + i]];
        if (slot < 0 || !(w->brushes.v[slot].contents & r->mask))
            continue;
        cl_clip_brush(&w->brushes, &w->brushes.v[slot], r, NM_HIT_WORLD, w->brushes.v[slot].index, h);
        if (h->fraction == 0.0f)
            return;
    }
    if (h->startsolid || !w->leaf_disps)
        return;
    for (uint32_t i = w->leaf_disp_first[leaf]; i < w->leaf_disp_first[leaf + 1] && h->fraction != 0.0f; i++) {
        const cl_disp *d = &w->disps.v[w->leaf_disps[i]];
        for (uint32_t c = 0; c < d->num_cells; c++)
            cl_clip_disp_cell(&w->disps, d->first_cell + c, r, h);
    }
}

static void bsp_sweep(const nm_world *w, int32_t node, float p1f, float p2f, nm_vec3 p1, nm_vec3 p2, const cl_ray *r,
                      cl_hit *h)
{
    if (h->fraction <= p1f)
        return;
    const nm_bsp *b = w->bsp;
    float t1, t2, off;
    for (;;) {
        if (node < 0) {
            bsp_leaf(w, -1 - node, r, h);
            return;
        }
        const nm_bsp_plane *p = &b->planes[b->nodes[node].plane];
        t1 = nm_dot(p->normal, p1) - p->dist;
        t2 = nm_dot(p->normal, p2) - p->dist;
        off = r->point ? 0.0f : fabsf(r->ext.x * p->normal.x) + fabsf(r->ext.y * p->normal.y) +
                                fabsf(r->ext.z * p->normal.z);
        if (t1 > off && t2 > off)
            node = b->nodes[node].children[0];
        else if (t1 < -off && t2 < -off)
            node = b->nodes[node].children[1];
        else
            break;
    }
    int side = t1 < t2;
    float in = 1.0f, out = 0.0f;     /* fractions where the far side starts and the near side ends */
    if (t1 != t2) {
        float inv = 1.0f / (t1 - t2), s = side ? -1.0f : 1.0f;
        out = (t1 - s * (off + CL_EPSILON)) * inv;
        in = (t1 + s * (off + CL_EPSILON)) * inv;
    }
    in = in < 0.0f ? 0.0f : in > 1.0f ? 1.0f : in;
    out = out < 0.0f ? 0.0f : out > 1.0f ? 1.0f : out;
    nm_vec3 d = nm_sub(p2, p1);
    bsp_sweep(w, b->nodes[node].children[side], p1f, p1f + (p2f - p1f) * in, p1, nm_add(p1, nm_scale(d, in)), r, h);
    bsp_sweep(w, b->nodes[node].children[side ^ 1], p1f + (p2f - p1f) * out, p2f, nm_add(p1, nm_scale(d, out)), p2, r, h);
}

void cl_world_bsp(const nm_world *w, const cl_ray *r, cl_hit *h)
{
    cl_hit_init(h);
    bsp_sweep(w, 0, 0.0f, 1.0f, r->start, r->end, r, h);
}

/* ---- static props and entities ---- */

/* ClipTraceToTrace: a trace that starts in solid replaces anything, and startsolid stays set from then on. */
static void merge_hit(cl_hit *into, const cl_hit *clip)
{
    if (!(clip->allsolid || clip->startsolid || clip->fraction < into->fraction))
        return;
    bool ss = into->startsolid;
    *into = *clip;
    into->startsolid |= ss;
}

static void clip_bounds(const cl_box *box, uint32_t contents, nm_hit kind, int32_t index, const cl_ray *r, cl_hit *h)
{
    int32_t flags[1][6] = { { 0 } };
    cl_brush b = { .box = *box, .contents = contents, .num_sides = 6, .is_box = true };
    cl_brushes bs = { .v = &b, .count = 1, .box_flags = flags };
    cl_hit c;
    cl_hit_init(&c);
    cl_clip_brush(&bs, &b, r, kind, index, &c);
    if (c.startsolid)
        c.fraction = 0.0f;           /* IntersectRayWithBox */
    merge_hit(h, &c);
}

static bool visit_prop(const void *user, uint32_t item, const cl_ray *r, cl_hit *h)
{
    const nm_world *w = user;
    if (item >= w->num_static_convexes) {
        uint32_t p = w->bbox_props[item - w->num_static_convexes];
        if (w->props[p].contents & r->mask)
            clip_bounds(&w->props[p].box, w->props[p].contents, NM_HIT_STATIC_PROP, (int32_t)p, r, h);
    } else {
        const cl_convex *c = &w->convexes.v[item];
        if ((c->contents & r->mask) && (w->props[c->owner].contents & r->mask))
            cl_clip_convex(w->convexes.planes, c, r, h);
    }
    return !h->allsolid;
}

static bool passes_filter(const cl_entity_def *d, uint32_t mask, uint32_t walk_thru)
{
    return !(d->walk_thru & (walk_thru | CL_ALWAYS_WALKABLE)) && d->solid != CL_SOLID_NONE && !d->volume_contents &&
           (!d->not_brush || (mask & NM_CONTENTS_MONSTER)) && (!d->translucent || (mask & NM_CONTENTS_WINDOW)) &&
           (!d->push || (mask & NM_CONTENTS_MOVEABLE));
}

/* Brush model traced in its own space. The box stays axis-aligned there, as in CM_TransformedBoxTrace. */
static void clip_entity_brushes(const nm_world *w, const cl_entity *e, const cl_ray *r, cl_hit *h)
{
    cl_ray l = *r;
    nm_vec3 delta = r->delta;
    if (e->rotated) {
        nm_vec3 o = nm_sub(nm_add(r->start, r->offset), e->def.origin);
        l.start = nm_sub(cl_irotate(e->m, o), r->offset);
        delta = cl_irotate(e->m, r->delta);
    } else {
        l.start = nm_sub(r->start, e->def.origin);
    }
    cl_ray_set_delta(&l, delta);
    for (uint32_t i = e->first_brush; i < e->first_brush + e->num_brushes && h->fraction != 0.0f; i++) {
        const cl_brush *b = &w->brushes.v[i];
        if (!(b->contents & r->mask))
            continue;
        if (r->swept)
            cl_clip_brush(&w->brushes, b, &l, NM_HIT_ENTITY, e->index, h);
        else
            cl_test_brush(&w->brushes, b, &l, NM_HIT_ENTITY, e->index, h);
    }
    if (h->left == 1.0f) {           /* CM_ComputeTraceEndpoints */
        h->startsolid = h->allsolid = true;
        h->fraction = 0.0f;
    }
    if (h->fraction != 1.0f && e->rotated)
        h->normal = cl_rotate(e->m, h->normal);
}

typedef struct ent_query { const nm_world *w; uint32_t walk_thru; } ent_query;
static bool visit_entity(const void *user, uint32_t item, const cl_ray *r, cl_hit *h)
{
    const ent_query *q = user;
    const cl_entity *e = &q->w->ents[item];
    if (!passes_filter(&e->def, r->mask, q->walk_thru))
        return true;
    if (e->def.solid == CL_SOLID_BBOX) {
        clip_bounds(&e->box, NM_CONTENTS_SOLID, NM_HIT_ENTITY, e->index, r, h);
        return !h->allsolid;
    }
    cl_hit c;
    cl_hit_init(&c);
    if (e->num_convexes && (!r->point || !e->num_brushes)) {
        for (uint32_t i = e->first_convex; i < e->first_convex + e->num_convexes && !c.allsolid; i++)
            if (q->w->convexes.v[i].contents & r->mask)
                cl_clip_convex(q->w->convexes.planes, &q->w->convexes.v[i], r, &c);
    } else {
        clip_entity_brushes(q->w, e, r, &c);
    }
    merge_hit(h, &c);
    return !h->allsolid;
}

static void fill_trace(const cl_ray *r, const cl_hit *h, nm_trace *t)
{
    nm_vec3 start = nm_add(r->start, r->offset);
    t->fraction = h->fraction;
    t->endpos = h->fraction == 1.0f ? nm_add(start, r->delta) : nm_add(start, nm_scale(r->delta, h->fraction));
    t->normal = h->normal;
    t->plane_dist = h->dist;
    t->contents = h->contents;
    t->surface_flags = h->surface_flags;
    t->startsolid = h->startsolid;
    t->allsolid = h->allsolid;
    t->hit = h->kind;
    t->index = h->index;
}

void nm_trace_box(const nm_world *w, nm_vec3 start, nm_vec3 end, nm_vec3 mins, nm_vec3 maxs, uint32_t mask,
                  uint32_t walk_thru, bool with_entities, nm_trace *out)
{
    cl_ray r;
    cl_ray_init(&r, start, end, mins, maxs, mask);
    cl_hit h;
    cl_world_fast(w, &r, &h);
    if (h.left == 1.0f) {
        h.startsolid = h.allsolid = true;
        h.fraction = 0.0f;
    }
    fill_trace(&r, &h, out);
    if (h.fraction == 1.0f && h.kind == NM_HIT_NONE)
        out->endpos = end;           /* no hit: the end exactly as asked, not start + delta */
    if (h.startsolid || (!w->static_bvh.num_items && !(with_entities && w->ent_bvh.num_items)))
        return;

    /* The rest only sees the part of the sweep before the world hit. */
    cl_ray s = r;
    if (h.fraction == 0.0f)
        cl_ray_set_delta(&s, nm_v3(0, 0, 0));
    else if (h.fraction != 1.0f)
        cl_ray_set_delta(&s, nm_sub(nm_add(r.start, nm_scale(r.delta, h.fraction)), r.start));
    else
        cl_ray_set_delta(&s, nm_sub(r.end, r.start));
    cl_hit c;
    cl_hit_init(&c);
    bvh_visit(&w->static_bvh, &s, &c, visit_prop, w);
    if (with_entities && !c.allsolid) {
        ent_query q = { w, walk_thru };
        bvh_visit(&w->ent_bvh, &s, &c, visit_entity, &q);
    }
    if (c.kind == NM_HIT_NONE) {
        if (h.fraction == 1.0f)
            out->endpos = end;
        return;
    }
    fill_trace(&s, &c, out);
    out->fraction = c.fraction * h.fraction;
}

/* ---- contents ---- */
typedef struct point_query { const nm_world *w; nm_vec3 p; uint32_t contents; } point_query;
static bool visit_point(const void *user, uint32_t item, const cl_ray *r, cl_hit *h)
{
    point_query *q = (point_query *)user;
    if (item < q->w->num_world_brushes && cl_point_in_brush(&q->w->brushes, &q->w->brushes.v[item], q->p))
        q->contents |= q->w->brushes.v[item].contents;
    return true;
}

uint32_t nm_point_contents(const nm_world *w, nm_vec3 p)
{
    cl_ray r;
    cl_hit h;
    nm_vec3 z = { 0, 0, 0 };
    cl_ray_init(&r, p, p, z, z, 0xffffffffu);
    cl_hit_init(&h);
    point_query q = { w, p, 0 };
    bvh_visit(&w->world_bvh, &r, &h, visit_point, &q);
    if (w->bsp && w->bsp->num_nodes)
        q.contents |= w->bsp->leafs[nm_bsp_point_leaf(w->bsp, p)].contents;
    if (q.contents & CL_CURRENTS)
        q.contents = NM_CONTENTS_WATER;
    if (q.contents == NM_CONTENTS_SOLID)
        return q.contents;
    bvh_visit(&w->static_bvh, &r, &h, visit_prop, w);
    if (h.startsolid)
        return NM_CONTENTS_SOLID;
    for (uint32_t i = 0; i < w->num_ents; i++) {
        const cl_entity *e = &w->ents[i];
        if (!e->def.volume_contents || p.x < e->box.lo.x || p.y < e->box.lo.y || p.z < e->box.lo.z ||
            p.x > e->box.hi.x || p.y > e->box.hi.y || p.z > e->box.hi.z)
            continue;
        nm_vec3 l = nm_sub(p, e->def.origin);
        if (e->rotated)
            l = cl_irotate(e->m, l);
        for (uint32_t k = e->first_brush; k < e->first_brush + e->num_brushes; k++)
            if (w->brushes.v[k].contents && cl_point_in_brush(&w->brushes, &w->brushes.v[k], l))
                return w->brushes.v[k].contents;
    }
    return q.contents;
}
