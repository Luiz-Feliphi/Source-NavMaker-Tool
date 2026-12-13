/* Narrow areas on top of fences, railings and thin walls (7.8). */
#include "gen.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>

#define MIN_WIDTH 10.0f                              /* MinObstacleAreaWidth */

static void widen(float *start, float *end, float max)
{
    float width = *end - *start;
    if (width >= MIN_WIDTH) return;
    *start = fmaxf(*start - (MIN_WIDTH - width) / 2, 0);
    *end = *start + MIN_WIDTH;
    if (*end > max) {
        *start -= *end - max;
        *end = max;
    }
}

static void swap(float *a, float *b)
{
    float t = *a;
    *a = *b;
    *b = t;
}

/* ---- 7.8.1: cells with an obstacle inside are moved up onto it ---- */

typedef struct blockage { float top[2], start; int dir; bool found, near_stairs; } blockage;

static blockage find_blockage(const gen *g, const garea *a)
{
    blockage best = { .start = g->p.step_size };
    float highest = -FLT_MAX;
    for (int d = 0; d < 4; d++) {
        float top[2] = { -FLT_MAX, -FLT_MAX }, start = g->p.step_size;
        int blocked = 0, need = 2;
        for (int e = 0; e < 2; e++) {                              /* the left edge, then the right one */
            int32_t n = a->node[e ? opposite(d) : left_of(d)];
            if (n < 0 || g->nodes[n].obs[d].height <= MAX_TRAVERSABLE) continue;
            blocked++;
            top[e] = g->nodes[n].pos.z + g->nodes[n].obs[d].height;
            start = fminf(start, g->nodes[n].obs[d].start);
        }
        for (uint32_t i = 0; i < a->out[d].n; i++)
            if (a->out[d].v[i]->attr & NM_NAV_STAIRS) {
                best.near_stairs = true;
                need = 1;
                break;
            }
        if (blocked < need || fmaxf(top[0], top[1]) <= highest) continue;
        highest = fmaxf(top[0], top[1]);
        best.found = true;
        best.top[0] = top[0];
        best.top[1] = top[1];
        best.dir = d;
        best.start = start;
    }
    return best;
}

static void raise_area(gen *g, garea *a, blockage b)
{
    float start = b.start, end = b.start;                          /* the engine loses the real end (7.8.1) */
    widen(&start, &end, g->p.step_size);
    nm_vec3 nw = a->nw, se = a->se;
    switch (b.dir) {
    case NM_NORTH:
        nw.y = a->se.y - end;
        se.y = a->se.y - start;
        break;
    case NM_SOUTH:
        nw.y = a->nw.y + start;
        se.y = a->nw.y + end;
        break;
    case NM_EAST:                                                  /* a missing break: against the west side */
        se.x = a->nw.x + end - start;
        break;
    default:
        nw.x = a->se.x - end;
        se.x = a->se.x - start;
        break;
    }
    if (b.dir != NM_NORTH) swap(&b.top[0], &b.top[1]);
    nw.z = b.top[0];
    se.z = b.top[1];
    grid_remove(g, a);
    area_build(a, nw, b.top[1], se, b.top[0]);
    grid_add(g, a);
    for (int side = 0; side < 2; side++) {
        int d = side ? right_of(b.dir) : left_of(b.dir);
        while (a->out[d].n) {
            garea *other = a->out[d].v[0];
            area_cut(g, a, other);
            area_cut(g, other, a);
        }
    }
    a->attr = (a->attr | NM_NAV_NO_MERGE | NM_NAV_OBSTACLE_TOP) & ~(uint32_t)NM_NAV_JUMP;
    for (int c = 0; c < 4; c++) a->node[c] = -1;
}

static void raise_areas(gen *g)
{
    glinks doomed = { 0 };
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        if (area_dx(a) != g->p.step_size || area_dy(a) != g->p.step_size) continue;
        blockage b = find_blockage(g, a);
        if (b.found && b.near_stairs) links_push(g, &doomed, a);
        else if (b.found) raise_area(g, a, b);
    }
    for (uint32_t i = 0; i < doomed.n; i++) area_destroy(g, doomed.v[i]);
    free(doomed.v);
}

/* ---- 7.8.2: a new area on the obstacle between two linked areas ---- */

/* Two cells apart, with the node between them standing on the obstacle. */
static bool obstacle_node(const gen *g, const gnode *n, const garea *other, int d, obstacle *o)
{
    if (area_contains_point(g, other, n->pos) || n->link[d] < 0) return false;
    const gnode *top = &g->nodes[n->link[d]];
    float rise = top->pos.z - n->pos.z;
    if (!(rise > MAX_TRAVERSABLE)) return false;
    if (area_contains_point(g, other, top->pos) && fabsf(top->pos.z - area_z(other, top->pos.x, top->pos.y)) < 2.0f)
        return false;
    if (top->link[d] < 0) return false;
    const gnode *far = &g->nodes[top->link[d]];
    if (!area_contains_point(g, other, far->pos) || !(fabsf(n->pos.z - far->pos.z) <= MAX_TRAVERSABLE)) return false;
    *o = (obstacle){ rise, g->p.step_size - MIN_WIDTH / 2, g->p.step_size + MIN_WIDTH / 2 };
    return true;
}

