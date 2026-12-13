/* Mounts (loose folder, VPK, GMA, zip) and the lookup/read path over them. */
#include "content_internal.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ENTRY_BYTES ((uint64_t)1 << 30)
#define VPK_IN_DIR 0x7FFF

typedef struct {
    uint32_t key;                 /* offset into the mount's string pool */
    uint16_t method, arch;
    uint32_t size, csize, pre_len;
    uint64_t ofs, pre_ofs;
} entry;

typedef enum { K_DIR, K_VPK, K_GMA, K_ZIP } kind;

typedef struct {
    kind kind;
    char *id;                     /* normalised source path, to refuse mounting twice */
    char *path;                   /* folder, dir VPK, GMA file, file that holds a zip */
    char *vpk_base;               /* VPK: path without "_dir.vpk" */
    uint64_t data_base;           /* VPK: where archive 0x7FFF data starts in the dir file; zip: its start */
    uint8_t *mem; size_t mem_size;/* zip given as memory, or a compressed GMA once it was read; size of any zip */
    bool packed;                  /* GMA inside an LZMA stream */
    entry *e; uint32_t n, cap;
    char *pool; size_t pool_len, pool_cap;
    uint32_t *table; uint32_t mask;
} mount;

struct nm_content { nm_ctx *ctx; mount *m; size_t n, cap; };

nm_content *nm_content_create(nm_ctx *ctx)
{
    nm_content *c = calloc(1, sizeof *c);
    if (c) c->ctx = ctx;
    return c;
}

static void mount_free(mount *m)
{
    free(m->id); free(m->path); free(m->vpk_base); free(m->mem);
    free(m->e); free(m->pool); free(m->table);
}

void nm_content_destroy(nm_content *c)
{
    if (!c) return;
    for (size_t i = 0; i < c->n; i++) mount_free(&c->m[i]);
    free(c->m);
    free(c);
}

static char *dupstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* Canonical id of a source path: lower case, forward slashes, no trailing slash. A drive path keeps its colon. */
static char *make_id(const char *path)
{
    size_t n = strlen(path);
    char *id = malloc(n + 1);
    if (!id) return NULL;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        char ch = path[i] == '\\' ? '/' : path[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        if (ch == '/' && k && id[k - 1] == '/') continue;
        id[k++] = ch;
    }
    while (k > 1 && id[k - 1] == '/') k--;
    id[k] = 0;
    return id;
}

nm_ctx *nm_content_ctx(const nm_content *c) { return c->ctx; }

bool nm_content_has(const nm_content *c, const char *path)
{
    char *id = make_id(path);
    bool found = false;
    for (size_t i = 0; id && i < c->n && !found; i++) found = !strcmp(c->m[i].id, id);
    free(id);
    return found;
}

/* ---- per-mount index ---- */

static nm_status idx_add(mount *m, const char *key, size_t klen, const entry *tpl)
{
    if (m->n == m->cap) {
        uint32_t cap = m->cap ? m->cap * 2 : 1024;
        entry *t = realloc(m->e, (size_t)cap * sizeof *t);
        if (!t) return NM_ERR_MEMORY;
        m->e = t;
        m->cap = cap;
    }
    if (m->pool_len + klen + 1 > m->pool_cap) {
        size_t cap = m->pool_cap ? m->pool_cap * 2 : 1 << 16;
        while (cap < m->pool_len + klen + 1) cap *= 2;
        if (cap > 0xFFFFFFF0u) return NM_ERR_MEMORY;
        char *t = realloc(m->pool, cap);
        if (!t) return NM_ERR_MEMORY;
        m->pool = t;
        m->pool_cap = cap;
    }
    entry *e = &m->e[m->n++];
    *e = *tpl;
    e->key = (uint32_t)m->pool_len;
    memcpy(m->pool + m->pool_len, key, klen);
    m->pool[m->pool_len + klen] = 0;
    m->pool_len += klen + 1;
    return NM_OK;
}

static const entry *idx_find(const mount *m, const char *norm)
{
    if (!m->table) return NULL;
    for (uint32_t i = nm_hash_path(norm) & m->mask;; i = (i + 1) & m->mask) {
        uint32_t v = m->table[i];
        if (!v) return NULL;
        if (!strcmp(m->pool + m->e[v - 1].key, norm)) return &m->e[v - 1];
    }
}

