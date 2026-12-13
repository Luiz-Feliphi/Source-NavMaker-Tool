/* Quality analyzer: finds what would hurt NPC movement in a mesh that is otherwise valid.
 * Works on generated and on existing NAV files; never changes the mesh. */
#ifndef NM_QUALITY_H
#define NM_QUALITY_H
#include "nm_generate.h"

typedef enum nm_severity { NM_SEV_INFO, NM_SEV_LOW, NM_SEV_MEDIUM, NM_SEV_HIGH, NM_SEV_CRITICAL, NM_NUM_SEVERITIES } nm_severity;

typedef enum nm_issue_kind {
    /* graph */
    NM_ISSUE_ISOLATED,              /* no connection in or out */
    NM_ISSUE_NO_EXIT,               /* can be entered, never left */
    NM_ISSUE_NO_ENTRY,              /* can be left, never entered */
    NM_ISSUE_COMPONENT,             /* group of areas cut off from the main one */
    NM_ISSUE_MISSING_LINK,          /* neighbours a mover could cross, but not connected */
    /* geometry */
    NM_ISSUE_IN_SOLID,              /* area inside a wall or obstacle */
    NM_ISSUE_OFF_GROUND,            /* height does not match the ground */
    NM_ISSUE_PARTLY_OFF_GROUND,     /* part of the area has no walkable ground */
    NM_ISSUE_BAD_LINK,              /* connection blocked by geometry, too high or not adjacent */
    NM_ISSUE_OVERLAP,               /* two areas on the same ground */
    /* passages */
    NM_ISSUE_NARROW,                /* link or corridor narrower than the mover */
    NM_ISSUE_LOW_CEILING,           /* needs a crouch that the attributes do not ask for, or does not fit */
    NM_ISSUE_STEEP,                 /* height change the mover cannot do */
    NM_ISSUE_BOTTLENECK,            /* only way between two large parts */
    /* coverage and subdivision */
    NM_ISSUE_UNCOVERED,             /* reachable walkable ground without areas */
    NM_ISSUE_TINY,                  /* area too small to be useful */
    NM_ISSUE_OVERSIZED,             /* large area whose plane does not follow the ground */
    NM_ISSUE_REDUNDANT,             /* could be merged with a neighbour without any loss */
    NM_NUM_ISSUE_KINDS
} nm_issue_kind;

typedef struct nm_issue {
    nm_issue_kind kind; nm_severity severity;
    uint32_t area, other;           /* IDs, 0 none */
    int8_t dir;                     /* side of `area`, -1 none */
    nm_vec3 pos;                    /* where to look on the map */
    float value;                    /* measured quantity: units, areas in the group, square units... */
    nm_link link;                   /* reason, for link issues */
} nm_issue;

typedef struct nm_quality {
    nm_issue *issues; uint32_t num_issues;                    /* by severity (high first), kind, area, other */
    uint32_t by_kind[NM_NUM_ISSUE_KINDS], by_severity[NM_NUM_SEVERITIES];
    uint32_t areas, connections, ladders, components, largest_component;
    double walkable_area, covered_area;                       /* square units; coverage = covered / walkable */
    uint32_t *component_of;                                   /* per area, in mesh order; 0 is the largest */
    nm_vec3 *uncovered; uint32_t num_uncovered;               /* centres of uncovered ground samples */
    double seconds;
} nm_quality;

/* world may be NULL: only the graph checks run and coverage stays 0. */
nm_status nm_quality_run(nm_ctx *ctx, const nm_mesh *m, const nm_world *world, const nm_bsp *bsp,
                         const nm_gen_params *p, nm_quality **out);
void nm_quality_free(nm_quality *q);

/* Like the engine's GetGroundHeight: ground with room above it, near or below pos. False when there is none. */
bool nm_ground_height(const nm_world *world, const nm_gen_params *p, nm_vec3 pos, float *z);

const char *nm_issue_id(nm_issue_kind k);         /* stable id for JSON, e.g. "missing-link" */
const char *nm_severity_id(nm_severity s);        /* "info", "low", "medium", "high", "critical" */

#endif
