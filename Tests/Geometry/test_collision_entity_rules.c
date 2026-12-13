/* What each entity class blocks right after spawn (Core/Collision/entity.c), against the rules of
 * EngineResearch/Documentation/generation-algorithm.md section 3 and the engine's Spawn functions. Entities are given as
 * text and parsed with the same key/value storage a loaded BSP has. */
#include "../../Core/Collision/collision_internal.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

typedef struct fixture { nm_bsp bsp; nm_bsp_model models[4]; nm_kv kvs[32]; nm_bsp_entity e; char text[512]; } fixture;

/* "key=value key=value": no spaces inside values. */
static void make(fixture *f, const char *classname, const char *pairs, bool brush)
{
    memset(f, 0, sizeof *f);
    f->bsp.models = f->models;
    f->bsp.num_models = 4;
    for (int i = 0; i < 4; i++) f->models[i].maxs = nm_v3(64, 64, 64);
    snprintf(f->text, sizeof f->text, "classname=%s %s", classname, pairs);
    uint32_t n = 0;
    for (char *tok = strtok(f->text, " "); tok && n < 32; tok = strtok(NULL, " ")) {
        char *eq = strchr(tok, '=');
        *eq = 0;
        f->kvs[n++] = (nm_kv){ tok, eq + 1 };
    }
    f->bsp.kvs = f->kvs;
    f->bsp.num_kvs = n;
    f->e = (nm_bsp_entity){ .classname = classname, .first_kv = 0, .num_kv = n, .model = brush ? 1 : -1 };
}

static cl_entity_def classify(const char *classname, const char *pairs, bool brush)
{
    static fixture f;
    cl_entity_def d;
    make(&f, classname, pairs, brush);
    cl_entity_classify(&f.bsp, &f.e, &d);
    return d;
}

#define SOLID(c, kv) (classify(c, kv, true).solid)

static void test_brush_classes(void)
{
    /* always solid: the "never hit by anything but the solid mask" classes still block a trace */
    CHECK(SOLID("func_wall", "") == CL_SOLID_BSP);
    CHECK(SOLID("func_detail", "") == CL_SOLID_NONE);                 /* compiled into the world, never an entity */
    CHECK(SOLID("trigger_multiple", "") == CL_SOLID_NONE);
    CHECK(SOLID("func_respawnroomvisualizer", "") == CL_SOLID_NONE);  /* team-only collision, no nav mask has the bit */
    CHECK(SOLID("func_forcefield", "") == CL_SOLID_NONE);
    CHECK(SOLID("func_playerinfected_clip", "") == CL_SOLID_NONE);
    CHECK(SOLID("func_tracktrain", "") == CL_SOLID_VPHYSICS);
    CHECK(SOLID("func_movelinear", "") == CL_SOLID_VPHYSICS);
    CHECK(SOLID("func_rotating", "") == CL_SOLID_VPHYSICS);
    CHECK(SOLID("func_rotating", "spawnflags=64") == CL_SOLID_NONE);  /* "not solid" spawn flag */
    CHECK(SOLID("func_wall_toggle", "spawnflags=1") == CL_SOLID_NONE);
    CHECK(SOLID("func_wall_toggle", "") == CL_SOLID_BSP);
    CHECK(SOLID("func_physbox", "") == CL_SOLID_VPHYSICS);
    CHECK(SOLID("func_physbox", "notsolid=1") == CL_SOLID_NONE);
    CHECK(SOLID("func_lod", "") == CL_SOLID_BSP);
    CHECK(SOLID("func_lod", "Solid=1") == CL_SOLID_NONE);
    CHECK(SOLID("func_button", "") == CL_SOLID_BSP);
    CHECK(SOLID("func_breakable", "") == CL_SOLID_BSP);

    /* a class listed without a brush model is not a brush entity at all */
    CHECK(classify("func_wall", "", false).solid == CL_SOLID_NONE);
    CHECK(classify("worldspawn", "", false).solid == CL_SOLID_NONE);
}

static void test_func_brush(void)
{
    cl_entity_def d = classify("func_brush", "Solidity=2", true);        /* always */
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.walk_thru == 0);
    d = classify("func_brush", "Solidity=0", true);                      /* toggle: ignored with the toggle flag */
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.walk_thru == NM_WALK_THRU_TOGGLE_BRUSHES);
    d = classify("func_brush", "", true);                                /* key absent: toggle */
    CHECK(d.walk_thru == NM_WALK_THRU_TOGGLE_BRUSHES);
    CHECK(SOLID("func_brush", "Solidity=1") == CL_SOLID_NONE);           /* never */
    CHECK(SOLID("func_brush", "Solidity=0 StartDisabled=1") == CL_SOLID_NONE);
    CHECK(SOLID("func_brush", "Solidity=2 StartDisabled=1") != CL_SOLID_NONE);   /* "always" ignores the disabled state */
    d = classify("func_brush", "Solidity=2 solidbsp=1", true);
    CHECK(d.solid == CL_SOLID_BSP);
    d = classify("func_brush", "rendermode=2", true);
    CHECK(d.translucent && d.push);                                     /* needs WINDOW and MOVEABLE in the mask */
}

