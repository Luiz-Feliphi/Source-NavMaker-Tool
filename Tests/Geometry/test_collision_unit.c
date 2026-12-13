/* Traces against hand-made worlds with known answers, then random sweeps against a slow reference written here, and
 * the same random sweeps from several threads. No game files needed.
 * Back-off, start-in-solid and grazing rules: engine/cmodel.cpp CM_ClipBoxToBrush (DIST_EPSILON = 1/32). */
#include "navmaker/nm_collision.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

#define EPS (1.0 / 32.0)
#define PI 3.14159265358979323846

static nm_world *make(const nm_test_brush *b, uint32_t n)
{
    nm_world *w = NULL;
    CHECK(nm_world_create_test(b, n, &w) == NM_OK);
    return w;
}

static nm_trace trace(const nm_world *w, nm_vec3 a, nm_vec3 b, nm_vec3 lo, nm_vec3 hi, uint32_t mask)
{
    nm_trace t;
    memset(&t, 0xA5, sizeof t);
    nm_trace_box(w, a, b, lo, hi, mask, 0, true, &t);
    return t;
}

static const nm_vec3 Z = { 0, 0, 0 };
#define SOLIDMASK (NM_CONTENTS_SOLID | NM_CONTENTS_WINDOW | NM_CONTENTS_GRATE | NM_CONTENTS_MOVEABLE)

static void test_floor(void)
{
    nm_test_brush b = nm_test_box(nm_v3(-1000, -1000, -100), nm_v3(1000, 1000, 0));
    nm_world *w = make(&b, 1);
    /* a line trace stops 1/32 above the surface */
    nm_trace t = trace(w, nm_v3(10, 20, 100), nm_v3(10, 20, -50), Z, Z, SOLIDMASK);
    CHECK(t.hit == NM_HIT_WORLD && t.index == 0 && !t.startsolid && !t.allsolid);
    CHECK_NEAR(t.endpos.z, EPS, 1e-5);
    CHECK_NEAR(t.fraction, (100.0 - EPS) / 150.0, 1e-6);
    CHECK(t.endpos.x == 10 && t.endpos.y == 20);
    CHECK(t.normal.x == 0 && t.normal.y == 0 && t.normal.z == 1);
    CHECK(t.contents == NM_CONTENTS_SOLID);
    /* a box stops with its lowest face 1/32 above the surface, whatever its offset from the origin */
    t = trace(w, nm_v3(0, 0, 100), nm_v3(0, 0, -50), nm_v3(-16, -16, 0), nm_v3(16, 16, 72), SOLIDMASK);
    CHECK_NEAR(t.endpos.z, EPS, 1e-5);
    t = trace(w, nm_v3(0, 0, 100), nm_v3(0, 0, -50), nm_v3(-16, -16, -10), nm_v3(16, 16, 62), SOLIDMASK);
    CHECK_NEAR(t.endpos.z, 10.0 + EPS, 1e-5);
    t = trace(w, nm_v3(0, 0, 100), nm_v3(0, 0, -50), nm_v3(-4, -4, 5), nm_v3(4, 4, 20), SOLIDMASK);
    CHECK_NEAR(t.endpos.z, -5.0 + EPS, 1e-5);
    /* a hull that overhangs the edge of the floor still lands on it */
    t = trace(w, nm_v3(990, 0, 100), nm_v3(990, 0, -50), nm_v3(-16, -16, 0), nm_v3(16, 16, 72), SOLIDMASK);
    CHECK_NEAR(t.endpos.z, EPS, 1e-5);
    /* too far out: no hit */
    t = trace(w, nm_v3(1017, 0, 100), nm_v3(1017, 0, -50), nm_v3(-16, -16, 0), nm_v3(16, 16, 72), SOLIDMASK);
    CHECK(t.hit == NM_HIT_NONE && t.fraction == 1.0f);
    nm_world_destroy(w);
}

