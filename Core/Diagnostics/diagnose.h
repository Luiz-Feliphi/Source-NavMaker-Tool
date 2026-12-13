/* Private to Core/Diagnostics. quality.c runs the detectors; docs/quality-analyzer.md holds rules and severities. */
#ifndef NM_DIAGNOSE_H
#define NM_DIAGNOSE_H
#include "navmaker/nm_quality.h"

#define NONE UINT32_MAX                             /* no area (positions are used here, not IDs) */
#define LADDER (-1)                                 /* dir of a link that goes over a ladder */
#define GROUND_THRU (NM_WALK_THRU_EVERYTHING | NM_WALK_THRU_GROUND_NAMES)
#define MAX_SAMPLES 64                              /* per axis of one area */

typedef struct dlink { uint32_t to; int32_t dir; } dlink;
typedef struct graph { uint32_t *first; dlink *v; } graph;        /* links of area i: v[first[i] .. first[i + 1]) */
typedef struct idpos { uint32_t id, pos; } idpos;
typedef struct issues { nm_issue *v; uint32_t n, cap; } issues;

typedef struct areagrid {
    uint32_t *first, *area;                         /* areas of cell c: area[first[c] .. first[c + 1]) */
    int w, h;
    float x0, y0, cell;
} areagrid;

typedef struct diag {
    nm_ctx *ctx;
    const nm_mesh *m;
    const nm_world *world;
    nm_gen_params p;
    uint8_t *usable;                                /* finite, with a surface */
    double *surface, surface_all;
    double *covered;                                /* surface that lies on ground, by ground.c */
    graph out, in;
    areagrid grid;
    issues *found; int workers;                     /* one list per worker, sorted together at the end */
    atomic_bool failed;                             /* out of memory */
    atomic_uint_fast64_t done; uint64_t total;
    nm_quality *q;
} diag;

void add_issue(diag *d, int worker, nm_issue i);
void quality_tick(diag *d, uint64_t items);
static inline uint32_t id_of(const diag *d, uint32_t pos) { return d->m->areas[pos].id; }
static inline bool is_x(int dir) { return dir == NM_EAST || dir == NM_WEST; }
static inline float dx_of(const nm_area *a) { return a->se.x - a->nw.x; }
static inline float dy_of(const nm_area *a) { return a->se.y - a->nw.y; }

/* graph.c: links, components, dead ends and bottlenecks */
nm_status build_links(diag *d);
nm_status check_graph(diag *d);
bool linked(const diag *d, uint32_t a, uint32_t b, int dir);
/* Links needed to go from a to b without the direct one; limit + 1 when there is no way within `limit`. */
int detour(const diag *d, uint32_t a, uint32_t b, int limit);

/* shape.c: the area grid, and what the areas themselves tell */
nm_status build_grid(diag *d);
int grid_cell(const areagrid *g, float v, bool y);
/* The area at x, y with the height nearest to z, at most `reach` away; `margin` grows the areas sideways. */
uint32_t area_near(const diag *d, float x, float y, float z, float reach, float margin);
/* Shared stretch of the side `dir` of a with b; gap is the distance across it. False when b does not face that side. */
bool facing(const nm_area *a, const nm_area *b, int dir, float *lo, float *hi, float *gap);
/* Middle of that stretch, on the edge of a. */
nm_vec3 side_point(const nm_area *a, int dir, float at);
void check_shapes(void *user, size_t begin, size_t end, int worker);

void check_links(void *user, size_t begin, size_t end, int worker);     /* links.c */
void check_ground(void *user, size_t begin, size_t end, int worker);    /* ground.c; fills covered[] */
nm_status check_coverage(diag *d);                                      /* coverage.c */
#endif
