/* In-memory navigation mesh: everything a NAV file holds, for versions up to 16.
 * Areas refer to each other by ID, as the file does. Area order is file order. */
#ifndef NM_MESH_H
#define NM_MESH_H
#include "nm_common.h"

enum { NM_NORTH, NM_EAST, NM_SOUTH, NM_WEST, NM_NUM_DIRS };      /* -y, +x, +y, -x */
enum { NM_NW, NM_NE, NM_SE, NM_SW, NM_NUM_CORNERS };

enum {
    NM_NAV_CROUCH = 0x1, NM_NAV_JUMP = 0x2, NM_NAV_PRECISE = 0x4, NM_NAV_NO_JUMP = 0x8, NM_NAV_STOP = 0x10,
    NM_NAV_RUN = 0x20, NM_NAV_WALK = 0x40, NM_NAV_AVOID = 0x80, NM_NAV_TRANSIENT = 0x100,
    NM_NAV_DONT_HIDE = 0x200, NM_NAV_STAND = 0x400, NM_NAV_NO_HOSTAGES = 0x800, NM_NAV_STAIRS = 0x1000,
    NM_NAV_NO_MERGE = 0x2000, NM_NAV_OBSTACLE_TOP = 0x4000, NM_NAV_CLIFF = 0x8000
};

typedef struct nm_ids { uint32_t *v; uint32_t count, cap; } nm_ids;

typedef struct nm_hiding_spot {
    uint32_t id; nm_vec3 pos;
    uint8_t flags;                                    /* 1 cover, 2 good sniper, 4 ideal sniper, 8 exposed */
} nm_hiding_spot;
typedef struct nm_encounter_spot { uint32_t spot_id; uint8_t t; /* 0..255 along the path */ } nm_encounter_spot;
typedef struct nm_encounter {
    uint32_t from_area; uint8_t from_dir; uint32_t to_area; uint8_t to_dir;
    nm_encounter_spot *spots; uint32_t num_spots;
} nm_encounter;
typedef struct nm_visible { uint32_t area; uint8_t flags; /* 1 potentially, 2 completely */ } nm_visible;

typedef struct nm_area {
    uint32_t id, attributes;
    nm_vec3 nw, se; float ne_z, sw_z;                 /* nw.x < se.x, nw.y < se.y */
    nm_ids connect[NM_NUM_DIRS];
    nm_hiding_spot *hiding;    uint32_t num_hiding;
    nm_encounter *encounters;  uint32_t num_encounters;
    uint16_t place;                                   /* 0 none, else 1-based index into places */
    nm_ids ladders_up, ladders_down;                  /* ladder IDs */
    float occupy_time[2];
    float light[NM_NUM_CORNERS];
    nm_visible *visible;       uint32_t num_visible;
    uint32_t inherit_visibility;                      /* area ID, 0 none */
    uint8_t *custom;           uint32_t custom_size;  /* game-specific bytes after the standard data, verbatim */
} nm_area;

typedef struct nm_ladder {
    uint32_t id; float width; nm_vec3 top, bottom; float length; uint32_t dir;
    uint32_t top_forward, top_left, top_right, top_behind, bottom_area;   /* area IDs, 0 none */
} nm_ladder;

typedef struct nm_mesh {
    uint32_t version, subversion, bsp_size; bool analyzed;
    char **places; uint32_t num_places; bool has_unnamed_areas;
    nm_area *areas;     uint32_t num_areas, cap_areas;
    nm_ladder *ladders; uint32_t num_ladders, cap_ladders;
    uint8_t *custom_pre;  uint32_t custom_pre_size;   /* mesh-level custom data before the areas, verbatim */
    uint8_t *custom_post; uint32_t custom_post_size;  /* and after the ladders */
    uint32_t *index; uint32_t index_size;             /* hash table of position + 1 by area ID; use nm_mesh_area */
} nm_mesh;

nm_mesh *nm_mesh_create(void);
void nm_mesh_free(nm_mesh *m);
nm_mesh *nm_mesh_clone(const nm_mesh *m);
nm_area *nm_mesh_add_area(nm_mesh *m, uint32_t id);       /* zeroed; may move the areas array */
nm_ladder *nm_mesh_add_ladder(nm_mesh *m, uint32_t id);
nm_status nm_mesh_reindex(nm_mesh *m);                    /* after adding areas; NM_ERR_FORMAT on duplicate IDs */
nm_area *nm_mesh_area(const nm_mesh *m, uint32_t id);     /* NULL when absent; scans until reindexed */
nm_ladder *nm_mesh_ladder(const nm_mesh *m, uint32_t id); /* NULL when absent; linear */
/* Removes areas with remove[i] != 0 and every reference to them (connections, encounters, visibility,
 * inheritance, ladders), then reindexes. Visibility inherited from a removed area is expanded first. */
nm_status nm_mesh_remove_areas(nm_mesh *m, const uint8_t *remove);

bool nm_ids_add(nm_ids *s, uint32_t id);                  /* false: already there */
bool nm_ids_remove(nm_ids *s, uint32_t id);
bool nm_ids_has(const nm_ids *s, uint32_t id);

/* Height of the area surface at x, y, clamped to the area: same result as the engine's CNavArea::GetZ. */
float nm_area_z(const nm_area *a, float x, float y);
nm_vec3 nm_area_center(const nm_area *a);
nm_vec3 nm_area_corner(const nm_area *a, int corner);
uint32_t nm_mesh_connection_count(const nm_mesh *m);

#endif
