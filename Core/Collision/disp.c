/* Displacement surfaces: one-sided triangles tested two at a time.
 * Reference: public/dispcoll_common.cpp (AABBTree_SweepAABB, AABBTree_Ray, AABBTree_IntersectAABB), builddisp.cpp
 * (GenerateCollisionSurface), collisionutils.cpp (IntersectRayWithTriangle, IsBoxIntersectingTriangle). */
#include "collision_internal.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>

#define NO_HULL 0x4                  /* CCoreDispInfo::SURF_NOHULL_COLL */
#define NO_RAY  0x8                  /* CCoreDispInfo::SURF_NORAY_COLL */
#define INVALID_FRACTION (-99999.9f)

void cl_disps_free(cl_disps *ds)
{
    free(ds->v);
    free(ds->cells);
    free(ds->tris);
    *ds = (cl_disps){ 0 };
}

/* Plane through an edge and parallel to axis `x`, facing away from the triangle. */
static void edge_plane(float out[3], int x, nm_vec3 edge, nm_vec3 on, nm_vec3 off)
{
    int i = (x + 1) % 3, j = (x + 2) % 3;
    /* edge x axis, kept to its two non-zero components in (i, j) order */
    float a = cl_axis(&edge, j), b = -cl_axis(&edge, i);
    float l = sqrtf(a * a + b * b + 1e-10f);
    a /= l;
    b /= l;
    if (a == 0.0f || b == 0.0f) {    /* parallel to an axis plane, which is tested anyway */
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    float d = a * cl_axis(&on, i) + b * cl_axis(&on, j);
    float o = a * cl_axis(&off, i) + b * cl_axis(&off, j);
    bool flip = !(fabsf(o - d) < CL_EPSILON) && o > d;
    out[0] = flip ? -a : a;
    out[1] = flip ? -b : b;
    out[2] = flip ? -d : d;
}

static void build_tri(cl_disp_tri *t)
{
    const nm_vec3 *v = t->v;
    nm_vec3 n = nm_cross(nm_sub(v[2], v[0]), nm_sub(v[1], v[0]));
    float l = sqrtf(nm_dot(n, n) + 1e-10f);
    t->plane.n = nm_v3(n.x / l, n.y / l, n.z / l);
    t->plane.d = nm_dot(t->plane.n, v[0]);
    t->lo = cl_min(cl_min(v[0], v[1]), v[2]);
    t->hi = cl_max(cl_max(v[0], v[1]), v[2]);
    for (int e = 0; e < 3; e++)
        for (int x = 0; x < 3; x++)
            edge_plane(t->edge[x * 3 + e], x, nm_sub(v[(e + 1) % 3], v[e]), v[e], v[(e + 2) % 3]);
}

nm_status cl_disps_build(const nm_bsp *bsp, cl_disps *ds)
{
    uint32_t tris = 0;
    for (uint32_t i = 0; i < bsp->num_disps; i++)
        tris += 2u << (2 * bsp->disps[i].power);
    if (!tris)
        return NM_OK;
    ds->count = bsp->num_disps;
    ds->num_tris = tris;
    ds->num_cells = tris / 2;
    ds->v = calloc(ds->count, sizeof *ds->v);
    ds->cells = malloc(ds->num_cells * sizeof *ds->cells);
    ds->tris = malloc(tris * sizeof *ds->tris);
    if (!ds->v || !ds->cells || !ds->tris)
        return NM_ERR_MEMORY;
    uint32_t cell = 0;
    for (uint32_t i = 0; i < ds->count; i++) {
        const nm_bsp_disp *d = &bsp->disps[i];
        const nm_vec3 *v = bsp->disp_verts + d->first_vert;
        uint32_t side = 1u << d->power, w = side + 1;
        cl_disp *o = &ds->v[i];
        *o = (cl_disp){ CL_EMPTY_BOX, d->contents, d->surface_flags, d->flags & 0x7fffffff, cell, side * side };
        for (uint32_t y = 0; y < side; y++)
            for (uint32_t x = 0; x < side; x++, cell++) {
                uint32_t n = y * w + x;
                uint32_t even[6] = { n, n + w, n + w + 1, n, n + w + 1, n + 1 };
                uint32_t odd[6] = { n, n + w, n + 1, n + 1, n + w, n + w + 1 };
                const uint32_t *ix = n & 1 ? odd : even;
                cl_disp_cell *c = &ds->cells[cell];
                *c = (cl_disp_cell){ CL_EMPTY_BOX, cell * 2, (int32_t)i };
                for (int t = 0; t < 2; t++) {
                    cl_disp_tri *tr = &ds->tris[c->tri + t];
                    for (int k = 0; k < 3; k++) {
                        tr->v[k] = v[ix[t * 3 + k]];
                        cl_box_add(&c->box, tr->v[k]);
                        cl_box_add(&o->box, tr->v[k]);
                    }
                    build_tri(tr);
                }
            }
        o->box.lo = nm_sub(o->box.lo, nm_v3(1, 1, 1));
        o->box.hi = nm_add(o->box.hi, nm_v3(1, 1, 1));
    }
    return NM_OK;
}

typedef struct span { float start, end; nm_vec3 n; float d; } span;

/* Clips the sweep's inside interval by one plane; s and e are the signed distances at both ends. */
static inline bool clip_span(span *sp, float s, float e, float nx, float ny, float nz, float d)
{
    if (s > 0.0f && e > 0.0f)
        return false;
    if (s < 0.0f && e < 0.0f)
        return true;
    float denom = s - e;
    if (s >= 0.0f && e <= 0.0f) {
        float t = denom != 0.0f ? (s - CL_EPSILON) / denom : 0.0f;
        if (t > sp->start) {
            sp->start = t;
            sp->n = nm_v3(nx, ny, nz);
            sp->d = d;
        }
    } else {
        float t = denom != 0.0f ? (s + CL_EPSILON) / denom : 0.0f;
        if (t < sp->end)
            sp->end = t;
    }
    return true;
}

/* Returns the fraction, or 2 when the sweep misses the triangle or only leaves through its front. */
static float sweep_tri(const cl_disp_tri *t, const cl_ray *r, nm_vec3 *normal, float *dist)
{
    if (nm_dot(t->plane.n, r->delta) > CL_EPSILON)
        return 2.0f;
    span sp = { INVALID_FRACTION, 1.0f, { 0, 0, 0 }, 0 };
    const float *lo = &t->lo.x, *hi = &t->hi.x, *st = &r->start.x, *ex = &r->ext.x, *de = &r->delta.x;
    for (int i = 2; i >= 0; i--) {
        float n[3] = { 0, 0, 0 };
        n[i] = -1.0f;
        float s = (lo[i] - ex[i]) - st[i];
        if (!clip_span(&sp, s, s - de[i], n[0], n[1], n[2], lo[i]))
            return 2.0f;
        n[i] = 1.0f;
        s = st[i] - (hi[i] + ex[i]);
        if (!clip_span(&sp, s, s + de[i], n[0], n[1], n[2], hi[i]))
            return 2.0f;
    }
    for (int x = 0; x < 3; x++) {
        int i = (x + 1) % 3, j = (x + 2) % 3;
        for (int e = 0; e < 3; e++) {
            const float *p = t->edge[x * 3 + e];
            if (p[0] == 0.0f)
                continue;
            float near = p[0] * (p[0] < 0.0f ? ex[i] : -ex[i]) + p[1] * (p[1] < 0.0f ? ex[j] : -ex[j]);
            float d = p[2] - near;
            float n[3] = { 0, 0, 0 };
            n[i] = p[0];
            n[j] = p[1];
            if (!clip_span(&sp, p[0] * st[i] + p[1] * st[j] - d, p[0] * (st[i] + de[i]) + p[1] * (st[j] + de[j]) - d,
                           n[0], n[1], n[2], p[2]))
                return 2.0f;
        }
    }
    nm_vec3 pn = t->plane.n;
    nm_vec3 near = nm_v3(pn.x < 0 ? ex[0] : -ex[0], pn.y < 0 ? ex[1] : -ex[1], pn.z < 0 ? ex[2] : -ex[2]);
    float d = t->plane.d - nm_dot(pn, near);
    if (!clip_span(&sp, nm_dot(pn, r->start) - d, nm_dot(pn, r->end) - d, pn.x, pn.y, pn.z, t->plane.d))
        return 2.0f;
    if (!(sp.start < sp.end || fabsf(sp.start - sp.end) < 0.001f) || sp.start == INVALID_FRACTION)
        return 2.0f;
    *normal = sp.n;
    *dist = sp.d;
    return sp.start;                 /* may be negative: compared first, clamped after */
}

static float ray_tri(const cl_disp_tri *t, const cl_ray *r)
{
    nm_vec3 e1 = nm_sub(t->v[2], t->v[0]), e2 = nm_sub(t->v[1], t->v[0]);
    if (nm_dot(nm_cross(e1, e2), r->delta) >= 0.0f)
        return 2.0f;
    nm_vec3 p = nm_cross(r->delta, e2);
    float denom = nm_dot(p, e1);
    if (fabsf(denom) < 1e-6f)
        return 2.0f;
    denom = 1.0f / denom;
    nm_vec3 org = nm_sub(r->start, t->v[0]);
    float u = nm_dot(p, org) * denom;
    if (u < 0.0f || u > 1.0f)
        return 2.0f;
    nm_vec3 q = nm_cross(org, e1);
    float v = nm_dot(q, r->delta) * denom;
    if (v < 0.0f || v + u > 1.0f)
        return 2.0f;
    float f = nm_dot(q, e2) * denom, slack = 1e-3f;
    if (f < -slack || f > 1.0f + slack)
        return 2.0f;
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

void cl_clip_disp_cell(const cl_disps *ds, uint32_t cell, const cl_ray *r, cl_hit *h)
{
    const cl_disp_cell *c = &ds->cells[cell];
    const cl_disp *dp = &ds->v[c->disp];
    if (!(dp->contents & r->mask))
        return;
    if (r->point ? (dp->flags & NO_RAY) || !(dp->contents & CL_WINDOW_OR_OPAQUE) : dp->flags & NO_HULL)
        return;
    float in = 0.0f, out = 1.0f;
    for (int i = 0; i < 3; i++) {
        float e = cl_axis(&r->ext, i) + CL_EPSILON, s = cl_axis(&r->start, i), inv = cl_axis(&r->inv, i);
        float a = ((cl_axis(&c->box.lo, i) - s) - e) * inv, b = ((cl_axis(&c->box.hi, i) - s) + e) * inv;
        float near = a < b ? a : b, far = a < b ? b : a;
        if (near > in) in = near;
        if (far < out) out = far;
    }
    if (!(in <= out))
        return;
    for (int i = 0; i < 2; i++) {
        const cl_disp_tri *t = &ds->tris[c->tri + i];
        nm_vec3 n = t->plane.n;
        float d = t->plane.d, f = r->point ? ray_tri(t, r) : sweep_tri(t, r, &n, &d);
        if (f > h->fraction)
            continue;
        if (f < 0.0f)
            f = 0.0f;
        int32_t sub = (int32_t)(c->tri + i);
        if (f == h->fraction && (h->kind != NM_HIT_DISPLACEMENT || sub > h->sub || f == 1.0f))
            continue;
        h->fraction = f;
        h->normal = n;
        h->dist = d;
        h->contents = dp->contents;
        h->surface_flags = 0;        /* the engine reports "**displacement**" with no flags */
        h->kind = NM_HIT_DISPLACEMENT;
        h->index = c->disp;
        h->sub = sub;
    }
}

/* Separating axis: edge x axis, the two points not on one line with the edge, box half sizes. */
static bool separated(float a, float b, float pi, float pj, float qi, float qj, float ei, float ej)
{
    float p = a * pi + b * pj, q = a * qi + b * qj, rad = fabsf(a) * ei + fabsf(b) * ej;
    float lo = p < q ? p : q, hi = p < q ? q : p;
    return lo > rad || hi < -rad;
}

bool cl_test_disp_cell(const cl_disps *ds, uint32_t cell, const cl_ray *r)
{
    const cl_disp_cell *c = &ds->cells[cell];
    const cl_disp *dp = &ds->v[c->disp];
    if (r->point || !(dp->contents & r->mask) || (dp->flags & NO_HULL))
        return false;                /* a point is never inside a displacement */
    const float *ex = &r->ext.x;
    for (int k = 0; k < 2; k++) {
        const cl_disp_tri *t = &ds->tris[c->tri + k];
        bool sep = false;
        nm_vec3 p[3];
        for (int i = 0; i < 3; i++) {
            p[i] = nm_sub(t->v[i], r->start);
            sep |= cl_axis(&t->lo, i) - cl_axis(&r->start, i) > ex[i] || cl_axis(&t->hi, i) - cl_axis(&r->start, i) < -ex[i];
        }
        for (int e = 0; e < 3 && !sep; e++) {
            nm_vec3 ed = nm_sub(p[(e + 1) % 3], p[e]);
            const float *on = &p[e].x, *off = &p[(e + 2) % 3].x;
            for (int x = 0; x < 3 && !sep; x++) {
                int i = (x + 1) % 3, j = (x + 2) % 3;
                sep = separated(cl_axis(&ed, j), -cl_axis(&ed, i), on[i], on[j], off[i], off[j], ex[i], ex[j]);
            }
        }
        if (sep)
            continue;
        nm_vec3 n = t->plane.n;
        float rad = fabsf(n.x) * ex[0] + fabsf(n.y) * ex[1] + fabsf(n.z) * ex[2];
        float d = nm_dot(n, r->start) - t->plane.d;
        if (d + rad >= 0.0f && d - rad < 0.0f)   /* BoxOnPlaneSide == 3 */
            return true;
    }
    return false;
}
