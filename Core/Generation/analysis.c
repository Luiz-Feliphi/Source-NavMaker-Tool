/* The analysis passes over a finished mesh: hiding spots, encounters, sniper spots, occupy times (section 11).
 * Every pass works area by area or spot by spot in parallel and stores its results by index. */
#include "gen.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define EYE_STANDING 62.0f
#define EYE_CROUCHED 37.0f
enum { COVER = 1, GOOD_SNIPER = 2, IDEAL_SNIPER = 4, EXPOSED = 8 };

typedef struct pass {
    const nm_world *world;
    const nm_gen_params *p;
    nm_mesh *m;
    const nm_vec3 *centers;
    ticker tick;
    atomic_bool failed;
    const nm_hiding_spot **spots; uint32_t num_spots;             /* all of the mesh, by ID */
    nm_hiding_spot **targets; uint32_t num_targets;               /* sniper pass: the spots to classify */
} pass;

void tick(ticker *t, uint64_t items)
{
    uint64_t before = atomic_fetch_add(&t->done, items), done = before + items;
    if (items && before * 64 / (t->total + 1) == done * 64 / (t->total + 1) && done != t->total) return;
    nm_progress p = { t->stage, done, t->total, 0, 0 };
    nm_report(t->ctx, &p);
}

static bool clear_line(const nm_world *w, nm_vec3 a, nm_vec3 b, uint32_t mask)
{
    nm_trace t;
    nm_trace_line(w, a, b, mask, 0, true, &t);
    return t.fraction == 1.0f;
}

/* ---- hiding spots (11.2) ---- */

static bool on_area(const nm_area *a, float x, float y)
{ return x >= a->nw.x && x <= a->se.x && y >= a->nw.y && y <= a->se.y; }

static nm_vec3 spot_in_corner(const nm_area *a, int c)
{
    const float dx = a->se.x - a->nw.x, dy = a->se.y - a->nw.y, inset = 12.5f;
    const float sx = c == NM_NE || c == NM_SE ? -1.0f : 1.0f, sy = c == NM_SW || c == NM_SE ? -1.0f : 1.0f;
    const float tries[5][2] = { { inset, inset }, { inset, dy * 0.5f }, { dx * 0.5f, inset }, { dx * 0.5f, dy * 0.5f },
                                { 1, 1 } };
    const nm_vec3 at = nm_area_corner(a, c);
    for (int i = 0; i < 5; i++) {
        nm_vec3 p = { at.x + tries[i][0] * sx, at.y + tries[i][1] * sy, at.z };
        if (on_area(a, p.x, p.y)) return p;
    }
    return at;
}

static bool in_cover(const pass *s, nm_vec3 spot)
{
    const float half = s->p->human_height / 2, range = 100.0f;
    const nm_vec3 from = { spot.x, spot.y, spot.z + half };
    if (!clear_line(s->world, from, nm_v3(from.x, from.y, from.z + 20.0f), NM_MASK_NPCSOLID_BRUSHONLY)) return true;
    int hits = 0;
    const float inc = (float)(3.14159265358979323846 / 8.0);
    for (float a = 0; a < 2.0 * 3.14159265358979323846; a += inc) {      /* summed in floats, as in the engine */
        nm_vec3 to = { from.x + range * cosf(a), from.y + range * sinf(a), from.z + half };
        hits += !clear_line(s->world, from, to, NM_MASK_NPCSOLID_BRUSHONLY);
    }
    return hits >= 8;
}

static void count_corners(const nm_mesh *m, const nm_area *a, int count[4])
{
    const float gap = 20.0f;
    for (int d = 0; d < 4; d++) {
        float lo = 999999.9f, hi = -999999.9f;
        const bool side_x = !is_horizontal(d);
        for (uint32_t i = 0; i < a->connect[d].count; i++) {
            const nm_area *b = nm_mesh_area(m, a->connect[d].v[i]);
            if (!b || (b->attributes & NM_NAV_JUMP) || (b != a && !nm_ids_has(&b->connect[opposite(d)], a->id))) continue;
            lo = fminf(lo, side_x ? b->nw.x : b->nw.y);
            hi = fmaxf(hi, side_x ? b->se.x : b->se.y);
        }
        const int start = d == NM_NORTH || d == NM_WEST ? NM_NW : d == NM_EAST ? NM_NE : NM_SW;
        const int end = d == NM_NORTH ? NM_NE : d == NM_WEST ? NM_SW : NM_SE;
        count[start] += lo - (side_x ? a->nw.x : a->nw.y) >= gap;
        count[end] += (side_x ? a->se.x : a->se.y) - hi >= gap;
    }
}

