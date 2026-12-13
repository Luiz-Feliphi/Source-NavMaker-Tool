/* Private to nm_bsp. Lump numbers: source-sdk-2013/src/public/bspfile.h. */
#ifndef NM_BSP_INTERNAL_H
#define NM_BSP_INTERNAL_H
#include "navmaker/nm_bsp.h"
#include "navmaker/nm_content.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define _fseeki64_(f, o, w) _fseeki64(f, o, w)
#define _ftelli64_(f) _ftelli64(f)
#else
#define _fseeki64_(f, o, w) fseeko(f, (off_t)(o), w)
#define _ftelli64_(f) ((long long)ftello(f))
#endif

enum {
    L_ENTITIES = 0, L_PLANES = 1, L_VERTEXES = 3, L_VISIBILITY = 4, L_NODES = 5, L_TEXINFO = 6, L_FACES = 7,
    L_LEAFS = 10, L_EDGES = 12, L_SURFEDGES = 13, L_MODELS = 14, L_LEAFBRUSHES = 17, L_BRUSHES = 18,
    L_BRUSHSIDES = 19, L_DISPINFO = 26, L_PHYSCOLLIDE = 29, L_DISP_VERTS = 33, L_GAME_LUMP = 35, L_PAKFILE = 40,
    L_DISP_TRIS = 48, NUM_LUMPS = 64
};

typedef struct { int32_t ofs, len, ver; uint32_t four; } bsp_lump;

typedef struct {
    nm_ctx *ctx;
    void *file;                    /* FILE* */
    uint64_t file_size;
    bsp_lump lump[NUM_LUMPS];
    bool l4d2_order;
} bsp_src;

typedef struct { char *entity_text; char *prop_names; } bsp_arena;

nm_status bsp_bad(nm_ctx *ctx, const char *lump, const char *fmt, ...) __attribute__((format(gnu_printf, 3, 4)));
/* Reads (and decompresses) lump `id` into a malloc'd buffer with 8 zero bytes after the data. */
nm_status bsp_lump_read(bsp_src *s, int id, uint8_t **data, size_t *size);
nm_status bsp_read_range(bsp_src *s, uint64_t ofs, void *buf, size_t n);

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline int32_t  rdi32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline int16_t  rdi16(const uint8_t *p) { int16_t v; memcpy(&v, p, 2); return v; }
static inline float    rdf(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }

/* entities.c */
nm_status bsp_parse_entities(nm_ctx *ctx, bsp_arena *a, const uint8_t *text, size_t size, nm_bsp *b);
/* props.c: reads the static prop game lump straight from the file. */
nm_status bsp_load_props(bsp_src *s, bsp_arena *a, nm_bsp *b);
/* disp.c: needs vertices, edges, surfedges, faces already validated. dispinfo/verts/tris are raw lump bytes. */
nm_status bsp_build_disps(nm_ctx *ctx, nm_bsp *b, const int32_t *tex_flags, uint32_t num_tex,
                          const uint8_t *info, size_t info_size, const uint8_t *verts, size_t verts_size,
                          const uint8_t *tris, size_t tris_size);

#endif
