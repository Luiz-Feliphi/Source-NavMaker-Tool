/* From raw rectangles to their final shapes (7.2 to 7.5, 7.7). */
#include "gen.h"
#include <math.h>
#include <stdlib.h>

static bool has_nodes(const garea *a)
{ return a->node[0] >= 0 || a->node[1] >= 0 || a->node[2] >= 0 || a->node[3] >= 0; }

void mark_jump_areas(gen *g)
{
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        nm_vec3 n, m;
        area_normals(a, &n, &m);
        float low = fminf(n.z, m.z);
        if (low >= g->p.slope_limit + g->p.slope_tolerance) continue;
        bool jump = low < g->p.slope_limit;
        if (!jump) {                                /* steep, but does it look like the ground at its centre? */
            float z;
            nm_vec3 ground, at = { a->center.x, a->center.y, a->center.z + g->half_height };
            jump = simple_ground(g->world, at, &z, &ground) && fabsf(ground.z - low) > g->p.slope_tolerance;
        }
        if (jump) a->attr |= NM_NAV_JUMP | NM_NAV_NO_MERGE;
    }
}

/* ---- merging ---- */

static bool on_displacement(const gen *g, const garea *a)
{
    for (int c = 0; c < 4; c++)
        if (a->node[c] >= 0 && g->nodes[a->node[c]].on_disp) return true;
    return false;
}

static bool coplanar(const gen *g, const garea *a, const garea *b)
{
    nm_vec3 an, am, bn, bm;
    area_normals(a, &an, &am);
    area_normals(b, &bn, &bm);
    bool disp = on_displacement(g, a);
    if (!disp && !(nm_dot(an, am) > 0.99f)) return false;
    if (!on_displacement(g, b) && !(nm_dot(bn, bm) > 0.99f)) return false;
    return nm_dot(an, bn) > (disp ? 0.7f : 0.99f);
}

/* Not in the engine, which compares two areas at a time: on rolling terrain many small bends add up to one area that
 * hangs far above the ground or lies under it. */
static bool follows_ground(const gen *g, const garea *a, const garea *b, int d)
{
    garea both = *a;                                /* shares the lists; only corners and heights are used */
    both.node[d] = b->node[d];
    both.node[right_of(d)] = b->node[right_of(d)];
    area_build_from_nodes(g, &both);
    const gnode *node = g->nodes;
    for (int32_t row = both.node[NM_NW], left = both.node[NM_SW];; row = node[row].link[NM_SOUTH]) {
        for (int32_t n = row; n >= 0 && node[n].pos.x <= both.se.x; n = node[n].link[NM_EAST])
            if (fabsf(area_z(&both, node[n].pos.x, node[n].pos.y) - node[n].pos.z) > g->p.step_height) return false;
        if (row == left || row < 0) return true;
    }
}

static bool mergeable(const garea *a) { return has_nodes(a) && !(a->attr & NM_NAV_NO_MERGE); }

static garea *merge_partner(const gen *g, const garea *a, int *dir)
{
    static const int order[4] = { NM_NORTH, NM_SOUTH, NM_WEST, NM_EAST };
    const float max = g->p.step_size * (float)g->p.area_max_size;
    if (!mergeable(a)) return NULL;
    for (int k = 0; k < 4; k++) {
        int d = order[k];
        for (uint32_t i = 0; i < a->out[d].n; i++) {
            garea *b = a->out[d].v[i];
            float size = is_horizontal(d) ? area_dx(a) + area_dx(b) : area_dy(a) + area_dy(b);
            if (!mergeable(b) || size > max || a->attr != b->attr) continue;
            /* Our side d runs from corner d to d + 1; the same edge of b runs from corner d - 1 to d - 2. */
            if (a->node[d] != b->node[left_of(d)] || a->node[right_of(d)] != b->node[opposite(d)]) continue;
            if (!coplanar(g, a, b) || (on_displacement(g, a) && !follows_ground(g, a, b, d))) continue;
            *dir = d;
            return b;
        }
    }
    return NULL;
}

static int by_position(const void *a, const void *b)
{
    uint32_t x = (*(garea *const *)a)->pos, y = (*(garea *const *)b)->pos;
    return (x > y) - (x < y);
}

