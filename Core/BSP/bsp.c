/* BSP loader: header, lump access (with LZMA), and validated copies of the geometry lumps.
 * Source of the layouts: source-sdk-2013/src/public/bspfile.h (structs) and hl2_src-2018/engine/modelloader.cpp
 * (compressed lumps). Host byte order is assumed little endian, like every PC Source game. */
#include "bsp_internal.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define HEADER_SIZE 1036
#define MAX_RAW_LUMP ((uint64_t)512 << 20)         /* a compressed or plain lump larger than this is damage */
#define MAX_LUMP_OUT ((uint64_t)1 << 30)

nm_status bsp_bad(nm_ctx *ctx, const char *lump, const char *fmt, ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    nm_log(ctx, NM_ERROR, "bsp: lump %s: %s", lump, msg);
    return NM_ERR_FORMAT;
}

nm_status bsp_read_range(bsp_src *s, uint64_t ofs, void *buf, size_t n)
{
    FILE *f = s->file;
    if (ofs > s->file_size || n > s->file_size - ofs) return NM_ERR_FORMAT;
    if (n == 0) return NM_OK;
    if (_fseeki64_(f, (long long)ofs, SEEK_SET) != 0 || fread(buf, 1, n, f) != n) return NM_ERR_IO;
    return NM_OK;
}

nm_status bsp_lump_read(bsp_src *s, int id, uint8_t **data, size_t *size)
{
    static const char names[] = "lump";
    const bsp_lump *l = &s->lump[id];
    *data = NULL;
    *size = 0;
    if (l->len < 0 || l->ofs < 0 || (uint64_t)l->len > MAX_RAW_LUMP) return bsp_bad(s->ctx, names, "%d: bad extent", id);
    if (l->len == 0) {
        *data = calloc(1, 8);
        return *data ? NM_OK : NM_ERR_MEMORY;
    }
    if ((uint64_t)l->ofs + (uint64_t)l->len > s->file_size) return bsp_bad(s->ctx, names, "%d: extends past the file", id);
    uint8_t *raw = malloc((size_t)l->len + 8);
    if (!raw) return NM_ERR_MEMORY;
    nm_status st = bsp_read_range(s, (uint64_t)l->ofs, raw, (size_t)l->len);
    if (st != NM_OK) { free(raw); return st; }
    memset(raw + l->len, 0, 8);
    if (l->four == 0) { *data = raw; *size = (size_t)l->len; return NM_OK; }

    /* Compressed: fourCC holds the uncompressed size; data starts with lzma_header_t (17 bytes). */
    if (l->len < 17 || memcmp(raw, "LZMA", 4) != 0) { free(raw); return bsp_bad(s->ctx, names, "%d: flagged compressed but no LZMA header", id); }
    uint32_t actual = rd32(raw + 4), lz = rd32(raw + 8);
    if (actual != l->four || actual > MAX_LUMP_OUT || lz > (uint32_t)l->len - 17 || actual > (uint64_t)lz * 16384u + 65536u) {
        free(raw);
        return bsp_bad(s->ctx, names, "%d: inconsistent LZMA header (size %u vs %u)", id, actual, l->four);
    }
    uint8_t *out = malloc((size_t)actual + 8);
    if (!out) { free(raw); return NM_ERR_MEMORY; }
    st = nm_lzma_decode(raw + 12, raw + 17, lz, out, actual);
    free(raw);
    if (st != NM_OK) { free(out); return bsp_bad(s->ctx, names, "%d: LZMA stream is damaged", id); }
    memset(out + actual, 0, 8);
    *data = out;
    *size = actual;
    return NM_OK;
}

/* Lump table: standard order is {ofs, len, ver, fourCC}; L4D2 swaps to {ver, ofs, len, fourCC}. */
static bool lumps_plausible(const bsp_lump *l, uint64_t fsize)
{
    for (int i = 0; i < NUM_LUMPS; i++) {
        if (l[i].len == 0) continue;
        if (l[i].ofs < HEADER_SIZE || l[i].len < 0 || (uint64_t)l[i].ofs > fsize || (uint64_t)l[i].len > fsize - (uint64_t)l[i].ofs)
            return false;
    }
    return true;
}

