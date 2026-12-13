/* Builds the immutable collision world. */
#include "collision_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void cl_angle_matrix(nm_vec3 a, nm_vec3 o, float m[3][4])
{
    const float rad = 3.14159265358979323846f / 180.0f;
    float sp = sinf(a.x * rad), cp = cosf(a.x * rad), sy = sinf(a.y * rad), cy = cosf(a.y * rad);
    float sr = sinf(a.z * rad), cr = cosf(a.z * rad);
    float r[3][4] = { { cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy, o.x },
                      { cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy, o.y },
                      { -sp, sr * cp, cr * cp, o.z } };
    memcpy(m, r, sizeof r);
}

/* ---- brushes ---- */
static bool axial(const cl_plane *p) { return fabsf(p->n.x) == 1.0f || fabsf(p->n.y) == 1.0f || fabsf(p->n.z) == 1.0f; }

/* Bounds from the axial planes every compiled brush has, or from its corners when one is missing. */
static nm_status finish_brush(cl_brushes *bs, uint32_t slot)
{
    cl_brush *b = &bs->v[slot];
    const cl_plane *p = bs->planes + b->first_side;
    bool have[6] = { false }, all = b->num_sides == 6;
    for (int i = 0; i < b->num_sides; i++) {
        if (!axial(&p[i])) {
            all = false;
            continue;
        }
        int ax = fabsf(p[i].n.x) == 1.0f ? 0 : fabsf(p[i].n.y) == 1.0f ? 1 : 2;
        bool pos = cl_axis(&p[i].n, ax) > 0;
        float *v = pos ? &(&b->box.hi.x)[ax] : &(&b->box.lo.x)[ax], d = pos ? p[i].d : -p[i].d;
        if (!have[ax + 3 * pos] || (pos ? d < *v : d > *v))
            *v = d;
        have[ax + 3 * pos] = true;
        bs->box_flags[slot][ax + 3 * pos] = bs->info[b->first_side + i].surface_flags;
    }
    bool bounded = have[0] && have[1] && have[2] && have[3] && have[4] && have[5];
    b->is_box = all && bounded;
    if (bounded || !b->num_sides)
        return NM_OK;
    cl_mesh m = { 0 };
    nm_status s = cl_mesh_from_planes(p, b->num_sides, &m);
    b->box = CL_EMPTY_BOX;
    for (uint32_t i = 0; i < m.num_verts; i++)
        cl_box_add(&b->box, m.verts[i]);
    if (!m.num_verts)
        b->num_sides = 0;            /* empty solid */
    cl_mesh_free(&m);
    return s;
}

static nm_status reserve_brushes(cl_brushes *bs, uint32_t brushes, uint32_t sides)
{
    uint32_t need = bs->count + brushes, caps[2] = { bs->cap, bs->cap }, scaps[2] = { bs->cap_sides, bs->cap_sides };
    if (!cl_reserve((void **)&bs->v, &caps[0], need, sizeof *bs->v) ||
        !cl_reserve((void **)&bs->box_flags, &caps[1], need, sizeof *bs->box_flags))
        return NM_ERR_MEMORY;
    bs->cap = caps[0];
    need = bs->num_sides + sides;
    if (!cl_reserve((void **)&bs->planes, &scaps[0], need, sizeof *bs->planes) ||
        !cl_reserve((void **)&bs->info, &scaps[1], need, sizeof *bs->info))
        return NM_ERR_MEMORY;
    bs->cap_sides = scaps[0];
    return NM_OK;
}

