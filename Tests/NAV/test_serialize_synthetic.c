/* Synthetic meshes: every field set, round trips for each sub-version, refusal of what the engine would misread,
 * retargeting between games. */
#include "nav_util.h"

static void round_trip(uint32_t sub)
{
    nm_mesh *m = make_mesh(sub), *r = NULL;
    void *d1 = NULL, *d2 = NULL; size_t n1 = 0, n2 = 0;
    CHECK(nm_nav_write(&nav_quiet, m, &d1, &n1) == NM_OK);
    CHECK(nm_nav_read(&nav_quiet, d1, n1, &r) == NM_OK);
    CHECK(r && mesh_equal(m, r));
    CHECK(r && nm_nav_write(&nav_quiet, r, &d2, &n2) == NM_OK && n1 == n2 && !memcmp(d1, d2, n1));
    nm_mesh *c = nm_mesh_clone(m);
    CHECK(c && mesh_equal(m, c));
    nm_mesh_free(c); nm_mesh_free(r); nm_mesh_free(m); free(d1); free(d2);
}

static nm_status write_status(nm_mesh *m)
{
    void *d; size_t n;
    nm_status st = nm_nav_write(&nav_quiet, m, &d, &n);
    if (st == NM_OK) free(d);
    return st;
}

/* Each lambda-less case: break one thing, expect refusal, and a working mesh before it. */
static void refusals(void)
{
    nm_mesh *m = make_mesh(2);
    CHECK(write_status(m) == NM_OK);
    nm_ids_add(&m->areas[0].connect[NM_WEST], 999);          CHECK(write_status(m) == NM_ERR_FORMAT);
    nm_ids_remove(&m->areas[0].connect[NM_WEST], 999);       CHECK(write_status(m) == NM_OK);
    nm_ids_add(&m->areas[0].connect[NM_NORTH], 10);          CHECK(write_status(m) == NM_ERR_FORMAT);  /* self */
    nm_ids_remove(&m->areas[0].connect[NM_NORTH], 10);
    m->areas[0].encounters[0].to_area = 77;                  CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].encounters[0].to_area = 20;
    m->areas[0].encounters[0].spots[1].spot_id = 5000;       CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].encounters[0].spots[1].spot_id = 102;
    m->areas[0].encounters[0].from_dir = 4;                  CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].encounters[0].from_dir = NM_EAST;
    m->areas[3].inherit_visibility = 31;                     CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[3].inherit_visibility = 40;                     CHECK(write_status(m) == NM_ERR_FORMAT);  /* itself */
    m->areas[3].inherit_visibility = 10;
    m->areas[0].visible[0].area = 31;                        CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].visible[0].area = 20;
    nm_ids_add(&m->areas[0].ladders_up, 8);                  CHECK(write_status(m) == NM_ERR_FORMAT);
    nm_ids_remove(&m->areas[0].ladders_up, 8);
    m->ladders[0].bottom_area = 55;                          CHECK(write_status(m) == NM_ERR_FORMAT);
    m->ladders[0].bottom_area = 40;
    m->ladders[0].dir = 4;                                   CHECK(write_status(m) == NM_ERR_FORMAT);
    m->ladders[0].dir = 0;
    m->areas[1].id = 10;                                     CHECK(write_status(m) == NM_ERR_FORMAT);  /* duplicate */
    m->areas[1].id = 0;                                      CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[1].id = 20;
    m->areas[0].place = 3;                                   CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].place = 1;
    m->areas[0].hiding[1].id = 100;                          CHECK(write_status(m) == NM_ERR_FORMAT);  /* duplicate spot */
    m->areas[0].hiding[1].id = 101;
    m->areas[0].nw.x = NAN;                                  CHECK(write_status(m) == NM_ERR_FORMAT);
    m->areas[0].nw.x = 0;
    m->areas[1].custom_size = 0;                             CHECK(write_status(m) == NM_ERR_FORMAT);  /* TF word missing */
    m->areas[1].custom_size = 4;
    free(m->places[1]); m->places[1] = strdup("");           CHECK(write_status(m) == NM_ERR_FORMAT);
    free(m->places[1]); m->places[1] = calloc(300, 1); memset(m->places[1], 'x', 299);
    CHECK(write_status(m) == NM_ERR_FORMAT);                                                            /* over 255 */
    free(m->places[1]); m->places[1] = strdup("Mid");
    m->subversion = 3;                                       CHECK(write_status(m) == NM_ERR_FORMAT);
    m->subversion = 2;
    m->version = 15;                                         CHECK(write_status(m) == NM_ERR_FORMAT);
    m->version = 16;
    m->custom_pre_size = 1;                                  CHECK(write_status(m) == NM_ERR_FORMAT);
    m->custom_pre_size = 0;
    CHECK(write_status(m) == NM_OK);
    /* counts over the field size are refused, not clamped */
    nm_area *a = &m->areas[1];
    a->hiding = calloc(256, sizeof *a->hiding); a->num_hiding = 256;
    for (uint32_t i = 0; i < 256; i++) a->hiding[i].id = 7000 + i;
    CHECK(write_status(m) == NM_ERR_FORMAT);
    nm_mesh_free(m);
    nm_mesh *empty = nm_mesh_create(); empty->version = 16;
    CHECK(write_status(empty) == NM_ERR_FORMAT);
    nm_mesh_free(empty);
}

