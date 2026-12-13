/* Checks that need no geometry: links, groups cut off from the rest, dead ends and bottlenecks. Nothing here
 * recurses, and everything but the width of a bottleneck is linear in areas plus links. */
#include "diagnose.h"
#include <math.h>
#include <stdlib.h>

#define LARGE_SHARE 0.10                            /* of the mesh surface: a large part of the map */
#define SMALL_SHARE 0.01

/* ---- links ---- */

static int by_id(const void *pa, const void *pb)
{
    const idpos *a = pa, *b = pb;
    if (a->id != b->id) return a->id < b->id ? -1 : 1;
    return a->pos < b->pos ? -1 : a->pos > b->pos;
}

static uint32_t find_id(const idpos *v, uint32_t n, uint32_t id)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (v[mid].id < id) lo = mid + 1;
        else hi = mid;
    }
    return lo < n && v[lo].id == id ? v[lo].pos : NONE;
}

typedef struct linker { diag *d; idpos *areas, *ladders; uint32_t n; bool fill; } linker;

/* The engine follows a missing area ID while loading and crashes (CNavArea::PostLoad). */
static void dangling(const linker *l, uint32_t area, uint32_t other, int dir, nm_vec3 pos)
{
    if (l->fill) return;
    add_issue(l->d, 0, (nm_issue){ .kind = NM_ISSUE_BAD_LINK, .severity = NM_SEV_CRITICAL, .area = area, .other = other,
                                   .dir = (int8_t)dir, .pos = pos, .link = NM_LINK_NOT_ADJACENT });
}

static void link_to(linker *l, uint32_t from, uint32_t id, int dir)
{
    const nm_area *a = &l->d->m->areas[from];
    const uint32_t to = find_id(l->areas, l->d->m->num_areas, id);
    if (to == NONE) {
        if (dir != LADDER)                          /* build_links reports those once per ladder */
            dangling(l, a->id, id, dir, nm_scale(nm_add(nm_area_corner(a, dir), nm_area_corner(a, (dir + 1) & 3)), 0.5f));
        return;
    }
    if (to == from) return;
    if (l->fill) l->d->out.v[l->n] = (dlink){ to, dir };
    l->n++;
}

/* As the engine's path search: up to the three areas ahead and beside the top, down to the bottom area. */
static void link_ladders(linker *l, uint32_t from, const nm_ids *list, bool up)
{
    const nm_mesh *m = l->d->m;
    for (uint32_t i = 0; i < list->count; i++) {
        const uint32_t pos = find_id(l->ladders, m->num_ladders, list->v[i]);
        if (pos == NONE) {
            if (list->v[i]) dangling(l, m->areas[from].id, 0, LADDER, nm_area_center(&m->areas[from]));
            continue;
        }
        const nm_ladder *r = &m->ladders[pos];
        const uint32_t ends[3] = { up ? r->top_forward : r->bottom_area, up ? r->top_left : 0, up ? r->top_right : 0 };
        for (int k = 0; k < 3; k++)
            if (ends[k]) link_to(l, from, ends[k], LADDER);
    }
}

static void walk_links(linker *l)
{
    const nm_mesh *m = l->d->m;
    l->n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        l->d->out.first[i] = l->n;
        for (int dir = 0; dir < NM_NUM_DIRS; dir++)
            for (uint32_t k = 0; k < m->areas[i].connect[dir].count; k++) link_to(l, i, m->areas[i].connect[dir].v[k], dir);
        link_ladders(l, i, &m->areas[i].ladders_up, true);
        link_ladders(l, i, &m->areas[i].ladders_down, false);
    }
    l->d->out.first[m->num_areas] = l->n;
}

static void reverse_links(const graph *g, uint32_t n, graph *r)
{
    for (uint32_t k = 0; k < g->first[n]; k++) r->first[g->v[k].to + 1]++;
    for (uint32_t i = 0; i < n; i++) r->first[i + 1] += r->first[i];
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = g->first[i]; k < g->first[i + 1]; k++)
            r->v[r->first[g->v[k].to]++] = (dlink){ i, g->v[k].dir };
    for (uint32_t i = n; i > 0; i--) r->first[i] = r->first[i - 1];       /* filling moved every start one on */
    r->first[0] = 0;
}

