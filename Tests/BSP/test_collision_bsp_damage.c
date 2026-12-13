/* The BSP loader on a map built here (so the answers are known), and on damaged copies of it and of a small real map:
 * cut and flipped bytes must give an error or a map whose every index is valid, never a crash or a huge allocation. */
#include "navmaker/nm_bsp.h"
#include "navmaker/nm_collision.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <direct.h>
#endif

#define MAP_PATH "Tests/_data/bsp_synthetic.bsp"
#define DMG "Tests/_data/bsp_synthetic_damaged.bsp"

typedef struct buf { uint8_t *p; size_t n, cap; } buf;
static void put(buf *b, const void *d, size_t n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2; b->p = realloc(b->p, b->cap); }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void i32(buf *b, int32_t v) { put(b, &v, 4); }
static void i16(buf *b, int v) { int16_t c = (int16_t)v; put(b, &c, 2); }
static void f32(buf *b, float v) { put(b, &v, 4); }
static void pad(buf *b, size_t n) { for (size_t i = 0; i < n; i++) { uint8_t z = 0; put(b, &z, 1); } }

static const char ENTITIES[] =
    "{\n\"classname\" \"worldspawn\"\n\"skyname\" \"sky_day01\"\n\"mapversion\" \"5\"\n}\n"
    "{ \"classname\" \"info_player_teamspawn\" \"origin\" \"10 20 -30.5\" \"TeamNum\" \"2\" \"targetname\" \"first\" \"targetname\" \"second\" }\n"
    "// a comment between entities\n"
    "{ \"CLASSNAME\" \"func_wall\" \"model\" \"*0\" \"Angles\" \"0 90 0\" }\n"
    "{ \"classname\" \"has space\" \"key with space\" \"value with spaces  and  tabs\t\" \"empty\" \"\" }\n"
    "{ \"classname\" \"lacks_close\" \"origin\" \"1 2 3\"\n"
    "{ \"classname\" \"after\" \"model\" \"*77\" }\n"
    "stray \"quoted\" junk\n"
    "{ \"classname\" \"key_without_value\" \"alone\" }\n"
    "{ \"classname\" \"last\" \"unterminated\" \"string";

/* lumps: 0 entities, 1 planes, 5 nodes, 6 texinfo, 10 leafs, 14 models, 17 leafbrushes, 18 brushes, 19 brushsides */
static void build_map_with_face(buf *out, const char *entities, size_t ent_len, int surfedge)
{
    buf lump[64] = { { 0 } };
    if (surfedge >= 0) {                            /* lumps 3, 12, 13, 7: one point, edge 0 is garbage, edge 1 is good */
        pad(&lump[3], 12);
        i16(&lump[12], -1); i16(&lump[12], -1); pad(&lump[12], 4);
        i32(&lump[13], surfedge);
        pad(&lump[7], 8); i16(&lump[7], 1); i16(&lump[7], 0); i16(&lump[7], -1); pad(&lump[7], 42);
    }
    put(&lump[0], entities, ent_len);
    static const float pl[6][4] = { { 0, 0, 1, 0 }, { 0, 0, -1, 100 }, { 1, 0, 0, 1000 }, { -1, 0, 0, 1000 }, { 0, 1, 0, 1000 }, { 0, -1, 0, 1000 } };
    for (int i = 0; i < 6; i++) { f32(&lump[1], pl[i][0]); f32(&lump[1], pl[i][1]); f32(&lump[1], pl[i][2]); f32(&lump[1], pl[i][3]); i32(&lump[1], 2); }
    i32(&lump[5], 0); i32(&lump[5], -1); i32(&lump[5], -2); pad(&lump[5], 20);            /* one node: above is leaf 0, below leaf 1 */
    pad(&lump[6], 72);                                                                  /* one texinfo, flags 0 */
    for (int l = 0; l < 2; l++) {                                                        /* leafs, 32 byte version */
        i32(&lump[10], l ? 1 : 0); i16(&lump[10], l); i16(&lump[10], 0); pad(&lump[10], 12);
        i16(&lump[10], 0); i16(&lump[10], 0); i16(&lump[10], 0); i16(&lump[10], l ? 1 : 0); i16(&lump[10], 0); i16(&lump[10], 0);
    }
    for (int i = 0; i < 3; i++) f32(&lump[14], -1000);                                   /* the world model */
    for (int i = 0; i < 3; i++) f32(&lump[14], 1000);
    pad(&lump[14], 12);
    i32(&lump[14], 0); i32(&lump[14], 0); i32(&lump[14], 0);
    i16(&lump[17], 0);
    i32(&lump[18], 0); i32(&lump[18], 6); i32(&lump[18], NM_CONTENTS_SOLID);
    for (int i = 0; i < 6; i++) { i16(&lump[19], i); i16(&lump[19], 0); i16(&lump[19], -1); i16(&lump[19], 0); }

    i32(out, 0x50534256); i32(out, 20);                                                  /* "VBSP", version */
    size_t table = out->n, ofs = 1036;
    pad(out, 64 * 16 + 4);
    for (int i = 0; i < 64; i++) {
        int32_t e[4] = { (int32_t)(lump[i].n ? ofs : 0), (int32_t)lump[i].n, i == 10 ? 1 : 0, 0 };
        memcpy(out->p + table + 16 * i, e, 16);
        ofs += lump[i].n;
    }
    int32_t rev = 5;
    memcpy(out->p + table + 64 * 16, &rev, 4);
    for (int i = 0; i < 64; i++) { put(out, lump[i].p, lump[i].n); free(lump[i].p); }
}