static nm_status idx_seal(mount *m)
{
    uint32_t size = 16;
    while (size < m->n * 2u) size <<= 1;
    m->table = calloc(size, sizeof *m->table);
    if (!m->table) return NM_ERR_MEMORY;
    m->mask = size - 1;
    for (uint32_t k = 0; k < m->n; k++) {
        const char *key = m->pool + m->e[k].key;
        uint32_t i = nm_hash_path(key) & m->mask;
        for (;; i = (i + 1) & m->mask) {
            if (!m->table[i]) { m->table[i] = k + 1; break; }
            if (!strcmp(m->pool + m->e[m->table[i] - 1].key, key)) break;   /* first entry wins */
        }
    }
    return NM_OK;
}

static nm_status push_mount(nm_content *c, mount *m)
{
    if (c->n == c->cap) {
        size_t cap = c->cap ? c->cap * 2 : 16;
        mount *t = realloc(c->m, cap * sizeof *t);
        if (!t) { mount_free(m); return NM_ERR_MEMORY; }
        c->m = t;
        c->cap = cap;
    }
    c->m[c->n++] = *m;
    return NM_OK;
}

/* Little-endian cursor over untrusted bytes. */
typedef struct { const uint8_t *p; size_t n, pos; bool err; } cur;

static uint64_t cur_get(cur *c, int bytes)
{
    if (c->err || c->n - c->pos < (size_t)bytes) { c->err = true; return 0; }
    uint64_t v = 0;
    for (int i = bytes - 1; i >= 0; i--) v = v << 8 | c->p[c->pos + (size_t)i];
    c->pos += (size_t)bytes;
    return v;
}

/* NUL-terminated string inside the buffer, or NULL. */
static const char *cur_str(cur *c)
{
    if (c->err) return NULL;
    const uint8_t *z = memchr(c->p + c->pos, 0, c->n - c->pos);
    if (!z) { c->err = true; return NULL; }
    const char *s = (const char *)c->p + c->pos;
    c->pos = (size_t)(z - c->p) + 1;
    return s;
}

/* ---- loose folder ---- */

nm_status nm_content_mount_dir(nm_content *c, const char *path)
{
    if (nm_path_kind(path) != 2) return NM_ERR_IO;
    if (nm_content_has(c, path)) return NM_OK;
    mount m = { .kind = K_DIR, .id = make_id(path), .path = dupstr(path) };
    if (!m.id || !m.path) { mount_free(&m); return NM_ERR_MEMORY; }
    size_t n = strlen(m.path);
    while (n > 1 && (m.path[n - 1] == '/' || m.path[n - 1] == '\\')) m.path[--n] = 0;
    return push_mount(c, &m);
}

/* ---- VPK ---- */

static nm_status vpk_parse_tree(mount *m, const uint8_t *tree, size_t tree_size, uint64_t tree_ofs)
{
    cur cu = { tree, tree_size, 0, false };
    char key[1024];
    for (const char *ext; (ext = cur_str(&cu)) && *ext;) {
        for (const char *dir; (dir = cur_str(&cu)) && *dir;) {
            for (const char *name; (name = cur_str(&cu)) && *name;) {
                entry e = { 0 };
                (void)cur_get(&cu, 4);                                  /* crc */
                e.pre_len = (uint32_t)cur_get(&cu, 2);
                e.arch = (uint16_t)cur_get(&cu, 2);
                e.ofs = cur_get(&cu, 4);
                e.size = (uint32_t)cur_get(&cu, 4);
                if (cur_get(&cu, 2) != 0xFFFF) return NM_ERR_FORMAT;
                e.pre_ofs = tree_ofs + cu.pos;
                if (cu.err || cu.n - cu.pos < e.pre_len) return NM_ERR_FORMAT;
                cu.pos += e.pre_len;
                const char *d = strcmp(dir, " ") ? dir : "", *x = strcmp(ext, " ") ? ext : "";
                int k = snprintf(key, sizeof key, "%s%s%s%s%s", d, *d ? "/" : "", strcmp(name, " ") ? name : "",
                                 *x ? "." : "", x);
                char norm[1024];
                size_t nl = k > 0 && (size_t)k < sizeof key ? nm_norm_path(key, norm, sizeof norm) : 0;
                if (!nl) continue;
                nm_status st = idx_add(m, norm, nl, &e);
                if (st != NM_OK) return st;
            }
            if (cu.err) return NM_ERR_FORMAT;
        }
        if (cu.err) return NM_ERR_FORMAT;
    }
    return cu.err ? NM_ERR_FORMAT : NM_OK;
}

