/* IVP "compact surface" collision models, as stored in .phy files and in LUMP_PHYSCOLLIDE.
 * The layout was checked against real files: EngineResearch/Documentation/collision.md. */
#include "collision_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define VPHY_ID 0x59485056u          /* "VPHY" */
#define SURFACE_SIZE 48u             /* IVP surface header; its last word is "IVPS" */
#define NODE_SIZE 28u
#define LEDGE_SIZE 16u
#define TRI_SIZE 16u
#define POINT_SIZE 16u
#define METRES_PER_INCH 0.0254f

static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static int32_t i32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }
static float f32(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
static uint16_t u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

void phy_solid_free(phy_solid *s)
{
    free(s->ledges);
    free(s->tris);
    free(s->points);
    *s = (phy_solid){ 0 };
}

typedef struct caps { uint32_t ledges, tris, points; } caps;

/* True when [off, off + len) lies inside the buffer. off may have wrapped below zero. */
static bool inside(size_t size, int64_t off, size_t len) { return off >= 0 && (uint64_t)off + len <= size; }

static nm_status add_ledge(const uint8_t *d, size_t size, int64_t at, phy_solid *s, caps *c)
{
    if (!inside(size, at, LEDGE_SIZE))
        return NM_ERR_FORMAT;
    const uint8_t *l = d + at;
    int64_t points = at + i32(l);
    uint32_t n = u16(l + 12), min = UINT32_MAX, max = 0;
    if (!n)
        return NM_OK;
    if (!inside(size, at + LEDGE_SIZE, (size_t)n * TRI_SIZE))
        return NM_ERR_FORMAT;
    if (!cl_reserve((void **)&s->tris, &c->tris, s->num_tris + n, 3 * sizeof *s->tris))
        return NM_ERR_MEMORY;
    uint32_t *out = s->tris + 3 * s->num_tris;
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) {
            uint32_t p = u16(l + LEDGE_SIZE + i * TRI_SIZE + 4 + 4 * k);   /* low half of the edge word */
            out[3 * i + k] = p;
            if (p < min) min = p;
            if (p > max) max = p;
        }
    if (!inside(size, points + (int64_t)min * POINT_SIZE, (size_t)(max - min + 1) * POINT_SIZE))
        return NM_ERR_FORMAT;

    /* The ledges of one solid share one point array: keep only the points this one uses. */
    uint32_t *map = malloc((max - min + 1) * sizeof *map);
    if (!map || !cl_reserve((void **)&s->points, &c->points, s->num_points + (max - min + 1), sizeof *s->points) ||
        !cl_reserve((void **)&s->ledges, &c->ledges, s->num_ledges + 1, sizeof *s->ledges)) {
        free(map);
        return NM_ERR_MEMORY;
    }
    memset(map, 0xff, (max - min + 1) * sizeof *map);
    phy_ledge *o = &s->ledges[s->num_ledges];
    *o = (phy_ledge){ s->num_tris, n, s->num_points, 0, i32(l + 4) };
    nm_status st = NM_OK;
    for (uint32_t i = 0; i < 3 * n; i++) {
        uint32_t *m = &map[out[i] - min];
        if (*m == UINT32_MAX) {
            const uint8_t *p = d + points + (int64_t)out[i] * POINT_SIZE;
            float x = f32(p), y = f32(p + 4), z = f32(p + 8);
            if (!isfinite(x) || !isfinite(y) || !isfinite(z))
                st = NM_ERR_FORMAT;
            /* IVP is y-down and in metres: Source (x, y, z) = IVP (x, z, -y) */
            s->points[s->num_points + o->num_points] =
                nm_v3(x / METRES_PER_INCH, z / METRES_PER_INCH, -y / METRES_PER_INCH);
            *m = o->num_points++;
        }
        out[i] = *m;
    }
    free(map);
    s->num_tris += n;
    s->num_points += o->num_points;
    s->num_ledges++;
    return st;
}

nm_status phy_parse_collide(const uint8_t *d, size_t size, phy_solid *out)
{
    *out = (phy_solid){ 0 };
    size_t head = 0;
    if (size >= 28 && u32(d) == VPHY_ID) {       /* id, version, model type, surface size, drag areas, axis map size */
        if (u16(d + 6) != 0)
            return NM_ERR_VERSION;               /* not a polyhedron ("mopp" and virtual mesh are never stored here) */
        head = 28;
    }
    if (size < head + SURFACE_SIZE)
        return NM_ERR_FORMAT;
    d += head;
    size -= head;
    int64_t stack[256];
    int top = 0;
    stack[top++] = i32(d + 32);
    size_t budget = size / NODE_SIZE + 1;        /* a tree cannot have more nodes than fit in the file */
    caps c = { 0 };
    nm_status st = NM_OK;
    while (top && st == NM_OK) {
        int64_t at = stack[--top];
        if (!budget-- || !inside(size, at, NODE_SIZE)) {
            st = NM_ERR_FORMAT;
            break;
        }
        int32_t right = i32(d + at), ledge = i32(d + at + 4);
        if (right == 0) {
            st = add_ledge(d, size, at + ledge, out, &c);
        } else if (top + 2 > 256) {
            st = NM_ERR_FORMAT;
        } else {                                 /* its own ledge, if any, is only a hull of the children */
            stack[top++] = at + right;
            stack[top++] = at + NODE_SIZE;
        }
    }
    if (st != NM_OK)
        phy_solid_free(out);
    return st;
}

nm_status phy_parse_file(const uint8_t *d, size_t size, phy_solid *out)
{
    *out = (phy_solid){ 0 };
    if (size < 20)
        return NM_ERR_FORMAT;
    uint32_t head = u32(d);                      /* phyheader_t: size, id, solid count, checksum */
    if (head < 16 || head > size - 4 || i32(d + 8) < 1)
        return NM_ERR_FORMAT;
    uint32_t solid = u32(d + head);
    if (solid > size - head - 4)
        return NM_ERR_FORMAT;
    return phy_parse_collide(d + head + 4, solid, out);
}
