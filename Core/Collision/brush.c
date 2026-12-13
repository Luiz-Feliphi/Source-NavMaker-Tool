/* Swept and static tests of an axis-aligned box against one brush.
 * Reference: engine/cmodel.cpp CM_ClipBoxToBrush, IntersectRayWithBoxBrush, CM_TestBoxInBrush, CM_BrushPointContents. */
#include "collision_internal.h"
#include <float.h>
#include <math.h>

void cl_ray_set_delta(cl_ray *r, nm_vec3 delta)
{
    r->delta = delta;
    r->end = nm_add(r->start, delta);
    for (int i = 0; i < 3; i++) {
        float d = cl_axis(&delta, i);
        (&r->inv.x)[i] = d != 0.0f ? 1.0f / d : FLT_MAX;
    }
}

void cl_ray_init(cl_ray *r, nm_vec3 start, nm_vec3 end, nm_vec3 mins, nm_vec3 maxs, uint32_t mask)
{
    nm_vec3 centre = nm_scale(nm_add(mins, maxs), 0.5f);
    r->ext = nm_scale(nm_sub(maxs, mins), 0.5f);
    r->start = nm_add(start, centre);
    r->offset = nm_scale(centre, -1.0f);
    r->mask = mask;
    r->point = nm_dot(r->ext, r->ext) < 1e-6f;
    nm_vec3 delta = nm_sub(end, start);
    r->swept = nm_dot(delta, delta) != 0.0f;
    cl_ray_set_delta(r, delta);
}

/* The start is inside. leave < 1 when the sweep gets out, and then what was hit before that point no longer counts. */
static void start_inside(cl_hit *h, uint32_t contents, bool all, float leave)
{
    h->startsolid = true;
    h->contents = contents;
    if (all) {
        h->allsolid = true;
        h->fraction = 0.0f;
        return;
    }
    if (leave > h->left) {
        h->left = leave;
        if (h->fraction <= leave) {
            h->fraction = 1.0f;
            h->surface_flags = 0;
        }
    }
}

static void clip_box(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index, cl_hit *h)
{
    bool start_out = false, cross[3];
    float lo[3], hi[3], in = -FLT_MAX, out = FLT_MAX;
    const float *inv = &r->inv.x;
    for (int i = 0; i < 3; i++) {
        float s = cl_axis(&r->start, i), e = cl_axis(&r->ext, i), d = cl_axis(&r->delta, i);
        lo[i] = (cl_axis(&b->box.lo, i) - s) - e;
        hi[i] = (cl_axis(&b->box.hi, i) - s) + e;
        bool s_lo = 0.0f < lo[i], e_lo = d < lo[i], s_hi = 0.0f > hi[i], e_hi = d > hi[i];
        if ((s_lo && e_lo) || (s_hi && e_hi))
            return;
        start_out |= s_lo | s_hi;
        cross[i] = (s_lo != e_lo) | (s_hi != e_hi);
        if (cross[i]) {
            float a = lo[i] * inv[i], c = hi[i] * inv[i];
            float near = a < c ? a : c, far = a < c ? c : a;
            if (near > in) in = near;
            if (far < out) out = far;
        }
    }
    if ((in > 0.0f ? in : 0.0f) > (out < 1.0f ? out : 1.0f))
        return;

    /* The box does cross the brush: now find where it stops, CL_EPSILON away from the face. Later axes win ties. */
    int face = 5;
    in = -FLT_MAX;
    out = FLT_MAX;
    for (int i = 0; i < 3; i++) {
        float near = -FLT_MAX, far = FLT_MAX;
        bool low_face = true;
        if (cross[i]) {
            float a = (lo[i] - CL_EPSILON) * inv[i], c = (hi[i] + CL_EPSILON) * inv[i];
            low_face = a <= c;
            near = low_face ? a : c;
            far = low_face ? c : a;
        }
        if (near >= in) {
            in = near;
            face = low_face ? i : i + 3;
        }
        if (far < out) out = far;
    }
    if (in < 0.0f) in = 0.0f;
    if (out > 1.0f) out = 1.0f;
    if (in > out)
        return;
    if (start_out && r->point && h->left > in)
        start_out = false;
    if (!start_out) {
        start_inside(h, b->contents, out >= 1.0f, out);
    } else if (in < h->fraction) {
        h->fraction = in;
        h->normal = nm_v3(0, 0, 0);
        (&h->normal.x)[face % 3] = face >= 3 ? 1.0f : -1.0f;
        h->dist = face >= 3 ? cl_axis(&b->box.hi, face - 3) : -cl_axis(&b->box.lo, face);
        h->contents = b->contents;
        h->surface_flags = bs->box_flags[b - bs->v][face];
        h->kind = kind;
        h->index = index;
        h->sub = -1;
    }
}