nm_status nm_content_mount_vpk(nm_content *c, const char *path)
{
    if (nm_content_has(c, path)) return NM_OK;
    FILE *f = nm_fopen(path, "rb");
    if (!f) return NM_ERR_IO;
    uint8_t hd[28];
    size_t got = fread(hd, 1, sizeof hd, f);
    fseek(f, 0, SEEK_END);
    long long fsize = (long long)ftell(f);
    fclose(f);
    if (got < 12) return NM_ERR_FORMAT;
    cur h = { hd, got, 0, false };
    if (cur_get(&h, 4) != 0x55AA1234u) return NM_ERR_FORMAT;
    uint32_t ver = (uint32_t)cur_get(&h, 4), tree = (uint32_t)cur_get(&h, 4), hdr = 12;
    if (ver == 2) hdr = 28;
    else if (ver != 1) return NM_ERR_VERSION;
    if (got < hdr || fsize < 0 || (uint64_t)tree > (uint64_t)fsize - hdr) return NM_ERR_FORMAT;

    uint8_t *buf = malloc(tree ? tree : 1);
    if (!buf) return NM_ERR_MEMORY;
    nm_status st = nm_read_at(path, hdr, buf, tree);
    mount m = { .kind = K_VPK, .id = make_id(path), .path = dupstr(path), .data_base = (uint64_t)hdr + tree };
    size_t pl = strlen(path);
    m.vpk_base = dupstr(path);
    if (m.vpk_base) m.vpk_base[pl - (nm_ends_with(path, "_dir.vpk") ? 8 : nm_ends_with(path, ".vpk") ? 4 : 0)] = 0;
    if (!m.id || !m.path || !m.vpk_base) st = NM_ERR_MEMORY;
    if (st == NM_OK) st = vpk_parse_tree(&m, buf, tree, hdr);
    free(buf);
    if (st == NM_OK) st = idx_seal(&m);
    if (st != NM_OK) { mount_free(&m); return st; }
    return push_mount(c, &m);
}

/* ---- GMA ---- */

static nm_status gma_parse(mount *m, const uint8_t *hdr, size_t hdr_size)
{
    cur cu = { hdr, hdr_size, 0, false };
    if (cur_get(&cu, 4) != 0x44414D47u) return NM_ERR_FORMAT;                /* "GMAD" */
    uint32_t ver = (uint32_t)cur_get(&cu, 1);
    if (ver < 1 || ver > 3) return NM_ERR_VERSION;
    cur_get(&cu, 8); cur_get(&cu, 8);                                          /* steam id, timestamp */
    if (ver > 1)                                                               /* required content, ends with "" */
        for (const char *s; (s = cur_str(&cu)) && *s;) {}
    cur_str(&cu); cur_str(&cu); cur_str(&cu);                                  /* name, description, author */
    cur_get(&cu, 4);                                                           /* addon version */
    uint64_t data = 0;
    char norm[1024];
    while (!cu.err && cur_get(&cu, 4) != 0) {
        const char *name = cur_str(&cu);
        uint64_t size = cur_get(&cu, 8);
        cur_get(&cu, 4);                                                       /* crc */
        if (cu.err) break;
        entry e = { .size = (uint32_t)size, .ofs = data };
        data += size;
        if (size > MAX_ENTRY_BYTES) return NM_ERR_FORMAT;
        size_t nl = nm_norm_path(name, norm, sizeof norm);
        if (nl) {
            nm_status st = idx_add(m, norm, nl, &e);
            if (st != NM_OK) return st;
        }
    }
    if (cu.err) return NM_ERR_FORMAT;
    for (uint32_t i = 0; i < m->n; i++) m->e[i].ofs += cu.pos;               /* data follows the table */
    return NM_OK;
}

/* First out_size bytes of the GMA inside an LZMA workshop file. */
static nm_status gma_unpack(const char *path, size_t out_size, uint8_t **out)
{
    FILE *f = nm_fopen(path, "rb");
    if (!f) return NM_ERR_IO;
    /* LZMA hardly ever grows data, so this much input is enough for that much output. */
    size_t want = out_size + out_size / 16 + 65536;
    uint8_t *in = malloc(want), *buf = malloc(out_size);
    nm_status st = in && buf ? NM_OK : NM_ERR_MEMORY;
    if (st == NM_OK) {
        size_t got = fread(in, 1, want, f);
        st = got > 13 ? nm_lzma_decode(in, in + 13, got - 13, buf, out_size) : NM_ERR_FORMAT;
    }
    fclose(f);
    free(in);
    if (st == NM_OK) *out = buf;
    else free(buf);
    return st;
}

