/* navmaker: command line. Arguments, request checks and the choice of command; commands.c does the work. */
#include "cli.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

char g_error[1024];

bool fail(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vsnprintf(g_error, sizeof g_error, fmt, a);
    va_end(a);
    return false;
}

static const char USAGE[] =
    "navmaker " NM_VERSION " - navigation meshes for Source Engine maps, without running the game\n\n"
    "  navmaker generate <map.bsp> --game <id> -o <out.nav> [--analyze] [--optimize]\n"
    "  navmaker analyze  <map.nav> [--bsp <map.bsp>]\n"
    "  navmaker optimize <map.nav> --bsp <map.bsp> (--dry-run | -o <out.nav>)\n"
    "  navmaker info     <file.bsp | file.nav>\n"
    "  navmaker view     <map.bsp> [--nav <file.nav>]... -o <file.nmview>\n"
    "  navmaker games\n"
    "  navmaker defaults --game <id>\n\n"
    "Games: gmod, tf2, css, hl2mp. Options: --content <dir>, --set name=value, --seed x,y,z, --quick,\n"
    "--skip <change>, --threads N, --report <file.json>, --force, --json. See docs/cli.md.\n";

/* ---- arguments ---- */

static bool push(char **list, uint32_t *count, char *value, const char *name)
{
    if (*count == MAX_LIST) return fail("%s can be given at most %d times", name, MAX_LIST);
    list[(*count)++] = value;
    return true;
}

static bool add_seed(options *o, const char *text)
{
    nm_vec3 v;
    int used = 0;
    if (sscanf(text, "%f,%f,%f%n", &v.x, &v.y, &v.z, &used) != 3 || text[used])
        return fail("--seed needs x,y,z, got \"%s\"", text);
    if (!(nm_dot(v, v) < 1e12f)) return fail("--seed is outside the world: %s", text);
    if (o->num_seeds == MAX_LIST) return fail("--seed can be given at most %d times", MAX_LIST);
    o->seeds[o->num_seeds++] = v;
    return true;
}

static bool read_flag(options *o, const char *a)
{
    if (!strcmp(a, "--json")) o->json = true;
    else if (!strcmp(a, "--force")) o->force = true;
    else if (!strcmp(a, "--quick")) o->quick = true;
    else if (!strcmp(a, "--analyze")) o->analyze = true;
    else if (!strcmp(a, "--optimize")) o->optimize = true;
    else if (!strcmp(a, "--dry-run")) o->dry_run = true;
    else return false;
    return true;
}

static bool set_threads(options *o, const char *v)
{
    char *end;
    long n = strtol(v, &end, 10);
    if (end == v || *end || n < 0 || n > 1024) return fail("--threads needs a number from 0 to 1024");
    o->threads = (int)n;
    return true;
}

static bool read_value(options *o, const char *a, char *v)
{
    if (!strcmp(a, "-o")) return o->output = v, true;
    if (!strcmp(a, "--bsp")) return o->bsp = v, true;
    if (!strcmp(a, "--report")) return o->report = v, true;
    if (!strcmp(a, "--set")) return push(o->sets, &o->num_sets, v, a);
    if (!strcmp(a, "--content")) return push(o->content, &o->num_content, v, a);
    if (!strcmp(a, "--nav")) return push(o->navs, &o->num_navs, v, a);
    if (!strcmp(a, "--skip")) return push(o->skips, &o->num_skips, v, a);
    if (!strcmp(a, "--seed")) return add_seed(o, v);
    if (!strcmp(a, "--threads")) return set_threads(o, v);
    o->has_game = nm_game_from_id(v, &o->game);               /* --game, the last one */
    return o->has_game || fail("unknown game \"%s\"", v);
}

static bool takes_value(const char *a)
{
    static const char *const NAMES[] = { "-o", "--bsp", "--report", "--set", "--content", "--nav", "--skip", "--seed",
                                         "--threads", "--game" };
    for (size_t i = 0; i < sizeof NAMES / sizeof *NAMES; i++)
        if (!strcmp(a, NAMES[i])) return true;
    return false;
}

static bool parse(options *o, int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--json")) o->json = true;       /* known before any error is reported */
    if (argc < 2) return fail("no command");
    o->command = argv[1];
    for (int i = 2; i < argc; i++) {
        char *a = argv[i];
        if (a[0] != '-') {
            if (o->input) return fail("more than one input file: \"%s\"", a);
            o->input = a;
        } else if (takes_value(a)) {
            if (i + 1 == argc) return fail("%s needs a value", a);
            if (!read_value(o, a, argv[++i])) return false;
        } else if (!read_flag(o, a)) {
            return fail("unknown option \"%s\"", a);
        }
    }
    return true;
}

/* ---- checks: everything that can be wrong with the request is found before any work ---- */

bool ends_with(const char *s, const char *end)
{
    size_t n = strlen(s), k = strlen(end);
    return n >= k && strcasecmp(s + n - k, end) == 0;
}

