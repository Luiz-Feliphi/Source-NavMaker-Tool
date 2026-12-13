/* Each change on a small world where it must happen, and next to it a case where it must not. */
#include "navmaker/nm_optimize.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

#define Z 0.03f
typedef struct scene { nm_test_brush b[16]; uint32_t n; nm_mesh *m; nm_gen_params p; nm_changes c; } scene;

static void box(scene *s, float x0, float y0, float z0, float x1, float y1, float z1)
{ s->b[s->n++] = nm_test_box(nm_v3(x0, y0, z0), nm_v3(x1, y1, z1)); }

static nm_area *area(scene *s, uint32_t id, float x0, float y0, float x1, float y1, float z)
{
    nm_area *a = nm_mesh_add_area(s->m, id);
    a->nw = nm_v3(x0, y0, z);
    a->se = nm_v3(x1, y1, z);
    a->ne_z = a->sw_z = z;
    return a;
}

static nm_area *get(const scene *s, uint32_t id) { return nm_mesh_area(s->m, id); }
static bool linked(const scene *s, uint32_t a, uint32_t b, int dir) { return get(s, a) && nm_ids_has(&get(s, a)->connect[dir], b); }

static void both(scene *s, uint32_t a, uint32_t b, int dir)
{
    nm_ids_add(&get(s, a)->connect[dir], b);
    nm_ids_add(&get(s, b)->connect[(dir + 2) & 3], a);
}

static scene scene_new(void)
{
    scene s = { .m = nm_mesh_create() };
    nm_gen_defaults(NM_GAME_GMOD, &s.p);
    box(&s, -510, -510, -16, 510, 510, 0);
    return s;
}

static nm_status run(scene *s, bool dry)
{
    nm_world *w = NULL;
    nm_optimize_options o;
    nm_optimize_defaults(&o);
    o.dry_run = dry;
    nm_changes_free(&s->c);
    CHECK(nm_mesh_reindex(s->m) == NM_OK);
    CHECK(nm_world_create_test(s->b, s->n, &w) == NM_OK);
    const nm_status st = nm_optimize(NULL, s->m, w, NULL, &s->p, &o, &s->c);
    nm_world_destroy(w);
    return st;
}

static void done(scene *s)
{
    nm_changes_free(&s->c);
    nm_mesh_free(s->m);
}

/* Four quarters of one square, and a fifth area beside them. */
static scene quarters(void)
{
    scene s = scene_new();
    area(&s, 1, -500, -500, -100, -100, Z);
    area(&s, 2, -100, -500, 300, -100, Z);
    area(&s, 3, -500, -100, -100, 300, Z);
    area(&s, 4, -100, -100, 300, 300, Z);
    area(&s, 5, 300, -500, 500, 300, Z)->attributes = NM_NAV_NO_JUMP;
    both(&s, 1, 2, NM_EAST);
    both(&s, 3, 4, NM_EAST);
    both(&s, 1, 3, NM_SOUTH);
    both(&s, 2, 4, NM_SOUTH);
    both(&s, 2, 5, NM_EAST);
    both(&s, 4, 5, NM_EAST);
    return s;
}

static void merges(void)
{
    scene s = quarters();
    get(&s, 4)->hiding = calloc(1, sizeof(nm_hiding_spot));
    get(&s, 4)->num_hiding = 1;
    get(&s, 4)->hiding[0] = (nm_hiding_spot){ .id = 7, .pos = { 200, 200, Z }, .flags = 1 };
    CHECK(run(&s, true) == NM_OK && s.c.by_kind[NM_CHANGE_MERGE] == 3 && s.m->num_areas == 5);      /* dry: nothing moved */
    CHECK(run(&s, false) == NM_OK && s.c.by_kind[NM_CHANGE_MERGE] == 3 && s.c.count == 3);
    CHECK(s.m->num_areas == 2 && get(&s, 5));
    const nm_area *a = &s.m->areas[0];
    CHECK(a->nw.x == -500 && a->nw.y == -500 && a->se.x == 300 && a->se.y == 300);
    CHECK(linked(&s, a->id, 5, NM_EAST) && linked(&s, 5, a->id, NM_WEST) && nm_mesh_connection_count(s.m) == 2);
    CHECK(a->num_hiding == 1 && a->hiding[0].id == 7);
    CHECK(get(&s, 5)->attributes == NM_NAV_NO_JUMP);
    CHECK(run(&s, false) == NM_OK && s.c.count == 0);                  /* nothing left to do */
    done(&s);

    s = quarters();
    for (uint32_t i = 0; i < 4; i++) s.m->areas[i].place = (uint16_t)(i + 1);
    CHECK(run(&s, false) == NM_OK && s.c.count == 0 && s.m->num_areas == 5);       /* four places keep four areas */
    done(&s);
}

