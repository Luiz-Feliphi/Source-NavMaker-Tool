/* NAV optimizer: proposes changes, and applies them when it is not a dry run.
 * Keeps IDs of surviving areas, attributes, places and custom data. No link is created without nm_test_link. */
#ifndef NM_OPTIMIZE_H
#define NM_OPTIMIZE_H
#include "nm_quality.h"

typedef enum nm_change_kind {
    NM_CHANGE_MERGE,                /* `other` is merged into `area` */
    NM_CHANGE_REMOVE_DUPLICATE,     /* `area` covers the same ground as `other` and goes away */
    NM_CHANGE_ADD_LINK,             /* area -> other on side dir */
    NM_CHANGE_REMOVE_LINK,
    NM_CHANGE_FIX_HEIGHT,           /* corner heights moved back to the ground */
    NM_NUM_CHANGE_KINDS
} nm_change_kind;

typedef struct nm_change { nm_change_kind kind; uint32_t area, other; int8_t dir; nm_vec3 pos; float value; } nm_change;

typedef struct nm_optimize_options {
    bool merge, remove_duplicates, add_links, remove_links, fix_heights;
    bool dry_run;
} nm_optimize_options;
void nm_optimize_defaults(nm_optimize_options *o);            /* everything on, dry_run on */

typedef struct nm_changes { nm_change *v; uint32_t count; uint32_t by_kind[NM_NUM_CHANGE_KINDS]; } nm_changes;

/* m is changed in place unless dry_run; `changes` is the same list in both cases. After applying, hiding
 * spots, encounters and visibility that referred to removed areas are remapped or dropped, never left dangling. */
nm_status nm_optimize(nm_ctx *ctx, nm_mesh *m, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p,
                      const nm_optimize_options *o, nm_changes *changes);
void nm_changes_free(nm_changes *c);
const char *nm_change_id(nm_change_kind k);                   /* "merge", "remove-duplicate", "add-link", ... */

#endif
