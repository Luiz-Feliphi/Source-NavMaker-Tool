/* Convex solids: polygons from planes, and exact swept-box planes for the convex pieces of a .phy model. */
#include "collision_internal.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

bool cl_reserve(void **p, uint32_t *cap, uint32_t need, size_t size)
{
    if (need <= *cap)
        return true;
    uint32_t n = *cap ? *cap : 64;
    while (n < need)
        n += n / 2 + 1;
    void *q = realloc(*p, n * size);
    if (!q)
        return false;
    *p = q;
    *cap = n;
    return true;
}

void cl_mesh_free(cl_mesh *m)
{
    free(m->verts);
    free(m->polys);
    *m = (cl_mesh){ 0 };
}

#define MAX_POLY 128
typedef struct vec3d { double x, y, z; } vec3d;
static double side_of(const cl_plane *p, const vec3d *v)
{ return (double)p->n.x * v->x + (double)p->n.y * v->y + (double)p->n.z * v->z - (double)p->d; }

/* Keeps the part of the polygon behind `p`. */
static int clip_poly(const vec3d *in, int n, const cl_plane *p, vec3d *out)
{
    int m = 0;
    for (int i = 0; i < n && m + 2 < MAX_POLY; i++) {
        const vec3d *a = &in[i], *b = &in[(i + 1) % n];
        double da = side_of(p, a), db = side_of(p, b);
        if (da <= 1e-4)
            out[m++] = *a;
        if ((da > 1e-4 && db < -1e-4) || (da < -1e-4 && db > 1e-4)) {
            double t = da / (da - db);
            out[m++] = (vec3d){ a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, a->z + (b->z - a->z) * t };
        }
    }
    return m;
}

static int base_poly(const cl_plane *p, vec3d *v)
{
    const double big = 131072.0;
    double ax = fabs(p->n.x), ay = fabs(p->n.y), az = fabs(p->n.z);
    vec3d up = az > ax && az > ay ? (vec3d){ 1, 0, 0 } : (vec3d){ 0, 0, 1 };
    double d = up.x * p->n.x + up.y * p->n.y + up.z * p->n.z;
    up = (vec3d){ up.x - d * p->n.x, up.y - d * p->n.y, up.z - d * p->n.z };
    double l = sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
    if (l == 0)
        return 0;
    up = (vec3d){ up.x / l, up.y / l, up.z / l };
    vec3d r = { up.y * p->n.z - up.z * p->n.y, up.z * p->n.x - up.x * p->n.z, up.x * p->n.y - up.y * p->n.x };
    static const int su[4] = { 1, 1, -1, -1 }, sr[4] = { -1, 1, 1, -1 };
    for (int i = 0; i < 4; i++)   /* clockwise seen from outside, so the loop below stores it reversed */
        v[i] = (vec3d){ p->n.x * p->d + big * (su[i] * up.x + sr[i] * r.x),
                        p->n.y * p->d + big * (su[i] * up.y + sr[i] * r.y),
                        p->n.z * p->d + big * (su[i] * up.z + sr[i] * r.z) };
    return 4;
}

nm_status cl_mesh_from_planes(const cl_plane *planes, uint32_t count, cl_mesh *m)
{
    m->num_verts = m->num_polys = 0;
    if (!cl_reserve((void **)&m->polys, &m->cap_polys, count, sizeof *m->polys))
        return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < count; i++) {
        vec3d buf[2][MAX_POLY];
        int n = base_poly(&planes[i], buf[0]), cur = 0;
        for (uint32_t k = 0; k < count && n >= 3; k++) {
            if (k == i)
                continue;
            bool same = nm_dot(planes[k].n, planes[i].n) > 0.999999f && fabsf(planes[k].d - planes[i].d) < 0.01f;
            if (same) {
                if (k < i) n = 0;    /* the earlier copy of a duplicated plane owns the polygon */
                continue;
            }
            n = clip_poly(buf[cur], n, &planes[k], buf[!cur]);
            cur = !cur;
        }
        m->polys[i] = (cl_poly){ m->num_verts, n >= 3 ? (uint32_t)n : 0 };
        m->num_polys = i + 1;
        if (n < 3)
            continue;
        if (!cl_reserve((void **)&m->verts, &m->cap_verts, m->num_verts + (uint32_t)n, sizeof *m->verts))
            return NM_ERR_MEMORY;
        for (int k = n - 1; k >= 0; k--)
            m->verts[m->num_verts++] = nm_v3((float)buf[cur][k].x, (float)buf[cur][k].y, (float)buf[cur][k].z);
    }
    return NM_OK;
}

