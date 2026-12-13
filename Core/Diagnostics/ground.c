/* Each area against the ground: samples half a step apart, judged by how much of the area they stand for. */
#include "diagnose.h"
#include <math.h>

#define FAR_DOWN 10000.0f                           /* GetGroundHeight looks this far */
#define MOST 0.5f

bool nm_ground_height(const nm_world *world, const nm_gen_params *gp, nm_vec3 p, float *z)
{
    const float room = gp->human_height / 2, top = p.z + gp->jump_height + room;
    nm_vec3 from = { p.x, p.y, p.z + room }, to = { p.x, p.y, p.z - FAR_DOWN };
    while (from.z <= top) {
        nm_trace t;
        nm_trace_line(world, from, to, gp->trace_mask, GROUND_THRU, true, &t);
        if (!t.startsolid && (t.fraction == 1 || from.z - t.endpos.z >= room - 0.01f)) {
            *z = t.endpos.z;                        /* a clear trace ends on the solid the last one started in... */
            return t.fraction < 1 || to.z > p.z - FAR_DOWN;                                    /* ...or far below */
        }
        to.z = t.startsolid ? from.z : t.endpos.z;                     /* too close to a surface: look above it */
        from.z = to.z + room;
    }
    return false;
}

typedef struct survey {
    int n, solid, off, crouch, no_fit, bent;
    float cell, worst, offset, lowest;              /* surface per sample; largest and mean distance to the ground */
    nm_vec3 solid_at, off_at, low_at, bent_at;
} survey;

static bool inside_solid(const diag *d, nm_vec3 p)
{
    nm_trace t;
    const nm_vec3 a = { p.x, p.y, p.z + d->p.step_height }, b = { p.x, p.y, p.z + d->p.crouch_height };
    nm_trace_line(d->world, a, b, d->p.trace_mask, GROUND_THRU, true, &t);
    return t.startsolid;
}

static float headroom(const diag *d, nm_vec3 p)
{
    nm_trace t;
    const nm_vec3 a = { p.x, p.y, p.z + 1 }, b = { p.x, p.y, p.z + d->p.human_height };
    nm_trace_line(d->world, a, b, d->p.trace_mask, GROUND_THRU, true, &t);
    return t.startsolid ? 0 : t.fraction < 1 ? t.endpos.z - p.z : d->p.human_height;
}

static void survey_point(const diag *d, nm_vec3 p, survey *s)
{
    float z;
    if (inside_solid(d, p)) {
        if (!s->solid++) s->solid_at = p;
        return;
    }
    const bool found = nm_ground_height(d->world, &d->p, p, &z);
    const float dz = found ? z - p.z : -FAR_DOWN;
    s->offset += fabsf(dz);
    if (fabsf(dz) > d->p.step_height) {
        if (!s->off++) s->off_at = p;
        s->worst = fmaxf(s->worst, fabsf(dz));
        return;
    }
    if (fabsf(dz) > d->p.step_height / 2) {
        if (!s->bent++) s->bent_at = p;
    }
    const float room = headroom(d, nm_v3(p.x, p.y, z));
    if (room >= d->p.human_height - 0.1f) return;
    if (!s->crouch && !s->no_fit) s->low_at = p;
    s->lowest = fminf(s->lowest, room);
    if (room < d->p.crouch_height - 0.1f) s->no_fit++;
    else s->crouch++;
}

static survey survey_area(const diag *d, const nm_area *a)
{
    const float half = d->p.step_size / 2, dx = dx_of(a), dy = dy_of(a);
    const int nx = (int)fmaxf(1, fminf(MAX_SAMPLES, roundf(dx / half)));
    const int ny = (int)fmaxf(1, fminf(MAX_SAMPLES, roundf(dy / half)));
    survey s = { .n = nx * ny, .cell = dx * dy / (float)(nx * ny), .lowest = d->p.human_height };
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            nm_vec3 p = { a->nw.x + dx * ((float)x + 0.5f) / (float)nx, a->nw.y + dy * ((float)y + 0.5f) / (float)ny, 0 };
            p.z = nm_area_z(a, p.x, p.y);
            survey_point(d, p, &s);
        }
    return s;
}

