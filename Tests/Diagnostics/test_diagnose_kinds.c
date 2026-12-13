/* One planted defect per issue kind next to the same scene without it, so a detector that never fires or always
 * fires makes the test fail. Scenes: a floor of 1000 x 1000 units, a west area and an east area. */
#include "navmaker/nm_quality.h"
#include "../nm_test.h"
#include <stdlib.h>

typedef struct scene { nm_test_brush b[16]; uint32_t n; nm_mesh *m; nm_gen_params p; } scene;

static void box(scene *s, float x0, float y0, float z0, float x1, float y1, float z1)
{ s->b[s->n++] = nm_test_box(nm_v3(x0, y0, z0), nm_v3(x1, y1, z1)); }

static void area(scene *s, uint32_t id, float x0, float y0, float x1, float y1, float z)
{
    nm_area *a = nm_mesh_add_area(s->m, id);
    a->nw = nm_v3(x0, y0, z);
    a->se = nm_v3(x1, y1, z);
    a->ne_z = a->sw_z = z;
}

static void link(scene *s, uint32_t a, uint32_t b, int dir) { nm_ids_add(&nm_mesh_area(s->m, a)->connect[dir], b); }
static void both(scene *s, uint32_t a, uint32_t b) { link(s, a, b, NM_EAST); link(s, b, a, NM_WEST); }

static scene empty(void)
{
    scene s = { .m = nm_mesh_create() };
    nm_gen_defaults(NM_GAME_GMOD, &s.p);
    return s;
}

/* West area 1 and east area 2, meeting at x = split. */
static scene two(float split, bool floor)
{
    scene s = empty();
    if (floor) box(&s, -510, -510, -16, 510, 510, 0);
    area(&s, 1, -500, -500, split, 500, 0.03f);
    area(&s, 2, split, -500, 500, 500, 0.03f);
    return s;
}

static nm_quality *run(const scene *s, int threads, bool geometry)
{
    nm_ctx ctx = { .threads = threads };
    nm_world *w = NULL;
    nm_quality *q = NULL;
    CHECK(nm_world_create_test(s->b, s->n, &w) == NM_OK);
    CHECK(nm_mesh_reindex(s->m) == NM_OK);
    CHECK(nm_quality_run(&ctx, s->m, geometry ? w : NULL, NULL, &s->p, &q) == NM_OK);
    nm_world_destroy(w);
    return q;
}

/* Highest severity of that kind, -1 when there is none. */
static int worst(scene s, nm_issue_kind kind)
{
    int sev = -1;
    nm_quality *q = run(&s, 1, true);
    for (uint32_t i = 0; q && i < q->num_issues; i++)
        if (q->issues[i].kind == kind && (int)q->issues[i].severity > sev) sev = (int)q->issues[i].severity;
    nm_quality_free(q);
    nm_mesh_free(s.m);
    return sev;
}

static scene joined(void) { scene s = two(0, true); both(&s, 1, 2); return s; }

static void clean(void)
{
    scene s = joined();
    nm_quality *q = run(&s, 1, true);
    CHECK(q->components == 1 && q->largest_component == 2 && q->connections == 2);
    for (int v = NM_SEV_LOW; v < NM_NUM_SEVERITIES; v++) CHECK(q->by_severity[v] == 0);
    CHECK(q->by_kind[NM_ISSUE_REDUNDANT] == 1);                        /* the two halves make one square */
    CHECK_NEAR(q->covered_area, 1e6, 1);
    CHECK_NEAR(q->walkable_area, 1e6, 1);
    nm_quality_free(q);
    nm_mesh_free(s.m);
}

static void graph_kinds(void)
{
    const nm_issue_kind kinds[] = { NM_ISSUE_ISOLATED, NM_ISSUE_MISSING_LINK, NM_ISSUE_NO_EXIT, NM_ISSUE_NO_ENTRY,
                                    NM_ISSUE_COMPONENT, NM_ISSUE_BAD_LINK };
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) CHECK(worst(joined(), kinds[i]) == -1);

    CHECK(worst(two(0, true), NM_ISSUE_ISOLATED) == NM_SEV_HIGH);
    CHECK(worst(two(0, true), NM_ISSUE_MISSING_LINK) == NM_SEV_HIGH);
    scene s = two(200, true);
    link(&s, 1, 2, NM_EAST);
    CHECK(worst(s, NM_ISSUE_NO_EXIT) == NM_SEV_HIGH);
    s = two(200, true);
    link(&s, 2, 1, NM_WEST);
    CHECK(worst(s, NM_ISSUE_NO_ENTRY) == NM_SEV_MEDIUM);
    s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    for (uint32_t i = 0; i < 4; i++) area(&s, i + 1, -500 + 250 * (float)i, -500, -250 + 250 * (float)i, 500, 0.03f);
    both(&s, 1, 2);
    both(&s, 3, 4);
    CHECK(worst(s, NM_ISSUE_COMPONENT) == NM_SEV_HIGH);
    s = joined();
    link(&s, 1, 99, NM_EAST);
    CHECK(worst(s, NM_ISSUE_BAD_LINK) == NM_SEV_CRITICAL);             /* the engine crashes on it */
}

