/* Sampling (sections 4 and 5): the engine's walk over the grid, depth first. One thread on purpose. Computing the
 * steps ahead in parallel was tried: twice the traces, and 12 threads gained 0.3 s on gm_construct and lost 1 s on
 * gm_flatgrass, where the memory for 1.5 million nodes costs more than the traces. */
#include "gen.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define COMMUTATIVE 50.0f                           /* smaller height changes link both ways at once */

typedef struct step {
    nm_vec3 to, normal;
    obstacle obs;
    bool ok, on_disp;
} step;

/* ---- one step: pure functions ---- */

/* Is there a lower height than h_found that had an obstacle thinner than the cell? The last one wins (4.5). */
static void thin_obstacle(const gen *g, nm_vec3 cur, nm_vec3 target, float h_found, obstacle *o)
{
    for (float h = h_found - 1.0f; h >= g->p.step_height; h -= 1.0f) {
        nm_vec3 a = { cur.x, cur.y, cur.z + h }, b = { target.x, target.y, cur.z + h };
        nm_trace t, r;
        hull(g, a, b, &t);
        nm_vec3 from = nm_sub(t.endpos, a);
        if (nm_dot(from, from) > g->p.step_size * g->p.step_size) continue;
        hull(g, b, a, &r);
        nm_vec3 to = nm_sub(r.endpos, a);
        if (r.startsolid || r.fraction >= 1.0f || nm_dot(to, to) > g->p.step_size * g->p.step_size) continue;
        o->start = sqrtf(nm_dot(from, from));
        o->end = sqrtf(nm_dot(to, to));
        if (o->end == 0) o->end = g->p.step_size;
        return;
    }
}

static bool climb(const gen *g, nm_vec3 cur, nm_vec3 target, step *s)
{
    nm_trace t;
    nm_vec3 top = { cur.x, cur.y, cur.z + g->p.climb_height };
    hull(g, cur, top, &t);
    /* Any height above the ceiling over cur fails the engine's headroom test, so it need not be tried. */
    float room = t.fraction < 1.0f && !t.startsolid ? t.endpos.z - cur.z + 0.1f : g->p.climb_height;
    for (float h = g->p.step_height; h <= g->p.climb_height && h <= room; h += 1.0f) {
        nm_vec3 a = { cur.x, cur.y, cur.z + h }, b = { target.x, target.y, cur.z + h };
        hull(g, a, b, &t);
        if (!is_clear(&t)) continue;
        nm_vec3 down = t.endpos;
        down.z -= g->p.death_drop;
        hull(g, t.endpos, down, &t);
        if (t.startsolid || t.fraction >= 1.0f || t.normal.z < g->p.slope_limit) return false;
        s->to = t.endpos;
        s->normal = t.normal;
        hull(g, cur, a, &t);
        if (t.fraction < 1.0f) return false;
        s->obs = (obstacle){ h, 0, g->p.step_size };
        if (s->to.z - cur.z <= h - 2.0f) thin_obstacle(g, cur, target, h, &s->obs);
        return true;
    }
    return false;
}

static bool diagonal_overlapped(const gen *g, nm_vec3 p, float sx, float sy)
{
    const nm_vec3 lo = { -0.5f, -0.5f, -0.5f }, hi = { 0.5f, 0.5f, 0.5f };
    nm_trace t;
    nm_vec3 a = { p.x, p.y, p.z + g->half_height };
    nm_vec3 b = { a.x + sx * g->p.step_size, a.y + sy * g->p.step_size, a.z };
    nm_trace_box(g->world, a, b, lo, hi, g->p.trace_mask, NM_WALK_THRU_EVERYTHING, true, &t);
    if (t.startsolid || t.allsolid || t.fraction < 0.1f) return true;
    b.z -= g->half_height * 2;
    nm_trace_box(g->world, t.endpos, b, lo, hi, g->p.trace_mask, NM_WALK_THRU_EVERYTHING, true, &t);
    return t.startsolid || t.allsolid || t.fraction == 1.0f || t.normal.z < 0.7f;
}

