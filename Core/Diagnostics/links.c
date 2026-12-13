/* Links against the geometry: those that do not work, and those that are missing. */
#include "diagnose.h"
#include <math.h>

#define NEAR_LINKS 2                                /* a way round this short makes a direct link superfluous */
#define FAR_LINKS 6
#define MAX_REACH 4.5f                              /* steps that a jump-down link spans at most */

/* The way a mover loses: none, a few areas, or a long walk. */
static nm_severity cost_of_absence(int links)
{
    return links <= NEAR_LINKS ? NM_SEV_INFO : links <= FAR_LINKS ? NM_SEV_LOW : NM_SEV_MEDIUM;
}

/* Distance between the two areas seen from above. */
static float apart_by(const nm_area *a, const nm_area *b)
{
    const float x = fmaxf(0, fmaxf(b->nw.x - a->se.x, a->nw.x - b->se.x));
    const float y = fmaxf(0, fmaxf(b->nw.y - a->se.y, a->nw.y - b->se.y));
    return sqrtf(x * x + y * y);
}

static void check_link(diag *d, uint32_t i, dlink l, int worker)
{
    const nm_area *a = &d->m->areas[i], *b = &d->m->areas[l.to];
    float lo, hi, gap, width = 0;
    nm_vec3 at = nm_area_center(a);
    if (facing(a, b, l.dir, &lo, &hi, &gap)) at = side_point(a, l.dir, (lo + hi) / 2);
    const nm_link r = nm_test_link(d->world, &d->p, a, b, l.dir, &width);
    nm_issue s = { .kind = NM_ISSUE_BAD_LINK, .severity = NM_SEV_MEDIUM, .area = a->id, .other = b->id,
                   .dir = (int8_t)l.dir, .pos = at, .value = width, .link = r };
    const float rise = nm_area_z(b, at.x, at.y) - at.z;
    if (r == NM_LINK_OK && rise <= d->p.jump_height) return;
    if (r == NM_LINK_OK) {                          /* the engine links up to climb_height; bots refuse these */
        s.kind = NM_ISSUE_STEEP;
        s.severity = NM_SEV_INFO;
        s.value = rise;
    } else if (r == NM_LINK_TOO_NARROW) {
        s.kind = NM_ISSUE_NARROW;
        s.severity = cost_of_absence(detour(d, i, l.to, FAR_LINKS));
    } else if (r == NM_LINK_NOT_ADJACENT) {         /* the engine itself links areas that meet at a corner */
        s.value = apart_by(a, b);
        s.severity = s.value <= MAX_REACH * d->p.step_size ? NM_SEV_LOW : NM_SEV_HIGH;
    } else if (r != NM_LINK_BLOCKED) {
        s.value = fabsf(rise);
        s.severity = NM_SEV_HIGH;
    }
    add_issue(d, worker, s);
}

/* Both areas touch, the height difference can be walked or jumped, and the mover fits; yet there is no link and no
 * short way round. The engine itself removes links that only save one area (FixConnections), so those are normal. */
static void check_missing(diag *d, uint32_t i, uint32_t k, int dir, int worker)
{
    const nm_area *a = &d->m->areas[i], *b = &d->m->areas[k];
    float lo, hi, gap, width;
    if (!facing(a, b, dir, &lo, &hi, &gap) || fabsf(gap) > 1 || hi - lo < d->p.step_size / 2) return;
    const nm_vec3 from = side_point(a, dir, (lo + hi) / 2);
    const float rise = nm_area_z(b, from.x, from.y) - from.z;
    if (fabsf(rise) > d->p.jump_height) return;
    for (int s = 0; s < NM_NUM_DIRS; s++)
        if (linked(d, i, k, s)) return;
    const bool apart = d->q->component_of[i] != d->q->component_of[k];
    const int way = apart ? FAR_LINKS + 1 : detour(d, i, k, FAR_LINKS);
    if (way <= NEAR_LINKS || nm_test_link(d->world, &d->p, a, b, dir, &width) != NM_LINK_OK) return;
    add_issue(d, worker, (nm_issue){ .kind = NM_ISSUE_MISSING_LINK, .area = a->id, .other = b->id, .dir = (int8_t)dir,
                                     .severity = apart ? NM_SEV_HIGH : cost_of_absence(way), .pos = from, .value = width,
                                     .link = NM_LINK_OK });
}

static void check_neighbours(diag *d, uint32_t i, int worker)
{
    const areagrid *g = &d->grid;
    const nm_area *a = &d->m->areas[i];
    const int ax = grid_cell(g, a->nw.x - 1, false), ay = grid_cell(g, a->nw.y - 1, true);
    for (int y = ay; y <= grid_cell(g, a->se.y + 1, true); y++)
        for (int x = ax; x <= grid_cell(g, a->se.x + 1, false); x++)
            for (uint32_t e = g->first[y * g->w + x]; e < g->first[y * g->w + x + 1]; e++) {
                const uint32_t k = g->area[e];
                const nm_area *b = &d->m->areas[k];
                const int bx = grid_cell(g, b->nw.x, false), by = grid_cell(g, b->nw.y, true);
                if (k == i || x != (ax > bx ? ax : bx) || y != (ay > by ? ay : by)) continue;      /* once per pair */
                for (int dir = 0; dir < NM_NUM_DIRS; dir++) check_missing(d, i, k, dir, worker);
            }
}

void check_links(void *user, size_t begin, size_t end, int worker)
{
    diag *d = user;
    for (uint32_t i = (uint32_t)begin; i < end && !nm_cancelled(d->ctx); i++) {
        if (!d->usable[i]) continue;
        for (uint32_t k = d->out.first[i]; k < d->out.first[i + 1]; k++)
            if (d->out.v[k].dir != LADDER && d->usable[d->out.v[k].to]) check_link(d, i, d->out.v[k], worker);
        check_neighbours(d, i, worker);
    }
    quality_tick(d, end - begin);
}
