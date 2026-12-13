/* Ground truth from the engine itself: the corners of shipped NAV files were placed by the engine's downward hull
 * traces, so the same trace must land on the stored height. Shipped TF2 meshes were edited by hand and several maps
 * changed after their mesh was made, so this checks a share of corners, not all of them. min_share sits a little
 * under what was measured (2026-12-13); pl_upward is the weakest, see EngineResearch/Documentation/collision.md.
 * Arguments: map names to measure instead of the checked list. NM_NAV_DUMP=n prints the first n misses. */
#include "navmaker/nm_collision.h"
#include "navmaker/nm_navfile.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

typedef struct map_case { const char *name; bool tf2; double min_share; } map_case;
static const map_case g_cases[] = {
    { "gm_construct", false, 0.990 }, { "gm_flatgrass", false, 0.995 }, { "koth_viaduct", true, 0.980 },
    { "cp_dustbowl", true, 0.950 },   { "pl_upward", true, 0.860 },     { "ctf_2fort", true, 0.970 },
    { "koth_badlands", true, 0.980 },
};
static const char *g_kind[5] = { "none", "world", "disp", "prop", "entity" };

static void print_log(void *user, nm_level level, const char *m)
{
    (void)user;
    if (level >= NM_WARN && getenv("NM_NAV_DUMP"))
        printf("  log: %s\n", m);
}

static nm_content *mount(nm_ctx *ctx, const char *steam, bool tf2)
{
    char dir[600];
    snprintf(dir, sizeof dir, "%s/%s", steam, tf2 ? "Team Fortress 2/tf" : "GarrysMod/garrysmod");
    nm_content *c = nm_content_create(ctx);
    if (c && nm_content_mount_game(c, dir) != NM_OK) {
        nm_content_destroy(c);
        c = NULL;
    }
    return c;
}

/* Returns the share of corners that agree, or -1 when the files are not installed. */
/* A prop entity stands here. The trace must name it by its place in the BSP, not in our own list. */
static void check_entity_index(const nm_world *w, const nm_bsp *bsp)
{
    nm_trace t;
    nm_vec3 p = { -1612, -1512, 0 };
    nm_trace_box(w, p, p, nm_v3(-16, -16, 18), nm_v3(16, 16, 72), NM_MASK_PLAYERSOLID_BRUSHONLY, 0, true, &t);
    CHECK(t.hit == NM_HIT_ENTITY && t.index >= 0 && (uint32_t)t.index < bsp->num_entities);
    if (t.hit != NM_HIT_ENTITY) return;
    printf("  entity at -1612 -1512: %s\n", bsp->entities[t.index].classname);
    CHECK(nm_bsp_value(bsp, &bsp->entities[t.index], "model", "")[0] != 0);
}

