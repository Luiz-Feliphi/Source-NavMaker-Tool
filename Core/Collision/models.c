/* Static props and entities: loads collision models once and places them in world space. */
#include "collision_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- collision models ---- */
typedef struct col_model {
    bool found;                      /* the .mdl exists and is valid */
    uint32_t contents;
    cl_box render, hull;             /* view_bbmin/max (hull when empty) and hull_min/max */
    phy_solid phy;                   /* no ledges: no collision model */
    uint32_t *bone_contents, num_bones;
} col_model;

static void model_free(col_model *m)
{
    phy_solid_free(&m->phy);
    free(m->bone_contents);
}

static bool read_vec(const uint8_t *p, nm_vec3 *v)
{
    memcpy(v, p, 12);
    return isfinite(v->x) && isfinite(v->y) && isfinite(v->z);
}

/* studiohdr_t in public/studio.h */
static bool parse_mdl(const uint8_t *d, size_t size, col_model *m)
{
    uint32_t bones, at;
    if (size < 336 || memcmp(d, "IDST", 4) != 0 || !read_vec(d + 104, &m->hull.lo) || !read_vec(d + 116, &m->hull.hi) ||
        !read_vec(d + 128, &m->render.lo) || !read_vec(d + 140, &m->render.hi))
        return false;
    cl_box *r = &m->render;
    if (r->lo.x == 0 && r->lo.y == 0 && r->lo.z == 0 && r->hi.x == 0 && r->hi.y == 0 && r->hi.z == 0)
        *r = m->hull;
    memcpy(&m->contents, d + 332, 4);
    memcpy(&bones, d + 156, 4);
    memcpy(&at, d + 160, 4);
    if (!bones || bones > 256 || at > size || (size - at) / 216 < bones)
        return true;
    m->bone_contents = malloc(bones * sizeof *m->bone_contents);
    if (!m->bone_contents)
        return false;
    m->num_bones = bones;
    for (uint32_t i = 0; i < bones; i++)
        memcpy(&m->bone_contents[i], d + at + 216 * i + 180, 4);
    return true;
}

static void model_load(nm_ctx *ctx, const nm_content *content, const char *path, col_model *m)
{
    uint8_t *data;
    size_t size, len = strlen(path);
    if (!content || len < 5 || nm_content_read(content, path, &data, &size) != NM_OK)
        return;
    m->found = parse_mdl(data, size, m);
    free(data);
    char *phy = malloc(len + 1);
    if (!m->found || !phy) {
        free(phy);
        return;
    }
    memcpy(phy, path, len + 1);
    memcpy(phy + len - 4, ".phy", 4);
    if (nm_content_read(content, phy, &data, &size) == NM_OK) {
        nm_status st = phy_parse_file(data, size, &m->phy);
        if (st != NM_OK)
            nm_log(ctx, NM_WARN, "%s: cannot read the collision model (%s)", phy, nm_status_text(st));
        free(data);
    }
    free(phy);
}

typedef struct load_job { nm_ctx *ctx; const nm_content *content; const char **paths; col_model *models; } load_job;
static void load_range(void *user, size_t begin, size_t end, int worker)
{
    load_job *j = user;
    (void)worker;
    for (size_t i = begin; i < end; i++)
        if (j->paths[i])
            model_load(j->ctx, j->content, j->paths[i], &j->models[i]);
}

