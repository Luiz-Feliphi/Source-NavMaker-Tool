/* The optimizer. The analyzer finds the places, this file decides what can be changed safely and changes it. All work
 * happens on a copy of the mesh, so a dry run lists exactly what a real run does and a failure changes nothing. */
#include "navmaker/nm_optimize.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ROUNDS 64                               /* of merging; every round can double an area */
#define FIT_SAMPLES 5                               /* per axis, when corner heights are judged */

typedef struct opt {
    nm_ctx *ctx;
    const nm_world *world;
    const nm_bsp *bsp;
    const nm_gen_params *p;
    nm_mesh *m;                                     /* the copy */
    nm_changes *changes; uint32_t cap;
    uint8_t *gone, *touched;                        /* per area: to be removed; already changed in this round */
} opt;

typedef nm_status (*step_fn)(opt *o, const nm_issue *i);

void nm_optimize_defaults(nm_optimize_options *o) { *o = (nm_optimize_options){ true, true, true, true, true, true }; }

void nm_changes_free(nm_changes *c)
{
    if (!c) return;
    free(c->v);
    *c = (nm_changes){ 0 };
}

const char *nm_change_id(nm_change_kind k)
{
    static const char *const g_ids[NM_NUM_CHANGE_KINDS] = { "merge", "remove-duplicate", "add-link", "remove-link", "fix-height" };
    return (unsigned)k < NM_NUM_CHANGE_KINDS ? g_ids[k] : "unknown";
}

static nm_status record(opt *o, nm_change_kind kind, const nm_issue *i, uint32_t area, uint32_t other, float value)
{
    nm_changes *c = o->changes;
    if (c->count == o->cap) {
        const uint32_t cap = o->cap ? o->cap * 2 : 64;
        nm_change *v = realloc(c->v, (size_t)cap * sizeof *v);
        if (!v) return NM_ERR_MEMORY;
        c->v = v;
        o->cap = cap;
    }
    c->v[c->count++] = (nm_change){ kind, area, other, i->dir, i->pos, value };
    c->by_kind[kind]++;
    return NM_OK;
}

static uint32_t pos_of(const opt *o, const nm_area *a) { return (uint32_t)(a - o->m->areas); }

static bool has_link(const nm_area *a, uint32_t id)
{
    for (int d = 0; d < NM_NUM_DIRS; d++)
        if (nm_ids_has(&a->connect[d], id)) return true;
    return false;
}

/* nm_ids_add cannot tell "there already" from "out of memory". */
static bool put_id(nm_ids *s, uint32_t id) { return nm_ids_add(s, id) || nm_ids_has(s, id); }

static bool link_works(const opt *o, const nm_area *a, const nm_area *b, int dir)
{
    return nm_test_link(o->world, o->p, a, b, dir, NULL) == NM_LINK_OK;
}

/* ---- heights ---- */

typedef struct fit { int off; float mean; } fit;

/* How well the area lies on the ground. */
static fit judge_fit(const opt *o, const nm_area *a)
{
    fit f = { 0, 0 };
    for (int y = 0; y < FIT_SAMPLES; y++)
        for (int x = 0; x < FIT_SAMPLES; x++) {
            nm_vec3 at = { a->nw.x + (a->se.x - a->nw.x) * ((float)x + 0.5f) / FIT_SAMPLES,
                           a->nw.y + (a->se.y - a->nw.y) * ((float)y + 0.5f) / FIT_SAMPLES, 0 };
            float z;
            at.z = nm_area_z(a, at.x, at.y);
            const float dz = nm_ground_height(o->world, o->p, at, &z) ? fabsf(z - at.z) : INFINITY;
            f.off += dz > o->p->step_height;
            f.mean += fminf(dz, 1000) / (FIT_SAMPLES * FIT_SAMPLES);
        }
    return f;
}

/* True when every link from and to a that worked with the old heights works with the new ones. */
static bool links_survive(const opt *o, const nm_area *a, const nm_area *moved)
{
    for (uint32_t i = 0; i < o->m->num_areas; i++) {
        const nm_area *b = &o->m->areas[i];
        for (int d = 0; b != a && d < NM_NUM_DIRS; d++) {
            if (nm_ids_has(&a->connect[d], b->id) && link_works(o, a, b, d) && !link_works(o, moved, b, d)) return false;
            if (nm_ids_has(&b->connect[d], a->id) && link_works(o, b, a, d) && !link_works(o, b, moved, d)) return false;
        }
    }
    return true;
}