/* Displacements have one side: a ray up from below one passes, and the ray back down stops on it (4.7). */
static bool under_displacement(const gen *g, nm_vec3 p)
{
    if (g->p.displacement_test <= 0) return false;
    nm_trace t;
    nm_vec3 up = { p.x, p.y, p.z + g->p.displacement_test };
    hull(g, p, up, &t);
    if (t.fraction <= 0) return false;
    hull(g, t.endpos, p, &t);
    return t.fraction < 1.0f && t.endpos.z > p.z + g->p.step_height;
}

static step take_step(const gen *g, nm_vec3 cur, int d)
{
    step s = { .obs = { 0, 0, g->p.step_size } };
    nm_vec3 target = { snap_to(cur.x, g->p.step_size), snap_to(cur.y, g->p.step_size), cur.z };
    target = moved(target, d, g->p.step_size);
    nm_trace t;
    if (trace_adjacent(g, cur, target, g->p.death_drop, &t)) {
        s.to = t.endpos;
        s.normal = t.normal;
    } else if (!climb(g, cur, target, &s))
        return s;
    /* After a climb, t is still the walk that failed. The engine reads the surface from it too (4.3, quirk 1). */
    if (t.surface_flags & (NM_SURF_SKY | NM_SURF_SKY2D)) return s;
    if (diagonal_overlapped(g, s.to, 1, 1) && diagonal_overlapped(g, s.to, -1, 1) &&
        diagonal_overlapped(g, s.to, 1, -1) && diagonal_overlapped(g, s.to, -1, -1))
        return s;
    if (under_displacement(g, s.to)) return s;
    if (s.obs.height < MAX_TRAVERSABLE || s.to.z - cur.z > s.obs.height - 2.0f)
        s.obs = (obstacle){ 0, 0, g->p.step_size };
    s.on_disp = t.hit == NM_HIT_DISPLACEMENT;
    s.ok = true;
    return s;
}

static bool box_free(const gen *g, nm_vec3 p, nm_vec3 lo, nm_vec3 hi)
{
    nm_trace t;
    nm_trace_box(g->world, p, p, lo, hi, NM_MASK_NPCSOLID_BRUSHONLY, NM_WALK_THRU_EVERYTHING, true, &t);
    return !t.startsolid;
}

static headroom check_crouch(const gen *g, nm_vec3 p)
{
    headroom r = { 0 };
    nm_trace t;
    const float w = g->p.human_width / 2;
    nm_vec3 up = { p.x, p.y, p.z + g->p.jump_height };
    /* The whole square at standing height is free nearly everywhere; then so is each quadrant. */
    nm_vec3 all_lo = { -w, -w, 0 }, all_hi = { w, w, g->p.human_height };
    if (box_free(g, p, all_lo, all_hi)) return r;
    nm_trace_box(g->world, p, up, g->hull_lo, g->hull_hi, NM_MASK_NPCSOLID_BRUSHONLY, NM_WALK_THRU_EVERYTHING, true, &t);
    float top = t.endpos.z - p.z;
    for (int q = 0; q < 4; q++) {
        bool west = q == NM_NW || q == NM_SW, north = q == NM_NW || q == NM_NE;
        nm_vec3 lo = { west ? -w : 0, north ? -w : 0, 0 }, hi = { west ? 0 : w, north ? 0 : w, g->p.crouch_height };
        nm_vec3 tall = { hi.x, hi.y, g->p.human_height };
        float h = 0;
        while (h <= top && !box_free(g, nm_v3(p.x, p.y, p.z + h), lo, hi)) h += 1.0f;
        if (h > top) {
            r.ground[q] = g->p.jump_height;
            r.blocked |= 1u << q;
            r.crouch |= 1u << q;
        } else {
            r.ground[q] = p.z + h - p.z;
            if (!box_free(g, nm_v3(p.x, p.y, p.z + h), lo, tall)) r.crouch |= 1u << q;
        }
    }
    return r;
}