/* Adds every piece of a solid, moved to the world. `brushes` gives the contents when the pieces are BSP brushes. */
static nm_status place_solid(cl_convexes *out, const phy_solid *s, const float m[3][4], float scale, const cl_convex *head,
                             const col_model *model, const nm_bsp *brushes)
{
    uint32_t most = 1;
    for (uint32_t i = 0; i < s->num_ledges; i++)
        if (s->ledges[i].num_points > most)
            most = s->ledges[i].num_points;
    nm_vec3 *pts = malloc(most * sizeof *pts);
    nm_status st = pts ? NM_OK : NM_ERR_MEMORY;
    for (uint32_t i = 0; i < s->num_ledges && st == NM_OK; i++) {
        const phy_ledge *l = &s->ledges[i];
        for (uint32_t k = 0; k < l->num_points; k++)
            pts[k] = cl_transform(m, nm_scale(s->points[l->first_point + k], scale));
        cl_convex c = *head;
        uint32_t data = (uint32_t)l->data;
        if (model && data > 0 && data <= model->num_bones)
            c.contents = model->bone_contents[data - 1];
        if (brushes && data < brushes->num_brushes)
            c.contents = brushes->brushes[data].contents;
        st = cl_convex_add(out, pts, l->num_points, s->tris + 3 * l->first_tri, l->num_tris, &c);
    }
    free(pts);
    return st;
}

static cl_box rotated_box(cl_box b, const float m[3][4], float scale)
{
    cl_box r = CL_EMPTY_BOX;
    for (int i = 0; i < 8; i++)
        cl_box_add(&r, cl_transform(m, nm_scale(nm_v3(i & 1 ? b.hi.x : b.lo.x, i & 2 ? b.hi.y : b.lo.y,
                                                      i & 4 ? b.hi.z : b.lo.z), scale)));
    return r;
}

/* ---- static props ---- */
nm_status cl_world_build_props(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world *w)
{
    col_model *models = calloc(bsp->num_prop_models + 1u, sizeof *models);
    const char **paths = calloc(bsp->num_prop_models + 1u, sizeof *paths);
    w->props = calloc(bsp->num_props + 1u, sizeof *w->props);
    w->bbox_props = malloc((bsp->num_props + 1u) * sizeof *w->bbox_props);
    nm_status st = models && paths && w->props && w->bbox_props ? NM_OK : NM_ERR_MEMORY;
    w->num_props = bsp->num_props;
    uint32_t solid = 0;
    for (uint32_t i = 0; i < bsp->num_props && st == NM_OK; i++)
        if (bsp->props[i].solid == 6 || bsp->props[i].solid == 2) {
            paths[bsp->props[i].model] = bsp->prop_models[bsp->props[i].model];
            solid++;
        }
    if (st == NM_OK && content) {
        load_job job = { ctx, content, paths, models };
        st = nm_parallel_for(ctx, bsp->num_prop_models, 4, load_range, &job);
    }
    for (uint32_t i = 0; i < bsp->num_props && st == NM_OK; i++) {
        const nm_bsp_prop *p = &bsp->props[i];
        const col_model *m = &models[p->model];
        if (p->solid != 6 && p->solid != 2)
            continue;
        if (!m->found) {
            w->stats.props_missing_model++;
            continue;
        }
        float mat[3][4], scale = p->scale > 0.0f ? p->scale : 1.0f;
        cl_angle_matrix(p->angles, p->origin, mat);
        cl_prop *o = &w->props[i];
        o->contents = m->contents;
        o->box = rotated_box(m->render, mat, scale);
        if (p->solid == 2) {
            o->solid = o->bbox = true;
            w->bbox_props[w->num_bbox_props++] = i;
        } else if (m->phy.num_ledges) {
            o->solid = true;
            cl_convex head = { .contents = m->contents, .owner = (int32_t)i, .kind = NM_HIT_STATIC_PROP };
            st = place_solid(&w->convexes, &m->phy, mat, scale, &head, m, NULL);
        }
        w->stats.props_solid += o->solid;
    }
    w->num_static_convexes = w->convexes.count;
    if (st == NM_OK && solid && !content)
        nm_log(ctx, NM_WARN, "no game content: %u solid static props are ignored", solid);
    for (uint32_t i = 0; i < bsp->num_prop_models && st == NM_OK && content; i++)
        if (paths[i] && !models[i].found)
            nm_log(ctx, NM_WARN, "static prop model not found, its props are ignored: %s", paths[i]);
    for (uint32_t i = 0; models && i < bsp->num_prop_models; i++)
        model_free(&models[i]);
    free(models);
    free(paths);
    return st;
}

