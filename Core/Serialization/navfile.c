/* NAV reader and writer. Byte layout follows source-sdk-2013 nav_file.cpp (CNavMesh::Save/Load,
 * CNavArea::Save/Load, PlaceDirectory), nav_ladder.cpp (CNavLadder::Save/Load), nav_mesh.cpp (HidingSpot) and the
 * per-game areas: tf/nav_mesh/tf_nav_area.cpp (sub-version 2) and hl2_src-2018 cstrike/cs_nav_area.cpp (1).
 * Specification and measurements: EngineResearch/Documentation/nav-format.md. */
#include "navmaker/nm_navfile.h"
#include <stdlib.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define NAV_MAGIC 0xFEEDFACEu
#define NAV_VERSION 16
#define MAX_APPROACH 16                  /* CCSNavArea::MAX_APPROACH_AREAS */
#define APPROACH_BYTES 14                /* here u32, prev u32, how u8, next u32, how u8 */
#define MAX_PLACE_NAME 256               /* PlaceDirectory::Load reads at most this many bytes of a name */

static const nm_game_format formats[NM_NUM_GAMES] = {
    { "gmod",  "Garry's Mod",         16, 0 },
    { "tf2",   "Team Fortress 2",     16, 2 },
    { "css",   "Counter-Strike: Source", 16, 1 },
    { "hl2mp", "Half-Life 2: Deathmatch", 16, 0 },
};

const nm_game_format *nm_game_format_of(nm_game g)
{ return (unsigned)g < NM_NUM_GAMES ? &formats[g] : NULL; }

bool nm_game_from_id(const char *id, nm_game *out)
{
    for (int i = 0; id && i < NM_NUM_GAMES; i++)
        if (!strcmp(id, formats[i].id)) { *out = (nm_game)i; return true; }
    return false;
}

/* ================================ reading ================================ */

typedef struct { const uint8_t *p; size_t size, pos; bool err; } rd;