static void test_doors_and_breakables(void)
{
    cl_entity_def d = classify("func_door", "", true);
    CHECK(d.solid == CL_SOLID_VPHYSICS && (d.walk_thru & NM_WALK_THRU_FUNC_DOORS) && d.push);
    d = classify("func_door_rotating", "", true);
    CHECK((d.walk_thru & NM_WALK_THRU_FUNC_DOORS) != 0);
    CHECK(SOLID("func_door", "spawnflags=8") == CL_SOLID_NONE);          /* "non solid" */
    /* open at spawn: the door sits at the far end, and is still solid */
    d = classify("func_door", "spawnpos=1 movedir=0,0,0 lip=0", true);
    CHECK(d.solid == CL_SOLID_VPHYSICS);

    d = classify("func_breakable", "health=50", true);
    CHECK((d.walk_thru & NM_WALK_THRU_BREAKABLES) && (d.walk_thru & NM_WALK_THRU_GROUND_NAMES));
    d = classify("func_breakable", "health=0", true);                    /* takes no damage: solid for the walkable filter */
    CHECK(!(d.walk_thru & NM_WALK_THRU_BREAKABLES) && (d.walk_thru & NM_WALK_THRU_GROUND_NAMES));
    d = classify("func_breakable", "health=50 spawnflags=1", true);      /* only breaks on trigger: no damage */
    CHECK(!(d.walk_thru & NM_WALK_THRU_BREAKABLES));
    d = classify("func_breakable_surf", "", true);
    CHECK((d.walk_thru & NM_WALK_THRU_BREAKABLES) && !(d.walk_thru & NM_WALK_THRU_GROUND_NAMES));
}

static void test_model_entities(void)
{
    /* brush-only masks never reach these: they need CONTENTS_MONSTER (StandardFilterRules) */
    cl_entity_def d = classify("prop_dynamic", "model=models/x.mdl solid=6", false);
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.not_brush);
    d = classify("prop_dynamic", "solid=6 spawnflags=256", false);       /* "start with collision disabled" */
    CHECK(d.solid == CL_SOLID_NONE);
    d = classify("prop_dynamic", "solid=0", false);
    CHECK(d.solid == CL_SOLID_NONE);
    d = classify("prop_dynamic", "solid=2", false);
    CHECK(d.solid == CL_SOLID_BBOX && d.not_brush);
    d = classify("prop_dynamic_override", "solid=6", false);
    CHECK(d.solid == CL_SOLID_VPHYSICS);
    d = classify("prop_physics", "", false);
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.not_brush);
    d = classify("prop_physics_multiplayer", "", false);
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.not_brush);
    d = classify("prop_door_rotating", "", false);
    CHECK(d.solid == CL_SOLID_VPHYSICS && d.not_brush && (d.walk_thru & NM_WALK_THRU_PROP_DOORS) &&
          (d.walk_thru & NM_WALK_THRU_GROUND_NAMES));
    d = classify("prop_dynamic", "solid=6 rendermode=1", false);
    CHECK(d.translucent);
}

static void test_masks_decide_with_filter_flags(void)
{
    /* the numbers other code builds masks from */
    CHECK(NM_MASK_NPCSOLID_BRUSHONLY == (0x1u | 0x4000u | 0x2u | 0x20000u | 0x8u));
    CHECK(!(NM_MASK_NPCSOLID_BRUSHONLY & NM_CONTENTS_MONSTER) && (NM_MASK_NPCSOLID & NM_CONTENTS_MONSTER));
    CHECK(NM_CONTENTS_BLOCKLOS == 0x40u && NM_CONTENTS_IGNORE_NODRAW_OPAQUE == 0x2000u);
    CHECK(NM_MASK_NAV_VISION == (0x1u | 0x4000u | 0x40u | 0x2000000u | 0x2000u));
    CHECK(!(NM_MASK_NAV_VISION & NM_CONTENTS_WINDOW));                   /* so translucent entities are skipped */
    CHECK(NM_WALK_THRU_EVERYTHING == (NM_WALK_THRU_PROP_DOORS | NM_WALK_THRU_FUNC_DOORS | NM_WALK_THRU_BREAKABLES |
                                      NM_WALK_THRU_TOGGLE_BRUSHES));
}

int main(void)
{
    test_brush_classes();
    test_func_brush();
    test_doors_and_breakables();
    test_model_entities();
    test_masks_decide_with_filter_flags();
    return nm_test_done();
}
