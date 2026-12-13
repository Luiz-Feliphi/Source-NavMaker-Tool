/* In-memory navigation mesh: ownership, lookup, removal. Engine reference for area geometry:
 * source-sdk-2013 nav_area.cpp (CNavArea::GetZ, Load: cached inverse deltas and centre). */
#include "navmaker/nm_mesh.h"
#include <stdlib.h>
#include <string.h>

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* ---- id sets ---- */

bool nm_ids_has(const nm_ids *s, uint32_t id)
{
    for (uint32_t i = 0; i < s->count; i++) if (s->v[i] == id) return true;
    return false;
}

bool nm_ids_add(nm_ids *s, uint32_t id)
{
    if (nm_ids_has(s, id)) return false;
    if (s->count == s->cap) {
        uint32_t cap = s->cap ? s->cap * 2 : 4;
        uint32_t *v = realloc(s->v, (size_t)cap * sizeof *v);
        if (!v) return false;
        s->v = v; s->cap = cap;
    }
    s->v[s->count++] = id;
    return true;
}

bool nm_ids_remove(nm_ids *s, uint32_t id)
{
    for (uint32_t i = 0; i < s->count; i++)
        if (s->v[i] == id) {
            memmove(s->v + i, s->v + i + 1, (size_t)(s->count - i - 1) * sizeof *s->v);
            s->count--;
            return true;
        }
    return false;
}

static bool ids_copy(nm_ids *dst, const nm_ids *src)
{
    *dst = (nm_ids){ 0 };
    if (!src->count) return true;
    dst->v = malloc((size_t)src->count * sizeof *dst->v);
    if (!dst->v) return false;
    memcpy(dst->v, src->v, (size_t)src->count * sizeof *dst->v);
    dst->count = dst->cap = src->count;
    return true;
}

/* ---- lifetime ---- */

static void area_free(nm_area *a)
{
    for (int d = 0; d < NM_NUM_DIRS; d++) free(a->connect[d].v);
    free(a->hiding);
    for (uint32_t i = 0; i < a->num_encounters; i++) free(a->encounters[i].spots);
    free(a->encounters);
    free(a->ladders_up.v); free(a->ladders_down.v);
    free(a->visible);
    free(a->custom);
}

nm_mesh *nm_mesh_create(void) { return calloc(1, sizeof(nm_mesh)); }

void nm_mesh_free(nm_mesh *m)
{
    if (!m) return;
    for (uint32_t i = 0; i < m->num_areas; i++) area_free(&m->areas[i]);
    free(m->areas); free(m->ladders);
    for (uint32_t i = 0; i < m->num_places; i++) free(m->places[i]);
    free(m->places);
    free(m->custom_pre); free(m->custom_post); free(m->index);
    free(m);
}

static void *dup_array(const void *p, size_t count, size_t elem)
{
    if (!count) return NULL;
    void *r = malloc(count * elem);
    if (r) memcpy(r, p, count * elem);
    return r;
}

static bool area_copy(nm_area *dst, const nm_area *src)
{
    *dst = *src;
    for (int d = 0; d < NM_NUM_DIRS; d++) dst->connect[d] = (nm_ids){ 0 };
    dst->ladders_up = dst->ladders_down = (nm_ids){ 0 };
    dst->hiding = NULL; dst->encounters = NULL; dst->visible = NULL; dst->custom = NULL;
    dst->num_encounters = 0;
    bool ok = ids_copy(&dst->ladders_up, &src->ladders_up) && ids_copy(&dst->ladders_down, &src->ladders_down);
    for (int d = 0; d < NM_NUM_DIRS && ok; d++) ok = ids_copy(&dst->connect[d], &src->connect[d]);
    dst->hiding = dup_array(src->hiding, src->num_hiding, sizeof *src->hiding);
    dst->visible = dup_array(src->visible, src->num_visible, sizeof *src->visible);
    dst->custom = dup_array(src->custom, src->custom_size, 1);
    ok = ok && (!src->num_hiding || dst->hiding) && (!src->num_visible || dst->visible)
        && (!src->custom_size || dst->custom);
    if (src->num_encounters) {
        dst->encounters = calloc(src->num_encounters, sizeof *dst->encounters);
        ok = ok && dst->encounters;
        for (uint32_t i = 0; ok && i < src->num_encounters; i++) {
            nm_encounter *e = &dst->encounters[i];
            *e = src->encounters[i];
            e->spots = dup_array(e->spots, e->num_spots, sizeof *e->spots);
            ok = !e->num_spots || e->spots;
            dst->num_encounters = i + 1;
        }
    }
    if (!ok) area_free(dst);
    return ok;
}