static size_t rd_left(const rd *r) { return r->size - r->pos; }
static bool rd_need(rd *r, size_t n) { if (n > rd_left(r)) r->err = true; return !r->err; }
static uint8_t rd_u8(rd *r) { return rd_need(r, 1) ? r->p[r->pos++] : 0; }
static uint16_t rd_u16(rd *r)
{
    if (!rd_need(r, 2)) return 0;
    uint16_t v = (uint16_t)(r->p[r->pos] | r->p[r->pos + 1] << 8);
    r->pos += 2;
    return v;
}
static uint32_t rd_u32(rd *r)
{
    if (!rd_need(r, 4)) return 0;
    const uint8_t *b = r->p + r->pos;
    r->pos += 4;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static float rd_f32(rd *r) { uint32_t u = rd_u32(r); float f; memcpy(&f, &u, 4); return f; }
static nm_vec3 rd_vec(rd *r) { float x = rd_f32(r), y = rd_f32(r), z = rd_f32(r); return nm_v3(x, y, z); }
/* A count is believable only if that many records of at least `min` bytes still fit. */
static bool rd_count_ok(rd *r, uint32_t count, size_t min)
{
    if ((uint64_t)count * min > rd_left(r)) r->err = true;
    return !r->err;
}

typedef enum { LAYOUT_NONE, LAYOUT_TF, LAYOUT_CS } layout;

static bool rd_ids(rd *r, nm_ids *s)
{
    uint32_t n = rd_u32(r);
    if (!rd_count_ok(r, n, 4)) return false;
    if (!n) return true;
    s->v = malloc((size_t)n * 4);
    if (!s->v) { r->err = true; return false; }
    s->cap = n;
    for (uint32_t i = 0; i < n; i++) s->v[s->count++] = rd_u32(r);
    return !r->err;
}

static bool rd_dir_ok(const rd *r, uint32_t d) { return d < NM_NUM_DIRS; }

/* Reads one area, nm_area fields already zeroed and owned by the mesh (freed with it on failure). */
static bool rd_area(rd *r, nm_area *a, uint32_t ver, layout lay)
{
    a->attributes = ver <= 8 ? rd_u8(r) : ver < 13 ? rd_u16(r) : rd_u32(r);
    a->nw = rd_vec(r); a->se = rd_vec(r);
    a->ne_z = rd_f32(r); a->sw_z = rd_f32(r);
    for (int d = 0; d < NM_NUM_DIRS; d++) if (!rd_ids(r, &a->connect[d])) return false;

    uint32_t n = rd_u8(r);
    if (!rd_count_ok(r, n, 17)) return false;
    if (n) {
        a->hiding = calloc(n, sizeof *a->hiding);
        if (!a->hiding) return r->err = true, false;
        a->num_hiding = n;
        for (uint32_t i = 0; i < n; i++) {
            a->hiding[i].id = rd_u32(r); a->hiding[i].pos = rd_vec(r); a->hiding[i].flags = rd_u8(r);
        }
    }
    if (ver < 15) {                                       /* approach areas: eaten by the engine */
        uint32_t k = rd_u8(r);
        if (!rd_count_ok(r, k, APPROACH_BYTES)) return false;
        r->pos += (size_t)k * APPROACH_BYTES;
    }
    n = rd_u32(r);
    if (!rd_count_ok(r, n, 11)) return false;
    if (n) {
        a->encounters = calloc(n, sizeof *a->encounters);
        if (!a->encounters) return r->err = true, false;
        a->num_encounters = n;
        for (uint32_t i = 0; i < n; i++) {
            nm_encounter *e = &a->encounters[i];
            e->from_area = rd_u32(r); e->from_dir = rd_u8(r); e->to_area = rd_u32(r); e->to_dir = rd_u8(r);
            if (!rd_dir_ok(r, e->from_dir) || !rd_dir_ok(r, e->to_dir)) return r->err = true, false;
            uint32_t s = rd_u8(r);
            if (!rd_count_ok(r, s, 5)) return false;
            if (s) {
                e->spots = calloc(s, sizeof *e->spots);
                if (!e->spots) return r->err = true, false;
                e->num_spots = s;
                for (uint32_t j = 0; j < s; j++) { e->spots[j].spot_id = rd_u32(r); e->spots[j].t = rd_u8(r); }
            }
        }
    }
    a->place = rd_u16(r);
    if (ver >= 7 && (!rd_ids(r, &a->ladders_up) || !rd_ids(r, &a->ladders_down))) return false;
    if (ver >= 8) { a->occupy_time[0] = rd_f32(r); a->occupy_time[1] = rd_f32(r); }
    if (ver >= 11) for (int c = 0; c < NM_NUM_CORNERS; c++) a->light[c] = rd_f32(r);
    if (ver >= 16) {
        n = rd_u32(r);
        if (!rd_count_ok(r, n, 5)) return false;
        if (n) {
            a->visible = calloc(n, sizeof *a->visible);
            if (!a->visible) return r->err = true, false;
            a->num_visible = n;
            for (uint32_t i = 0; i < n; i++) { a->visible[i].area = rd_u32(r); a->visible[i].flags = rd_u8(r); }
        }
        a->inherit_visibility = rd_u32(r);
    }
    if (lay == LAYOUT_TF) a->custom_size = 4;
    else if (lay == LAYOUT_CS) {
        if (!rd_need(r, 1)) return false;
        uint32_t k = r->p[r->pos];
        if (k > MAX_APPROACH) return r->err = true, false;
        a->custom_size = 1 + k * APPROACH_BYTES;
    }
    if (a->custom_size) {
        if (!rd_need(r, a->custom_size)) return false;
        a->custom = malloc(a->custom_size);
        if (!a->custom) return r->err = true, false;
        memcpy(a->custom, r->p + r->pos, a->custom_size);
        r->pos += a->custom_size;
    }
    return !r->err;
}

static bool rd_places(rd *r, nm_mesh *m)
{
    uint32_t n = rd_u16(r);
    if (!rd_count_ok(r, n, 3)) return false;
    if (n) {
        m->places = calloc(n, sizeof *m->places);
        if (!m->places) return r->err = true, false;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = rd_u16(r);
        if (len < 1 || len > MAX_PLACE_NAME || !rd_need(r, len)) return r->err = true, false;
        const uint8_t *s = r->p + r->pos;
        if (s[len - 1] != 0 || memchr(s, 0, len - 1)) return r->err = true, false;
        m->places[i] = malloc(len);
        if (!m->places[i]) return r->err = true, false;
        memcpy(m->places[i], s, len);
        m->num_places = i + 1;
        r->pos += len;
    }
    if (m->version > 11) m->has_unnamed_areas = rd_u8(r) != 0;
    return !r->err;
}

static bool rd_ladder(rd *r, nm_ladder *l, uint32_t ver)
{
    l->width = rd_f32(r); l->top = rd_vec(r); l->bottom = rd_vec(r);
    l->length = rd_f32(r); l->dir = rd_u32(r);
    if (l->dir >= NM_NUM_DIRS) return r->err = true, false;
    if (ver == 6) rd_u8(r);                               /* "dangling" flag, version 6 only; not kept */
    l->top_forward = rd_u32(r); l->top_left = rd_u32(r); l->top_right = rd_u32(r);
    l->top_behind = rd_u32(r); l->bottom_area = rd_u32(r);
    return !r->err;
}

static size_t min_area_bytes(uint32_t ver, layout lay)
{
    size_t n = 4 + (ver <= 8 ? 1 : ver < 13 ? 2 : 4) + 24 + 8 + 16 + 1 + 4 + 2;
    if (ver < 15) n += 1;
    if (ver >= 7) n += 8;
    if (ver >= 8) n += 8;
    if (ver >= 11) n += 16;
    if (ver >= 16) n += 8;
    return n + (lay == LAYOUT_TF ? 4 : lay == LAYOUT_CS ? 1 : 0);
}

/* One attempt with one custom-data layout. */
static nm_status parse(nm_ctx *ctx, const uint8_t *data, size_t size, layout lay, nm_mesh **out)
{
    rd r = { data, size, 0, false };
    nm_mesh *m = nm_mesh_create();
    if (!m) return NM_ERR_MEMORY;
    nm_status st = NM_ERR_FORMAT;
    const char *why = "truncated or inconsistent data";

    if (rd_u32(&r) != NAV_MAGIC) { why = "not a NAV file (bad magic number)"; goto fail; }
    m->version = rd_u32(&r);
    if (r.err) goto fail;
    if (m->version < 5 || m->version > NAV_VERSION) {
        st = NM_ERR_VERSION; why = "unsupported NAV version (5 to 16 are read)"; goto fail;
    }
    if (m->version >= 10) m->subversion = rd_u32(&r);
    m->bsp_size = rd_u32(&r);
    if (m->version >= 14) m->analyzed = rd_u8(&r) != 0;
    if (!rd_places(&r, m)) goto fail;

    uint32_t n = rd_u32(&r);
    if (r.err) goto fail;
    if (n == 0) { why = "no areas (the engine rejects this file)"; goto fail; }
    if (!rd_count_ok(&r, n, min_area_bytes(m->version, lay))) goto fail;
    for (uint32_t i = 0; i < n; i++) {
        nm_area *a = nm_mesh_add_area(m, rd_u32(&r));
        if (!a) { st = NM_ERR_MEMORY; goto fail; }
        if (!rd_area(&r, a, m->version, lay)) { why = "bad area record"; goto fail; }
        if (a->place > m->num_places) { why = "area place index beyond the place directory"; goto fail; }
    }
    if (m->version >= 6) {
        n = rd_u32(&r);
        if (!rd_count_ok(&r, n, 60)) goto fail;
        for (uint32_t i = 0; i < n; i++) {
            nm_ladder *l = nm_mesh_add_ladder(m, rd_u32(&r));
            if (!l) { st = NM_ERR_MEMORY; goto fail; }
            if (!rd_ladder(&r, l, m->version)) { why = "bad ladder record"; goto fail; }
        }
    }
    if (rd_left(&r)) {                                    /* the engine stops reading here */
        m->custom_post = malloc(rd_left(&r));
        if (!m->custom_post) { st = NM_ERR_MEMORY; goto fail; }
        m->custom_post_size = (uint32_t)rd_left(&r);
        memcpy(m->custom_post, data + r.pos, m->custom_post_size);
    }
    if (nm_mesh_reindex(m) == NM_ERR_MEMORY) { st = NM_ERR_MEMORY; goto fail; }
    *out = m;
    return NM_OK;
fail:
    if (r.err && st == NM_ERR_FORMAT && why[0] == 't') why = "file ends early or a count exceeds the file";
    nm_log(ctx, NM_ERROR, "NAV read failed at byte %zu: %s", r.pos, why);
    nm_mesh_free(m);
    return st;
}

nm_status nm_nav_read(nm_ctx *ctx, const void *data, size_t size, nm_mesh **out)
{
    if (!data || !out) return NM_ERR_ARGUMENT;
    *out = NULL;
    const uint8_t *p = data;
    if (size < 12) { nm_log(ctx, NM_ERROR, "NAV read failed: file too small"); return NM_ERR_FORMAT; }
    uint32_t ver = p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24;
    uint32_t sub = ver >= 10 ? (p[8] | p[9] << 8 | p[10] << 16 | (uint32_t)p[11] << 24) : 0;
    if (ver < 5 || ver > NAV_VERSION) return parse(ctx, p, size, LAYOUT_NONE, out);
    if (sub == 0 || (sub == 1 && ver < 15)) return parse(ctx, p, size, LAYOUT_NONE, out);
    if (sub == 2) return parse(ctx, p, size, LAYOUT_TF, out);
    if (sub == 1) {
        /* Counter-Strike: Source (approach block) and an old TF sub-version (no data) share the number:
         * take the layout that explains the file exactly, the CS one when both fit. */
        nm_mesh *cs = NULL, *none = NULL;
        bool cs_ok = parse(NULL, p, size, LAYOUT_CS, &cs) == NM_OK;
        if (cs_ok && !cs->custom_post_size) { *out = cs; return NM_OK; }
        nm_status st = parse(cs_ok ? NULL : ctx, p, size, LAYOUT_NONE, &none);
        if (st == NM_OK && (!none->custom_post_size || !cs_ok)) { nm_mesh_free(cs); *out = none; return NM_OK; }
        nm_mesh_free(none);
        if (cs_ok) { *out = cs; return NM_OK; }
        return st;
    }
    nm_log(ctx, NM_ERROR, "NAV read failed: unknown sub-version %u (known: 0, 1 = CS:S, 2 = TF2)", sub);
    return NM_ERR_VERSION;
}

nm_status nm_nav_load(nm_ctx *ctx, const char *path, nm_mesh **out)
{
    uint8_t *data; size_t size;
    nm_status st = nm_read_file(path, &data, &size);
    if (st != NM_OK) { nm_log(ctx, NM_ERROR, "cannot read %s", path); return st; }
    st = nm_nav_read(ctx, data, size, out);
    free(data);
    return st;
}

/* ================================ writing ================================ */

typedef struct { uint8_t *p; size_t n, cap; bool oom; } wr;

static void wr_put(wr *w, const void *src, size_t n)
{
    if (w->oom) return;
    if (w->n + n > w->cap) {
        size_t cap = w->cap ? w->cap : 4096;
        while (cap < w->n + n) cap *= 2;
        uint8_t *p = realloc(w->p, cap);
        if (!p) { w->oom = true; return; }
        w->p = p; w->cap = cap;
    }
    if (n) memcpy(w->p + w->n, src, n);
    w->n += n;
}
static void wr_u8(wr *w, uint8_t v) { wr_put(w, &v, 1); }
static void wr_u16(wr *w, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; wr_put(w, b, 2); }
static void wr_u32(wr *w, uint32_t v)
{ uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; wr_put(w, b, 4); }
static void wr_f32(wr *w, float f) { uint32_t u; memcpy(&u, &f, 4); wr_u32(w, u); }
static void wr_vec(wr *w, nm_vec3 v) { wr_f32(w, v.x); wr_f32(w, v.y); wr_f32(w, v.z); }
static void wr_ids(wr *w, const nm_ids *s)
{ wr_u32(w, s->count); for (uint32_t i = 0; i < s->count; i++) wr_u32(w, s->v[i]); }

static void wr_area(wr *w, const nm_area *a)
{
    wr_u32(w, a->id); wr_u32(w, a->attributes); wr_vec(w, a->nw); wr_vec(w, a->se);
    wr_f32(w, a->ne_z); wr_f32(w, a->sw_z);
    for (int d = 0; d < NM_NUM_DIRS; d++) wr_ids(w, &a->connect[d]);
    wr_u8(w, (uint8_t)a->num_hiding);
    for (uint32_t i = 0; i < a->num_hiding; i++) {
        wr_u32(w, a->hiding[i].id); wr_vec(w, a->hiding[i].pos); wr_u8(w, a->hiding[i].flags);
    }
    wr_u32(w, a->num_encounters);
    for (uint32_t i = 0; i < a->num_encounters; i++) {
        const nm_encounter *e = &a->encounters[i];
        wr_u32(w, e->from_area); wr_u8(w, e->from_dir); wr_u32(w, e->to_area); wr_u8(w, e->to_dir);
        wr_u8(w, (uint8_t)e->num_spots);
        for (uint32_t j = 0; j < e->num_spots; j++) { wr_u32(w, e->spots[j].spot_id); wr_u8(w, e->spots[j].t); }
    }
    wr_u16(w, a->place);
    wr_ids(w, &a->ladders_up); wr_ids(w, &a->ladders_down);
    wr_f32(w, a->occupy_time[0]); wr_f32(w, a->occupy_time[1]);
    for (int c = 0; c < NM_NUM_CORNERS; c++) wr_f32(w, a->light[c]);
    wr_u32(w, a->num_visible);
    for (uint32_t i = 0; i < a->num_visible; i++) { wr_u32(w, a->visible[i].area); wr_u8(w, a->visible[i].flags); }
    wr_u32(w, a->inherit_visibility);
    wr_put(w, a->custom, a->custom_size);
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}
static bool has(const uint32_t *v, size_t n, uint32_t id) { return n && bsearch(&id, v, n, 4, cmp_u32); }

typedef struct { nm_ctx *ctx; bool ok; int shown; } chk;

static void bad(chk *c, const char *fmt, ...) __attribute__((format(gnu_printf, 2, 3)));
static void bad(chk *c, const char *fmt, ...)
{
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    c->ok = false;
    if (c->shown++ < 20) nm_log(c->ctx, NM_ERROR, "NAV write refused: %s", msg);
    else if (c->shown == 21) nm_log(c->ctx, NM_ERROR, "NAV write refused: more problems not listed");
}

/* Sorted copy of an ID list; reports duplicates and zero as errors. NULL on memory failure. */
static uint32_t *sorted_ids(chk *c, uint32_t count, const uint32_t *(*get)(const void *, uint32_t),
                            const void *src)
{
    uint32_t *v = malloc((size_t)(count + 1) * 4);
    if (!v) { c->ok = false; return NULL; }
    for (uint32_t i = 0; i < count; i++) v[i] = *get(src, i);
    qsort(v, count, 4, cmp_u32);
    for (uint32_t i = 0; i < count; i++) {
        if (v[i] == 0) { bad(c, "ID 0 means none and cannot name an area or ladder"); break; }
        if (i && v[i] == v[i - 1]) { bad(c, "duplicate area or ladder ID %u", v[i]); break; }
    }
    return v;
}
static const uint32_t *get_area_id(const void *s, uint32_t i) { return &((const nm_area *)s)[i].id; }
static const uint32_t *get_ladder_id(const void *s, uint32_t i) { return &((const nm_ladder *)s)[i].id; }

static bool finite3(nm_vec3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }

static void check_area(chk *c, const nm_mesh *m, const nm_area *a, const uint32_t *aid, const uint32_t *lid,
                       const uint32_t *hid, size_t nhid, uint32_t sub)
{
    uint32_t id = a->id;
    if (!finite3(a->nw) || !finite3(a->se) || !isfinite(a->ne_z) || !isfinite(a->sw_z))
        bad(c, "area %u has a non-finite corner", id);
    if (a->place > m->num_places) bad(c, "area %u: place index %u is not in the place directory", id, a->place);
    for (int d = 0; d < NM_NUM_DIRS; d++)
        for (uint32_t i = 0; i < a->connect[d].count; i++) {
            uint32_t t = a->connect[d].v[i];
            if (t == id) bad(c, "area %u connects to itself (the engine drops it)", id);
            else if (!has(aid, m->num_areas, t)) bad(c, "area %u connects to missing area %u", id, t);
        }
    if (a->num_hiding > 255) bad(c, "area %u: %u hiding spots, the file holds 255", id, a->num_hiding);
    for (uint32_t i = 0; i < a->num_encounters; i++) {
        const nm_encounter *e = &a->encounters[i];
        if (!has(aid, m->num_areas, e->from_area)) bad(c, "area %u: encounter from missing area %u", id, e->from_area);
        if (!has(aid, m->num_areas, e->to_area)) bad(c, "area %u: encounter to missing area %u", id, e->to_area);
        if (e->from_dir >= NM_NUM_DIRS || e->to_dir >= NM_NUM_DIRS) bad(c, "area %u: encounter direction out of range", id);
        if (e->num_spots > 255) bad(c, "area %u: an encounter has %u spots, the file holds 255", id, e->num_spots);
        for (uint32_t j = 0; j < e->num_spots; j++)
            if (!has(hid, nhid, e->spots[j].spot_id))
                bad(c, "area %u: encounter uses missing hiding spot %u", id, e->spots[j].spot_id);
    }
    const nm_ids *lad[2] = { &a->ladders_up, &a->ladders_down };
    for (int k = 0; k < 2; k++)
        for (uint32_t i = 0; i < lad[k]->count; i++) {
            if (!has(lid, m->num_ladders, lad[k]->v[i])) bad(c, "area %u uses missing ladder %u", id, lad[k]->v[i]);
            for (uint32_t j = 0; j < i; j++)
                if (lad[k]->v[j] == lad[k]->v[i]) bad(c, "area %u lists ladder %u twice (the engine merges them)", id, lad[k]->v[i]);
        }
    for (uint32_t i = 0; i < a->num_visible; i++)
        if (!has(aid, m->num_areas, a->visible[i].area)) bad(c, "area %u: visibility of missing area %u", id, a->visible[i].area);
    if (a->inherit_visibility && (a->inherit_visibility == id || !has(aid, m->num_areas, a->inherit_visibility)))
        bad(c, "area %u inherits visibility from itself or a missing area %u", id, a->inherit_visibility);
    uint32_t want = sub == 2 ? 4 : 0;
    if (sub == 1) {
        want = a->custom_size;
        if (!a->custom_size || a->custom[0] > MAX_APPROACH || a->custom_size != 1u + a->custom[0] * APPROACH_BYTES)
            bad(c, "area %u: CS:S data is not a valid approach block", id);
    }
    if (a->custom_size != want) bad(c, "area %u: custom data is not what the sub-version needs (%u bytes)", id, a->custom_size);
}

static bool validate(nm_ctx *ctx, const nm_mesh *m)
{
    chk c = { ctx, true, 0 };
    if (m->version != NAV_VERSION) {
        nm_log(ctx, NM_ERROR, "NAV write refused: only version 16 is written (mesh says %u); use nm_nav_retarget", m->version);
        return false;
    }
    if (m->subversion > 2) { bad(&c, "unknown sub-version %u", m->subversion); return false; }
    if (!m->num_areas) { bad(&c, "a NAV needs at least one area (the engine rejects an empty one)"); return false; }
    if (m->custom_pre_size) bad(&c, "mesh-level data before the areas is not known for any game");
    if (m->num_places > 65535) bad(&c, "%u places, the directory holds 65535", m->num_places);
    for (uint32_t i = 0; i < m->num_places; i++)
        if (!m->places[i][0] || strlen(m->places[i]) + 1 > MAX_PLACE_NAME)
            bad(&c, "place %u has an empty name or one over 255 characters", i + 1);

    uint32_t *aid = sorted_ids(&c, m->num_areas, get_area_id, m->areas);
    uint32_t *lid = sorted_ids(&c, m->num_ladders, get_ladder_id, m->ladders);
    size_t nhid = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) nhid += m->areas[i].num_hiding;
    uint32_t *hid = malloc((nhid + 1) * 4);
    if (!aid || !lid || !hid) { free(aid); free(lid); free(hid); return false; }
    for (uint32_t i = 0, k = 0; i < m->num_areas; i++)
        for (uint32_t h = 0; h < m->areas[i].num_hiding; h++) hid[k++] = m->areas[i].hiding[h].id;
    qsort(hid, nhid, 4, cmp_u32);
    for (size_t i = 1; i < nhid; i++)
        if (hid[i] == hid[i - 1]) { bad(&c, "duplicate hiding spot ID %u", hid[i]); break; }

    for (uint32_t i = 0; i < m->num_areas && c.ok; i++) check_area(&c, m, &m->areas[i], aid, lid, hid, nhid, m->subversion);
    for (uint32_t i = 0; i < m->num_ladders && c.ok; i++) {
        const nm_ladder *l = &m->ladders[i];
        const uint32_t ref[5] = { l->top_forward, l->top_left, l->top_right, l->top_behind, l->bottom_area };
        if (l->dir >= NM_NUM_DIRS) bad(&c, "ladder %u: direction %u out of range", l->id, l->dir);
        for (int k = 0; k < 5; k++)
            if (ref[k] && !has(aid, m->num_areas, ref[k])) bad(&c, "ladder %u refers to missing area %u", l->id, ref[k]);
    }
    free(aid); free(lid); free(hid);
    return c.ok;
}