static void judge(diag *d, uint32_t i, const survey *s, int worker)
{
    const nm_area *a = &d->m->areas[i];
    const float n = (float)s->n, cell = d->p.step_size * d->p.step_size;
    nm_issue r = { .area = a->id, .dir = -1 };
    if ((float)s->solid >= MOST * n || (float)s->solid * s->cell >= cell) {
        r.kind = NM_ISSUE_IN_SOLID;
        r.severity = (float)s->solid >= MOST * n ? NM_SEV_HIGH : NM_SEV_LOW;
        r.pos = s->solid_at;
        r.value = (float)s->solid * s->cell;
        add_issue(d, worker, r);
    }
    if (a->attributes & NM_NAV_OBSTACLE_TOP) return;                    /* strips over a fence hang in the air */
    if ((float)s->off >= MOST * n) {
        r.kind = NM_ISSUE_OFF_GROUND;
        r.severity = NM_SEV_HIGH;
        r.pos = s->off_at;
        r.value = s->worst;
        add_issue(d, worker, r);
    } else if ((float)s->off * s->cell >= cell) {
        r.kind = NM_ISSUE_PARTLY_OFF_GROUND;
        r.severity = NM_SEV_LOW;
        r.pos = s->off_at;
        r.value = (float)s->off * s->cell;
        add_issue(d, worker, r);
    }
    if ((float)s->bent >= MOST / 2 * n && d->surface[i] > 16 * cell) {
        r.kind = NM_ISSUE_OVERSIZED;
        r.severity = NM_SEV_LOW;
        r.pos = s->bent_at;
        r.value = (float)s->bent * s->cell;
        add_issue(d, worker, r);
    }
    const bool asks = a->attributes & NM_NAV_CROUCH;
    if ((float)s->no_fit >= MOST * n || (!asks && (float)(s->crouch + s->no_fit) >= MOST * n)) {
        r.kind = NM_ISSUE_LOW_CEILING;
        r.severity = (float)s->no_fit >= MOST * n ? NM_SEV_HIGH : NM_SEV_MEDIUM;
        r.pos = s->low_at;
        r.value = s->lowest;
        add_issue(d, worker, r);
    }
}

/* The steepest of the two triangles the area is drawn as. */
static void check_slope(diag *d, uint32_t i, int worker)
{
    const nm_area *a = &d->m->areas[i];
    const float dx = dx_of(a), dy = dy_of(a);
    if (a->attributes & (NM_NAV_STAIRS | NM_NAV_JUMP | NM_NAV_OBSTACLE_TOP)) return;
    const nm_vec3 n = nm_v3(-(a->ne_z - a->nw.z) / dx, -(a->sw_z - a->nw.z) / dy, 1);
    const nm_vec3 m = nm_v3(-(a->se.z - a->sw_z) / dx, -(a->se.z - a->ne_z) / dy, 1);
    const float flat = fminf(1 / sqrtf(nm_dot(n, n)), 1 / sqrtf(nm_dot(m, m)));
    if (flat >= d->p.slope_limit - d->p.slope_tolerance) return;
    add_issue(d, worker, (nm_issue){ .kind = NM_ISSUE_STEEP, .severity = NM_SEV_LOW, .area = a->id, .dir = -1,
                                     .pos = nm_area_center(a), .value = flat });
}

void check_ground(void *user, size_t begin, size_t end, int worker)
{
    diag *d = user;
    for (uint32_t i = (uint32_t)begin; i < end && !nm_cancelled(d->ctx); i++) {
        if (!d->usable[i]) continue;
        const survey s = survey_area(d, &d->m->areas[i]);
        judge(d, i, &s, worker);
        check_slope(d, i, worker);
        d->covered[i] = d->surface[i] * (1 - (double)(s.solid + s.off) / s.n);
    }
    quality_tick(d, end - begin);
}
