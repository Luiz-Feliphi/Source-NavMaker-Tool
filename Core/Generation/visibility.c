/* Which areas see which (11.5): every pair within view distance, then lists shortened against a neighbour's. */
#include "gen.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define EYE (0.75f * 71.0f)
#define NAV_VISION (NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | 0x40u /* BLOCKLOS */ | NM_CONTENTS_MONSTER)
#define SAME_DIRECTION 0.98f                         /* nav_potentially_visible_dot_tolerance */
#define MAX_DELTA 64                                 /* nav_max_vis_delta_list_length */
#define MAX_BOX_LEAFS 256                            /* the engine looks at no more leaves of a box */
enum { POTENTIALLY = 1, COMPLETELY = 2 };

typedef struct vpair { uint32_t other; uint8_t from_other, to_other; } vpair;   /* from_other: the other's view of us */
typedef struct vlist { vpair *v; uint32_t n; } vlist;

typedef struct varea {                              /* ready-made values of one area */
    const nm_area *a;
    nm_vec3 center, eye, corner[4], lo, hi;         /* eye, corner: at eye height; lo, hi: its box around eye */
    int32_t *cluster; uint32_t num_clusters;        /* what its box touches, up to the first leaf outside the world */
} varea;

typedef struct vis {
    const nm_world *world;
    const nm_bsp *bsp;
    const nm_gen_params *p;
    varea *area; uint32_t num;
    vlist *list;
    uint8_t *rows; size_t row_bytes;                /* one PVS row per worker, then one scratch row per worker */
    ticker tick;
    atomic_bool failed;
} vis;

static nm_vec3 raised(nm_vec3 p, float by) { return nm_v3(p.x, p.y, p.z + by); }

static nm_vec3 unit(nm_vec3 v)
{
    float len = sqrtf(nm_dot(v, v));
    return len > 0 ? nm_scale(v, 1.0f / len) : v;
}

static bool sees(const vis *s, nm_vec3 a, nm_vec3 b)
{
    nm_trace t;
    nm_trace_line(s->world, a, b, NAV_VISION, 0, true, &t);
    return t.fraction >= 1.0f;
}

/* ---- PVS ---- */

/* Clusters of the leaves in a box, in the engine's order. It stops looking at the first leaf without a cluster
 * (solid, or outside the map), so the order matters. */
static uint32_t box_clusters(const nm_bsp *b, nm_vec3 lo, nm_vec3 hi, int32_t out[MAX_BOX_LEAFS])
{
    enum { QUEUE = 1024 };
    int32_t queue[QUEUE], n = b->num_models ? b->models[0].headnode : -1;
    uint32_t read = 0, write = 0, count = 0, leafs = 0;
    const nm_vec3 c = nm_scale(nm_add(lo, hi), 0.5f), e = nm_sub(hi, c);
    for (;;) {
        if (n >= 0) {
            const nm_bsp_node *node = &b->nodes[n];
            const nm_bsp_plane *p = &b->planes[node->plane];
            float d = nm_dot(p->normal, c) - p->dist;
            float r = fabsf(p->normal.x * e.x) + fabsf(p->normal.y * e.y) + fabsf(p->normal.z * e.z);
            if (d >= r)
                n = node->children[0];
            else if (d < -r)
                n = node->children[1];
            else {
                if (write - read < QUEUE) queue[write++ % QUEUE] = node->children[0];
                n = node->children[1];
            }
            continue;
        }
        if (leafs++ < MAX_BOX_LEAFS) {
            int32_t cluster = b->leafs[-1 - n].cluster;
            if (cluster < 0 || cluster >= b->num_clusters) return count;
            if (!count || out[count - 1] != cluster) out[count++] = cluster;
        }
        if (read == write) return count;
        n = queue[read++ % QUEUE];
    }
}

static bool use_pvs(const vis *s) { return s->bsp && s->bsp->vis && s->bsp->num_clusters > 0; }

