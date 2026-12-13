/* Loads every installed TF2 / GMod map and checks what must hold for real data:
 * spawn leafs are not solid, displacement grids start on their face's corners, solid prop models resolve. */
#include "navmaker/nm_bsp.h"
#include "navmaker/nm_content.h"
#include "nm_test.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

typedef struct {
    char path[1024], game;                  /* game: 't' TF2, 'g' GMod */
    nm_status st;
    int version;
    uint32_t faces, brushes, disps, props, solid_props, phy_ok, phy_missing, mdl_missing, spawns, spawn_solid, disp_bad;
    uint32_t leafs, ents;
    double seconds;
    char first_missing[160];
} result;

static nm_content *g_base[2];
static const char *g_rootdir;

static void quiet_log(void *user, nm_level lv, const char *msg)
{ if (lv >= NM_ERROR) printf("  log: %s\n", msg); }

static bool resolve(const nm_content *base, const nm_content *pak, const char *p)
{ return (pak && nm_content_exists(pak, p)) || nm_content_exists(base, p); }

static bool is_spawn(const char *cn)
{
    return !strcmp(cn, "info_player_teamspawn") || !strcmp(cn, "info_player_start") || !strcmp(cn, "info_player_deathmatch") ||
           !strcmp(cn, "info_player_terrorist") || !strcmp(cn, "info_player_counterterrorist");
}

static void check_one(void *user, size_t b, size_t e, int worker)
{
    result *res = user;
    for (size_t i = b; i < e; i++) {
        result *r = &res[i];
        nm_ctx ctx = { .threads = 1, .log = quiet_log };
        double t0 = nm_now();
        nm_bsp *bsp;
        r->st = nm_bsp_load(&ctx, r->path, &bsp);
        if (r->st != NM_OK) continue;
        r->version = bsp->version;
        r->faces = bsp->num_faces; r->brushes = bsp->num_brushes; r->disps = 0; r->props = bsp->num_props;
        r->leafs = bsp->num_leafs; r->ents = bsp->num_entities;
        for (uint32_t d = 0; d < bsp->num_disps; d++) {
            const nm_bsp_disp *dp = &bsp->disps[d];
            if (!dp->power) continue;
            r->disps++;
            int ps = (1 << dp->power) + 1;
            const nm_bsp_face *f = &bsp->faces[dp->face];
            /* the 4 corners must be exactly the face's own points */
            int hit = 0;
            for (int k = 0; k < 4; k++) {
                int32_t s = bsp->surfedges[f->first_edge + k];
                nm_vec3 p = s < 0 ? bsp->vertices[bsp->edges[-s][1]] : bsp->vertices[bsp->edges[s][0]];
                for (int c = 0; c < 4; c++)
                    if (!memcmp(&p, &dp->corners[c], sizeof p)) { hit++; break; }
            }
            /* grid corners sit on the corners once the displacement is removed: (0,0)=c0 (ps-1,0)=c1 (ps-1,ps-1)=c2 (0,ps-1)=c3 */
            const nm_vec3 *v = bsp->disp_verts + dp->first_vert;
            nm_vec3 g[4] = { v[0], v[(ps - 1) * ps], v[(ps - 1) * ps + ps - 1], v[ps - 1] };
            bool close_ = true;
            for (int c = 0; c < 4; c++) {
                nm_vec3 df = nm_sub(g[c], dp->corners[c]);
                close_ &= nm_dot(df, df) < 4096.0f * 4096.0f;            /* displacement distances stay within a map */
            }
            if (hit != 4 || !close_ || dp->first_vert + (uint32_t)(ps * ps) > bsp->num_disp_verts) r->disp_bad++;
        }
        for (uint32_t k = 0; k < bsp->num_entities; k++) {
            const nm_bsp_entity *en = &bsp->entities[k];
            if (!is_spawn(en->classname) || (r->game == 't' && strcmp(en->classname, "info_player_teamspawn"))) continue;
            r->spawns++;
            int32_t leaf = nm_bsp_point_leaf(bsp, nm_bsp_vec(bsp, en, "origin", nm_v3(0, 0, 0)));
            if (leaf < 0 || (bsp->leafs[leaf].contents & 1)) {
                r->spawn_solid++;
                printf("%s: %s at leaf %d outside or solid\n", strrchr(r->path, '/') + 1, en->classname, leaf);
            }
        }
        nm_content *pak = nm_content_create(NULL);
        if (bsp->pak_size) nm_content_mount_zip(pak, bsp->pak, bsp->pak_size);
        /* one lookup per dictionary entry; props then count by model */
        uint8_t *known = calloc(bsp->num_prop_models ? bsp->num_prop_models : 1, 1);   /* 1 no mdl, 2 mdl only, 3 mdl+phy */
        for (uint32_t k = 0; k < bsp->num_prop_models; k++) {
            char path[200];
            snprintf(path, sizeof path, "%s", bsp->prop_models[k]);
            size_t l = strlen(path);
            known[k] = resolve(g_base[r->game == 'g'], pak, path) ? 2 : 1;
            if (l > 4) strcpy(path + l - 4, ".phy");
            if (known[k] == 2 && resolve(g_base[r->game == 'g'], pak, path)) known[k] = 3;
            else if (known[k] == 2 && !r->first_missing[0]) snprintf(r->first_missing, sizeof r->first_missing, "%s", path);
        }
        for (uint32_t k = 0; k < bsp->num_props; k++) {
            const nm_bsp_prop *p = &bsp->props[k];
            if (p->solid != 6) continue;
            r->solid_props++;
            if (known[p->model] == 1) r->mdl_missing++;
            else if (known[p->model] == 3) r->phy_ok++;
            else r->phy_missing++;
        }
        free(known);
        nm_content_destroy(pak);
        nm_bsp_free(bsp);
        r->seconds = nm_now() - t0;
    }
}

