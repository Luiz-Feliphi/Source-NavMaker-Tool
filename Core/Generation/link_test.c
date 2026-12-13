/* Can a mover really go from one area to the next? Not an engine function: the engine only tests a point-thin
 * hull while sampling. The diagnostics and the optimizer use this one on any mesh, also on edited ones.
 *
 * The body is a box as wide as the mover that starts at step height: what is lower can be stepped over. It goes up,
 * across the shared side and down to the other area. */
#include "gen.h"
#include <math.h>

#define RISE_STEP 8.0f

typedef struct crossing {
    const nm_world *world;
    const nm_gen_params *p;
    const nm_area *a, *b;
    int dir;
    float lo, hi;                                   /* shared stretch of the side */
} crossing;

static bool sweep(const crossing *c, nm_vec3 a, nm_vec3 b, float width, nm_trace *t)
{
    const float low = fminf(c->p->step_height, c->p->crouch_height / 2);
    nm_vec3 lo = { -width / 2, -width / 2, low }, hi = { width / 2, width / 2, c->p->crouch_height };
    nm_trace_box(c->world, a, b, lo, hi, c->p->trace_mask, NM_WALK_THRU_EVERYTHING, true, t);
    return is_clear(t);
}

/* A point of the area at `at` along the side, `depth` behind the edge the mover crosses, or the area's middle when
 * the area is thinner than that. */
static nm_vec3 stand(const nm_area *a, int dir, float at, float depth, bool leaving)
{
    const bool x = is_horizontal(dir), low_edge = (dir == NM_NORTH || dir == NM_WEST) == leaving;
    const float lo = x ? a->nw.x : a->nw.y, hi = x ? a->se.x : a->se.y;
    depth = fminf(depth, (hi - lo) / 2);
    const float v = low_edge ? lo + depth : hi - depth;
    nm_vec3 p = { x ? v : at, x ? at : v, 0 };
    p.z = nm_area_z(a, p.x, p.y);
    return p;
}

static bool passes_to(const crossing *c, float at, float depth, float width)
{
    const nm_vec3 from = stand(c->a, c->dir, at, width / 2, true), to = stand(c->b, c->dir, at, depth, false);
    nm_trace t;
    if (fabsf(to.z - from.z) <= c->p->step_height * 2 && sweep(c, from, to, width, &t)) return true;
    const float base = fmaxf(from.z, to.z);
    for (float top = base; top - from.z <= c->p->climb_height; top += RISE_STEP) {
        nm_vec3 a = { from.x, from.y, top }, b = { to.x, to.y, top };
        if (!sweep(c, from, a, width, &t)) return false;                       /* a ceiling: higher is no better */
        if (!sweep(c, a, b, width, &t)) continue;
        if (sweep(c, b, to, width, &t) || (!t.startsolid && t.endpos.z <= to.z + c->p->step_height)) return true;
    }
    return false;
}

/* The floor of a ledge often ends a little after its area: who jumps down lands further out. */
static bool passes(const crossing *c, float at, float width)
{
    if (passes_to(c, at, width / 2, width)) return true;
    const float drop = stand(c->a, c->dir, at, 0, true).z - stand(c->b, c->dir, at, 0, false).z;
    for (int i = 1; i <= 3 && drop > c->p->step_height; i++)
        if (passes_to(c, at, width / 2 + (float)i * c->p->step_size / 2, width)) return true;
    return false;
}

static bool passes_anywhere(const crossing *c, float width, float spacing, float *stretch)
{
    const int n = (int)ceilf((c->hi - c->lo) / spacing);
    float run = 0, best = 0;
    bool any = false;
    for (int i = 0; i < n; i++) {
        /* From the middle outwards when one hit is enough, else in order to measure the stretch. */
        const int k = stretch ? i : n / 2 + (i % 2 ? -(i + 1) / 2 : i / 2);
        const float at = c->lo + (c->hi - c->lo) * ((float)k + 0.5f) / (float)n;
        if (k < 0 || k >= n) continue;
        if (!passes(c, at, width)) {
            run = 0;
            continue;
        }
        if (!stretch) return true;
        any = true;
        run += (c->hi - c->lo) / (float)n;
        best = fmaxf(best, run);
    }
    if (stretch) *stretch = best;
    return any;
}

nm_link nm_test_link(const nm_world *world, const nm_gen_params *p, const nm_area *a, const nm_area *b, int dir,
                     float *width)
{
    if (width) *width = 0;
    if (a == b || dir < 0 || dir >= NM_NUM_DIRS) return NM_LINK_NOT_ADJACENT;
    const bool x = is_horizontal(dir), low = dir == NM_NORTH || dir == NM_WEST;
    crossing c = { world, p, a, b, dir, x ? fmaxf(a->nw.y, b->nw.y) : fmaxf(a->nw.x, b->nw.x),
                   x ? fminf(a->se.y, b->se.y) : fminf(a->se.x, b->se.x) };
    const float edge = x ? (low ? a->nw.x : a->se.x) : (low ? a->nw.y : a->se.y);
    const float near = x ? (low ? b->se.x : b->nw.x) : (low ? b->se.y : b->nw.y);
    const float away = x ? (low ? b->nw.x : b->se.x) : (low ? b->nw.y : b->se.y);
    const float gap = low ? edge - near : near - edge, beyond = low ? edge - away : away - edge;
    /* Jump-down links reach half a step plus four steps away (findFirstAreaInDirection). */
    if (!(c.hi - c.lo > 0.1f) || gap > 4.5f * p->step_size + 0.1f || beyond <= 0.1f) return NM_LINK_NOT_ADJACENT;

    float rise = INFINITY, drop = INFINITY;
    for (int i = 0; i <= 2; i++) {
        const float at = c.lo + (c.hi - c.lo) * (float)i * 0.5f;
        const float dz = stand(b, dir, at, 0, false).z - stand(a, dir, at, 0, true).z;
        rise = fminf(rise, dz);
        drop = fminf(drop, -dz);
    }
    if (rise > p->climb_height) return NM_LINK_TOO_HIGH;
    if (drop > p->death_drop) return NM_LINK_TOO_LOW;

    const float spacing = p->step_size / 2;
    float stretch = 0;
    if (passes_anywhere(&c, p->human_width, spacing, width ? &stretch : NULL)) {
        if (width) *width = stretch + p->human_width;
        return NM_LINK_OK;
    }
    for (float w = p->human_width * 0.75f; w >= p->human_width * 0.25f; w -= p->human_width * 0.25f)
        if (passes_anywhere(&c, w, spacing, NULL)) {
            if (width) *width = w;
            return NM_LINK_TOO_NARROW;
        }
    if (passes_anywhere(&c, 2 * HULL_HALF, spacing, NULL)) {
        if (width) *width = 2 * HULL_HALF;
        return NM_LINK_TOO_NARROW;
    }
    return NM_LINK_BLOCKED;
}
