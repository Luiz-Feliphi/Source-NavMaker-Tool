/* Generates a mesh for real maps and compares it with the NAV file the game ships.
 *   test_all_generate_compare [-t threads] [-d dumps] [-o folder] [-q] [-f] [map...]
 * -d prints the largest differences, -o saves our .nav, -q skips the analysis, -f adds a start position in
 * every part of the real mesh that the first run does not reach (places the author marked by hand). */
#include "navmaker/nm_generate.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

#define CELL 250.0f
static int g_threads, g_dump;
static bool g_quick, g_fill;
static const char *g_out;
typedef struct result { double coverage, identical, accepted; } result;

/* The author of gm_flatgrass marked the plain by hand. The exact spot is lost; this one gives nearly his partition. */
static const nm_vec3 g_flatgrass[] = { { -512, 576, -12287 }, { -2025, 250, -12700 } };

typedef struct grid { const nm_mesh *m; uint32_t *head, *next, *area; uint32_t n; int w, h; float x0, y0; } grid;

static int cell_of(float v, float o, int n)
{
    int c = (int)floorf((v - o) / CELL);
    return c < 0 ? 0 : c >= n ? n - 1 : c;
}

static void grid_build(grid *g, const nm_mesh *m)
{
    float x1 = -1e9f, y1 = -1e9f;
    *g = (grid){ .m = m, .x0 = 1e9f, .y0 = 1e9f };
    for (uint32_t i = 0; i < m->num_areas; i++) {
        g->x0 = fminf(g->x0, m->areas[i].nw.x);
        g->y0 = fminf(g->y0, m->areas[i].nw.y);
        x1 = fmaxf(x1, m->areas[i].se.x);
        y1 = fmaxf(y1, m->areas[i].se.y);
    }
    g->w = m->num_areas ? (int)((x1 - g->x0) / CELL) + 1 : 1;
    g->h = m->num_areas ? (int)((y1 - g->y0) / CELL) + 1 : 1;
    g->head = calloc((size_t)g->w * (size_t)g->h, sizeof(uint32_t));
    for (int pass = 0; pass < 2; pass++) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < m->num_areas; i++) {
            const nm_area *a = &m->areas[i];
            for (int y = cell_of(a->nw.y, g->y0, g->h); y <= cell_of(a->se.y, g->y0, g->h); y++)
                for (int x = cell_of(a->nw.x, g->x0, g->w); x <= cell_of(a->se.x, g->x0, g->w); x++, n++)
                    if (pass) {
                        g->area[n] = i;
                        g->next[n] = g->head[y * g->w + x];
                        g->head[y * g->w + x] = n + 1;
                    }
        }
        if (!pass) {
            g->area = malloc((n + 1) * sizeof(uint32_t));
            g->next = malloc((n + 1) * sizeof(uint32_t));
        }
    }
}

static void grid_free(grid *g)
{
    free(g->head);
    free(g->next);
    free(g->area);
}

/* The area under x, y whose height is nearest to z; dz gets the difference. */
static const nm_area *grid_at(const grid *g, float x, float y, float z, float *dz)
{
    const nm_area *best = NULL;
    *dz = 1e9f;
    if (!g->m->num_areas) return NULL;
    for (uint32_t e = g->head[cell_of(y, g->y0, g->h) * g->w + cell_of(x, g->x0, g->w)]; e; e = g->next[e - 1]) {
        const nm_area *a = &g->m->areas[g->area[e - 1]];
        if (x < a->nw.x || x > a->se.x || y < a->nw.y || y > a->se.y) continue;
        float d = nm_area_z(a, x, y) - z;
        if (fabsf(d) < fabsf(*dz)) {
            *dz = d;
            best = a;
        }
    }
    return best;
}

/* ---- comparison ---- */

typedef struct miss { float size; uint32_t id; nm_vec3 at; } miss;
static int by_size(const void *a, const void *b)
{ return (((const miss *)a)->size < ((const miss *)b)->size) - (((const miss *)a)->size > ((const miss *)b)->size); }

