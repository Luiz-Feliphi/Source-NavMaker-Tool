/* The .nmview file for the map viewer; layout in docs/cli.md. */
#include "cli.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct blob { uint8_t *v; size_t n, cap; bool failed; } blob;

static void put(blob *b, const void *data, size_t size)
{
    if (b->n + size > b->cap && !b->failed) {
        size_t cap = (b->n + size) * 2;
        uint8_t *v = realloc(b->v, cap);
        if (v) b->v = v, b->cap = cap;
        else b->failed = true;
    }
    if (b->failed) return;
    memcpy(b->v + b->n, data, size);
    b->n += size;
}
static void put_u32(blob *b, uint32_t v) { put(b, &v, 4); }
static void put_f32(blob *b, float v) { put(b, &v, 4); }
static void put_vec(blob *b, nm_vec3 v) { put_f32(b, v.x); put_f32(b, v.y); put_f32(b, v.z); }

static size_t chunk_begin(blob *b, const char id[5])
{
    put(b, id, 4);
    put_u32(b, 0);
    return b->n;
}

static void chunk_end(blob *b, size_t start)
{
    if (b->failed) return;
    uint32_t size = (uint32_t)(b->n - start);
    if (b->n - start > UINT32_MAX) b->failed = true;
    else memcpy(b->v + start - 4, &size, 4);
}

static nm_status put_triangles(blob *b, const nm_world *world, float slope_limit)
{
    nm_tri *t;
    size_t count;
    nm_status st = nm_world_triangles(world, &t, &count);
    if (st != NM_OK) return st;
    size_t at = chunk_begin(b, "TRIS");
    put_u32(b, (uint32_t)count);
    for (size_t i = 0; i < count; i++) {
        nm_vec3 n = nm_cross(nm_sub(t[i].v[1], t[i].v[0]), nm_sub(t[i].v[2], t[i].v[0]));
        float length = sqrtf(nm_dot(n, n));
        uint8_t tail[4] = { t[i].kind, length > 0 && n.z >= slope_limit * length, 0, 0 };
        for (int k = 0; k < 3; k++) put_vec(b, t[i].v[k]);
        put_u32(b, t[i].contents);
        put(b, tail, 4);
    }
    chunk_end(b, at);
    free(t);
    return NM_OK;
}

static bool is_spawn(const nm_bsp_entity *e)
{
    return !strncasecmp(e->classname, "info_player_", 12) || !strcasecmp(e->classname, "gmod_player_start");
}

static void put_spawns(blob *b, const nm_bsp *bsp)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < bsp->num_entities; i++) count += is_spawn(&bsp->entities[i]);
    size_t at = chunk_begin(b, "SPWN");
    put_u32(b, count);
    for (uint32_t i = 0; i < bsp->num_entities; i++)
        if (is_spawn(&bsp->entities[i])) put_vec(b, nm_bsp_vec(bsp, &bsp->entities[i], "origin", nm_v3(0, 0, 0)));
    chunk_end(b, at);
}

static bool links_to(const nm_area *a, uint32_t id)
{
    for (int d = 0; d < NM_NUM_DIRS; d++)
        if (nm_ids_has(&a->connect[d], id)) return true;
    return false;
}

static void put_area(blob *b, const nm_mesh *m, const nm_area *a, uint32_t component)
{
    put_u32(b, a->id);
    put_u32(b, a->attributes);
    for (int k = 0; k < NM_NUM_CORNERS; k++) put_vec(b, nm_area_corner(a, k));
    put_u32(b, component);
    uint32_t count = 0;
    for (int d = 0; d < NM_NUM_DIRS; d++) count += a->connect[d].count;
    put_u32(b, count);
    for (int d = 0; d < NM_NUM_DIRS; d++)
        for (uint32_t i = 0; i < a->connect[d].count; i++) {
            const nm_area *to = nm_mesh_area(m, a->connect[d].v[i]);
            uint8_t tail[4] = { (uint8_t)d, to && links_to(to, a->id), 0, 0 };
            put_u32(b, a->connect[d].v[i]);
            put(b, tail, 4);
        }
}

static void put_ladder(blob *b, const nm_ladder *l)
{
    put_u32(b, l->id);
    put_vec(b, l->top);
    put_vec(b, l->bottom);
    put_f32(b, l->width);
    put_u32(b, l->dir);
}

static nm_status put_mesh(blob *b, job *j, const char *path)
{
    nm_mesh *m;
    nm_status st = nm_nav_load(&j->ctx, path, &m);
    if (st != NM_OK) return st;
    nm_gen_params p;
    nm_gen_defaults(NM_GAME_GMOD, &p);
    nm_quality *q = NULL;
    st = nm_quality_run(&j->ctx, m, NULL, NULL, &p, &q);      /* no world: only the graph, for the components */
    if (st == NM_OK) {
        size_t at = chunk_begin(b, "NAVM");
        put_u32(b, m->num_areas);
        for (uint32_t i = 0; i < m->num_areas; i++) put_area(b, m, &m->areas[i], q->component_of[i]);
        put_u32(b, m->num_ladders);
        for (uint32_t i = 0; i < m->num_ladders; i++) put_ladder(b, &m->ladders[i]);
        chunk_end(b, at);
    }
    nm_quality_free(q);
    nm_mesh_free(m);
    return st;
}

nm_status view_write(job *j, char *const *navs, uint32_t num_navs, float slope_limit, const char *path)
{
    blob b = { 0 };
    put(&b, "NMVW", 4);
    put_u32(&b, 1);
    nm_vec3 lo, hi;
    nm_world_bounds(j->world, &lo, &hi);
    size_t at = chunk_begin(&b, "BNDS");
    put_vec(&b, lo);
    put_vec(&b, hi);
    chunk_end(&b, at);
    nm_status st = put_triangles(&b, j->world, slope_limit);
    put_spawns(&b, j->bsp);
    for (uint32_t i = 0; i < num_navs && st == NM_OK; i++) st = put_mesh(&b, j, navs[i]);
    if (st == NM_OK && b.failed) st = NM_ERR_MEMORY;
    if (st == NM_OK && nm_cancelled(&j->ctx)) st = NM_ERR_CANCELLED;
    if (st == NM_OK) st = nm_write_file_atomic(path, b.v, b.n);
    free(b.v);
    return st;
}
