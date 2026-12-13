/* The area grid, and the checks that look only at the areas: overlap, size, possible merges. */
#include "diagnose.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MERGE_TOLERANCE 1.0f                        /* a height difference nobody can feel */
#define MAX_RATIO 3.01f                             /* SquareUpAreas splits what is longer than this */

/* ---- grid ---- */

int grid_cell(const areagrid *g, float v, bool y)
{
    const float c = floorf((v - (y ? g->y0 : g->x0)) / g->cell);
    const int n = y ? g->h : g->w;
    return c < 0 ? 0 : c >= (float)n ? n - 1 : (int)c;
}

static uint64_t count_cells(const diag *d, areagrid *g)
{
    uint64_t n = 0;
    for (uint32_t i = 0; i < d->m->num_areas; i++) {
        const nm_area *a = &d->m->areas[i];
        if (d->usable[i])
            n += (uint64_t)(grid_cell(g, a->se.x, false) - grid_cell(g, a->nw.x, false) + 1) *
                 (uint64_t)(grid_cell(g, a->se.y, true) - grid_cell(g, a->nw.y, true) + 1);
    }
    return n;
}

static void fill_grid(const diag *d, areagrid *g)
{
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < d->m->num_areas; i++) {
            const nm_area *a = &d->m->areas[i];
            if (!d->usable[i]) continue;
            for (int y = grid_cell(g, a->nw.y, true); y <= grid_cell(g, a->se.y, true); y++)
                for (int x = grid_cell(g, a->nw.x, false); x <= grid_cell(g, a->se.x, false); x++) {
                    uint32_t *c = &g->first[y * g->w + x + 1];
                    if (pass) g->area[(*c)++] = i;
                    else (*c)++;
                }
        }
        if (pass) return;
        const int cells = g->w * g->h;              /* counts -> starts, each kept one place on for the filling */
        for (int c = 0, sum = 0; c < cells; c++) {
            const int count = (int)g->first[c + 1];
            g->first[c + 1] = (uint32_t)sum;
            sum += count;
        }
    }
}

nm_status build_grid(diag *d)
{
    float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (uint32_t i = 0; i < d->m->num_areas; i++) {
        const nm_area *a = &d->m->areas[i];
        if (!d->usable[i]) continue;
        x0 = fminf(x0, a->nw.x);
        y0 = fminf(y0, a->nw.y);
        x1 = fmaxf(x1, a->se.x);
        y1 = fmaxf(y1, a->se.y);
    }
    areagrid g = { .w = 1, .h = 1, .cell = 1 };
    if (x1 > x0) {
        g.x0 = x0;
        g.y0 = y0;
        g.cell = fmaxf(8 * d->p.step_size, fmaxf(x1 - x0, y1 - y0) / 500);
        for (;; g.cell *= 2) {                      /* coarser until a damaged file full of huge areas fits too */
            g.w = (int)((x1 - x0) / g.cell) + 1;
            g.h = (int)((y1 - y0) / g.cell) + 1;
            if (count_cells(d, &g) <= 4000000 || g.w * g.h == 1) break;
        }
    }
    g.first = calloc((size_t)g.w * (size_t)g.h + 2, sizeof *g.first);
    g.area = malloc((size_t)(count_cells(d, &g) + 1) * sizeof *g.area);
    d->grid = g;
    if (!g.first || !g.area) return NM_ERR_MEMORY;
    fill_grid(d, &g);
    return NM_OK;
}

uint32_t area_near(const diag *d, float x, float y, float z, float reach, float margin)
{
    const areagrid *g = &d->grid;
    uint32_t best = NONE;
    for (int cy = grid_cell(g, y - margin, true); cy <= grid_cell(g, y + margin, true); cy++)
        for (int cx = grid_cell(g, x - margin, false); cx <= grid_cell(g, x + margin, false); cx++)
            for (uint32_t k = g->first[cy * g->w + cx]; k < g->first[cy * g->w + cx + 1]; k++) {
                const nm_area *a = &d->m->areas[g->area[k]];
                if (x < a->nw.x - margin || x > a->se.x + margin || y < a->nw.y - margin || y > a->se.y + margin) continue;
                const float dz = fabsf(nm_area_z(a, x, y) - z);
                if (dz > reach || (dz == reach && best != NONE && g->area[k] >= best)) continue;
                reach = dz;
                best = g->area[k];
            }
    return best;
}

