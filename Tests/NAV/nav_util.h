/* Shared helpers for the NAV tests: a mesh with every field set, deep comparison, byte builders, a quiet context. */
#ifndef NAV_UTIL_H
#define NAV_UTIL_H
#include "navmaker/nm_navfile.h"
#include "nm_test.h"
#include <stdlib.h>
#include <string.h>

static int nav_log_count;
__attribute__((unused)) static void nav_log(void *user, nm_level level, const char *msg)
{
    nav_log_count++;
    if (user)
        puts(msg);
}
__attribute__((unused)) static nm_ctx nav_quiet = {.log = nav_log};

__attribute__((unused)) static bool ids_equal(const nm_ids *a, const nm_ids *b)
{
    return a->count == b->count && (!a->count || !memcmp(a->v, b->v, a->count * 4u));
}

__attribute__((unused)) static bool mesh_equal(const nm_mesh *a, const nm_mesh *b)
{
    if (a->version != b->version || a->subversion != b->subversion || a->bsp_size != b->bsp_size ||
        a->analyzed != b->analyzed || a->num_places != b->num_places || a->has_unnamed_areas != b->has_unnamed_areas ||
        a->num_areas != b->num_areas || a->num_ladders != b->num_ladders ||
        a->custom_pre_size != b->custom_pre_size || a->custom_post_size != b->custom_post_size)
        return false;
    for (uint32_t i = 0; i < a->num_places; i++)
        if (strcmp(a->places[i], b->places[i]))
            return false;
    if (a->custom_post_size && memcmp(a->custom_post, b->custom_post, a->custom_post_size))
        return false;
    for (uint32_t i = 0; i < a->num_ladders; i++)
        if (memcmp(&a->ladders[i], &b->ladders[i], sizeof(nm_ladder)))
            return false;
    for (uint32_t i = 0; i < a->num_areas; i++)
    {
        const nm_area *x = &a->areas[i], *y = &b->areas[i];
        if (x->id != y->id || x->attributes != y->attributes || memcmp(&x->nw, &y->nw, 12) || memcmp(&x->se, &y->se, 12) ||
            x->ne_z != y->ne_z || x->sw_z != y->sw_z || x->place != y->place || x->num_hiding != y->num_hiding ||
            x->num_encounters != y->num_encounters || x->num_visible != y->num_visible ||
            x->inherit_visibility != y->inherit_visibility || x->custom_size != y->custom_size ||
            memcmp(x->occupy_time, y->occupy_time, sizeof x->occupy_time) || memcmp(x->light, y->light, sizeof x->light) ||
            !ids_equal(&x->ladders_up, &y->ladders_up) || !ids_equal(&x->ladders_down, &y->ladders_down))
            return false;
        for (int d = 0; d < NM_NUM_DIRS; d++)
            if (!ids_equal(&x->connect[d], &y->connect[d]))
                return false;
        for (uint32_t h = 0; h < x->num_hiding; h++) /* field by field: the structs have padding */
            if (x->hiding[h].id != y->hiding[h].id || memcmp(&x->hiding[h].pos, &y->hiding[h].pos, 12) ||
                x->hiding[h].flags != y->hiding[h].flags)
                return false;
        for (uint32_t v = 0; v < x->num_visible; v++)
            if (x->visible[v].area != y->visible[v].area || x->visible[v].flags != y->visible[v].flags)
                return false;
        if (x->custom_size && memcmp(x->custom, y->custom, x->custom_size))
            return false;
        for (uint32_t e = 0; e < x->num_encounters; e++)
        {
            const nm_encounter *p = &x->encounters[e], *q = &y->encounters[e];
            if (p->from_area != q->from_area || p->from_dir != q->from_dir || p->to_area != q->to_area ||
                p->to_dir != q->to_dir || p->num_spots != q->num_spots)
                return false;
            for (uint32_t k = 0; k < p->num_spots; k++)
                if (p->spots[k].spot_id != q->spots[k].spot_id || p->spots[k].t != q->spots[k].t)
                    return false;
        }
    }
    return true;
}

__attribute__((unused)) static void add_id(nm_ids *s, uint32_t id) { nm_ids_add(s, id); }

/* Four areas, two ladders, two places, hiding spots, an encounter, visibility, inheritance, custom bytes.
 * sub: 0 none, 1 CS:S approach blocks, 2 TF2 attribute word. */
