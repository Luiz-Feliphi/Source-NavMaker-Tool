/* Private to Core/Collision. Semantics and their engine sources: EngineResearch/Documentation/collision.md. */
#ifndef NM_COLLISION_INTERNAL_H
#define NM_COLLISION_INTERNAL_H
#include "navmaker/nm_collision.h"

#define CL_EPSILON 0.03125f          /* DIST_EPSILON, also DISPCOLL_DIST_EPSILON */
#define CL_BROAD_EPSILON 0.0625f     /* broad phase slack: must stay above CL_EPSILON */
#define CL_CURRENTS 0xFC0000u        /* MASK_CURRENT */
#define CL_WINDOW_OR_OPAQUE (NM_CONTENTS_SOLID | NM_CONTENTS_MOVEABLE | NM_CONTENTS_OPAQUE) /* MASK_OPAQUE */

static inline float cl_axis(const nm_vec3 *v, int i) { return (&v->x)[i]; }
static inline nm_vec3 cl_min(nm_vec3 a, nm_vec3 b)
{ return nm_v3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z); }
static inline nm_vec3 cl_max(nm_vec3 a, nm_vec3 b)
{ return nm_v3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z); }

typedef struct cl_box { nm_vec3 lo, hi; } cl_box;
#define CL_EMPTY_BOX ((cl_box){ { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f } })
static inline void cl_box_add(cl_box *b, nm_vec3 p) { b->lo = cl_min(b->lo, p); b->hi = cl_max(b->hi, p); }

/* A sweep in the engine's form: the box is centred on `start`, `offset` leads back to the caller's origin. */
typedef struct cl_ray {
    nm_vec3 start, end, delta, inv, ext, offset;
    uint32_t mask;
    bool point, swept;
} cl_ray;
void cl_ray_init(cl_ray *r, nm_vec3 start, nm_vec3 end, nm_vec3 mins, nm_vec3 maxs, uint32_t mask);
void cl_ray_set_delta(cl_ray *r, nm_vec3 delta);

/* Trace state while solids are being clipped, before end points are computed. */
typedef struct cl_hit {
    float fraction, left;            /* left: fractionleftsolid */
    nm_vec3 normal; float dist;
    uint32_t contents; int32_t surface_flags;
    nm_hit kind; int32_t index, sub; /* sub breaks ties inside a displacement */
    bool startsolid, allsolid;
} cl_hit;
static inline void cl_hit_init(cl_hit *h) { *h = (cl_hit){ .fraction = 1.0f, .index = -1, .sub = -1 }; }

/* ---- convex solids ---- */
typedef struct cl_plane { nm_vec3 n; float d; } cl_plane;

/* A brush. Axis-aligned six-sided brushes use the box path, as in the engine. */
typedef struct cl_brush {
    cl_box box;                      /* bounds; the exact solid when is_box */
    uint32_t contents, first_side;
    uint16_t num_sides; bool is_box;
    int32_t index;                   /* index reported in nm_trace */
} cl_brush;
typedef struct cl_side_info { int32_t surface_flags; bool bevel; } cl_side_info;
typedef struct cl_brushes {
    cl_brush *v; uint32_t count, cap;
    cl_plane *planes; cl_side_info *info; uint32_t num_sides, cap_sides;
    int32_t (*box_flags)[6];         /* per brush: surface flags of -x -y -z +x +y +z */
} cl_brushes;
/* Appends the brushes of one BSP model, in index order. */
nm_status cl_add_model_brushes(const nm_bsp *bsp, int32_t headnode, cl_brushes *bs);
void cl_clip_brush(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index, cl_hit *h);
void cl_test_brush(const cl_brushes *bs, const cl_brush *b, const cl_ray *r, nm_hit kind, int32_t index, cl_hit *h);
bool cl_point_in_brush(const cl_brushes *bs, const cl_brush *b, nm_vec3 p);

/* ---- polyhedra built from planes ---- */
typedef struct cl_poly { uint32_t first, count; } cl_poly;
typedef struct cl_mesh {             /* polygons of a convex solid, outward winding */
    nm_vec3 *verts; uint32_t num_verts, cap_verts;
    cl_poly *polys; uint32_t num_polys, cap_polys;
} cl_mesh;
void cl_mesh_free(cl_mesh *m);
nm_status cl_mesh_from_planes(const cl_plane *planes, uint32_t count, cl_mesh *m); /* one polygon per plane, may be empty */

