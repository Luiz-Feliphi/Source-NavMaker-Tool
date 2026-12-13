/* Ground that a mover can reach from the areas but that no area covers.
 *
 * A body as wide as the mover walks over the generator's grid, starting at the borders of the areas and stopping where
 * it meets an area again. Four neighbouring spots make a cell, as in the generator; cells without an area over their
 * middle are the uncovered ground. The walk goes in waves: the steps of one wave are computed in parallel and stored
 * by index, then a single thread adds the new spots in order. */
#include "diagnose.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RISE_STEP 8.0f
#define WALL (-1)
#define COVERED (-2)

typedef struct step { int32_t to; float z; } step;                     /* to: spot index, WALL or COVERED */
typedef struct spot { int32_t x, y; float z; uint32_t origin; step side[4]; uint32_t next; } spot;
typedef struct start { int32_t x, y; float z; uint32_t origin; } start;
typedef struct starts { start *v; size_t n, cap; } starts;
typedef struct cell { int32_t x, y; float z; uint32_t origin, patch; } cell;

typedef struct flood {
    diag *d;
    starts *found;                                  /* per worker */
    spot *v; uint32_t n, cap;
    uint32_t *head, size;                           /* hash of grid position -> newest spot + 1 */
    uint32_t wave;
    cell *cells; uint32_t num_cells;
} flood;

static bool grow(void **v, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return true;
    const size_t c = *cap * 2 > need ? *cap * 2 : need + 1024;
    void *r = realloc(*v, c * elem);
    if (!r) return false;
    *v = r;
    *cap = c;
    return true;
}

/* ---- walking ---- */

static bool sweep(const diag *d, nm_vec3 a, nm_vec3 b, nm_trace *t)
{
    const float w = d->p.human_width / 2, low = fminf(d->p.step_height, d->p.crouch_height / 2);
    nm_trace_box(d->world, a, b, nm_v3(-w, -w, low), nm_v3(w, w, d->p.crouch_height), d->p.trace_mask, GROUND_THRU, true, t);
    return t->fraction == 1 && !t->startsolid;
}

/* Floor a mover can stand on: not too steep, not the sky, not an invisible clip brush. */
static bool floor_at(const diag *d, nm_vec3 p, float depth, float *z)
{
    nm_trace t;
    const float low = fminf(d->p.step_height, d->p.crouch_height / 2);
    nm_trace_line(d->world, nm_v3(p.x, p.y, p.z + low), nm_v3(p.x, p.y, p.z - depth), d->p.trace_mask, GROUND_THRU, true, &t);
    *z = t.endpos.z;
    return !t.startsolid && t.fraction < 1 && t.normal.z >= d->p.slope_limit &&
           !(t.surface_flags & (NM_SURF_SKY | NM_SURF_SKY2D)) &&
           (t.contents & ~(NM_CONTENTS_PLAYERCLIP | NM_CONTENTS_MONSTERCLIP) & d->p.trace_mask);
}

/* One grid step with the whole body: up as far as a jump goes, across, and down to the floor. */
static bool walk(const diag *d, nm_vec3 from, float x, float y, float *z)
{
    nm_trace t;
    for (float rise = 0; rise <= d->p.jump_height; rise += RISE_STEP) {
        const nm_vec3 up = { from.x, from.y, from.z + rise }, over = { x, y, up.z };
        if (!sweep(d, from, up, &t)) return false;
        if (!sweep(d, up, over, &t)) continue;
        if (!floor_at(d, over, rise + d->p.death_drop, z)) return false;
        return sweep(d, over, nm_v3(x, y, *z), &t);
    }
    return false;
}

static float grid_at(const flood *f, int32_t i) { return (float)i * f->d->p.step_size; }

/* Layers of floor lie at least a body apart, so half of that tells them apart on uneven ground too. */
static uint32_t cover(const diag *d, float x, float y, float z, float margin)
{
    return area_near(d, x, y, z, d->p.human_height / 2, margin);
}

static step step_from(const flood *f, int32_t x, int32_t y, float z, int dir)
{
    const diag *d = f->d;
    const float nx = grid_at(f, x + (dir == NM_EAST) - (dir == NM_WEST));
    const float ny = grid_at(f, y + (dir == NM_SOUTH) - (dir == NM_NORTH));
    step s = { WALL, 0 };
    if (!walk(d, nm_v3(grid_at(f, x), grid_at(f, y), z), nx, ny, &s.z)) return s;
    s.to = cover(d, nx, ny, s.z, d->p.step_size / 2) == NONE ? 0 : COVERED;
    return s;
}

