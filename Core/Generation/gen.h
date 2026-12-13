/* Private to Core/Generation. The stages work on pointers and nodes; generate.c turns the result into an nm_mesh.
 * Section numbers in the .c files refer to EngineResearch/Documentation/generation-algorithm.md. */
#ifndef NM_GEN_H
#define NM_GEN_H
#include "navmaker/nm_generate.h"

#define MAX_TRAVERSABLE 18.0f                       /* MaxTraversableHeight */
#define HULL_HALF 0.45f                             /* NavTraceMins and NavTraceMaxs */

static inline int opposite(int d) { return (d + 2) & 3; }
static inline int right_of(int d) { return (d + 1) & 3; }
static inline int left_of(int d) { return (d + 3) & 3; }
static inline nm_vec3 moved(nm_vec3 p, int d, float by)
{
    switch (d) {
    case NM_NORTH: p.y -= by; break;
    case NM_SOUTH: p.y += by; break;
    case NM_EAST: p.x += by; break;
    default: p.x -= by; break;
    }
    return p;
}
static inline bool is_horizontal(int d) { return d == NM_EAST || d == NM_WEST; }

typedef struct obstacle { float height, start, end; } obstacle;

typedef struct headroom {                           /* CheckCrouch, one entry or bit per quadrant */
    float ground[4];
    uint8_t crouch, blocked;
} headroom;

typedef struct gnode {
    nm_vec3 pos, normal;
    int32_t link[4], parent, next_at_xy;
    obstacle obs[4];
    headroom room;
    struct garea *area;
    uint8_t visited, crouch_cell;                   /* crouch_cell: cached TestForValidCrouchArea, 0 unknown */
    bool on_disp;
} gnode;

typedef struct glinks { struct garea **v; uint32_t n, cap; } glinks;

typedef struct garea {
    uint32_t id, attr, pos;                         /* pos: index in the list, valid only while merging */
    nm_vec3 nw, se, center;                         /* center is stored, as the engine does: it can lag behind */
    float ne_z, sw_z, inv_dx, inv_dy;
    int32_t node[4];                                /* -1 none */
    glinks out[4], in[4];                           /* in: areas linking to us that we do not link back to */
} garea;

/* Grid position -> newest node there. Nodes are chained through an index array owned by the user. */
typedef struct xymap { struct xyslot { float x, y; int32_t head; } *slot; uint32_t size, used; } xymap;
int32_t xymap_get(const xymap *m, float x, float y);          /* -1 none */
bool xymap_put(xymap *m, float x, float y, int32_t head);
void xymap_free(xymap *m);

typedef struct gen {
    nm_ctx *ctx;
    const nm_world *world;
    const nm_bsp *bsp;
    nm_gen_params p;
    nm_vec3 hull_lo, hull_hi;
    float half_height;
    bool failed;                                    /* out of memory; every stage ends early */

    gnode *nodes; int32_t num_nodes, cap_nodes;     /* creation order; the engine's list is the reverse */
    xymap node_at;

    garea **list; uint32_t num_list, cap_list;      /* TheNavAreas; NULL entries only while merging */
    garea **all; uint32_t num_all, cap_all;         /* every area ever made, for the final free */
    uint32_t next_id;
    glinks *grid; int32_t grid_w, grid_h;
    float grid_x, grid_y;
} gen;

nm_status gen_stop(gen *g);                         /* NM_OK, NM_ERR_MEMORY or NM_ERR_CANCELLED */
bool gen_grow(gen *g, void **v, uint32_t *cap, uint32_t need, size_t elem);
void gen_progress(gen *g, const char *stage, uint64_t done, uint64_t total);

/* trace.c: the sampler's traces (3.4) and walking rules (4.4) */
float snap_to(float v, float unit);
bool is_clear(const nm_trace *t);                   /* fraction 1 and not startsolid */
void hull(const gen *g, nm_vec3 a, nm_vec3 b, nm_trace *t);          /* generation mask, walks through doors */
void hull_plain(const gen *g, nm_vec3 a, nm_vec3 b, nm_trace *t);    /* doors and breakables block */
bool trace_adjacent(const gen *g, nm_vec3 start, nm_vec3 end, float limit, nm_trace *t);
bool simple_ground(const nm_world *w, nm_vec3 p, float *z, nm_vec3 *normal);