nm_status nm_content_mount_gma(nm_content *c, const char *path)
{
    if (nm_content_has(c, path)) return NM_OK;
    FILE *f = nm_fopen(path, "rb");
    if (!f) return NM_ERR_IO;
    fseek(f, 0, SEEK_END);
    long long fsize = (long long)ftell(f);
    fseek(f, 0, SEEK_SET);
    mount m = { .kind = K_GMA, .id = make_id(path), .path = dupstr(path) };
    nm_status st = NM_OK;
    uint8_t magic[13];
    size_t head = fread(magic, 1, sizeof magic, f);
    if (!m.id || !m.path) st = NM_ERR_MEMORY;
    else if (head < 13 || fsize <= 0) st = NM_ERR_FORMAT;
    else if (!memcmp(magic, "GMAD", 4)) {
        /* The file table comes first; read more of the file until it ends inside what was read. */
        uint64_t limit = (uint64_t)fsize < ((uint64_t)64 << 20) ? (uint64_t)fsize : (uint64_t)64 << 20;
        for (uint64_t want = (uint64_t)1 << 20;; want *= 4) {
            if (want > limit) want = limit;
            uint8_t *buf = malloc((size_t)want);
            if (!buf) { st = NM_ERR_MEMORY; break; }
            fseek(f, 0, SEEK_SET);
            st = fread(buf, 1, (size_t)want, f) == (size_t)want ? gma_parse(&m, buf, (size_t)want) : NM_ERR_IO;
            free(buf);
            if (st == NM_OK || st != NM_ERR_FORMAT || want >= limit) break;
            m.n = 0;
            m.pool_len = 0;
        }
    } else {
        /* A workshop download: a bare LZMA stream (5 property bytes, 8 byte size) around the whole GMA. */
        uint64_t usize = 0;
        for (int i = 7; i >= 0; i--) usize = usize << 8 | magic[5 + i];
        m.packed = true;
        m.mem_size = (size_t)usize;
        if (usize == 0 || usize > ((uint64_t)1 << 31)) st = NM_ERR_FORMAT;
        else {
            /* Only the file table is needed now: unpack a growing prefix until the table ends inside it. */
            uint64_t limit = usize < ((uint64_t)64 << 20) ? usize : (uint64_t)64 << 20;
            for (uint64_t want = (uint64_t)1 << 18;; want *= 4) {
                if (want > limit) want = limit;
                uint8_t *buf = NULL;
                st = gma_unpack(path, (size_t)want, &buf);
                if (st == NM_OK) st = gma_parse(&m, buf, (size_t)want);
                free(buf);
                if (st != NM_ERR_FORMAT || want >= limit) break;
                m.n = 0;
                m.pool_len = 0;
            }
        }
    }
    fclose(f);
    if (st == NM_OK) st = idx_seal(&m);
    if (st != NM_OK) { mount_free(&m); return st; }
    return push_mount(c, &m);
}

/* ---- zip ---- */

static nm_status zip_get(const mount *m, uint64_t ofs, void *buf, size_t n)
{
    if (ofs > m->mem_size || n > m->mem_size - ofs) return NM_ERR_FORMAT;
    if (!m->mem) return nm_read_at(m->path, m->data_base + ofs, buf, n);
    memcpy(buf, m->mem + ofs, n);
    return NM_OK;
}