/* Only areas that float or sink less than a jump: further away it is the floor of another storey. */
static nm_status fix_height(opt *o, const nm_issue *i)
{
    nm_area *a = nm_mesh_area(o->m, i->area);
    if (!a || i->kind != NM_ISSUE_OFF_GROUND) return NM_OK;
    nm_area moved = *a;                             /* shares the lists; only its heights are used */
    float *z[4] = { &moved.nw.z, &moved.ne_z, &moved.se.z, &moved.sw_z }, most = 0;
    for (int c = 0; c < NM_NUM_CORNERS; c++) {
        nm_vec3 at = nm_area_corner(a, c);
        float ground;
        at.x += c == NM_NW || c == NM_SW ? 1.0f : -1.0f;               /* off the wall the area may end at */
        at.y += c == NM_NW || c == NM_NE ? 1.0f : -1.0f;
        if (!nm_ground_height(o->world, o->p, at, &ground) || fabsf(ground - at.z) > o->p->jump_height) return NM_OK;
        most = fmaxf(most, fabsf(ground - at.z));
        *z[c] = ground;
    }
    const fit before = judge_fit(o, a), after = judge_fit(o, &moved);
    if (after.off || after.mean > before.mean / 2 || !links_survive(o, a, &moved)) return NM_OK;
    a->nw.z = moved.nw.z;
    a->ne_z = moved.ne_z;
    a->se.z = moved.se.z;
    a->sw_z = moved.sw_z;
    return record(o, NM_CHANGE_FIX_HEIGHT, i, a->id, 0, most);
}

/* ---- taking one area into another ---- */

static bool same_ids(const nm_ids *a, const nm_ids *b)
{
    return a->count == b->count && (!a->count || !memcmp(a->v, b->v, a->count * sizeof *a->v));
}

static bool same_nature(const nm_area *a, const nm_area *b)
{
    return a->attributes == b->attributes && a->place == b->place && a->custom_size == b->custom_size &&
           (!a->custom_size || !memcmp(a->custom, b->custom, a->custom_size)) &&
           same_ids(&a->ladders_up, &b->ladders_up) && same_ids(&a->ladders_down, &b->ladders_down);
}

/* Hiding spots are places on the ground, which the kept area now covers. The file counts them in one byte. */
static bool move_spots(nm_area *keep, nm_area *gone)
{
    const uint32_t n = keep->num_hiding + gone->num_hiding < 255 ? gone->num_hiding : 255 - keep->num_hiding;
    if (!gone->num_hiding || keep->num_hiding >= 255) return true;
    nm_hiding_spot *v = realloc(keep->hiding, (size_t)(keep->num_hiding + n) * sizeof *v);
    if (!v) return false;
    memcpy(v + keep->num_hiding, gone->hiding, n * sizeof *v);
    keep->hiding = v;
    keep->num_hiding += n;
    gone->num_hiding = 0;                           /* or the removal drops the encounters that use them */
    return true;
}

enum { NO_LINK = -1, LOST = -2 };

/* 2 free, 1 only for a mover narrower than ours, 0 not passable. */
static int passage(const opt *o, const nm_area *a, const nm_area *b, int dir)
{
    const nm_link r = nm_test_link(o->world, o->p, a, b, dir, NULL);
    return r == NM_LINK_OK ? 2 : r == NM_LINK_TOO_NARROW;
}

/* keep and gone become `wide`. The best side for their links to x (out) or from x. LOST when no side is as good as
 * the best link was before. */