/* ---- sides ---- */

static float edge_of(const nm_area *a, int dir)
{
    return dir == NM_NORTH ? a->nw.y : dir == NM_EAST ? a->se.x : dir == NM_SOUTH ? a->se.y : a->nw.x;
}

bool facing(const nm_area *a, const nm_area *b, int dir, float *lo, float *hi, float *gap)
{
    const bool x = is_x(dir);
    const float sign = dir == NM_EAST || dir == NM_SOUTH ? 1.0f : -1.0f;
    *lo = x ? fmaxf(a->nw.y, b->nw.y) : fmaxf(a->nw.x, b->nw.x);
    *hi = x ? fminf(a->se.y, b->se.y) : fminf(a->se.x, b->se.x);
    *gap = sign * (edge_of(b, (dir + 2) & 3) - edge_of(a, dir));
    return *hi > *lo && sign * (edge_of(b, dir) - edge_of(a, dir)) > 0;
}

nm_vec3 side_point(const nm_area *a, int dir, float at)
{
    const float e = edge_of(a, dir);
    nm_vec3 p = { is_x(dir) ? e : at, is_x(dir) ? at : e, 0 };
    p.z = nm_area_z(a, p.x, p.y);
    return p;
}

/* ---- checks ---- */

/* Ground given to two areas makes the engine pick either one for the same spot. */
static void check_overlap(diag *d, uint32_t i, uint32_t k, int worker)
{
    const nm_area *a = &d->m->areas[i], *b = &d->m->areas[k];
    const float x0 = fmaxf(a->nw.x, b->nw.x), x1 = fminf(a->se.x, b->se.x);
    const float y0 = fmaxf(a->nw.y, b->nw.y), y1 = fminf(a->se.y, b->se.y);
    if (x1 - x0 <= 1 || y1 - y0 <= 1) return;
    if ((a->attributes | b->attributes) & NM_NAV_OBSTACLE_TOP) return;         /* lies over its neighbours by design */
    const nm_vec3 at = { (x0 + x1) / 2, (y0 + y1) / 2, nm_area_z(a, (x0 + x1) / 2, (y0 + y1) / 2) };
    if (fabsf(nm_area_z(b, at.x, at.y) - at.z) > d->p.step_height) return;
    const double shared = (double)(x1 - x0) * (y1 - y0), least = fmin(d->surface[i], d->surface[k]);
    add_issue(d, worker, (nm_issue){ .kind = NM_ISSUE_OVERLAP, .severity = shared >= least / 2 ? NM_SEV_MEDIUM : NM_SEV_LOW,
                                     .area = a->id, .other = b->id, .dir = -1, .pos = at, .value = (float)shared });
}

static void check_overlaps(diag *d, uint32_t i, int worker)
{
    const areagrid *g = &d->grid;
    const nm_area *a = &d->m->areas[i];
    const int ax = grid_cell(g, a->nw.x, false), ay = grid_cell(g, a->nw.y, true);
    for (int y = ay; y <= grid_cell(g, a->se.y, true); y++)
        for (int x = ax; x <= grid_cell(g, a->se.x, false); x++)
            for (uint32_t e = g->first[y * g->w + x]; e < g->first[y * g->w + x + 1]; e++) {
                const uint32_t k = g->area[e];
                const nm_area *b = &d->m->areas[k];
                /* Every pair once: in the first cell that holds both. */
                if (k <= i || x != (ax > grid_cell(g, b->nw.x, false) ? ax : grid_cell(g, b->nw.x, false)) ||
                    y != (ay > grid_cell(g, b->nw.y, true) ? ay : grid_cell(g, b->nw.y, true))) continue;
                check_overlap(d, i, k, worker);
            }
}

/* The generator's smallest pieces are useful: corner areas of half a step, and the strips on obstacles. */
static void check_tiny(diag *d, uint32_t i, int worker)
{
    const nm_area *a = &d->m->areas[i];
    const float least = d->p.step_size / 2 - 0.1f;
    const bool flat = !d->usable[i];
    if (!flat && ((a->attributes & NM_NAV_OBSTACLE_TOP) || d->surface[i] >= least * least)) return;
    add_issue(d, worker, (nm_issue){ .kind = NM_ISSUE_TINY, .severity = flat ? NM_SEV_MEDIUM : NM_SEV_LOW, .area = a->id,
                                     .dir = -1, .pos = nm_area_center(a), .value = (float)d->surface[i] });
}