static void test_no_hit_is_exact(void)
{
    nm_test_brush b = nm_test_box(nm_v3(-100, -100, -100), nm_v3(100, 100, 0));
    nm_world *w = make(&b, 1);
    unsigned s = 12345;
    int exact = 0, n = 0;
    for (int i = 0; i < 2000; i++) {
        s = s * 1664525u + 1013904223u;
        nm_vec3 a = nm_v3((float)(s >> 8 & 1023) / 7.3f - 70, (float)(s >> 4 & 1023) / 5.1f - 90, 50.123f + (float)(s & 255));
        s = s * 1664525u + 1013904223u;
        nm_vec3 e = nm_v3(a.x + (float)(s >> 8 & 1023) / 3.3f - 150, a.y + (float)(s >> 2 & 511) / 1.7f - 150, 20.777f + (float)(s & 63));
        nm_trace t = trace(w, a, e, nm_v3(-3, -3, 0), nm_v3(3, 3, 9), SOLIDMASK);
        n++;
        if (t.fraction == 1.0f && t.hit == NM_HIT_NONE && t.index == -1 && !memcmp(&t.endpos, &e, sizeof e))
            exact++;
    }
    CHECK(n == exact);
    nm_world_destroy(w);
}

static void test_start_inside_and_grazing(void)
{
    nm_test_brush b = nm_test_box(nm_v3(-1000, -1000, -100), nm_v3(1000, 1000, 0));
    nm_world *w = make(&b, 1);
    nm_trace t = trace(w, nm_v3(0, 0, -50), nm_v3(0, 0, 50), Z, Z, SOLIDMASK);
    CHECK(t.startsolid && !t.allsolid);                                       /* leaves upward */
    t = trace(w, nm_v3(0, 0, -50), nm_v3(0, 0, -60), Z, Z, SOLIDMASK);
    CHECK(t.startsolid && t.allsolid && t.fraction == 0.0f);
    CHECK(t.endpos.x == 0 && t.endpos.z == -50);
    t = trace(w, nm_v3(0, 0, 0), nm_v3(0, 0, 50), Z, Z, SOLIDMASK);           /* exactly on the face counts as inside */
    CHECK(t.startsolid);
    /* just above the face, closer than 1/32: stuck at the start but not inside */
    t = trace(w, nm_v3(0, 0, 0.02f), nm_v3(0, 0, -50), Z, Z, SOLIDMASK);
    CHECK(!t.startsolid && t.fraction == 0.0f && t.hit == NM_HIT_WORLD);
    CHECK(t.endpos.z == 0.02f);
    /* sliding along the floor at 1/32 or higher never touches, lower than that does not "hit" either (grazing) */
    t = trace(w, nm_v3(-10, 0, 0.03125f), nm_v3(10, 0, 0.03125f), Z, Z, SOLIDMASK);
    CHECK(t.fraction == 1.0f && !t.startsolid);
    t = trace(w, nm_v3(-10, 0, 0.03f), nm_v3(10, 0, 0.03f), Z, Z, SOLIDMASK);
    CHECK(t.fraction == 1.0f && !t.startsolid && t.hit == NM_HIT_NONE);
    t = trace(w, nm_v3(-10, 0, 5), nm_v3(10, 0, 5), nm_v3(-1, -1, 0), nm_v3(1, 1, 1), SOLIDMASK);
    CHECK(t.fraction == 1.0f);
    nm_world_destroy(w);
}