/* ---- entities ---- */

/* LUMP_PHYSCOLLIDE (dphysmodel_t): the first solid of a brush model. */
static bool brush_model_collide(const nm_bsp *b, int32_t model, phy_solid *out)
{
    size_t at = 0;
    while (b->phys_size - at >= 16) {
        int32_t h[4], first;         /* model, data size, key data size, solid count */
        memcpy(h, b->phys + at, 16);
        at += 16;
        if (h[0] < 0 || h[1] <= 0 || h[2] < 0 || (size_t)h[1] > b->phys_size - at ||
            (size_t)h[2] > b->phys_size - at - (size_t)h[1])
            return false;
        if (h[0] == model && h[3] > 0 && h[1] >= 4) {
            memcpy(&first, b->phys + at, 4);
            return first > 0 && first <= h[1] - 4 && phy_parse_collide(b->phys + at + 4, (size_t)first, out) == NM_OK;
        }
        at += (size_t)h[1] + (size_t)h[2];
    }
    return false;
}

/* out = a * inverse(b) * c for rigid transforms */
static void rebase(const float a[3][4], const float b[3][4], const float c[3][4], float out[3][4])
{
    float r[3][4];
    for (int col = 0; col < 4; col++) {
        nm_vec3 v = { c[0][col], c[1][col], c[2][col] };
        if (col == 3)
            v = nm_sub(v, nm_v3(b[0][3], b[1][3], b[2][3]));
        v = cl_rotate(a, cl_irotate(b, v));
        if (col == 3)
            v = nm_add(v, nm_v3(a[0][3], a[1][3], a[2][3]));
        r[0][col] = v.x;
        r[1][col] = v.y;
        r[2][col] = v.z;
    }
    memcpy(out, r, sizeof r);
}

/* World transform after spawning: an entity follows a parent whose own Spawn moved it. */
static void entity_matrix(const nm_bsp *b, const nm_bsp_entity *e, const cl_entity_def *d, int depth, float m[3][4])
{
    cl_angle_matrix(d->angles, d->origin, m);
    char name[128];
    snprintf(name, sizeof name, "%s", nm_bsp_value(b, e, "parentname", ""));
    name[strcspn(name, ",")] = 0;    /* "parent,attachment" */
    if (!name[0] || depth >= 8)
        return;
    for (uint32_t i = 0; i < b->num_entities; i++) {
        const nm_bsp_entity *p = &b->entities[i];
        if (p == e || strcmp(nm_bsp_value(b, p, "targetname", ""), name) != 0)
            continue;
        cl_entity_def pd;
        float now[3][4], was[3][4];
        nm_vec3 zero = { 0, 0, 0 };
        cl_entity_classify(b, p, &pd);
        entity_matrix(b, p, &pd, depth + 1, now);
        cl_angle_matrix(nm_bsp_vec(b, p, "angles", zero), nm_bsp_vec(b, p, "origin", zero), was);
        if (memcmp(now, was, sizeof now) != 0)
            rebase(now, was, m, m);
        return;
    }
}

static nm_status place_box(cl_convexes *out, cl_box b, const float m[3][4], const cl_convex *head)
{
    static const uint32_t tri[36] = { 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5, 0, 1, 5, 0, 5, 4,
                                      2, 6, 7, 2, 7, 3, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6 };
    nm_vec3 p[8];
    for (int i = 0; i < 8; i++)
        p[i] = cl_transform(m, nm_v3(i & 1 ? b.hi.x : b.lo.x, i & 2 ? b.hi.y : b.lo.y, i & 4 ? b.hi.z : b.lo.z));
    return cl_convex_add(out, p, 8, tri, 12, head);
}

