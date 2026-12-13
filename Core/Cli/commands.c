/* The commands. Each returns a status; g_error may hold a better text than the status has. */
#include "cli.h"
#include <stdlib.h>

/* ---- loading ---- */

static void mount(job *j, const options *o, const char *bsp_path, const nm_game *game)
{
    char dir[PATH_SIZE];
    for (uint32_t i = 0; i < o->num_content; i++) {
        nm_status st = nm_content_mount_game(j->content, o->content[i]);
        if (st != NM_OK)
            nm_log(&j->ctx, NM_WARN, "cannot use the content folder %s: %s", o->content[i], nm_status_text(st));
    }
    if (o->num_content) return;
    if (game_dir_above(bsp_path, dir) || (game && game_find(*game, dir))) {
        nm_log(&j->ctx, NM_INFO, "game content: %s", dir);
        nm_content_mount_game(j->content, dir);
    } else {
        nm_log(&j->ctx, NM_WARN, "no game folder found: props whose files are not inside the map will be missing. "
               "Use --content");
    }
}

/* Maps are often handed out as an addon folder: maps/ next to models/. */
static void mount_addon(job *j, const char *bsp_path)
{
    char dir[PATH_SIZE], models[PATH_SIZE + 16];
    snprintf(dir, sizeof dir, "%s/../..", bsp_path);
    snprintf(models, sizeof models, "%s/models", dir);
    if (!path_exists(models) || nm_content_mount_dir(j->content, dir) != NM_OK) return;
    nm_log(&j->ctx, NM_INFO, "using the models next to the map's folder");
}

static nm_status load_map(job *j, const options *o, const char *path, const nm_game *game)
{
    job_stage(j, "bsp");
    nm_status st = nm_bsp_load(&j->ctx, path, &j->bsp);
    if (st != NM_OK) {
        fail("%s: %s", path, nm_status_text(st));
        return st;
    }
    job_stage(j, "content");
    j->content = nm_content_create(&j->ctx);
    if (!j->content) return NM_ERR_MEMORY;
    if (nm_bsp_mount_pak(j->bsp, j->content) != NM_OK)                          /* the map's own files win */
        nm_log(&j->ctx, NM_WARN, "the files packed into the map cannot be read: props that need them will be missing");
    mount_addon(j, path);
    mount(j, o, path, game);
    if (nm_cancelled(&j->ctx)) return NM_ERR_CANCELLED;
    job_stage(j, "collision");
    return nm_world_create(&j->ctx, j->bsp, j->content, &j->world);
}

static nm_status load_nav(job *j, const char *path, nm_mesh **m)
{
    nm_status st = nm_nav_load(&j->ctx, path, m);
    if (st != NM_OK) fail("%s: %s", path, nm_status_text(st));
    return st;
}

static uint32_t missing_props(const job *j)
{
    nm_world_stats s = { 0 };
    if (j->world) nm_world_get_stats(j->world, &s);
    return s.props_missing_model;
}

/* --game, else the folder of the map, else what the file says. */
static nm_game game_of_nav(const options *o, const nm_mesh *m)
{
    char dir[PATH_SIZE];
    nm_game g;
    if (o->has_game) return o->game;
    if (game_dir_above(o->bsp ? o->bsp : o->input, dir) && game_guess(dir, &g)) return g;
    return m->subversion == 2 ? NM_GAME_TF2 : m->subversion == 1 ? NM_GAME_CSS : NM_GAME_GMOD;
}

static void no_passes(nm_gen_params *p)
{
    p->hiding_spots = p->encounter_spots = p->sniper_spots = p->visibility = p->occupy_times = false;
}

bool read_params(const options *o, nm_game game, nm_gen_params *p)
{
    nm_gen_defaults(game, p);
    for (uint32_t i = 0; i < o->num_sets; i++)
        if (!settings_apply(p, o->sets[i], g_error, sizeof g_error)) return false;
    if (o->quick) no_passes(p);
    p->user_seeds = o->seeds;
    p->num_user_seeds = o->num_seeds;
    return true;
}

/* ---- results ---- */

static bool same_mesh(const nm_mesh *a, const nm_mesh *b)
{
    return a->num_areas == b->num_areas && a->num_ladders == b->num_ladders && a->bsp_size == b->bsp_size &&
           nm_mesh_connection_count(a) == nm_mesh_connection_count(b);
}