static void test_walls_and_corners(void)
{
    nm_test_brush b[2];
    b[0] = nm_test_box(nm_v3(100, -500, -500), nm_v3(100.1f, 500, 500));           /* a 0.1 thick wall */
    b[1] = nm_test_box(nm_v3(300, 300, -500), nm_v3(400, 400, 500));               /* a pillar */
    nm_world *w = make(b, 2);
    nm_trace t = trace(w, nm_v3(0, 0, 0), nm_v3(500, 0, 0), Z, Z, SOLIDMASK);
    CHECK(t.hit == NM_HIT_WORLD && t.index == 0 && t.normal.x == -1);
    CHECK_NEAR(t.endpos.x, 100.0 - EPS, 1e-4);
    t = trace(w, nm_v3(500, 0, 0), nm_v3(0, 0, 0), Z, Z, SOLIDMASK);               /* from behind */
    CHECK(t.normal.x == 1);
    CHECK_NEAR(t.endpos.x, 100.1 + EPS, 1e-4);
    /* a long sweep with a wide box does not tunnel through it */
    t = trace(w, nm_v3(-5000, 0, 0), nm_v3(5000, 0, 0), nm_v3(-8, -8, -8), nm_v3(8, 8, 8), SOLIDMASK);
    CHECK(t.hit == NM_HIT_WORLD && t.index == 0);
    CHECK_NEAR(t.endpos.x, 100.0 - 8.0 - EPS, 1e-3);
    /* straddling the pillar's corner: a diagonal sweep hits the nearer face, never the corner point */
    t = trace(w, nm_v3(200, 200, 0), nm_v3(500, 500, 0), nm_v3(-10, -10, -10), nm_v3(10, 10, 10), SOLIDMASK);
    CHECK(t.hit == NM_HIT_WORLD && t.index == 1);
    CHECK(t.normal.z == 0 && (t.normal.x == -1) != (t.normal.y == -1));
    CHECK(t.endpos.x > 280 - 1 && t.endpos.y > 280 - 1);
    /* a 4 wide half box passes the pillar at 50 units, a 60 wide one runs into it */
    t = trace(w, nm_v3(250, 0, 0), nm_v3(250, 600, 0), nm_v3(-4, -4, -4), nm_v3(4, 4, 4), SOLIDMASK);
    CHECK(t.hit == NM_HIT_NONE);                                                  /* x up to 254 < 300 */
    t = trace(w, nm_v3(250, 0, 0), nm_v3(250, 600, 0), nm_v3(-60, -4, -4), nm_v3(60, 4, 4), SOLIDMASK);
    CHECK(t.hit == NM_HIT_WORLD && t.index == 1 && t.normal.y == -1);               /* x up to 310 overlaps the pillar */
    CHECK_NEAR(t.endpos.y, 300.0 - 4.0 - EPS, 1e-3);
    nm_world_destroy(w);
}

static void test_ramp(void)
{
    /* everything under the plane n.p = 0 with n = (sin a, 0, cos a) is solid */
    for (int deg = 10; deg <= 60; deg += 25) {
        double a = deg * PI / 180.0, sn = sin(a), cs = cos(a);
        nm_test_brush b = { .contents = NM_CONTENTS_SOLID, .num_planes = 6 };
        b.normals[0] = nm_v3((float)sn, 0, (float)cs); b.dists[0] = 0;
        b.normals[1] = nm_v3(0, 0, -1);  b.dists[1] = 2000;
        b.normals[2] = nm_v3(1, 0, 0);   b.dists[2] = 3000;
        b.normals[3] = nm_v3(-1, 0, 0);  b.dists[3] = 3000;
        b.normals[4] = nm_v3(0, 1, 0);   b.dists[4] = 3000;
        b.normals[5] = nm_v3(0, -1, 0);  b.dists[5] = 3000;
        nm_world *w = make(&b, 1);
        nm_vec3 n = b.normals[0];
        nm_trace t = trace(w, nm_v3(100, 5, 500), nm_v3(100, 5, -500), Z, Z, SOLIDMASK);
        double z = (EPS - n.x * 100.0) / n.z;                       /* n.p = 1/32 above the plane, in the float's own n */
        CHECK(t.hit == NM_HIT_WORLD);
        CHECK_NEAR(t.endpos.z, z, 2e-3);
        CHECK_NEAR(t.normal.x, n.x, 1e-6);
        CHECK_NEAR(t.normal.z, n.z, 1e-6);
        /* a hull rests on the ramp with its lower corner on the slope */
        nm_vec3 lo = nm_v3(-16, -16, 0), hi = nm_v3(16, 16, 72);
        t = trace(w, nm_v3(100, 5, 500), nm_v3(100, 5, -500), lo, hi, SOLIDMASK);
        double ez = 16.0 * fabs(n.x) + 36.0 * n.z;                  /* extents measured from the centre */
        double zc = (EPS + ez - n.x * 100.0) / n.z;                 /* centre height */
        CHECK(t.hit == NM_HIT_WORLD);
        CHECK_NEAR(t.endpos.z, zc - 36.0, 2e-3);
        nm_world_destroy(w);
    }
}