nm_mesh *nm_mesh_clone(const nm_mesh *m)
{
    nm_mesh *c = nm_mesh_create();
    if (!c) return NULL;
    *c = *m;
    c->places = NULL; c->areas = NULL; c->ladders = NULL; c->custom_pre = NULL; c->custom_post = NULL;
    c->index = NULL; c->index_size = 0; c->num_places = c->num_areas = c->num_ladders = 0;
    c->cap_areas = c->cap_ladders = 0;
    bool ok = true;
    if (m->num_places) {
        c->places = calloc(m->num_places, sizeof *c->places);
        ok = c->places != NULL;
        for (uint32_t i = 0; ok && i < m->num_places; i++) {
            c->places[i] = strdup(m->places[i]);
            ok = c->places[i] != NULL;
            c->num_places = i + 1;
        }
    }
    if (ok && m->num_areas) {
        c->areas = calloc(m->num_areas, sizeof *c->areas);
        ok = c->areas != NULL;
        c->cap_areas = m->num_areas;
        for (uint32_t i = 0; ok && i < m->num_areas; i++) {
            ok = area_copy(&c->areas[i], &m->areas[i]);
            if (ok) c->num_areas = i + 1;
        }
    }
    if (ok && m->num_ladders) {
        c->ladders = dup_array(m->ladders, m->num_ladders, sizeof *m->ladders);
        ok = c->ladders != NULL;
        c->num_ladders = c->cap_ladders = m->num_ladders;
    }
    c->custom_pre = dup_array(m->custom_pre, m->custom_pre_size, 1);
    c->custom_post = dup_array(m->custom_post, m->custom_post_size, 1);
    ok = ok && (!m->custom_pre_size || c->custom_pre) && (!m->custom_post_size || c->custom_post);
    if (ok && m->num_areas) nm_mesh_reindex(c);        /* a duplicate ID in the source stays one in the copy */
    if (!ok) { nm_mesh_free(c); return NULL; }
    return c;
}

/* ---- areas and ladders ---- */

nm_area *nm_mesh_add_area(nm_mesh *m, uint32_t id)
{
    if (m->num_areas == m->cap_areas) {
        uint32_t cap = m->cap_areas ? m->cap_areas * 2 : 64;
        if (cap < m->cap_areas) return NULL;
        nm_area *a = realloc(m->areas, (size_t)cap * sizeof *a);
        if (!a) return NULL;
        m->areas = a; m->cap_areas = cap;
    }
    free(m->index); m->index = NULL; m->index_size = 0;      /* stale now; lookups scan until reindexed */
    nm_area *a = &m->areas[m->num_areas++];
    memset(a, 0, sizeof *a);
    a->id = id;
    return a;
}

nm_ladder *nm_mesh_add_ladder(nm_mesh *m, uint32_t id)
{
    if (m->num_ladders == m->cap_ladders) {
        uint32_t cap = m->cap_ladders ? m->cap_ladders * 2 : 16;
        if (cap < m->cap_ladders) return NULL;
        nm_ladder *l = realloc(m->ladders, (size_t)cap * sizeof *l);
        if (!l) return NULL;
        m->ladders = l; m->cap_ladders = cap;
    }
    nm_ladder *l = &m->ladders[m->num_ladders++];
    memset(l, 0, sizeof *l);
    l->id = id;
    return l;
}

/* index: open-addressing table of (position + 1), keyed by area id; index_size is a power of two. */
static uint32_t hash_id(uint32_t id) { id *= 0x9E3779B1u; return id ^ (id >> 15); }

nm_status nm_mesh_reindex(nm_mesh *m)
{
    free(m->index); m->index = NULL; m->index_size = 0;
    if (!m->num_areas) return NM_OK;
    if (m->num_areas > (1u << 30)) return NM_ERR_MEMORY;
    uint32_t size = 16;
    while (size < m->num_areas * 2) size *= 2;
    uint32_t *t = calloc(size, sizeof *t);
    if (!t) return NM_ERR_MEMORY;
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        uint32_t s = hash_id(m->areas[i].id) & (size - 1);
        while (t[s]) {
            if (m->areas[t[s] - 1].id == m->areas[i].id) { st = NM_ERR_FORMAT; break; }
            s = (s + 1) & (size - 1);
        }
        if (t[s] == 0) t[s] = i + 1;
    }
    m->index = t; m->index_size = size;
    return st;
}