/* Share of a's surface that b covers at the same height. */
static double covered(const nm_mesh *a, const grid *b, int dump, const char *what)
{
    double all = 0, hit = 0;
    miss *misses = calloc(a->num_areas + 1, sizeof *misses);
    for (uint32_t i = 0; i < a->num_areas; i++) {
        const nm_area *r = &a->areas[i];
        float dx = r->se.x - r->nw.x, dy = r->se.y - r->nw.y;
        int nx = (int)fmaxf(1, roundf(dx / 25)), ny = (int)fmaxf(1, roundf(dy / 25)), found = 0;
        nm_vec3 at = { 0 };
        for (int y = 0; y < ny; y++)
            for (int x = 0; x < nx; x++) {
                float px = r->nw.x + dx * ((float)x + 0.5f) / (float)nx, py = r->nw.y + dy * ((float)y + 0.5f) / (float)ny, dz;
                float z = nm_area_z(r, px, py);
                if (grid_at(b, px, py, z, &dz) && fabsf(dz) <= 18) found++;
                else at = nm_v3(px, py, z);
            }
        double part = (double)dx * dy / (nx * ny);
        all += part * nx * ny;
        hit += part * found;
        misses[i] = (miss){ (float)(part * (nx * ny - found)), r->id, at };
    }
    qsort(misses, a->num_areas, sizeof *misses, by_size);
    for (int i = 0; i < dump && i < (int)a->num_areas && misses[i].size > 0; i++)
        printf("    %s: area %u, %.0f sq units missing, e.g. at %.1f %.1f %.1f\n", what, misses[i].id, misses[i].size,
               misses[i].at.x, misses[i].at.y, misses[i].at.z);
    free(misses);
    return all > 0 ? hit / all : 0;
}

static bool same_shape(const nm_area *a, const nm_area *b)
{
    for (int c = 0; c < 4; c++) {
        nm_vec3 d = nm_sub(nm_area_corner(a, c), nm_area_corner(b, c));
        if (fabsf(d.x) > 0.1f || fabsf(d.y) > 0.1f || fabsf(d.z) > 0.1f) return false;
    }
    return true;
}

static const nm_area *twin(const nm_area *a, const grid *g)
{
    float x = (a->nw.x + a->se.x) / 2, y = (a->nw.y + a->se.y) / 2;
    for (uint32_t e = g->head[cell_of(y, g->y0, g->h) * g->w + cell_of(x, g->x0, g->w)]; e; e = g->next[e - 1])
        if (same_shape(a, &g->m->areas[g->area[e - 1]])) return &g->m->areas[g->area[e - 1]];
    return NULL;
}

typedef struct links { uint32_t both, same; } links;
static links compare_links(const nm_mesh *a, const nm_area **tw, int dump, const char *what)
{
    links l = { 0 };
    for (uint32_t i = 0; i < a->num_areas; i++)
        for (int d = 0; tw[i] && d < 4; d++)
            for (uint32_t k = 0; k < a->areas[i].connect[d].count; k++) {
                const nm_area *to = nm_mesh_area(a, a->areas[i].connect[d].v[k]);
                if (!to || !tw[to - a->areas]) continue;
                l.both++;
                if (nm_ids_has(&tw[i]->connect[d], tw[to - a->areas]->id)) l.same++;
                else if (dump-- > 0) {
                    nm_vec3 p = nm_area_center(&a->areas[i]), q = nm_area_center(to);
                    printf("    %s: link %u->%u side %d, %.0f %.0f %.0f to %.0f %.0f %.0f\n", what, a->areas[i].id, to->id, d,
                           p.x, p.y, p.z, q.x, q.y, q.z);
                }
            }
    return l;
}