/* ---- the engine's walk ---- */

static int32_t node_find(const gen *g, nm_vec3 p)
{
    int32_t i = xymap_get(&g->node_at, p.x, p.y);
    while (i >= 0 && !(fabsf(g->nodes[i].pos.z - p.z) < 0.45f * g->p.step_size)) i = g->nodes[i].next_at_xy;
    return i;
}

static int32_t node_add(gen *g, nm_vec3 p, nm_vec3 normal, int32_t parent, bool on_disp)
{
    if (!gen_grow(g, (void **)&g->nodes, (uint32_t *)&g->cap_nodes, (uint32_t)g->num_nodes + 1, sizeof *g->nodes))
        return -1;
    int32_t i = g->num_nodes;
    gnode *n = &g->nodes[i];
    *n = (gnode){ .pos = p, .normal = normal, .link = { -1, -1, -1, -1 }, .parent = parent, .on_disp = on_disp,
                  .next_at_xy = xymap_get(&g->node_at, p.x, p.y) };
    n->room = check_crouch(g, p);
    if (!xymap_put(&g->node_at, p.x, p.y, i)) {
        g->failed = true;
        return -1;
    }
    g->num_nodes++;
    return i;
}

static int32_t walk_step(gen *g, int32_t cur, int d)
{
    nm_vec3 from = g->nodes[cur].pos;
    const step s = take_step(g, from, d);
    if (!s.ok) return cur;
    int32_t to = node_find(g, s.to), current = cur;
    if (to < 0) {
        to = node_add(g, s.to, s.normal, cur, s.on_disp);
        if (to < 0) return -1;
        current = to;
    }
    gnode *a = &g->nodes[cur], *b = &g->nodes[to];
    a->link[d] = to;
    a->obs[d] = s.obs;
    float dz = from.z - s.to.z;
    if (fabsf(dz) < COMMUTATIVE) {
        int back = opposite(d);
        b->link[back] = cur;
        b->obs[back] = (obstacle){ s.obs.height > 0 ? fmaxf(s.obs.height + dz, 0) : s.obs.height,
                                   g->p.step_size - s.obs.end, g->p.step_size - s.obs.start };
        b->visited |= 1u << back;
    }
    return current;
}

static void walk_from(gen *g, int32_t cur)
{
    uint32_t count = 0;
    while (cur >= 0 && !g->failed) {
        gnode *n = &g->nodes[cur];
        int d = 0;
        while (d < 4 && (n->visited >> d & 1)) d++;
        if (d == 4) {
            cur = n->parent;
            continue;
        }
        n->visited |= 1u << d;
        cur = walk_step(g, cur, d);
        if (++count % 4096 == 0) {
            if (nm_cancelled(g->ctx)) return;
            gen_progress(g, "sample", (uint64_t)g->num_nodes, 0);
        }
    }
}

/* ---- seeds (4.1) ---- */

typedef struct seeds { nm_vec3 *pos, *normal; uint32_t num, cap, cap_normal; } seeds;

static void seed_add(gen *g, seeds *s, nm_vec3 p)
{
    p.x = snap_to(p.x, g->p.step_size);
    p.y = snap_to(p.y, g->p.step_size);
    nm_trace t;
    hull(g, nm_v3(p.x, p.y, p.z + g->p.duck_height - 0.1f), nm_v3(p.x, p.y, p.z - g->p.death_drop), &t);
    if (t.allsolid || !gen_grow(g, (void **)&s->pos, &s->cap, s->num + 1, sizeof *s->pos) ||
        !gen_grow(g, (void **)&s->normal, &s->cap_normal, s->num + 1, sizeof *s->normal)) {
        nm_log(g->ctx, NM_WARN, "start position %.0f %.0f %.0f is inside solid geometry, skipped", p.x, p.y, p.z);
        return;
    }
    s->pos[s->num] = t.endpos;
    s->normal[s->num++] = t.normal;
}