nm_status cl_add_model_brushes(const nm_bsp *bsp, int32_t headnode, cl_brushes *bs)
{
    int32_t *stack = malloc((bsp->num_nodes + 2u) * sizeof *stack);
    uint8_t *seen = calloc(bsp->num_brushes + 1u, 1);
    if (!stack || !seen) {
        free(stack);
        free(seen);
        return NM_ERR_MEMORY;
    }
    uint32_t top = 0, steps = 0;
    stack[top++] = headnode;
    while (top && steps++ <= 2 * bsp->num_nodes + 1) {
        int32_t n = stack[--top];
        if (n >= 0) {
            if (top + 2 <= bsp->num_nodes + 2u) {
                stack[top++] = bsp->nodes[n].children[0];
                stack[top++] = bsp->nodes[n].children[1];
            }
            continue;
        }
        const nm_bsp_leaf *l = &bsp->leafs[-1 - n];
        for (uint32_t i = 0; i < l->num_leafbrushes; i++)
            seen[bsp->leafbrushes[l->first_leafbrush + i]] = 1;
    }
    free(stack);
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < bsp->num_brushes && st == NM_OK; i++) {
        const nm_bsp_brush *in = &bsp->brushes[i];
        if (!seen[i] || (st = reserve_brushes(bs, 1, (uint32_t)in->num_sides)) != NM_OK)
            continue;
        cl_brush *b = &bs->v[bs->count];
        memset(bs->box_flags[bs->count], 0, sizeof *bs->box_flags);
        *b = (cl_brush){ .box = CL_EMPTY_BOX, .contents = in->contents, .first_side = bs->num_sides,
                         .num_sides = (uint16_t)in->num_sides, .index = (int32_t)i };
        for (int32_t k = 0; k < in->num_sides; k++) {
            const nm_bsp_brushside *s = &bsp->brushsides[in->first_side + k];
            bs->planes[bs->num_sides] = (cl_plane){ bsp->planes[s->plane].normal, bsp->planes[s->plane].dist };
            bs->info[bs->num_sides++] = (cl_side_info){ s->surface_flags, s->bevel };
        }
        st = finish_brush(bs, bs->count++);
    }
    free(seen);
    return st;
}

/* CM_DispTreeLeafnum: every leaf that the (already enlarged) bounds of a displacement touch. */
static nm_status build_leaf_disps(nm_world *w)
{
    const nm_bsp *b = w->bsp;
    uint32_t cap = 0, num = 0, (*pairs)[2] = NULL;
    int32_t *stack = malloc((b->num_nodes + 2u) * sizeof *stack);
    w->leaf_disp_first = calloc(b->num_leafs + 2u, sizeof *w->leaf_disp_first);
    if (!stack || !w->leaf_disp_first) {
        free(stack);
        return NM_ERR_MEMORY;
    }
    nm_status st = NM_OK;
    for (uint32_t d = 0; d < w->disps.count && st == NM_OK; d++) {
        nm_vec3 c = nm_scale(nm_add(w->disps.v[d].box.lo, w->disps.v[d].box.hi), 0.5f);
        nm_vec3 e = nm_sub(w->disps.v[d].box.hi, c);
        uint32_t top = 0;
        stack[top++] = 0;
        while (top) {
            int32_t n = stack[--top];
            if (n < 0) {
                if (!cl_reserve((void **)&pairs, &cap, num + 1, sizeof *pairs)) {
                    st = NM_ERR_MEMORY;
                    break;
                }
                pairs[num][0] = (uint32_t)(-1 - n);
                pairs[num++][1] = d;
                w->leaf_disp_first[-n]++;    /* counts, one slot ahead */
                continue;
            }
            const nm_bsp_plane *p = &b->planes[b->nodes[n].plane];
            float dist = nm_dot(p->normal, c) - p->dist;
            float rad = fabsf(p->normal.x) * e.x + fabsf(p->normal.y) * e.y + fabsf(p->normal.z) * e.z;
            if (dist + rad >= 0 && top <= b->num_nodes) stack[top++] = b->nodes[n].children[0];
            if (dist - rad < 0 && top <= b->num_nodes) stack[top++] = b->nodes[n].children[1];
        }
    }
    w->leaf_disps = malloc((num + 1u) * sizeof *w->leaf_disps);
    uint32_t *fill = malloc((b->num_leafs + 1u) * sizeof *fill);
    if (!w->leaf_disps || !fill)
        st = NM_ERR_MEMORY;
    if (st == NM_OK) {
        for (uint32_t i = 0; i < b->num_leafs; i++)
            w->leaf_disp_first[i + 1] += w->leaf_disp_first[i];
        memcpy(fill, w->leaf_disp_first, b->num_leafs * sizeof *fill);
        for (uint32_t i = 0; i < num; i++)
            w->leaf_disps[fill[pairs[i][0]]++] = pairs[i][1];
    }
    free(fill);
    free(pairs);
    free(stack);
    return st;
}