static uint32_t root(uint32_t *p, uint32_t i)
{
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

static uint32_t components(const nm_mesh *m, double *largest, uint32_t *label)
{
    uint32_t *p = malloc((m->num_areas + 1) * sizeof *p), n = 0;
    double *size = calloc(m->num_areas + 1, sizeof *size), all = 0, best = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) p[i] = i;
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < m->areas[i].connect[d].count; k++) {
                const nm_area *b = nm_mesh_area(m, m->areas[i].connect[d].v[k]);
                if (b) p[root(p, i)] = root(p, (uint32_t)(b - m->areas));
            }
    for (uint32_t i = 0; i < m->num_areas; i++) {
        const nm_area *a = &m->areas[i];
        double s = (double)(a->se.x - a->nw.x) * (a->se.y - a->nw.y);
        uint32_t r = root(p, i);
        if (label) label[i] = r;
        if (r == i) n++;
        size[r] += s;
        all += s;
        best = fmax(best, size[r]);
    }
    *largest = all > 0 ? best / all : 0;
    free(p);
    free(size);
    return n;
}

static uint32_t spots_found(const nm_mesh *a, const nm_mesh *b, uint32_t *flags, int dump, const char *what)
{
    uint32_t n = 0;
    grid g;
    grid_build(&g, b);
    *flags = 0;
    for (uint32_t i = 0; i < a->num_areas; i++)
        for (uint32_t k = 0; k < a->areas[i].num_hiding; k++) {
            const nm_hiding_spot *h = &a->areas[i].hiding[k], *same = NULL;
            for (uint32_t e = g.head[cell_of(h->pos.y, g.y0, g.h) * g.w + cell_of(h->pos.x, g.x0, g.w)]; e && !same; e = g.next[e - 1]) {
                const nm_area *o = &b->areas[g.area[e - 1]];
                for (uint32_t j = 0; j < o->num_hiding; j++) {
                    nm_vec3 v = nm_sub(o->hiding[j].pos, h->pos);
                    if (nm_dot(v, v) <= 1) same = &o->hiding[j];
                }
            }
            n += same != NULL;
            *flags += same && same->flags == h->flags;
            if ((!same || same->flags != h->flags) && dump-- > 0)
                printf("    %s: spot in area %u at %.1f %.1f %.1f flags %d, other has %d\n", what, a->areas[i].id, h->pos.x,
                       h->pos.y, h->pos.z, h->flags, same ? same->flags : 0);
        }
    grid_free(&g);
    return n;
}

static uint32_t spot_count(const nm_mesh *m)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) n += m->areas[i].num_hiding;
    return n;
}

static int visible_flags(const nm_mesh *m, const nm_area *a, uint32_t id)
{
    if (!a->num_visible && !a->inherit_visibility) return 0;
    for (uint32_t i = 0; i < a->num_visible; i++)
        if (a->visible[i].area == id) return a->visible[i].flags;
    const nm_area *from = a->inherit_visibility ? nm_mesh_area(m, a->inherit_visibility) : NULL;
    for (uint32_t i = 0; from && i < from->num_visible; i++)
        if (from->visible[i].area == id) return from->visible[i].flags;
    return 0;
}

/* Over the pairs of identical areas, a sample of them: how often both files agree. */
static void compare_visibility(const nm_mesh *a, const nm_mesh *b, const nm_area **tw)
{
    uint32_t table[2][2] = { { 0 } }, flags = 0, n = 0;
    uint32_t step = 1 + a->num_areas / 150;
    for (uint32_t i = 0; i < a->num_areas; i += step)
        for (uint32_t k = 0; tw[i] && k < a->num_areas; k += 1 + step / 4) {
            if (!tw[k]) continue;
            int va = visible_flags(a, &a->areas[i], a->areas[k].id), vb = visible_flags(b, tw[i], tw[k]->id);
            table[va != 0][vb != 0]++;
            flags += va == vb;
            n++;
        }
    if (n)
        printf("  visibility, %u pairs: both %u, only real %u, only ours %u, neither %u; same flags %.2f%%\n", n, table[1][1],
               table[1][0], table[0][1], table[0][0], 100.0 * flags / n);
}