static size_t add_maps(result **v, size_t n, char game, const char *dir)
{
    char pat[1200];
#ifdef _WIN32
    snprintf(pat, sizeof pat, "%s/*.bsp", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return n;
    do {
        *v = realloc(*v, (n + 1) * sizeof **v);
        memset(&(*v)[n], 0, sizeof **v);
        snprintf((*v)[n].path, sizeof (*v)[n].path, "%s/%s", dir, fd.cFileName);
        (*v)[n].game = game;
        n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#endif
    return n;
}

int main(void)
{
    const char *root = getenv("NM_STEAM");
    if (!root) root = "C:/Program Files (x86)/Steam/steamapps/common";
    g_rootdir = root;
    char tf[600], gm[600], buf[700];
    snprintf(tf, sizeof tf, "%s/Team Fortress 2/tf", root);
    snprintf(gm, sizeof gm, "%s/GarrysMod/garrysmod", root);
    result *res = NULL;
    size_t n = 0;
    snprintf(buf, sizeof buf, "%s/maps", tf);
    n = add_maps(&res, n, 't', buf);
    const char *gmaps[] = { "maps/gm_construct.bsp", "maps/gm_flatgrass.bsp", "download/maps/rp_downtown_smile.bsp",
                            "addons/disgrace_city_13_paris/maps/rp_city13_paris.bsp" };
    for (int i = 0; i < 4; i++) {
        snprintf(buf, sizeof buf, "%s/%s", gm, gmaps[i]);
        FILE *f = nm_fopen(buf, "rb");
        if (!f) continue;
        fclose(f);
        res = realloc(res, (n + 1) * sizeof *res);
        memset(&res[n], 0, sizeof *res);
        snprintf(res[n].path, sizeof res[n].path, "%s", buf);
        res[n++].game = 'g';
    }
    if (n == 0) { printf("no installed maps found under %s; skipped\n", root); return NM_SKIP; }

    /* Each worker holds one whole map (up to ~400 MB with its props): 4 workers keep the peak under 2 GB. */
    nm_ctx ctx = { .threads = getenv("NM_TEST_THREADS") ? atoi(getenv("NM_TEST_THREADS")) : 4, .log = quiet_log };
    double t0 = nm_now();
    g_base[0] = nm_content_create(&ctx);
    g_base[1] = nm_content_create(&ctx);
    CHECK(nm_content_mount_game(g_base[0], tf) == NM_OK);
    double t1 = nm_now();
    nm_status gst = nm_content_mount_game(g_base[1], gm);
    CHECK(gst == NM_OK || gst == NM_ERR_IO);
    printf("mounted TF2 in %.2fs and GMod in %.2fs\n", t1 - t0, nm_now() - t1);

    double t2 = nm_now();
    CHECK(nm_parallel_for(&ctx, n, 1, check_one, res) == NM_OK);
    double wall = nm_now() - t2;

    uint32_t mdl_missing = 0, mdl_missing_tf = 0, ok = 0, solid = 0, phy_ok = 0, phy_miss = 0, spawns = 0, spawn_solid = 0, disps = 0, disp_bad = 0, props = 0;
    uint64_t faces = 0, brushes = 0;
    int vers[32] = { 0 };
    double slow = 0;
    const char *slow_name = "";
    for (size_t i = 0; i < n; i++) {
        result *r = &res[i];
        if (r->st != NM_OK) { printf("FAILED %s: %s\n", r->path, nm_status_text(r->st)); CHECK(r->st == NM_OK); continue; }
        ok++; vers[r->version & 31]++;
        mdl_missing += r->mdl_missing;
        if (r->game == 't') mdl_missing_tf += r->mdl_missing;
        solid += r->solid_props; phy_ok += r->phy_ok; phy_miss += r->phy_missing; spawns += r->spawns;
        spawn_solid += r->spawn_solid; disps += r->disps; disp_bad += r->disp_bad; props += r->props;
        faces += r->faces; brushes += r->brushes;
        if (r->mdl_missing || r->disp_bad)
            printf("%s: missing .mdl %u, bad disps %u\n", strrchr(r->path, '/') + 1, r->mdl_missing, r->disp_bad);
        if (r->seconds > slow) { slow = r->seconds; slow_name = r->path; }
    }
    printf("%u/%zu maps loaded in %.2fs wall (threads: %d); versions: v20=%d v21=%d v19=%d\n", ok, n, wall, ctx.threads, vers[20], vers[21], vers[19]);
    printf("slowest map: %s %.2fs\n", strrchr(slow_name, '/') ? strrchr(slow_name, '/') + 1 : slow_name, slow);
    printf("totals: %llu faces, %llu brushes, %u displacements, %u props (%u solid)\n", (unsigned long long)faces,
           (unsigned long long)brushes, disps, props, solid);
    printf("solid prop models with .phy found: %u of %u (models with a .mdl) (%.2f%% share)\n", phy_ok, phy_ok + phy_miss,
           phy_ok + phy_miss ? 100.0 * phy_ok / (phy_ok + phy_miss) : 100.0);
    printf("solid prop models whose .mdl is missing: %u (TF2 maps: %u)\n", mdl_missing, mdl_missing_tf);
    printf("player spawns inside a solid leaf: %u of %u\n", spawn_solid, spawns);
    CHECK(disp_bad == 0);
    CHECK(spawn_solid == 0);
    CHECK(mdl_missing_tf == 0);
    CHECK(ok == n);
    nm_content_destroy(g_base[0]);
    nm_content_destroy(g_base[1]);
    free(res);
    return nm_test_done();
}