static nm_status read_header(bsp_src *s, nm_bsp *b)
{
    uint8_t h[HEADER_SIZE];
    nm_status st = bsp_read_range(s, 0, h, sizeof h);
    if (st != NM_OK) return st == NM_ERR_FORMAT ? bsp_bad(s->ctx, "header", "file is shorter than a BSP header") : st;
    if (memcmp(h, "VBSP", 4) != 0) return bsp_bad(s->ctx, "header", "not a VBSP file");
    b->version = rdi32(h + 4);
    if (b->version < 19 || b->version > 21) {
        nm_log(s->ctx, NM_ERROR, "bsp: version %d is not supported (19 to 21)", b->version);
        return NM_ERR_VERSION;
    }
    b->map_revision = rdi32(h + 8 + 64 * 16);
    bsp_lump std[NUM_LUMPS], alt[NUM_LUMPS];
    for (int i = 0; i < NUM_LUMPS; i++) {
        const uint8_t *p = h + 8 + 16 * i;
        std[i] = (bsp_lump){ rdi32(p), rdi32(p + 4), rdi32(p + 8), rd32(p + 12) };
        alt[i] = (bsp_lump){ rdi32(p + 4), rdi32(p + 8), rdi32(p), rd32(p + 12) };
    }
    if (lumps_plausible(std, s->file_size)) memcpy(s->lump, std, sizeof std);
    else if (lumps_plausible(alt, s->file_size)) { memcpy(s->lump, alt, sizeof alt); s->l4d2_order = true; }
    else return bsp_bad(s->ctx, "header", "lump table points outside the file");
    return NM_OK;
}

/* ---- validated lump readers ---- */

static bool finite3(const uint8_t *p) { return isfinite(rdf(p)) && isfinite(rdf(p + 4)) && isfinite(rdf(p + 8)); }

#define LOAD(id) do { st = bsp_lump_read(s, (id), &raw, &rsz); if (st != NM_OK) return st; } while (0)
#define TABLE(name, stride, cnt, ptr) do { \
        if (rsz % (stride)) { free(raw); return bsp_bad(s->ctx, name, "size %zu is not a multiple of %d", rsz, (int)(stride)); } \
        (cnt) = (uint32_t)(rsz / (stride)); \
        (ptr) = calloc((cnt) ? (cnt) : 1, sizeof *(ptr)); \
        if (!(ptr)) { free(raw); return NM_ERR_MEMORY; } } while (0)

static nm_status load_planes(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_PLANES);
    TABLE("planes", 20, b->num_planes, b->planes);
    for (uint32_t i = 0; i < b->num_planes; i++) {
        const uint8_t *p = raw + 20 * (size_t)i;
        if (!finite3(p) || !isfinite(rdf(p + 12))) { free(raw); return bsp_bad(s->ctx, "planes", "plane %u is not finite", i); }
        b->planes[i] = (nm_bsp_plane){ nm_v3(rdf(p), rdf(p + 4), rdf(p + 8)), rdf(p + 12), rdi32(p + 16) };
    }
    free(raw);
    return NM_OK;
}

static nm_status load_vertices(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_VERTEXES);
    TABLE("vertexes", 12, b->num_vertices, b->vertices);
    for (uint32_t i = 0; i < b->num_vertices; i++) {
        const uint8_t *p = raw + 12 * (size_t)i;
        if (!finite3(p)) { free(raw); return bsp_bad(s->ctx, "vertexes", "vertex %u is not finite", i); }
        b->vertices[i] = nm_v3(rdf(p), rdf(p + 4), rdf(p + 8));
    }
    free(raw);
    return NM_OK;
}