static void area_pvs(const vis *s, const varea *v, uint8_t *row, uint8_t *scratch)
{
    const float step = s->p->step_size, margin = step / 2;
    const nm_area *a = v->a;
    int32_t last = -1;
    memset(row, 0, s->row_bytes);
    for (float y = margin; y <= a->se.y - a->nw.y - margin; y += step)
        for (float x = margin; x <= a->se.x - a->nw.x - margin; x += step) {
            nm_vec3 p = { a->nw.x + x, a->nw.y + y, 0 };
            p.z = nm_area_z(a, p.x, p.y) + EYE;
            int32_t leaf = nm_bsp_point_leaf(s->bsp, p), cluster = leaf < 0 ? -1 : s->bsp->leafs[leaf].cluster;
            if (cluster < 0 || cluster >= s->bsp->num_clusters || cluster == last) continue;
            last = cluster;
            nm_bsp_pvs(s->bsp, cluster, scratch);
            for (size_t i = 0; i < s->row_bytes; i++) row[i] |= scratch[i];
        }
}

static bool in_pvs(const varea *v, const uint8_t *row)
{
    for (uint32_t i = 0; i < v->num_clusters; i++)
        if (row[v->cluster[i] >> 3] >> (v->cluster[i] & 7) & 1) return true;
    return false;
}

/* ---- one pair ---- */

static bool partly_visible(const vis *s, const varea *v, nm_vec3 eye)
{
    if (sees(s, eye, v->eye)) return true;
    const nm_vec3 to_center = unit(nm_sub(v->eye, eye));
    for (int c = 0; c < 4; c++) {
        if (nm_dot(unit(nm_sub(v->corner[c], eye)), to_center) >= SAME_DIRECTION) continue;
        if (sees(s, eye, raised(v->corner[c], EYE))) return true;         /* raised twice, as in the engine */
    }
    return false;
}

static uint8_t visibility_of(const vis *s, const varea *v, const varea *o)
{
    const nm_area *a = v->a, *b = o->a;
    nm_vec3 to = { fminf(fmaxf(v->eye.x, b->nw.x), b->se.x), fminf(fmaxf(v->eye.y, b->nw.y), b->se.y), 0 };
    to.z = nm_area_z(b, to.x, to.y) + EYE;
    nm_trace t;
    nm_trace_box(s->world, v->eye, to, v->lo, v->hi, NAV_VISION, 0, true, &t);
    if (t.fraction == 1.0f || (t.endpos.x > b->nw.x && t.endpos.x < b->se.x && t.endpos.y > b->nw.y && t.endpos.y < b->se.y))
        return COMPLETELY;
    uint8_t flags = partly_visible(s, o, v->eye) ? POTENTIALLY | COMPLETELY : 0;
    nm_vec3 apart = nm_sub(v->center, o->center);
    const bool far = nm_dot(apart, apart) > 1000.0f * 1000.0f;
    apart = unit(apart);
    const float step = s->p->step_size, margin = step / 2;
    for (float y = margin; y <= a->se.y - a->nw.y - margin; y += step)
        for (float x = margin; x <= a->se.x - a->nw.x - margin; x += step) {
            if (flags == POTENTIALLY) return flags;
            nm_vec3 p = { a->nw.x + x, a->nw.y + y, 0 };
            p.z = nm_area_z(a, p.x, p.y) + EYE;
            if (far && nm_dot(unit(nm_sub(p, v->eye)), apart) >= SAME_DIRECTION) continue;
            if (partly_visible(s, o, p)) flags |= POTENTIALLY;
            else flags &= (uint8_t)~COMPLETELY;
        }
    return flags;
}

/* ---- all pairs ---- */