/* Every area with a link to a, once, in list order. */
static void collect_linkers(gen *g, const garea *a, glinks *out)
{
    out->n = 0;
    for (int d = 0; d < 4; d++)
        for (int kind = 0; kind < 2; kind++) {
            const glinks *l = kind ? &a->in[d] : &a->out[d];
            for (uint32_t i = 0; i < l->n; i++) links_push(g, out, l->v[i]);
        }
    if (out->n) qsort(out->v, out->n, sizeof *out->v, by_position);
    uint32_t w = 0;
    for (uint32_t i = 0; i < out->n; i++)
        if (!w || out->v[w - 1] != out->v[i]) out->v[w++] = out->v[i];
    out->n = w;
}

static void absorb(gen *g, garea *keep, garea *gone, int d, glinks *scratch)
{
    keep->node[d] = gone->node[d];
    keep->node[right_of(d)] = gone->node[right_of(d)];
    area_build_from_nodes(g, keep);
    area_assign_nodes(g, gone, keep);
    for (int e = 0; e < 4; e++)
        for (uint32_t i = 0; i < gone->out[e].n; i++)
            if (gone->out[e].v[i] != keep) area_link(g, keep, gone->out[e].v[i], e);
    area_cut(g, keep, gone);
    collect_linkers(g, gone, scratch);
    for (uint32_t i = 0; i < scratch->n; i++) {
        garea *x = scratch->v[i];
        if (x == keep) continue;
        for (int e = 0; e < 4; e++)
            if (area_linked(x, gone, e)) {
                area_cut(g, x, gone);
                area_cut(g, x, keep);
                area_link(g, x, keep, e);
            }
    }
}

/* The engine starts again from the first area after every merge. The same choices come out when only the areas a
 * merge can have changed are looked at again, always the lowest in the list first. */
nm_status merge_areas(gen *g)
{
    uint32_t n = g->num_list, words = n / 64 + 1, merged = 0;
    uint64_t *todo = malloc(words * sizeof *todo);
    glinks scratch = { 0 };
    if (!todo) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < words; i++) todo[i] = ~0ull;
    for (uint32_t i = 0; i < n; i++) g->list[i]->pos = i;
    for (uint32_t w = 0; w < words && !g->failed;) {
        if (!todo[w]) {
            w++;
            continue;
        }
        uint32_t i = w * 64 + (uint32_t)__builtin_ctzll(todo[w]);
        int d;
        garea *a = i < n ? g->list[i] : NULL, *b = a ? merge_partner(g, a, &d) : NULL;
        if (!b) {
            todo[w] &= todo[w] - 1;
            continue;
        }
        absorb(g, a, b, d, &scratch);
        g->list[b->pos] = NULL;
        area_destroy(g, b);
        collect_linkers(g, a, &scratch);
        for (uint32_t k = 0; k < scratch.n; k++) {
            uint32_t p = scratch.v[k]->pos;
            todo[p / 64] |= 1ull << (p % 64);
            if (p / 64 < w) w = p / 64;
        }
        if (++merged % 1024 == 0) {
            if (nm_cancelled(g->ctx)) break;
            gen_progress(g, "merge", merged, 0);
        }
    }
    free(todo);
    free(scratch.v);
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (g->list[i]) g->list[w++] = g->list[i];
    g->num_list = w;
    return gen_stop(g);
}

/* ---- areas under overhangs ---- */

static void z_range(const garea *a, float *lo, float *hi)
{
    *lo = fminf(fminf(a->nw.z, a->se.z), fminf(a->ne_z, a->sw_z));
    *hi = fmaxf(fmaxf(a->nw.z, a->se.z), fmaxf(a->ne_z, a->sw_z));
}

/* True when the lower area was split. A failed split leaves the links cut, as in the engine. */
static bool split_pair(gen *g, garea *a, garea *b, int d)
{
    float alo, ahi, blo, bhi;
    z_range(a, &alo, &ahi);
    z_range(b, &blo, &bhi);
    if (!area_overlaps(a, b) || (!(alo > bhi + g->p.crouch_height) && !(blo > ahi + g->p.crouch_height))) return false;
    garea *below = blo < alo ? b : a, *above = blo < alo ? a : b;
    const int down = blo < alo ? d : opposite(d);
    const bool x = is_horizontal(down), low_side = down == NM_NORTH || down == NM_WEST;
    float lo = x ? below->nw.x : below->nw.y, hi = x ? below->se.x : below->se.y;
    float over_lo = x ? above->nw.x : above->nw.y, over_hi = x ? above->se.x : above->se.y;
    float at = over_hi < hi ? over_hi : over_lo, len = over_hi < hi ? at - lo : hi - at;
    if (len < g->p.step_size) {
        if (len < g->p.step_size * 0.3f || hi - lo <= g->p.step_size) return false;
        at += (g->p.step_size - len) * (low_side ? -1.0f : 1.0f);
    }
    bool link_down = area_linked(above, below, down);
    if (area_linked(below, above, opposite(down))) area_cut(g, below, above);
    if (link_down) area_cut(g, above, below);
    garea *first, *second;
    if (!area_split(g, below, !x, at, &first, &second)) return false;
    /* The engine also links "below" back to "above", but on the destroyed area; that link is never made (7.4). */
    if (link_down) area_link(g, above, low_side ? first : second, down);
    return true;
}

