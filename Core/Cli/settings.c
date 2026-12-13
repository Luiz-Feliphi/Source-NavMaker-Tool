/* The fields of nm_gen_params by name, for --set, `defaults` and the report. */
#include "cli.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum kind { FLOAT, INT, MASK, BOOL, TEXT } kind;
typedef struct setting { const char *name; kind kind; size_t at; double lo, hi; } setting;
#define F(n, lo, hi) { #n, FLOAT, offsetof(nm_gen_params, n), lo, hi }
#define B(n) { #n, BOOL, offsetof(nm_gen_params, n), 0, 1 }

static const setting SETTINGS[] = {
    F(step_size, 5, 200), F(slope_limit, 0, 1), F(slope_tolerance, 0, 1), F(step_height, 1, 200),
    F(jump_height, 1, 1000), F(climb_height, 0, 10000), F(death_drop, 1, 10000), F(human_width, 1, 1000),
    F(human_height, 1, 1000), F(crouch_height, 1, 1000), F(duck_height, 0, 1000),
    { "trace_mask", MASK, offsetof(nm_gen_params, trace_mask), 0, 4294967295.0 },
    { "spawn_class", TEXT, offsetof(nm_gen_params, spawn_class), 0, 0 },
    F(displacement_test, 0, 100000), F(view_distance, 0, 100000),
    { "area_max_size", INT, offsetof(nm_gen_params, area_max_size), 1, 255 },
    B(obstacle_tops), B(jump_connections), B(fixup_jump_areas), B(extra_seeds), B(hiding_spots), B(encounter_spots),
    B(sniper_spots), B(visibility), B(occupy_times),
};
#define COUNT (sizeof SETTINGS / sizeof *SETTINGS)

static double number_of(const nm_gen_params *p, const setting *s)
{
    const char *at = (const char *)p + s->at;
    switch (s->kind) {
    case FLOAT: return *(const float *)at;
    case INT: return *(const int *)at;
    case MASK: return *(const uint32_t *)at;
    case BOOL: return *(const bool *)at;
    default: return 0;
    }
}

static const char *text_of(const nm_gen_params *p, const setting *s)
{
    return *(const char *const *)((const char *)p + s->at);
}

void settings_json(jbuf *j, const nm_gen_params *p)
{
    j_open(j, "settings", '{');
    for (size_t i = 0; i < COUNT; i++) {
        const setting *s = &SETTINGS[i];
        if (s->kind == TEXT) j_str(j, s->name, text_of(p, s));
        else if (s->kind == BOOL) j_bool(j, s->name, number_of(p, s) != 0);
        else j_num(j, s->name, number_of(p, s));
    }
    j_close(j, '}');
}

void settings_print(const nm_gen_params *p)
{
    for (size_t i = 0; i < COUNT; i++) {
        const setting *s = &SETTINGS[i];
        if (s->kind == TEXT) printf("%-20s %s\n", s->name, text_of(p, s));
        else printf("%-20s %.10g\n", s->name, number_of(p, s));
    }
}

static bool read_number(const setting *s, const char *text, double *v)
{
    if (s->kind == BOOL && strcmp(text, "true") == 0) return *v = 1, true;
    if (s->kind == BOOL && strcmp(text, "false") == 0) return *v = 0, true;
    char *end;
    *v = strtod(text, &end);
    if (end == text || *end || !isfinite(*v) || *v < s->lo || *v > s->hi) return false;
    return s->kind == FLOAT || *v == floor(*v);
}

bool settings_apply(nm_gen_params *p, const char *assignment, char *error, size_t size)
{
    const char *value = strchr(assignment, '=');
    if (!value) return snprintf(error, size, "--set needs name=value, got \"%s\"", assignment), false;
    const size_t length = (size_t)(value++ - assignment);
    const setting *s = NULL;
    for (size_t i = 0; i < COUNT; i++)
        if (strlen(SETTINGS[i].name) == length && !memcmp(SETTINGS[i].name, assignment, length)) s = &SETTINGS[i];
    if (!s) return snprintf(error, size, "unknown setting \"%.*s\"", (int)length, assignment), false;
    char *at = (char *)p + s->at;
    if (s->kind == TEXT) {
        *(const char **)at = value;
        return true;
    }
    double v;
    if (!read_number(s, value, &v))
        return snprintf(error, size, "%s must be %s from %g to %g, got \"%s\"", s->name,
                        s->kind == FLOAT ? "a number" : "a whole number", s->lo, s->hi, value), false;
    switch (s->kind) {
    case FLOAT: *(float *)at = (float)v; break;
    case INT: *(int *)at = (int)v; break;
    case MASK: *(uint32_t *)at = (uint32_t)v; break;
    default: *(bool *)at = v != 0; break;
    }
    return true;
}