static bool same_ids(const nm_ids *a, const nm_ids *b)
{
    return a->count == b->count && (!a->count || !memcmp(a->v, b->v, a->count * sizeof *a->v));
}

static bool same_nature(const nm_area *a, const nm_area *b)
{
    return a->attributes == b->attributes && !(a->attributes & (NM_NAV_NO_MERGE | NM_NAV_OBSTACLE_TOP)) &&
           a->place == b->place && a->custom_size == b->custom_size &&
           (!a->custom_size || !memcmp(a->custom, b->custom, a->custom_size)) &&
           same_ids(&a->ladders_up, &b->ladders_up) && same_ids(&a->ladders_down, &b->ladders_down);
}

static float between(float a, float b, float t) { return a + (b - a) * t; }

/* Nothing stands on the side between them: a wall or a door frame there would end up inside the merged area. */
static bool open_side(const diag *d, const nm_area *a, const nm_area *b, int dir, float side)
{
    float there = 0, back = 0;
    return nm_test_link(d->world, &d->p, a, b, dir, &there) == NM_LINK_OK &&
           nm_test_link(d->world, &d->p, b, a, (dir + 2) & 3, &back) == NM_LINK_OK &&
           fminf(there, back) >= side - d->p.step_size;                /* the body cannot stand against a side wall */
}

/* b lies on the east or south side of a and shares that whole side. */
static void check_redundant(diag *d, uint32_t i, uint32_t k, int dir, int worker)
{
    const nm_area *a = &d->m->areas[i], *b = &d->m->areas[k];
    float lo, hi, gap;
    if (!d->usable[k] || !same_nature(a, b) || !linked(d, k, i, (dir + 2) & 3) || !facing(a, b, dir, &lo, &hi, &gap)) return;
    const float width = is_x(dir) ? dy_of(a) : dx_of(a), la = is_x(dir) ? dx_of(a) : dy_of(a);
    const float lb = is_x(dir) ? dx_of(b) : dy_of(b), len = la + lb;
    if (fabsf(gap) > 0.1f || hi - lo < width - 0.1f || hi - lo < (is_x(dir) ? dy_of(b) : dx_of(b)) - 0.1f) return;
    if (len > (float)d->p.area_max_size * d->p.step_size || fmaxf(len / width, width / len) > MAX_RATIO) return;
    /* Heights of the side that disappears, from both areas and from the merged one. */
    const int far0 = (dir + 2) & 3;                                    /* a's far side runs far0 .. far0 + 1 */
    const float a0 = nm_area_corner(a, (far0 + 1) & 3).z, a1 = nm_area_corner(a, far0).z;
    const float b0 = nm_area_corner(b, dir).z, b1 = nm_area_corner(b, (dir + 1) & 3).z;
    const float s0 = nm_area_corner(a, dir).z, s1 = nm_area_corner(a, (dir + 1) & 3).z;
    const float o0 = nm_area_corner(b, (far0 + 1) & 3).z, o1 = nm_area_corner(b, far0).z;
    const float m0 = between(a0, b0, la / len), m1 = between(a1, b1, la / len);
    if (fmaxf(fabsf(m0 - s0), fabsf(m1 - s1)) > MERGE_TOLERANCE || fmaxf(fabsf(m0 - o0), fabsf(m1 - o1)) > MERGE_TOLERANCE)
        return;
    if (!open_side(d, a, b, dir, width)) return;
    add_issue(d, worker, (nm_issue){ .kind = NM_ISSUE_REDUNDANT, .severity = NM_SEV_INFO, .area = a->id, .other = b->id,
                                     .dir = (int8_t)dir, .pos = side_point(a, dir, (lo + hi) / 2), .value = (float)d->surface[k] });
}

void check_shapes(void *user, size_t begin, size_t end, int worker)
{
    diag *d = user;
    for (uint32_t i = (uint32_t)begin; i < end; i++) {
        check_tiny(d, i, worker);
        if (!d->usable[i]) continue;
        check_overlaps(d, i, worker);
        for (uint32_t k = d->out.first[i]; k < d->out.first[i + 1]; k++)
            if (d->out.v[k].dir == NM_EAST || d->out.v[k].dir == NM_SOUTH)
                check_redundant(d, i, d->out.v[k].to, d->out.v[k].dir, worker);
    }
    quality_tick(d, end - begin);
}
