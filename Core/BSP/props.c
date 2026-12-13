/* Static props: game lump 'sprp' (source-sdk-2013/src/public/gamebspfile.h, hl2_src-2018/engine/staticpropmgr.cpp).
 * Versions 4 to 11 share their first fields; the record stride is taken from the lump itself. */
#include "bsp_internal.h"
#include <math.h>
#include <stdlib.h>

#define SPRP_ID 0x73707270u      /* 'sprp' */
#define GAMELUMP_COMPRESSED 1

static size_t known_stride(unsigned version)
{
    switch (version) {
    case 4: return 56;
    case 5: return 60;
    case 6: return 64;
    case 7: case 8: case 9: case 10: return 72;   /* 9 may be larger in other games; measured 7 and 10 only */
    default: return 0;
    }
}

/* Returns the (decompressed) payload of the 'sprp' game lump, or NULL data when the map has none. */
static nm_status read_sprp(bsp_src *s, uint8_t **data, size_t *size, unsigned *version)
{
    const bsp_lump *gl = &s->lump[L_GAME_LUMP];
    *data = NULL;
    *size = 0;
    if (gl->len < 4) return NM_OK;
    if (gl->four) { nm_log(s->ctx, NM_WARN, "bsp: game lump is compressed as a whole; static props skipped"); return NM_OK; }
    uint8_t cnt[4];
    nm_status st = bsp_read_range(s, (uint64_t)gl->ofs, cnt, 4);
    if (st != NM_OK) return st;
    int32_t n = rdi32(cnt);
    if (n < 0 || n > 1024 || 4 + 16 * (int64_t)n > gl->len) return bsp_bad(s->ctx, "gamelump", "bad entry count %d", n);
    uint8_t *tab = malloc(16 * (size_t)n + 16);
    if (!tab) return NM_ERR_MEMORY;
    st = bsp_read_range(s, (uint64_t)gl->ofs + 4, tab, 16 * (size_t)n);
    if (st != NM_OK) { free(tab); return st; }
    /* Entry offsets are file offsets; some games store them relative to the lump instead. */
    uint64_t base = 0;
    for (int pass = 0; pass < 2; pass++) {
        bool ok = true;
        for (int i = 0; i < n; i++) {
            int64_t o = rdi32(tab + 16 * i + 8), l = rdi32(tab + 16 * i + 12);
            if (o < 0 || l < 0 || (uint64_t)o + base > s->file_size) ok = false;
            (void)l;
        }
        if (ok) break;
        base = (uint64_t)gl->ofs;
    }
    for (int i = 0; i < n && st == NM_OK; i++) {
        const uint8_t *e = tab + 16 * i;
        if (rd32(e) != SPRP_ID) continue;
        uint16_t flags = rd16(e + 4);
        *version = rd16(e + 6);
        int64_t ofs = (int64_t)rdi32(e + 8) + (int64_t)base, len = rdi32(e + 12);
        if (len < 0 || len > ((int64_t)1 << 30)) { st = bsp_bad(s->ctx, "gamelump", "sprp length %lld", (long long)len); break; }
        uint64_t disk = (uint64_t)len;
        if (flags & GAMELUMP_COMPRESSED) {
            if (i + 1 >= n) { st = bsp_bad(s->ctx, "gamelump", "compressed sprp has no terminator entry"); break; }
            int64_t next = (int64_t)rdi32(e + 16 + 8) + (int64_t)base;
            if (next < ofs || next - ofs > ((int64_t)1 << 30)) { st = bsp_bad(s->ctx, "gamelump", "bad compressed size"); break; }
            disk = (uint64_t)(next - ofs);
        }
        if (ofs < 0 || (uint64_t)ofs > s->file_size || disk > s->file_size - (uint64_t)ofs) {
            st = bsp_bad(s->ctx, "gamelump", "sprp lies outside the file");   /* before any allocation sized by the file */
            break;
        }
        uint8_t *buf = malloc((size_t)disk + 8);
        if (!buf) { st = NM_ERR_MEMORY; break; }
        st = bsp_read_range(s, (uint64_t)ofs, buf, (size_t)disk);
        if (st != NM_OK) { free(buf); if (st == NM_ERR_FORMAT) st = bsp_bad(s->ctx, "gamelump", "sprp lies outside the file"); break; }
        if (flags & GAMELUMP_COMPRESSED) {
            if (disk < 17 || memcmp(buf, "LZMA", 4) || rd32(buf + 4) != (uint32_t)len || rd32(buf + 8) > disk - 17) {
                free(buf);
                st = bsp_bad(s->ctx, "gamelump", "compressed sprp has no matching LZMA header");
                break;
            }
            if ((uint64_t)len > (uint64_t)rd32(buf + 8) * 16384u + 65536u) {      /* beyond what LZMA can expand */
                free(buf);
                st = bsp_bad(s->ctx, "gamelump", "compressed sprp claims an impossible size");
                break;
            }
            uint8_t *out = malloc((size_t)len + 8);
            if (!out) { free(buf); st = NM_ERR_MEMORY; break; }
            st = nm_lzma_decode(buf + 12, buf + 17, rd32(buf + 8), out, (size_t)len);
            free(buf);
            if (st != NM_OK) { free(out); st = bsp_bad(s->ctx, "gamelump", "sprp LZMA stream is damaged"); break; }
            buf = out;
        }
        memset(buf + len, 0, 8);
        *data = buf;
        *size = (size_t)len;
        break;
    }
    free(tab);
    return st;
}