static nm_status load_edges(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_EDGES);
    TABLE("edges", 4, b->num_edges, b->edges);
    for (uint32_t i = 0; i < b->num_edges; i++) {
        b->edges[i][0] = rd16(raw + 4 * (size_t)i);
        b->edges[i][1] = rd16(raw + 4 * (size_t)i + 2);
    }
    free(raw);
    LOAD(L_SURFEDGES);
    TABLE("surfedges", 4, b->num_surfedges, b->surfedges);
    for (uint32_t i = 0; i < b->num_surfedges; i++) {
        int32_t e = rdi32(raw + 4 * (size_t)i);
        int64_t a = e < 0 ? -(int64_t)e : e;
        if (a >= (int64_t)b->num_edges) { free(raw); return bsp_bad(s->ctx, "surfedges", "surfedge %u names a missing edge", i); }
        b->surfedges[i] = e;
    }
    free(raw);
    return NM_OK;
}

static nm_status load_texinfo(bsp_src *s, int32_t **flags, uint32_t *count)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_TEXINFO);
    if (rsz % 72) { free(raw); return bsp_bad(s->ctx, "texinfo", "size %zu is not a multiple of 72", rsz); }
    *count = (uint32_t)(rsz / 72);
    *flags = calloc(*count ? *count : 1, sizeof **flags);
    if (!*flags) { free(raw); return NM_ERR_MEMORY; }
    for (uint32_t i = 0; i < *count; i++) (*flags)[i] = rdi32(raw + 72 * (size_t)i + 64);
    free(raw);
    return NM_OK;
}

static nm_status load_faces(bsp_src *s, nm_bsp *b, const int32_t *tex_flags, uint32_t num_tex, uint32_t num_dispinfo)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_FACES);
    TABLE("faces", 56, b->num_faces, b->faces);
    for (uint32_t i = 0; i < b->num_faces; i++) {
        const uint8_t *p = raw + 56 * (size_t)i;
        nm_bsp_face *f = &b->faces[i];
        int16_t ti = rdi16(p + 10), di = rdi16(p + 12), ne = rdi16(p + 8);
        f->plane = rd16(p);
        f->side = p[2];
        f->first_edge = rdi32(p + 4);
        f->num_edges = ne;
        f->dispinfo = di;
        if (f->plane >= b->num_planes) { free(raw); return bsp_bad(s->ctx, "faces", "face %u names a missing plane", i); }
        if (ne < 0 || f->first_edge < 0 || (uint64_t)f->first_edge + (uint64_t)ne > b->num_surfedges) {
            free(raw);
            return bsp_bad(s->ctx, "faces", "face %u edge range is outside surfedges", i);
        }
        /* Checked here, not per edge: map compilers leave garbage in edges that no face uses, edge 0 among them. */
        for (int32_t k = f->first_edge; k < f->first_edge + ne; k++) {
            const uint16_t *e = b->edges[b->surfedges[k] < 0 ? -(int64_t)b->surfedges[k] : b->surfedges[k]];
            if (e[0] < b->num_vertices && e[1] < b->num_vertices) continue;
            free(raw);
            return bsp_bad(s->ctx, "faces", "face %u names a missing vertex", i);
        }
        if (ti >= 0 && (uint32_t)ti >= num_tex) { free(raw); return bsp_bad(s->ctx, "faces", "face %u names a missing texinfo", i); }
        if (di < -1 || (di >= 0 && (uint32_t)di >= num_dispinfo)) {
            free(raw);
            return bsp_bad(s->ctx, "faces", "face %u names a missing displacement", i);
        }
        f->surface_flags = ti >= 0 ? tex_flags[ti] : 0;
    }
    free(raw);
    return NM_OK;
}

static nm_status load_leafs(bsp_src *s, nm_bsp *b, int32_t *ver)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_LEAFS);
    *ver = s->lump[L_LEAFS].ver;
    size_t stride = *ver == 0 ? 56 : 32;
    if (rsz % stride) {
        size_t other = stride == 56 ? 32 : 56;
        if (rsz % other) { free(raw); return bsp_bad(s->ctx, "leafs", "size %zu fits neither leaf version", rsz); }
        stride = other;
    }
    b->num_leafs = (uint32_t)(rsz / stride);
    b->leafs = calloc(b->num_leafs ? b->num_leafs : 1, sizeof *b->leafs);
    if (!b->leafs) { free(raw); return NM_ERR_MEMORY; }
    for (uint32_t i = 0; i < b->num_leafs; i++) {
        const uint8_t *p = raw + stride * i;
        b->leafs[i] = (nm_bsp_leaf){ rd32(p), rdi16(p + 4), (int16_t)(((rd16(p + 6) & 0x1FF) ^ 0x100) - 0x100), rd16(p + 24), rd16(p + 26) };
    }
    free(raw);
    return NM_OK;
}