/* ---- world ---- */
static nm_status finish_world(nm_world *w)
{
    uint32_t nb = w->num_world_brushes, nc = w->disps.num_cells;
    cl_box *boxes = calloc(nb + nc + 1u, sizeof *boxes), all = CL_EMPTY_BOX;
    if (!boxes)
        return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < nb; i++)
        boxes[i] = w->brushes.v[i].box;
    for (uint32_t i = 0; i < nc; i++)
        boxes[nb + i] = w->disps.cells[i].box;
    nm_status st = cl_bvh_build(&w->world_bvh, boxes, nb + nc);
    for (uint32_t i = 0; i < nb + nc; i++)
        if (boxes[i].lo.x <= boxes[i].hi.x) {
            cl_box_add(&all, boxes[i].lo);
            cl_box_add(&all, boxes[i].hi);
        }
    free(boxes);

    uint32_t np = w->num_static_convexes, nx = w->num_bbox_props, ne = w->num_ents;
    uint32_t n = np + nx > ne ? np + nx : ne;
    boxes = malloc((n + 1u) * sizeof *boxes);
    if (!boxes)
        return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < np + nx; i++)
        boxes[i] = i < np ? w->convexes.v[i].box : w->props[w->bbox_props[i - np]].box;
    for (uint32_t i = 0; i < np + nx; i++) {
        cl_box_add(&all, boxes[i].lo);
        cl_box_add(&all, boxes[i].hi);
    }
    if (st == NM_OK)
        st = cl_bvh_build(&w->static_bvh, boxes, np + nx);
    for (uint32_t i = 0; i < ne; i++) {
        boxes[i] = w->ents[i].box;
        cl_box_add(&all, boxes[i].lo);
        cl_box_add(&all, boxes[i].hi);
    }
    if (st == NM_OK)
        st = cl_bvh_build(&w->ent_bvh, boxes, ne);
    free(boxes);
    if (all.lo.x > all.hi.x)
        all = (cl_box){ { 0, 0, 0 }, { 0, 0, 0 } };
    w->lo = all.lo;
    w->hi = all.hi;

    nm_world_stats *s = &w->stats;
    s->brushes = nb;
    s->displacements = w->disps.count;
    s->brush_entities = 0;
    for (uint32_t i = 0; i < ne; i++)
        s->brush_entities += w->ents[i].num_brushes != 0;
    s->bytes = sizeof *w + w->brushes.cap * (sizeof(cl_brush) + sizeof *w->brushes.box_flags) +
               w->brushes.cap_sides * (sizeof(cl_plane) + sizeof(cl_side_info)) + w->disps.count * sizeof(cl_disp) +
               w->disps.num_cells * sizeof(cl_disp_cell) + w->disps.num_tris * sizeof(cl_disp_tri) +
               w->convexes.cap * sizeof(cl_convex) + w->convexes.cap_planes * sizeof(cl_plane) +
               w->convexes.cap_tris * 3 * sizeof(nm_vec3) + w->num_props * sizeof(cl_prop) + ne * sizeof(cl_entity) +
               (w->world_bvh.num_nodes + w->static_bvh.num_nodes + w->ent_bvh.num_nodes) * sizeof(cl_bvh_node) +
               (w->world_bvh.num_items + w->static_bvh.num_items + w->ent_bvh.num_items) * sizeof(uint32_t);
    return st;
}

static nm_status build_from_bsp(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world *w)
{
    w->bsp = bsp;
    nm_status st = NM_OK;
    if (bsp->num_models && bsp->num_nodes)
        st = cl_add_model_brushes(bsp, bsp->models[0].headnode, &w->brushes);
    w->num_world_brushes = w->brushes.count;
    w->brush_slot = malloc((bsp->num_brushes + 1u) * sizeof *w->brush_slot);
    if (!w->brush_slot)
        return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < bsp->num_brushes; i++)
        w->brush_slot[i] = -1;
    for (uint32_t i = 0; i < w->num_world_brushes; i++)
        w->brush_slot[w->brushes.v[i].index] = (int32_t)i;
    if (st == NM_OK) st = cl_disps_build(bsp, &w->disps);
    if (st == NM_OK && w->disps.count && bsp->num_nodes) st = build_leaf_disps(w);
    if (st == NM_OK) st = cl_world_build_props(ctx, bsp, content, w);
    if (st == NM_OK) st = cl_world_build_entities(ctx, bsp, content, w);
    if (st == NM_OK) st = finish_world(w);
    return st;
}

nm_status nm_world_create(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world **out)
{
    *out = NULL;
    if (!bsp)
        return NM_ERR_ARGUMENT;
    nm_world *w = calloc(1, sizeof *w);
    if (!w)
        return NM_ERR_MEMORY;
    nm_status st = build_from_bsp(ctx, bsp, content, w);
    if (st != NM_OK) {
        nm_world_destroy(w);
        return st;
    }
    *out = w;
    return NM_OK;
}