static double measure(nm_ctx *ctx, const char *steam, nm_content *c, const char *name, bool tf2)
{
    char path[700];
    snprintf(path, sizeof path, "%s/%s/maps/%s.bsp", steam, tf2 ? "Team Fortress 2/tf" : "GarrysMod/garrysmod", name);
    nm_bsp *bsp = NULL;
    nm_mesh *mesh = NULL;
    nm_world *w = NULL;
    uint8_t *data = NULL;
    size_t size = 0;
    if (nm_bsp_load(ctx, path, &bsp) != NM_OK)
        return -1;
    snprintf(path, sizeof path, "maps/%s.nav", name);
    if (nm_content_read(c, path, &data, &size) != NM_OK || nm_nav_read(ctx, data, size, &mesh) != NM_OK) {
        free(data);
        nm_bsp_free(bsp);
        return -1;
    }
    free(data);
    if (bsp->pak_size)
        CHECK(nm_content_mount_zip(c, bsp->pak, bsp->pak_size) == NM_OK);
    double t0 = nm_now();
    CHECK(nm_world_create(ctx, bsp, c, &w) == NM_OK);
    double t1 = nm_now();
    nm_world_stats s;
    nm_world_get_stats(w, &s);

    float hw = getenv("NM_NAV_HULL") ? (float)atof(getenv("NM_NAV_HULL")) : 0.45f;
    const nm_vec3 mins = { -hw, -hw, 0 }, maxs = { hw, hw, hw ? 55.0f : 0 };
    uint32_t mask = tf2 ? NM_MASK_PLAYERSOLID_BRUSHONLY : NM_MASK_NPCSOLID_BRUSHONLY;
    int total[5] = { 0 }, good[5] = { 0 }, exact[5] = { 0 }, half = 0, two = 0, far = 0, solid = 0, all = 0, ok = 0;
    long traces = 0;
    double t_loop = nm_now();
    int dump = getenv("NM_NAV_DUMP") ? atoi(getenv("NM_NAV_DUMP")) : 0;
    for (uint32_t i = 0; i < mesh->num_areas; i++)
        for (int k = 0; k < NM_NUM_CORNERS; k++) {
            nm_vec3 p = nm_area_corner(&mesh->areas[i], k), a = p, b = p;
            nm_trace t;
            a.z += 10.0f;
            b.z -= 60.0f;
            nm_trace_box(w, a, b, mins, maxs, mask, NM_WALK_THRU_EVERYTHING, true, &t);
            traces++;
            if (t.startsolid) {
                a.z = p.z + 0.5f;
                nm_trace_box(w, a, b, mins, maxs, mask, NM_WALK_THRU_EVERYTHING, true, &t);
                traces++;
            }
            float dz = t.endpos.z - p.z, e = fabsf(dz);
            bool hit = e <= 0.05f && !t.startsolid;
            all++;
            ok += hit;
            total[t.hit]++;
            good[t.hit] += hit;
            exact[t.hit] += hit && e <= 0.002f;
            if (t.startsolid) solid++;
            else if (!hit) e < 0.5f ? half++ : e < 2.0f ? two++ : far++;
            if (getenv("NM_NAV_ALL"))
                printf("  all %d %u %d %.3f %.3f %.3f %.3f %d %d\n", hit, mesh->areas[i].id, k, p.x, p.y, p.z, dz, t.hit, t.index);
            if (!hit && dump-- > 0)
                printf("  area %u corner %d (%.3f %.3f %.3f) dz %.3f %s %d n(%.3f %.3f %.3f) contents %x solid %d\n",
                       mesh->areas[i].id, k, p.x, p.y, p.z, dz, g_kind[t.hit], t.index, t.normal.x, t.normal.y, t.normal.z,
                       t.contents, t.startsolid);
        }
    printf("%-22s %6d corners %6.2f%% |", name, all, all ? 100.0 * ok / all : 0);
    for (int k = 1; k < 5; k++)
        if (total[k])
            printf(" %s %d/%d (%.1f%%, %d within 0.002)", g_kind[k], good[k], total[k], 100.0 * good[k] / total[k], exact[k]);
    printf(" | <0.5: %d <2: %d far: %d startsolid: %d none: %d | build %.0f ms, %.1f MB, props %u missing %u, nav %s\n",
           half, two, far, solid, total[0], (t1 - t0) * 1e3, (double)s.bytes / 1e6, s.props_solid, s.props_missing_model,
           mesh->bsp_size == bsp->file_size ? "same bsp" : "other bsp");
    double secs = nm_now() - t_loop;
    printf("%-22s %ld traces in %.3f s: %.0f traces/s on one thread\n", name, traces, secs, secs > 0 ? traces / secs : 0.0);
    if (!strcmp(name, "pl_upward")) check_entity_index(w, bsp);
    nm_world_destroy(w);
    nm_mesh_free(mesh);
    nm_bsp_free(bsp);
    return all ? (double)ok / all : -1;
}

int main(int argc, char **argv)
{
    const char *steam = getenv("NM_STEAM");
    if (!steam)
        steam = "C:/Program Files (x86)/Steam/steamapps/common";
    nm_ctx ctx = { .log = print_log };
    int measured = 0, n = argc > 1 ? argc - 1 : (int)(sizeof g_cases / sizeof *g_cases);
    for (int i = 0; i < n; i++) {
        map_case one = argc > 1 ? (map_case){ argv[i + 1], strncmp(argv[i + 1], "gm_", 3) != 0, 0 } : g_cases[i];
        nm_content *c = mount(&ctx, steam, one.tf2);     /* per map: the pak lump of a map belongs to it only */
        if (!c)
            continue;
        double share = measure(&ctx, steam, c, one.name, one.tf2);
        nm_content_destroy(c);
        if (share < 0)
            continue;
        measured++;
        CHECK(share >= one.min_share);
    }
    if (!measured) {
        printf("no game maps with NAV files found\n");
        return NM_SKIP;
    }
    return nm_test_done();
}