static void hiding_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    pass *s = user;
    for (size_t i = begin; i < end; i++) {
        nm_area *a = &s->m->areas[i];
        if (a->attributes & (NM_NAV_JUMP | NM_NAV_DONT_HIDE)) continue;
        int count[4] = { 0 };
        count_corners(s->m, a, count);
        nm_hiding_spot found[4] = { 0 };
        uint32_t n = 0;
        for (int c = 0; c < 4; c++) {
            if (count[c] != 2) continue;
            nm_vec3 p = spot_in_corner(a, c);
            bool near = false;
            for (uint32_t k = 0; k < n; k++) {
                nm_vec3 v = nm_sub(found[k].pos, p);
                near |= nm_dot(v, v) < 30.0f * 30.0f;
            }
            if (near) continue;
            found[n].pos = p;
            found[n++].flags = in_cover(s, p) ? COVER : EXPOSED;
        }
        if (!n) continue;
        a->hiding = malloc(n * sizeof *a->hiding);
        if (!a->hiding) {
            s->failed = true;
            return;
        }
        memcpy(a->hiding, found, n * sizeof *found);
        a->num_hiding = n;
    }
    tick(&s->tick, end - begin);
}

static void clear_hiding(nm_mesh *m)
{
    for (uint32_t i = 0; i < m->num_areas; i++) {
        free(m->areas[i].hiding);
        m->areas[i].hiding = NULL;
        m->areas[i].num_hiding = 0;
    }
}

static void clear_encounters(nm_mesh *m)
{
    for (uint32_t i = 0; i < m->num_areas; i++) {
        nm_area *a = &m->areas[i];
        for (uint32_t k = 0; k < a->num_encounters; k++) free(a->encounters[k].spots);
        free(a->encounters);
        a->encounters = NULL;
        a->num_encounters = 0;
    }
}

/* ---- encounters (11.3) ---- */

static nm_vec3 portal(const nm_area *a, const nm_area *b, int d)
{
    nm_vec3 c = { 0 };
    if (is_horizontal(d)) {
        float lo = fminf(fmaxf(a->nw.y, b->nw.y), a->se.y), hi = fmaxf(fminf(a->se.y, b->se.y), a->nw.y);
        c.x = d == NM_WEST ? a->nw.x : a->se.x;
        c.y = (lo + hi) / 2.0f;
    } else {
        float lo = fminf(fmaxf(a->nw.x, b->nw.x), a->se.x), hi = fmaxf(fminf(a->se.x, b->se.x), a->nw.x);
        c.x = (lo + hi) / 2.0f;
        c.y = d == NM_NORTH ? a->nw.y : a->se.y;
    }
    return c;
}

/* Cover spots that come into view beside the path, not ahead or behind. seen: one flag per candidate spot. */
static bool encounter_path(const pass *s, const nm_area *a, const nm_area *from, const nm_area *to, nm_encounter *e,
                           const nm_hiding_spot **near, uint32_t num_near, uint8_t *seen)
{
    const float range = 2000.0f;
    nm_vec3 p = portal(a, from, e->from_dir), q = portal(a, to, e->to_dir);
    p.z = nm_area_z(from, p.x, p.y) + EYE_STANDING;
    q.z = nm_area_z(to, q.x, q.y) + EYE_STANDING;
    nm_vec3 dir = nm_sub(q, p);
    const float length = sqrtf(nm_dot(dir, dir));
    if (length > 0) dir = nm_scale(dir, 1.0f / length);
    memset(seen, 0, num_near);
    nm_encounter_spot found[255];                   /* as many as the file can hold */
    uint32_t n = 0;
    bool done = false;
    for (float along = 0; !done; along += 25.0f) {
        if (along >= length) {
            along = length;
            done = true;
        }
        const nm_vec3 eye = nm_add(p, nm_scale(dir, along));
        for (uint32_t i = 0; i < num_near; i++) {
            if (seen[i]) continue;
            const nm_vec3 at = near[i]->pos;
            nm_vec3 v = { at.x - eye.x, at.y - eye.y, at.z + EYE_STANDING - eye.z };
            const float len2 = nm_dot(v, v);
            if (len2 > range * range) continue;
            if (!clear_line(s->world, eye, nm_v3(at.x, at.y, at.z + s->p->human_height / 2), NM_MASK_NPCSOLID_BRUSHONLY))
                continue;
            seen[i] = 1;
            if (fabsf(nm_dot(dir, v)) < 0.7071f * sqrtf(len2) && along > 0 && n < 255)
                found[n++] = (nm_encounter_spot){ near[i]->id, (uint8_t)(255.0f * (along / length)) };
        }
    }
    if (!n) return true;
    e->spots = malloc(n * sizeof *e->spots);
    if (!e->spots) return false;
    memcpy(e->spots, found, n * sizeof *found);
    e->num_spots = n;
    return true;
}

