/* The generator on small worlds made of boxes, where the engine's algorithm gives a result known in advance. */
#include "navmaker/nm_generate.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>

#define EPS_Z 0.04                                  /* traces stop 1/32 above a surface */
typedef struct scene { nm_test_brush b[64]; uint32_t n; nm_vec3 seed; nm_gen_params p; } scene;

static void box(scene *s, float x0, float y0, float z0, float x1, float y1, float z1)
{ s->b[s->n++] = nm_test_box(nm_v3(x0, y0, z0), nm_v3(x1, y1, z1)); }

static scene *scene_new(void)
{
    scene *s = calloc(1, sizeof *s);
    nm_gen_defaults(NM_GAME_GMOD, &s->p);
    s->seed = nm_v3(0, 0, 20);
    s->p.num_user_seeds = 1;
    return s;
}

/* Links to nowhere, or through walls. */
static int broken_links(const nm_world *w, const nm_gen_params *p, const nm_mesh *m)
{
    int n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < m->areas[i].connect[d].count; k++) {
                const nm_area *to = nm_mesh_area(m, m->areas[i].connect[d].v[k]);
                const nm_link r = nm_test_link(w, p, &m->areas[i], to, d, NULL);
                n += r != NM_LINK_OK && r != NM_LINK_TOO_NARROW;
            }
    return n;
}

static nm_mesh *run(nm_ctx *ctx, scene *s, nm_world **keep)
{
    nm_world *w = NULL;
    nm_mesh *m = NULL;
    s->p.user_seeds = &s->seed;
    CHECK(nm_world_create_test(s->b, s->n, &w) == NM_OK);
    CHECK(nm_generate(ctx, w, NULL, &s->p, &m) == NM_OK);
    if (m) CHECK(broken_links(w, &s->p, m) == 0);
    if (keep) *keep = w;
    else nm_world_destroy(w);
    return m ? m : nm_mesh_create();
}

static const nm_area *at(const nm_mesh *m, float x, float y, float z)
{
    for (uint32_t i = 0; i < m->num_areas; i++) {
        const nm_area *a = &m->areas[i];
        if (x >= a->nw.x && x <= a->se.x && y >= a->nw.y && y <= a->se.y && fabsf(nm_area_z(a, x, y) - z) < 6) return a;
    }
    return NULL;
}

static bool linked(const nm_area *a, const nm_area *b)
{
    for (int d = 0; a && b && d < 4; d++)
        if (nm_ids_has(&a->connect[d], b->id)) return true;
    return false;
}

static bool reaches(const nm_mesh *m, const nm_area *a, const nm_area *b)
{
    if (!a || !b) return false;
    uint8_t *seen = calloc(m->num_areas, 1);
    uint32_t *todo = malloc(m->num_areas * sizeof *todo), n = 0;
    todo[n++] = (uint32_t)(a - m->areas);
    seen[todo[0]] = 1;
    while (n) {
        const nm_area *c = &m->areas[todo[--n]];
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < c->connect[d].count; k++) {
                uint32_t i = (uint32_t)(nm_mesh_area(m, c->connect[d].v[k]) - m->areas);
                if (!seen[i]) {
                    seen[i] = 1;
                    todo[n++] = i;
                }
            }
    }
    bool r = seen[b - m->areas];
    free(seen);
    free(todo);
    return r;
}

static void done(nm_mesh *m, scene *s)
{
    nm_mesh_free(m);
    free(s);
}

