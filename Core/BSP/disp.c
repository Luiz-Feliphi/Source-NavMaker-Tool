/* Displacement vertices as the engine computes them when it loads a map:
 * hl2_src-2018/engine/cmodel_bsp.cpp (CMod_LoadDispInfo) and source-sdk-2013/src/public/builddisp.cpp
 * (FindSurfPointStartIndex, AdjustSurfPointData, GenerateDispSurf). Float operations keep the engine's order
 * so the positions are bit-identical (the build disables fused multiply-add). */
#include "bsp_internal.h"
#include <math.h>
#include <stdlib.h>

#define DISPINFO_SIZE 176

static nm_vec3 scale3(nm_vec3 a, float s) { return nm_v3(a.x * s, a.y * s, a.z * s); }

/* corners: the face's 4 points rotated so corners[0] is the one nearest the start position. */
static void order_corners(nm_vec3 pts[4], nm_vec3 start, nm_vec3 out[4])
{
    int best = -1;
    float best_d = 999999999.0f;
    for (int i = 0; i < 4; i++) {
        nm_vec3 seg = nm_sub(start, pts[i]);
        float d = seg.x * seg.x + seg.y * seg.y + seg.z * seg.z;
        if (d < best_d) { best_d = d; best = i; }
    }
    if (best < 0) best = 0;                                 /* NaN distances: the engine keeps index -1; stay safe */
    for (int i = 0; i < 4; i++) out[i] = pts[(i + best) % 4];
}

static void build_verts(const nm_vec3 p[4], int power, const uint8_t *dv, nm_vec3 *out)
{
    int ps = (1 << power) + 1;
    float oo = 1.0f / (float)(ps - 1);
    nm_vec3 e0 = scale3(nm_sub(p[1], p[0]), oo), e1 = scale3(nm_sub(p[2], p[3]), oo);
    for (int i = 0; i < ps; i++) {
        nm_vec3 a = nm_add(scale3(e0, (float)i), p[0]);
        nm_vec3 z = nm_add(scale3(e1, (float)i), p[3]);
        nm_vec3 seg_int = scale3(nm_sub(z, a), oo);
        for (int j = 0; j < ps; j++) {
            int n = i * ps + j;
            const uint8_t *v = dv + 20 * (size_t)n;
            nm_vec3 flat = nm_add(a, scale3(seg_int, (float)j));
            nm_vec3 vert = nm_add(flat, nm_v3(0.0f, 0.0f, 0.0f));       /* the engine adds an all-zero subdivision offset */
            nm_vec3 field = nm_v3(rdf(v), rdf(v + 4), rdf(v + 8));
            out[n] = nm_add(vert, scale3(field, rdf(v + 12)));
        }
    }
}