static void prepare_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    vis *s = user;
    for (size_t i = begin; i < end; i++) {
        varea *v = &s->area[i];
        v->eye = raised(v->center, EYE);
        nm_vec3 lo = v->eye, hi = v->eye;
        float bottom = INFINITY, top = -INFINITY;
        for (int c = 0; c < 4; c++) {
            nm_vec3 p = v->corner[c] = raised(nm_area_corner(v->a, c), EYE);
            lo = nm_v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
            hi = nm_v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
            bottom = fminf(bottom, p.z);
            top = fmaxf(top, p.z);
        }
        v->lo = nm_sub(nm_v3(v->a->nw.x, v->a->nw.y, bottom), v->eye);
        v->hi = nm_sub(nm_v3(v->a->se.x, v->a->se.y, top + 0.1f), v->eye);
        if (!use_pvs(s)) continue;
        int32_t found[MAX_BOX_LEAFS];
        uint32_t n = box_clusters(s->bsp, lo, hi, found);
        v->cluster = malloc((n + 1) * sizeof *v->cluster);
        if (!v->cluster) {
            s->failed = true;
            return;
        }
        memcpy(v->cluster, found, n * sizeof *found);
        v->num_clusters = n;
    }
}

static void pair_range(void *user, size_t begin, size_t end, int worker)
{
    vis *s = user;
    const bool pvs = use_pvs(s);
    const float max = s->p->view_distance > 0 ? s->p->view_distance : 1500.0f;
    uint8_t *row = s->rows + (size_t)worker * 2 * s->row_bytes;
    vpair *found = malloc((s->num + 1) * sizeof *found);
    for (size_t i = begin; found && i < end && !nm_cancelled(s->tick.ctx); i++) {
        const varea *a = &s->area[i];
        uint32_t n = 0;
        if (pvs) area_pvs(s, a, row, row + s->row_bytes);
        for (uint32_t k = (uint32_t)i + 1; k < s->num; k++) {
            const varea *b = &s->area[k];
            nm_vec3 apart = nm_sub(a->center, b->center);
            if (nm_dot(apart, apart) > max * max || (pvs && !in_pvs(b, row))) continue;
            uint8_t from_b = visibility_of(s, a, b), to_b = visibility_of(s, b, a);
            if (!from_b && !to_b) continue;
            found[n++] = (vpair){ k, from_b ? from_b : POTENTIALLY, to_b ? to_b : POTENTIALLY };
        }
        s->list[i].v = malloc((n + 1) * sizeof *found);
        if (!s->list[i].v) {
            s->failed = true;
            break;
        }
        memcpy(s->list[i].v, found, n * sizeof *found);
        s->list[i].n = n;
    }
    if (!found) s->failed = true;
    free(found);
    tick(&s->tick, end - begin);
}

/* ---- results ---- */

/* Full lists, in area order. `area` holds positions until the lists are final. */
static nm_status store(vis *s, nm_mesh *m)
{
    for (uint32_t i = 0; i < m->num_areas; i++) m->areas[i].num_visible = 1;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        m->areas[i].num_visible += s->list[i].n;
        for (uint32_t k = 0; k < s->list[i].n; k++) m->areas[s->list[i].v[k].other].num_visible++;
    }
    for (uint32_t i = 0; i < m->num_areas; i++) {
        nm_area *a = &m->areas[i];
        free(a->visible);
        a->visible = malloc(a->num_visible * sizeof *a->visible);
        a->num_visible = a->visible ? a->num_visible : 0;
        a->inherit_visibility = 0;
        if (!a->visible) return NM_ERR_MEMORY;
    }
    for (uint32_t i = 0; i < m->num_areas; i++) m->areas[i].num_visible = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        nm_area *a = &m->areas[i];
        a->visible[a->num_visible++] = (nm_visible){ i, COMPLETELY };
        for (uint32_t k = 0; k < s->list[i].n; k++) {
            const vpair *p = &s->list[i].v[k];
            nm_area *b = &m->areas[p->other];
            a->visible[a->num_visible++] = (nm_visible){ p->other, p->to_other };
            b->visible[b->num_visible++] = (nm_visible){ i, p->from_other };
        }
        free(s->list[i].v);
        s->list[i].v = NULL;
    }
    return NM_OK;
}