static nm_status load_nodes(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_NODES);
    TABLE("nodes", 32, b->num_nodes, b->nodes);
    for (uint32_t i = 0; i < b->num_nodes; i++) {
        const uint8_t *p = raw + 32 * (size_t)i;
        nm_bsp_node *n = &b->nodes[i];
        n->plane = rdi32(p);
        n->children[0] = rdi32(p + 4);
        n->children[1] = rdi32(p + 8);
        if (n->plane < 0 || (uint32_t)n->plane >= b->num_planes) { free(raw); return bsp_bad(s->ctx, "nodes", "node %u names a missing plane", i); }
        for (int k = 0; k < 2; k++) {
            int64_t c = n->children[k];
            int64_t idx = c >= 0 ? c : -1 - c;
            if (idx >= (int64_t)(c >= 0 ? b->num_nodes : b->num_leafs)) {
                free(raw);
                return bsp_bad(s->ctx, "nodes", "node %u has a child outside the tree", i);
            }
        }
    }
    free(raw);
    return NM_OK;
}

/* No node may be reached twice from one model's root: that would be a cycle, and traces would never end. */
static nm_status check_tree(nm_ctx *ctx, const nm_bsp *b)
{
    uint32_t *stamp = calloc(b->num_nodes ? b->num_nodes : 1, sizeof *stamp);
    int32_t *stack = malloc(((size_t)b->num_nodes + 2) * sizeof *stack);
    if (!stamp || !stack) { free(stamp); free(stack); return NM_ERR_MEMORY; }
    nm_status st = NM_OK;
    for (uint32_t m = 0; m < b->num_models && st == NM_OK; m++) {
        int32_t head = b->models[m].headnode;
        if (head < 0) continue;
        size_t sp = 0;
        stack[sp++] = head;
        while (sp && st == NM_OK) {
            int32_t n = stack[--sp];
            if (stamp[n]) {
                if (stamp[n] == m + 1) st = bsp_bad(ctx, "nodes", "model %u: node %d is reached twice", m, n);
                continue;                                   /* shared with an already checked model */
            }
            stamp[n] = m + 1;
            for (int k = 0; k < 2; k++)
                if (b->nodes[n].children[k] >= 0) {
                    if (sp >= (size_t)b->num_nodes + 1) { st = bsp_bad(ctx, "nodes", "tree is deeper than it has nodes"); break; }
                    stack[sp++] = b->nodes[n].children[k];
                }
        }
    }
    free(stamp);
    free(stack);
    return st;
}