static void build_map(buf *out, const char *entities, size_t ent_len) { build_map_with_face(out, entities, ent_len, -1); }

/* Folders synced by a cloud client can refuse a rename for a moment: try again. */
static nm_status write_file(const char *path, const void *d, size_t n)
{
    nm_status st = NM_ERR_IO;
    for (int i = 0; i < 20 && st != NM_OK; i++) {
        st = nm_write_file_atomic(path, d, n);
#ifdef _WIN32
        if (st != NM_OK) Sleep(25);
#endif
    }
    return st;
}

static void quiet(void *u, nm_level lv, const char *m) { (void)u; (void)lv; (void)m; }

static int count_kv(const nm_bsp *b, const nm_bsp_entity *e, const char *key)
{
    int n = 0;
    for (uint32_t i = 0; i < e->num_kv; i++)
        n += !strcmp(b->kvs[e->first_kv + i].key, key);
    return n;
}

static void test_entities(const nm_bsp *b)
{
    CHECK(b->version == 20 && b->map_revision == 5);
    CHECK(b->num_planes == 6 && b->num_nodes == 1 && b->num_leafs == 2 && b->num_models == 1 && b->num_brushes == 1);
    CHECK(b->num_entities == 8);
    const nm_bsp_entity *e = b->entities;
    CHECK(!strcmp(e[0].classname, "worldspawn") && e[0].num_kv == 3 && e[0].model == -1);
    CHECK(!strcmp(nm_bsp_value(b, &e[0], "skyname", ""), "sky_day01"));
    CHECK(!strcmp(nm_bsp_value(b, &e[0], "SkyName", ""), "sky_day01"));                 /* keys: any case */
    CHECK(!strcmp(nm_bsp_value(b, &e[0], "missing", "fb"), "fb"));
    /* repeated keys stay, in file order; a lookup gives the first */
    CHECK(!strcmp(e[1].classname, "info_player_teamspawn") && e[1].num_kv == 5);
    CHECK(count_kv(b, &e[1], "targetname") == 2);
    CHECK(!strcmp(nm_bsp_value(b, &e[1], "targetname", ""), "first"));
    CHECK(!strcmp(b->kvs[e[1].first_kv + 3].value, "first") && !strcmp(b->kvs[e[1].first_kv + 4].value, "second"));
    nm_vec3 o = nm_bsp_vec(b, &e[1], "origin", nm_v3(9, 9, 9));
    CHECK(o.x == 10 && o.y == 20 && o.z == -30.5f);
    nm_vec3 f = nm_bsp_vec(b, &e[1], "nothing", nm_v3(9, 8, 7));
    CHECK(f.x == 9 && f.y == 8 && f.z == 7);
    f = nm_bsp_vec(b, &e[1], "TeamNum", nm_v3(9, 8, 7));                                 /* "2" is not a vector */
    CHECK(f.x == 9);
    /* the classname key is found in any case, brush models resolve to their index */
    CHECK(!strcmp(e[2].classname, "func_wall") && e[2].model == 0);
    CHECK(nm_bsp_vec(b, &e[2], "angles", nm_v3(0, 0, 0)).y == 90);
    CHECK(!strcmp(nm_bsp_value(b, &e[3], "key with space", ""), "value with spaces  and  tabs\t"));
    CHECK(!strcmp(nm_bsp_value(b, &e[3], "empty", "x"), ""));
    /* damage: a missing "}" ends the entity at the next "{"; a model index beyond the map is not a brush model */
    CHECK(!strcmp(e[4].classname, "lacks_close") && e[4].num_kv == 2);
    CHECK(!strcmp(e[5].classname, "after") && e[5].model == -1);
    CHECK(!strcmp(e[6].classname, "key_without_value"));
    CHECK(!strcmp(e[7].classname, "last"));
}