void cl_convexes_free(cl_convexes *cs)
{
    free(cs->v);
    free(cs->planes);
    free(cs->tris);
    *cs = (cl_convexes){ 0 };
}

/* Adds the supporting plane of the point set for direction n, unless one with that normal exists already. */
static bool add_support(cl_convexes *cs, uint32_t first, vec3d n, const nm_vec3 *pts, uint32_t num)
{
    double l = sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (l < 1e-9)
        return true;
    n = (vec3d){ n.x / l, n.y / l, n.z / l };
    nm_vec3 f = nm_v3((float)n.x, (float)n.y, (float)n.z);
    for (uint32_t i = first; i < cs->num_planes; i++)
        if (nm_dot(cs->planes[i].n, f) > 0.9999995f)
            return true;
    double d = -DBL_MAX;
    for (uint32_t i = 0; i < num; i++) {
        double v = n.x * pts[i].x + n.y * pts[i].y + n.z * pts[i].z;
        if (v > d) d = v;
    }
    if (!cl_reserve((void **)&cs->planes, &cs->cap_planes, cs->num_planes + 1, sizeof *cs->planes))
        return false;
    cs->planes[cs->num_planes++] = (cl_plane){ f, (float)d };
    return true;
}

/* True when every point is behind the plane through `on` with unit normal n. */
static bool supports(vec3d n, nm_vec3 on, const nm_vec3 *pts, uint32_t num)
{
    double d = n.x * on.x + n.y * on.y + n.z * on.z, tol = 1e-3;
    for (uint32_t i = 0; i < num; i++)
        if (n.x * pts[i].x + n.y * pts[i].y + n.z * pts[i].z > d + tol)
            return false;
    return true;
}

