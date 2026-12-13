/* Greedy rectangles over the sampled nodes (section 6). */
#include "gen.h"
#include <math.h>
#include <stdlib.h>

#define OFF_PLANE 5.0f
enum { Q_NW = 1 << NM_NW, Q_NE = 1 << NM_NE, Q_SE = 1 << NM_SE, Q_SW = 1 << NM_SW, Q_ALL = 15 };

/* How many closed cells that no area covers follow each node, itself included, to the east and to the south. */
typedef struct reach { uint8_t east, south; } reach;

static bool both_ways(const gen *g, int32_t n, int d)
{
    int32_t to = g->nodes[n].link[d];
    return to >= 0 && g->nodes[to].link[opposite(d)] == n;
}

static bool closed_cell(const gen *g, int32_t n)
{
    if (!both_ways(g, n, NM_SOUTH) || !both_ways(g, n, NM_EAST)) return false;
    int32_t e = g->nodes[n].link[NM_EAST], s = g->nodes[n].link[NM_SOUTH];
    return both_ways(g, e, NM_SOUTH) && both_ways(g, s, NM_EAST) &&
           g->nodes[e].link[NM_SOUTH] == g->nodes[s].link[NM_EAST];
}

/* Each chain of closed cells is walked once. Along a link x or y always grows, so chains have an end. */
static void measure_side(const gen *g, reach *r, uint8_t *known, bool south)
{
    const int d = south ? NM_SOUTH : NM_EAST;
    const uint8_t done = south ? 2 : 1;
    for (int32_t i = 0; i < g->num_nodes; i++) {
        if (known[i] & done) continue;
        int32_t n = i;
        uint32_t steps = 0;
        while (n >= 0 && !(known[n] & done) && closed_cell(g, n)) {
            n = g->nodes[n].link[d];
            steps++;
        }
        steps += n >= 0 && (known[n] & done) ? (south ? r[n].south : r[n].east) : 0;
        for (n = i; !(known[n] & done); n = g->nodes[n].link[d]) {
            *(south ? &r[n].south : &r[n].east) = (uint8_t)(steps < 255 ? steps : 255);
            known[n] |= done;
            if (!steps || !--steps) break;
        }
    }
}

static reach *measure_reach(gen *g)
{
    reach *r = calloc((size_t)g->num_nodes + 1, sizeof *r);
    uint8_t *known = calloc((size_t)g->num_nodes + 1, 1);
    if (!r || !known) {
        g->failed = true;
        free(r);
        r = NULL;
    } else {
        measure_side(g, r, known, false);
        measure_side(g, r, known, true);
    }
    free(known);
    return r;
}

/* Cell n is taken: the cells before it can no longer reach past it. */
static void shorten(const gen *g, reach *r, int32_t n, int back, bool south)
{
    for (uint8_t left = 1; left < 255; left++) {
        int32_t prev = g->nodes[n].link[back];
        if (prev < 0 || g->nodes[prev].link[opposite(back)] != n) return;
        uint8_t *v = south ? &r[prev].south : &r[prev].east;
        if (*v <= left) return;
        *v = left;
        n = prev;
    }
}

static bool free_of_obstacles(const gnode *n, int w, int h, int x, int y)
{
    return !((x > 0 && n->obs[NM_WEST].height > MAX_TRAVERSABLE) || (y > 0 && n->obs[NM_NORTH].height > MAX_TRAVERSABLE) ||
             (x < w - 1 && n->obs[NM_EAST].height > MAX_TRAVERSABLE) ||
             (y < h - 1 && n->obs[NM_SOUTH].height > MAX_TRAVERSABLE));
}

/* Which quadrants of a cell's node lie inside the rectangle (6.2). The order of the cases matters for 1-wide shapes. */
static int quadrants(int w, int h, int x, int y)
{
    if (y == 0) return x == 0 ? Q_SE : Q_SE | Q_SW;
    if (x == 0 && (y == h - 1 || w > 1)) return Q_SE | Q_NE;
    return Q_ALL;
}

/* Looks for a pillar between four free nodes. The answer belongs to the node, so it is kept. */
static bool crouch_cell(gen *g, gnode *n)
{
    if (!n->crouch_cell) {
        nm_trace t;
        nm_vec3 up = { n->pos.x, n->pos.y, n->pos.z + g->p.jump_height };
        nm_vec3 lo = { 0, 0, 0 }, hi = { g->p.step_size, g->p.step_size, g->p.crouch_height };
        nm_trace_box(g->world, n->pos, up, lo, hi, g->p.trace_mask, NM_WALK_THRU_EVERYTHING, true, &t);
        n->crouch_cell = t.allsolid ? 2 : 1;
    }
    return n->crouch_cell == 1;
}