static void test_world_on_synthetic(const nm_bsp *b)
{
    nm_world *w = NULL;
    CHECK(nm_world_create(NULL, b, NULL, &w) == NM_OK);
    nm_trace t;
    nm_trace_line(w, nm_v3(10, 10, 100), nm_v3(10, 10, -50), NM_MASK_PLAYERSOLID_BRUSHONLY, 0, true, &t);
    CHECK(t.hit == NM_HIT_WORLD && fabs(t.endpos.z - 0.03125) < 1e-5 && t.normal.z == 1);
    nm_trace_line(w, nm_v3(10, 10, -50), nm_v3(10, 10, 50), NM_MASK_PLAYERSOLID_BRUSHONLY, 0, true, &t);
    CHECK(t.startsolid && !t.allsolid);
    nm_trace_line(w, nm_v3(10, 10, 100), nm_v3(10, 10, 50), NM_MASK_PLAYERSOLID_BRUSHONLY, 0, true, &t);
    CHECK(t.hit == NM_HIT_NONE && t.endpos.z == 50);
    CHECK(nm_point_contents(w, nm_v3(0, 0, -10)) == NM_CONTENTS_SOLID);
    CHECK(nm_point_contents(w, nm_v3(0, 0, 10)) == 0);
    CHECK(nm_bsp_point_leaf(b, nm_v3(0, 0, 10)) == 0 && nm_bsp_point_leaf(b, nm_v3(0, 0, -10)) == 1);
    nm_world_destroy(w);
}

/* Map compilers leave edges with garbage in them: harmless until a face uses one. */
static void garbage_edges(void)
{
    nm_ctx ctx = { .log = quiet };
    for (int edge = 0; edge < 2; edge++) {
        buf m = { 0 };
        build_map_with_face(&m, ENTITIES, sizeof ENTITIES - 1, edge);
        CHECK(write_file(DMG, m.p, m.n) == NM_OK);
        nm_bsp *b = NULL;
        CHECK(nm_bsp_load(&ctx, DMG, &b) == (edge ? NM_OK : NM_ERR_FORMAT));
        nm_bsp_free(b);
        free(m.p);
    }
}

/* A loaded map, however it was damaged, must be safe to use. */
static void exercise(const nm_bsp *b)
{
    for (uint32_t i = 0; i < b->num_nodes; i++) {
        CHECK(b->nodes[i].plane >= 0 && (uint32_t)b->nodes[i].plane < b->num_planes);
        for (int k = 0; k < 2; k++) {
            int32_t c = b->nodes[i].children[k];
            CHECK(c >= 0 ? (uint32_t)c < b->num_nodes : (uint32_t)(-1 - c) < b->num_leafs);
        }
    }
    for (uint32_t i = 0; i < b->num_brushes; i++)
        CHECK((uint32_t)b->brushes[i].first_side + (uint32_t)b->brushes[i].num_sides <= b->num_brushsides);
    for (uint32_t i = 0; i < b->num_entities; i++)
        CHECK(b->entities[i].first_kv + b->entities[i].num_kv <= b->num_kvs && b->entities[i].classname);
    for (uint32_t i = 0; i < b->num_props; i++)
        CHECK(b->props[i].model < b->num_prop_models);
    nm_ctx ctx = { .threads = 1, .log = quiet };
    nm_world *w = NULL;
    if (nm_world_create(&ctx, b, NULL, &w) == NM_OK) {
        nm_trace t;
        nm_trace_box(w, nm_v3(0, 0, 500), nm_v3(0, 0, -500), nm_v3(-16, -16, 0), nm_v3(16, 16, 72), NM_MASK_PLAYERSOLID_BRUSHONLY, 0, true, &t);
        nm_trace_line(w, nm_v3(-400, 300, 90), nm_v3(300, -200, -80), NM_MASK_NPCSOLID, 0, true, &t);
        (void)nm_point_contents(w, nm_v3(1, 2, 3));
        nm_world_destroy(w);
    }
    (void)nm_bsp_point_leaf(b, nm_v3(1, 2, 3));
}

static size_t peak_commit(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc))
        return pmc.PeakPagefileUsage;
#endif
    return 0;
}

typedef struct damage_stats { int tried, loaded, rejected; } damage_stats;