nm_status build_links(diag *d)
{
    const nm_mesh *m = d->m;
    const uint32_t n = m->num_areas;
    linker l = { .d = d, .areas = malloc(((size_t)n + 1) * sizeof(idpos)),
                 .ladders = malloc(((size_t)m->num_ladders + 1) * sizeof(idpos)) };
    d->out.first = calloc((size_t)n + 2, sizeof(uint32_t));
    d->in.first = calloc((size_t)n + 2, sizeof(uint32_t));
    bool ok = l.areas && l.ladders && d->out.first && d->in.first;
    if (ok) {
        for (uint32_t i = 0; i < n; i++) l.areas[i] = (idpos){ m->areas[i].id, i };
        for (uint32_t i = 0; i < m->num_ladders; i++) l.ladders[i] = (idpos){ m->ladders[i].id, i };
        qsort(l.areas, n, sizeof *l.areas, by_id);
        qsort(l.ladders, m->num_ladders, sizeof *l.ladders, by_id);
        walk_links(&l);
        d->out.v = malloc(((size_t)l.n + 1) * sizeof(dlink));
        d->in.v = malloc(((size_t)l.n + 1) * sizeof(dlink));
        ok = d->out.v && d->in.v;
    }
    if (ok) {
        l.fill = true;
        walk_links(&l);
        reverse_links(&d->out, n, &d->in);
        for (uint32_t i = 0; i < m->num_ladders; i++) {
            const nm_ladder *r = &m->ladders[i];
            const uint32_t ends[5] = { r->top_forward, r->top_left, r->top_right, r->top_behind, r->bottom_area };
            l.fill = false;
            for (int k = 0; k < 5; k++)
                if (ends[k] && find_id(l.areas, n, ends[k]) == NONE) dangling(&l, 0, ends[k], LADDER, r->bottom);
        }
    }
    free(l.areas);
    free(l.ladders);
    return ok ? NM_OK : NM_ERR_MEMORY;
}

bool linked(const diag *d, uint32_t a, uint32_t b, int dir)
{
    for (uint32_t k = d->out.first[a]; k < d->out.first[a + 1]; k++)
        if (d->out.v[k].to == b && d->out.v[k].dir == dir) return true;
    return false;
}

int detour(const diag *d, uint32_t a, uint32_t b, int limit)
{
    enum { CAP = 400 };                             /* enough for 6 links around one spot */
    uint32_t seen[CAP], n = 1;
    int depth[CAP];
    seen[0] = a;
    depth[0] = 0;
    for (uint32_t i = 0; i < n && depth[i] < limit; i++)
        for (uint32_t k = d->out.first[seen[i]]; k < d->out.first[seen[i] + 1]; k++) {
            const uint32_t to = d->out.v[k].to;
            uint32_t s = 0;
            if (to == b && i == 0) continue;
            if (to == b) return depth[i] + 1;
            while (s < n && seen[s] != to) s++;
            if (s < n || n == CAP) continue;
            seen[n] = to;
            depth[n++] = depth[i] + 1;
        }
    return limit + 1;
}

/* ---- groups ---- */

typedef struct group { uint32_t areas, biggest, label; bool in, out; double surface; } group;

static void group_add(const diag *d, group *g, uint32_t area)
{
    if (!g->areas || d->surface[area] > d->surface[g->biggest]) g->biggest = area;
    g->areas++;
    g->surface += d->surface[area];
}

static int larger_group(const void *pa, const void *pb)
{
    const group *a = pa, *b = pb;
    if (a->areas != b->areas) return a->areas > b->areas ? -1 : 1;
    return a->label < b->label ? -1 : a->label > b->label;
}

static void report_group(diag *d, const group *g, nm_issue_kind kind, nm_severity sev)
{
    add_issue(d, 0, (nm_issue){ .kind = kind, .severity = sev, .area = id_of(d, g->biggest), .dir = -1,
                                .pos = nm_area_center(&d->m->areas[g->biggest]), .value = (float)g->areas });
}

/* Weakly connected parts. A one-way drop still belongs to the place it drops from, and jumping down is normal in
 * this format; who cannot come back is found by the dead-end check. */
static uint32_t label_components(const diag *d, group *groups, uint32_t *queue)
{
    const uint32_t n = d->m->num_areas;
    uint32_t count = 0, *label = d->q->component_of;
    for (uint32_t i = 0; i < n; i++) label[i] = NONE;
    for (uint32_t s = 0; s < n; s++) {
        if (label[s] != NONE) continue;
        uint32_t head = 0, tail = 0;
        groups[count] = (group){ .label = count };
        label[s] = count;
        queue[tail++] = s;
        while (head < tail) {
            const uint32_t a = queue[head++];
            group_add(d, &groups[count], a);
            for (int side = 0; side < 2; side++) {
                const graph *g = side ? &d->in : &d->out;
                for (uint32_t k = g->first[a]; k < g->first[a + 1]; k++)
                    if (label[g->v[k].to] == NONE) {
                        label[g->v[k].to] = count;
                        queue[tail++] = g->v[k].to;
                    }
            }
        }
        count++;
    }
    return count;
}