/* vbsp adds these to every brush (AddBrushBevels); a hand-written test brush needs them too. */
static nm_status add_test_bevels(cl_brushes *bs, uint32_t slot)
{
    cl_brush *b = &bs->v[slot];
    cl_plane *pl = bs->planes + b->first_side;
    cl_mesh m = { 0 };
    nm_status st = cl_mesh_from_planes(pl, b->num_sides, &m);
    uint32_t tris = 0, *ix = malloc((m.num_verts + 1u) * 3 * sizeof *ix);
    if (!ix)
        st = NM_ERR_MEMORY;
    cl_convexes cs = { 0 };
    if (st == NM_OK) {
        for (uint32_t p = 0; p < m.num_polys; p++)
            for (uint32_t k = 2; k < m.polys[p].count; k++, tris++) {
                ix[3 * tris] = m.polys[p].first;
                ix[3 * tris + 1] = m.polys[p].first + k - 1;
                ix[3 * tris + 2] = m.polys[p].first + k;
            }
        cl_convex c = { 0 };
        st = cl_convex_add(&cs, m.verts, m.num_verts, ix, tris, &c);
    }
    for (uint32_t i = 0; i < cs.num_planes && i < 1000; i++) {
        bool dup = false;
        for (int k = 0; k < b->num_sides && !dup; k++)
            dup = nm_dot(pl[k].n, cs.planes[i].n) > 0.99999f;
        if (dup)
            continue;
        bs->planes[bs->num_sides] = cs.planes[i];
        bs->info[bs->num_sides++] = (cl_side_info){ 0, true };
        b->num_sides++;
    }
    free(ix);
    cl_mesh_free(&m);
    cl_convexes_free(&cs);
    return st;
}

nm_status nm_world_create_test(const nm_test_brush *in, uint32_t count, nm_world **out)
{
    *out = NULL;
    nm_world *w = calloc(1, sizeof *w);
    if (!w)
        return NM_ERR_MEMORY;
    cl_brushes *bs = &w->brushes;
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < count && st == NM_OK; i++) {
        if (in[i].num_planes > 16) {
            st = NM_ERR_ARGUMENT;
            break;
        }
        if ((st = reserve_brushes(bs, 1, 1024)) != NM_OK)   /* 16 faces plus their bevels */
            break;
        cl_brush *b = &bs->v[bs->count++];
        memset(bs->box_flags[i], 0, sizeof *bs->box_flags);
        *b = (cl_brush){ .box = CL_EMPTY_BOX, .contents = in[i].contents, .first_side = bs->num_sides,
                         .num_sides = (uint16_t)in[i].num_planes, .index = (int32_t)i };
        for (uint32_t k = 0; k < in[i].num_planes; k++) {
            bs->planes[bs->num_sides] = (cl_plane){ in[i].normals[k], in[i].dists[k] };
            bs->info[bs->num_sides++] = (cl_side_info){ in[i].surface_flags, false };
        }
        st = add_test_bevels(bs, i);
        if (st == NM_OK)
            st = finish_brush(bs, i);
    }
    w->num_world_brushes = bs->count;
    if (st == NM_OK)
        st = finish_world(w);
    if (st != NM_OK) {
        nm_world_destroy(w);
        return st;
    }
    *out = w;
    return NM_OK;
}

void nm_world_destroy(nm_world *w)
{
    if (!w)
        return;
    free(w->brushes.v);
    free(w->brushes.planes);
    free(w->brushes.info);
    free(w->brushes.box_flags);
    free(w->brush_slot);
    cl_disps_free(&w->disps);
    free(w->leaf_disp_first);
    free(w->leaf_disps);
    cl_convexes_free(&w->convexes);
    free(w->props);
    free(w->bbox_props);
    free(w->ents);
    cl_bvh_free(&w->world_bvh);
    cl_bvh_free(&w->static_bvh);
    cl_bvh_free(&w->ent_bvh);
    free(w);
}

void nm_world_get_stats(const nm_world *w, nm_world_stats *out) { *out = w->stats; }
void nm_world_bounds(const nm_world *w, nm_vec3 *mins, nm_vec3 *maxs)
{
    *mins = w->lo;
    *maxs = w->hi;
}

/* ---- triangles ---- */
typedef struct tri_list { nm_tri *v; uint32_t count, cap; } tri_list;
static bool add_tri(tri_list *l, nm_vec3 a, nm_vec3 b, nm_vec3 c, uint32_t contents, nm_hit kind)
{
    if (!cl_reserve((void **)&l->v, &l->cap, l->count + 1, sizeof *l->v))
        return false;
    l->v[l->count++] = (nm_tri){ { a, b, c }, contents, (uint8_t)kind };
    return true;
}