static bool add_top(gen *g, garea *a, garea *other, int d, bool two_cells)
{
    float half, lowest = FLT_MAX, highest = 0, dmin = g->p.step_size, dmax = 0;
    float first = 0, last = 0, z_first = 0, z_last = 0;
    nm_vec3 c = area_portal(a, other, d, &half);
    if (half <= 0) return false;
    for (int32_t i = a->node[d]; i >= 0; i = g->nodes[i].link[right_of(d)]) {
        const gnode *n = &g->nodes[i];
        float dx = n->pos.x - c.x, dy = n->pos.y - c.y;
        if (dx * dx + dy * dy < (half + 1.0f) * (half + 1.0f)) {
            obstacle o = n->obs[d];
            if (two_cells) {
                o.height = 0;
                obstacle_node(g, n, other, d, &o);
            }
            lowest = fminf(lowest, o.height);
            highest = fmaxf(highest, o.height);
            dmin = fminf(dmin, o.start);
            dmax = fmaxf(dmax, o.end);
            if (first == 0) {
                first = o.height;
                z_first = n->pos.z;
            }
            last = o.height;
            z_last = n->pos.z;
        }
        if (i == a->node[right_of(d)]) break;
    }
    if (highest <= MAX_TRAVERSABLE || lowest <= MAX_TRAVERSABLE) return false;
    if (highest > first && highest > last) first = last = highest;
    if (d == NM_SOUTH || d == NM_WEST) {
        swap(&first, &last);
        swap(&z_first, &z_last);
    }
    widen(&dmin, &dmax, g->p.step_size * (two_cells ? 2 : 1));
    float width = dmax - dmin;
    c = moved(c, d, dmin + width / 2);
    float hx = is_horizontal(d) ? width / 2 : half, hy = is_horizontal(d) ? half : width / 2;
    garea *top = area_create(g);
    if (!top) return false;
    area_build(top, nm_v3(c.x - hx, c.y - hy, z_first + first), z_last + last,
               nm_v3(c.x + hx, c.y + hy, z_last + last), z_first + first);
    area_append(g, top);
    top->attr = a->attr | NM_NAV_NO_MERGE | NM_NAV_OBSTACLE_TOP;
    area_cut(g, a, other);
    area_link(g, a, top, d);
    area_link(g, top, a, opposite(d));
    area_link(g, top, other, d);
    if (area_linked(other, a, opposite(d))) {
        area_cut(g, other, a);
        area_link(g, other, top, opposite(d));
    }
    return true;
}

static void create_tops(gen *g)
{
    const uint32_t skip = NM_NAV_JUMP | NM_NAV_OBSTACLE_TOP;
    for (uint32_t i = 0; i < g->num_list && !g->failed; i++) {
        garea *a = g->list[i];
        if (a->attr & skip) return;                                /* ends the whole stage, as in the engine */
        for (int d = 0; d < 4; d++) {
            uint32_t n = a->out[d].n;                              /* read once: the list changes below */
            for (uint32_t k = 0; k < n && k < a->out[d].n; k++) {
                garea *other = a->out[d].v[k];
                if (other->attr & skip) continue;
                if (!add_top(g, a, other, d, false)) add_top(g, a, other, d, true);
            }
        }
    }
}

/* ---- 7.8.3 ---- */

static bool holds(const garea *a, const garea *b)
{
    return a->nw.x <= b->nw.x && a->se.x >= b->se.x && a->nw.y <= b->nw.y && a->se.y >= b->se.y &&
           a->nw.z <= b->nw.z && a->se.z >= b->se.z;
}

static void drop_overlapping(gen *g)
{
    glinks tops = { 0 };
    for (uint32_t i = 0; i < g->num_list; i++)
        if (g->list[i]->attr & NM_NAV_OBSTACLE_TOP) links_push(g, &tops, g->list[i]);
    uint8_t *drop = calloc((size_t)tops.n + 1, 1);
    if (!drop) g->failed = true;
    for (uint32_t i = 0; drop && i < tops.n; i++) {
        garea *a = tops.v[i];
        nm_vec3 n, m;
        area_normals(a, &n, &m);
        if (fminf(n.z, m.z) < g->p.slope_limit) drop[i] = 1;
        for (uint32_t k = i + 1; k < tops.n; k++) {
            garea *b = tops.v[k];
            if (!area_overlaps(a, b)) continue;
            bool keep_a = holds(a, b) || (!holds(b, a) && area_dx(a) * area_dy(a) > area_dx(b) * area_dy(b));
            drop[keep_a ? k : i] = 1;
        }
    }
    for (uint32_t i = 0; drop && i < tops.n; i++)
        if (drop[i]) area_destroy(g, tops.v[i]);
    free(drop);
    free(tops.v);
}

void obstacle_tops(gen *g)
{
    if (!g->p.obstacle_tops) return;
    raise_areas(g);
    create_tops(g);
    drop_overlapping(g);
}
