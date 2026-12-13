/* The analyzer over real maps: the NAV the game ships against the one we generate.
 *   test_all_quality_maps [-t threads] [-s samples] [-k kind] [-r] [-c] [map...]
 * -s prints samples of every kind (or only of -k), -r only the shipped NAV, -c one line of counts per map. */
#include "navmaker/nm_quality.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

static int g_threads, g_samples;
static bool g_real_only, g_counts;
static const char *g_kind;

typedef struct map { nm_content *content; nm_bsp *bsp; nm_mesh *real; nm_world *world; nm_gen_params p; } map;

static bool map_load(map *m, const char *steam, const char *name)
{
    const bool gmod = !strncmp(name, "gm_", 3);
    nm_ctx ctx = { .threads = g_threads };
    char dir[500], path[700];
    uint8_t *data = NULL;
    size_t size = 0;
    *m = (map){ .content = nm_content_create(&ctx) };
    snprintf(dir, sizeof dir, "%s/%s", steam, gmod ? "GarrysMod/garrysmod" : "Team Fortress 2/tf");
    snprintf(path, sizeof path, "%s/maps/%s.bsp", dir, name);
    bool ok = nm_content_mount_game(m->content, dir) == NM_OK && nm_bsp_load(&ctx, path, &m->bsp) == NM_OK;
    snprintf(path, sizeof path, "maps/%s.nav", name);
    ok = ok && nm_content_read(m->content, path, &data, &size) == NM_OK && nm_nav_read(&ctx, data, size, &m->real) == NM_OK;
    free(data);
    if (ok) nm_bsp_mount_pak(m->bsp, m->content);
    nm_gen_defaults(gmod ? NM_GAME_GMOD : NM_GAME_TF2, &m->p);
    m->p.hiding_spots = m->p.visibility = false;
    return ok && nm_world_create(&ctx, m->bsp, m->content, &m->world) == NM_OK;
}

static void map_free(map *m)
{
    nm_world_destroy(m->world);
    nm_mesh_free(m->real);
    nm_bsp_free(m->bsp);
    nm_content_destroy(m->content);
}

static void print_samples(const nm_quality *q)
{
    for (int k = 0; k < NM_NUM_ISSUE_KINDS; k++) {
        if (g_kind && strcmp(g_kind, nm_issue_id(k))) continue;
        const uint32_t step = 1 + q->by_kind[k] / (uint32_t)(g_samples + !g_samples);
        for (uint32_t i = 0, n = 0; i < q->num_issues; i++) {
            const nm_issue *s = &q->issues[i];
            if ((int)s->kind == k && n++ % step == 0)
                printf("    %-18s %-6s %5u->%-5u dir %2d at %.1f %.1f %.1f value %.1f link %d\n", nm_issue_id(k),
                       nm_severity_id(s->severity), s->area, s->other, s->dir, s->pos.x, s->pos.y, s->pos.z, s->value, s->link);
        }
    }
}

static nm_quality *analyze(const map *m, const nm_mesh *mesh, const char *what)
{
    nm_ctx ctx = { .threads = g_threads };
    nm_quality *q = NULL;
    CHECK(nm_quality_run(&ctx, mesh, m->world, m->bsp, &m->p, &q) == NM_OK);
    if (!q) return NULL;
    printf("  %-5s %5u areas %6u links, %u components (largest %u), coverage %.2f%%, %.2f s, %u uncovered cells\n", what, q->areas,
           q->connections, q->components, q->largest_component, 100 * q->covered_area / q->walkable_area, q->seconds,
           q->num_uncovered);
    if (g_samples) print_samples(q);
    return q;
}

static void print_table(const nm_quality *a, const nm_quality *b)
{
    for (int k = 0; k < NM_NUM_ISSUE_KINDS; k++) {
        uint32_t n[2][NM_NUM_SEVERITIES] = { { 0 } };
        for (int s = 0; s < 2; s++)
            for (uint32_t i = 0; (s ? b : a) && i < (s ? b : a)->num_issues; i++) {
                const nm_issue *v = &(s ? b : a)->issues[i];
                if ((int)v->kind == k) n[s][v->severity]++;
            }
        printf("  %-19s", nm_issue_id(k));
        for (int s = 0; s < 2; s++) {
            printf(" |");
            for (int v = 0; v < NM_NUM_SEVERITIES; v++) printf(" %5u", n[s][v]);
        }
        printf("\n");
    }
}

static bool run_map(const char *steam, const char *name)
{
    map m;
    const bool ok = map_load(&m, steam, name);
    if (ok) {
        nm_ctx ctx = { .threads = g_threads };
        nm_mesh *ours = NULL;
        if (!g_real_only) CHECK(nm_generate(&ctx, m.world, m.bsp, &m.p, &ours) == NM_OK);
        printf("%s %s\n", name, m.real->bsp_size == m.bsp->file_size ? "" : "(OTHER BSP)");
        nm_quality *a = analyze(&m, m.real, "real"), *b = ours ? analyze(&m, ours, "ours") : NULL;
        if (b) CHECK(b->by_kind[NM_ISSUE_BAD_LINK] <= 1 && b->by_kind[NM_ISSUE_OFF_GROUND] + b->by_kind[NM_ISSUE_PARTLY_OFF_GROUND] <= b->areas / 100);
        if (!g_counts) print_table(a, b);
        nm_quality_free(a);
        nm_quality_free(b);
        nm_mesh_free(ours);
    }
    map_free(&m);
    fflush(stdout);
    return ok;
}

int main(int argc, char **argv)
{
    const char *steam = getenv("NM_STEAM");
    if (!steam) steam = "C:/Program Files (x86)/Steam/steamapps/common";
    int done = 0, named = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) g_threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) g_samples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-k") && i + 1 < argc) g_kind = argv[++i];
        else if (!strcmp(argv[i], "-r")) g_real_only = true;
        else if (!strcmp(argv[i], "-c")) g_counts = true;
        else named++, done += run_map(steam, argv[i]);
    }
    if (!named) done += run_map(steam, "ctf_2fort") + run_map(steam, "koth_viaduct");
    if (!done) {
        printf("no game map with a NAV file found\n");
        return NM_SKIP;
    }
    return nm_test_done();
}