/* ---- waves ---- */

static void starts_of(flood *f, uint32_t i, int worker)
{
    diag *d = f->d;
    const nm_area *a = &d->m->areas[i];
    const float s = d->p.step_size;
    const int32_t x0 = (int32_t)ceilf(a->nw.x / s), x1 = (int32_t)floorf(a->se.x / s);
    const int32_t y0 = (int32_t)ceilf(a->nw.y / s), y1 = (int32_t)floorf(a->se.y / s);
    for (int32_t y = y0; y <= y1; y++)
        for (int32_t x = x0; x <= x1; x++)
            for (int dir = 0; dir < 4; dir++) {
                const int32_t nx = x + (dir == NM_EAST) - (dir == NM_WEST), ny = y + (dir == NM_SOUTH) - (dir == NM_NORTH);
                float z;
                nm_vec3 at = { grid_at(f, x), grid_at(f, y), 0 };
                if (nx >= x0 && nx <= x1 && ny >= y0 && ny <= y1) continue;
                at.z = nm_area_z(a, at.x, at.y);
                if (cover(d, grid_at(f, nx), grid_at(f, ny), at.z, s / 2) != NONE) continue;
                if (!nm_ground_height(d->world, &d->p, at, &z) || fabsf(z - at.z) > d->p.human_height / 2) continue;
                const step to = step_from(f, x, y, z, dir);
                if (to.to == WALL || to.to == COVERED) continue;
                starts *l = &f->found[worker];
                if (!grow((void **)&l->v, &l->cap, l->n + 1, sizeof *l->v)) {
                    atomic_store(&d->failed, true);
                    return;
                }
                l->v[l->n++] = (start){ nx, ny, to.z, i };
            }
}

static void starts_range(void *user, size_t begin, size_t end, int worker)
{
    flood *f = user;
    for (size_t i = begin; i < end && !nm_cancelled(f->d->ctx); i++)
        if (f->d->usable[i]) starts_of(f, (uint32_t)i, worker);
}

static void wave_range(void *user, size_t begin, size_t end, int worker)
{
    (void)worker;
    flood *f = user;
    for (size_t i = f->wave + begin; i < f->wave + end; i++)
        for (int dir = 0; dir < 4; dir++) f->v[i].side[dir] = step_from(f, f->v[i].x, f->v[i].y, f->v[i].z, dir);
}

static uint32_t slot(const flood *f, int32_t x, int32_t y)
{
    uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA6Bu;
    return (h ^ h >> 15) & (f->size - 1);
}

static bool rehash(flood *f)
{
    const uint32_t size = f->size ? f->size * 2 : 4096;
    uint32_t *head = calloc(size, sizeof *head);
    if (!head) return false;
    free(f->head);
    f->head = head;
    f->size = size;
    for (uint32_t i = 0; i < f->n; i++) {
        uint32_t *h = &head[slot(f, f->v[i].x, f->v[i].y)];
        f->v[i].next = *h;
        *h = i + 1;
    }
    return true;
}

/* The spot there, new when none is at that height yet. Negative: out of memory. */
static int32_t spot_at(flood *f, int32_t x, int32_t y, float z, uint32_t origin)
{
    if (f->size)
        for (uint32_t i = f->head[slot(f, x, y)]; i; i = f->v[i - 1].next)
            if (f->v[i - 1].x == x && f->v[i - 1].y == y && fabsf(f->v[i - 1].z - z) < f->d->p.human_height / 2)
                return (int32_t)(i - 1);
    size_t cap = f->cap;
    if (f->n >= INT32_MAX || !grow((void **)&f->v, &cap, (size_t)f->n + 1, sizeof *f->v)) return -1;
    f->cap = (uint32_t)cap;
    if (f->n >= f->size && !rehash(f)) return -1;
    uint32_t *h = &f->head[slot(f, x, y)];
    f->v[f->n] = (spot){ .x = x, .y = y, .z = z, .origin = origin, .next = *h };
    *h = ++f->n;
    return (int32_t)(f->n - 1);
}

#define ORDER(x, y) do { if ((x) != (y)) return (x) < (y) ? -1 : 1; } while (0)
static int start_order(const void *pa, const void *pb)
{
    const start *a = pa, *b = pb;
    ORDER(a->y, b->y);
    ORDER(a->x, b->x);
    ORDER(a->z, b->z);
    ORDER(a->origin, b->origin);
    return 0;
}

