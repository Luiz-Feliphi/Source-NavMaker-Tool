/* Areas while they are being generated: geometry, links, split, list and grid (section 10). */
#include "gen.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GRID_CELL 300.0f

/* ---- memory ---- */

bool gen_grow(gen *g, void **v, uint32_t *cap, uint32_t need, size_t elem)
{
    if (need <= *cap) return true;
    uint32_t n = *cap ? *cap : 4;
    while (n < need) n = n > UINT32_MAX / 2 ? need : n * 2;
    void *p = realloc(*v, (size_t)n * elem);
    if (!p) {
        g->failed = true;
        return false;
    }
    *v = p;
    *cap = n;
    return true;
}

static struct xyslot *xymap_slot(const xymap *m, float x, float y)
{
    uint32_t a, b;
    x += 0.0f;                                      /* -0 and 0 are the same place */
    y += 0.0f;
    memcpy(&a, &x, 4);
    memcpy(&b, &y, 4);
    uint32_t h = (a * 0x9E3779B1u) ^ (b * 0x85EBCA77u);
    h ^= h >> 15;
    for (;; h++) {
        struct xyslot *s = &m->slot[h & (m->size - 1)];
        if (s->head < 0 || (s->x == x && s->y == y)) return s;
    }
}

int32_t xymap_get(const xymap *m, float x, float y) { return m->size ? xymap_slot(m, x, y)->head : -1; }

bool xymap_put(xymap *m, float x, float y, int32_t head)
{
    if (m->used * 2 >= m->size) {
        xymap big = { .size = m->size ? m->size * 2 : 1024 };
        big.slot = malloc(big.size * sizeof *big.slot);
        if (!big.slot) return false;
        for (uint32_t i = 0; i < big.size; i++) big.slot[i].head = -1;
        for (uint32_t i = 0; i < m->size; i++)
            if (m->slot[i].head >= 0) *xymap_slot(&big, m->slot[i].x, m->slot[i].y) = m->slot[i];
        big.used = m->used;
        free(m->slot);
        *m = big;
    }
    struct xyslot *s = xymap_slot(m, x, y);
    if (s->head < 0) m->used++;
    *s = (struct xyslot){ x + 0.0f, y + 0.0f, head };
    return true;
}

void xymap_free(xymap *m)
{
    free(m->slot);
    *m = (xymap){ 0 };
}

/* ---- geometry ---- */

garea *area_create(gen *g)
{
    if (!gen_grow(g, (void **)&g->all, &g->cap_all, g->num_all + 1, sizeof *g->all)) return NULL;
    garea *a = calloc(1, sizeof *a);
    if (!a) {
        g->failed = true;
        return NULL;
    }
    g->all[g->num_all++] = a;
    a->id = ++g->next_id;
    for (int c = 0; c < 4; c++) a->node[c] = -1;
    return a;
}

void area_build(garea *a, nm_vec3 nw, float ne_z, nm_vec3 se, float sw_z)
{
    a->nw = nw;
    a->se = se;
    a->ne_z = ne_z;
    a->sw_z = sw_z;
    a->center = nm_v3((nw.x + se.x) / 2.0f, (nw.y + se.y) / 2.0f, (nw.z + se.z) / 2.0f);
    bool valid = se.x - nw.x > 0 && se.y - nw.y > 0;
    a->inv_dx = valid ? 1.0f / (se.x - nw.x) : 0;
    a->inv_dy = valid ? 1.0f / (se.y - nw.y) : 0;
}

void area_build_from_nodes(const gen *g, garea *a)
{
    area_build(a, g->nodes[a->node[NM_NW]].pos, g->nodes[a->node[NM_NE]].pos.z, g->nodes[a->node[NM_SE]].pos,
               g->nodes[a->node[NM_SW]].pos.z);
}

float area_z(const garea *a, float x, float y)
{
    if (a->inv_dx == 0 || a->inv_dy == 0) return a->ne_z;
    float u = (x - a->nw.x) * a->inv_dx, v = (y - a->nw.y) * a->inv_dy;
    u = u >= 0 ? u : 0;
    u = u >= 1 ? 1 : u;
    v = v >= 0 ? v : 0;
    v = v >= 1 ? 1 : v;
    float north = a->nw.z + u * (a->ne_z - a->nw.z), south = a->sw_z + u * (a->se.z - a->sw_z);
    return north + v * (south - north);
}