nm_area *nm_mesh_area(const nm_mesh *m, uint32_t id)
{
    if (!m->index) {
        for (uint32_t i = 0; i < m->num_areas; i++) if (m->areas[i].id == id) return &m->areas[i];
        return NULL;
    }
    for (uint32_t s = hash_id(id) & (m->index_size - 1); m->index[s]; s = (s + 1) & (m->index_size - 1))
        if (m->areas[m->index[s] - 1].id == id) return &m->areas[m->index[s] - 1];
    return NULL;
}

/* ---- removal ---- */

static bool in_sorted(const uint32_t *v, size_t n, uint32_t id)
{ return n && bsearch(&id, v, n, sizeof *v, cmp_u32); }

static void ids_filter(nm_ids *s, const nm_mesh *m, const uint8_t *remove)
{
    uint32_t w = 0;
    for (uint32_t r = 0; r < s->count; r++) {
        const nm_area *a = nm_mesh_area(m, s->v[r]);
        if (!a || !remove[a - m->areas]) s->v[w++] = s->v[r];
    }
    s->count = w;
}

/* Own entries win over inherited ones (CNavArea::IsPotentiallyVisible); a NOT_VISIBLE own entry hides it. */
static nm_status expand_inherited(nm_area *a, const nm_area *from)
{
    uint32_t *own = malloc((size_t)(a->num_visible + 1) * sizeof *own);
    nm_visible *list = malloc((size_t)(a->num_visible + from->num_visible + 1) * sizeof *list);
    if (!own || !list) { free(own); free(list); return NM_ERR_MEMORY; }
    for (uint32_t i = 0; i < a->num_visible; i++) own[i] = a->visible[i].area;
    qsort(own, a->num_visible, sizeof *own, cmp_u32);
    uint32_t n = 0;
    for (uint32_t i = 0; i < a->num_visible; i++) list[n++] = a->visible[i];
    for (uint32_t i = 0; i < from->num_visible; i++)
        if (from->visible[i].flags && !in_sorted(own, a->num_visible, from->visible[i].area))
            list[n++] = from->visible[i];
    free(own); free(a->visible);
    a->visible = list; a->num_visible = n;
    a->inherit_visibility = 0;
    return NM_OK;
}

