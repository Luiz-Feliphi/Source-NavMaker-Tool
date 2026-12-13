/* What each entity class blocks right after the map has spawned. Sources per class (the Spawn functions in game/server):
 * EngineResearch/Documentation/collision.md. */
#include "collision_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { NO_ANGLES = 1, SOLIDBSP_KEY = 2, PUSH = 4, VOLUME = 8 };
typedef struct class_rule {
    const char *name; uint8_t solid, how;
    uint32_t off_flag;               /* spawnflag that makes it not solid */
    uint32_t walk;
} class_rule;

/* Brush classes not listed here are triggers, zones or effects, which never block a trace. */
static const class_rule g_rules[] = {
    { "base_boss", CL_SOLID_NONE, 0, 0, 0 },
    { "func_breakable", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_breakable_surf", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, NM_WALK_THRU_BREAKABLES },
    { "func_brush", CL_SOLID_VPHYSICS, PUSH | SOLIDBSP_KEY, 0, 0 },
    { "func_button", CL_SOLID_BSP, PUSH, 0, 0 },
    { "func_conveyor", CL_SOLID_BSP, NO_ANGLES | PUSH, 0x2, 0 },
    { "func_door", CL_SOLID_VPHYSICS, PUSH, 0x8, NM_WALK_THRU_FUNC_DOORS },
    { "func_door_rotating", CL_SOLID_VPHYSICS, PUSH | SOLIDBSP_KEY, 0x8, NM_WALK_THRU_FUNC_DOORS },
    { "func_dustcloud", CL_SOLID_BSP, VOLUME, 0, 0 },
    { "func_dustmotes", CL_SOLID_BSP, VOLUME, 0, 0 },
    { "func_extinguishercharger", CL_SOLID_BSP, PUSH, 0, 0 },
    { "func_guntarget", CL_SOLID_BSP, PUSH, 0, 0 },
    { "func_healthcharger", CL_SOLID_BSP, PUSH, 0, 0 },
    { "func_lod", CL_SOLID_BSP, 0, 0, 0 },
    { "func_lookdoor", CL_SOLID_VPHYSICS, PUSH, 0x8, 0 },
    { "func_monitor", CL_SOLID_VPHYSICS, PUSH | SOLIDBSP_KEY, 0, 0 },
    { "func_movelinear", CL_SOLID_VPHYSICS, PUSH, 0x8, 0 },
    { "func_physbox", CL_SOLID_VPHYSICS, 0, 0, 0 },
    { "func_physbox_multiplayer", CL_SOLID_VPHYSICS, 0, 0, 0 },
    { "func_plat", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_platrot", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_pushable", CL_SOLID_VPHYSICS, 0, 0, 0 },
    { "func_recharge", CL_SOLID_BSP, PUSH, 0, 0 },
    { "func_reflective_glass", CL_SOLID_VPHYSICS, PUSH | SOLIDBSP_KEY, 0, 0 },
    { "func_rot_button", CL_SOLID_VPHYSICS, PUSH, 0x1, 0 },
    { "func_rotating", CL_SOLID_VPHYSICS, PUSH, 0x40, 0 },
    { "func_tank", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tank_combine_cannon", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankairboatgun", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankapcrocket", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tanklaser", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankmortar", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankphyscannister", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankpulselaser", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tankrocket", CL_SOLID_VPHYSICS, PUSH, 0x8000, 0 },
    { "func_tanktrain", CL_SOLID_VPHYSICS, PUSH, 0x8, 0 },
    { "func_trackautochange", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_trackchange", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_tracktrain", CL_SOLID_VPHYSICS, PUSH, 0x8, 0 },
    { "func_train", CL_SOLID_BSP, PUSH, 0x8, 0 },
    { "func_wall", CL_SOLID_BSP, NO_ANGLES | PUSH, 0, 0 },
    { "func_wall_toggle", CL_SOLID_BSP, NO_ANGLES | PUSH, 0x1, 0 },
    { "func_water", CL_SOLID_VPHYSICS, PUSH | VOLUME, 0, 0 },
    { "func_water_analog", CL_SOLID_VPHYSICS, PUSH | VOLUME, 0, 0 },
    { "func_weight_button", CL_SOLID_VPHYSICS, PUSH, 0, 0 },
    { "momentary_door", CL_SOLID_VPHYSICS, PUSH, 0x8, 0 },
    { "momentary_rot_button", CL_SOLID_VPHYSICS, PUSH | SOLIDBSP_KEY, 0x1, 0 },
};

static const char *text(const nm_bsp *b, const nm_bsp_entity *e, const char *key) { return nm_bsp_value(b, e, key, ""); }
static int integer(const nm_bsp *b, const nm_bsp_entity *e, const char *key) { return atoi(text(b, e, key)); }
static float number(const nm_bsp *b, const nm_bsp_entity *e, const char *key)
{
    float v = strtof(text(b, e, key), NULL);
    return isfinite(v) ? v : 0.0f;
}
static bool starts(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

static nm_vec3 forward(nm_vec3 angles)
{
    float m[3][4];
    cl_angle_matrix(angles, nm_v3(0, 0, 0), m);
    return nm_v3(m[0][0], m[1][0], m[2][0]);
}

/* CBaseToggle::AxisDir: which angle a rotating entity turns, signed. */
static nm_vec3 turn(int flags, float degrees)
{
    return flags & 64 ? nm_v3(0, 0, degrees) : flags & 128 ? nm_v3(degrees, 0, 0) : nm_v3(0, degrees, 0);
}

static nm_vec3 model_size(const nm_bsp *b, const nm_bsp_entity *e)
{
    const nm_bsp_model *m = &b->models[e->model];
    return nm_add(nm_sub(m->maxs, m->mins), nm_v3(2, 2, 2));     /* the engine grows submodel bounds by 1 */
}

static void place_door(const nm_bsp *b, const nm_bsp_entity *e, int flags, cl_entity_def *d)
{
    bool open = integer(b, e, "spawnpos") == 1 || (flags & 1);
    if (!open)
        return;
    if (strcmp(e->classname, "func_door_rotating") == 0) {
        d->angles = nm_add(d->angles, turn(flags, (flags & 2 ? -1.0f : 1.0f) * number(b, e, "distance")));
        return;
    }
    nm_vec3 dir = forward(nm_bsp_vec(b, e, "movedir", nm_v3(0, 0, 0)));
    nm_vec3 size = model_size(b, e);
    float move = fabsf(dir.x * (size.x - 2)) + fabsf(dir.y * (size.y - 2)) + fabsf(dir.z * (size.z - 2));
    d->origin = nm_add(d->origin, nm_scale(dir, move - number(b, e, "lip")));
}

static void place_plat(const nm_bsp *b, const nm_bsp_entity *e, int flags, cl_entity_def *d)
{
    bool track = starts(e->classname, "func_track");
    bool bottom = track ? flags & 0x8 : !*text(b, e, "targetname");
    if (bottom) {
        float height = number(b, e, "height");
        if (!(track && (flags & 0x10)))
            d->origin.z -= height != 0.0f ? height : model_size(b, e).z - 8.0f;
    } else if (strcmp(e->classname, "func_plat") != 0) {
        d->angles = nm_add(d->angles, turn(flags, number(b, e, "rotation")));
    }
}

static const nm_bsp_entity *find_target(const nm_bsp *b, const char *name)
{
    for (uint32_t i = 0; *name && i < b->num_entities; i++)
        if (strcmp(text(b, &b->entities[i], "targetname"), name) == 0)
            return &b->entities[i];
    return NULL;
}

/* CFuncTrackTrain::Find: the train starts on its path_track, turned towards a point `wheels` units along the path. */
static void place_tracktrain(const nm_bsp *b, const nm_bsp_entity *e, int flags, cl_entity_def *d)
{
    const nm_bsp_entity *node = find_target(b, text(b, e, "target"));
    if (!node || strcmp(node->classname, "path_track") != 0)
        return;
    nm_vec3 zero = { 0, 0, 0 }, start = nm_bsp_vec(b, node, "origin", zero), look = start, prev = start;
    float left = number(b, e, "wheels");
    const nm_bsp_entity *at = node;
    for (int steps = 0; left > 0.0f && steps < 64; steps++) {
        const nm_bsp_entity *next = find_target(b, text(b, at, "target"));
        if (!next || strcmp(next->classname, "path_track") != 0)
            break;                               /* shortcut: no projection past the end of a path shorter than the train */
        nm_vec3 to = nm_bsp_vec(b, next, "origin", zero), dir = nm_sub(to, prev);
        float len = sqrtf(nm_dot(dir, dir));
        look = len > left ? nm_add(prev, nm_scale(dir, left / len)) : to;
        left -= len;
        prev = to;
        at = next;
    }
    d->origin = nm_v3(start.x, start.y, start.z + number(b, e, "height"));
    if (flags & 0x10)
        return;
    nm_vec3 dir = nm_sub(look, start);
    const float deg = 180.0f / 3.14159265358979323846f;
    float flat = sqrtf(dir.x * dir.x + dir.y * dir.y);
    d->angles = zero;
    if (flat != 0.0f || dir.z != 0.0f)
        d->angles = nm_v3(flags & 1 ? 0.0f : -atan2f(dir.z, flat) * deg, flat != 0.0f ? atan2f(dir.y, dir.x) * deg : 0.0f, 0);
}

static void classify_brush(const nm_bsp *b, const nm_bsp_entity *e, cl_entity_def *d)
{
    const class_rule *r = NULL;
    for (size_t i = 0; i < sizeof g_rules / sizeof *g_rules && !r; i++)
        if (strcmp(g_rules[i].name, e->classname) == 0)
            r = &g_rules[i];
    int flags = integer(b, e, "spawnflags");
    if (!r || ((uint32_t)flags & r->off_flag))
        return;
    d->solid = (cl_solid)r->solid;
    d->walk_thru = r->walk;
    d->volume_contents = r->how & VOLUME;
    d->push = r->how & PUSH;
    d->translucent = integer(b, e, "rendermode") != 0;
    if (r->how & NO_ANGLES)
        d->angles = nm_v3(0, 0, 0);
    if ((r->how & SOLIDBSP_KEY) && integer(b, e, "solidbsp"))
        d->solid = CL_SOLID_BSP;

    const char *c = e->classname;
    if (strcmp(c, "func_brush") == 0 || strcmp(c, "func_monitor") == 0 || strcmp(c, "func_reflective_glass") == 0) {
        int solidity = integer(b, e, "Solidity");
        if (solidity == 1 || (solidity != 2 && integer(b, e, "StartDisabled")))
            d->solid = CL_SOLID_NONE;
        if (solidity == 0 && strcmp(c, "func_brush") == 0)
            d->walk_thru = NM_WALK_THRU_TOGGLE_BRUSHES;
    } else if (strcmp(c, "func_breakable") == 0) {
        d->walk_thru = NM_WALK_THRU_GROUND_NAMES;
        if (integer(b, e, "health") != 0 && !(flags & 1))
            d->walk_thru |= NM_WALK_THRU_BREAKABLES;
    } else if (strcmp(c, "func_lod") == 0) {
        if (integer(b, e, "Solid") != 0)
            d->solid = CL_SOLID_NONE;
    } else if (starts(c, "func_physbox")) {
        if (integer(b, e, "notsolid") != 0)
            d->solid = CL_SOLID_NONE;
    } else if (strcmp(c, "func_pushable") == 0) {
        if (flags & 0x80) {
            d->solid = CL_SOLID_BSP;
            d->push = true;
            d->angles = nm_v3(0, 0, 0);
        }
    } else if (starts(c, "func_door")) {
        place_door(b, e, flags, d);
    } else if (starts(c, "func_plat") || starts(c, "func_trackchange") || starts(c, "func_trackauto")) {
        place_plat(b, e, flags, d);
    } else if (strcmp(c, "func_tracktrain") == 0 || strcmp(c, "func_tanktrain") == 0) {
        if (flags & 0x80)
            d->solid = CL_SOLID_BSP;
        place_tracktrain(b, e, flags, d);
    }
}

static void classify_prop(const nm_bsp *b, const nm_bsp_entity *e, cl_entity_def *d)
{
    const char *c = e->classname;
    int flags = integer(b, e, "spawnflags");
    d->not_brush = true;
    d->translucent = integer(b, e, "rendermode") != 0;
    if (starts(c, "prop_door")) {
        d->solid = CL_SOLID_VPHYSICS;
        d->push = true;
        d->walk_thru = NM_WALK_THRU_PROP_DOORS;
        if (!strcmp(c, "prop_door") || !strcmp(c, "prop_door_rotating"))
            d->walk_thru |= NM_WALK_THRU_GROUND_NAMES;
    } else if (starts(c, "prop_dynamic") || strcmp(c, "dynamic_prop") == 0) {
        int solid = integer(b, e, "solid");
        d->push = true;
        if (solid && !(flags & 256))
            d->solid = solid == 6 ? CL_SOLID_VPHYSICS : solid == 2 ? CL_SOLID_BBOX : solid == 3 ? CL_SOLID_OBB : CL_SOLID_NONE;
    } else if (starts(c, "prop_physics") || strcmp(c, "physics_prop") == 0) {
        d->solid = CL_SOLID_VPHYSICS;
    }
}

void cl_entity_classify(const nm_bsp *b, const nm_bsp_entity *e, cl_entity_def *out)
{
    nm_vec3 zero = { 0, 0, 0 };
    *out = (cl_entity_def){ .origin = nm_bsp_vec(b, e, "origin", zero), .angles = nm_bsp_vec(b, e, "angles", zero) };
    if (e->model > 0 && (uint32_t)e->model < b->num_models)
        classify_brush(b, e, out);
    else if (starts(e->classname, "prop_") || strcmp(e->classname, "dynamic_prop") == 0 ||
             strcmp(e->classname, "physics_prop") == 0)
        classify_prop(b, e, out);
}