nm_status nm_nav_write(nm_ctx *ctx, const nm_mesh *m, void **data, size_t *size)
{
    if (!m || !data || !size) return NM_ERR_ARGUMENT;
    *data = NULL; *size = 0;
    if (!validate(ctx, m)) return NM_ERR_FORMAT;
    wr w = { 0 };
    wr_u32(&w, NAV_MAGIC); wr_u32(&w, NAV_VERSION); wr_u32(&w, m->subversion); wr_u32(&w, m->bsp_size);
    wr_u8(&w, m->analyzed);
    wr_u16(&w, (uint16_t)m->num_places);
    for (uint32_t i = 0; i < m->num_places; i++) {
        size_t len = strlen(m->places[i]) + 1;
        wr_u16(&w, (uint16_t)len); wr_put(&w, m->places[i], len);
    }
    wr_u8(&w, m->has_unnamed_areas);
    wr_u32(&w, m->num_areas);
    for (uint32_t i = 0; i < m->num_areas; i++) wr_area(&w, &m->areas[i]);
    wr_u32(&w, m->num_ladders);
    for (uint32_t i = 0; i < m->num_ladders; i++) {
        const nm_ladder *l = &m->ladders[i];
        wr_u32(&w, l->id); wr_f32(&w, l->width); wr_vec(&w, l->top); wr_vec(&w, l->bottom); wr_f32(&w, l->length);
        wr_u32(&w, l->dir); wr_u32(&w, l->top_forward); wr_u32(&w, l->top_left); wr_u32(&w, l->top_right);
        wr_u32(&w, l->top_behind); wr_u32(&w, l->bottom_area);
    }
    wr_put(&w, m->custom_post, m->custom_post_size);
    if (w.oom) { free(w.p); return NM_ERR_MEMORY; }
    *data = w.p; *size = w.n;
    return NM_OK;
}