static bool is_spawn(const char *name)
{
    return strncasecmp(name, "info_player_", 12) == 0 || strcasecmp(name, "gmod_player_start") == 0;
}

static void spawn_seeds(gen *g, seeds *s)
{
    const nm_bsp *b = g->bsp;
    const char *wanted = g->p.spawn_class;
    const nm_bsp_entity *first = NULL, *other = NULL;
    for (uint32_t i = 0; b && i < b->num_entities; i++) {
        const nm_bsp_entity *e = &b->entities[i];
        if (!first && wanted && strcasecmp(e->classname, wanted) == 0) first = e;
        if (!other && is_spawn(e->classname)) other = e;
    }
    if (!first && other) {
        nm_log(g->ctx, NM_WARN, "the map has no %s; starting from its first %s instead", wanted ? wanted : "spawn",
               other->classname);
        first = other;
    }
    if (first) seed_add(g, s, nm_bsp_vec(b, first, "origin", nm_v3(0, 0, 0)));
    for (uint32_t i = 0; g->p.extra_seeds && b && i < b->num_entities; i++)
        if (&b->entities[i] != first && is_spawn(b->entities[i].classname))
            seed_add(g, s, nm_bsp_vec(b, &b->entities[i], "origin", nm_v3(0, 0, 0)));
    /* Not in the engine: large maps are often zones joined only by teleporters, and it maps just the first. */
    for (uint32_t i = 0; b && i < b->num_entities; i++)
        if (strcasecmp(b->entities[i].classname, "info_teleport_destination") == 0)
            seed_add(g, s, nm_bsp_vec(b, &b->entities[i], "origin", nm_v3(0, 0, 0)));
}

static void warn_unreached(gen *g)
{
    uint32_t missed = 0;
    nm_vec3 where = { 0 };
    for (uint32_t i = 0; g->bsp && i < g->bsp->num_entities; i++) {
        const nm_bsp_entity *e = &g->bsp->entities[i];
        if (!is_spawn(e->classname)) continue;
        nm_vec3 p = nm_bsp_vec(g->bsp, e, "origin", nm_v3(0, 0, 0));
        bool found = false;                         /* a spawn point against a wall may miss its own grid point */
        for (int y = -1; y <= 1 && !found; y++)
            for (int x = -1; x <= 1 && !found; x++) {
                int32_t n = xymap_get(&g->node_at, snap_to(p.x, g->p.step_size) + (float)x * g->p.step_size,
                                      snap_to(p.y, g->p.step_size) + (float)y * g->p.step_size);
                for (; n >= 0 && !found; n = g->nodes[n].next_at_xy)
                    found = g->nodes[n].pos.z <= p.z + g->p.jump_height && g->nodes[n].pos.z >= p.z - g->p.death_drop;
            }
        if (!found && missed++ == 0) where = p;
    }
    if (missed)
        nm_log(g->ctx, NM_WARN, "%u spawn points were not reached, the first at %.0f %.0f %.0f. "
               "Add a start position there, or start from every spawn point", missed, where.x, where.y, where.z);
}

nm_status sample_world(gen *g)
{
    seeds s = { 0 };
    for (uint32_t i = 0; i < g->p.num_user_seeds; i++) seed_add(g, &s, g->p.user_seeds[i]);
    spawn_seeds(g, &s);
    nm_status st = s.num ? gen_stop(g) : NM_ERR_NO_SEED;
    const double t0 = nm_now();
    if (st == NM_OK) {
        for (uint32_t i = 0; i < s.num && gen_stop(g) == NM_OK; i++)
            if (node_find(g, s.pos[i]) < 0)         /* the engine stops at the first seed already reached; 4.2 */
                walk_from(g, node_add(g, s.pos[i], s.normal[i], -1, false));
        st = gen_stop(g);
    }
    if (st == NM_OK) {
        nm_log(g->ctx, NM_DEBUG, "sampling: %d nodes in %.2f s", g->num_nodes, nm_now() - t0);
        warn_unreached(g);
    }
    free(s.pos);
    free(s.normal);
    return st;
}