static nm_severity cut_off_severity(double share)
{
    return share >= LARGE_SHARE ? NM_SEV_HIGH : share >= SMALL_SHARE ? NM_SEV_MEDIUM : NM_SEV_LOW;
}

static double share_of(const diag *d, double surface) { return d->surface_all > 0 ? surface / d->surface_all : 0; }

static void check_components(diag *d, group *groups, uint32_t *rank)
{
    const uint32_t n = label_components(d, groups, rank);
    qsort(groups, n, sizeof *groups, larger_group);
    for (uint32_t i = 0; i < n; i++) rank[groups[i].label] = i;
    for (uint32_t i = 0; i < d->m->num_areas; i++) d->q->component_of[i] = rank[d->q->component_of[i]];
    d->q->components = n;
    d->q->largest_component = n ? groups[0].areas : 0;
    for (uint32_t i = 1; i < n; i++)
        report_group(d, &groups[i], groups[i].areas == 1 ? NM_ISSUE_ISOLATED : NM_ISSUE_COMPONENT,
                     cut_off_severity(share_of(d, groups[i].surface)));
}

/* ---- dead ends ---- */

/* Tarjan's strongly connected groups. Fills label[]; returns the number of groups. */
static uint32_t label_loops(const diag *d, uint32_t *label, uint32_t *mem)
{
    const uint32_t n = d->m->num_areas;
    uint32_t *order = mem, *low = mem + n, *stack = mem + 2 * (size_t)n, *path = mem + 3 * (size_t)n,
             *next = mem + 4 * (size_t)n;
    uint32_t count = 0, time = 0, on_stack = 0;
    for (uint32_t i = 0; i < n; i++) label[i] = order[i] = NONE;
    for (uint32_t s = 0; s < n; s++) {
        uint32_t depth = 0;
        if (order[s] != NONE) continue;
        path[depth++] = s;
        order[s] = low[s] = time++;
        next[s] = d->out.first[s];
        stack[on_stack++] = s;
        while (depth) {
            const uint32_t a = path[depth - 1];
            if (next[a] < d->out.first[a + 1]) {
                const uint32_t b = d->out.v[next[a]++].to;
                if (order[b] == NONE) {
                    path[depth++] = b;
                    order[b] = low[b] = time++;
                    next[b] = d->out.first[b];
                    stack[on_stack++] = b;
                } else if (label[b] == NONE && order[b] < low[a]) low[a] = order[b];
                continue;
            }
            depth--;
            if (depth && low[a] < low[path[depth - 1]]) low[path[depth - 1]] = low[a];
            if (low[a] != order[a]) continue;
            uint32_t b;
            do {
                b = stack[--on_stack];
                label[b] = count;
            } while (b != a);
            count++;
        }
    }
    return count;
}

/* Groups whose members reach each other but that only let movers in, or only out. The largest one of each component
 * is the place itself, so it is not a dead end. */
static void check_dead_ends(diag *d, group *groups, uint32_t *label, uint32_t *mem)
{
    const uint32_t n = d->m->num_areas, count = label_loops(d, label, mem);
    uint32_t *home = mem;                           /* component -> its largest group */
    for (uint32_t i = 0; i < count; i++) groups[i] = (group){ 0 };
    for (uint32_t i = 0; i < n; i++) {
        group_add(d, &groups[label[i]], i);
        for (uint32_t k = d->out.first[i]; k < d->out.first[i + 1]; k++)
            if (label[d->out.v[k].to] != label[i]) groups[label[i]].out = groups[label[d->out.v[k].to]].in = true;
    }
    for (uint32_t i = 0; i < d->q->components; i++) home[i] = NONE;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t *h = &home[d->q->component_of[i]];
        if (*h == NONE || groups[label[i]].surface > groups[*h].surface) *h = label[i];
    }
    for (uint32_t i = 0; i < count; i++) {
        const group *g = &groups[i];
        if (g->in == g->out || home[d->q->component_of[g->biggest]] == i) continue;
        const bool sizeable = share_of(d, g->surface) >= SMALL_SHARE;
        if (g->in) report_group(d, g, NM_ISSUE_NO_EXIT, sizeable ? NM_SEV_HIGH : NM_SEV_MEDIUM);
        else report_group(d, g, NM_ISSUE_NO_ENTRY, sizeable ? NM_SEV_MEDIUM : NM_SEV_LOW);
    }
}

