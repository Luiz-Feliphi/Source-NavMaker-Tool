/* BSP reader. Loads only the lumps the navigation and collision code needs.
 * Field meanings: source-sdk-2013/src/public/bspfile.h and gamebspfile.h.
 * All arrays are owned by nm_bsp and checked at load: every index stored in them is valid. */
#ifndef NM_BSP_H
#define NM_BSP_H
#include "nm_common.h"
#include "nm_content.h"

typedef struct nm_bsp_plane { nm_vec3 normal; float dist; int32_t type; } nm_bsp_plane;
typedef struct nm_bsp_node { int32_t plane; int32_t children[2]; /* negative: -1 - leaf */ } nm_bsp_node;
typedef struct nm_bsp_leaf {
    uint32_t contents; int16_t cluster; int16_t area;
    uint32_t first_leafbrush, num_leafbrushes;
} nm_bsp_leaf;
typedef struct nm_bsp_brush { int32_t first_side, num_sides; uint32_t contents; } nm_bsp_brush;
typedef struct nm_bsp_brushside {
    uint32_t plane; int32_t surface_flags; /* from texinfo, 0 when none */ bool bevel;
} nm_bsp_brushside;
typedef struct nm_bsp_model { nm_vec3 mins, maxs, origin; int32_t headnode, first_face, num_faces; } nm_bsp_model;
typedef struct nm_bsp_face {
    uint32_t plane; uint8_t side; int32_t first_edge, num_edges; int32_t dispinfo; /* -1: none */
    int32_t surface_flags;
} nm_bsp_face;

/* Displacement with final vertex positions: (2^power + 1)^2 verts at disp_verts[first_vert],
 * 2 * 4^power triangle tags at disp_tri_tags[first_tri]. Vertex and triangle order are the engine's own. */
typedef struct nm_bsp_disp {
    int32_t power, face; uint32_t contents; int32_t surface_flags;
    int32_t flags;                        /* no-collide flags packed in minTess, see bspfile.h; 0 when none */
    uint32_t first_vert, first_tri;
    nm_vec3 corners[4];
    uint32_t allowed_verts[10];
} nm_bsp_disp;

typedef struct nm_bsp_prop {              /* static prop, every known lump version normalised */
    nm_vec3 origin, angles;               /* pitch, yaw, roll in degrees */
    uint32_t model;                       /* index into prop_models */
    uint8_t solid;                        /* SOLID_NONE 0, SOLID_BBOX 2, SOLID_VPHYSICS 6 */
    uint32_t flags; float scale;
} nm_bsp_prop;

typedef struct nm_kv { const char *key, *value; } nm_kv;
typedef struct nm_bsp_entity {
    const char *classname; uint32_t first_kv, num_kv;
    int32_t model;                        /* N of "*N", -1 when it has no brush model */
} nm_bsp_entity;

typedef struct nm_bsp {
    int32_t version, map_revision;
    uint64_t file_size;                   /* what the NAV header stores */
    nm_bsp_plane *planes;           uint32_t num_planes;
    nm_bsp_node *nodes;             uint32_t num_nodes;
    nm_bsp_leaf *leafs;             uint32_t num_leafs;
    uint16_t *leafbrushes;          uint32_t num_leafbrushes;
    nm_bsp_brush *brushes;          uint32_t num_brushes;
    nm_bsp_brushside *brushsides;   uint32_t num_brushsides;
    nm_bsp_model *models;           uint32_t num_models;
    nm_vec3 *vertices;              uint32_t num_vertices;
    uint16_t (*edges)[2];           uint32_t num_edges;
    int32_t *surfedges;             uint32_t num_surfedges;
    nm_bsp_face *faces;             uint32_t num_faces;       /* for drawing */
    nm_bsp_disp *disps;             uint32_t num_disps;
    nm_vec3 *disp_verts;            uint32_t num_disp_verts;
    uint16_t *disp_tri_tags;        uint32_t num_disp_tris;
    nm_bsp_prop *props;             uint32_t num_props;
    const char **prop_models;       uint32_t num_prop_models;
    nm_bsp_entity *entities;        uint32_t num_entities;
    nm_kv *kvs;                     uint32_t num_kvs;         /* repeated keys kept, in file order */
    int32_t num_clusters;                                     /* PVS, decompressed per call */
    uint8_t *vis;                   size_t vis_size;
    char *path;                                               /* the file; must stay in place while the pak is mounted */
    uint8_t *pak;                                             /* only when the whole lump was compressed */
    uint64_t pak_ofs, pak_size;                               /* size 0: none. Use nm_bsp_mount_pak */
    uint8_t *phys;                  size_t phys_size;         /* LUMP_PHYSCOLLIDE, raw */
    void *arena;                                              /* private to the loader */
} nm_bsp;

nm_status nm_bsp_load(nm_ctx *ctx, const char *path, nm_bsp **out);
void nm_bsp_free(nm_bsp *bsp);
/* Mounts the files packed into the map. NM_OK when there are none. */
nm_status nm_bsp_mount_pak(const nm_bsp *bsp, nm_content *content);

/* First value of a key (case-insensitive), or fallback. */
const char *nm_bsp_value(const nm_bsp *bsp, const nm_bsp_entity *e, const char *key, const char *fallback);
nm_vec3 nm_bsp_vec(const nm_bsp *bsp, const nm_bsp_entity *e, const char *key, nm_vec3 fallback);
int32_t nm_bsp_point_leaf(const nm_bsp *bsp, nm_vec3 p);
/* row: (num_clusters + 7) / 8 bytes. A negative cluster, or a map without vis, gives an all-visible row. */
void nm_bsp_pvs(const nm_bsp *bsp, int cluster, uint8_t *row);

#endif
