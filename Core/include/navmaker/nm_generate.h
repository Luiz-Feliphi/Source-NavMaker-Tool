/* Navigation mesh generation: sampling, areas, connections, analysis passes. */
#ifndef NM_GENERATE_H
#define NM_GENERATE_H
#include "nm_collision.h"
#include "nm_mesh.h"
#include "nm_navfile.h"

/* Defaults are the engine's constants; nm_gen_defaults documents the source of each one. */
typedef struct nm_gen_params {
    nm_game game;
    float step_size;           /* GenerationStepSize, 25 */
    float slope_limit;         /* nav_slope_limit, 0.7 (normal z) */
    float slope_tolerance;     /* nav_slope_tolerance, 0.1 */
    float step_height;         /* StepHeight, 18 */
    float jump_height;         /* JumpCrouchHeight: 64, CS 58 */
    float climb_height;        /* ClimbUpHeight: 200, CS 58 */
    float death_drop;          /* DeathDrop: 400, CS 200 */
    float human_width;         /* 2 * HalfHumanWidth, 32 */
    float human_height;        /* HumanHeight, 71 */
    float crouch_height;       /* HumanCrouchHeight, 55 */
    float duck_height;         /* top of the game's duck hull, used by seeds and stairs: 36, TF2 62, CS:S 45 */
    uint32_t trace_mask;       /* generation mask: NPC clip, TF2 player clip. Other traces keep the NPC mask */
    const char *spawn_class;   /* the one entity class the engine seeds from */
    float displacement_test;   /* nav_displacement_test, 10000 */
    float view_distance;       /* visibility range, 6000 */
    int   area_max_size;       /* nav_area_max_size, 50 steps */
    bool  obstacle_tops;       /* nav_generate_fencetops */
    bool  jump_connections;    /* nav_generate_jump_connections */
    bool  fixup_jump_areas;    /* nav_generate_fixup_jump_areas */
    bool  extra_seeds;         /* also seed from every spawn point, not only the ones the engine uses */
    bool  hiding_spots, encounter_spots, sniper_spots, visibility, occupy_times;
                               /* analysis passes; defaults follow nav_quicksave 1, as shipped files do */
    const nm_vec3 *user_seeds; uint32_t num_user_seeds;     /* like nav_mark_walkable */
} nm_gen_params;

void nm_gen_defaults(nm_game game, nm_gen_params *out);
nm_status nm_generate(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh **out);
/* Only the analysis passes (nav_analyze) over an existing mesh. */
nm_status nm_analyze_mesh(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh *m);

/* Can a mover with these dimensions go from a to b across side `dir` of a? The diagnostics and the optimizer
 * ask this before any connection is judged or created. width (may be NULL): usable width found. */
typedef enum nm_link {
    NM_LINK_OK, NM_LINK_BLOCKED, NM_LINK_TOO_HIGH, NM_LINK_TOO_LOW, NM_LINK_NOT_ADJACENT, NM_LINK_TOO_NARROW
} nm_link;
nm_link nm_test_link(const nm_world *world, const nm_gen_params *p, const nm_area *a, const nm_area *b,
                     int dir, float *width);

#endif