static void duplicates(void)
{
    for (int crouch = 0; crouch < 2; crouch++) {
        scene s = scene_new();
        area(&s, 1, -500, -500, 0, 500, Z);
        area(&s, 2, 0, -500, 500, 500, Z)->attributes = NM_NAV_NO_JUMP;
        area(&s, 3, -300, -300, 0, 300, Z)->attributes = crouch ? NM_NAV_CROUCH : 0;
        both(&s, 1, 2, NM_EAST);
        both(&s, 3, 2, NM_EAST);
        CHECK(run(&s, false) == NM_OK);
        CHECK(s.c.by_kind[NM_CHANGE_REMOVE_DUPLICATE] == (crouch ? 0u : 1u));
        CHECK(s.m->num_areas == (crouch ? 3u : 2u) && !get(&s, 3) == !crouch);
        CHECK(linked(&s, 1, 2, NM_EAST) && linked(&s, 2, 1, NM_WEST) && linked(&s, 2, 3, NM_WEST) == crouch);
        done(&s);
    }
}

/* West and east with a wall between them; with `detour` there is a way round in the south. */
static void links(void)
{
    for (int detour = 0; detour < 2; detour++) {
        scene s = scene_new();
        box(&s, -5, -510, 0, 5, 250, 300);
        area(&s, 1, -500, -500, 0, 250, Z);
        area(&s, 2, 0, -500, 500, 250, Z);
        both(&s, 1, 2, NM_EAST);
        if (detour) {
            area(&s, 3, -500, 250, 500, 500, Z);
            both(&s, 1, 3, NM_SOUTH);
            both(&s, 2, 3, NM_SOUTH);
        }
        CHECK(run(&s, false) == NM_OK);
        CHECK(s.c.by_kind[NM_CHANGE_REMOVE_LINK] == (detour ? 2u : 0u));           /* the last way stays */
        CHECK(linked(&s, 1, 2, NM_EAST) == !detour && linked(&s, 2, 1, NM_WEST) == !detour);
        done(&s);
    }
    scene s = scene_new();
    area(&s, 1, -500, -500, 0, 500, Z);
    area(&s, 2, 0, -500, 500, 500, Z)->attributes = NM_NAV_NO_JUMP;
    nm_ids_add(&get(&s, 1)->connect[NM_NORTH], 99);
    CHECK(run(&s, false) == NM_OK);
    CHECK(linked(&s, 1, 2, NM_EAST) && linked(&s, 2, 1, NM_WEST) && s.c.by_kind[NM_CHANGE_ADD_LINK] == 2);
    CHECK(!linked(&s, 1, 99, NM_NORTH) && s.c.by_kind[NM_CHANGE_REMOVE_LINK] == 1);                 /* 99 does not exist */
    done(&s);
}

static void heights(void)
{
    scene s = scene_new();
    area(&s, 1, -500, -500, 500, 500, 40);
    CHECK(run(&s, false) == NM_OK && s.c.by_kind[NM_CHANGE_FIX_HEIGHT] == 1);
    const nm_area *a = get(&s, 1);
    CHECK_NEAR(a->nw.z, 0, 0.1);
    CHECK_NEAR(a->ne_z, 0, 0.1);
    CHECK_NEAR(a->se.z, 0, 0.1);
    CHECK_NEAR(a->sw_z, 0, 0.1);
    done(&s);
    s = scene_new();
    area(&s, 1, -500, -500, 500, 500, 200);                            /* another storey for all we know */
    CHECK(run(&s, false) == NM_OK && s.c.count == 0 && get(&s, 1)->nw.z == 200);
    done(&s);
}

static void edges(void)
{
    scene s = scene_new();
    nm_optimize_options none = { 0 };
    CHECK(run(&s, false) == NM_OK && s.c.count == 0);                  /* no areas */
    done(&s);
    s = quarters();
    CHECK(nm_mesh_reindex(s.m) == NM_OK);
    CHECK(nm_optimize(NULL, s.m, NULL, NULL, &s.p, &none, &s.c) == NM_OK && s.c.count == 0 && s.m->num_areas == 5);
    nm_ctx ctx = { .cancel = 1 };
    nm_optimize_options o;
    nm_optimize_defaults(&o);
    o.dry_run = false;
    CHECK(nm_optimize(&ctx, s.m, NULL, NULL, &s.p, &o, &s.c) == NM_ERR_CANCELLED && s.m->num_areas == 5 && !s.c.v);
    done(&s);
}

int main(void)
{
    merges();
    duplicates();
    links();
    heights();
    edges();
    return nm_test_done();
}