static void flat_floor(void)
{
    scene *s = scene_new();
    box(s, -510, -510, -16, 510, 510, 0);
    nm_mesh *m = run(NULL, s, NULL);
    CHECK(m->num_areas == 1);
    if (m->num_areas == 1) {
        const nm_area *a = m->areas;
        CHECK(a->id == 1 && a->attributes == 0);
        CHECK(a->nw.x == -500 && a->nw.y == -500 && a->se.x == 500 && a->se.y == 500);
        CHECK_NEAR(a->nw.z, 0.03125, 0.002);
        CHECK(a->num_hiding == 4 && a->hiding[0].pos.x == -487.5f && a->hiding[0].flags == 8);
        CHECK(a->num_visible == 1 && a->visible[0].area == 1 && a->visible[0].flags == 2);
    }
    CHECK(m->version == 16 && m->subversion == 0 && m->analyzed);
    done(m, s);

    s = scene_new();                                /* 80 cells: cut at 50, then no merge past 1250 units */
    box(s, -1010, -260, -16, 1010, 260, 0);
    m = run(NULL, s, NULL);
    CHECK(m->num_areas == 2);
    double size = 0;
    for (uint32_t i = 0; i < m->num_areas; i++)
        size += (m->areas[i].se.x - m->areas[i].nw.x) * (m->areas[i].se.y - m->areas[i].nw.y);
    CHECK(size == 2000.0 * 500.0);
    CHECK(linked(&m->areas[0], &m->areas[1]) && linked(&m->areas[1], &m->areas[0]));
    done(m, s);
}

static void wall_with_door(void)
{
    scene *s = scene_new();
    box(s, -510, -510, -16, 510, 510, 0);
    box(s, 190, -510, 0, 206, -40, 300);            /* a door 80 wide */
    box(s, 190, 40, 0, 206, 510, 300);
    nm_world *w;
    nm_mesh *m = run(NULL, s, &w);
    const nm_area *a = at(m, 0, 0, 0), *b = at(m, 400, 0, 0), *far = at(m, 400, 400, 0);
    CHECK(a && b && far && a != b);
    CHECK(reaches(m, a, far) && reaches(m, far, a));
    for (uint32_t i = 0; i < m->num_areas; i++)                     /* no area through the wall outside the door */
        if (m->areas[i].nw.x < 190 && m->areas[i].se.x > 206) CHECK(m->areas[i].nw.y >= -40 && m->areas[i].se.y <= 40);

    /* The same wall, asked directly: a link through it is refused, the ones of the mesh are accepted. */
    nm_area left = { .id = 1, .nw = { 100, 100, 0 }, .se = { 175, 300, 0 } };
    nm_area right = { .id = 2, .nw = { 225, 100, 0 }, .se = { 400, 300, 0 } };
    float width;
    CHECK(nm_test_link(w, &s->p, &left, &right, NM_EAST, &width) == NM_LINK_BLOCKED && width == 0);
    for (uint32_t i = 0; i < m->num_areas; i++)
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < m->areas[i].connect[d].count; k++) {
                nm_link r = nm_test_link(w, &s->p, &m->areas[i], nm_mesh_area(m, m->areas[i].connect[d].v[k]), d, &width);
                CHECK(r == NM_LINK_OK && width >= 32);
            }
    nm_world_destroy(w);
    done(m, s);
}

/* Two floors that differ by `height`, side by side. */
static nm_mesh *ledge(float height, scene **s, nm_world **w)
{
    *s = scene_new();
    box(*s, -510, -210, -16, 110, 210, 0);
    box(*s, 110, -210, -16, 510, 210, height);
    return run(NULL, *s, w);
}

static void steps(void)
{
    scene *s;
    nm_world *w;
    for (int h = 18; h <= 19; h++) {                /* walked up, then climbed: linked both ways in each case */
        nm_mesh *m = ledge((float)h, &s, &w);
        const nm_area *a = at(m, 0, 0, 0), *b = at(m, 400, 0, (float)h);
        CHECK(a && b && reaches(m, a, b) && reaches(m, b, a));
        nm_area low = { .id = 1, .nw = { 0, -100, 0 }, .se = { 100, 100, 0 } };
        nm_area high = { .id = 2, .nw = { 125, -100, (float)h }, .se = { 300, 100, (float)h }, .ne_z = (float)h, .sw_z = (float)h };
        s->p.climb_height = 18;                     /* a mover that only steps */
        CHECK(nm_test_link(w, &s->p, &low, &high, NM_EAST, NULL) == (h == 18 ? NM_LINK_OK : NM_LINK_TOO_HIGH));
        CHECK(nm_test_link(w, &s->p, &high, &low, NM_WEST, NULL) == NM_LINK_OK);
        nm_world_destroy(w);
        done(m, s);
    }
    nm_mesh *m = ledge(150, &s, NULL);              /* above 64, below 400: only down, by a jump */
    const nm_area *a = at(m, 0, 0, 0), *b = at(m, 400, 0, 150);
    CHECK(a && b && linked(b, a) && !reaches(m, a, b));
    done(m, s);

    s = scene_new();                                /* 250: no node climbs it, the seed is above */
    s->seed = nm_v3(400, 0, 270);
    box(s, -510, -210, -16, 110, 210, 0);
    box(s, 110, -210, -16, 510, 210, 250);
    m = run(NULL, s, NULL);
    a = at(m, 0, 0, 0);
    b = at(m, 400, 0, 250);
    CHECK(a && b && reaches(m, b, a) && !reaches(m, a, b));
    done(m, s);

    s = scene_new();                                /* 450 is deadly: the lower floor is not even found */
    s->seed = nm_v3(400, 0, 470);
    box(s, -510, -210, -16, 110, 210, 0);
    box(s, 110, -210, -16, 510, 210, 450);
    m = run(NULL, s, NULL);
    CHECK(at(m, 400, 0, 450) && !at(m, 0, 0, 0));
    done(m, s);
}