static void clip_general(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index,
                         cl_hit *h)
{
    const cl_plane *pl = bs->planes + b->first_side;
    const cl_side_info *info = bs->info + b->first_side;
    float enter = -FLT_MAX, leave = 1.0f;
    bool get_out = false, start_out = false;
    int lead = -1;
    for (int i = 0; i < b->num_sides; i++) {
        float dist = pl[i].d;
        if (!r->point)
            dist += fabsf(pl[i].n.x * r->ext.x) + fabsf(pl[i].n.y * r->ext.y) + fabsf(pl[i].n.z * r->ext.z);
        else if (info[i].bevel)
            continue;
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
    if (r->point && start_out && h->left - enter > 0.0f)
        start_out = false;           /* entered before the previous solid was left: still inside */
    if (!start_out) {
        if (!get_out)
            h->left = 1.0f;
        if (get_out && leave == 1.0f)
            leave = 0.0f;            /* never updated: only mark startsolid */
        start_inside(h, b->contents, !get_out, leave);
    } else if (enter < leave && lead >= 0 && enter < h->fraction) {
        h->fraction = enter < 0.0f ? 0.0f : enter;
        h->normal = pl[lead].n;
        h->dist = pl[lead].d;
        h->contents = b->contents;
        h->surface_flags = info[lead].surface_flags;
        h->kind = kind;
        h->index = index;
        h->sub = -1;
    }
}

void cl_clip_brush(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index, cl_hit *h)
{
    bool was = h->startsolid;
    if (b->is_box)
        clip_box(bs, b, r, kind, index, h);
    else if (b->num_sides)
        clip_general(bs, b, r, kind, index, h);
    if (h->startsolid && !was) {
        h->kind = kind;
        h->index = index;
    }
}

void cl_test_brush(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index, cl_hit *h)
{
    if (b->is_box) {
        nm_vec3 lo = nm_sub(r->start, r->ext), hi = nm_add(r->start, r->ext);
        if (lo.x > b->box.hi.x || lo.y > b->box.hi.y || lo.z > b->box.hi.z ||
            hi.x < b->box.lo.x || hi.y < b->box.lo.y || hi.z < b->box.lo.z)
            return;
    } else {
        if (!b->num_sides)
            return;
        const cl_plane *pl = bs->planes + b->first_side;
        for (int i = 0; i < b->num_sides; i++) {
            nm_vec3 n = pl[i].n;
            float near = fabsf(n.x) * r->ext.x + fabsf(n.y) * r->ext.y + fabsf(n.z) * r->ext.z;
            if (nm_dot(r->start, n) - (pl[i].d + near) > 0.0f)
                return;
        }
    }
    h->startsolid = h->allsolid = true;
    h->fraction = 0.0f;
    h->left = 1.0f;
    h->contents = b->contents;
    h->kind = kind;
    h->index = index;
}

bool cl_point_in_brush(const cl_brushes *bs, const cl_brush *b, nm_vec3 p)
{
    if (b->is_box)
        return p.x >= b->box.lo.x && p.x <= b->box.hi.x && p.y >= b->box.lo.y && p.y <= b->box.hi.y &&
               p.z >= b->box.lo.z && p.z <= b->box.hi.z;
    for (int i = 0; i < b->num_sides; i++)
        if (nm_dot(p, bs->planes[b->first_side + i].n) - bs->planes[b->first_side + i].d > 0.0f)
            return false;
    return b->num_sides != 0;
}