/* ---- bottlenecks ---- */

/* Depth-first numbering of the graph without directions. The areas below v are order[at[v] .. end[v]). */
typedef struct tree { uint32_t *at, *end, *low, *parent, *order, *next; double *sum; } tree;

/* k-th neighbour, links out first. */
static uint32_t neighbour(const diag *d, uint32_t a, uint32_t k, int *dir)
{
    const uint32_t outs = d->out.first[a + 1] - d->out.first[a];
    const dlink *l = k < outs ? &d->out.v[d->out.first[a] + k] : &d->in.v[d->in.first[a] + k - outs];
    *dir = l->dir == LADDER || k < outs ? l->dir : (l->dir + 2) & 3;
    return l->to;
}

static uint32_t degree(const diag *d, uint32_t a)
{
    return d->out.first[a + 1] - d->out.first[a] + d->in.first[a + 1] - d->in.first[a];
}

static void number_areas(const diag *d, tree *t)
{
    const uint32_t n = d->m->num_areas;
    uint32_t time = 0;
    for (uint32_t i = 0; i < n; i++) t->at[i] = NONE;
    for (uint32_t s = 0; s < n; s++) {
        if (t->at[s] != NONE) continue;
        t->parent[s] = NONE;
        for (uint32_t a = s; a != NONE;) {
            int dir;
            if (t->at[a] == NONE) {
                t->at[a] = t->low[a] = time;
                t->order[time++] = a;
                t->next[a] = 0;
            }
            if (t->next[a] < degree(d, a)) {
                const uint32_t b = neighbour(d, a, t->next[a]++, &dir);
                if (t->at[b] == NONE) {
                    t->parent[b] = a;
                    a = b;
                } else if (t->at[b] < t->low[a]) t->low[a] = t->at[b];
                continue;
            }
            t->end[a] = time;
            const uint32_t up = t->parent[a];
            if (up != NONE && t->low[a] < t->low[up]) t->low[up] = t->low[a];
            a = up;
        }
    }
    t->sum[0] = 0;
    for (uint32_t i = 0; i < n; i++) t->sum[i + 1] = t->sum[i] + d->surface[t->order[i]];
}

static double below(const tree *t, uint32_t a) { return t->sum[t->end[a]] - t->sum[t->at[a]]; }

/* The two largest parts that remain when the area is taken away: the subtrees that hang on it alone, and the rest. */
typedef struct cut { uint32_t child[2]; double size[2], rest; } cut;

static void cut_add(cut *c, uint32_t child, double size)
{
    if (size > c->size[0]) {
        c->size[1] = c->size[0];
        c->child[1] = c->child[0];
        c->size[0] = size;
        c->child[0] = child;
    } else if (size > c->size[1]) {
        c->size[1] = size;
        c->child[1] = child;
    }
}

/* The child of a whose subtree holds its neighbour b, NONE when b is not below a. */
static uint32_t branch_of(const diag *d, const tree *t, uint32_t a, uint32_t b)
{
    uint32_t best = NONE;
    int dir;
    if (t->at[b] <= t->at[a] || t->at[b] >= t->end[a]) return NONE;
    for (uint32_t k = 0; k < degree(d, a); k++) {
        const uint32_t c = neighbour(d, a, k, &dir);
        if (t->parent[c] == a && t->at[c] <= t->at[b] && (best == NONE || t->at[c] > t->at[best])) best = c;
    }
    return best;
}

/* How wide the area opens towards each of the two parts; the smaller of both counts. */
static float passage_width(const diag *d, const tree *t, uint32_t a, const cut *c, nm_vec3 *pos)
{
    float width[2] = { 0, 0 };
    nm_vec3 at[2] = { nm_area_center(&d->m->areas[a]), at[0] };
    const uint32_t outs = d->out.first[a + 1] - d->out.first[a];
    for (uint32_t k = 0; k < degree(d, a); k++) {
        int dir;
        float lo, hi, gap, w = d->p.human_width;                       /* a ladder takes one mover */
        const uint32_t b = neighbour(d, a, k, &dir);
        if (k >= outs && linked(d, a, b, dir)) continue;           /* both ways: counted already */
        uint32_t part = branch_of(d, t, a, b);
        if (part != NONE && t->low[part] < t->at[a]) part = NONE;      /* that branch has another way round */
        const int i = part == c->child[0] ? 0 : part == c->child[1] ? 1 : -1;
        if (i < 0 || !d->usable[a] || !d->usable[b]) continue;
        if (dir != LADDER) {
            if (!facing(&d->m->areas[a], &d->m->areas[b], dir, &lo, &hi, &gap)) continue;
            w = hi - lo;
            at[i] = side_point(&d->m->areas[a], dir, (lo + hi) / 2);
        }
        width[i] += w;
    }
    *pos = width[0] <= width[1] ? at[0] : at[1];
    return fminf(width[0], width[1]);
}