static bool split_one(gen *g)
{
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < a->out[d].n; k++)
                if (split_pair(g, a, a->out[d].v[k], d)) return true;
    }
    return false;
}

void split_under_overhangs(gen *g)
{
    while (!g->failed && !nm_cancelled(g->ctx) && split_one(g)) {}
}

/* ---- square up ---- */

static bool roughly_square(const garea *a)
{
    const float max = 3.01f;
    float aspect = area_dx(a) / area_dy(a);
    return !(aspect < 1.0f / max || aspect > max);
}

static void halve(gen *g, garea *a, bool along_x)
{
    if (roughly_square(a)) return;
    float lo = along_x ? a->nw.y : a->nw.x, hi = along_x ? a->se.y : a->se.x;
    float at = snap_to((hi - lo) / 2.0f + lo, g->p.step_size);
    garea *p, *q;
    if (fabsf(at - lo) < 0.1f || fabsf(at - hi) < 0.1f || !area_split(g, a, along_x, at, &p, &q)) return;
    halve(g, p, along_x);
    halve(g, q, along_x);
}

void square_up(gen *g)
{
    for (uint32_t i = 0; i < g->num_list && !g->failed; i++) {
        garea *a = g->list[i];                      /* splitting removes it, and the next one is skipped (7.5) */
        if (has_nodes(a) && !roughly_square(a)) halve(g, a, area_dx(a) <= area_dy(a));
    }
}

/* ---- jump areas ---- */

typedef struct bridge_job { gen *g; garea *jump; const glinks *dest; int dir; glinks seen; } bridge_job;

static void bridge(bridge_job *j, const glinks *sources)
{
    for (uint32_t i = 0; i < sources->n; i++) {
        garea *s = sources->v[i];
        if (!area_linked(s, j->jump, j->dir)) continue;
        if (s->attr & NM_NAV_JUMP) {
            bool seen = false;                      /* the engine has no guard against cycles */
            for (uint32_t k = 0; k < j->seen.n; k++) seen |= j->seen.v[k] == s;
            if (seen) continue;
            links_push(j->g, &j->seen, s);
            bridge(j, &s->in[opposite(j->dir)]);
            bridge(j, &s->out[opposite(j->dir)]);
            continue;
        }
        for (uint32_t k = 0; k < j->dest->n; k++) {
            garea *t = j->dest->v[k];
            float half;
            nm_vec3 at = area_portal(s, t, j->dir, &half);
            if ((t->attr & NM_NAV_JUMP) || half <= 0) continue;
            nm_vec3 p = area_closest(s, at), q = area_closest(t, at);
            if ((s->attr & NM_NAV_STAIRS) && p.z + j->g->p.step_height < q.z) continue;
            float dx = p.x - q.x, dy = p.y - q.y, reach = j->g->p.step_size * 3;
            if (dx * dx + dy * dy < reach * reach) area_link(j->g, s, t, j->dir);
        }
    }
}

void remove_jump_areas(gen *g)
{
    bridge_job j = { .g = g };
    for (uint32_t i = 0; g->p.jump_connections && i < g->num_list && !g->failed; i++) {
        j.jump = g->list[i];
        if (!(j.jump->attr & NM_NAV_JUMP)) continue;
        for (int in = 0; in < 4; in++) {
            j.dir = opposite(in);
            j.dest = &j.jump->out[j.dir];
            j.seen.n = 0;
            bridge(&j, &j.jump->in[in]);
            j.seen.n = 0;
            bridge(&j, &j.jump->out[in]);
        }
    }
    free(j.seen.v);
    for (uint32_t i = g->num_list; g->p.fixup_jump_areas && i-- > 0;)
        if (g->list[i]->attr & NM_NAV_JUMP) area_destroy(g, g->list[i]);
}