static nm_status zip_parse_directory(mount *m, const uint8_t *dir, size_t size, uint32_t count)
{
    char norm[1024], name[1024];
    cur ce = { dir, size, 0, false };
    for (uint32_t i = 0; i < count; i++) {
        if (cur_get(&ce, 4) != 0x02014B50u) return NM_ERR_FORMAT;
        ce.pos += 6;
        uint32_t method = (uint32_t)cur_get(&ce, 2);
        ce.pos += 8;
        uint32_t csize = (uint32_t)cur_get(&ce, 4), usize = (uint32_t)cur_get(&ce, 4);
        uint32_t nl = (uint32_t)cur_get(&ce, 2), xl = (uint32_t)cur_get(&ce, 2), cl = (uint32_t)cur_get(&ce, 2);
        ce.pos += 8;
        uint32_t local = (uint32_t)cur_get(&ce, 4);
        if (ce.err || nl >= sizeof name || (size_t)nl + xl + cl > size - ce.pos) return NM_ERR_FORMAT;
        memcpy(name, dir + ce.pos, nl);
        name[nl] = 0;
        ce.pos += (size_t)nl + xl + cl;
        if (!nl || name[nl - 1] == '/' || usize > MAX_ENTRY_BYTES) continue;
        if ((uint64_t)local + 30 + csize > m->mem_size) return NM_ERR_FORMAT;
        size_t kl = nm_norm_path(name, norm, sizeof norm);
        if (!kl) continue;
        entry en = { .method = (uint16_t)method, .size = usize, .csize = csize, .ofs = local };
        nm_status st = idx_add(m, norm, kl, &en);
        if (st != NM_OK) return st;
    }
    return NM_OK;
}

static nm_status zip_index(mount *m)
{
    const size_t tail = m->mem_size < 65557 ? m->mem_size : 65557;
    uint8_t *buf = malloc(tail), *dir = NULL;
    if (!buf) return NM_ERR_MEMORY;
    nm_status st = zip_get(m, m->mem_size - tail, buf, tail);
    size_t at = tail - 22;
    while (st == NM_OK && at > 0 && memcmp(buf + at, "PK\5\6", 4)) at--;
    if (st == NM_OK && memcmp(buf + at, "PK\5\6", 4)) st = NM_ERR_FORMAT;
    if (st == NM_OK) {
        cur e = { buf, tail, at + 10, false };
        const uint32_t count = (uint32_t)cur_get(&e, 2), size = (uint32_t)cur_get(&e, 4), ofs = (uint32_t)cur_get(&e, 4);
        if (size > m->mem_size) st = NM_ERR_FORMAT;
        else if (!(dir = malloc((size_t)size + 1))) st = NM_ERR_MEMORY;
        else st = zip_get(m, ofs, dir, size);
        if (st == NM_OK) st = zip_parse_directory(m, dir, size, count);
    }
    free(buf);
    free(dir);
    return st == NM_OK ? idx_seal(m) : st;
}

static nm_status zip_push(nm_content *c, mount *m)
{
    const nm_status st = m->id ? zip_index(m) : NM_ERR_MEMORY;
    if (st == NM_OK) return push_mount(c, m);
    mount_free(m);
    return st;
}

nm_status nm_content_mount_zip(nm_content *c, const void *data, size_t size)
{
    if (size < 22 || size > 0xFFFFFFF0u) return NM_ERR_FORMAT;
    mount m = { .kind = K_ZIP, .mem = malloc(size), .mem_size = size };
    if (!m.mem) return NM_ERR_MEMORY;
    memcpy(m.mem, data, size);
    char idbuf[64];
    snprintf(idbuf, sizeof idbuf, "<zip %zu %p>", size, (void *)m.mem);
    m.id = dupstr(idbuf);
    return zip_push(c, &m);
}

nm_status nm_content_mount_zip_at(nm_content *c, const char *path, uint64_t ofs, uint64_t size)
{
    if (size < 22 || size > 0xFFFFFFF0u) return NM_ERR_FORMAT;
    if (nm_content_has(c, path)) return NM_OK;
    mount m = { .kind = K_ZIP, .id = make_id(path), .path = dupstr(path), .data_base = ofs, .mem_size = (size_t)size };
    if (m.path) return zip_push(c, &m);
    mount_free(&m);
    return NM_ERR_MEMORY;
}

/* ---- reading ---- */

static nm_status zip_expand(const entry *e, const uint8_t *d, uint8_t *out)
{
    if (e->method == 8) return nm_inflate(d, e->csize, out, e->size);
    if (e->method != 14) return NM_ERR_VERSION;
    if (e->csize >= 17 && !memcmp(d, "LZMA", 4)) return nm_lzma_decode(d + 12, d + 17, e->csize - 17, out, e->size);
    if (e->csize < 9 || d[2] != 5 || d[3] != 0) return NM_ERR_FORMAT;       /* standard zip: version, prop size, props */
    return nm_lzma_decode(d + 4, d + 9, e->csize - 9, out, e->size);
}