/* From a platform one may jump down on every side, but not across its corners. */
static void platform(void)
{
    scene *s = scene_new();
    box(s, -512, -512, -16, 512, 512, 0);
    box(s, -100, -100, 0, 100, 100, 250);                /* nobody climbs it */
    s->seed = nm_v3(0, 0, 270);
    nm_mesh *m = run(NULL, s, NULL);
    const nm_area *top = at(m, 0, 0, 250);
    static const float out[4][2] = { { 0, -140 }, { 140, 0 }, { 0, 140 }, { -140, 0 } };
    for (int d = 0; d < 4; d++) {
        const nm_area *floor = at(m, out[d][0], out[d][1], 0);
        CHECK(top && floor && nm_ids_has(&top->connect[d], floor->id) && !linked(floor, top));
    }
    done(m, s);
}

static void stairs(void)
{
    scene *s = scene_new();
    box(s, -510, -110, -16, 0, 110, 0);
    for (int i = 0; i < 16; i++) box(s, (float)i * 16, -110, -16, 256, 110, (float)(i + 1) * 8);
    box(s, 256, -110, -16, 800, 110, 128);
    s->seed.x = -300;
    nm_mesh *m = run(NULL, s, NULL);
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) n += (m->areas[i].attributes & NM_NAV_STAIRS) != 0;
    CHECK(n >= 1 && n <= 3);
    CHECK(reaches(m, at(m, -400, 0, 0), at(m, 700, 0, 128)) && reaches(m, at(m, 700, 0, 128), at(m, -400, 0, 0)));
    const nm_area *flat = at(m, -400, 0, 0);
    CHECK(flat && !(flat->attributes & NM_NAV_STAIRS));
    done(m, s);
}

static void ramp(scene *s, float normal_z)
{
    const float nx = -sqrtf(1 - normal_z * normal_z), top = 200 * -nx / normal_z;      /* rises over x 0..200 */
    nm_test_brush r = nm_test_box(nm_v3(0, -110, -16), nm_v3(200, 110, top + 1));
    r.normals[r.num_planes] = nm_v3(nx, 0, normal_z);
    r.dists[r.num_planes++] = 0;
    s->b[s->n++] = r;
    box(s, -510, -110, -16, 0, 110, 0);
    box(s, 200, -110, -16, 600, 110, top);
    s->seed.x = -300;
}

static void slopes(void)
{
    scene *s = scene_new();
    ramp(s, 0.75f);
    nm_mesh *m = run(NULL, s, NULL);
    const nm_area *mid = at(m, 100, 0, 88);
    CHECK(mid && !(mid->attributes & NM_NAV_STAIRS));
    CHECK(reaches(m, at(m, -400, 0, 0), at(m, 500, 0, 176)));
    done(m, s);
    s = scene_new();
    ramp(s, 0.65f);
    m = run(NULL, s, NULL);
    CHECK(!at(m, 100, 0, 117) && at(m, -400, 0, 0));
    done(m, s);
}