static void test_masks(void)
{
    nm_test_brush b[3];
    b[0] = nm_test_box(nm_v3(100, -100, -100), nm_v3(110, 100, 100));
    b[0].contents = NM_CONTENTS_PLAYERCLIP;
    b[1] = nm_test_box(nm_v3(200, -100, -100), nm_v3(210, 100, 100));
    b[1].contents = NM_CONTENTS_MONSTERCLIP;
    b[2] = nm_test_box(nm_v3(300, -100, -100), nm_v3(310, 100, 100));
    b[2].contents = NM_CONTENTS_WINDOW | NM_CONTENTS_GRATE;
    nm_world *w = make(b, 3);
    nm_vec3 a = nm_v3(0, 0, 0), e = nm_v3(500, 0, 0);
    CHECK(trace(w, a, e, Z, Z, 0).hit == NM_HIT_NONE);
    CHECK(trace(w, a, e, Z, Z, NM_CONTENTS_SOLID).hit == NM_HIT_NONE);
    nm_trace t = trace(w, a, e, Z, Z, NM_MASK_PLAYERSOLID_BRUSHONLY);
    CHECK(t.index == 0 && t.contents == NM_CONTENTS_PLAYERCLIP);
    t = trace(w, a, e, Z, Z, NM_MASK_NPCSOLID_BRUSHONLY);
    CHECK(t.index == 1 && t.contents == NM_CONTENTS_MONSTERCLIP);
    t = trace(w, a, e, Z, Z, NM_CONTENTS_WINDOW);
    CHECK(t.index == 2 && t.contents == (NM_CONTENTS_WINDOW | NM_CONTENTS_GRATE));
    t = trace(w, a, e, Z, Z, NM_CONTENTS_GRATE);
    CHECK(t.index == 2);
    t = trace(w, a, e, Z, Z, NM_MASK_PLAYERSOLID_BRUSHONLY & ~NM_CONTENTS_PLAYERCLIP & ~NM_CONTENTS_GRATE & ~NM_CONTENTS_WINDOW);
    CHECK(t.hit == NM_HIT_NONE);
    /* a trace that starts inside a brush the mask ignores is not stuck */
    t = trace(w, nm_v3(105, 0, 0), nm_v3(250, 0, 0), Z, Z, NM_MASK_NPCSOLID_BRUSHONLY);
    CHECK(!t.startsolid && t.index == 1);
    t = trace(w, nm_v3(105, 0, 0), nm_v3(250, 0, 0), Z, Z, NM_MASK_PLAYERSOLID_BRUSHONLY);
    CHECK(t.startsolid);
    CHECK((nm_point_contents(w, nm_v3(105, 0, 0)) & NM_CONTENTS_PLAYERCLIP) != 0);
    CHECK(nm_point_contents(w, nm_v3(150, 0, 0)) == 0);
    nm_world_destroy(w);
}

/* ---- random sweeps against a slow reference (double precision, every brush, no BVH) ---- */

typedef struct rbrush { uint32_t contents; int np; double n[16][3], d[16]; double lo[3], hi[3]; } rbrush;
typedef struct rworld { rbrush *b; int count; nm_test_brush *tb; } rworld;

static unsigned g_seed = 7;
static double rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (double)(g_seed >> 8) / 16777216.0;
}
static double rr(double a, double b) { return a + (b - a) * rnd(); }