nm_status nm_mesh_remove_areas(nm_mesh *m, const uint8_t *remove)
{
    if (!m || !remove) return NM_ERR_ARGUMENT;
    nm_status st = nm_mesh_reindex(m);
    if (st != NM_OK) return st;
    uint32_t n = m->num_areas, nrem = 0, nspots = 0;
    for (uint32_t i = 0; i < n; i++) if (remove[i]) { nrem++; nspots += m->areas[i].num_hiding; }
    if (!nrem) return NM_OK;

    uint32_t *spots = malloc((size_t)(nspots + 1) * sizeof *spots);
    if (!spots) return NM_ERR_MEMORY;
    for (uint32_t i = 0, k = 0; i < n; i++)
        if (remove[i]) for (uint32_t h = 0; h < m->areas[i].num_hiding; h++) spots[k++] = m->areas[i].hiding[h].id;
    qsort(spots, nspots, sizeof *spots, cmp_u32);

    for (uint32_t i = 0; i < n && st == NM_OK; i++) {            /* 1: inheritance of kept areas */
        nm_area *a = &m->areas[i];
        const nm_area *from = a->inherit_visibility ? nm_mesh_area(m, a->inherit_visibility) : NULL;
        if (!remove[i] && from && remove[from - m->areas]) st = expand_inherited(a, from);
    }
    for (uint32_t i = 0; i < n && st == NM_OK; i++) {            /* 2: references held by kept areas */
        if (remove[i]) continue;
        nm_area *a = &m->areas[i];
        for (int d = 0; d < NM_NUM_DIRS; d++) ids_filter(&a->connect[d], m, remove);
        uint32_t w = 0;
        for (uint32_t r = 0; r < a->num_encounters; r++) {
            nm_encounter *e = &a->encounters[r];
            const nm_area *f = nm_mesh_area(m, e->from_area), *t = nm_mesh_area(m, e->to_area);
            if ((f && remove[f - m->areas]) || (t && remove[t - m->areas])) { free(e->spots); continue; }
            uint32_t sw = 0;
            for (uint32_t s = 0; s < e->num_spots; s++)
                if (!in_sorted(spots, nspots, e->spots[s].spot_id)) e->spots[sw++] = e->spots[s];
            e->num_spots = sw;
            a->encounters[w++] = *e;
        }
        a->num_encounters = w;
        w = 0;
        for (uint32_t r = 0; r < a->num_visible; r++) {
            const nm_area *v = nm_mesh_area(m, a->visible[r].area);
            if (!v || !remove[v - m->areas]) a->visible[w++] = a->visible[r];
        }
        a->num_visible = w;
        const nm_area *inh = nm_mesh_area(m, a->inherit_visibility);
        if (inh && remove[inh - m->areas]) a->inherit_visibility = 0;
    }
    free(spots);
    if (st != NM_OK) return st;

    for (uint32_t i = 0; i < m->num_ladders; i++) {              /* 3: ladders */
        uint32_t *ref[] = { &m->ladders[i].top_forward, &m->ladders[i].top_left, &m->ladders[i].top_right,
                            &m->ladders[i].top_behind, &m->ladders[i].bottom_area };
        for (int k = 0; k < 5; k++) {
            const nm_area *a = *ref[k] ? nm_mesh_area(m, *ref[k]) : NULL;
            if (a && remove[a - m->areas]) *ref[k] = 0;
        }
    }
    uint32_t w = 0;                                              /* 4: compact */
    for (uint32_t i = 0; i < n; i++) {
        if (remove[i]) area_free(&m->areas[i]);
        else m->areas[w++] = m->areas[i];
    }
    m->num_areas = w;
    return nm_mesh_reindex(m);
}

/* ---- geometry ---- */

/* The engine caches 1/dx and 1/dy at load and returns neZ for a degenerate area; same order of operations. */
float nm_area_z(const nm_area *a, float x, float y)
{
    float dx = a->se.x - a->nw.x, dy = a->se.y - a->nw.y;
    float inv_dx = 0, inv_dy = 0;
    if (dx > 0.0f && dy > 0.0f) { inv_dx = 1.0f / dx; inv_dy = 1.0f / dy; }
    if (inv_dx == 0.0f || inv_dy == 0.0f) return a->ne_z;
    float u = (x - a->nw.x) * inv_dx;
    float v = (y - a->nw.y) * inv_dy;
    u = u >= 0 ? u : 0;                  /* fsel(c, a, b): c >= 0 ? a : b; NaN falls to b */
    u = (u - 1.0f) >= 0 ? 1.0f : u;
    v = v >= 0 ? v : 0;
    v = (v - 1.0f) >= 0 ? 1.0f : v;
    float north_z = a->nw.z + u * (a->ne_z - a->nw.z);
    float south_z = a->sw_z + u * (a->se.z - a->sw_z);
    return north_z + v * (south_z - north_z);
}

nm_vec3 nm_area_center(const nm_area *a)
{
    return nm_v3((a->nw.x + a->se.x) / 2.0f, (a->nw.y + a->se.y) / 2.0f, (a->nw.z + a->se.z) / 2.0f);
}

nm_vec3 nm_area_corner(const nm_area *a, int corner)
{
    switch (corner) {
    case NM_NE: return nm_v3(a->se.x, a->nw.y, a->ne_z);
    case NM_SW: return nm_v3(a->nw.x, a->se.y, a->sw_z);
    case NM_SE: return a->se;
    default: return a->nw;               /* NM_NW, and what GetCorner does for an invalid value */
    }
}

uint32_t nm_mesh_connection_count(const nm_mesh *m)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (int d = 0; d < NM_NUM_DIRS; d++) n += m->areas[i].connect[d].count;
    return n;
}

nm_ladder *nm_mesh_ladder(const nm_mesh *m, uint32_t id)
{
    for (uint32_t i = 0; i < m->num_ladders; i++) if (m->ladders[i].id == id) return &m->ladders[i];
    return NULL;
}