nm_status sample_world(gen *g);                     /* sample.c: sections 4 and 5 */
nm_status build_rectangles(gen *g);                 /* rectangles.c: section 6, and the grid */
nm_status connect_areas(gen *g);                    /* connect.c: 7.1 */
void fix_corners(gen *g);                           /* 7.9 */
void fix_connections(gen *g);                       /* 7.10 */
void drop_impossible_jumps(gen *g);                 /* not in the engine */
void mark_jump_areas(gen *g);                       /* merge.c: 7.2 */
nm_status merge_areas(gen *g);                      /* 7.3 */
void split_under_overhangs(gen *g);                 /* 7.4 */
void square_up(gen *g);                             /* 7.5 */
void remove_jump_areas(gen *g);                     /* 7.7 */
nm_status mark_stairs(gen *g);                      /* stairs.c: 7.6 */
void obstacle_tops(gen *g);                         /* obstacle_tops.c: 7.8 */

/* area.c: sections 10.1 to 10.5 */
garea *area_create(gen *g);                         /* not in the list yet; NULL when out of memory */
void area_build(garea *a, nm_vec3 nw, float ne_z, nm_vec3 se, float sw_z);
void area_build_from_nodes(const gen *g, garea *a);
void area_append(gen *g, garea *a);                 /* list and grid */
void area_destroy(gen *g, garea *a);                /* list, grid and every link */
void area_unlist(gen *g, garea *a);
float area_z(const garea *a, float x, float y);
nm_vec3 area_corner(const garea *a, int corner);
nm_vec3 area_closest(const garea *a, nm_vec3 p);
void area_normals(const garea *a, nm_vec3 *first, nm_vec3 *second);
static inline float area_dx(const garea *a) { return a->se.x - a->nw.x; }
static inline float area_dy(const garea *a) { return a->se.y - a->nw.y; }
bool area_overlaps_point(const garea *a, float x, float y, float tolerance);
bool area_overlaps_x(const garea *a, const garea *b);
bool area_overlaps_y(const garea *a, const garea *b);
static inline bool area_overlaps(const garea *a, const garea *b)
{ return area_overlaps_x(a, b) && area_overlaps_y(a, b); }
bool area_contains_point(const gen *g, const garea *a, nm_vec3 p);
bool area_linked(const garea *a, const garea *b, int dir);           /* true for a == b, as in the engine */
void area_link(gen *g, garea *a, garea *b, int dir);
void area_cut(gen *g, garea *a, garea *b);
void area_unlink(gen *g, garea *a, garea *b, int dir);   /* this side only */
nm_vec3 area_portal(const garea *a, const garea *b, int dir, float *half_width);
void area_assign_nodes(gen *g, const garea *from, garea *to);
bool area_split(gen *g, garea *a, bool along_x, float at, garea **first, garea **second);
void grid_create(gen *g);
void grid_add(gen *g, garea *a);
void grid_remove(gen *g, garea *a);
garea *area_at(const gen *g, nm_vec3 p, float beneath);              /* GetNavArea */
#define NAV_BENEATH 120.0f

static inline void links_push(gen *g, glinks *l, garea *a)
{
    if (gen_grow(g, (void **)&l->v, &l->cap, l->n + 1, sizeof *l->v)) l->v[l->n++] = a;
}

/* Counts finished items from any worker and reports now and then. */
typedef struct ticker { nm_ctx *ctx; const char *stage; uint64_t total; atomic_uint_fast64_t done; } ticker;
void tick(ticker *t, uint64_t items);

/* analysis.c and visibility.c work on the finished mesh. centers may be NULL: then they come from the corners. */
nm_status analyze(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh *m,
                  const nm_vec3 *centers);
nm_status compute_visibility(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p,
                             nm_mesh *m, const nm_vec3 *centers);
#endif