/* What must be added to list b to get list a; both are in area order. Stops counting past `limit`. out may be NULL. */
static uint32_t difference(const nm_area *a, const nm_area *b, uint32_t limit, nm_visible *out)
{
    uint32_t n = 0, k = 0;
    for (uint32_t i = 0; i < a->num_visible && n <= limit; i++) {
        while (k < b->num_visible && b->visible[k].area < a->visible[i].area) k++;
        if (k < b->num_visible && b->visible[k].area == a->visible[i].area && b->visible[k].flags == a->visible[i].flags)
            continue;
        if (out) out[n] = a->visible[i];
        n++;
    }
    k = 0;
    for (uint32_t i = 0; i < b->num_visible && n <= limit; i++) {
        while (k < a->num_visible && a->visible[k].area < b->visible[i].area) k++;
        if (k < a->num_visible && a->visible[k].area == b->visible[i].area) continue;
        if (out) out[n] = (nm_visible){ b->visible[i].area, 0 };
        n++;
    }
    return n;
}

static nm_status compress(nm_mesh *m)
{
    uint8_t *is_anchor = calloc((size_t)m->num_areas + 1, 1);
    if (!is_anchor) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        nm_area *a = &m->areas[i], *best = NULL;
        uint32_t best_len = 0;
        if (is_anchor[i]) continue;
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < a->connect[d].count; k++) {
                nm_area *n = nm_mesh_area(m, a->connect[d].v[k]);
                if (n && n->inherit_visibility) n = nm_mesh_area(m, n->inherit_visibility);
                if (!n || n == a) continue;
                uint32_t len = difference(a, n, best ? best_len : MAX_DELTA, NULL);
                if (best ? len >= best_len : len > MAX_DELTA) continue;
                best = n;
                best_len = len;
            }
        if (!best) continue;
        nm_visible *delta = malloc((best_len + 1) * sizeof *delta);
        if (!delta) {
            free(is_anchor);
            return NM_ERR_MEMORY;
        }
        difference(a, best, best_len, delta);
        free(a->visible);
        a->visible = delta;
        a->num_visible = best_len;
        a->inherit_visibility = best->id;
        is_anchor[best - m->areas] = 1;
    }
    free(is_anchor);
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (uint32_t k = 0; k < m->areas[i].num_visible; k++)
            m->areas[i].visible[k].area = m->areas[m->areas[i].visible[k].area].id;
    return NM_OK;
}

nm_status compute_visibility(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p,
                             nm_mesh *m, const nm_vec3 *centers)
{
    const size_t n = m->num_areas;
    vis s = { .world = world, .bsp = bsp, .p = p, .num = m->num_areas,
              .tick = { .ctx = ctx, .stage = "visibility", .total = n } };
    s.row_bytes = bsp ? ((size_t)bsp->num_clusters + 7) / 8 + 1 : 1;
    s.area = calloc(n + 1, sizeof *s.area);
    s.list = calloc(n + 1, sizeof *s.list);
    s.rows = malloc(s.row_bytes * 2 * (size_t)nm_thread_count(ctx));
    nm_status st = s.area && s.list && s.rows ? NM_OK : NM_ERR_MEMORY;
    tick(&s.tick, 0);
    if (st == NM_OK) {
        for (size_t i = 0; i < n; i++) {
            s.area[i].a = &m->areas[i];
            s.area[i].center = centers[i];
        }
        st = nm_parallel_for(ctx, n, 64, prepare_range, &s);
        if (st == NM_OK) st = nm_parallel_for(ctx, n, 2, pair_range, &s);
        if (st == NM_OK && s.failed) st = NM_ERR_MEMORY;
        if (st == NM_OK) st = store(&s, m);
        if (st == NM_OK) st = compress(m);
    }
    for (size_t i = 0; i < n; i++) {
        if (s.area) free(s.area[i].cluster);
        if (s.list) free(s.list[i].v);
    }
    free(s.area);
    free(s.list);
    free(s.rows);
    return st;
}