/* nm_test_link over every connection the real mesh has: how many it accepts. */
static double test_links(const nm_world *w, const nm_gen_params *p, const nm_mesh *m)
{
    uint32_t n[NM_LINK_TOO_NARROW + 1] = { 0 }, all = 0;
    int dump = g_dump;
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < m->areas[i].connect[d].count; k++) {
                const nm_area *a = &m->areas[i], *b = nm_mesh_area(m, a->connect[d].v[k]);
                if (!b) continue;
                float width;
                nm_link r = nm_test_link(w, p, a, b, d, &width);
                n[r]++;
                all++;
                if (r != NM_LINK_OK && r != NM_LINK_TOO_NARROW && dump-- > 0)
                    printf("    refused (%d): %u->%u side %d, (%.0f %.0f)-(%.0f %.0f) z %.1f to (%.0f %.0f)-(%.0f %.0f) z %.1f\n", r,
                           a->id, b->id, d, a->nw.x, a->nw.y, a->se.x, a->se.y, nm_area_center(a).z, b->nw.x, b->nw.y,
                           b->se.x, b->se.y, nm_area_center(b).z);
            }
    double good = all ? (double)(n[NM_LINK_OK] + n[NM_LINK_TOO_NARROW]) / all : 1;
    printf("  link test over %u real links: ok %.2f%%, narrow %u, blocked %u, too high %u, too low %u, not adjacent %u\n", all,
           all ? 100.0 * n[NM_LINK_OK] / all : 100, n[NM_LINK_TOO_NARROW], n[NM_LINK_BLOCKED], n[NM_LINK_TOO_HIGH],
           n[NM_LINK_TOO_LOW], n[NM_LINK_NOT_ADJACENT]);
    return good;
}

static void attributes(const nm_mesh *m, char *out, size_t size)
{
    static const struct { uint32_t bit; const char *name; } g_bits[] = {
        { NM_NAV_CROUCH, "crouch" }, { NM_NAV_JUMP, "jump" }, { NM_NAV_STAIRS, "stairs" }, { NM_NAV_NO_MERGE, "nomerge" },
        { NM_NAV_OBSTACLE_TOP, "top" } };
    size_t n = 0;
    for (size_t b = 0; b < sizeof g_bits / sizeof *g_bits; b++) {
        uint32_t c = 0;
        for (uint32_t i = 0; i < m->num_areas; i++) c += (m->areas[i].attributes & g_bits[b].bit) != 0;
        n += (size_t)snprintf(out + n, size - n, "%s%s %u", b ? ", " : "", g_bits[b].name, c);
    }
}

/* ---- running ---- */

typedef struct clocks { const char *name[32]; double at[32]; int n; bool verbose; } clocks;
static void on_progress(void *user, const nm_progress *p)
{
    clocks *c = user;
    if (c->n < 31 && (!c->n || strcmp(c->name[c->n - 1], p->stage))) {
        c->name[c->n] = p->stage;
        c->at[c->n++] = nm_now();
    }
}
static void on_log(void *user, nm_level level, const char *m)
{
    if (((clocks *)user)->verbose || level >= NM_WARN) printf("  [%d] %s\n", level, m);
}

/* One start position in each part of the real mesh that ours leaves out. */
static uint32_t author_marks(const nm_mesh *real, const grid *ours, nm_vec3 *out, uint32_t cap)
{
    uint32_t *label = malloc((real->num_areas + 1) * sizeof *label), n = 0;
    double largest;
    components(real, &largest, label);
    for (uint32_t r = 0; r < real->num_areas && n < cap; r++) {
        if (label[r] != r) continue;
        uint32_t best = UINT32_MAX, in = 0, missing = 0;
        float best_size = 0;
        for (uint32_t i = 0; i < real->num_areas; i++) {
            if (label[i] != r) continue;
            const nm_area *a = &real->areas[i];
            nm_vec3 c = nm_area_center(a);
            float dz, size = (a->se.x - a->nw.x) * (a->se.y - a->nw.y);
            in++;
            if (grid_at(ours, c.x, c.y, c.z, &dz) && fabsf(dz) < 18) continue;
            missing++;
            if (size > best_size) {
                best = i;
                best_size = size;
            }
        }
        if (missing * 2 > in && best != UINT32_MAX) out[n++] = nm_add(nm_area_center(&real->areas[best]), nm_v3(0, 0, 10));
    }
    free(label);
    return n;
}

