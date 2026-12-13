/* The project's side of the engine-reader check.
 *   navtool checksum <base|tf|cs> in.nav   same line as engine_reader prints, computed from our parsed mesh
 *   navtool rewrite in.nav out.nav          read and write again with our code
 *   navtool synth <0|1|2> out.nav           a mesh with every field set (places, ladders, encounters, ...) */
#include "../../NAV/nav_util.h"
#include "nav_hash.h"
#include <stdio.h>

static void put_name(nav_hash *h, const char *s)
{ nav_hash_u32(h, (uint32_t)strlen(s)); for (; *s; s++) nav_hash_u32(h, (uint8_t)*s); }
static void put_vec(nav_hash *h, nm_vec3 v) { nav_hash_f32(h, v.x); nav_hash_f32(h, v.y); nav_hash_f32(h, v.z); }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void checksum(const nm_mesh *m, const char *mode)
{
    bool tf = !strcmp(mode, "tf"), cs = !strcmp(mode, "cs");
    nav_hash h; nav_hash_init(&h);
    uint32_t hiding = 0, conns = 0;
    nav_hash_u32(&h, m->version); nav_hash_u32(&h, m->subversion); nav_hash_u32(&h, m->analyzed);
    nav_hash_u32(&h, m->num_places);
    for (uint32_t i = 0; i < m->num_places; i++) put_name(&h, m->places[i]);
    nav_hash_u32(&h, m->has_unnamed_areas); nav_hash_u32(&h, m->num_areas);
    for (uint32_t i = 0; i < m->num_areas; i++) {
        const nm_area *a = &m->areas[i];
        uint32_t attr = a->attributes;
        if (tf) attr = a->custom_size == 4 ? le32(a->custom) : 0;           /* CTFNavArea::Load replaces the flags */
        nav_hash_u32(&h, a->id); nav_hash_u32(&h, attr); put_vec(&h, a->nw); put_vec(&h, a->se);
        nav_hash_f32(&h, a->ne_z); nav_hash_f32(&h, a->sw_z);
        for (int d = 0; d < NM_NUM_DIRS; d++) {
            uint32_t n = 0;
            for (uint32_t k = 0; k < a->connect[d].count; k++) n += a->connect[d].v[k] != a->id;   /* engine drops self */
            nav_hash_u32(&h, n); conns += n;
            for (uint32_t k = 0; k < a->connect[d].count; k++) if (a->connect[d].v[k] != a->id) nav_hash_u32(&h, a->connect[d].v[k]);
        }
        nav_hash_u32(&h, a->num_hiding); hiding += a->num_hiding;
        for (uint32_t k = 0; k < a->num_hiding; k++) {
            nav_hash_u32(&h, a->hiding[k].id); put_vec(&h, a->hiding[k].pos); nav_hash_u32(&h, a->hiding[k].flags);
        }
        nav_hash_u32(&h, a->num_encounters);
        for (uint32_t k = 0; k < a->num_encounters; k++) {
            const nm_encounter *e = &a->encounters[k];
            nav_hash_u32(&h, e->from_area); nav_hash_u32(&h, e->from_dir); nav_hash_u32(&h, e->to_area); nav_hash_u32(&h, e->to_dir);
            nav_hash_u32(&h, e->num_spots);
            for (uint32_t j = 0; j < e->num_spots; j++) { nav_hash_u32(&h, e->spots[j].spot_id); nav_hash_f32(&h, (float)e->spots[j].t / 255.0f); }
        }
        put_name(&h, a->place ? m->places[a->place - 1] : "");
        const nm_ids *lad[2] = { &a->ladders_up, &a->ladders_down };
        for (int d = 0; d < 2; d++) {
            uint32_t n = 0;                                                  /* the engine keeps one entry per ladder id */
            for (uint32_t k = 0; k < lad[d]->count; k++) {
                bool seen = false;
                for (uint32_t j = 0; j < k; j++) seen |= lad[d]->v[j] == lad[d]->v[k];
                n += !seen;
            }
            nav_hash_u32(&h, n);
            for (uint32_t k = 0; k < lad[d]->count; k++) {
                bool seen = false;
                for (uint32_t j = 0; j < k; j++) seen |= lad[d]->v[j] == lad[d]->v[k];
                if (!seen) nav_hash_u32(&h, nm_mesh_ladder(m, lad[d]->v[k]) ? lad[d]->v[k] : 0);
            }
        }
        nav_hash_f32(&h, a->occupy_time[0]); nav_hash_f32(&h, a->occupy_time[1]);
        for (int c = 0; c < NM_NUM_CORNERS; c++) nav_hash_f32(&h, a->light[c]);
        uint32_t nv = 0;
        for (uint32_t k = 0; k < a->num_visible; k++) nv += nm_mesh_area(m, a->visible[k].area) != NULL;
        nav_hash_u32(&h, nv);
        for (uint32_t k = 0; k < a->num_visible; k++)
            if (nm_mesh_area(m, a->visible[k].area)) { nav_hash_u32(&h, a->visible[k].area); nav_hash_u32(&h, a->visible[k].flags); }
        nav_hash_u32(&h, nm_mesh_area(m, a->inherit_visibility) ? a->inherit_visibility : 0);
        if (cs) {
            uint32_t n = a->custom_size ? a->custom[0] : 0;
            nav_hash_u32(&h, n);
            for (uint32_t k = 0; k < n; k++) {
                const uint8_t *p = a->custom + 1 + k * 14;
                nav_hash_u32(&h, le32(p)); nav_hash_u32(&h, le32(p + 4)); nav_hash_u32(&h, p[8]);
                nav_hash_u32(&h, le32(p + 9)); nav_hash_u32(&h, p[13]);
            }
        }
    }
    nav_hash_u32(&h, m->num_ladders);
    for (uint32_t i = 0; i < m->num_ladders; i++) {
        const nm_ladder *l = &m->ladders[i];
        nav_hash_u32(&h, l->id); nav_hash_f32(&h, l->width); put_vec(&h, l->top); put_vec(&h, l->bottom);
        nav_hash_f32(&h, l->length); nav_hash_u32(&h, l->dir);
        const uint32_t r[5] = { l->top_forward, l->top_left, l->top_right, l->top_behind, l->bottom_area };
        for (int k = 0; k < 5; k++) nav_hash_u32(&h, nm_mesh_area(m, r[k]) ? r[k] : 0);
    }
    printf("result=OK code=0 areas=%u ladders=%u places=%u hiding=%u connections=%u unread=%u overflow=0 checksum=%016llx\n",
           m->num_areas, m->num_ladders, m->num_places, hiding, conns, m->custom_post_size, (unsigned long long)h.h);
}

int main(int argc, char **argv)
{
    nm_ctx ctx = { .log = nav_log, .user = (void *)1 };
    nm_mesh *m = NULL;
    if (argc == 4 && !strcmp(argv[1], "checksum")) {
        if (nm_nav_load(&ctx, argv[3], &m) != NM_OK) { printf("result=OURS_REFUSED\n"); return 1; }
        checksum(m, argv[2]);
    } else if (argc == 4 && !strcmp(argv[1], "rewrite")) {
        if (nm_nav_load(&ctx, argv[2], &m) != NM_OK || nm_nav_save(&ctx, m, argv[3]) != NM_OK) return 1;
    } else if (argc == 4 && !strcmp(argv[1], "synth")) {
        m = make_mesh((uint32_t)atoi(argv[2]));
        if (nm_nav_save(&ctx, m, argv[3]) != NM_OK) return 1;
    } else { fprintf(stderr, "usage: see the header comment\n"); return 2; }
    nm_mesh_free(m);
    return 0;
}