__attribute__((unused)) static nm_mesh *make_mesh(uint32_t sub)
{
    nm_mesh *m = nm_mesh_create();
    m->version = 16;
    m->subversion = sub;
    m->bsp_size = 123456;
    m->analyzed = true;
    m->has_unnamed_areas = true;
    m->num_places = 2;
    m->places = calloc(2, sizeof *m->places);
    m->places[0] = strdup("BombsiteA");
    m->places[1] = strdup("Mid");
    const uint32_t ids[4] = {10, 20, 30, 40};
    for (int i = 0; i < 4; i++)
    {
        nm_area *a = nm_mesh_add_area(m, ids[i]);
        float o = (float)i * 64.0f;
        a->attributes = 0x12345678u + i;
        a->nw = nm_v3(o, 0, 10.5f + i);
        a->se = nm_v3(o + 64, 64, 12.25f - i);
        a->ne_z = 11.0f + i;
        a->sw_z = 9.5f - i;
        a->place = (uint16_t)(i % 3);
        a->occupy_time[0] = 1.5f + i;
        a->occupy_time[1] = 2.5f;
        for (int c = 0; c < 4; c++)
            a->light[c] = 0.25f * (c + i);
        if (sub == 2)
        {
            a->custom_size = 4;
            a->custom = malloc(4);
            memcpy(a->custom, &(uint32_t){0xA0000000u + i}, 4);
        }
        if (sub == 1)
        {
            a->custom_size = 1 + 14u * (i % 3);
            a->custom = calloc(1, a->custom_size);
            a->custom[0] = (uint8_t)(i % 3);
            for (uint32_t b = 1; b < a->custom_size; b++)
                a->custom[b] = (uint8_t)(b * 7 + i);
        }
    }
    add_id(&m->areas[0].connect[NM_EAST], 20);
    add_id(&m->areas[0].connect[NM_EAST], 30);
    add_id(&m->areas[0].connect[NM_SOUTH], 40);
    add_id(&m->areas[1].connect[NM_WEST], 10);
    add_id(&m->areas[2].connect[NM_NORTH], 40);
    add_id(&m->areas[3].connect[NM_WEST], 30);
    nm_area *a = &m->areas[0];
    a->num_hiding = 2;
    a->hiding = calloc(2, sizeof *a->hiding);
    a->hiding[0] = (nm_hiding_spot){100, nm_v3(1, 2, 3), 1};
    a->hiding[1] = (nm_hiding_spot){101, nm_v3(4, 5, 6), 9};
    m->areas[2].num_hiding = 1;
    m->areas[2].hiding = calloc(1, sizeof(nm_hiding_spot));
    m->areas[2].hiding[0] = (nm_hiding_spot){102, nm_v3(-7, 8, 9), 2};
    a->num_encounters = 2;
    a->encounters = calloc(2, sizeof *a->encounters);
    a->encounters[0] = (nm_encounter){10, NM_EAST, 20, NM_WEST, calloc(3, sizeof(nm_encounter_spot)), 3};
    a->encounters[0].spots[0] = (nm_encounter_spot){100, 7};
    a->encounters[0].spots[1] = (nm_encounter_spot){102, 200};
    a->encounters[0].spots[2] = (nm_encounter_spot){101, 255};
    a->encounters[1] = (nm_encounter){30, NM_NORTH, 40, NM_SOUTH, NULL, 0};
    add_id(&a->ladders_up, 5);
    add_id(&m->areas[1].ladders_down, 5);
    add_id(&m->areas[1].ladders_down, 6);
    add_id(&m->areas[2].ladders_up, 6);
    m->areas[3].num_visible = 3;
    m->areas[3].visible = calloc(3, sizeof(nm_visible));
    m->areas[3].visible[0] = (nm_visible){10, 1};
    m->areas[3].visible[1] = (nm_visible){20, 2};
    m->areas[3].visible[2] = (nm_visible){30, 0};
    m->areas[3].inherit_visibility = 10;
    m->areas[0].num_visible = 2;
    m->areas[0].visible = calloc(2, sizeof(nm_visible));
    m->areas[0].visible[0] = (nm_visible){20, 3};
    m->areas[0].visible[1] = (nm_visible){40, 1};
    nm_ladder *l = nm_mesh_add_ladder(m, 5);
    *l = (nm_ladder){5, 16.0f, nm_v3(1, 2, 90), nm_v3(1, 2, 10), 80.0f, NM_NORTH, 10, 20, 0, 30, 40};
    l = nm_mesh_add_ladder(m, 6);
    *l = (nm_ladder){6, 22.5f, nm_v3(5, 6, 70), nm_v3(5, 6, 0), 70.0f, NM_WEST, 0, 0, 0, 0, 20};
    m->custom_post_size = 3;
    m->custom_post = malloc(3);
    memcpy(m->custom_post, "\x01\x02\x03", 3);
    nm_mesh_reindex(m);
    return m;
}

/* Little-endian byte builder for hand-made files. */
typedef struct
{
    uint8_t b[1 << 16];
    size_t n;
} bytes;
__attribute__((unused)) static void B8(bytes *s, uint32_t v) { s->b[s->n++] = (uint8_t)v; }
__attribute__((unused)) static void B16(bytes *s, uint32_t v)
{
    B8(s, v);
    B8(s, v >> 8);
}
__attribute__((unused)) static void B32(bytes *s, uint32_t v)
{
    B16(s, v);
    B16(s, v >> 16);
}
__attribute__((unused)) static void BF(bytes *s, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    B32(s, u);
}
__attribute__((unused)) static void BV(bytes *s, float x, float y, float z)
{
    BF(s, x);
    BF(s, y);
    BF(s, z);
}
#endif