static void build_world(rworld *rw, int boxes, int polys)
{
    static const uint32_t kinds[] = { NM_CONTENTS_SOLID, NM_CONTENTS_SOLID, NM_CONTENTS_PLAYERCLIP, NM_CONTENTS_MONSTERCLIP,
                                      NM_CONTENTS_WINDOW, NM_CONTENTS_GRATE | NM_CONTENTS_SOLID };
    rw->count = boxes + polys;
    rw->b = calloc((size_t)rw->count, sizeof *rw->b);
    rw->tb = calloc((size_t)rw->count, sizeof *rw->tb);
    for (int i = 0; i < rw->count; i++) {
        nm_vec3 c = nm_v3((float)rr(-1000, 1000), (float)rr(-1000, 1000), (float)rr(-600, 600));
        nm_vec3 h = nm_v3((float)rr(8, 260), (float)rr(8, 260), (float)rr(2, 200));
        if (i % 3 == 0) h.z = (float)rr(0.1, 3);                                     /* thin floors */
        if (i % 7 == 1) h.x = (float)rr(0.1, 2);                                     /* thin walls */
        nm_test_brush t = nm_test_box(nm_sub(c, h), nm_add(c, h));
        t.contents = kinds[i % 6];
        if (i >= boxes) {
            for (int k = 0; k < 2; k++) {
                double nx = rr(-1, 1), ny = rr(-1, 1), nz = rr(-1, 1), l = sqrt(nx * nx + ny * ny + nz * nz) + 1e-9;
                nx /= l; ny /= l; nz /= l;
                double proj = fabs(nx) * h.x + fabs(ny) * h.y + fabs(nz) * h.z;
                t.normals[t.num_planes] = nm_v3((float)nx, (float)ny, (float)nz);
                t.dists[t.num_planes++] = (float)(nx * c.x + ny * c.y + nz * c.z + rr(0.05, 0.6) * proj);
            }
        }
        rw->tb[i] = t;
        rbrush *r = &rw->b[i];
        r->contents = t.contents;
        r->np = (int)t.num_planes;
        for (int k = 0; k < r->np; k++) {
            r->n[k][0] = t.normals[k].x; r->n[k][1] = t.normals[k].y; r->n[k][2] = t.normals[k].z;
            r->d[k] = t.dists[k];
        }
    }
}

typedef struct ref { bool hit, startsolid; double fraction; int index; double normal[3]; } ref;

/* The engine's plane loop in double, for every brush: first hit wins ties. */
static ref reference(const rworld *w, const double s[3], const double e[3], const double ext[3], uint32_t mask)
{
    ref r = { false, false, 1.0, -1, { 0 } };
    for (int i = 0; i < w->count; i++) {
        const rbrush *b = &w->b[i];
        if (!(b->contents & mask))
            continue;
        double enter = -1e30, leave = 1.0;
        bool start_out = false, get_out = false;
        int lead = -1;
        for (int k = 0; k < b->np; k++) {
            double dist = b->d[k] + fabs(b->n[k][0]) * ext[0] + fabs(b->n[k][1]) * ext[1] + fabs(b->n[k][2]) * ext[2];
            double d1 = b->n[k][0] * s[0] + b->n[k][1] * s[1] + b->n[k][2] * s[2] - dist;
            double d2 = b->n[k][0] * e[0] + b->n[k][1] * e[1] + b->n[k][2] * e[2] - dist;
            if (d1 > 0) {
                start_out = true;
                if (d2 > 0) { lead = -2; break; }
            } else {
                if (d2 <= 0) continue;
                get_out = true;
            }
            if (d1 > d2) {
                double f = (d1 - EPS < 0 ? 0 : d1 - EPS) / (d1 - d2);
                if (f > enter) { enter = f; lead = k; }
            } else {
                double f = (d1 + EPS) / (d1 - d2);
                if (f < leave) leave = f;
            }
        }
        if (lead == -2)
            continue;
        if (!start_out) {
            r.startsolid = true;
            (void)get_out;
        } else if (enter < leave && lead >= 0 && enter < r.fraction) {
            r.hit = true;
            r.fraction = enter < 0 ? 0 : enter;
            r.index = i;
            for (int c = 0; c < 3; c++) r.normal[c] = b->n[lead][c];
        }
    }
    return r;
}

