/* Links between areas: from the nodes (7.1), at lone corners (7.9) and the final corrections (7.10). */
#include "gen.h"
#include <math.h>
#include <stdlib.h>

/* ---- jumping down ---- */

static bool can_drop(const gen *g, nm_vec3 from, nm_vec3 to)
{
    float drop = from.z - to.z;
    if (drop <= g->p.jump_height || drop >= g->p.death_drop) return false;
    nm_trace t;
    float last = 0, z = 0;
    bool found = false;
    for (float up = 1.0f; up <= g->p.climb_height && !found; up += 1.0f) {
        hull_plain(g, from, nm_v3(from.x, from.y, from.z + up), &t);
        if (t.fraction <= 0 || t.startsolid) continue;
        if (t.fraction < 1.0f && t.endpos.z == last) break;       /* below a ceiling: every later try is the same */
        last = t.endpos.z;
        z = last - 0.5f;
        hull_plain(g, nm_v3(from.x, from.y, z), nm_v3(to.x, to.y, z), &t);
        found = is_clear(&t);
    }
    if (!found) return false;
    nm_vec3 floor = { to.x, to.y, to.z + 2.0f };
    hull_plain(g, nm_v3(to.x, to.y, z), floor, &t);
    return t.fraction > 0 && !t.startsolid && t.endpos.z <= floor.z + g->p.step_height;
}

/* The node lies on the first corner of the cell it looks from. Exactly there the engine also finds the area across
 * the corner, which a mover cannot cross into; one unit into the cell only areas that face it are found. */
static nm_vec3 into_cell(nm_vec3 p, int d)
{
    return is_horizontal(d) ? nm_v3(p.x, p.y + 1.0f, p.z) : nm_v3(p.x + 1.0f, p.y, p.z);
}

static garea *jump_down_area(const gen *g, nm_vec3 from, int d)
{
    if (!g->p.jump_connections) return NULL;
    nm_vec3 start = moved(from, d, g->p.step_size / 2.0f);
    start.z += g->half_height;
    nm_vec3 q = start;
    for (int i = 0; i < 4; i++) {
        nm_trace t;
        q = moved(q, d, g->p.step_size);
        hull_plain(g, start, q, &t);
        if (t.fraction < 1.0f) return NULL;
        garea *a = area_at(g, into_cell(q, d), g->p.death_drop);
        if (a) return can_drop(g, from, nm_v3(q.x, q.y, area_z(a, q.x, q.y))) ? a : NULL;
    }
    return NULL;
}

/* ---- 7.1: the links of one area are found in parallel, then stored in list order ---- */

typedef struct finder { const gen *g; const garea *a; glinks *links; bool failed; } finder;
typedef struct connect_job { gen *g; glinks (*links)[4]; atomic_bool failed; } connect_job;

static void find(finder *f, garea *to, int d)
{
    if (!to || to == f->a) return;
    glinks *l = &f->links[d];
    for (uint32_t i = 0; i < l->n; i++)
        if (l->v[i] == to) return;
    if (l->n == l->cap) {
        uint32_t cap = l->cap ? l->cap * 2 : 4;
        garea **v = realloc(l->v, cap * sizeof *v);
        if (!v) {
            f->failed = true;
            return;
        }
        l->v = v;
        l->cap = cap;
    }
    l->v[l->n++] = to;
}

static void find_from_node(finder *f, int32_t i, int d)
{
    const gnode *n = &f->g->nodes[i];
    const gnode *next = n->link[d] >= 0 ? &f->g->nodes[n->link[d]] : NULL;
    bool walk = next && next->area && next->link[opposite(d)] == i;
    find(f, walk ? next->area : jump_down_area(f->g, n->pos, d), d);
}

/* South and east border nodes that no area owns: nobody else looks for a drop from them. */
static void find_from_border(finder *f, int32_t i, int d)
{
    const gnode *n = &f->g->nodes[i];
    const gnode *next = n->link[d] >= 0 ? &f->g->nodes[n->link[d]] : NULL;
    if (n->area || n->room.blocked || (next && next->room.blocked) || (next && next->area)) return;
    find(f, jump_down_area(f->g, n->pos, d), d);
}