/* Convex piece of a .phy solid, in the space it is traced in. The first num_faces planes bound the solid, the rest are
 * the bevels (axis planes and edge x axis planes) that make a swept axis-aligned box test exact. */
typedef struct cl_convex {
    cl_box box;
    uint32_t first_plane; uint16_t num_planes, num_faces;
    uint32_t contents;
    int32_t owner;                   /* BSP static prop or entity index */
    nm_hit kind;
    uint32_t first_tri, num_tris;
} cl_convex;
typedef struct cl_convexes {
    cl_convex *v; uint32_t count, cap;
    cl_plane *planes; uint32_t num_planes, cap_planes;
    nm_vec3 *tris; uint32_t num_tris, cap_tris;       /* 3 vertices each, for nm_world_triangles */
} cl_convexes;
/* Adds the hull of `points` with triangles `tri` (3 indices each, either winding). Degenerate input is skipped. */
nm_status cl_convex_add(cl_convexes *cs, const nm_vec3 *points, uint32_t num_points,
                        const uint32_t *tri, uint32_t num_tris, const cl_convex *header);
void cl_clip_convex(const cl_plane *planes, const cl_convex *c, const cl_ray *r, cl_hit *h);
void cl_convexes_free(cl_convexes *cs);

/* ---- .phy ---- */
typedef struct phy_ledge { uint32_t first_tri, num_tris, first_point, num_points; int32_t data; } phy_ledge;
typedef struct phy_solid {           /* points in inches, model space */
    phy_ledge *ledges; uint32_t num_ledges;
    uint32_t *tris;                  /* 3 per triangle, relative to the ledge's first_point */
    nm_vec3 *points;
    uint32_t num_tris, num_points;
} phy_solid;
void phy_solid_free(phy_solid *s);
/* A collide as stored after its size field, with or without the "VPHY" header. */
nm_status phy_parse_collide(const uint8_t *data, size_t size, phy_solid *out);
/* A whole .phy file: the first solid only, which is the one the engine traces. */
nm_status phy_parse_file(const uint8_t *data, size_t size, phy_solid *out);

/* ---- displacements ---- */
typedef struct cl_disp_tri {
    nm_vec3 v[3]; cl_plane plane;
    nm_vec3 lo, hi;
    float edge[9][3];                /* (a, b, dist) for axis x, y, z times edge 0..2; a == 0 marks an unused plane */
} cl_disp_tri;
typedef struct cl_disp_cell { cl_box box; uint32_t tri; int32_t disp; } cl_disp_cell;  /* two triangles */
typedef struct cl_disp { cl_box box; uint32_t contents; int32_t surface_flags, flags; uint32_t first_cell, num_cells; } cl_disp;
typedef struct cl_disps {
    cl_disp *v; uint32_t count;
    cl_disp_cell *cells; uint32_t num_cells;
    cl_disp_tri *tris; uint32_t num_tris;
} cl_disps;
nm_status cl_disps_build(const nm_bsp *bsp, cl_disps *ds);
void cl_disps_free(cl_disps *ds);
void cl_clip_disp_cell(const cl_disps *ds, uint32_t cell, const cl_ray *r, cl_hit *h);
bool cl_test_disp_cell(const cl_disps *ds, uint32_t cell, const cl_ray *r);

/* ---- broad phase: 4-wide BVH ---- */
typedef struct cl_bvh_node {
    float lo[3][4], hi[3][4];
    int32_t child[4];                /* >= 0 node; < 0 leaf: ~first; CL_NO_CHILD unused */
    uint32_t count[4];               /* items in a leaf */
} cl_bvh_node;
#define CL_NO_CHILD INT32_MAX
typedef struct cl_bvh { cl_bvh_node *nodes; uint32_t num_nodes; uint32_t *items; uint32_t num_items; } cl_bvh;
nm_status cl_bvh_build(cl_bvh *b, const cl_box *boxes, uint32_t count);
void cl_bvh_free(cl_bvh *b);