static nm_status load_brushes(bsp_src *s, nm_bsp *b, const int32_t *tex_flags, uint32_t num_tex)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_LEAFBRUSHES);
    TABLE("leafbrushes", 2, b->num_leafbrushes, b->leafbrushes);
    for (uint32_t i = 0; i < b->num_leafbrushes; i++) b->leafbrushes[i] = rd16(raw + 2 * (size_t)i);
    free(raw);

    LOAD(L_BRUSHSIDES);
    TABLE("brushsides", 8, b->num_brushsides, b->brushsides);
    for (uint32_t i = 0; i < b->num_brushsides; i++) {
        const uint8_t *p = raw + 8 * (size_t)i;
        int16_t ti = rdi16(p + 2);
        if (rd16(p) >= b->num_planes) { free(raw); return bsp_bad(s->ctx, "brushsides", "side %u names a missing plane", i); }
        if (ti >= 0 && (uint32_t)ti >= num_tex) { free(raw); return bsp_bad(s->ctx, "brushsides", "side %u names a missing texinfo", i); }
        b->brushsides[i] = (nm_bsp_brushside){ rd16(p), ti >= 0 ? tex_flags[ti] : 0, rdi16(p + 6) != 0 };
    }
    free(raw);

    LOAD(L_BRUSHES);
    TABLE("brushes", 12, b->num_brushes, b->brushes);
    for (uint32_t i = 0; i < b->num_brushes; i++) {
        const uint8_t *p = raw + 12 * (size_t)i;
        nm_bsp_brush *br = &b->brushes[i];
        *br = (nm_bsp_brush){ rdi32(p), rdi32(p + 4), rd32(p + 8) };
        if (br->first_side < 0 || br->num_sides < 0 || (uint64_t)br->first_side + (uint64_t)br->num_sides > b->num_brushsides) {
            free(raw);
            return bsp_bad(s->ctx, "brushes", "brush %u side range is outside brushsides", i);
        }
    }
    free(raw);

    for (uint32_t i = 0; i < b->num_leafbrushes; i++)
        if (b->leafbrushes[i] >= b->num_brushes) return bsp_bad(s->ctx, "leafbrushes", "entry %u names a missing brush", i);
    for (uint32_t i = 0; i < b->num_leafs; i++)
        if ((uint64_t)b->leafs[i].first_leafbrush + b->leafs[i].num_leafbrushes > b->num_leafbrushes)
            return bsp_bad(s->ctx, "leafs", "leaf %u brush range is outside leafbrushes", i);
    return NM_OK;
}

static nm_status load_models(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_MODELS);
    TABLE("models", 48, b->num_models, b->models);
    if (b->num_models == 0) { free(raw); return bsp_bad(s->ctx, "models", "the map has no world model"); }
    for (uint32_t i = 0; i < b->num_models; i++) {
        const uint8_t *p = raw + 48 * (size_t)i;
        nm_bsp_model *m = &b->models[i];
        *m = (nm_bsp_model){ nm_v3(rdf(p), rdf(p + 4), rdf(p + 8)), nm_v3(rdf(p + 12), rdf(p + 16), rdf(p + 20)),
                             nm_v3(rdf(p + 24), rdf(p + 28), rdf(p + 32)), rdi32(p + 36), rdi32(p + 40), rdi32(p + 44) };
        int64_t h = m->headnode;
        bool head_ok = h >= 0 ? h < (int64_t)b->num_nodes : (-1 - h) < (int64_t)b->num_leafs;
        if (!head_ok) { free(raw); return bsp_bad(s->ctx, "models", "model %u has a headnode outside the tree", i); }
        if (m->first_face < 0 || m->num_faces < 0 || (uint64_t)m->first_face + (uint64_t)m->num_faces > b->num_faces) {
            free(raw);
            return bsp_bad(s->ctx, "models", "model %u face range is outside faces", i);
        }
    }
    free(raw);
    return NM_OK;
}

static nm_status load_vis(bsp_src *s, nm_bsp *b)
{
    uint8_t *raw; size_t rsz; nm_status st;
    LOAD(L_VISIBILITY);
    if (rsz == 0) { free(raw); return NM_OK; }
    if (rsz < 4) { free(raw); return bsp_bad(s->ctx, "visibility", "too short"); }
    int32_t nc = rdi32(raw);
    if (nc < 0 || (uint64_t)nc > 65536 || rsz < 4 + 8 * (size_t)nc) { free(raw); return bsp_bad(s->ctx, "visibility", "bad cluster count %d", nc); }
    for (int32_t i = 0; i < nc; i++) {
        int32_t o = rdi32(raw + 4 + 8 * (size_t)i);
        if (o < 0 || (size_t)o >= rsz) { free(raw); return bsp_bad(s->ctx, "visibility", "cluster %d offset is outside the lump", i); }
    }
    b->num_clusters = nc;
    b->vis = raw;
    b->vis_size = rsz;
    return NM_OK;
}

