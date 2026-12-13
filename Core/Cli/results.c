/* What a run found: the summary line, the readable text and the report file. */
#include "cli.h"

static void quality_fields(jbuf *j, const nm_quality *q)
{
    j_num(j, "areas", q->areas);
    j_num(j, "connections", q->connections);
    j_num(j, "ladders", q->ladders);
    j_num(j, "components", q->components);
    j_num(j, "largestComponent", q->largest_component);
    j_num(j, "walkableArea", q->walkable_area);
    j_num(j, "coveredArea", q->covered_area);
    j_open(j, "issuesByKind", '{');
    for (int i = 0; i < NM_NUM_ISSUE_KINDS; i++) j_num(j, nm_issue_id((nm_issue_kind)i), q->by_kind[i]);
    j_close(j, '}');
    j_open(j, "issuesBySeverity", '{');
    for (int i = 0; i < NM_NUM_SEVERITIES; i++) j_num(j, nm_severity_id((nm_severity)i), q->by_severity[i]);
    j_close(j, '}');
}

void result_summary(const result *r, jbuf *j)
{
    if (r->output) j_str(j, "output", r->output);
    if (r->quality) {
        quality_fields(j, r->quality);
    } else {
        j_num(j, "areas", r->mesh->num_areas);
        j_num(j, "connections", nm_mesh_connection_count(r->mesh));
        j_num(j, "ladders", r->mesh->num_ladders);
    }
    j_num(j, "propsMissing", r->props_missing);
    if (r->changes) {
        j_open(j, "changesByKind", '{');
        for (int i = 0; i < NM_NUM_CHANGE_KINDS; i++) j_num(j, nm_change_id((nm_change_kind)i), r->changes->by_kind[i]);
        j_close(j, '}');
    }
    if (r->before) {
        j_open(j, "before", '{');
        quality_fields(j, r->before);
        j_close(j, '}');
    }
}

static void print_quality(const char *title, const nm_quality *q)
{
    printf("%s: %u areas, %u connections, %u ladders, %u separate parts (largest %u areas)\n", title, q->areas,
           q->connections, q->ladders, q->components, q->largest_component);
    if (q->walkable_area > 0)
        printf("  reachable ground covered: %.2f%%\n", 100.0 * q->covered_area / q->walkable_area);
    for (int s = NM_NUM_SEVERITIES - 1; s >= 0; s--)
        if (q->by_severity[s]) printf("  %-8s %u\n", nm_severity_id((nm_severity)s), q->by_severity[s]);
    for (int k = 0; k < NM_NUM_ISSUE_KINDS; k++)
        if (q->by_kind[k]) printf("    %-20s %u\n", nm_issue_id((nm_issue_kind)k), q->by_kind[k]);
}

void result_print(const result *r)
{
    if (r->before) print_quality("before", r->before);
    if (r->quality) print_quality(r->before ? "after" : "result", r->quality);
    else printf("result: %u areas, %u connections, %u ladders\n", r->mesh->num_areas, nm_mesh_connection_count(r->mesh),
                r->mesh->num_ladders);
    for (int i = 0; r->changes && i < NM_NUM_CHANGE_KINDS; i++)
        if (r->changes->by_kind[i]) printf("  change %-18s %u\n", nm_change_id((nm_change_kind)i), r->changes->by_kind[i]);
    if (r->props_missing) printf("%u solid props had no model files and were left out\n", r->props_missing);
    if (r->output) printf("written: %s\n", r->output);
}

static const char *const LINKS[] = { "ok", "blocked", "too-high", "too-low", "not-adjacent", "too-narrow" };

static bool about_link(nm_issue_kind k)
{
    return k == NM_ISSUE_MISSING_LINK || k == NM_ISSUE_BAD_LINK || k == NM_ISSUE_NARROW || k == NM_ISSUE_STEEP;
}

static void where(jbuf *j, uint32_t area, uint32_t other, int dir, nm_vec3 pos, float value)
{
    j_num(j, "area", area);
    if (other) j_num(j, "other", other);
    if (dir >= 0) j_num(j, "dir", dir);
    j_vec(j, "pos", pos);
    j_num(j, "value", value);
}

static void put_issues(jbuf *j, const nm_quality *q)
{
    j_open(j, "issues", '[');
    for (uint32_t i = 0; q && i < q->num_issues; i++) {
        const nm_issue *s = &q->issues[i];
        j_open(j, NULL, '{');
        j_str(j, "kind", nm_issue_id(s->kind));
        j_str(j, "severity", nm_severity_id(s->severity));
        where(j, s->area, s->other, s->dir, s->pos, s->value);
        if (about_link(s->kind)) j_str(j, "link", LINKS[s->link]);
        j_close(j, '}');
    }
    j_close(j, ']');
}

static void put_changes(jbuf *j, const nm_changes *changes)
{
    j_open(j, "changes", '[');
    for (uint32_t i = 0; changes && i < changes->count; i++) {
        const nm_change *c = &changes->v[i];
        j_open(j, NULL, '{');
        j_str(j, "kind", nm_change_id(c->kind));
        where(j, c->area, c->other, c->dir, c->pos, c->value);
        j_close(j, '}');
    }
    j_close(j, ']');
}

nm_status result_report(const job *job, const result *r, const char *path)
{
    jbuf j = { 0 };
    j_open(&j, NULL, '{');
    j_str(&j, "file", r->file);
    if (r->bsp_path) j_str(&j, "bsp", r->bsp_path);
    j_str(&j, "game", nm_game_format_of(r->params->game)->id);
    j_num(&j, "seconds", nm_now() - job->start);
    j_num(&j, "memory", (double)job_memory());
    result_summary(r, &j);
    settings_json(&j, r->params);
    put_issues(&j, r->quality);
    put_changes(&j, r->changes);
    j_open(&j, "uncovered", '[');
    for (uint32_t i = 0; r->quality && i < r->quality->num_uncovered; i++) j_vec(&j, NULL, r->quality->uncovered[i]);
    j_close(&j, ']');
    j_close(&j, '}');
    nm_status st = j.failed ? NM_ERR_MEMORY : nm_write_file_atomic(path, j.v, j.n);
    j_free(&j);
    return st;
}