nm_status nm_nav_save(nm_ctx *ctx, const nm_mesh *m, const char *path)
{
    void *data; size_t size;
    nm_status st = nm_nav_write(ctx, m, &data, &size);
    if (st != NM_OK) return st;
    st = nm_write_file_atomic(path, data, size);
    free(data);
    if (st != NM_OK) nm_log(ctx, NM_ERROR, "cannot write %s", path);
    return st;
}

/* ================================ retarget ================================ */

nm_status nm_nav_retarget(nm_ctx *ctx, nm_mesh *m, nm_game game)
{
    const nm_game_format *f = nm_game_format_of(game);
    if (!m || !f) return NM_ERR_ARGUMENT;
    if (m->version != f->version)
        nm_log(ctx, NM_INFO, "NAV version %u becomes %u (data absent from the old version stays at its default)", m->version, f->version);
    uint32_t dropped = 0;
    if (m->subversion != f->subversion) {
        for (uint32_t i = 0; i < m->num_areas; i++) {
            nm_area *a = &m->areas[i];
            bool useful = false;                          /* does it carry anything beyond the empty default? */
            if (m->subversion == 2) useful = a->custom_size == 4 && (a->custom[0] | a->custom[1] | a->custom[2] | a->custom[3]);
            if (m->subversion == 1) useful = a->custom_size > 1 && a->custom[0] != 0;
            dropped += useful;
            free(a->custom); a->custom = NULL; a->custom_size = 0;
            if (f->subversion == 2) { a->custom = calloc(1, 4); a->custom_size = 4; }
            if (f->subversion == 1) { a->custom = calloc(1, 1); a->custom_size = 1; }
            if ((f->subversion == 1 || f->subversion == 2) && !a->custom) return NM_ERR_MEMORY;
        }
        if (dropped)
            nm_log(ctx, NM_WARN, "dropped %s data of %u areas (%s has none or another layout)",
                   m->subversion == 2 ? "TF2 attribute flag" : "CS:S approach area", dropped, f->name);
        if (m->subversion != 0 && !dropped)
            nm_log(ctx, NM_INFO, "sub-version %u data was empty; sub-version is now %u", m->subversion, f->subversion);
    }
    if (m->custom_pre_size || m->custom_post_size) {
        nm_log(ctx, NM_WARN, "dropped %u bytes of mesh-level custom data", m->custom_pre_size + m->custom_post_size);
        free(m->custom_pre); free(m->custom_post);
        m->custom_pre = m->custom_post = NULL; m->custom_pre_size = m->custom_post_size = 0;
    }
    m->version = f->version; m->subversion = f->subversion;
    return NM_OK;
}