static int side_after(const opt *o, const nm_area *keep, const nm_area *gone, const nm_area *wide, const nm_area *x, bool out)
{
    int side = NO_LINK, best = -1, before = -1;
    for (int d = 0; d < NM_NUM_DIRS; d++) {
        const nm_area *old[2] = { keep, gone };
        bool here = false;
        for (int k = 0; k < 2; k++) {
            if (!nm_ids_has(out ? &old[k]->connect[d] : &x->connect[d], out ? x->id : old[k]->id)) continue;
            const int was = out ? passage(o, old[k], x, d) : passage(o, x, old[k], d);
            before = was > before ? was : before;
            here = true;
        }
        const int now = !here ? -1 : out ? passage(o, wide, x, d) : passage(o, x, wide, d);
        if (now <= best) continue;
        best = now;
        side = d;
    }
    return best < before ? LOST : side;
}

static bool links_kept(const opt *o, const nm_area *keep, const nm_area *gone, const nm_area *wide)
{
    for (uint32_t i = 0; i < o->m->num_areas; i++) {
        const nm_area *x = &o->m->areas[i];
        if (x == keep || x == gone) continue;
        if (side_after(o, keep, gone, wide, x, true) == LOST || side_after(o, keep, gone, wide, x, false) == LOST) return false;
    }
    return true;
}

static bool move_links(opt *o, nm_area *keep, nm_area *gone, const nm_area *wide)
{
    bool ok = true;
    for (uint32_t i = 0; i < o->m->num_areas; i++) {
        nm_area *x = &o->m->areas[i];
        if (x == keep || x == gone) continue;
        const int to = side_after(o, keep, gone, wide, x, true), from = side_after(o, keep, gone, wide, x, false);
        for (int d = 0; d < NM_NUM_DIRS; d++) {
            nm_ids_remove(&keep->connect[d], x->id);
            nm_ids_remove(&gone->connect[d], x->id);
            nm_ids_remove(&x->connect[d], keep->id);
            nm_ids_remove(&x->connect[d], gone->id);
        }
        if (to >= 0) ok &= put_id(&keep->connect[to], x->id);
        if (from >= 0) ok &= put_id(&x->connect[from], keep->id);
    }
    return ok;
}

static void move_ladders(opt *o, uint32_t keep, uint32_t gone)
{
    for (uint32_t i = 0; i < o->m->num_ladders; i++) {
        nm_ladder *l = &o->m->ladders[i];
        uint32_t *end[] = { &l->top_forward, &l->top_left, &l->top_right, &l->top_behind, &l->bottom_area };
        for (int k = 0; k < 5; k++)
            if (*end[k] == gone) *end[k] = keep;
    }
}

/* Gives keep the corners of wide, and everything that led to gone. */
static nm_status absorb(opt *o, nm_area *keep, nm_area *gone, nm_area wide)
{
    if (!move_links(o, keep, gone, &wide) || !move_spots(keep, gone)) return NM_ERR_MEMORY;
    move_ladders(o, keep->id, gone->id);
    keep->ne_z = wide.ne_z;
    keep->sw_z = wide.sw_z;
    keep->se = wide.se;
    o->gone[pos_of(o, gone)] = 1;
    o->touched[pos_of(o, keep)] = o->touched[pos_of(o, gone)] = 1;
    return NM_OK;
}

/* The analyzer has checked that the two make one rectangle with the same heights and nature. */
static nm_status merge(opt *o, const nm_issue *i)
{
    nm_area *a = nm_mesh_area(o->m, i->area), *b = nm_mesh_area(o->m, i->other);
    if (i->kind != NM_ISSUE_REDUNDANT || !a || !b || o->touched[pos_of(o, a)] || o->touched[pos_of(o, b)]) return NM_OK;
    nm_area wide = *a;                              /* only east and south neighbours are reported */
    wide.se = b->se;
    if (i->dir == NM_EAST) wide.ne_z = b->ne_z;
    else wide.sw_z = b->sw_z;
    if (!links_kept(o, a, b, &wide)) return NM_OK;
    const nm_status st = record(o, NM_CHANGE_MERGE, i, a->id, b->id, i->value);
    return st == NM_OK ? absorb(o, a, b, wide) : st;
}

static bool inside(const nm_area *in, const nm_area *out)
{
    return in->nw.x >= out->nw.x - 1 && in->nw.y >= out->nw.y - 1 && in->se.x <= out->se.x + 1 && in->se.y <= out->se.y + 1;
}