static nm_status first_wave(flood *f)
{
    diag *d = f->d;
    nm_status st = nm_parallel_for(d->ctx, d->m->num_areas, 8, starts_range, f);
    starts all = { 0 };
    for (int w = 0; st == NM_OK && w < d->workers; w++) {
        if (!f->found[w].n) continue;
        if (!grow((void **)&all.v, &all.cap, all.n + f->found[w].n, sizeof *all.v)) st = NM_ERR_MEMORY;
        else {
            memcpy(all.v + all.n, f->found[w].v, f->found[w].n * sizeof *all.v);
            all.n += f->found[w].n;
        }
    }
    if (st == NM_OK && all.n) qsort(all.v, all.n, sizeof *all.v, start_order);
    for (size_t i = 0; st == NM_OK && i < all.n; i++)
        if (spot_at(f, all.v[i].x, all.v[i].y, all.v[i].z, all.v[i].origin) < 0) st = NM_ERR_MEMORY;
    free(all.v);
    return st;
}

static nm_status spread(flood *f)
{
    nm_status st = first_wave(f);
    while (st == NM_OK && f->wave < f->n) {
        const uint32_t end = f->n;
        st = nm_parallel_for(f->d->ctx, end - f->wave, 64, wave_range, f);
        for (uint32_t i = f->wave; st == NM_OK && i < end; i++)
            for (int dir = 0; dir < 4; dir++) {
                const step s = f->v[i].side[dir];
                if (s.to < 0) continue;
                const int32_t to = spot_at(f, f->v[i].x + (dir == NM_EAST) - (dir == NM_WEST),
                                           f->v[i].y + (dir == NM_SOUTH) - (dir == NM_NORTH), s.z, f->v[i].origin);
                if (to < 0) return NM_ERR_MEMORY;
                f->v[i].side[dir].to = to;
            }
        f->wave = end;
        quality_tick(f->d, 0);
    }
    return st;
}

/* ---- cells ---- */

static bool level(const flood *f, float a, float b) { return fabsf(a - b) <= f->d->p.step_height + f->d->p.step_size; }

/* The cell between a spot and its neighbours on the sides v (north or south) and h (east or west). */
static bool cell_at(const flood *f, uint32_t i, int v, int h, cell *c)
{
    const spot *s = &f->v[i];
    const step a = s->side[v], b = s->side[h];
    const float half = f->d->p.step_size / 2;
    if (a.to == WALL || b.to == WALL || !level(f, a.z, s->z) || !level(f, b.z, s->z)) return false;
    step across = { WALL, 0 };
    if (a.to >= 0) across = f->v[a.to].side[h];
    if (across.to == WALL && b.to >= 0) across = f->v[b.to].side[v];
    c->x = s->x - (h == NM_WEST);
    c->y = s->y - (v == NM_NORTH);
    if (a.to == COVERED && b.to == COVERED) {
        across.z = a.z + b.z - s->z;
        if (cover(f->d, grid_at(f, 2 * c->x + 1 - s->x), grid_at(f, 2 * c->y + 1 - s->y), across.z, half) != NONE)
            across.to = COVERED;
    }
    if (across.to == WALL || !level(f, across.z, a.z) || !level(f, across.z, b.z)) return false;
    c->z = (s->z + a.z + b.z + across.z) / 4;
    c->origin = s->origin;
    return cover(f->d, grid_at(f, c->x) + half, grid_at(f, c->y) + half, c->z, 0) == NONE;
}

static int cell_order(const void *pa, const void *pb)
{
    const cell *a = pa, *b = pb;
    ORDER(a->y, b->y);
    ORDER(a->x, b->x);
    ORDER(a->z, b->z);
    ORDER(a->origin, b->origin);
    return 0;
}

static nm_status make_cells(flood *f)
{
    size_t n = 0;
    f->cells = malloc(((size_t)f->n * 4 + 1) * sizeof *f->cells);
    if (!f->cells) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < f->n; i++)
        for (int q = 0; q < 4; q++) n += cell_at(f, i, q & 1 ? NM_SOUTH : NM_NORTH, q & 2 ? NM_EAST : NM_WEST, &f->cells[n]);
    qsort(f->cells, n, sizeof *f->cells, cell_order);
    for (size_t i = 0; i < n; i++) {                                   /* each was found from up to four spots */
        const cell *c = &f->cells[i], *last = f->num_cells ? &f->cells[f->num_cells - 1] : NULL;
        if (last && last->x == c->x && last->y == c->y && c->z - last->z < f->d->p.human_height / 2) continue;
        f->cells[f->num_cells++] = *c;
    }
    for (uint32_t i = 0; i < f->num_cells; i++) f->cells[i].patch = i;
    return NM_OK;
}