/* 1: the start box is clear of every brush the mask sees, by at least half a unit; 2: it is deep inside one;
 * 0: too close to call, because float and double may disagree. */
static int start_class(const rworld *w, const double s[3], const double ext[3], uint32_t mask)
{
    int cls = 1;
    for (int i = 0; i < w->count; i++) {
        const rbrush *b = &w->b[i];
        if (!(b->contents & mask))
            continue;
        double depth = 1e30, out = -1e30;       /* depth: min over planes of -d1; out: max of d1 */
        for (int k = 0; k < b->np; k++) {
            double dist = b->d[k] + fabs(b->n[k][0]) * ext[0] + fabs(b->n[k][1]) * ext[1] + fabs(b->n[k][2]) * ext[2];
            double d1 = b->n[k][0] * s[0] + b->n[k][1] * s[1] + b->n[k][2] * s[2] - dist;
            if (-d1 < depth) depth = -d1;
            if (d1 > out) out = d1;
        }
        if (depth > 0.5)
            return 2;
        if (out < 0.5)
            cls = 0;
    }
    return cls;
}

typedef struct sweep { nm_vec3 a, b, lo, hi; uint32_t mask; } sweep;

static void make_sweeps(sweep *s, int n)
{
    static const uint32_t masks[] = { SOLIDMASK, NM_MASK_PLAYERSOLID_BRUSHONLY, NM_MASK_NPCSOLID_BRUSHONLY, NM_CONTENTS_WINDOW,
                                      NM_CONTENTS_SOLID | NM_CONTENTS_PLAYERCLIP | NM_CONTENTS_MONSTERCLIP };
    for (int i = 0; i < n; i++) {
        nm_vec3 a = nm_v3((float)rr(-1500, 1500), (float)rr(-1500, 1500), (float)rr(-900, 900));
        double len = rr(1, 1800);
        nm_vec3 d = nm_v3((float)rr(-1, 1), (float)rr(-1, 1), (float)rr(-1, 1));
        if (i % 5 == 0) d.y = d.z = 0;                                              /* axis aligned lines */
        if (i % 5 == 1) d.x = d.y = 0;
        double l = sqrt((double)d.x * d.x + (double)d.y * d.y + (double)d.z * d.z) + 1e-9;
        nm_vec3 b = nm_v3((float)(a.x + d.x / l * len), (float)(a.y + d.y / l * len), (float)(a.z + d.z / l * len));
        nm_vec3 lo = Z, hi = Z;
        if (i % 3) {
            lo = nm_v3((float)-rr(0, 24), (float)-rr(0, 24), (float)-rr(0, 30));
            hi = nm_v3((float)rr(0, 24), (float)rr(0, 24), (float)rr(0, 72));
        }
        s[i] = (sweep){ a, b, lo, hi, masks[i % 5] };
    }
}

struct job { const nm_world *w; const sweep *s; nm_trace *out; };
static void run_sweeps(void *user, size_t b, size_t e, int worker)
{
    struct job *j = user;
    for (size_t i = b; i < e; i++) {
        memset(&j->out[i], 0xA5, sizeof j->out[i]);
        nm_trace_box(j->w, j->s[i].a, j->s[i].b, j->s[i].lo, j->s[i].hi, j->s[i].mask, 0, true, &j->out[i]);
    }
}

/* exact: boxes only, every sweep must agree. Otherwise polytopes: the library's brushes carry bevel planes (like
 * compiled BSP brushes), so a box sweep may legitimately stop later than the plain plane loop, never earlier. */