static bool same_floor(const opt *o, const nm_area *in, const nm_area *out)
{
    for (int c = 0; c < NM_NUM_CORNERS; c++) {
        const nm_vec3 p = nm_area_corner(in, c);
        if (fabsf(nm_area_z(out, p.x, p.y) - p.z) > o->p->step_height) return false;
    }
    return true;
}

static nm_status remove_duplicate(opt *o, const nm_issue *i)
{
    nm_area *a = nm_mesh_area(o->m, i->area), *b = nm_mesh_area(o->m, i->other);
    if (i->kind != NM_ISSUE_OVERLAP || !a || !b || o->touched[pos_of(o, a)] || o->touched[pos_of(o, b)]) return NM_OK;
    nm_area *gone = inside(b, a) ? b : a, *keep = gone == b ? a : b;
    if (!inside(gone, keep) || !same_floor(o, gone, keep) || !same_nature(gone, keep) || !links_kept(o, keep, gone, keep)) return NM_OK;
    const nm_status st = record(o, NM_CHANGE_REMOVE_DUPLICATE, i, gone->id, keep->id, i->value);
    return st == NM_OK ? absorb(o, keep, gone, *keep) : st;
}

/* ---- links ---- */

/* 1 when b can be reached from a without the direct link, 0 when not, -1 when out of memory. */
static int another_way(const opt *o, const nm_area *a, const nm_area *b)
{
    const nm_mesh *m = o->m;
    uint8_t *seen = calloc((size_t)m->num_areas + 1, 1);
    uint32_t *todo = malloc(((size_t)m->num_areas + 1) * sizeof *todo), n = 0;
    int found = seen && todo ? 0 : -1;
    if (!found) {
        todo[n++] = pos_of(o, a);
        seen[todo[0]] = 1;
    }
    while (n && !found) {
        const nm_area *x = &m->areas[todo[--n]];
        for (int d = 0; d < NM_NUM_DIRS; d++)
            for (uint32_t k = 0; k < x->connect[d].count; k++) {
                const nm_area *y = nm_mesh_area(m, x->connect[d].v[k]);
                if (!y || seen[pos_of(o, y)] || (x == a && y == b)) continue;
                if (y == b) found = 1;
                seen[pos_of(o, y)] = 1;
                todo[n++] = pos_of(o, y);
            }
    }
    free(seen);
    free(todo);
    return found;
}

/* References to areas or ladders that do not exist crash the engine while it loads the file. */
static void drop_dangling(opt *o, const nm_issue *i)
{
    nm_area *a = nm_mesh_area(o->m, i->area);
    if (a && i->dir >= 0) {
        nm_ids_remove(&a->connect[i->dir], i->other);
        return;
    }
    if (a) {
        for (int up = 0; up < 2; up++) {
            nm_ids *s = up ? &a->ladders_up : &a->ladders_down;
            for (uint32_t k = s->count; k-- > 0;)
                if (!nm_mesh_ladder(o->m, s->v[k])) nm_ids_remove(s, s->v[k]);
        }
        return;
    }
    move_ladders(o, 0, i->other);
}

static nm_status remove_link(opt *o, const nm_issue *i)
{
    if (i->kind != NM_ISSUE_BAD_LINK) return NM_OK;
    nm_area *a = nm_mesh_area(o->m, i->area), *b = nm_mesh_area(o->m, i->other);
    if (i->severity == NM_SEV_CRITICAL) {
        drop_dangling(o, i);
        return record(o, NM_CHANGE_REMOVE_LINK, i, i->area, i->other, i->value);
    }
    /* Low: areas that meet at a corner, which the engine links too. The last way to a place stays: if the test is
     * wrong there, taking it away would do far more harm than leaving it. */
    if (i->severity < NM_SEV_MEDIUM || !a || !b || i->dir < 0) return NM_OK;
    const int other = another_way(o, a, b);
    if (other < 0) return NM_ERR_MEMORY;
    if (!other || !nm_ids_remove(&a->connect[i->dir], b->id)) return NM_OK;
    return record(o, NM_CHANGE_REMOVE_LINK, i, a->id, b->id, i->value);
}