static uint32_t patch_of(cell *c, uint32_t i)
{
    while (c[i].patch != i) i = c[i].patch = c[c[i].patch].patch;
    return i;
}

static void join(flood *f, uint32_t i, int32_t x, int32_t y)
{
    uint32_t lo = 0, hi = f->num_cells;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const cell *c = &f->cells[mid];
        if (c->y < y || (c->y == y && c->x < x)) lo = mid + 1;
        else hi = mid;
    }
    for (; lo < f->num_cells && f->cells[lo].x == x && f->cells[lo].y == y; lo++) {
        if (!level(f, f->cells[lo].z, f->cells[i].z)) continue;
        const uint32_t a = patch_of(f->cells, i), b = patch_of(f->cells, lo);
        if (a < b) f->cells[b].patch = a;
        else f->cells[a].patch = b;
    }
}

typedef struct patch { uint32_t n, middle; double x, y, best; } patch;

static nm_vec3 cell_center(const flood *f, const cell *c)
{
    const float half = f->d->p.step_size / 2;
    return nm_v3(grid_at(f, c->x) + half, grid_at(f, c->y) + half, c->z);
}

static nm_severity patch_severity(const diag *d, uint32_t cells)
{
    const double size = (double)cells * d->p.step_size * d->p.step_size;
    if (cells < 4) return NM_SEV_INFO;
    return size >= 0.1 * d->q->covered_area ? NM_SEV_HIGH : size >= 0.01 * d->q->covered_area ? NM_SEV_MEDIUM : NM_SEV_LOW;
}

static nm_status report_patches(flood *f)
{
    patch *p = calloc((size_t)f->num_cells + 1, sizeof *p);
    if (!p) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < f->num_cells; i++) {
        patch *q = &p[patch_of(f->cells, i)];
        q->n++;
        q->x += f->cells[i].x;
        q->y += f->cells[i].y;
        q->best = INFINITY;
    }
    for (uint32_t i = 0; i < f->num_cells; i++) {                      /* the cell nearest to the middle */
        patch *q = &p[patch_of(f->cells, i)];
        const double dx = f->cells[i].x - q->x / q->n, dy = f->cells[i].y - q->y / q->n;
        if (dx * dx + dy * dy >= q->best) continue;
        q->best = dx * dx + dy * dy;
        q->middle = i;
    }
    const float cell = f->d->p.step_size * f->d->p.step_size;
    for (uint32_t i = 0; i < f->num_cells; i++)
        if (p[i].n)
            add_issue(f->d, 0, (nm_issue){ .kind = NM_ISSUE_UNCOVERED, .severity = patch_severity(f->d, p[i].n), .dir = -1,
                                           .area = id_of(f->d, f->cells[p[i].middle].origin),
                                           .pos = cell_center(f, &f->cells[p[i].middle]), .value = (float)p[i].n * cell });
    free(p);
    return NM_OK;
}

static nm_status keep_result(flood *f)
{
    nm_quality *q = f->d->q;
    q->uncovered = malloc(((size_t)f->num_cells + 1) * sizeof *q->uncovered);
    if (!q->uncovered) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < f->num_cells; i++) q->uncovered[i] = cell_center(f, &f->cells[i]);
    q->num_uncovered = f->num_cells;
    q->walkable_area = q->covered_area + (double)f->num_cells * f->d->p.step_size * f->d->p.step_size;
    return NM_OK;
}

nm_status check_coverage(diag *d)
{
    flood f = { .d = d, .found = calloc((size_t)d->workers, sizeof *f.found) };
    for (uint32_t i = 0; i < d->m->num_areas; i++) d->q->covered_area += d->covered[i];
    nm_status st = f.found ? spread(&f) : NM_ERR_MEMORY;
    if (st == NM_OK) st = make_cells(&f);
    for (uint32_t i = 0; st == NM_OK && i < f.num_cells; i++) {
        join(&f, i, f.cells[i].x + 1, f.cells[i].y);
        join(&f, i, f.cells[i].x, f.cells[i].y + 1);
    }
    if (st == NM_OK) st = report_patches(&f);
    if (st == NM_OK) st = keep_result(&f);
    if (st == NM_OK) quality_tick(d, d->m->num_areas);
    for (int w = 0; f.found && w < d->workers; w++) free(f.found[w].v);
    free(f.found);
    free(f.v);
    free(f.head);
    free(f.cells);
    return st;
}