static nm_status add_brush_tris(tri_list *l, cl_mesh *m, const cl_brushes *bs, const cl_brush *b, const cl_entity *e)
{
    nm_status st = cl_mesh_from_planes(bs->planes + b->first_side, b->num_sides, m);
    for (uint32_t i = 0; i < m->num_polys && st == NM_OK; i++)
        for (uint32_t k = 2; k < m->polys[i].count; k++) {
            nm_vec3 v[3] = { m->verts[m->polys[i].first], m->verts[m->polys[i].first + k - 1],
                             m->verts[m->polys[i].first + k] };
            for (int j = 0; j < 3 && e; j++)
                v[j] = cl_transform(e->m, v[j]);
            if (!add_tri(l, v[0], v[1], v[2], b->contents, e ? NM_HIT_ENTITY : NM_HIT_WORLD))
                return NM_ERR_MEMORY;
        }
    return st;
}

static nm_status add_convex_tris(tri_list *l, const nm_world *w, uint32_t convex)
{
    const cl_convex *c = &w->convexes.v[convex];
    for (uint32_t k = 0; k < c->num_tris; k++) {
        const nm_vec3 *v = w->convexes.tris + 3 * (c->first_tri + k);
        if (!add_tri(l, v[0], v[1], v[2], c->contents, c->kind))
            return NM_ERR_MEMORY;
    }
    return NM_OK;
}

static nm_status add_box_tris(tri_list *l, const cl_box *b, uint32_t contents, nm_hit kind)
{
    static const uint8_t q[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 },
                                     { 4, 5, 7, 6 } };
    nm_vec3 c[8];
    for (int i = 0; i < 8; i++)
        c[i] = nm_v3(i & 1 ? b->hi.x : b->lo.x, i & 2 ? b->hi.y : b->lo.y, i & 4 ? b->hi.z : b->lo.z);
    for (int i = 0; i < 6; i++)
        if (!add_tri(l, c[q[i][0]], c[q[i][1]], c[q[i][2]], contents, kind) ||
            !add_tri(l, c[q[i][0]], c[q[i][2]], c[q[i][3]], contents, kind))
            return NM_ERR_MEMORY;
    return NM_OK;
}

nm_status nm_world_triangles(const nm_world *w, nm_tri **tris, size_t *count)
{
    tri_list l = { 0 };
    cl_mesh m = { 0 };
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < w->num_world_brushes && st == NM_OK; i++)
        if (w->brushes.v[i].contents)
            st = add_brush_tris(&l, &m, &w->brushes, &w->brushes.v[i], NULL);
    for (uint32_t i = 0; i < w->disps.num_cells && st == NM_OK; i++) {
        const cl_disp_cell *c = &w->disps.cells[i];
        for (int k = 0; k < 2 && st == NM_OK; k++) {
            const nm_vec3 *v = w->disps.tris[c->tri + k].v;
            if (!add_tri(&l, v[0], v[2], v[1], w->disps.v[c->disp].contents, NM_HIT_DISPLACEMENT))
                st = NM_ERR_MEMORY;
        }
    }
    for (uint32_t i = 0; i < w->num_static_convexes && st == NM_OK; i++)
        st = add_convex_tris(&l, w, i);
    for (uint32_t i = 0; i < w->num_bbox_props && st == NM_OK; i++)
        st = add_box_tris(&l, &w->props[w->bbox_props[i]].box, w->props[w->bbox_props[i]].contents, NM_HIT_STATIC_PROP);
    for (uint32_t i = 0; i < w->num_ents && st == NM_OK; i++) {
        const cl_entity *e = &w->ents[i];
        for (uint32_t k = e->first_convex; !e->num_brushes && k < e->first_convex + e->num_convexes && st == NM_OK; k++)
            st = add_convex_tris(&l, w, k);
        for (uint32_t k = e->first_brush; k < e->first_brush + e->num_brushes && st == NM_OK; k++)
            st = add_brush_tris(&l, &m, &w->brushes, &w->brushes.v[k], e);
        if (st == NM_OK && e->def.solid == CL_SOLID_BBOX)
            st = add_box_tris(&l, &e->box, NM_CONTENTS_SOLID, NM_HIT_ENTITY);
    }
    cl_mesh_free(&m);
    if (st != NM_OK) {
        free(l.v);
        return st;
    }
    *tris = l.v;
    *count = l.count;
    return NM_OK;
}
