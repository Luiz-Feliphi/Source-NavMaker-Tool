/* Versions 5 to 15 are built byte by byte from the engine's Load order (nav_file.cpp) and read. */
#include "nav_util.h"

static void area(bytes *s, uint32_t v, uint32_t id, uint32_t other, uint32_t sub, int approach)
{
    B32(s, id);
    if (v <= 8) B8(s, 0x5A); else if (v < 13) B16(s, 0x1234); else B32(s, 0x80001234u);
    BV(s, 0, 0, 5); BV(s, 32, 32, 7); BF(s, 6); BF(s, 8);
    for (int d = 0; d < 4; d++) { B32(s, d == 1); if (d == 1) B32(s, other); }
    B8(s, 1); B32(s, 500 + id); BV(s, 1, 2, 3); B8(s, 1);                          /* one hiding spot */
    if (v < 15) {                                                                    /* approach areas */
        B8(s, approach);
        for (int i = 0; i < approach; i++) { B32(s, id); B32(s, other); B8(s, 3); B32(s, id); B8(s, 4); }
    }
    B32(s, 1);                                                                       /* one encounter */
    B32(s, id); B8(s, NM_EAST); B32(s, other); B8(s, NM_WEST); B8(s, 1); B32(s, 500 + id); B8(s, 128);
    B16(s, 1);                                                                       /* place */
    if (v >= 7) { B32(s, 1); B32(s, 77); B32(s, 0); }                                /* ladders up / down */
    if (v >= 8) { BF(s, 1.5f); BF(s, 2.5f); }
    if (v >= 11) for (int c = 0; c < 4; c++) BF(s, 0.5f * (c + 1));
    if (v >= 16) { B32(s, 1); B32(s, other); B8(s, 2); B32(s, 0); }
    if (sub == 2) B32(s, 0xCAFE0000u + id);
}

static void build(bytes *s, uint32_t v, uint32_t sub)
{
    s->n = 0;
    B32(s, 0xFEEDFACEu); B32(s, v);
    if (v >= 10) B32(s, sub);
    B32(s, 987654);
    if (v >= 14) B8(s, 1);
    B16(s, 1); B16(s, 4); for (const char *c = "Mid"; ; c++) { B8(s, *c); if (!*c) break; }
    if (v > 11) B8(s, 1);
    B32(s, 2);
    area(s, v, 1, 2, sub, 2);
    area(s, v, 2, 1, sub, 0);
    if (v >= 6) {
        B32(s, 1); B32(s, 77); BF(s, 18); BV(s, 1, 1, 100); BV(s, 1, 1, 0); BF(s, 100); B32(s, NM_SOUTH);
        if (v == 6) B8(s, 1);
        B32(s, 1); B32(s, 2); B32(s, 0); B32(s, 0); B32(s, 2);
    }
}

int main(void)
{
    static bytes s;
    for (uint32_t v = 5; v <= 16; v++) {
        for (uint32_t sub = 0; sub <= (v >= 10 ? 2u : 0u); sub += 2) {
            build(&s, v, sub);
            nm_mesh *m = NULL;
            nm_status st = nm_nav_read(&nav_quiet, s.b, s.n, &m);
            CHECK(st == NM_OK);
            if (st != NM_OK) continue;
            CHECK(m->version == v && m->subversion == (v >= 10 ? sub : 0) && m->bsp_size == 987654);
            CHECK(m->analyzed == (v >= 14) && m->has_unnamed_areas == (v > 11) && m->num_places == 1 && !strcmp(m->places[0], "Mid"));
            CHECK(m->num_areas == 2 && m->num_ladders == (v >= 6 ? 1u : 0u) && !m->custom_post_size);
            const nm_area *a = &m->areas[0];
            CHECK(a->id == 1 && a->attributes == (v <= 8 ? 0x5Au : v < 13 ? 0x1234u : 0x80001234u));
            CHECK(a->nw.z == 5 && a->se.x == 32 && a->ne_z == 6 && a->sw_z == 8);
            CHECK(a->connect[NM_EAST].count == 1 && a->connect[NM_EAST].v[0] == 2 && !a->connect[NM_NORTH].count);
            CHECK(a->num_hiding == 1 && a->hiding[0].id == 501 && a->hiding[0].pos.z == 3 && a->hiding[0].flags == 1);
            CHECK(a->num_encounters == 1 && a->encounters[0].to_area == 2 && a->encounters[0].to_dir == NM_WEST);
            CHECK(a->encounters[0].num_spots == 1 && a->encounters[0].spots[0].spot_id == 501 && a->encounters[0].spots[0].t == 128);
            CHECK(a->place == 1);
            CHECK(a->ladders_up.count == (v >= 7 ? 1u : 0u) && (v < 7 || a->ladders_up.v[0] == 77));
            CHECK(a->occupy_time[1] == (v >= 8 ? 2.5f : 0.0f) && a->light[3] == (v >= 11 ? 2.0f : 0.0f));
            CHECK(a->num_visible == (v >= 16 ? 1u : 0u) && (v < 16 || (a->visible[0].area == 2 && a->visible[0].flags == 2)));
            CHECK(a->custom_size == (sub == 2 ? 4u : 0u) && (sub != 2 || !memcmp(a->custom, "\x01\0\xFE\xCA", 4)));
            CHECK(m->areas[1].id == 2 && m->areas[1].hiding[0].id == 502);
            if (v >= 6) CHECK(m->ladders[0].id == 77 && m->ladders[0].bottom_area == 2 && m->ladders[0].dir == NM_SOUTH
                              && m->ladders[0].length == 100 && m->ladders[0].top_forward == 1 && m->ladders[0].top_left == 2);
            /* every one of them can be rewritten as version 16 and read back unchanged */
            void *d; size_t n; nm_mesh *r;
            m->version = 16;
            if (sub == 1) m->subversion = 0;
            nm_status ws = nm_nav_write(&nav_quiet, m, &d, &n);
            if (v >= 7) CHECK(ws == NM_OK);                                          /* v5/6 have no area-to-ladder lists */
            if (ws == NM_OK) { CHECK(nm_nav_read(&nav_quiet, d, n, &r) == NM_OK && mesh_equal(m, r)); nm_mesh_free(r); free(d); }
            nm_mesh_free(m);
        }
    }
    /* what the engine does not read */
    build(&s, 4, 0); nm_mesh *m;
    CHECK(nm_nav_read(&nav_quiet, s.b, s.n, &m) == NM_ERR_VERSION);
    build(&s, 16, 7);
    CHECK(nm_nav_read(&nav_quiet, s.b, s.n, &m) == NM_ERR_VERSION);
    return nm_test_done();
}