static void damage_loop(const uint8_t *orig, size_t n, damage_stats *s, bool every_byte, unsigned seed)
{
    nm_ctx ctx = { .threads = 1, .log = quiet };
    uint8_t *m = malloc(n);
    unsigned r = seed;
    size_t flips = every_byte ? n : 160;
    for (size_t k = 0; k < flips; k++) {
        size_t i = k;
        if (!every_byte) {
            r = r * 1664525u + 1013904223u;
            i = k % 3 == 0 ? (r >> 8) % 1036 : (r >> 8) % n;                              /* a third of them in the header */
        }
        r = r * 1664525u + 1013904223u;
        memcpy(m, orig, n);
        m[i] = (uint8_t)(m[i] ^ (r >> 16 | 1));
        if (!every_byte && k % 5 == 0 && i + 3 < n) { m[i + 1] = 0xFF; m[i + 2] = 0xFF; m[i + 3] = 0x7F; }
        CHECK(write_file(DMG, m, n) == NM_OK);
        nm_bsp *b = NULL;
        s->tried++;
        if (nm_bsp_load(&ctx, DMG, &b) == NM_OK) {
            s->loaded++;
            exercise(b);
            nm_bsp_free(b);
        } else {
            s->rejected++;
            CHECK(b == NULL);
        }
    }
    size_t step = every_byte ? 7 : n / 60 + 1;
    for (size_t cut = 1; cut < n; cut += step) {
        CHECK(write_file(DMG, orig, cut) == NM_OK);
        nm_bsp *b = NULL;
        s->tried++;
        if (nm_bsp_load(&ctx, DMG, &b) == NM_OK) {
            s->loaded++;
            exercise(b);
            nm_bsp_free(b);
        } else
            s->rejected++;
    }
    free(m);
}

int main(void)
{
    garbage_edges();
#ifdef _WIN32
    _mkdir("Tests/_data");
#endif
    buf f = { 0 };
    build_map(&f, ENTITIES, sizeof ENTITIES - 1);
    CHECK(write_file(MAP_PATH, f.p, f.n) == NM_OK);
    nm_ctx ctx = { .threads = 1, .log = quiet };
    nm_bsp *b = NULL;
    CHECK(nm_bsp_load(&ctx, MAP_PATH, &b) == NM_OK);
    if (b) {
        test_entities(b);
        test_world_on_synthetic(b);
        nm_bsp_free(b);
    }
    CHECK(nm_bsp_load(&ctx, "Tests/_data/no_such_file.bsp", &b) == NM_ERR_IO && !b);

    /* header faults */
    uint8_t *m = malloc(f.n);
    memcpy(m, f.p, f.n); m[0] = 'X';
    CHECK(write_file(DMG, m, f.n) == NM_OK && nm_bsp_load(&ctx, DMG, &b) == NM_ERR_FORMAT);
    memcpy(m, f.p, f.n); m[4] = 30;
    CHECK(write_file(DMG, m, f.n) == NM_OK && nm_bsp_load(&ctx, DMG, &b) == NM_ERR_VERSION);
    memcpy(m, f.p, f.n); m[4] = 19;
    CHECK(write_file(DMG, m, f.n) == NM_OK && nm_bsp_load(&ctx, DMG, &b) == NM_OK);
    nm_bsp_free(b);
    CHECK(write_file(DMG, f.p, 500) == NM_OK && nm_bsp_load(&ctx, DMG, &b) == NM_ERR_FORMAT);
    free(m);

    damage_stats s = { 0 };
    damage_loop(f.p, f.n, &s, true, 1);
    printf("synthetic map: %d damaged copies, %d loaded, %d rejected\n", s.tried, s.loaded, s.rejected);
    CHECK(s.rejected > 0 && s.loaded > 0);

    /* a small real map, if one is installed */
    const char *steam = getenv("NM_STEAM");
    char path[600];
    snprintf(path, sizeof path, "%s/Team Fortress 2/tf/maps/cp_cloak.bsp", steam ? steam : "C:/Program Files (x86)/Steam/steamapps/common");
    uint8_t *real = NULL;
    size_t rn = 0;
    if (nm_read_file(path, &real, &rn) == NM_OK) {
        size_t before = peak_commit();
        damage_stats rs = { 0 };
        double t0 = nm_now();
        damage_loop(real, rn, &rs, false, 4242);
        size_t after = peak_commit();
        printf("cp_cloak: %d damaged copies, %d loaded, %d rejected, %.1f s, peak commit %.0f MB\n", rs.tried, rs.loaded,
               rs.rejected, nm_now() - t0, (double)after / 1048576.0);
        CHECK(rs.rejected > 0);
        CHECK(!after || after < ((size_t)1 << 30));                      /* a lump size from a flipped byte never reserves gigabytes */
        (void)before;
        free(real);
    } else
        printf("no real map to damage (%s)\n", path);
    free(f.p);
    return nm_test_done();
}