static nm_status load_raw(bsp_src *s, int id, uint8_t **dst, size_t *dst_size)
{
    uint8_t *raw; size_t rsz;
    nm_status st = bsp_lump_read(s, id, &raw, &rsz);
    if (st != NM_OK) return st;
    if (rsz == 0) { free(raw); return NM_OK; }
    *dst = raw;
    *dst_size = rsz;
    return NM_OK;
}

/* Maps with their own content carry over 1 GB here, of which only model collision is ever needed. */
static nm_status find_pak(bsp_src *s, nm_bsp *b, const char *path)
{
    const bsp_lump *l = &s->lump[L_PAKFILE];
    b->path = malloc(strlen(path) + 1);
    if (!b->path) return NM_ERR_MEMORY;
    strcpy(b->path, path);
    if (l->four) {
        size_t size = 0;
        const nm_status st = load_raw(s, L_PAKFILE, &b->pak, &size);
        b->pak_size = size;
        return st;
    }
    b->pak_ofs = (uint64_t)l->ofs;                  /* inside the file: read_header has checked it */
    b->pak_size = (uint64_t)l->len;
    return NM_OK;
}

nm_status nm_bsp_mount_pak(const nm_bsp *b, nm_content *content)
{
    if (!b->pak_size) return NM_OK;
    return b->pak ? nm_content_mount_zip(content, b->pak, (size_t)b->pak_size)
                  : nm_content_mount_zip_at(content, b->path, b->pak_ofs, b->pak_size);
}

nm_status nm_bsp_load(nm_ctx *ctx, const char *path, nm_bsp **out)
{
    *out = NULL;
    FILE *f = nm_fopen(path, "rb");
    if (!f) { nm_log(ctx, NM_ERROR, "bsp: cannot open %s", path); return NM_ERR_IO; }
    bsp_src s = { .ctx = ctx, .file = f };
    nm_bsp *b = calloc(1, sizeof *b);
    bsp_arena *a = calloc(1, sizeof *a);
    nm_status st = NM_OK;
    uint8_t *raw = NULL;
    size_t rsz = 0;
    int32_t *tex_flags = NULL;
    uint32_t num_tex = 0, num_di = 0;
    uint8_t *di_raw = NULL, *dv_raw = NULL, *dt_raw = NULL;
    size_t di_size = 0, dv_size = 0, dt_size = 0;
    int32_t leaf_ver = 0;
    if (!b || !a) { st = NM_ERR_MEMORY; goto done; }
    b->arena = a;
    if (_fseeki64_(f, 0, SEEK_END) != 0) { st = NM_ERR_IO; goto done; }
    long long fs = _ftelli64_(f);
    if (fs < 0) { st = NM_ERR_IO; goto done; }
    s.file_size = (uint64_t)fs;
    b->file_size = s.file_size;

#define STEP(x) do { st = (x); if (st != NM_OK) goto done; } while (0)
    STEP(read_header(&s, b));
    STEP(load_planes(&s, b));
    STEP(load_vertices(&s, b));
    STEP(load_edges(&s, b));
    STEP(load_texinfo(&s, &tex_flags, &num_tex));
    STEP(bsp_lump_read(&s, L_DISPINFO, &di_raw, &di_size));
    if (di_size % 176) { st = bsp_bad(ctx, "dispinfo", "size %zu is not a multiple of 176", di_size); goto done; }
    num_di = (uint32_t)(di_size / 176);
    STEP(load_leafs(&s, b, &leaf_ver));
    STEP(load_nodes(&s, b));
    STEP(load_faces(&s, b, tex_flags, num_tex, num_di));
    STEP(load_models(&s, b));
    STEP(check_tree(ctx, b));
    STEP(load_brushes(&s, b, tex_flags, num_tex));
    STEP(bsp_lump_read(&s, L_DISP_VERTS, &dv_raw, &dv_size));
    STEP(bsp_lump_read(&s, L_DISP_TRIS, &dt_raw, &dt_size));
    STEP(bsp_build_disps(ctx, b, tex_flags, num_tex, di_raw, di_size, dv_raw, dv_size, dt_raw, dt_size));
    STEP(load_vis(&s, b));
    STEP(find_pak(&s, b, path));
    STEP(load_raw(&s, L_PHYSCOLLIDE, &b->phys, &b->phys_size));
    STEP(bsp_lump_read(&s, L_ENTITIES, &raw, &rsz));
    st = bsp_parse_entities(ctx, a, raw, rsz, b);
    if (st != NM_OK) goto done;
    STEP(bsp_load_props(&s, a, b));
    nm_log(ctx, NM_DEBUG, "bsp: %s version %d, %u leafs (v%d), %u faces, %u displacements, %u props", path, b->version,
           b->num_leafs, leaf_ver, b->num_faces, b->num_disps, b->num_props);
#undef STEP
done:
    free(raw); free(tex_flags); free(di_raw); free(dv_raw); free(dt_raw);
    fclose(f);
    if (st != NM_OK) { nm_bsp_free(b); return st; }
    *out = b;
    return NM_OK;
}