static bool fits(gen *g, const reach *r, int32_t first, int w, int h)
{
    const gnode *nw = &g->nodes[first];
    if (nw->room.blocked & Q_SE) return false;
    int32_t row = first;
    for (int y = 0; y < h; y++, row = g->nodes[row].link[NM_SOUTH])
        if (r[row].east < w) return false;
    const bool crouch = nw->room.crouch & Q_SE, single = w == 1 && h == 1;
    const float dist = nm_dot(nw->normal, nw->pos);
    row = first;
    for (int y = 0; y <= h; y++, row = g->nodes[row].link[NM_SOUTH]) {
        int32_t i = row;
        for (int x = 0; x <= w; x++, i = g->nodes[i].link[NM_EAST]) {
            const gnode *n = &g->nodes[i];
            if (!single && (!free_of_obstacles(n, w, h, x, y) || fabsf(nm_dot(n->pos, nw->normal) - dist) > OFF_PLANE))
                return false;
            if (x == w || y == h) continue;
            int q = quadrants(w, h, x, y);
            if ((n->room.blocked & q) || (bool)(n->room.crouch & q) != crouch) return false;
        }
    }
    if (!crouch) return true;
    row = first;
    for (int y = 0; y < h; y++, row = g->nodes[row].link[NM_SOUTH]) {
        int32_t i = row;
        for (int x = 0; x < w; x++, i = g->nodes[i].link[NM_EAST])
            if (!crouch_cell(g, &g->nodes[i])) return false;
    }
    return true;
}

static int32_t walk_to(const gen *g, int32_t n, int d, int steps)
{
    while (steps-- > 0) n = g->nodes[n].link[d];
    return n;
}

static void build_area(gen *g, reach *r, int32_t first, int w, int h)
{
    garea *a = area_create(g);
    if (!a) return;
    a->node[NM_NW] = first;
    a->node[NM_NE] = walk_to(g, first, NM_EAST, w);
    a->node[NM_SW] = walk_to(g, first, NM_SOUTH, h);
    a->node[NM_SE] = walk_to(g, a->node[NM_SW], NM_EAST, w);
    area_build_from_nodes(g, a);
    int32_t row = first;
    for (int y = 0; y < h; y++, row = g->nodes[row].link[NM_SOUTH]) {
        int32_t i = row;
        for (int x = 0; x < w; x++, i = g->nodes[i].link[NM_EAST]) {
            g->nodes[i].area = a;
            r[i] = (reach){ 0, 0 };
            if (x == 0) shorten(g, r, i, NM_WEST, false);
            if (y == 0) shorten(g, r, i, NM_NORTH, true);
        }
    }
    if (g->nodes[first].room.crouch & Q_SE) a->attr |= NM_NAV_CROUCH;
    for (int c = 0; c < 4; c++) {                   /* side c starts at corner c; the side before it ends there */
        const gnode *n = &g->nodes[a->node[c]];
        if (n->obs[right_of(c)].height > MAX_TRAVERSABLE || n->obs[opposite(c)].height > MAX_TRAVERSABLE)
            a->attr |= NM_NAV_NO_MERGE;
    }
    area_append(g, a);
}

nm_status build_rectangles(gen *g)
{
    reach *r = measure_reach(g);
    int32_t *open = malloc(((size_t)g->num_nodes + 1) * sizeof *open), num = 0;
    if (!open) g->failed = true;
    for (int32_t i = g->num_nodes - 1; open && r && i >= 0; i--)            /* newest first */
        if (r[i].east && r[i].south) open[num++] = i;
    int w = g->p.area_max_size, h = w, total = w * 2;
    for (int round = 0; w > 0 && h > 0 && gen_stop(g) == NM_OK; round++) {
        int32_t kept = 0;
        for (int32_t k = 0; k < num; k++) {
            int32_t i = open[k];
            if (!r[i].east) continue;                                       /* covered: leave it out from now on */
            if (r[i].east >= w && r[i].south >= h && fits(g, r, i, w, h)) {
                build_area(g, r, i, w, h);
                continue;
            }
            open[kept++] = i;
        }
        num = kept;
        if (w >= h) w--;
        else h--;
        gen_progress(g, "areas", (uint64_t)round + 1, (uint64_t)total - 1);
    }
    free(open);
    free(r);
    grid_create(g);
    return gen_stop(g);
}