static void crouch_passage(void)
{
    scene *s = scene_new();
    box(s, -510, -110, -16, 510, 110, 0);
    box(s, 0, -110, 60, 200, 110, 200);             /* room for 60 units only */
    s->seed.x = -300;
    nm_mesh *m = run(NULL, s, NULL);
    const nm_area *under = at(m, 100, 0, 0), *out = at(m, -300, 0, 0);
    CHECK(under && (under->attributes & NM_NAV_CROUCH));
    CHECK(out && !(out->attributes & NM_NAV_CROUCH));
    CHECK(reaches(m, out, at(m, 400, 0, 0)));
    done(m, s);

    s = scene_new();                                /* 50: not even crouched */
    box(s, -510, -110, -16, 510, 110, 0);
    box(s, 0, -110, 50, 200, 110, 600);
    s->seed.x = -300;
    m = run(NULL, s, NULL);
    CHECK(!at(m, 100, 0, 0));
    done(m, s);
}

static void fence(void)
{
    scene *s = scene_new();
    box(s, -510, -210, -16, 510, 210, 0);
    box(s, 160, -210, 0, 164, 210, 50);             /* between two columns of nodes */
    nm_mesh *m = run(NULL, s, NULL);
    const nm_area *top = NULL;
    for (uint32_t i = 0; i < m->num_areas; i++)
        if (m->areas[i].attributes & NM_NAV_OBSTACLE_TOP) top = &m->areas[i];
    CHECK(top);
    if (top) {
        /* The box of a player standing on the last node before the fence already touches it: the top starts there. */
        CHECK(top->nw.x == 150 && top->se.x == 160 && top->nw.z >= 50 && top->nw.z <= 52);
        CHECK(top->attributes == (NM_NAV_OBSTACLE_TOP | NM_NAV_NO_MERGE));
    }
    CHECK(reaches(m, at(m, 0, 0, 0), at(m, 400, 0, 0)) && reaches(m, at(m, 400, 0, 0), at(m, 0, 0, 0)));
    done(m, s);
}

static void floors_above(void)
{
    scene *s = scene_new();                         /* a balcony at 100, 10 steps of 10 up to it, floor below */
    box(s, -510, -310, -16, 510, 310, 0);
    box(s, 200, -310, 90, 510, 310, 100);
    for (int i = 0; i < 10; i++) box(s, (float)i * 20, -310, 0, 200, -210, (float)(i + 1) * 10);
    nm_mesh *m = run(NULL, s, NULL);
    const nm_area *below = at(m, 400, 100, 0), *above = at(m, 400, 100, 100);
    CHECK(below && above && below != above);
    CHECK(reaches(m, below, above) && reaches(m, above, below));
    for (uint32_t i = 0; i < m->num_areas; i++)     /* linked areas no longer lie one above the other (7.4) */
        for (int d = 0; d < 4; d++)
            for (uint32_t k = 0; k < m->areas[i].connect[d].count; k++) {
                const nm_area *a = &m->areas[i], *b = nm_mesh_area(m, a->connect[d].v[k]);
                float x = fminf(a->se.x, b->se.x) - fmaxf(a->nw.x, b->nw.x);
                float y = fminf(a->se.y, b->se.y) - fmaxf(a->nw.y, b->nw.y);
                CHECK(x < 25 || y < 25 || fabsf(nm_area_center(a).z - nm_area_center(b).z) < 55);
            }
    done(m, s);
}

static void narrow_corridor(void)
{
    scene *s = scene_new();
    box(s, -510, -510, -16, 510, 510, 0);
    box(s, 0, -510, 0, 200, -15, 300);              /* 30 wide: only the middle row of nodes fits */
    box(s, 0, 15, 0, 200, 510, 300);
    s->seed.x = -300;
    nm_mesh *m = run(NULL, s, NULL);
    CHECK(!at(m, 100, 0, 0) && at(m, -300, 0, 0));  /* areas need two rows of nodes */
    done(m, s);
    s = scene_new();
    box(s, -510, -510, -16, 510, 510, 0);
    box(s, 0, -510, 0, 200, -30, 300);              /* 60 wide: three rows, all with room for a player */
    box(s, 0, 30, 0, 200, 510, 300);
    s->seed.x = -300;
    m = run(NULL, s, NULL);
    CHECK(at(m, 100, 0, 0) && reaches(m, at(m, -300, 0, 0), at(m, 400, 0, 0)));
    done(m, s);
}

