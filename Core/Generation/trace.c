/* The sampler's traces and the walk between two grid points (3.1, 3.4, 3.5, 4.4). */
#include "gen.h"
#include <math.h>

/* Halves go away from zero. The engine's units are whole numbers, where this equals its integer arithmetic. */
float snap_to(float v, float unit)
{
    return unit * truncf(truncf(v + (v < 0 ? -0.5f : 0.5f) * unit) / unit);
}

bool is_clear(const nm_trace *t) { return t->fraction == 1.0f && !t->startsolid; }

void hull(const gen *g, nm_vec3 a, nm_vec3 b, nm_trace *t)
{
    nm_trace_box(g->world, a, b, g->hull_lo, g->hull_hi, g->p.trace_mask, NM_WALK_THRU_EVERYTHING, true, t);
}

void hull_plain(const gen *g, nm_vec3 a, nm_vec3 b, nm_trace *t)
{
    nm_trace_box(g->world, a, b, g->hull_lo, g->hull_hi, g->p.trace_mask, 0, true, t);
}

static bool stay_on_floor(const gen *g, float limit, nm_trace *t)
{
    nm_vec3 a = t->endpos, b = a;
    b.z -= limit;
    hull(g, a, b, t);
    return !t->startsolid && t->fraction < 1.0f && t->normal.z >= g->p.slope_limit;
}

/* Walks from start towards end, stepping up to step_height whenever something stops it. On success t is the floor
 * at the end point. On failure t is the trace that failed: the sampler reads its surface. */
bool trace_adjacent(const gen *g, nm_vec3 start, nm_vec3 end, float limit, nm_trace *t)
{
    for (bool first = true;; first = false) {
        hull(g, start, end, t);
        if (t->startsolid) return false;
        if (t->endpos.x == end.x && t->endpos.y == end.y) return stay_on_floor(g, limit, t);
        float dx = start.x - t->endpos.x, dy = start.y - t->endpos.y;
        if (!first && dx * dx + dy * dy < 1.0f) return false;
        if (!stay_on_floor(g, limit, t)) return false;
        nm_vec3 up = t->endpos;
        up.z += g->p.step_height;
        hull(g, t->endpos, up, t);
        start = t->endpos;
        end.z = start.z;
        limit = g->p.death_drop;                    /* the engine forgets the caller's limit here */
    }
}

bool simple_ground(const nm_world *w, nm_vec3 p, float *z, nm_vec3 *normal)
{
    nm_trace t;
    nm_vec3 down = { p.x, p.y, p.z - 9999.9f };
    nm_trace_line(w, p, down, NM_MASK_NPCSOLID_BRUSHONLY, 0, true, &t);
    if (t.startsolid) return false;
    *z = t.endpos.z;
    *normal = t.normal;
    return true;
}
