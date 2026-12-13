/* The mesh model: ids, lookup, removal with its references, clone, and the area surface height. */
#include "nav_util.h"

static void ids(void)
{
    nm_ids s = { 0 };
    CHECK(nm_ids_add(&s, 4) && nm_ids_add(&s, 9) && !nm_ids_add(&s, 4) && s.count == 2);
    CHECK(nm_ids_has(&s, 9) && !nm_ids_has(&s, 5));
    CHECK(nm_ids_remove(&s, 4) && !nm_ids_remove(&s, 4) && s.count == 1 && s.v[0] == 9);
    free(s.v);
}

static void lookup(void)
{
    nm_mesh *m = nm_mesh_create();
    for (uint32_t i = 1; i <= 2000; i++) nm_mesh_add_area(m, i * 7919u);
    CHECK(nm_mesh_area(m, 7919u * 5) == &m->areas[4]);                    /* scan before reindex */
    CHECK(nm_mesh_reindex(m) == NM_OK && m->index);
    bool ok = true;
    for (uint32_t i = 1; i <= 2000; i++) ok &= nm_mesh_area(m, i * 7919u) == &m->areas[i - 1];
    CHECK(ok && !nm_mesh_area(m, 3) && !nm_mesh_area(m, 0xFFFFFFFFu));
    nm_mesh_add_area(m, 7919u);                                           /* duplicate */
    CHECK(nm_mesh_reindex(m) == NM_ERR_FORMAT);
    nm_mesh_free(m);
}

static void removal(void)
{
    nm_mesh *m = make_mesh(2);
    /* area 40 inherits from 10 and has its own list: 10, 20, 30 off. 10 lists 20 (3) and 40 (1). */
    uint8_t rm[4] = { 1, 0, 0, 0 };                                       /* remove area 10 */
    CHECK(nm_mesh_remove_areas(m, rm) == NM_OK);
    CHECK(m->num_areas == 3 && !nm_mesh_area(m, 10) && nm_mesh_area(m, 20) && nm_mesh_area(m, 40));
    nm_area *a40 = nm_mesh_area(m, 40);
    CHECK(a40->inherit_visibility == 0);
    /* own: 10 vis(removed), 20 complete, 30 hidden; inherited from 10: 20 (own wins), 40 (self, kept) */
    CHECK(a40->num_visible == 3);
    bool has20 = false, has40 = false, has30 = false;
    for (uint32_t i = 0; i < a40->num_visible; i++) {
        has20 |= a40->visible[i].area == 20 && a40->visible[i].flags == 2;
        has30 |= a40->visible[i].area == 30 && a40->visible[i].flags == 0;
        has40 |= a40->visible[i].area == 40 && a40->visible[i].flags == 1;
    }
    CHECK(has20 && has30 && has40);
    CHECK(!nm_ids_has(&nm_mesh_area(m, 20)->connect[NM_WEST], 10));
    CHECK(m->ladders[0].top_forward == 0 && m->ladders[0].top_left == 20 && m->ladders[0].bottom_area == 40);
    void *d; size_t n;
    CHECK(nm_nav_write(&nav_quiet, m, &d, &n) == NM_OK);                  /* nothing dangling is left */
    free(d);
    nm_mesh_free(m);

    m = make_mesh(0);
    uint8_t rm2[4] = { 0, 0, 1, 0 };                                      /* area 30: holds hiding spot 102 */
    CHECK(nm_mesh_remove_areas(m, rm2) == NM_OK);
    nm_area *a10 = nm_mesh_area(m, 10);
    CHECK(a10->num_encounters == 1 && a10->encounters[0].num_spots == 2);  /* encounter 30->40 dropped, spot 102 dropped */
    CHECK(nm_mesh_area(m, 40)->num_visible == 2);                          /* its entry for 30 is gone */
    CHECK(nm_nav_write(&nav_quiet, m, &d, &n) == NM_OK);
    free(d);
    uint8_t none[3] = { 0 };
    CHECK(nm_mesh_remove_areas(m, none) == NM_OK && m->num_areas == 3);
    uint8_t all[3] = { 1, 1, 1 };
    CHECK(nm_mesh_remove_areas(m, all) == NM_OK && m->num_areas == 0 && nm_mesh_area(m, 10) == NULL);
    nm_mesh_free(m);
}

/* Reference built independently: the same bilinear formula in double, compared with a tolerance, plus exact
 * corner and clamp behaviour of the float version. */
static void height(void)
{
    nm_area a = { .nw = nm_v3(0, 0, 10), .se = nm_v3(64, 32, 30), .ne_z = 20, .sw_z = 25 };
    CHECK(nm_area_z(&a, 0, 0) == 10 && nm_area_z(&a, 64, 0) == 20 && nm_area_z(&a, 0, 32) == 25 && nm_area_z(&a, 64, 32) == 30);
    CHECK(nm_area_z(&a, -50, -50) == 10 && nm_area_z(&a, 500, 500) == 30 && nm_area_z(&a, 500, -5) == 20);
    for (int i = 0; i < 64; i++)
        for (int j = 0; j < 32; j++) {
            double u = i / 64.0, v = j / 32.0;
            double ref = (10 + u * 10) + v * ((25 + u * 5) - (10 + u * 10));
            CHECK_NEAR(nm_area_z(&a, (float)i, (float)j), ref, 1e-4);
        }
    nm_area degenerate = { .nw = nm_v3(5, 5, 1), .se = nm_v3(5, 9, 3), .ne_z = 7, .sw_z = 8 };
    CHECK(nm_area_z(&degenerate, 5, 7) == 7);                              /* engine returns neZ */
    nm_vec3 c = nm_area_center(&a);
    CHECK(c.x == 32 && c.y == 16 && c.z == 20);
    CHECK(nm_area_corner(&a, NM_NE).x == 64 && nm_area_corner(&a, NM_NE).y == 0 && nm_area_corner(&a, NM_NE).z == 20);
    CHECK(nm_area_corner(&a, NM_SW).z == 25 && nm_area_corner(&a, NM_SE).z == 30 && nm_area_corner(&a, NM_NW).z == 10);
    nm_mesh *m = make_mesh(0);
    CHECK(nm_mesh_connection_count(m) == 6);
    nm_mesh_free(m);
}

int main(void)
{
    ids(); lookup(); removal(); height();
    return nm_test_done();
}