/* ---- entities ---- */
typedef enum cl_solid { CL_SOLID_NONE, CL_SOLID_BSP, CL_SOLID_VPHYSICS, CL_SOLID_BBOX, CL_SOLID_OBB } cl_solid;
typedef struct cl_entity_def {
    cl_solid solid;
    bool volume_contents;            /* counted by nm_point_contents only when true (FSOLID_VOLUME_CONTENTS) */
    bool not_brush;                  /* needs CONTENTS_MONSTER in the mask (StandardFilterRules) */
    bool translucent;                /* needs CONTENTS_WINDOW in the mask (StandardFilterRules) */
    bool push;                       /* MOVETYPE_PUSH: needs CONTENTS_MOVEABLE in the mask */
    uint32_t walk_thru;              /* NM_WALK_THRU_* that let a trace ignore it; CL_ALWAYS_WALKABLE too */
    nm_vec3 origin, angles;
} cl_entity_def;
#define CL_ALWAYS_WALKABLE 0x80000000u
/* The state right after the map has spawned. NM_OK and solid == CL_SOLID_NONE when it never blocks a trace. */
void cl_entity_classify(const nm_bsp *bsp, const nm_bsp_entity *e, cl_entity_def *out);

typedef struct cl_entity {
    cl_entity_def def;
    cl_box box;                      /* world space */
    uint32_t first_brush, num_brushes;    /* local space, for rays and SOLID_BSP */
    uint32_t first_convex, num_convexes;  /* world space, for boxes against SOLID_VPHYSICS */
    int32_t index; bool rotated; float m[3][4];
} cl_entity;

/* Engine's AngleMatrix: row-major 3x4, angles = pitch, yaw, roll in degrees. */
void cl_angle_matrix(nm_vec3 angles, nm_vec3 origin, float m[3][4]);
static inline nm_vec3 cl_rotate(const float m[3][4], nm_vec3 v)
{
    return nm_v3(m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
                 m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z);
}
static inline nm_vec3 cl_irotate(const float m[3][4], nm_vec3 v)
{
    return nm_v3(m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z, m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z,
                 m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z);
}
static inline nm_vec3 cl_transform(const float m[3][4], nm_vec3 v)
{ return nm_add(cl_rotate(m, v), nm_v3(m[0][3], m[1][3], m[2][3])); }

typedef struct cl_prop { bool solid, bbox; uint32_t contents; cl_box box; } cl_prop;

struct nm_world {
    const nm_bsp *bsp;               /* NULL in test worlds */
    cl_brushes brushes;              /* all models; worldspawn first */
    uint32_t num_world_brushes;
    int32_t *brush_slot;             /* BSP brush index -> brushes.v of the worldspawn, -1 when not in it */
    cl_disps disps;
    uint32_t *leaf_disp_first, *leaf_disps;   /* engine's per-leaf displacement lists, for the BSP path */
    cl_convexes convexes;
    cl_prop *props; uint32_t num_props;
    cl_entity *ents; uint32_t num_ents;
    cl_bvh world_bvh;                /* items: world brushes, then displacement cells */
    cl_bvh static_bvh;               /* items: static prop convexes, then SOLID_BBOX props */
    uint32_t num_static_convexes;
    uint32_t *bbox_props; uint32_t num_bbox_props;
    cl_bvh ent_bvh;                  /* items: entities */
    nm_vec3 lo, hi;
    nm_world_stats stats;
};

/* Worldspawn and displacements only. cl_world_bsp walks the BSP tree as the engine does: it is the reference and the
 * answer for traces that start in solid, whose result depends on the engine's visiting order. */
void cl_world_fast(const nm_world *w, const cl_ray *r, cl_hit *h);
void cl_world_bsp(const nm_world *w, const cl_ray *r, cl_hit *h);
nm_status cl_world_build_props(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world *w);
nm_status cl_world_build_entities(nm_ctx *ctx, const nm_bsp *bsp, const nm_content *content, nm_world *w);

/* Grows *p to hold `need` items of `size` bytes. */
bool cl_reserve(void **p, uint32_t *cap, uint32_t need, size_t size);
#endif
