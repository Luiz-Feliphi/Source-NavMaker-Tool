/* Settings per game, the order of the stages (section 2) and the conversion to an nm_mesh. */
#include "gen.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Sources: section 1 of generation-algorithm.md, which names the line of every constant and ConVar. */
void nm_gen_defaults(nm_game game, nm_gen_params *out)
{
    const bool cs = game == NM_GAME_CSS, tf = game == NM_GAME_TF2;
    *out = (nm_gen_params){
        .game = game,
        .step_size = 25.0f,                         /* nav.h GenerationStepSize */
        .slope_limit = 0.7f,                        /* nav_slope_limit */
        .slope_tolerance = 0.1f,                    /* nav_slope_tolerance */
        .step_height = 18.0f,                       /* nav.h StepHeight */
        .jump_height = cs ? 58.0f : 64.0f,          /* nav.h JumpCrouchHeight */
        .climb_height = cs ? 58.0f : 200.0f,        /* nav.h ClimbUpHeight */
        .death_drop = cs ? 200.0f : 400.0f,         /* nav.h DeathDrop */
        .human_width = 32.0f,                       /* 2 * nav.h HalfHumanWidth */
        .human_height = 71.0f,                      /* nav.h HumanHeight */
        .crouch_height = 55.0f,                     /* nav.h HumanCrouchHeight */
        .duck_height = tf ? 62.0f : cs ? 45.0f : 36.0f,       /* VEC_DUCK_HULL_MAX.z of the game rules */
        .trace_mask = tf ? NM_MASK_PLAYERSOLID_BRUSHONLY : NM_MASK_NPCSOLID_BRUSHONLY,  /* GetGenerationTraceMask */
        .spawn_class = tf ? "info_player_teamspawn" : cs ? "info_player_terrorist"
                     : game == NM_GAME_HL2MP ? "info_player_deathmatch" : "info_player_start",
        .displacement_test = 10000.0f,              /* nav_displacement_test */
        .view_distance = 6000.0f,                   /* nav_max_view_distance */
        .area_max_size = 50,                        /* nav_area_max_size */
        .obstacle_tops = true,                      /* nav_generate_fencetops */
        .jump_connections = true,                   /* nav_generate_jump_connections */
        .fixup_jump_areas = true,                   /* nav_generate_fixup_jump_areas */
        .hiding_spots = true, .visibility = true,   /* the passes nav_quicksave 1 leaves on */
    };
}

nm_status gen_stop(gen *g)
{
    return g->failed ? NM_ERR_MEMORY : nm_cancelled(g->ctx) ? NM_ERR_CANCELLED : NM_OK;
}

void gen_progress(gen *g, const char *stage, uint64_t done, uint64_t total)
{
    nm_progress p = { stage, done, total, g->num_list, 0 };
    nm_report(g->ctx, &p);
}

static bool valid(const nm_gen_params *p)
{
    return p->step_size >= 1 && p->step_height > 0 && p->jump_height > 0 && p->climb_height >= 0 &&
           p->climb_height <= 10000 && p->death_drop > 0 && p->human_width > 0 && p->human_height > 0 &&
           p->crouch_height > 0 && p->duck_height >= 0 && p->area_max_size >= 1 && p->area_max_size <= 255 &&
           (p->num_user_seeds == 0 || p->user_seeds);
}

static bool copy_links(nm_ids *out, const glinks *in)
{
    if (!in->n) return true;
    out->v = malloc(in->n * sizeof *out->v);
    if (!out->v) return false;
    for (uint32_t i = 0; i < in->n; i++) out->v[i] = in->v[i]->id;
    out->count = out->cap = in->n;
    return true;
}

static nm_status to_mesh(const gen *g, nm_mesh *m, nm_vec3 *centers)
{
    for (uint32_t i = 0; i < g->num_list; i++) {
        const garea *a = g->list[i];
        nm_area *o = nm_mesh_add_area(m, a->id);
        if (!o) return NM_ERR_MEMORY;
        o->attributes = a->attr;
        o->nw = a->nw;
        o->se = a->se;
        o->ne_z = a->ne_z;
        o->sw_z = a->sw_z;
        for (int d = 0; d < 4; d++) {
            o->light[d] = 1.0f;
            if (!copy_links(&o->connect[d], &a->out[d])) return NM_ERR_MEMORY;
        }
        centers[i] = a->center;
    }
    m->version = nm_game_format_of(g->p.game)->version;
    if (g->bsp) m->bsp_size = (uint32_t)g->bsp->file_size;
    m->has_unnamed_areas = true;
    nm_status st = nm_mesh_reindex(m);
    return st == NM_OK ? nm_nav_retarget(g->ctx, m, g->p.game) : st;
}

static nm_status build_mesh(gen *g)
{
    nm_status st = sample_world(g);
    if (st == NM_OK) st = build_rectangles(g);
    if (st == NM_OK) st = connect_areas(g);
    if (st != NM_OK) return st;
    gen_progress(g, "merge", 0, 0);
    mark_jump_areas(g);
    st = merge_areas(g);
    if (st != NM_OK) return st;
    split_under_overhangs(g);
    square_up(g);
    st = mark_stairs(g);
    if (st != NM_OK) return st;
    remove_jump_areas(g);
    obstacle_tops(g);
    fix_corners(g);
    fix_connections(g);
    drop_impossible_jumps(g);
    gen_progress(g, "merge", g->num_list, g->num_list);
    return gen_stop(g);
}

static void gen_free(gen *g)
{
    for (uint32_t i = 0; i < g->num_all; i++) {
        for (int d = 0; d < 4; d++) {
            free(g->all[i]->out[d].v);
            free(g->all[i]->in[d].v);
        }
        free(g->all[i]);
    }
    for (int32_t i = 0; g->grid && i < g->grid_w * g->grid_h; i++) free(g->grid[i].v);
    free(g->grid);
    free(g->all);
    free(g->list);
    free(g->nodes);
    xymap_free(&g->node_at);
}

nm_status nm_generate(nm_ctx *ctx, const nm_world *world, const nm_bsp *bsp, const nm_gen_params *p, nm_mesh **out)
{
    if (!out) return NM_ERR_ARGUMENT;
    *out = NULL;
    if (!world || !p || !valid(p)) return NM_ERR_ARGUMENT;
    gen g = { .ctx = ctx, .world = world, .bsp = bsp, .p = *p, .half_height = p->human_height / 2,
              .hull_lo = { -HULL_HALF, -HULL_HALF, 0 }, .hull_hi = { HULL_HALF, HULL_HALF, p->crouch_height } };
    nm_mesh *m = nm_mesh_create();
    nm_status st = m ? build_mesh(&g) : NM_ERR_MEMORY;
    nm_vec3 *centers = st == NM_OK ? malloc(((size_t)g.num_list + 1) * sizeof *centers) : NULL;
    if (st == NM_OK) st = centers ? to_mesh(&g, m, centers) : NM_ERR_MEMORY;
    gen_free(&g);                                   /* before the analysis, which needs memory of its own */
    if (st == NM_OK) {
        const bool any = p->hiding_spots || p->encounter_spots || p->sniper_spots || p->visibility || p->occupy_times;
        st = analyze(ctx, world, bsp, p, m, centers);
        m->analyzed = any;
    }
    free(centers);
    if (st != NM_OK) {
        nm_mesh_free(m);
        return st;
    }
    *out = m;
    return NM_OK;
}