static void find_links(finder *f)
{
    const gnode *node = f->g->nodes;
    const int32_t *c = f->a->node;
    for (int32_t n = c[NM_NW]; n != c[NM_NE]; n = node[n].link[NM_EAST]) find_from_node(f, n, NM_NORTH);
    for (int32_t n = c[NM_NW]; n != c[NM_SW]; n = node[n].link[NM_SOUTH]) find_from_node(f, n, NM_WEST);
    int32_t end = node[c[NM_SE]].link[NM_NORTH];
    for (int32_t n = node[c[NM_SW]].link[NM_NORTH]; n >= 0 && n != end; n = node[n].link[NM_EAST])
        find_from_node(f, n, NM_SOUTH);
    for (int32_t n = c[NM_SW]; n != c[NM_SE]; n = node[n].link[NM_EAST]) find_from_border(f, n, NM_SOUTH);
    end = node[c[NM_SE]].link[NM_WEST];
    for (int32_t n = node[c[NM_NE]].link[NM_WEST]; n >= 0 && n != end; n = node[n].link[NM_SOUTH])
        find_from_node(f, n, NM_EAST);
    for (int32_t n = c[NM_NE]; n != c[NM_SE]; n = node[n].link[NM_SOUTH]) find_from_border(f, n, NM_EAST);
}

static void connect_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    connect_job *j = user;
    for (size_t i = begin; i < end; i++) {
        finder f = { j->g, j->g->list[i], j->links[i], false };
        find_links(&f);
        if (f.failed) j->failed = true;
    }
}

nm_status connect_areas(gen *g)
{
    connect_job j = { .g = g, .links = calloc((size_t)g->num_list + 1, sizeof *j.links) };
    if (!j.links) return NM_ERR_MEMORY;
    gen_progress(g, "connect", 0, g->num_list);
    nm_parallel_for(g->ctx, g->num_list, 16, connect_range, &j);
    static const int order[4] = { NM_NORTH, NM_WEST, NM_SOUTH, NM_EAST };
    for (uint32_t i = 0; i < g->num_list; i++)
        for (int k = 0; k < 4; k++) {
            glinks *l = &j.links[i][order[k]];
            for (uint32_t e = 0; e < l->n; e++) area_link(g, g->list[i], l->v[e], order[k]);
            free(l->v);
        }
    free(j.links);
    if (j.failed) g->failed = true;
    gen_progress(g, "connect", g->num_list, g->num_list);
    return gen_stop(g);
}

/* ---- 7.9: two areas that only touch at a corner get a small area between them ---- */