nm_status bsp_load_props(bsp_src *s, bsp_arena *a, nm_bsp *b)
{
    uint8_t *d;
    size_t size;
    unsigned version = 0;
    nm_status st = read_sprp(s, &d, &size, &version);
    if (st != NM_OK || !d) return st;
    size_t pos = 0;
    if (size < 12) { free(d); return bsp_bad(s->ctx, "sprp", "too short"); }
    int32_t dict = rdi32(d);
    pos = 4;
    if (dict < 0 || (uint64_t)dict > 65536 || (uint64_t)dict * 128 > size - pos) { free(d); return bsp_bad(s->ctx, "sprp", "bad model dictionary size %d", dict); }
    a->prop_names = malloc((size_t)dict * 128 + 1);
    b->prop_models = calloc(dict ? (size_t)dict : 1, sizeof *b->prop_models);
    if (!a->prop_names || !b->prop_models) { free(d); return NM_ERR_MEMORY; }
    memcpy(a->prop_names, d + pos, (size_t)dict * 128);
    for (int32_t i = 0; i < dict; i++) {
        a->prop_names[(size_t)i * 128 + 127] = 0;
        b->prop_models[i] = a->prop_names + (size_t)i * 128;
    }
    b->num_prop_models = (uint32_t)dict;
    pos += (size_t)dict * 128;
    if (size - pos < 4) { free(d); return bsp_bad(s->ctx, "sprp", "missing leaf count"); }
    int32_t leaves = rdi32(d + pos);
    pos += 4;
    if (leaves < 0 || (uint64_t)leaves * 2 > size - pos) { free(d); return bsp_bad(s->ctx, "sprp", "bad leaf count %d", leaves); }
    pos += (size_t)leaves * 2;
    if (size - pos < 4) { free(d); return bsp_bad(s->ctx, "sprp", "missing prop count"); }
    int32_t count = rdi32(d + pos);
    pos += 4;
    size_t rem = size - pos;
    if (count < 0 || (uint64_t)count > rem / 56) { free(d); return bsp_bad(s->ctx, "sprp", "bad prop count %d", count); }
    if (count == 0) { free(d); return NM_OK; }
    size_t stride = rem / (size_t)count;
    if (rem % (size_t)count) {
        size_t k = known_stride(version);
        if (!k || k * (size_t)count > rem) { free(d); return bsp_bad(s->ctx, "sprp", "%d props in %zu bytes fit no record size (version %u)", count, rem, version); }
        nm_log(s->ctx, NM_WARN, "bsp: sprp version %u: %zu spare bytes after the props, record size %zu assumed", version, rem - k * (size_t)count, k);
        stride = k;
    }
    if (stride < 56) { free(d); return bsp_bad(s->ctx, "sprp", "record size %zu is smaller than any known version", stride); }
    b->props = calloc((size_t)count, sizeof *b->props);
    if (!b->props) { free(d); return NM_ERR_MEMORY; }
    b->num_props = (uint32_t)count;
    for (int32_t i = 0; i < count; i++) {
        const uint8_t *p = d + pos + stride * (size_t)i;
        nm_bsp_prop *r = &b->props[i];
        r->origin = nm_v3(rdf(p), rdf(p + 4), rdf(p + 8));
        r->angles = nm_v3(rdf(p + 12), rdf(p + 16), rdf(p + 20));
        r->model = rd16(p + 24);
        r->solid = p[30];
        r->flags = stride < 72 ? p[31] : rd32(p + 64);
        r->scale = 1.0f;
        if (version >= 11 && stride >= 76) {
            float sc = rdf(p + stride - 4);
            if (isfinite(sc) && sc > 0.001f && sc < 1000.0f) r->scale = sc;
        }
        if (r->model >= b->num_prop_models || !isfinite(r->origin.x) || !isfinite(r->origin.y) || !isfinite(r->origin.z) ||
            !isfinite(r->angles.x) || !isfinite(r->angles.y) || !isfinite(r->angles.z)) {
            free(d);
            return bsp_bad(s->ctx, "sprp", "prop %d has a bad model index or position", i);
        }
    }
    free(d);
    return NM_OK;
}