/* The analyzer has run nm_test_link on every missing link it reports. */
static nm_status add_link(opt *o, const nm_issue *i)
{
    nm_area *a = nm_mesh_area(o->m, i->area);
    if (i->kind != NM_ISSUE_MISSING_LINK || !a || has_link(a, i->other)) return NM_OK;
    if (!put_id(&a->connect[i->dir], i->other)) return NM_ERR_MEMORY;
    return record(o, NM_CHANGE_ADD_LINK, i, a->id, i->other, i->value);
}

/* ---- steps ---- */

/* Analyzes the copy as it is now and offers every issue to fn.
 * shortcut: a merge round repeats the whole analysis (0.05 s for 2000 areas); reuse parts of it if that gets slow. */
static nm_status apply_step(opt *o, step_fn fn)
{
    nm_quality *q = NULL;
    const uint32_t n = o->m->num_areas;
    if (nm_cancelled(o->ctx)) return NM_ERR_CANCELLED;
    nm_status st = nm_mesh_reindex(o->m);
    if (st == NM_OK) st = nm_quality_run(o->ctx, o->m, o->world, o->bsp, o->p, &q);
    o->gone = calloc((size_t)n + 1, 1);
    o->touched = calloc((size_t)n + 1, 1);
    if (st == NM_OK && (!o->gone || !o->touched)) st = NM_ERR_MEMORY;
    for (uint32_t i = 0; st == NM_OK && i < q->num_issues; i++) st = fn(o, &q->issues[i]);
    if (st == NM_OK) st = nm_mesh_remove_areas(o->m, o->gone);
    nm_quality_free(q);
    free(o->gone);
    free(o->touched);
    return st;
}

static nm_status merge_all(opt *o)
{
    nm_status st = NM_OK;
    for (uint32_t round = 0, last = UINT32_MAX; st == NM_OK && round < MAX_ROUNDS && last != o->m->num_areas; round++) {
        last = o->m->num_areas;
        st = apply_step(o, merge);
        nm_report(o->ctx, &(nm_progress){ "optimize", round + 1, 0, o->m->num_areas, nm_mesh_connection_count(o->m) });
    }
    return st;
}

/* What an area sees, and the paths through it, cannot be patched together from two areas: both are computed again. */
static nm_status refresh(opt *o, const nm_mesh *old)
{
    nm_gen_params p = *o->p;
    p.hiding_spots = p.encounter_spots = p.sniper_spots = p.visibility = p.occupy_times = false;
    if (o->m->num_areas == old->num_areas || !o->world) return NM_OK;
    for (uint32_t i = 0; i < old->num_areas; i++) {
        p.encounter_spots |= old->areas[i].num_encounters > 0;
        p.visibility |= old->areas[i].num_visible > 0;
    }
    return p.encounter_spots || p.visibility ? nm_analyze_mesh(o->ctx, o->world, o->bsp, &p, o->m) : NM_OK;
}

nm_status nm_optimize(nm_ctx *ctx, nm_mesh *m, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p,
                      const nm_optimize_options *options, nm_changes *changes)
{
    if (!m || !p || !options || !changes) return NM_ERR_ARGUMENT;
    *changes = (nm_changes){ 0 };
    opt o = { .ctx = ctx, .world = world, .bsp = bsp, .p = p, .m = nm_mesh_clone(m), .changes = changes };
    nm_status st = o.m ? NM_OK : NM_ERR_MEMORY;
    if (st == NM_OK && options->remove_links) st = apply_step(&o, remove_link);
    if (st == NM_OK && options->fix_heights) st = apply_step(&o, fix_height);
    if (st == NM_OK && options->remove_duplicates) st = apply_step(&o, remove_duplicate);
    if (st == NM_OK && options->add_links) st = apply_step(&o, add_link);
    if (st == NM_OK && options->merge) st = merge_all(&o);
    if (st == NM_OK && !options->dry_run) st = refresh(&o, m);
    if (st == NM_OK && !options->dry_run) {
        const nm_mesh old = *m;
        *m = *o.m;
        *o.m = old;
    }
    nm_mesh_free(o.m);
    if (st != NM_OK) nm_changes_free(changes);
    return st;
}