/* Reads the finished bytes back before anything reaches the disk. */
static nm_status save_mesh(job *j, const nm_mesh *m, const char *path)
{
    void *data;
    size_t size;
    nm_mesh *back = NULL;
    job_stage(j, "validate");
    nm_status st = nm_nav_write(&j->ctx, m, &data, &size);
    if (st != NM_OK) return st;
    st = nm_nav_read(&j->ctx, data, size, &back);
    if (st == NM_OK && !same_mesh(m, back)) st = NM_ERR_FORMAT;
    if (st != NM_OK) fail("the finished mesh did not read back; nothing was written");
    if (st == NM_OK && nm_cancelled(&j->ctx)) st = NM_ERR_CANCELLED;
    if (st == NM_OK) {
        job_stage(j, "save");
        st = nm_write_file_atomic(path, data, size);
        if (st != NM_OK) fail("cannot write %s", path);
    }
    nm_mesh_free(back);
    free(data);
    return st;
}

static nm_status publish(job *j, const options *o, const result *r)
{
    if (o->report) {
        nm_status st = result_report(j, r, o->report);
        if (st != NM_OK) {
            fail("cannot write %s", o->report);
            return st;
        }
    }
    if (!j->json) {
        result_print(r);
        return NM_OK;
    }
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "summary");
    result_summary(r, &b);
    j_close(&b, '}');
    job_line(&b);
    return NM_OK;
}

/* ---- generate, analyze, optimize ---- */

typedef struct work { nm_mesh *mesh; nm_quality *before, *after; nm_changes changes; } work;

static void work_free(work *w)
{
    nm_mesh_free(w->mesh);
    nm_quality_free(w->before);
    nm_quality_free(w->after);
    nm_changes_free(&w->changes);
}

static nm_status measure(job *j, const nm_mesh *m, const nm_gen_params *p, nm_quality **q)
{
    return nm_quality_run(&j->ctx, m, j->world, j->bsp, p, q);
}

static nm_status improve(job *j, work *w, const nm_gen_params *p, const nm_optimize_options *opt)
{
    nm_status st = measure(j, w->mesh, p, &w->before);
    return st == NM_OK ? nm_optimize(&j->ctx, w->mesh, j->world, j->bsp, p, opt, &w->changes) : st;
}

/* With --optimize the analysis passes run last: hiding spots and visibility belong to the final areas. */
static nm_status make_mesh(job *j, const options *o, work *w, const nm_gen_params *p, const nm_optimize_options *opt)
{
    nm_gen_params first = *p;
    if (o->optimize) no_passes(&first);
    nm_status st = nm_generate(&j->ctx, j->world, j->bsp, &first, &w->mesh);
    if (st == NM_OK && o->optimize) {
        st = improve(j, w, p, opt);
        if (st == NM_OK && !o->quick) st = nm_analyze_mesh(&j->ctx, j->world, j->bsp, p, w->mesh);
    }
    if (st == NM_OK && (o->analyze || o->optimize)) st = measure(j, w->mesh, p, &w->after);
    return st;
}

nm_status run_generate(job *j, const options *o, const nm_gen_params *p, const nm_optimize_options *opt)
{
    work w = { 0 };
    nm_status st = load_map(j, o, o->input, &o->game);
    if (st == NM_OK) st = make_mesh(j, o, &w, p, opt);
    if (st == NM_OK) st = save_mesh(j, w.mesh, o->output);
    if (st == NM_OK) {
        const result r = { .file = o->input, .bsp_path = o->input, .output = o->output, .params = p, .mesh = w.mesh,
                           .quality = w.after, .before = w.before, .changes = o->optimize ? &w.changes : NULL,
                           .props_missing = missing_props(j) };
        st = publish(j, o, &r);
    }
    work_free(&w);
    return st;
}

static nm_status load_map_of(job *j, const options *o, const nm_mesh *m, nm_game game)
{
    nm_status st = load_map(j, o, o->bsp, &game);
    if (st == NM_OK && m->bsp_size != j->bsp->file_size)
        nm_log(&j->ctx, NM_WARN, "this NAV was made for another version of the map (%u bytes; the map has %llu)",
               m->bsp_size, (unsigned long long)j->bsp->file_size);
    return st;
}