static void no_seed(void)
{
    scene *s = scene_new();
    nm_world *w = NULL;
    nm_mesh *m = (nm_mesh *)1;
    box(s, -510, -510, -16, 510, 510, 0);
    CHECK(nm_world_create_test(s->b, s->n, &w) == NM_OK);
    s->p.num_user_seeds = 0;
    CHECK(nm_generate(NULL, w, NULL, &s->p, &m) == NM_ERR_NO_SEED && !m);
    s->p.num_user_seeds = 1;
    s->p.user_seeds = NULL;
    CHECK(nm_generate(NULL, w, NULL, &s->p, &m) == NM_ERR_ARGUMENT && !m);
    nm_world_destroy(w);
    free(s);
}

static void cancel_at(void *user, const nm_progress *p)
{
    nm_ctx *ctx = user;
    if (p->done) atomic_store(&ctx->cancel, 1);
}

static scene *town(void)                            /* something of everything, several thousand nodes */
{
    scene *s = scene_new();
    box(s, -1510, -1510, -16, 1510, 1510, 0);
    for (int i = 0; i < 6; i++) {
        float x = -1200 + (float)i * 420;
        box(s, x, -700, 0, x + 150, -300, 40 + (float)i * 37);
        box(s, x + 60, 300, 0, x + 64, 900, 50);
        for (int k = 0; k < 4; k++) box(s, x + (float)k * 16, 1000, 0, x + 64, 1200, (float)(k + 1) * 12);
    }
    return s;
}

static void cancellation(void)
{
    for (int threads = 1; threads <= 4; threads += 3) {
        scene *s = town();
        nm_world *w = NULL;
        nm_mesh *m = NULL;
        nm_ctx ctx = { .threads = threads, .progress = cancel_at };
        ctx.user = &ctx;
        s->p.user_seeds = &s->seed;
        CHECK(nm_world_create_test(s->b, s->n, &w) == NM_OK);
        CHECK(nm_generate(&ctx, w, NULL, &s->p, &m) == NM_ERR_CANCELLED && !m);
        nm_world_destroy(w);
        free(s);
    }
}

static void same_bytes(void)
{
    void *first = NULL;
    size_t size = 0;
    for (int k = 0; k < 3; k++) {
        nm_ctx ctx = { .threads = k == 0 ? 1 : k == 1 ? 4 : 12 };
        scene *s = town();
        s->p.encounter_spots = s->p.sniper_spots = true;
        nm_mesh *m = run(&ctx, s, NULL);
        void *data = NULL;
        size_t n = 0;
        CHECK(m->num_areas > 50 && nm_nav_write(&ctx, m, &data, &n) == NM_OK);
        if (!k) {
            first = data;
            size = n;
        } else {
            CHECK(n == size && data && !memcmp(first, data, n));
            free(data);
        }
        done(m, s);
    }
    free(first);
}

static void analysis_again(void)                    /* nav_analyze on a finished mesh finds the same things */
{
    scene *s = town();
    nm_world *w;
    nm_mesh *m = run(NULL, s, &w), *c = nm_mesh_clone(m);
    CHECK(nm_analyze_mesh(NULL, w, NULL, &s->p, c) == NM_OK);
    uint32_t spots = 0, same = 0;
    for (uint32_t i = 0; i < m->num_areas; i++) {
        spots += m->areas[i].num_hiding;
        same += m->areas[i].num_hiding == c->areas[i].num_hiding;
    }
    CHECK(spots > 0 && same == m->num_areas);
    nm_mesh_free(c);
    nm_world_destroy(w);
    done(m, s);
}

int main(void)
{
    flat_floor();
    wall_with_door();
    steps();
    stairs();
    platform();
    slopes();
    crouch_passage();
    fence();
    floors_above();
    narrow_corridor();
    no_seed();
    cancellation();
    same_bytes();
    analysis_again();
    return nm_test_done();
}
