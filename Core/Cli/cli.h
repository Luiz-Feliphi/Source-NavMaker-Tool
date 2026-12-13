/* Private to Core/Cli. The program is the only thing the interface talks to; docs/cli.md is the contract. */
#ifndef NM_CLI_H
#define NM_CLI_H
#include "navmaker/nm_optimize.h"
#include <stdio.h>

#define NM_VERSION "0.1.0"
enum { EXIT_DONE = 0, EXIT_FAILED = 1, EXIT_USAGE = 2, EXIT_CANCELLED = 3 };

/* ---- json.c: text that grows; commas are added where needed ---- */
typedef struct jbuf { char *v; size_t n, cap; bool failed; } jbuf;
void j_raw(jbuf *j, const char *fmt, ...) __attribute__((format(gnu_printf, 2, 3)));
void j_open(jbuf *j, const char *key, char bracket);          /* key may be NULL */
void j_close(jbuf *j, char bracket);
void j_str(jbuf *j, const char *key, const char *value);
void j_num(jbuf *j, const char *key, double value);
void j_bool(jbuf *j, const char *key, bool value);
void j_vec(jbuf *j, const char *key, nm_vec3 v);
void j_free(jbuf *j);

/* ---- job.c: one run: log, progress, cancel, and the loaded map ---- */
typedef struct job {
    nm_ctx ctx;
    bool json;
    double start, stage_start, last_line;
    char stage[24];
    nm_bsp *bsp;
    nm_content *content;
    nm_world *world;
} job;
void job_begin(job *j, const char *command, bool json, int threads);
void job_stage(job *j, const char *stage);                    /* for the steps the modules do not report */
void job_line(jbuf *line);                                    /* prints one JSON line and frees it */
int  job_end(job *j, nm_status st, const char *error);        /* frees the map; returns the exit code */
size_t job_memory(void);

/* ---- settings.c: nm_gen_params by name ---- */
void settings_json(jbuf *j, const nm_gen_params *p);
bool settings_apply(nm_gen_params *p, const char *assignment, char *error, size_t size);      /* "name=value" */
void settings_print(const nm_gen_params *p);

/* ---- games.c ---- */
#define PATH_SIZE 1024
bool game_find(nm_game g, char dir[PATH_SIZE]);               /* installed through Steam */
bool game_dir_above(const char *file, char dir[PATH_SIZE]);   /* nearest parent folder with a gameinfo.txt */
bool game_guess(const char *dir, nm_game *g);                 /* from the folder name */
bool path_exists(const char *path);

/* ---- results.c ---- */
typedef struct result {
    const char *file, *bsp_path, *output;
    const nm_gen_params *params;
    const nm_mesh *mesh;
    const nm_quality *quality, *before;                       /* each may be NULL; before: ahead of the optimizer */
    const nm_changes *changes;                                /* may be NULL */
    uint32_t props_missing;
} result;
void result_summary(const result *r, jbuf *out);              /* fields only, inside an open object */
void result_print(const result *r);
nm_status result_report(const job *j, const result *r, const char *path);

/* ---- view.c ---- */
nm_status view_write(job *j, char *const *navs, uint32_t num_navs, float slope_limit, const char *path);

/* ---- main.c: the request ---- */
#define MAX_LIST 64
typedef struct options {
    const char *command, *input, *bsp, *output, *report;
    bool json, force, quick, analyze, optimize, dry_run, has_game;
    nm_game game;
    int threads;
    char *sets[MAX_LIST], *content[MAX_LIST], *navs[MAX_LIST], *skips[MAX_LIST];
    uint32_t num_sets, num_content, num_navs, num_skips;
    nm_vec3 seeds[MAX_LIST];
    uint32_t num_seeds;
} options;

extern char g_error[1024];                                    /* the text for the user when something fails */
bool fail(const char *fmt, ...) __attribute__((format(gnu_printf, 1, 2)));      /* sets it; always false */
bool ends_with(const char *s, const char *end);

/* ---- commands.c ---- */
bool read_params(const options *o, nm_game game, nm_gen_params *p);
nm_status run_generate(job *j, const options *o, const nm_gen_params *p, const nm_optimize_options *opt);
nm_status run_existing(job *j, const options *o, const nm_optimize_options *opt, bool optimizing);
nm_status run_view(job *j, const options *o, float slope_limit);
nm_status run_info(job *j, const options *o);
nm_status run_games(job *j);
nm_status run_defaults(job *j, const options *o, const nm_gen_params *p);
#endif