nm_vec3 area_corner(const garea *a, int c)
{
    switch (c) {
    case NM_NW: return a->nw;
    case NM_NE: return nm_v3(a->se.x, a->nw.y, a->ne_z);
    case NM_SE: return a->se;
    default: return nm_v3(a->nw.x, a->se.y, a->sw_z);
    }
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

nm_vec3 area_closest(const garea *a, nm_vec3 p)
{
    float x = clampf(p.x, a->nw.x, a->se.x), y = clampf(p.y, a->nw.y, a->se.y);
    return nm_v3(x, y, area_z(a, x, y));
}

static nm_vec3 normalized(nm_vec3 v)
{
    float len = sqrtf(nm_dot(v, v));
    return len > 0 ? nm_scale(v, 1.0f / len) : v;
}

void area_normals(const garea *a, nm_vec3 *first, nm_vec3 *second)
{
    float dx = area_dx(a), dy = area_dy(a);
    *first = normalized(nm_cross(nm_v3(dx, 0, a->ne_z - a->nw.z), nm_v3(0, dy, a->sw_z - a->nw.z)));
    *second = normalized(nm_cross(nm_v3(-dx, 0, a->sw_z - a->se.z), nm_v3(0, -dy, a->ne_z - a->se.z)));
}

bool area_overlaps_point(const garea *a, float x, float y, float tol)
{
    return x + tol >= a->nw.x && x - tol <= a->se.x && y + tol >= a->nw.y && y - tol <= a->se.y;
}

bool area_overlaps_x(const garea *a, const garea *b) { return b->nw.x < a->se.x && b->se.x > a->nw.x; }
bool area_overlaps_y(const garea *a, const garea *b) { return b->nw.y < a->se.y && b->se.y > a->nw.y; }

/* ---- links ---- */

static int links_find(const glinks *l, const garea *a)
{
    for (uint32_t i = 0; i < l->n; i++)
        if (l->v[i] == a) return (int)i;
    return -1;
}

static bool links_remove(glinks *l, const garea *a)
{
    int i = links_find(l, a);
    if (i < 0) return false;
    l->n--;
    memmove(l->v + i, l->v + i + 1, (l->n - (uint32_t)i) * sizeof *l->v);
    return true;
}

bool area_linked(const garea *a, const garea *b, int dir) { return a == b || links_find(&a->out[dir], b) >= 0; }

static void add_incoming(gen *g, garea *a, garea *from, int dir)
{
    if (links_find(&a->in[dir], from) < 0) links_push(g, &a->in[dir], from);
}

void area_link(gen *g, garea *a, garea *b, int dir)
{
    if (a == b || links_find(&a->out[dir], b) >= 0) return;
    links_push(g, &a->out[dir], b);
    links_remove(&a->in[dir], b);
    if (links_find(&b->out[opposite(dir)], a) < 0) add_incoming(g, b, a, opposite(dir));
}

void area_unlink(gen *g, garea *a, garea *b, int dir)
{
    if (!links_remove(&a->out[dir], b)) return;
    if (area_linked(b, a, opposite(dir))) add_incoming(g, a, b, dir);
    else links_remove(&b->in[opposite(dir)], a);
}

void area_cut(gen *g, garea *a, garea *b)
{
    for (int d = 0; d < 4; d++) {
        if (!links_remove(&a->out[d], b)) continue;
        if (area_linked(b, a, opposite(d)))
            add_incoming(g, a, b, d);
        else {
            links_remove(&b->in[opposite(d)], a);
            return;                                 /* the engine's search key is spoiled here: other sides stay */
        }
    }
}

nm_vec3 area_portal(const garea *a, const garea *b, int dir, float *half)
{
    nm_vec3 c;
    if (is_horizontal(dir)) {
        float lo = clampf(fmaxf(a->nw.y, b->nw.y), a->nw.y, a->se.y);
        float hi = clampf(fminf(a->se.y, b->se.y), a->nw.y, a->se.y);
        c.x = dir == NM_WEST ? a->nw.x : a->se.x;
        c.y = (lo + hi) / 2.0f;
        *half = (hi - lo) / 2.0f;
    } else {
        float lo = clampf(fmaxf(a->nw.x, b->nw.x), a->nw.x, a->se.x);
        float hi = clampf(fminf(a->se.x, b->se.x), a->nw.x, a->se.x);
        c.x = (lo + hi) / 2.0f;
        c.y = dir == NM_NORTH ? a->nw.y : a->se.y;
        *half = (hi - lo) / 2.0f;
    }
    c.z = area_z(a, c.x, c.y);
    return c;
}

/* ---- list ---- */

void area_append(gen *g, garea *a)
{
    if (!gen_grow(g, (void **)&g->list, &g->cap_list, g->num_list + 1, sizeof *g->list)) return;
    a->pos = g->num_list;
    g->list[g->num_list++] = a;
    grid_add(g, a);
}

void area_unlist(gen *g, garea *a)
{
    for (uint32_t i = 0; i < g->num_list; i++)
        if (g->list[i] == a) {
            g->num_list--;
            memmove(g->list + i, g->list + i + 1, (g->num_list - i) * sizeof *g->list);
            return;
        }
}

/* Links are kept on both ends, so the neighbours hold every reference to the area. */
static void forget_links(garea *a)
{
    for (int d = 0; d < 4; d++)
        for (int kind = 0; kind < 2; kind++) {
            glinks *l = kind ? &a->in[d] : &a->out[d];
            for (uint32_t i = 0; i < l->n; i++)
                for (int e = 0; e < 4; e++) {
                    links_remove(&l->v[i]->out[e], a);
                    links_remove(&l->v[i]->in[e], a);
                }
            l->n = 0;
        }
}

void area_destroy(gen *g, garea *a)
{
    area_unlist(g, a);
    grid_remove(g, a);
    forget_links(a);
}

/* ---- nodes and splitting ---- */

/* Gives `to` the nodes of `from`, except its east and south borders. */
void area_assign_nodes(gen *g, const garea *from, garea *to)
{
    int32_t end = from->node[NM_NE];
    for (int32_t row = from->node[NM_NW]; row != from->node[NM_SW]; row = g->nodes[row].link[NM_SOUTH]) {
        for (int32_t n = row; n != end; n = g->nodes[n].link[NM_EAST]) g->nodes[n].area = to;
        end = g->nodes[end].link[NM_SOUTH];
    }
}

static void finish_split(gen *g, garea *old, garea *a, int cut_side)
{
    a->attr |= old->attr;
    for (int d = 0; d < 4; d++) {
        if (d == cut_side) continue;
        bool (*over)(const garea *, const garea *) = is_horizontal(d) ? area_overlaps_y : area_overlaps_x;
        for (uint32_t i = 0; i < old->out[d].n; i++) {
            garea *adj = old->out[d].v[i];
            if (over(a, adj)) {
                area_link(g, a, adj, d);
                if (area_linked(adj, old, opposite(d))) area_link(g, adj, a, opposite(d));
            }
            /* Inside the loop, so a side without links of its own loses its incoming ones, as in the engine. */
            for (uint32_t k = 0; k < old->in[d].n; k++)
                if (over(a, old->in[d].v[k])) area_link(g, old->in[d].v[k], a, opposite(d));
        }
    }
    area_append(g, a);

    if (old->node[0] < 0 && old->node[1] < 0 && old->node[2] < 0 && old->node[3] < 0) return;
    memcpy(a->node, old->node, sizeof a->node);
    int c0 = cut_side, c1 = (cut_side + 1) & 3, inward = opposite(cut_side);
    while (!area_overlaps_point(a, g->nodes[a->node[c0]].pos.x, g->nodes[a->node[c0]].pos.y, g->p.step_size / 2)) {
        int32_t n0 = g->nodes[a->node[c0]].link[inward], n1 = g->nodes[a->node[c1]].link[inward];
        if (n0 < 0 || n1 < 0) break;
        a->node[c0] = n0;
        a->node[c1] = n1;
    }
    area_assign_nodes(g, a, a);
    a->nw.z = g->nodes[a->node[NM_NW]].pos.z;
    a->ne_z = g->nodes[a->node[NM_NE]].pos.z;
    a->se.z = g->nodes[a->node[NM_SE]].pos.z;
    a->sw_z = g->nodes[a->node[NM_SW]].pos.z;
}

bool area_split(gen *g, garea *a, bool along_x, float at, garea **first, garea **second)
{
    float lo = along_x ? a->nw.y : a->nw.x, hi = along_x ? a->se.y : a->se.x;
    if (at <= lo + 1.0f || at >= hi - 1.0f) return false;
    garea *p = area_create(g), *q = area_create(g);
    if (!p || !q) return false;
    nm_vec3 se = a->se, nw = a->nw;
    if (along_x) se.y = nw.y = at;
    else se.x = nw.x = at;
    se.z = area_z(a, se.x, se.y);
    nw.z = area_z(a, nw.x, nw.y);
    area_build(p, a->nw, area_z(a, se.x, a->nw.y), se, area_z(a, a->nw.x, se.y));
    area_build(q, nw, area_z(a, a->se.x, nw.y), a->se, area_z(a, nw.x, a->se.y));
    int d = along_x ? NM_SOUTH : NM_EAST;
    area_link(g, p, q, d);
    area_link(g, q, p, opposite(d));
    finish_split(g, a, p, d);
    finish_split(g, a, q, opposite(d));
    area_destroy(g, a);
    if (first) *first = p;
    if (second) *second = q;
    return !g->failed;
}

/* ---- grid ---- */

static int32_t grid_cell(float v, float origin, int32_t count)
{
    float c = (v - origin) / GRID_CELL;
    return c < 0 ? 0 : c >= (float)count ? count - 1 : (int32_t)c;
}

void grid_create(gen *g)
{
    float x1 = 0, y1 = 0;
    for (uint32_t i = 0; i < g->num_list; i++) {
        const garea *a = g->list[i];
        if (!i || a->nw.x < g->grid_x) g->grid_x = a->nw.x;
        if (!i || a->nw.y < g->grid_y) g->grid_y = a->nw.y;
        if (!i || a->se.x > x1) x1 = a->se.x;
        if (!i || a->se.y > y1) y1 = a->se.y;
    }
    g->grid_w = (int32_t)((x1 - g->grid_x) / GRID_CELL) + 1;
    g->grid_h = (int32_t)((y1 - g->grid_y) / GRID_CELL) + 1;
    g->grid = calloc((size_t)g->grid_w * (size_t)g->grid_h, sizeof *g->grid);
    if (!g->grid) g->failed = true;
    for (uint32_t i = 0; i < g->num_list; i++) grid_add(g, g->list[i]);
}

static void grid_each(gen *g, garea *a, bool add)
{
    if (!g->grid) return;
    int32_t x0 = grid_cell(a->nw.x, g->grid_x, g->grid_w), x1 = grid_cell(a->se.x, g->grid_x, g->grid_w);
    int32_t y0 = grid_cell(a->nw.y, g->grid_y, g->grid_h), y1 = grid_cell(a->se.y, g->grid_y, g->grid_h);
    for (int32_t y = y0; y <= y1; y++)
        for (int32_t x = x0; x <= x1; x++) {
            glinks *cell = &g->grid[x + y * g->grid_w];
            if (add) links_push(g, cell, a);
            else links_remove(cell, a);
        }
}

void grid_add(gen *g, garea *a) { grid_each(g, a, true); }
void grid_remove(gen *g, garea *a) { grid_each(g, a, false); }

garea *area_at(const gen *g, nm_vec3 p, float beneath)
{
    if (!g->grid) return NULL;
    const glinks *cell = &g->grid[grid_cell(p.x, g->grid_x, g->grid_w) + grid_cell(p.y, g->grid_y, g->grid_h) * g->grid_w];
    garea *best = NULL;
    float best_z = -99999999.9f;
    for (uint32_t i = 0; i < cell->n; i++) {
        garea *a = cell->v[i];
        if (!area_overlaps_point(a, p.x, p.y, 0)) continue;
        float z = area_z(a, p.x, p.y);
        if (z > p.z + 5.0f || z < p.z - beneath || z <= best_z) continue;
        best = a;
        best_z = z;
    }
    return best;
}

/* The point is on or above this area, and no other area lies between them. The engine looks through every cell of
 * the area, not only the point's: after merging, the grid no longer lists an area in all the cells it covers. */
bool area_contains_point(const gen *g, const garea *a, nm_vec3 p)
{
    if (!area_overlaps_point(a, p.x, p.y, 0)) return false;
    float own = area_z(a, p.x, p.y);
    if (own - g->p.step_height > p.z) return false;
    int32_t x0 = grid_cell(a->nw.x, g->grid_x, g->grid_w), x1 = grid_cell(a->se.x, g->grid_x, g->grid_w);
    int32_t y0 = grid_cell(a->nw.y, g->grid_y, g->grid_h), y1 = grid_cell(a->se.y, g->grid_y, g->grid_h);
    for (int32_t y = y0; y <= y1; y++)
        for (int32_t x = x0; x <= x1; x++) {
            const glinks *cell = &g->grid[x + y * g->grid_w];
            for (uint32_t i = 0; i < cell->n; i++) {
                const garea *b = cell->v[i];
                if (b == a || !area_overlaps_point(b, p.x, p.y, 0)) continue;
                float z = area_z(b, p.x, p.y);
                if (z <= p.z && z > own) return false;
            }
        }
    return true;
}