static bool encounters_of(pass *s, nm_area *a, const nm_hiding_spot **near, uint8_t *seen)
{
    uint32_t links = 0, num_near = 0;
    for (int d = 0; d < 4; d++) links += a->connect[d].count;
    if (links < 2) return true;
    const nm_vec3 c = nm_area_center(a);
    const float dx = a->se.x - a->nw.x, dy = a->se.y - a->nw.y, reach = 2000.0f + sqrtf(dx * dx + dy * dy);
    for (uint32_t i = 0; i < s->num_spots; i++) {
        const float x = s->spots[i]->pos.x - c.x, y = s->spots[i]->pos.y - c.y;
        if ((s->spots[i]->flags & COVER) && x * x + y * y <= reach * reach) near[num_near++] = s->spots[i];
    }
    a->encounters = calloc((size_t)links * (links - 1), sizeof *a->encounters);
    if (!a->encounters) return false;
    for (int fd = 0; fd < 4; fd++)
        for (uint32_t f = 0; f < a->connect[fd].count; f++)
            for (int td = 0; td < 4; td++)
                for (uint32_t t = 0; t < a->connect[td].count; t++) {
                    if (fd == td && f == t) continue;
                    const nm_area *from = nm_mesh_area(s->m, a->connect[fd].v[f]);
                    const nm_area *to = nm_mesh_area(s->m, a->connect[td].v[t]);
                    if (!from || !to) continue;
                    nm_encounter *e = &a->encounters[a->num_encounters++];
                    *e = (nm_encounter){ .from_area = from->id, .from_dir = (uint8_t)fd, .to_area = to->id,
                                         .to_dir = (uint8_t)td };
                    if (!encounter_path(s, a, from, to, e, near, num_near, seen)) return false;
                }
    return true;
}

static void encounter_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    pass *s = user;
    const nm_hiding_spot **near = malloc((s->num_spots + 1) * sizeof *near);
    uint8_t *seen = malloc((size_t)s->num_spots + 1);
    for (size_t i = begin; near && seen && i < end; i++)
        if (!encounters_of(s, &s->m->areas[i], near, seen)) s->failed = true;
    if (!near || !seen) s->failed = true;
    free(near);
    free(seen);
    tick(&s->tick, end - begin);
}

/* ---- sniper spots (11.4) ---- */

static void sniper_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    pass *s = user;
    const uint32_t mask = NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | NM_CONTENTS_PLAYERCLIP;
    const float step = s->p->step_size, half = s->p->human_height / 2;
    for (size_t i = begin; i < end; i++) {
        nm_hiding_spot *spot = s->targets[i];
        const nm_vec3 eye = { spot->pos.x, spot->pos.y, spot->pos.z + (spot->flags & 0x80 ? EYE_STANDING : EYE_CROUCHED) };
        float far = 0, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
        bool found = false;
        for (uint32_t k = 0; k < s->m->num_areas; k++) {
            const nm_area *a = &s->m->areas[k];
            for (float y = a->nw.y + step / 2; y < a->se.y; y += step)
                for (float x = a->nw.x + step / 2; x < a->se.x; x += step) {
                    const nm_vec3 to = { x, y, nm_area_z(a, x, y) + half }, v = nm_sub(eye, to);
                    const float range = nm_dot(v, v);
                    if (range <= far) continue;     /* only a new maximum has any effect, so its trace is enough */
                    nm_trace t;
                    nm_trace_line(s->world, eye, to, mask, 0, true, &t);
                    if (!is_clear(&t)) continue;
                    far = range;
                    if (range < 1000.0f * 1000.0f) continue;
                    x0 = found ? fminf(x0, x) : x;
                    x1 = found ? fmaxf(x1, x) : x;
                    y0 = found ? fminf(y0, y) : y;
                    y1 = found ? fmaxf(y1, y) : y;
                    found = true;
                }
        }
        spot->flags &= 0x7F;
        if (found)
            spot->flags |= (x1 - x0) * (y1 - y0) >= 200.0f * 200.0f || far >= 1500.0f * 1500.0f ? IDEAL_SNIPER : GOOD_SNIPER;
    }
    tick(&s->tick, end - begin);
}