nm_status cl_convex_add(cl_convexes *cs, const nm_vec3 *pts, uint32_t num, const uint32_t *tri, uint32_t num_tris,
                        const cl_convex *header)
{
    if (num < 3 || num_tris < 1)
        return NM_OK;
    cl_convex c = *header;
    c.first_plane = cs->num_planes;
    c.first_tri = cs->num_tris;
    c.num_tris = num_tris;
    c.box = CL_EMPTY_BOX;
    nm_vec3 mid = { 0, 0, 0 };
    for (uint32_t i = 0; i < num; i++) {
        cl_box_add(&c.box, pts[i]);
        mid = nm_add(mid, nm_scale(pts[i], 1.0f / (float)num));
    }
    if (!cl_reserve((void **)&cs->v, &cs->cap, cs->count + 1, sizeof *cs->v) ||
        !cl_reserve((void **)&cs->tris, &cs->cap_tris, cs->num_tris + num_tris, 3 * sizeof *cs->tris))
        return NM_ERR_MEMORY;

    for (uint32_t t = 0; t < num_tris; t++) {
        nm_vec3 a = pts[tri[3 * t]], b = pts[tri[3 * t + 1]], e = pts[tri[3 * t + 2]];
        nm_vec3 u = nm_sub(b, a), v = nm_sub(e, a), n = nm_cross(u, v);
        bool flip = nm_dot(n, nm_sub(a, mid)) < 0.0f;
        nm_vec3 *out = cs->tris + 3 * cs->num_tris++;
        out[0] = a;
        out[1] = flip ? e : b;
        out[2] = flip ? b : e;
        double l = sqrt((double)nm_dot(n, n)), s = flip ? -1.0 : 1.0;
        if (l < 1e-6)
            continue;
        vec3d nd = { s * n.x / l, s * n.y / l, s * n.z / l };
        if (supports(nd, a, pts, num) && !add_support(cs, c.first_plane, nd, pts, num))
            return NM_ERR_MEMORY;
    }
    uint32_t faces = cs->num_planes - c.first_plane;
    static const vec3d axes[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (int i = 0; i < 6; i++)
        if (!add_support(cs, c.first_plane, axes[i], pts, num))
            return NM_ERR_MEMORY;
    for (uint32_t t = 0; t < num_tris; t++)
        for (int k = 0; k < 3; k++) {
            nm_vec3 a = pts[tri[3 * t + k]], d = nm_sub(pts[tri[3 * t + (k + 1) % 3]], a);
            vec3d cr[3] = { { 0, d.z, -d.y }, { -d.z, 0, d.x }, { d.y, -d.x, 0 } };
            for (int x = 0; x < 3; x++) {
                double l = sqrt(cr[x].x * cr[x].x + cr[x].y * cr[x].y + cr[x].z * cr[x].z);
                if (l < 1e-4)
                    continue;
                for (int s = -1; s <= 1; s += 2) {
                    vec3d n = { s * cr[x].x / l, s * cr[x].y / l, s * cr[x].z / l };
                    if (supports(n, a, pts, num) && !add_support(cs, c.first_plane, n, pts, num))
                        return NM_ERR_MEMORY;
                }
            }
        }
    uint32_t total = cs->num_planes - c.first_plane;
    if (faces < 2 || total > UINT16_MAX) {       /* no volume and no area: cannot collide */
        cs->num_planes = c.first_plane;
        cs->num_tris = c.first_tri;
        return NM_OK;
    }
    c.num_faces = (uint16_t)faces;
    c.num_planes = (uint16_t)total;
    cs->v[cs->count++] = c;
    return NM_OK;
}

void cl_clip_convex(const cl_plane *pl, const cl_convex *c, const cl_ray *r, cl_hit *h)
{
    pl += c->first_plane;
    float enter = -FLT_MAX, leave = 1.0f;
    bool start_out = false, get_out = false;
    int lead = -1, n = r->point ? c->num_faces : c->num_planes;
    for (int i = 0; i < n; i++) {
        float dist = pl[i].d + (fabsf(pl[i].n.x * r->ext.x) + fabsf(pl[i].n.y * r->ext.y) + fabsf(pl[i].n.z * r->ext.z));
        float d1 = nm_dot(r->start, pl[i].n) - dist, d2 = nm_dot(r->end, pl[i].n) - dist;
        if (d1 > 0.0f) {
            start_out = true;
            if (d2 > 0.0f)
                return;
        } else {
            if (d2 <= 0.0f)
                continue;
            get_out = true;
        }
        if (d1 > d2) {
            float f = d1 - CL_EPSILON;
            f = (f < 0.0f ? 0.0f : f) / (d1 - d2);
            if (f > enter) {
                enter = f;
                lead = i;
            }
        } else {
            float f = (d1 + CL_EPSILON) / (d1 - d2);
            if (f < leave)
                leave = f;
        }
    }
    if (start_out && !(enter < leave && lead >= 0 && enter < h->fraction))
        return;
    if (!start_out) {
        h->startsolid = true;
        h->allsolid |= !get_out;
        h->fraction = 0.0f;
    } else {
        h->fraction = enter;
        h->normal = pl[lead].n;
        h->dist = pl[lead].d;
    }
    h->surface_flags = 0;
    h->contents = c->contents;
    h->kind = c->kind;
    h->index = c->owner;
    h->sub = -1;
}
