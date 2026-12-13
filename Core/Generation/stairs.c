/* Which areas lie on stairs (7.6). */
#include "gen.h"
#include <math.h>


#define SAMPLE_STEP 5.0f
#define FLAT_NORMAL 0.97f
#define INSET 5.0f

typedef enum answer { NO, MAYBE, YES } answer;

static bool floor_under(const gen *g, nm_vec3 p, nm_vec3 lo, nm_vec3 hi, nm_trace *t)
{
    nm_vec3 a = { p.x, p.y, p.z + g->p.duck_height }, b = { p.x, p.y, p.z - g->p.duck_height };
    nm_trace_box(g->world, a, b, lo, hi, NM_MASK_NPCSOLID, 0, true, t);
    return !t->startsolid && t->hit != NM_HIT_DISPLACEMENT;
}

/* Walks a line over the area and looks for height changes that are steps, not a slope. */
static answer stairs_along(const gen *g, nm_vec3 from, nm_vec3 to, answer so_far)
{
    if (so_far == NO || !(fabsf(from.z - to.z) > g->p.step_height)) return so_far;
    const float min_step = (float)(SAMPLE_STEP * tan(acos(g->p.slope_limit)));
    const nm_vec3 along = nm_sub(to, from);
    const bool x_axis = fabsf(along.x) > fabsf(along.y);
    const float wide = 8.0f, narrow = SAMPLE_STEP / 2;
    nm_vec3 hi = { x_axis ? wide : narrow, x_axis ? narrow : wide, 1 }, lo = { -hi.x, -hi.y, 0 };
    nm_trace t;
    if (!floor_under(g, from, lo, hi, &t)) return NO;
    float prior = t.endpos.z;
    const float inc = SAMPLE_STEP / sqrtf(along.x * along.x + along.y * along.y);
    for (float f = 0; f <= 1.0f; f += inc) {
        if (!floor_under(g, nm_add(from, nm_scale(along, f)), lo, hi, &t)) return NO;
        if (f == 0 && fabsf(t.endpos.z - from.z) > g->p.step_height) return NO;
        if (f == 1.0f && fabsf(t.endpos.z - to.z) > g->p.step_height) return NO;
        if (t.normal.z < FLAT_NORMAL) return NO;
        float rise = fabsf(t.endpos.z - prior);
        if (rise > g->p.step_height) return NO;
        if (rise >= min_step) so_far = YES;
        prior = t.endpos.z;
    }
    return so_far;
}

static nm_vec3 middle(nm_vec3 a, nm_vec3 b) { return nm_scale(nm_add(a, b), 0.5f); }

static bool on_stairs(const gen *g, const garea *a)
{
    if (area_dx(a) <= g->p.step_size && area_dy(a) <= g->p.step_size) return false;
    nm_vec3 n, m;
    area_normals(a, &n, &m);
    if (nm_dot(n, m) < 0.95f) return false;
    const nm_vec3 nw = a->nw, se = a->se, ne = area_corner(a, NM_NE), sw = area_corner(a, NM_SW);
    const nm_vec3 ix = { INSET, 0, 0 }, iy = { 0, INSET, 0 };
    const nm_vec3 a_nw = nm_add(nm_add(nw, ix), iy), a_ne = nm_add(nm_sub(ne, ix), iy);
    const nm_vec3 a_sw = nm_sub(nm_add(sw, ix), iy), a_se = nm_sub(nm_sub(se, ix), iy);
    const nm_vec3 line[6][2] = {
        { a_nw, a_ne }, { a_sw, a_se }, { a_nw, a_sw }, { a_ne, a_se },
        { nm_add(middle(nw, ne), iy), nm_sub(middle(sw, se), iy) },
        { nm_sub(middle(ne, se), ix), nm_add(middle(nw, sw), ix) },
    };
    answer r = MAYBE;
    for (int i = 0; i < 6 && r != NO; i++) r = stairs_along(g, line[i][0], line[i][1], r);
    return r == YES;
}

static void stairs_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    const gen *g = user;
    for (size_t i = begin; i < end; i++) {
        garea *a = g->list[i];
        a->attr &= ~(uint32_t)NM_NAV_STAIRS;
        if (on_stairs(g, a)) a->attr = NM_NAV_STAIRS;             /* alone: the engine drops the other flags */
    }
}

nm_status mark_stairs(gen *g) { return nm_parallel_for(g->ctx, g->num_list, 64, stairs_range, g); }