/* ---- occupy times (11.6): CS:S only ---- */

typedef struct open_area { float cost; uint32_t index; } open_area;

static uint32_t nearest_area(const nm_mesh *m, nm_vec3 p)
{
    uint32_t best = UINT32_MAX;
    float best_dist = INFINITY;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        const nm_area *a = &m->areas[i];
        float x = fminf(fmaxf(p.x, a->nw.x), a->se.x), y = fminf(fmaxf(p.y, a->nw.y), a->se.y);
        nm_vec3 v = { p.x - x, p.y - y, p.z - nm_area_z(a, x, y) };
        if (nm_dot(v, v) >= best_dist) continue;
        best_dist = nm_dot(v, v);
        best = i;
    }
    return best;
}

/* Walking distance from one area to all others, over the cheapest paths (crouch and jump areas cost more). */
static bool travel(const pass *s, uint32_t start, float *distance)
{
    const nm_mesh *m = s->m;
    uint32_t n = m->num_areas, count = 1, cap = 64;
    float *cost = malloc((size_t)n * sizeof *cost);
    open_area *heap = malloc(cap * sizeof *heap);
    bool ok = cost && heap;
    for (uint32_t i = 0; ok && i < n; i++) cost[i] = distance[i] = INFINITY;
    if (ok) {
        cost[start] = distance[start] = 0;
        heap[0] = (open_area){ 0, start };
    }
    while (ok && count) {
        open_area top = heap[0], last = heap[--count];
        for (uint32_t i = 0, c; (c = i * 2 + 1) < count || (heap[i] = last, false); i = c) {
            if (c + 1 < count && heap[c + 1].cost < heap[c].cost) c++;
            if (last.cost <= heap[c].cost) {
                heap[i] = last;
                break;
            }
            heap[i] = heap[c];
        }
        if (top.cost > cost[top.index]) continue;
        const nm_area *a = &m->areas[top.index];
        for (int d = 0; ok && d < 4; d++)
            for (uint32_t k = 0; ok && k < a->connect[d].count; k++) {
                const nm_area *b = nm_mesh_area(m, a->connect[d].v[k]);
                if (!b) continue;
                uint32_t bi = (uint32_t)(b - m->areas);
                nm_vec3 v = nm_sub(s->centers[bi], s->centers[top.index]);
                float len = sqrtf(nm_dot(v, v)), c = top.cost + len;
                if (b->attributes & NM_NAV_CROUCH) c += 20.0f * len;
                if (b->attributes & NM_NAV_JUMP) c += 5.0f * len;
                if (c >= cost[bi]) continue;
                cost[bi] = c;
                distance[bi] = distance[top.index] + len;
                if (count == cap) {
                    open_area *h = realloc(heap, (size_t)cap * 2 * sizeof *h);
                    if (!h) {
                        ok = false;
                        break;
                    }
                    heap = h;
                    cap *= 2;
                }
                uint32_t i = count++;
                for (; i && heap[(i - 1) / 2].cost > c; i = (i - 1) / 2) heap[i] = heap[(i - 1) / 2];
                heap[i] = (open_area){ c, bi };
            }
    }
    free(cost);
    free(heap);
    return ok;
}