/* One issue per corridor: cut areas in a row separate the same two parts. The narrowest one is reported. */
static void report_corridor(diag *d, uint32_t start, float *width, const nm_vec3 *pos, uint32_t *todo)
{
    uint32_t n = 0, best = start;
    float best_width = width[start];
    todo[n++] = start;
    width[start] = -1;
    while (n) {
        const uint32_t a = todo[--n];
        for (uint32_t k = 0; k < degree(d, a); k++) {
            int dir;
            const uint32_t b = neighbour(d, a, k, &dir);
            if (width[b] < 0) continue;
            if (width[b] < best_width || (width[b] == best_width && b < best)) {
                best = b;
                best_width = width[b];
            }
            width[b] = -1;
            todo[n++] = b;
        }
    }
    add_issue(d, 0, (nm_issue){ .kind = NM_ISSUE_BOTTLENECK, .area = id_of(d, best), .dir = -1, .pos = pos[best],
                                .severity = best_width < 2 * d->p.human_width ? NM_SEV_LOW : NM_SEV_INFO,
                                .value = best_width });
}

static void find_cuts(const diag *d, const tree *t, cut *cuts, double *part)
{
    const uint32_t n = d->m->num_areas;
    for (uint32_t i = 0; i < n; i++) cuts[i] = (cut){ { NONE, NONE }, { 0, 0 }, 0 };
    uint32_t root = NONE;
    for (uint32_t i = 0; i < n; i++) {                                 /* in tree order: parents first */
        const uint32_t a = t->order[i], up = t->parent[a];
        if (up == NONE) root = a;
        cuts[a].rest += below(t, root) - d->surface[a];
        if (up == NONE || t->low[a] < t->at[up]) continue;
        cut_add(&cuts[up], a, below(t, a));
        cuts[up].rest -= below(t, a);
    }
    for (uint32_t a = 0; a < n; a++) {
        if (t->parent[a] != NONE) cut_add(&cuts[a], NONE, cuts[a].rest);
        part[a] = cuts[a].size[1];
    }
}

static nm_status check_bottlenecks(diag *d)
{
    const size_t n = d->m->num_areas;
    uint32_t *mem = malloc((6 * n + 1) * sizeof *mem);
    tree t = { mem, mem + n, mem + 2 * n, mem + 3 * n, mem + 4 * n, mem + 5 * n, malloc((n + 1) * sizeof(double)) };
    cut *cuts = malloc((n + 1) * sizeof *cuts);
    double *part = malloc((n + 1) * sizeof *part);
    float *width = malloc((n + 1) * sizeof *width);
    nm_vec3 *pos = malloc((n + 1) * sizeof *pos);
    const bool ok = mem && t.sum && cuts && part && width && pos;
    if (ok) {
        number_areas(d, &t);
        find_cuts(d, &t, cuts, part);
        for (uint32_t i = 0; i < n; i++) {
            width[i] = -1;
            if (part[i] < LARGE_SHARE * d->surface_all || part[i] <= 0) continue;
            width[i] = passage_width(d, &t, i, &cuts[i], &pos[i]);
        }
        for (uint32_t i = 0; i < n; i++)
            if (width[i] >= 0) report_corridor(d, i, width, pos, t.next);
    }
    free(mem);
    free(t.sum);
    free(cuts);
    free(part);
    free(width);
    free(pos);
    return ok ? NM_OK : NM_ERR_MEMORY;
}

nm_status check_graph(diag *d)
{
    const size_t n = d->m->num_areas;
    group *groups = malloc((n + 1) * sizeof *groups);
    uint32_t *label = malloc((n + 1) * sizeof *label), *mem = malloc((5 * n + 1) * sizeof *mem);
    nm_status st = groups && label && mem ? NM_OK : NM_ERR_MEMORY;
    if (st == NM_OK) {
        check_components(d, groups, label);
        check_dead_ends(d, groups, label, mem);
        st = check_bottlenecks(d);
        quality_tick(d, n);
    }
    free(groups);
    free(label);
    free(mem);
    return st;
}