static bool same_point(nm_vec3 a, nm_vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

static void bridge_corner(gen *g, garea *a, int c, int u, int v)
{
    const float half = g->p.step_size * 0.5f, drop = g->p.step_height;
    nm_vec3 at = area_corner(a, c), theirs = moved(at, u, half), ours = moved(at, v, half), far = moved(theirs, v, half);
    garea *other = area_at(g, theirs, NAV_BENEATH);
    nm_trace t;
    if (!other || !trace_adjacent(g, at, theirs, drop, &t) || !same_point(at, area_corner(other, opposite(c)))) return;
    if (!trace_adjacent(g, theirs, far, drop, &t) || !trace_adjacent(g, ours, far, drop, &t)) return;
    if (area_at(g, far, NAV_BENEATH)) return;
    garea *n = area_create(g);
    if (!n) return;
    /* `at` is the corner of the new area that faces both old ones; the floor was measured at the opposite one. */
    float z[4] = { at.z, at.z, at.z, at.z };
    far = t.endpos;
    bool west = far.x < at.x, north = far.y < at.y;
    z[north ? (west ? NM_NW : NM_NE) : (west ? NM_SW : NM_SE)] = far.z;
    area_build(n, nm_v3(fminf(far.x, at.x), fminf(far.y, at.y), z[NM_NW]), z[NM_NE],
               nm_v3(fmaxf(far.x, at.x), fmaxf(far.y, at.y), z[NM_SE]), z[NM_SW]);
    area_append(g, n);
    n->attr = a->attr;
    area_link(g, a, n, u);
    area_link(g, n, a, opposite(u));
    area_link(g, other, n, v);
    area_link(g, n, other, opposite(v));
}

void fix_corners(gen *g)
{
    for (uint32_t i = 0; i < g->num_list && !g->failed; i++)            /* the list grows while we walk it */
        for (int c = 0; c < 4; c++) {
            garea *a = g->list[i];
            int r = c, l = left_of(c);
            if (a->out[l].n || a->out[r].n || a->in[l].n || a->in[r].n) continue;
            bridge_corner(g, a, c, l, left_of(l));
            bridge_corner(g, a, c, r, right_of(r));
        }
}

/* ---- 7.10 ---- */

static int32_t closest_border_node(const gen *g, const garea *a, nm_vec3 p, int d)
{
    static const int from[4] = { NM_NW, NM_NE, NM_SW, NM_NW }, to[4] = { NM_NE, NM_SE, NM_SE, NM_SW };
    int32_t best = -1;
    float best_dist = INFINITY;
    for (int32_t n = a->node[from[d]]; n >= 0; n = g->nodes[n].link[is_horizontal(d) ? NM_SOUTH : NM_EAST]) {
        nm_vec3 v = nm_sub(p, g->nodes[n].pos);
        if (nm_dot(v, v) < best_dist) {
            best_dist = nm_dot(v, v);
            best = n;
        }
        if (n == a->node[to[d]]) break;
    }
    return best;
}

/* The side of a staircase: a link across a railing or a wall lower than the stairs is not walkable. */
static bool stair_side_blocked(const gen *g, const garea *a, const garea *b, int d)
{
    float half;
    nm_vec3 p = area_portal(a, b, d, &half);
    int32_t ni = closest_border_node(g, a, p, d), mi = closest_border_node(g, b, area_closest(b, p), opposite(d));
    if (ni < 0 || mi < 0) return false;
    const gnode *n = &g->nodes[ni], *m = &g->nodes[mi];
    int e = opposite(d);
    return n->room.ground[d] > g->p.step_height || n->room.ground[right_of(d)] > g->p.step_height ||
           m->pos.z + m->room.ground[e] > n->pos.z + g->p.step_height ||
           m->pos.z + m->room.ground[right_of(e)] > n->pos.z + g->p.step_height;
}

static bool has_nodes(const garea *a)
{ return a->node[0] >= 0 || a->node[1] >= 0 || a->node[2] >= 0 || a->node[3] >= 0; }

void fix_connections(gen *g)
{
    glinks cut = { 0 };
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        if (!(a->attr & NM_NAV_STAIRS) || !has_nodes(a)) continue;
        for (int d = 0; d < 4; d++) {
            if (fabsf(area_corner(a, d).z - area_corner(a, right_of(d)).z) < g->p.step_height) continue;
            cut.n = 0;
            for (uint32_t k = 0; k < a->out[d].n; k++)
                if (has_nodes(a->out[d].v[k]) && stair_side_blocked(g, a, a->out[d].v[k], d))
                    links_push(g, &cut, a->out[d].v[k]);
            for (uint32_t k = 0; k < cut.n; k++) area_cut(g, a, cut.v[k]);
        }
    }
    /* A link to an area that is also reached through another one on the same side is a shortcut. */
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        cut.n = 0;
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < a->out[d].n; k++) {
                const glinks *next = &a->out[d].v[k]->out[d];
                for (uint32_t e = 0; e < next->n; e++)
                    if (area_linked(a, next->v[e], d)) links_push(g, &cut, next->v[e]);
            }
        for (uint32_t k = 0; k < cut.n; k++)
            if (cut.v[k] != a) area_cut(g, a, cut.v[k]);
    }
    free(cut.v);
}

/* ---- not in the engine ---- */

static nm_area outline(const garea *a) { return (nm_area){ .nw = a->nw, .se = a->se, .ne_z = a->ne_z, .sw_z = a->sw_z }; }

static bool leads_to(const garea *a, const garea *b)
{
    for (int d = 0; d < 4; d++)
        if (area_linked(a, b, d)) return true;
    return false;
}

/* Jumps down were found with a hull one unit wide, and merging has moved the sides since. Those that a whole body
 * cannot make go: a bot would run against the railing for ever. Links both ways were walked while sampling and stay,
 * unless they lead to the top of an obstacle that nobody can climb. */
void drop_impossible_jumps(gen *g)
{
    for (uint32_t i = 0; i < g->num_list; i++) {
        garea *a = g->list[i];
        const nm_area from = outline(a);
        for (int d = 0; d < 4; d++)
            for (uint32_t k = a->out[d].n; k-- > 0;) {
                garea *b = a->out[d].v[k];
                const bool both_ways = leads_to(b, a);
                if (both_ways && !(b->attr & NM_NAV_OBSTACLE_TOP)) continue;
                const nm_area to = outline(b);
                const nm_link r = nm_test_link(g->world, &g->p, &from, &to, d, NULL);
                if (both_ways ? r == NM_LINK_TOO_HIGH : r != NM_LINK_OK && r != NM_LINK_TOO_NARROW) area_unlink(g, a, b, d);
            }
    }
}