static bool compare(const char *steam, const char *name, result *res)
{
    const bool tf2 = strncmp(name, "gm_", 3) != 0;
    const char *folder = tf2 ? "Team Fortress 2/tf" : "GarrysMod/garrysmod";
    char path[700];
    clocks clk = { .verbose = g_dump > 0 };
    nm_ctx ctx = { .threads = g_threads, .log = on_log, .progress = on_progress, .user = &clk };
    nm_ctx quiet = { .threads = g_threads };
    nm_content *c = nm_content_create(&quiet);
    nm_bsp *bsp = NULL;
    nm_mesh *real = NULL, *ours = NULL;
    nm_world *w = NULL;
    uint8_t *data = NULL;
    size_t size = 0;
    snprintf(path, sizeof path, "%s/%s", steam, folder);
    bool ok = nm_content_mount_game(c, path) == NM_OK;
    snprintf(path, sizeof path, "%s/%s/maps/%s.bsp", steam, folder, name);
    ok = ok && nm_bsp_load(&quiet, path, &bsp) == NM_OK;
    snprintf(path, sizeof path, "maps/%s.nav", name);
    ok = ok && nm_content_read(c, path, &data, &size) == NM_OK && nm_nav_read(&quiet, data, size, &real) == NM_OK;
    if (ok) nm_bsp_mount_pak(bsp, c);
    ok = ok && nm_world_create(&quiet, bsp, c, &w) == NM_OK;
    if (ok) {
        nm_mesh_reindex(real);
        nm_gen_params p;
        nm_gen_defaults(tf2 ? NM_GAME_TF2 : NM_GAME_GMOD, &p);
        if (g_quick) p.hiding_spots = p.visibility = false;
        if (!strcmp(name, "gm_flatgrass")) {
            p.user_seeds = g_flatgrass;
            p.num_user_seeds = 2;
        }
        nm_vec3 marks[256];
        double t0 = nm_now();
        CHECK(nm_generate(&ctx, w, bsp, &p, &ours) == NM_OK);
        double t1 = nm_now();
        grid gr, go;
        grid_build(&gr, real);
        grid_build(&go, ours ? ours : real);
        if (ours && g_fill && (p.num_user_seeds = author_marks(real, &go, marks, 256))) {
            printf("  %u author marks added\n", p.num_user_seeds);
            p.user_seeds = marks;
            grid_free(&go);
            nm_mesh_free(ours);
            ours = NULL;
            clk.n = 0;
            t0 = nm_now();
            CHECK(nm_generate(&ctx, w, bsp, &p, &ours) == NM_OK);
            t1 = nm_now();
            grid_build(&go, ours);
        }
        ok = ours != NULL;
        if (ok) {
            const nm_area **tr = calloc(real->num_areas + 1, sizeof *tr), **to = calloc(ours->num_areas + 1, sizeof *to);
            uint32_t same = 0, attr = 0, mine = 0;
            for (uint32_t i = 0; i < real->num_areas; i++) {
                tr[i] = twin(&real->areas[i], &go);
                same += tr[i] != NULL;
                attr += tr[i] && (tr[i]->attributes & 0x7FFF) == (real->areas[i].attributes & 0x7FFF);
            }
            for (uint32_t i = 0; i < ours->num_areas; i++) mine += (to[i] = twin(&ours->areas[i], &gr)) != NULL;
            res->coverage = covered(real, &go, g_dump, "only real");
            double back = covered(ours, &gr, g_dump, "only ours"), lr, lo;
            links a = compare_links(real, tr, g_dump, "only real"), b = compare_links(ours, to, g_dump, "only ours");
            uint32_t cr = components(real, &lr, NULL), co = components(ours, &lo, NULL), f1, f2;
            uint32_t s1 = spots_found(real, ours, &f1, g_dump, "only real"), s2 = spots_found(ours, real, &f2, 0, "");
            uint32_t n1 = spot_count(real), n2 = spot_count(ours);
            char at[200], ao[200];
            attributes(real, at, sizeof at);
            attributes(ours, ao, sizeof ao);
            printf("%-16s %s real %5u areas %6u links | ours %5u areas %6u links | %.2f s\n", name,
                   real->bsp_size == bsp->file_size ? "same bsp " : "OTHER BSP", real->num_areas, nm_mesh_connection_count(real),
                   ours->num_areas, nm_mesh_connection_count(ours), t1 - t0);
            printf("  real surface covered %.2f%%, ours covered by real %.2f%%\n", 100 * res->coverage, 100 * back);
            printf("  identical areas %.2f%% of real, %.2f%% of ours; their attributes equal %.2f%%\n",
                   100.0 * same / real->num_areas, 100.0 * mine / ours->num_areas, same ? 100.0 * attr / same : 0);
            printf("  links between identical areas: real found in ours %.2f%% of %u, ours found in real %.2f%% of %u\n",
                   a.both ? 100.0 * a.same / a.both : 0, a.both, b.both ? 100.0 * b.same / b.both : 0, b.both);
            printf("  components real %u (largest %.1f%%), ours %u (largest %.1f%%)\n", cr, 100 * lr, co, 100 * lo);
            printf("  real: %s\n  ours: %s\n", at, ao);
            if (!g_quick) {
                printf("  hiding spots real %u, ours %u; real found %.2f%% (same flags %.2f%%), ours found %.2f%%\n", n1, n2,
                       n1 ? 100.0 * s1 / n1 : 0, n1 ? 100.0 * f1 / n1 : 0, n2 ? 100.0 * s2 / n2 : 0);
                compare_visibility(real, ours, tr);
            }
            res->identical = (double)same / real->num_areas;
            res->accepted = test_links(w, &p, real);
            printf("  stages:");
            clk.at[clk.n] = t1;
            for (int i = 0; i < clk.n; i++) printf(" %s %.2f", clk.name[i], clk.at[i + 1] - clk.at[i]);
            printf("\n");
            if (g_out) {
                snprintf(path, sizeof path, "%s/%s.nav", g_out, name);
                CHECK(nm_nav_save(&ctx, ours, path) == NM_OK);
            }
            free(tr);
            free(to);
        }
        grid_free(&gr);
        if (ours) grid_free(&go);
    }
    free(data);
    nm_world_destroy(w);
    nm_mesh_free(ours);
    nm_mesh_free(real);
    nm_bsp_free(bsp);
    nm_content_destroy(c);
    fflush(stdout);
    return ok;
}