static void random_vs_reference(bool boxes_only, unsigned seed)
{
    g_seed = seed;
    rworld rw;
    if (boxes_only) build_world(&rw, 70, 0);
    else build_world(&rw, 0, 45);
    nm_world *w = make(rw.tb, (uint32_t)rw.count);
    enum { N = 30000 };
    sweep *sw = malloc(N * sizeof *sw);
    make_sweeps(sw, N);
    int hits = 0, compared = 0, bad = 0, inside = 0, inside_bad = 0;
    for (int i = 0; i < N; i++) {
        const sweep *q = &sw[i];
        nm_vec3 c = nm_scale(nm_add(q->lo, q->hi), 0.5f), x = nm_scale(nm_sub(q->hi, q->lo), 0.5f);
        double s[3] = { q->a.x + c.x, q->a.y + c.y, q->a.z + c.z }, e[3] = { q->b.x + c.x, q->b.y + c.y, q->b.z + c.z };
        double ext[3] = { x.x, x.y, x.z };
        bool point = !ext[0] && !ext[1] && !ext[2];
        int cls = start_class(&rw, s, ext, q->mask);
        nm_trace t = trace(w, q->a, q->b, q->lo, q->hi, q->mask);
        if (cls == 2) {
            if (boxes_only || point) {
                inside++;
                inside_bad += !t.startsolid;
            }
            continue;
        }
        if (cls == 0)
            continue;
        ref r = reference(&rw, s, e, ext, q->mask);
        compared++;
        bool lenient = !boxes_only && !point;
        bool ok = !t.startsolid && !t.allsolid;
        if (ok && lenient) {
            ok = t.hit == NM_HIT_NONE ? true : (r.hit && t.fraction >= r.fraction - 3e-5);
            hits += t.hit != NM_HIT_NONE;
        } else if (ok) {
            ok = (t.hit != NM_HIT_NONE) == r.hit;
            if (ok && r.hit) {
                hits++;
                ok = fabs(t.fraction - r.fraction) < 3e-5 && t.index == r.index && fabs(t.normal.x - r.normal[0]) < 1e-5 &&
                     fabs(t.normal.y - r.normal[1]) < 1e-5 && fabs(t.normal.z - r.normal[2]) < 1e-5;
            }
        }
        if (ok && t.hit == NM_HIT_NONE)
            ok = t.fraction == 1.0f && !memcmp(&t.endpos, &q->b, sizeof q->b);
        if (!ok && bad++ < 5)
            printf("  sweep %d: got hit %d fraction %.6f index %d startsolid %d, reference hit %d fraction %.6f index %d\n", i,
                   t.hit, t.fraction, t.index, t.startsolid, r.hit, r.fraction, r.index);
    }
    printf("%s: %d compared, %d hit something, %d disagree; %d started inside (%d not flagged)\n",
           boxes_only ? "boxes" : "polytopes", compared, hits, bad, inside, inside_bad);
    CHECK(compared > N / 3 && hits > 1500);
    CHECK(bad == 0);
    CHECK(inside_bad == 0);

    /* the same sweeps from 1 and from 8 threads give the same bytes */
    nm_trace *one = calloc(N, sizeof *one), *many = calloc(N, sizeof *many);
    for (int i = 0; i < N; i++)
        one[i] = trace(w, sw[i].a, sw[i].b, sw[i].lo, sw[i].hi, sw[i].mask);
    struct job job = { w, sw, many };
    nm_ctx ctx = { .threads = 8 };
    CHECK(nm_parallel_for(&ctx, N, 64, run_sweeps, &job) == NM_OK);
    int diff = 0;
    for (int i = 0; i < N; i++)
        diff += memcmp(&one[i].fraction, &many[i].fraction, sizeof one[i].fraction) || memcmp(&one[i].endpos, &many[i].endpos, sizeof one[i].endpos) ||
                memcmp(&one[i].normal, &many[i].normal, sizeof one[i].normal) || one[i].hit != many[i].hit ||
                one[i].index != many[i].index || one[i].startsolid != many[i].startsolid || one[i].contents != many[i].contents;
    CHECK(diff == 0);
    free(one); free(many); free(sw);
    nm_world_destroy(w);
    free(rw.b); free(rw.tb);
}

int main(void)
{
    test_floor();
    test_no_hit_is_exact();
    test_start_inside_and_grazing();
    test_walls_and_corners();
    test_ramp();
    test_masks();
    random_vs_reference(true, 7);
    random_vs_reference(false, 99);
    return nm_test_done();
}
