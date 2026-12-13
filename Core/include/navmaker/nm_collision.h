/* Collision world and swept-box traces, matching the results of the engine's box traces.
 * A built world is immutable: any number of threads may trace at once. */
#ifndef NM_COLLISION_H
#define NM_COLLISION_H
#include "nm_bsp.h"
#include "nm_content.h"

/* CONTENTS_* and MASK_*: source-sdk-2013/src/public/bspflags.h */
#define NM_CONTENTS_SOLID        0x1u
#define NM_CONTENTS_WINDOW       0x2u
#define NM_CONTENTS_GRATE        0x8u
#define NM_CONTENTS_BLOCKLOS     0x40u
#define NM_CONTENTS_OPAQUE       0x80u
#define NM_CONTENTS_WATER        0x20u
#define NM_CONTENTS_IGNORE_NODRAW_OPAQUE 0x2000u   /* a mask bit: opaque brushes with SURF_NODRAW do not count */
#define NM_CONTENTS_MOVEABLE     0x4000u
#define NM_CONTENTS_PLAYERCLIP   0x10000u
#define NM_CONTENTS_MONSTERCLIP  0x20000u
#define NM_CONTENTS_MONSTER      0x2000000u
#define NM_CONTENTS_LADDER       0x20000000u
#define NM_MASK_NPCSOLID_BRUSHONLY \
    (NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | NM_CONTENTS_WINDOW | NM_CONTENTS_MONSTERCLIP | NM_CONTENTS_GRATE)
#define NM_MASK_PLAYERSOLID_BRUSHONLY \
    (NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | NM_CONTENTS_WINDOW | NM_CONTENTS_PLAYERCLIP | NM_CONTENTS_GRATE)
#define NM_MASK_NPCSOLID (NM_MASK_NPCSOLID_BRUSHONLY | NM_CONTENTS_MONSTER)
#define NM_MASK_BLOCKLOS_AND_NPCS \
    (NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | NM_CONTENTS_BLOCKLOS | NM_CONTENTS_MONSTER)
/* The visibility mask of nav_area.cpp (MASK_NAV_VISION). */
#define NM_MASK_NAV_VISION (NM_MASK_BLOCKLOS_AND_NPCS | NM_CONTENTS_IGNORE_NODRAW_OPAQUE)
#define NM_SURF_SKY2D 0x2
#define NM_SURF_SKY   0x4

/* Same meaning as WALK_THRU_* in game/server/nav.h */
#define NM_WALK_THRU_PROP_DOORS      0x01u
#define NM_WALK_THRU_FUNC_DOORS      0x02u
#define NM_WALK_THRU_BREAKABLES      0x04u
#define NM_WALK_THRU_TOGGLE_BRUSHES  0x08u
#define NM_WALK_THRU_EVERYTHING      0x0Fu
/* Not a game flag: what CTraceFilterGroundEntities adds. Ignores prop_door, prop_door_rotating and func_breakable
 * by class name, in any state. Use NM_WALK_THRU_EVERYTHING | NM_WALK_THRU_GROUND_NAMES for GetGroundHeight. */
#define NM_WALK_THRU_GROUND_NAMES    0x10u

typedef enum nm_hit { NM_HIT_NONE, NM_HIT_WORLD, NM_HIT_DISPLACEMENT, NM_HIT_STATIC_PROP, NM_HIT_ENTITY } nm_hit;

typedef struct nm_trace {
    float fraction;               /* 1 = nothing hit */
    nm_vec3 endpos, normal;
    float plane_dist;
    uint32_t contents;
    int32_t surface_flags;
    bool startsolid, allsolid;
    nm_hit hit;
    int32_t index;                /* brush, displacement, prop or entity index, by `hit`; -1 none */
} nm_trace;

typedef struct nm_world nm_world;

typedef struct nm_world_stats {
    uint32_t brushes, displacements, props_solid, props_missing_model, brush_entities;
    size_t bytes;
} nm_world_stats;

/* content may be NULL: static props are then skipped and counted as missing, with a warning. */
nm_status nm_world_create(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world **out);

/* Test worlds without a BSP: convex brushes given by outward planes. */
typedef struct nm_test_brush {
    uint32_t contents; int32_t surface_flags;
    uint32_t num_planes; nm_vec3 normals[16]; float dists[16];
} nm_test_brush;
nm_status nm_world_create_test(const nm_test_brush *brushes, uint32_t count, nm_world **out);
static inline nm_test_brush nm_test_box(nm_vec3 lo, nm_vec3 hi)
{
    nm_test_brush b = { .contents = NM_CONTENTS_SOLID, .num_planes = 6,
        .normals = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } },
        .dists = { hi.x, -lo.x, hi.y, -lo.y, hi.z, -lo.z } };
    return b;
}

void nm_world_destroy(nm_world *w);          /* the bsp must outlive the world */
void nm_world_get_stats(const nm_world *w, nm_world_stats *out);
void nm_world_bounds(const nm_world *w, nm_vec3 *mins, nm_vec3 *maxs);

/* Swept AABB from start to end; mins == maxs == 0 is a line trace.
 * walk_thru: entities of those kinds are ignored. with_entities = false traces the static world only
 * (worldspawn, displacements and static props). */
void nm_trace_box(const nm_world *w, nm_vec3 start, nm_vec3 end, nm_vec3 mins, nm_vec3 maxs,
                  uint32_t mask, uint32_t walk_thru, bool with_entities, nm_trace *out);
static inline void nm_trace_line(const nm_world *w, nm_vec3 a, nm_vec3 b, uint32_t mask, uint32_t walk_thru,
                                 bool with_entities, nm_trace *out)
{ nm_vec3 z = { 0, 0, 0 }; nm_trace_box(w, a, b, z, z, mask, walk_thru, with_entities, out); }

uint32_t nm_point_contents(const nm_world *w, nm_vec3 p);

/* Collision triangles for the viewer and for coverage analysis. Free with free(). */
typedef struct nm_tri { nm_vec3 v[3]; uint32_t contents; uint8_t kind; /* nm_hit */ } nm_tri;
nm_status nm_world_triangles(const nm_world *w, nm_tri **tris, size_t *count);

#endif