static scene corridor(float half)
{
    scene s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    area(&s, 1, -500, -500, -100, 500, 0.03f);
    area(&s, 2, -100, -half, 100, half, 0.03f);
    area(&s, 3, 100, -500, 500, 500, 0.03f);
    both(&s, 1, 2);
    both(&s, 2, 3);
    return s;
}

static void link_kinds(void)
{
    scene s = joined();
    box(&s, -5, -510, 0, 5, 510, 300);
    CHECK(worst(s, NM_ISSUE_BAD_LINK) == NM_SEV_MEDIUM);               /* a wall between them */
    s = joined();
    box(&s, -5, -510, 0, 5, -10, 300);
    box(&s, -5, 10, 0, 5, 510, 300);
    CHECK(worst(s, NM_ISSUE_NARROW) == NM_SEV_MEDIUM);                 /* a gap of 20 for a body of 32 */
    s = joined();
    box(&s, -5, -510, 0, 5, -60, 300);
    box(&s, -5, 60, 0, 5, 510, 300);
    CHECK(worst(s, NM_ISSUE_NARROW) == -1);
    for (int wall = 0; wall < 2; wall++) {                             /* a wall with a wide door is no reason to merge */
        s = joined();
        if (wall) box(&s, -5, -510, 0, 5, -60, 300);
        CHECK(worst(s, NM_ISSUE_REDUNDANT) == (wall ? -1 : NM_SEV_INFO));
    }
    s = empty();                                                       /* a ledge of 100: too high to jump */
    box(&s, -510, -510, -16, 510, 510, 0);
    box(&s, 10, -510, 0, 510, 510, 100);
    area(&s, 1, -500, -500, 0, 500, 0.03f);
    area(&s, 2, 0, -500, 500, 500, 100.03f);
    both(&s, 1, 2);
    CHECK(worst(s, NM_ISSUE_STEEP) == NM_SEV_INFO);
    CHECK(worst(joined(), NM_ISSUE_STEEP) == -1);
    for (int rail = 0; rail < 2; rail++) {                             /* down from a platform; the floor goes on below it */
        s = empty();
        box(&s, -510, -510, -16, 510, 510, 0);
        box(&s, -510, -510, 180, 0, 510, 200);
        if (rail) box(&s, -5, -510, 200, 0, 510, 400);
        area(&s, 1, -500, -500, 0, 500, 200.03f);
        area(&s, 2, -300, -500, 500, 500, 0.03f);
        link(&s, 1, 2, NM_EAST);
        CHECK(worst(s, NM_ISSUE_BAD_LINK) == (rail ? NM_SEV_MEDIUM : -1));
    }
    CHECK(worst(corridor(25), NM_ISSUE_BOTTLENECK) == NM_SEV_LOW);
    s = corridor(25);
    both(&s, 1, 3);                                                    /* another way round */
    CHECK(worst(s, NM_ISSUE_BOTTLENECK) == -1);
}

