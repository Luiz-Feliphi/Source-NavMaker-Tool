/* Runs the detectors and puts their findings in a fixed order. */
#include "diagnose.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GRAIN 16
#define MAX_COORD 100000.0f                         /* far outside any Source map; keeps sample counts sane */

const char *nm_issue_id(nm_issue_kind k)
{
    static const char *const g_ids[NM_NUM_ISSUE_KINDS] = {
        "isolated", "no-exit", "no-entry", "component", "missing-link", "in-solid", "off-ground", "partly-off-ground",
        "bad-link", "overlap", "narrow", "low-ceiling", "steep", "bottleneck", "uncovered", "tiny", "oversized",
        "redundant" };
    return (unsigned)k < NM_NUM_ISSUE_KINDS ? g_ids[k] : "unknown";
}

const char *nm_severity_id(nm_severity s)
{
    static const char *const g_ids[NM_NUM_SEVERITIES] = { "info", "low", "medium", "high", "critical" };
    return (unsigned)s < NM_NUM_SEVERITIES ? g_ids[s] : "unknown";
}

void nm_quality_free(nm_quality *q)
{
    if (!q) return;
    free(q->issues);
    free(q->component_of);
    free(q->uncovered);
    free(q);
}

void add_issue(diag *d, int worker, nm_issue i)
{
    issues *l = &d->found[worker];
    if (l->n == l->cap) {
        const uint32_t cap = l->cap ? l->cap * 2 : 64;
        nm_issue *v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) {
            atomic_store(&d->failed, true);
            return;
        }
        l->v = v;
        l->cap = cap;
    }
    l->v[l->n++] = i;
}

void quality_tick(diag *d, uint64_t items)
{
    const uint64_t done = atomic_fetch_add(&d->done, items) + items;
    nm_progress p = { "quality", done, d->total, d->m->num_areas, d->q->connections };
    nm_report(d->ctx, &p);
}

#define ORDER(x, y) do { if ((x) != (y)) return (x) < (y) ? -1 : 1; } while (0)
static int in_order(const void *pa, const void *pb)
{
    const nm_issue *a = pa, *b = pb;
    ORDER(b->severity, a->severity);
    ORDER(a->kind, b->kind);
    ORDER(a->area, b->area);
    ORDER(a->other, b->other);
    ORDER(a->dir, b->dir);
    ORDER(a->value, b->value);
    ORDER(a->pos.x, b->pos.x);
    ORDER(a->pos.y, b->pos.y);
    ORDER(a->pos.z, b->pos.z);
    return 0;
}

static nm_status collect(diag *d)
{
    nm_quality *q = d->q;
    size_t n = 0;
    for (int w = 0; w < d->workers; w++) n += d->found[w].n;
    if (n >= UINT32_MAX) return NM_ERR_MEMORY;
    q->issues = calloc(n + 1, sizeof *q->issues);
    if (!q->issues) return NM_ERR_MEMORY;
    for (int w = 0; w < d->workers; w++)
        for (uint32_t i = 0; i < d->found[w].n; i++) {
            const nm_issue *s = &d->found[w].v[i];
            q->issues[q->num_issues++] = *s;
            q->by_kind[s->kind]++;
            q->by_severity[s->severity]++;
        }
    qsort(q->issues, q->num_issues, sizeof *q->issues, in_order);
    return NM_OK;
}

static bool in_range(nm_vec3 v)
{
    return fabsf(v.x) <= MAX_COORD && fabsf(v.y) <= MAX_COORD && fabsf(v.z) <= MAX_COORD;   /* false for NaN */
}

static void measure_areas(diag *d)
{
    for (uint32_t i = 0; i < d->m->num_areas; i++) {
        const nm_area *a = &d->m->areas[i];
        d->usable[i] = in_range(a->nw) && in_range(a->se) && in_range(nm_v3(0, a->ne_z, a->sw_z)) &&
                       dx_of(a) > 0 && dy_of(a) > 0;
        d->surface[i] = d->usable[i] ? (double)dx_of(a) * dy_of(a) : 0;
        d->surface_all += d->surface[i];
    }
}

static nm_status over_areas(diag *d, nm_range_fn fn)
{
    const nm_status st = nm_parallel_for(d->ctx, d->m->num_areas, GRAIN, fn, d);
    return st == NM_OK && atomic_load(&d->failed) ? NM_ERR_MEMORY : st;
}

static nm_status run(diag *d)
{
    measure_areas(d);
    nm_status st = build_links(d);
    if (st == NM_OK) st = check_graph(d);
    if (st == NM_OK && d->world) {
        st = build_grid(d);
        if (st == NM_OK) st = over_areas(d, check_shapes);
        if (st == NM_OK) st = over_areas(d, check_links);
        if (st == NM_OK) st = over_areas(d, check_ground);
        if (st == NM_OK) st = check_coverage(d);
    }
    if (st == NM_OK && atomic_load(&d->failed)) st = NM_ERR_MEMORY;
    if (st == NM_OK && nm_cancelled(d->ctx)) st = NM_ERR_CANCELLED;
    return st == NM_OK ? collect(d) : st;
}

static bool valid(const nm_gen_params *p)
{
    return p->step_size >= 1 && p->slope_limit > 0 && p->slope_limit <= 1 && p->step_height > 0 && p->jump_height > 0 &&
           p->climb_height >= 0 && p->climb_height <= 10000 && p->death_drop > 0 && p->human_width > 0 &&
           p->human_height > 0 && p->crouch_height > 0 && p->area_max_size >= 1;
}

static void release(diag *d)
{
    for (int w = 0; d->found && w < d->workers; w++) free(d->found[w].v);
    free(d->found);
    free(d->usable);
    free(d->surface);
    free(d->covered);
    free(d->out.first);
    free(d->out.v);
    free(d->in.first);
    free(d->in.v);
    free(d->grid.first);
    free(d->grid.area);
}

nm_status nm_quality_run(nm_ctx *ctx, const nm_mesh *m, const nm_world *world, const nm_bsp *bsp,
                         const nm_gen_params *p, nm_quality **out)
{
    (void)bsp;                                      /* nothing needs it yet: the world holds all the geometry */
    if (!out) return NM_ERR_ARGUMENT;
    *out = NULL;
    if (!m || !p || !valid(p)) return NM_ERR_ARGUMENT;
    const double start = nm_now();
    const size_t n = m->num_areas;
    diag d = { .ctx = ctx, .m = m, .world = world, .p = *p, .workers = nm_thread_count(ctx),
               .total = world ? 5 * (uint64_t)n : n };
    d.q = calloc(1, sizeof *d.q);
    d.found = calloc((size_t)d.workers, sizeof *d.found);
    d.usable = calloc(n + 1, 1);
    d.surface = calloc(n + 1, sizeof *d.surface);
    d.covered = calloc(n + 1, sizeof *d.covered);
    if (d.q) d.q->component_of = calloc(n + 1, sizeof *d.q->component_of);
    nm_status st = d.q && d.q->component_of && d.found && d.usable && d.surface && d.covered ? NM_OK : NM_ERR_MEMORY;
    if (st == NM_OK) {
        d.q->areas = m->num_areas;
        d.q->ladders = m->num_ladders;
        d.q->connections = nm_mesh_connection_count(m);
        st = run(&d);
        d.q->seconds = nm_now() - start;
    }
    release(&d);
    if (st != NM_OK) {
        nm_quality_free(d.q);
        return st;
    }
    *out = d.q;
    return NM_OK;
}