static nm_status zip_read(const mount *m, const entry *e, uint8_t *out)
{
    uint8_t h[30];                                  /* local header: its name and extra field can differ in length */
    nm_status st = zip_get(m, e->ofs, h, sizeof h);
    if (st != NM_OK) return st;
    if (memcmp(h, "PK\3\4", 4)) return NM_ERR_FORMAT;
    const uint64_t at = e->ofs + 30 + (uint32_t)(h[26] | h[27] << 8) + (uint32_t)(h[28] | h[29] << 8);
    if (e->method == 0) return e->csize == e->size ? zip_get(m, at, out, e->size) : NM_ERR_FORMAT;
    uint8_t *packed = malloc((size_t)e->csize + 1);
    if (!packed) return NM_ERR_MEMORY;
    st = zip_get(m, at, packed, e->csize);
    if (st == NM_OK) st = zip_expand(e, packed, out);
    free(packed);
    return st;
}

static nm_status entry_read(const mount *m, const entry *e, uint8_t **data, size_t *size)
{
    uint64_t total = (uint64_t)e->size + e->pre_len;
    if (m->kind == K_ZIP && e->method != 0) total = e->size;
    if (total > MAX_ENTRY_BYTES) return NM_ERR_FORMAT;
    uint8_t *buf = malloc((size_t)total + 1);
    if (!buf) return NM_ERR_MEMORY;
    nm_status st = NM_OK;
    if (m->kind == K_ZIP) st = zip_read(m, e, buf);
    else if (m->kind == K_GMA) {
        if (m->packed) {
            static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
            pthread_mutex_lock(&lock);
            if (!m->mem) st = gma_unpack(m->path, m->mem_size, &((mount *)m)->mem);
            pthread_mutex_unlock(&lock);
            if (st != NM_OK) { free(buf); return st; }
            if (e->ofs > m->mem_size || e->size > m->mem_size - e->ofs) st = NM_ERR_FORMAT;
            else memcpy(buf, m->mem + e->ofs, e->size);
        } else st = nm_read_at(m->path, e->ofs, buf, e->size);
    } else {                                                                  /* VPK: preload bytes, then archive bytes */
        if (e->pre_len) st = nm_read_at(m->path, e->pre_ofs, buf, e->pre_len);
        if (st == NM_OK && e->size) {
            if (e->arch == VPK_IN_DIR) st = nm_read_at(m->path, m->data_base + e->ofs, buf + e->pre_len, e->size);
            else {
                size_t bl = strlen(m->vpk_base) + 16;
                char *ap = malloc(bl);
                if (!ap) st = NM_ERR_MEMORY;
                else {
                    snprintf(ap, bl, "%s_%03u.vpk", m->vpk_base, e->arch);
                    st = nm_read_at(ap, e->ofs, buf + e->pre_len, e->size);
                    free(ap);
                }
            }
        }
    }
    if (st != NM_OK) { free(buf); return st; }
    buf[total] = 0;
    *data = buf;
    *size = (size_t)total;
    return NM_OK;
}

static char *loose_path(const mount *m, const char *norm)
{
    size_t n = strlen(m->path) + strlen(norm) + 2;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/%s", m->path, norm);
    return p;
}

nm_status nm_content_read(const nm_content *c, const char *path, uint8_t **data, size_t *size)
{
    char norm[1024];
    *data = NULL;
    *size = 0;
    if (!nm_norm_path(path, norm, sizeof norm)) return NM_ERR_IO;
    for (size_t i = 0; i < c->n; i++) {
        const mount *m = &c->m[i];
        if (m->kind == K_DIR) {
            char *p = loose_path(m, norm);
            if (!p) return NM_ERR_MEMORY;
            bool file = nm_path_kind(p) == 1;
            nm_status st = file ? nm_read_file(p, data, size) : NM_ERR_IO;
            free(p);
            if (file) return st;
        } else {
            const entry *e = idx_find(m, norm);
            if (e) return entry_read(m, e, data, size);
        }
    }
    return NM_ERR_IO;
}

bool nm_content_exists(const nm_content *c, const char *path)
{
    char norm[1024];
    if (!nm_norm_path(path, norm, sizeof norm)) return false;
    for (size_t i = 0; i < c->n; i++) {
        const mount *m = &c->m[i];
        if (m->kind == K_DIR) {
            char *p = loose_path(m, norm);
            bool file = p && nm_path_kind(p) == 1;
            free(p);
            if (file) return true;
        } else if (idx_find(m, norm)) return true;
    }
    return false;
}