static void ground_kinds(void)
{
    const nm_issue_kind kinds[] = { NM_ISSUE_IN_SOLID, NM_ISSUE_OFF_GROUND, NM_ISSUE_PARTLY_OFF_GROUND, NM_ISSUE_LOW_CEILING,
                                    NM_ISSUE_OVERSIZED, NM_ISSUE_UNCOVERED, NM_ISSUE_TINY, NM_ISSUE_OVERLAP };
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) CHECK(worst(joined(), kinds[i]) == -1);

    scene s = joined();
    box(&s, 50, -450, 0, 450, 450, 100);
    CHECK(worst(s, NM_ISSUE_IN_SOLID) == NM_SEV_HIGH);
    s = joined();
    box(&s, 200, -50, 0, 300, 50, 100);
    CHECK(worst(s, NM_ISSUE_IN_SOLID) == NM_SEV_LOW);
    s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    area(&s, 1, -500, -500, 500, 500, 60);
    CHECK(worst(s, NM_ISSUE_OFF_GROUND) == NM_SEV_HIGH);
    s = two(0, false);
    both(&s, 1, 2);
    box(&s, -510, -510, -16, 300, 510, 0);                             /* the floor ends under the east area */
    CHECK(worst(s, NM_ISSUE_PARTLY_OFF_GROUND) == NM_SEV_LOW);
    for (int crouch = 0; crouch < 2; crouch++) {
        s = joined();
        box(&s, 0, -510, 60, 510, 510, 80);
        if (crouch) nm_mesh_area(s.m, 2)->attributes = NM_NAV_CROUCH;
        CHECK(worst(s, NM_ISSUE_LOW_CEILING) == (crouch ? -1 : NM_SEV_MEDIUM));
    }
    s = joined();
    box(&s, 250, -510, 0, 510, 510, 14);                               /* a step hidden inside a flat area */
    CHECK(worst(s, NM_ISSUE_OVERSIZED) == NM_SEV_LOW);
    s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    area(&s, 1, -500, -500, 0, 500, 0.03f);
    CHECK(worst(s, NM_ISSUE_UNCOVERED) == NM_SEV_HIGH);
    s = joined();
    area(&s, 3, 600, 0, 605, 5, 0.03f);
    CHECK(worst(s, NM_ISSUE_TINY) == NM_SEV_LOW);
    s = joined();
    area(&s, 3, -300, -300, 300, 300, 0.03f);
    CHECK(worst(s, NM_ISSUE_OVERLAP) == NM_SEV_MEDIUM);
}

/* Regression: an area a little below the floor made the ground search repeat itself for ever. */
static void area_below_floor(void)
{
    scene s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    area(&s, 1, -500, -500, 500, 500, -40);
    CHECK(worst(s, NM_ISSUE_OFF_GROUND) == NM_SEV_HIGH);
}

static bool same(const nm_quality *a, const nm_quality *b)
{
    if (a->num_issues != b->num_issues || a->num_uncovered != b->num_uncovered || a->covered_area != b->covered_area) return false;
    for (uint32_t i = 0; i < a->num_issues; i++) {
        const nm_issue *x = &a->issues[i], *y = &b->issues[i];
        if (x->kind != y->kind || x->severity != y->severity || x->area != y->area || x->other != y->other ||
            x->dir != y->dir || x->value != y->value || x->link != y->link || x->pos.x != y->pos.x ||
            x->pos.y != y->pos.y || x->pos.z != y->pos.z) return false;
    }
    for (uint32_t i = 0; i < a->num_uncovered; i++)
        if (a->uncovered[i].x != b->uncovered[i].x || a->uncovered[i].y != b->uncovered[i].y) return false;
    return true;
}

static void threads_do_not_matter(void)
{
    scene s = empty();
    box(&s, -510, -510, -16, 510, 510, 0);
    for (uint32_t i = 0; i < 400; i++)                                 /* a board with every third field missing */
        if (i % 3) area(&s, i + 1, -500 + 50 * (float)(i % 20), -500 + 50 * (float)(i / 20),
                        -450 + 50 * (float)(i % 20), -450 + 50 * (float)(i / 20), i % 7 ? 0.03f : 30);
    nm_quality *a = run(&s, 1, true), *b = run(&s, 12, true);
    CHECK(a->num_issues > 100 && a->num_uncovered > 100 && same(a, b));
    nm_quality_free(a);
    nm_quality_free(b);
    nm_mesh_free(s.m);
}

static void edges(void)
{
    scene s = empty();
    nm_quality *q = run(&s, 1, true);                                  /* no areas, no geometry */
    CHECK(q->num_issues == 0 && q->components == 0);
    nm_quality_free(q);
    nm_mesh_free(s.m);

    s = two(0, true);
    q = run(&s, 1, false);                                             /* only the graph */
    CHECK(q->by_kind[NM_ISSUE_ISOLATED] == 1 && q->by_kind[NM_ISSUE_MISSING_LINK] == 0 && q->walkable_area == 0);
    nm_quality_free(q);

    nm_ctx ctx = { .threads = 1, .cancel = 1 };
    CHECK(nm_quality_run(&ctx, s.m, NULL, NULL, &s.p, &q) == NM_ERR_CANCELLED && !q);
    nm_mesh_free(s.m);
}

int main(void)
{
    clean();
    graph_kinds();
    link_kinds();
    ground_kinds();
    area_below_floor();
    threads_do_not_matter();
    edges();
    return nm_test_done();
}