void nm_bsp_free(nm_bsp *b)
{
    if (!b) return;
    free(b->planes); free(b->nodes); free(b->leafs); free(b->leafbrushes); free(b->brushes); free(b->brushsides);
    free(b->models); free(b->vertices); free(b->edges); free(b->surfedges); free(b->faces); free(b->disps);
    free(b->disp_verts); free(b->disp_tri_tags); free(b->props); free(b->prop_models); free(b->entities);
    free(b->kvs); free(b->vis); free(b->pak); free(b->path); free(b->phys);
    bsp_arena *a = b->arena;
    if (a) { free(a->entity_text); free(a->prop_names); free(a); }
    free(b);
}

/* ---- queries ---- */

static int ci_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y || !x) return x - y;
    }
}

const char *nm_bsp_value(const nm_bsp *bsp, const nm_bsp_entity *e, const char *key, const char *fallback)
{
    for (uint32_t i = 0; i < e->num_kv; i++)
        if (!ci_cmp(bsp->kvs[e->first_kv + i].key, key)) return bsp->kvs[e->first_kv + i].value;
    return fallback;
}

nm_vec3 nm_bsp_vec(const nm_bsp *bsp, const nm_bsp_entity *e, const char *key, nm_vec3 fallback)
{
    const char *v = nm_bsp_value(bsp, e, key, NULL);
    if (!v) return fallback;
    char *end;
    float c[3];
    for (int i = 0; i < 3; i++) {
        c[i] = strtof(v, &end);
        if (end == v) return fallback;
        v = end;
    }
    return nm_v3(c[0], c[1], c[2]);
}

int32_t nm_bsp_point_leaf(const nm_bsp *bsp, nm_vec3 p)
{
    if (!bsp->num_models) return -1;
    int32_t n = bsp->models[0].headnode;
    for (uint32_t guard = 0; n >= 0 && guard <= bsp->num_nodes; guard++) {
        const nm_bsp_node *nd = &bsp->nodes[n];
        const nm_bsp_plane *pl = &bsp->planes[nd->plane];
        float d;
        if (pl->type == 0) d = p.x - pl->dist;
        else if (pl->type == 1) d = p.y - pl->dist;
        else if (pl->type == 2) d = p.z - pl->dist;
        else d = nm_dot(p, pl->normal) - pl->dist;
        n = nd->children[d < 0 ? 1 : 0];
    }
    return n < 0 ? -1 - n : -1;
}

void nm_bsp_pvs(const nm_bsp *bsp, int cluster, uint8_t *row)
{
    size_t bytes = ((size_t)bsp->num_clusters + 7) / 8;
    if (!bsp->vis || cluster < 0 || cluster >= bsp->num_clusters) { memset(row, 0xFF, bytes); return; }
    memset(row, 0, bytes);
    size_t in = (size_t)rdi32(bsp->vis + 4 + 8 * (size_t)cluster), out = 0;
    while (out < bytes && in < bsp->vis_size) {
        if (bsp->vis[in]) { row[out++] = bsp->vis[in++]; continue; }
        if (in + 1 >= bsp->vis_size) break;
        out += bsp->vis[in + 1];                           /* a zero byte is followed by a run length */
        in += 2;
    }
}