static nm_status build_prop_entity(nm_ctx *ctx, const nm_bsp *b, const nm_bsp_entity *in, const nm_content *content,
                                   nm_world *w, cl_entity *e)
{
    col_model m = { 0 };
    nm_status st = NM_OK;
    model_load(ctx, content, nm_bsp_value(b, in, "model", ""), &m);
    float scale = strtof(nm_bsp_value(b, in, "modelscale", "1"), NULL);
    if (!(scale > 0.0f && scale < 1000.0f))
        scale = 1.0f;
    cl_convex head = { .contents = m.contents, .owner = e->index, .kind = NM_HIT_ENTITY };
    e->box = rotated_box(m.hull, e->m, scale);
    if (!m.found) {
        e->def.solid = CL_SOLID_NONE;
    } else if (e->def.solid == CL_SOLID_VPHYSICS) {
        if (m.phy.num_ledges)
            st = place_solid(&w->convexes, &m.phy, e->m, scale, &head, &m, NULL);
    } else if (e->def.solid == CL_SOLID_OBB) {
        head.contents = NM_CONTENTS_SOLID;
        st = place_box(&w->convexes, m.hull, e->m, &head);
    } else if (e->def.solid == CL_SOLID_BBOX) {
        nm_vec3 o = e->def.origin;
        e->box = (cl_box){ nm_add(o, m.hull.lo), nm_add(o, m.hull.hi) };
    }
    model_free(&m);
    return st;
}

static nm_status build_brush_entity(const nm_bsp *b, const nm_bsp_entity *in, nm_world *w, cl_entity *e)
{
    const nm_bsp_model *m = &b->models[in->model];
    nm_status st = cl_add_model_brushes(b, m->headnode, &w->brushes);
    cl_box box = { nm_sub(m->mins, nm_v3(1, 1, 1)), nm_add(m->maxs, nm_v3(1, 1, 1)) };
    e->num_brushes = w->brushes.count - e->first_brush;
    e->box = rotated_box(box, e->m, 1.0f);       /* also what the engine's spatial partition tests */
    phy_solid s = { 0 };
    if (st == NM_OK && e->def.solid == CL_SOLID_VPHYSICS && !e->def.volume_contents &&
        brush_model_collide(b, in->model, &s)) {
        cl_convex head = { .contents = NM_CONTENTS_SOLID, .owner = e->index, .kind = NM_HIT_ENTITY };
        st = place_solid(&w->convexes, &s, e->m, 1.0f, &head, NULL, b);
    }
    phy_solid_free(&s);
    return st;
}

nm_status cl_world_build_entities(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world *w)
{
    w->ents = malloc((bsp->num_entities + 1u) * sizeof *w->ents);
    if (!w->ents)
        return NM_ERR_MEMORY;
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < bsp->num_entities && st == NM_OK; i++) {
        if (nm_cancelled(ctx))
            return NM_ERR_CANCELLED;
        cl_entity e = { .index = (int32_t)i, .first_brush = w->brushes.count, .first_convex = w->convexes.count };
        const nm_bsp_entity *in = &bsp->entities[i];
        cl_entity_classify(bsp, in, &e.def);
        if (e.def.solid == CL_SOLID_NONE || (e.def.walk_thru & CL_ALWAYS_WALKABLE))
            continue;
        entity_matrix(bsp, in, &e.def, 0, e.m);
        e.def.origin = nm_v3(e.m[0][3], e.m[1][3], e.m[2][3]);
        e.rotated = e.m[0][0] != 1.0f || e.m[1][1] != 1.0f || e.m[2][2] != 1.0f;
        st = e.def.not_brush ? build_prop_entity(ctx, bsp, in, content, w, &e) : build_brush_entity(bsp, in, w, &e);
        e.num_convexes = w->convexes.count - e.first_convex;
        if (st == NM_OK && e.def.solid != CL_SOLID_NONE)
            w->ents[w->num_ents++] = e;
    }
    return st;
}