static void retarget(void)
{
    nm_mesh *m = make_mesh(2);
    uint32_t log0 = (uint32_t)nav_log_count;
    CHECK(nm_nav_retarget(&nav_quiet, m, NM_GAME_GMOD) == NM_OK);
    CHECK((uint32_t)nav_log_count > log0);                                /* the dropped TF flags were logged */
    CHECK(m->subversion == 0 && m->areas[0].custom_size == 0 && m->custom_post_size == 0);
    CHECK(write_status(m) == NM_OK);
    CHECK(nm_nav_retarget(&nav_quiet, m, NM_GAME_TF2) == NM_OK);
    CHECK(m->subversion == 2 && m->areas[2].custom_size == 4 && !memcmp(m->areas[2].custom, "\0\0\0\0", 4));
    CHECK(write_status(m) == NM_OK);
    CHECK(nm_nav_retarget(&nav_quiet, m, NM_GAME_CSS) == NM_OK);
    CHECK(m->subversion == 1 && m->areas[0].custom_size == 1 && m->areas[0].custom[0] == 0);
    void *d; size_t n; nm_mesh *r;
    CHECK(nm_nav_write(&nav_quiet, m, &d, &n) == NM_OK && nm_nav_read(&nav_quiet, d, n, &r) == NM_OK && mesh_equal(m, r));
    nm_mesh_free(r); free(d);
    nm_mesh_free(m);
    nm_game g;
    CHECK(nm_game_from_id("tf2", &g) && g == NM_GAME_TF2 && !nm_game_from_id("nope", &g));
    CHECK(nm_game_format_of(NM_GAME_GMOD)->subversion == 0 && nm_game_format_of(NM_GAME_TF2)->subversion == 2);
}

static void read_errors(void)
{
    nm_mesh *m = make_mesh(0), *r;
    void *d; size_t n;
    CHECK(nm_nav_write(&nav_quiet, m, &d, &n) == NM_OK);
    uint8_t *b = d;
    b[0] ^= 1;                                   CHECK(nm_nav_read(&nav_quiet, b, n, &r) == NM_ERR_FORMAT); b[0] ^= 1;
    b[4] = 17;                                   CHECK(nm_nav_read(&nav_quiet, b, n, &r) == NM_ERR_VERSION);
    b[4] = 4;                                    CHECK(nm_nav_read(&nav_quiet, b, n, &r) == NM_ERR_VERSION);
    b[4] = 16; b[8] = 9;                         CHECK(nm_nav_read(&nav_quiet, b, n, &r) == NM_ERR_VERSION);  /* unknown sub-version */
    CHECK(nm_nav_read(&nav_quiet, b, 0, &r) == NM_ERR_FORMAT);
    free(d); nm_mesh_free(m);
}

int main(void)
{
    for (uint32_t sub = 0; sub < 3; sub++) round_trip(sub);
    refusals();
    retarget();
    read_errors();
    return nm_test_done();
}