nm_status bsp_build_disps(nm_ctx *ctx, nm_bsp *b, const int32_t *tex_flags, uint32_t num_tex,
                          const uint8_t *info, size_t info_size, const uint8_t *verts, size_t verts_size,
                          const uint8_t *tris, size_t tris_size)
{
    uint32_t n = (uint32_t)(info_size / DISPINFO_SIZE);
    if (verts_size % 20) return bsp_bad(ctx, "disp_verts", "size %zu is not a multiple of 20", verts_size);
    if (tris_size % 2) return bsp_bad(ctx, "disp_tris", "size %zu is not a multiple of 2", tris_size);
    size_t nverts_lump = verts_size / 20, ntris_lump = tris_size / 2;
    if (n == 0) return NM_OK;

    int32_t *face_of = malloc(n * sizeof *face_of);
    if (!face_of) return NM_ERR_MEMORY;
    for (uint32_t i = 0; i < n; i++) face_of[i] = -1;
    for (uint32_t f = 0; f < b->num_faces; f++)
        if (b->faces[f].dispinfo >= 0) face_of[b->faces[f].dispinfo] = (int32_t)f;     /* the last face wins, as in the engine */

    size_t total_verts = 0, total_tris = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (face_of[i] < 0 || b->faces[face_of[i]].num_edges != 4) continue;
        int power = rdi32(info + (size_t)i * DISPINFO_SIZE + 20);
        if (power < 2 || power > 4) { free(face_of); return bsp_bad(ctx, "dispinfo", "displacement %u has power %d", i, power); }
        total_verts += ((size_t)1 << power) * ((size_t)1 << power) + 2 * ((size_t)1 << power) + 1;
        total_tris += 2 * ((size_t)1 << power) * ((size_t)1 << power);
    }
    b->disps = calloc(n, sizeof *b->disps);
    b->disp_verts = calloc(total_verts ? total_verts : 1, sizeof *b->disp_verts);
    b->disp_tri_tags = calloc(total_tris ? total_tris : 1, sizeof *b->disp_tri_tags);
    if (!b->disps || !b->disp_verts || !b->disp_tri_tags) { free(face_of); return NM_ERR_MEMORY; }
    b->num_disps = n;
    uint32_t unusable = 0;
    size_t vcur = 0, tcur = 0;

    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *d = info + (size_t)i * DISPINFO_SIZE;
        nm_bsp_disp *o = &b->disps[i];
        o->face = face_of[i];
        if (face_of[i] < 0) continue;                       /* no face points here: the engine skips it */
        const nm_bsp_face *f = &b->faces[face_of[i]];
        if (f->num_edges != 4) { unusable++; continue; }    /* engine: pointCount != 4, no collision tree */
        int power = rdi32(d + 20);
        int32_t vstart = rdi32(d + 12), tstart = rdi32(d + 16), min_tess = rdi32(d + 24);
        size_t nv = ((size_t)(1 << power) + 1) * ((size_t)(1 << power) + 1), nt = 2 * ((size_t)1 << power) * ((size_t)1 << power);
        if (vstart < 0 || (uint64_t)vstart + nv > nverts_lump) { free(face_of); return bsp_bad(ctx, "dispinfo", "displacement %u verts are outside DISP_VERTS", i); }
        if (tstart < 0 || (uint64_t)tstart + nt > ntris_lump) { free(face_of); return bsp_bad(ctx, "dispinfo", "displacement %u triangles are outside DISP_TRIS", i); }

        nm_vec3 pts[4];
        for (int k = 0; k < 4; k++) {
            int32_t e = b->surfedges[f->first_edge + k];
            pts[k] = e < 0 ? b->vertices[b->edges[-(int64_t)e][1]] : b->vertices[b->edges[e][0]];
        }
        o->power = power;
        o->contents = rd32(d + 32);
        o->surface_flags = f->surface_flags;
        o->flags = min_tess < 0 ? (int32_t)((uint32_t)min_tess & 0x7FFFFFFFu) : 0;
        o->first_vert = (uint32_t)vcur;
        o->first_tri = (uint32_t)tcur;
        order_corners(pts, nm_v3(rdf(d), rdf(d + 4), rdf(d + 8)), o->corners);
        for (int k = 0; k < 10; k++) o->allowed_verts[k] = rd32(d + 136 + 4 * k);
        build_verts(o->corners, power, verts + 20 * (size_t)vstart, b->disp_verts + vcur);
        for (size_t k = 0; k < nv; k++) {
            nm_vec3 v = b->disp_verts[vcur + k];
            if (!isfinite(v.x) || !isfinite(v.y) || !isfinite(v.z)) { free(face_of); return bsp_bad(ctx, "disp_verts", "displacement %u vertex %zu is not finite", i, k); }
        }
        for (size_t k = 0; k < nt; k++) b->disp_tri_tags[tcur + k] = rd16(tris + 2 * ((size_t)tstart + k));
        vcur += nv;
        tcur += nt;
    }
    b->num_disp_verts = (uint32_t)vcur;
    b->num_disp_tris = (uint32_t)tcur;
    free(face_of);
    (void)tex_flags; (void)num_tex;
    if (unusable) nm_log(ctx, NM_WARN, "bsp: %u displacement(s) sit on a face without 4 edges; the engine builds no collision for them", unusable);
    return NM_OK;
}