/* The endings keep a mistyped -o or --report from replacing a map. */
static bool check_output(const options *o, const char *ending)
{
    if (!o->output) return fail("%s needs -o <file%s>", o->command, ending);
    if (!ends_with(o->output, ending)) return fail("the output file must end in %s", ending);
    if (!o->force && path_exists(o->output)) return fail("%s exists; use --force to replace it", o->output);
    return true;
}

typedef enum command { GENERATE, ANALYZE, OPTIMIZE, INFO, VIEW, GAMES, DEFAULTS, NUM_COMMANDS } command;
static const char *const COMMANDS[NUM_COMMANDS] = { "generate", "analyze", "optimize", "info", "view", "games", "defaults" };

static bool check(const options *o, command c)
{
    if (c <= VIEW && !o->input) return fail("%s needs an input file", o->command);
    if ((c == GENERATE || c == DEFAULTS) && !o->has_game) return fail("%s needs --game", o->command);
    if (c == OPTIMIZE && !o->bsp) return fail("optimize needs --bsp");
    if (c == OPTIMIZE && o->dry_run && o->output) return fail("--dry-run writes nothing; leave out -o");
    if ((c == GENERATE || (c == OPTIMIZE && !o->dry_run)) && !check_output(o, ".nav")) return false;
    if (c == VIEW && !check_output(o, ".nmview")) return false;
    return !o->report || ends_with(o->report, ".json") || fail("the report file must end in .json");
}

static bool read_skips(const options *o, nm_optimize_options *out)
{
    nm_optimize_defaults(out);
    out->dry_run = o->dry_run;
    bool *const on[NM_NUM_CHANGE_KINDS] = {
        [NM_CHANGE_MERGE] = &out->merge, [NM_CHANGE_REMOVE_DUPLICATE] = &out->remove_duplicates,
        [NM_CHANGE_ADD_LINK] = &out->add_links, [NM_CHANGE_REMOVE_LINK] = &out->remove_links,
        [NM_CHANGE_FIX_HEIGHT] = &out->fix_heights };
    for (uint32_t i = 0; i < o->num_skips; i++) {
        int k = 0;
        while (k < NM_NUM_CHANGE_KINDS && strcmp(nm_change_id((nm_change_kind)k), o->skips[i])) k++;
        if (k == NM_NUM_CHANGE_KINDS) return fail("--skip does not know \"%s\"", o->skips[i]);
        *on[k] = false;
    }
    return true;
}

static int wrong_usage(const options *o)
{
    if (!o->json) {
        fprintf(stderr, "%s\n\n%s", g_error, USAGE);
        return EXIT_USAGE;
    }
    job j;
    job_begin(&j, o->command ? o->command : "", true, 1);
    job_end(&j, NM_ERR_ARGUMENT, g_error);
    return EXIT_USAGE;
}

static int run(int argc, char **argv)
{
    options o = { 0 };
    nm_gen_params p;
    nm_optimize_options opt;
    int c = 0;
    if (!parse(&o, argc, argv)) return wrong_usage(&o);
    while (c < NUM_COMMANDS && strcmp(o.command, COMMANDS[c])) c++;
    if (c == NUM_COMMANDS) fail("unknown command \"%s\"", o.command);
    /* read_params runs here for every command, so that a bad --set is wrong usage. analyze and optimize read it
     * again once the NAV has told its game. */
    if (c == NUM_COMMANDS || !check(&o, (command)c) || !read_skips(&o, &opt) || !read_params(&o, o.game, &p))
        return wrong_usage(&o);
    job j;
    job_begin(&j, o.command, o.json, o.threads);
    nm_status st = NM_OK;
    switch ((command)c) {
    case GENERATE: st = run_generate(&j, &o, &p, &opt); break;
    case ANALYZE: st = run_existing(&j, &o, &opt, false); break;
    case OPTIMIZE: st = run_existing(&j, &o, &opt, true); break;
    case INFO: st = run_info(&j, &o); break;
    case VIEW: st = run_view(&j, &o, p.slope_limit); break;
    case GAMES: st = run_games(&j); break;
    default: st = run_defaults(&j, &o, &p); break;
    }
    return job_end(&j, st, g_error);
}

#ifdef _WIN32
/* The C runtime's argv is in the system code page; map names need UTF-8. */
int main(void)
{
    SetConsoleOutputCP(CP_UTF8);
    int argc = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    char **argv = wide ? calloc((size_t)argc + 1, sizeof *argv) : NULL;
    for (int i = 0; argv && i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        argv[i] = malloc((size_t)n + 1);
        if (!argv[i]) return EXIT_FAILED;
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, argv[i], n, NULL, NULL);
    }
    return argv ? run(argc, argv) : EXIT_FAILED;
}
#else
int main(int argc, char **argv) { return run(argc, argv); }
#endif