int main(int argc, char **argv)
{
    /* koth_viaduct: 0.94 with the merge rule of the engine, which lets areas leave uneven ground (follows_ground). */
    static const struct { const char *name; double coverage, identical; } g_maps[] = {
        { "gm_flatgrass", 0.999, 0.98 }, { "koth_viaduct", 0.999, 0.92 }, { "ctf_2fort", 0.999, 0.95 } };
    const char *steam = getenv("NM_STEAM");
    if (!steam) steam = "C:/Program Files (x86)/Steam/steamapps/common";
    int done = 0, named = 0;
    result r = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) g_threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) g_dump = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) g_out = argv[++i];
        else if (!strcmp(argv[i], "-q")) g_quick = true;
        else if (!strcmp(argv[i], "-f")) g_fill = true;
        else named++, done += compare(steam, argv[i], &r);
    }
    for (size_t i = 0; !named && i < sizeof g_maps / sizeof *g_maps; i++)
        if (compare(steam, g_maps[i].name, &r)) {
            done++;
            CHECK(r.coverage >= g_maps[i].coverage && r.identical >= g_maps[i].identical && r.accepted > 0.99);
        }
    if (!done) {
        printf("no game map with a NAV file found\n");
        return NM_SKIP;
    }
    return nm_test_done();
}