nm_status run_existing(job *j, const options *o, const nm_optimize_options *opt, bool optimizing)
{
    work w = { 0 };
    nm_gen_params p;
    nm_status st = load_nav(j, o->input, &w.mesh);
    if (st != NM_OK) return st;
    const bool apply = optimizing && !opt->dry_run;
    const nm_game game = game_of_nav(o, w.mesh);
    if (!read_params(o, game, &p)) st = NM_ERR_ARGUMENT;
    if (st == NM_OK && o->bsp) st = load_map_of(j, o, w.mesh, game);
    if (st == NM_OK && optimizing) st = improve(j, &w, &p, opt);
    if (st == NM_OK && (apply || !optimizing)) st = measure(j, w.mesh, &p, &w.after);
    if (st == NM_OK && apply && w.mesh->version != nm_game_format_of(game)->version)
        st = nm_nav_retarget(&j->ctx, w.mesh, game);
    if (st == NM_OK && apply) st = save_mesh(j, w.mesh, o->output);
    if (st == NM_OK) {
        const result r = { .file = o->input, .bsp_path = o->bsp, .output = apply ? o->output : NULL, .params = &p,
                           .mesh = w.mesh, .quality = w.after ? w.after : w.before, .before = w.after ? w.before : NULL,
                           .changes = optimizing ? &w.changes : NULL, .props_missing = missing_props(j) };
        st = publish(j, o, &r);
    }
    work_free(&w);
    return st;
}

/* ---- view, info, games, defaults ---- */

nm_status run_view(job *j, const options *o, float slope_limit)
{
    nm_status st = load_map(j, o, o->input, o->has_game ? &o->game : NULL);
    if (st != NM_OK) return st;
    job_stage(j, "save");
    st = view_write(j, o->navs, o->num_navs, slope_limit, o->output);
    if (st == NM_OK && !j->json) printf("written: %s\n", o->output);
    return st;
}

static void nav_info(jbuf *b, const nm_mesh *m)
{
    uint32_t hiding = 0, encounters = 0;
    double visible = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        hiding += m->areas[i].num_hiding;
        encounters += m->areas[i].num_encounters;
        visible += m->areas[i].num_visible;
    }
    j_num(b, "version", m->version);
    j_num(b, "subversion", m->subversion);
    j_num(b, "bspSize", m->bsp_size);
    j_bool(b, "analyzed", m->analyzed);
    j_num(b, "areas", m->num_areas);
    j_num(b, "connections", nm_mesh_connection_count(m));
    j_num(b, "ladders", m->num_ladders);
    j_num(b, "places", m->num_places);
    j_num(b, "hidingSpots", hiding);
    j_num(b, "encounters", encounters);
    j_num(b, "visiblePairs", visible);
}

static void bsp_info(jbuf *b, const nm_bsp *bsp)
{
    j_num(b, "version", bsp->version);
    j_num(b, "revision", bsp->map_revision);
    j_num(b, "fileSize", (double)bsp->file_size);
    j_num(b, "brushes", bsp->num_brushes);
    j_num(b, "displacements", bsp->num_disps);
    j_num(b, "staticProps", bsp->num_props);
    j_num(b, "entities", bsp->num_entities);
}

nm_status run_info(job *j, const options *o)
{
    const bool nav = ends_with(o->input, ".nav");
    nm_mesh *m = NULL;
    nm_status st = nav ? load_nav(j, o->input, &m) : nm_bsp_load(&j->ctx, o->input, &j->bsp);
    if (st != NM_OK) {
        fail("%s: %s", o->input, nm_status_text(st));
        return st;
    }
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "info");
    j_str(&b, "file", o->input);
    j_str(&b, "type", nav ? "nav" : "bsp");
    if (nav) nav_info(&b, m);
    else bsp_info(&b, j->bsp);
    j_close(&b, '}');
    job_line(&b);                                             /* short enough to read in both modes */
    nm_mesh_free(m);
    return NM_OK;
}

nm_status run_games(job *j)
{
    for (int i = 0; i < NM_NUM_GAMES; i++) {
        char dir[PATH_SIZE];
        const nm_game_format *f = nm_game_format_of((nm_game)i);
        if (!game_find((nm_game)i, dir)) continue;
        if (!j->json) {
            printf("%-6s %-28s %s\n", f->id, f->name, dir);
            continue;
        }
        jbuf b = { 0 };
        j_open(&b, NULL, '{');
        j_str(&b, "t", "game");
        j_str(&b, "id", f->id);
        j_str(&b, "name", f->name);
        j_str(&b, "dir", dir);
        j_close(&b, '}');
        job_line(&b);
    }
    return NM_OK;
}

nm_status run_defaults(job *j, const options *o, const nm_gen_params *p)
{
    if (!j->json) {
        settings_print(p);
        return NM_OK;
    }
    const nm_game_format *f = nm_game_format_of(o->game);
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "defaults");
    j_str(&b, "game", f->id);
    j_num(&b, "version", f->version);
    j_num(&b, "subversion", f->subversion);
    settings_json(&b, p);
    j_close(&b, '}');
    job_line(&b);
    return NM_OK;
}