static nm_status occupy_times(pass *s, const nm_bsp *bsp)
{
    nm_mesh *m = s->m;
    const bool cs = s->p->game == NM_GAME_CSS;
    for (uint32_t i = 0; i < m->num_areas; i++) m->areas[i].occupy_time[0] = m->areas[i].occupy_time[1] = cs ? 120.0f : 0;
    if (!cs || !s->p->occupy_times || !bsp || !m->num_areas) return NM_OK;
    float *distance = malloc((size_t)m->num_areas * sizeof *distance);
    if (!distance) return NM_ERR_MEMORY;
    nm_status st = NM_OK;
    for (uint32_t e = 0; st == NM_OK && e < bsp->num_entities; e++) {
        const char *name = bsp->entities[e].classname;
        int team = !strcasecmp(name, "info_player_terrorist") ? 0 : !strcasecmp(name, "info_player_counterterrorist") ? 1 : -1;
        if (team < 0) continue;
        uint32_t start = nearest_area(m, nm_bsp_vec(bsp, &bsp->entities[e], "origin", nm_v3(0, 0, 0)));
        if (!travel(s, start, distance)) st = NM_ERR_MEMORY;
        for (uint32_t i = 0; st == NM_OK && i < m->num_areas; i++)
            m->areas[i].occupy_time[team] = fminf(m->areas[i].occupy_time[team], distance[i] / 240.0f);
        if (nm_cancelled(s->tick.ctx)) st = NM_ERR_CANCELLED;
    }
    free(distance);
    return st;
}

/* ---- all passes ---- */

static nm_status run(pass *s, const char *stage, size_t count, size_t grain, nm_range_fn fn)
{
    s->tick.stage = stage;
    s->tick.total = count;
    s->tick.done = 0;
    tick(&s->tick, 0);
    nm_status st = nm_parallel_for(s->tick.ctx, count, grain, fn, s);
    return st == NM_OK && s->failed ? NM_ERR_MEMORY : st;
}

static nm_status number_spots(pass *s)
{
    nm_mesh *m = s->m;
    for (uint32_t i = 0; i < m->num_areas; i++) s->num_spots += m->areas[i].num_hiding;
    s->spots = malloc(((size_t)s->num_spots + 1) * sizeof *s->spots);
    s->targets = malloc(((size_t)s->num_spots + 1) * sizeof *s->targets);
    if (!s->spots || !s->targets) return NM_ERR_MEMORY;
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (uint32_t k = 0; k < m->areas[i].num_hiding; k++) {
            if (s->p->hiding_spots) m->areas[i].hiding[k].id = n;      /* else something may refer to the old IDs */
            s->spots[n] = s->targets[n] = &m->areas[i].hiding[k];
            n++;
        }
    return NM_OK;
}

nm_status analyze(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh *m,
                  const nm_vec3 *centers)
{
    pass s = { .world = world, .p = p, .m = m, .centers = centers, .tick = { .ctx = ctx } };
    nm_status st = nm_mesh_reindex(m);
    nm_vec3 *own = NULL;
    if (st == NM_OK && !centers) {
        own = malloc(((size_t)m->num_areas + 1) * sizeof *own);
        if (!own) st = NM_ERR_MEMORY;
        for (uint32_t i = 0; own && i < m->num_areas; i++) own[i] = nm_area_center(&m->areas[i]);
        s.centers = own;
    }
    if (st == NM_OK && p->hiding_spots) {
        clear_encounters(m);                        /* they refer to the old spots */
        clear_hiding(m);
        st = run(&s, "hiding", m->num_areas, 32, hiding_range);
    }
    if (st == NM_OK) st = number_spots(&s);
    if (st == NM_OK && p->encounter_spots) {
        clear_encounters(m);
        st = run(&s, "encounters", m->num_areas, 4, encounter_range);
    }
    if (st == NM_OK && p->sniper_spots) {
        for (uint32_t i = 0; i < m->num_areas; i++)
            for (uint32_t k = 0; k < m->areas[i].num_hiding; k++) {
                nm_hiding_spot *h = &m->areas[i].hiding[k];
                h->flags &= COVER | EXPOSED;
                if (m->areas[i].attributes & NM_NAV_STAND) h->flags |= 0x80;       /* taken away by the pass */
            }
        st = run(&s, "sniper", s.num_spots, 4, sniper_range);
    }
    if (st == NM_OK && p->visibility) st = compute_visibility(ctx, world, bsp, p, m, s.centers);
    if (st == NM_OK) st = occupy_times(&s, bsp);
    if (st == NM_OK) m->analyzed = true;
    free(s.spots);
    free(s.targets);
    free(own);
    return st;
}

nm_status nm_analyze_mesh(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh *m)
{
    return world && p && m ? analyze(ctx, world, bsp, p, m, NULL) : NM_ERR_ARGUMENT;
}
