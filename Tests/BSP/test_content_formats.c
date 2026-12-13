/* nm_content on synthetic files: inflate, LZMA, zip, VPK (v1, v2, preload), GMA (plain and LZMA packed, with several
 * threads reading), gameinfo.txt search paths, and damaged input of every kind. Files go to Tests/_data/content/ (git-ignored). */
#include "navmaker/nm_content.h"
#include "../../Core/Content/content_internal.h"
#include "content_vectors.h"
#include "../nm_test.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

#define ROOT "Tests/_data/content"

typedef struct buf { uint8_t *p; size_t n, cap; } buf;
static void put(buf *b, const void *d, size_t n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2; b->p = realloc(b->p, b->cap); }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void u8(buf *b, unsigned v) { uint8_t c = (uint8_t)v; put(b, &c, 1); }
static void u16(buf *b, unsigned v) { u8(b, v & 255); u8(b, v >> 8 & 255); }
static void u32(buf *b, uint32_t v) { u16(b, v & 0xFFFF); u16(b, v >> 16); }
static void u64(buf *b, uint64_t v) { u32(b, (uint32_t)v); u32(b, (uint32_t)(v >> 32)); }
static void str(buf *b, const char *s) { put(b, s, strlen(s) + 1); }

static void gen(uint8_t *out, size_t n, size_t base)
{
    for (size_t i = 0; i < n; i++)
        out[i] = (uint8_t)(((((i + base) * 31u) >> 3) ^ ((i + base) / 5u)) & 255);
}

static void mkdirs(const char *path)
{
    char p[512];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++)
        if (*c == '/') { *c = 0; MKDIR(p); *c = '/'; }
    MKDIR(p);
}

static void write_file(const char *path, const void *d, size_t n)
{
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    char *s = strrchr(dir, '/');
    if (s) { *s = 0; mkdirs(dir); }
    nm_status st = NM_ERR_IO;
    for (int i = 0; i < 20 && st != NM_OK; i++) {            /* a cloud-synced folder may refuse a rename for a moment */
        st = nm_write_file_atomic(path, d, n);
#ifdef _WIN32
        if (st != NM_OK) Sleep(25);
#endif
    }
    CHECK(st == NM_OK);
}

static bool same(const nm_content *c, const char *path, const void *d, size_t n)
{
    uint8_t *got = NULL;
    size_t size = 0;
    bool ok = nm_content_read(c, path, &got, &size) == NM_OK && size == n && !memcmp(got, d, n);
    free(got);
    return ok;
}

/* ---- inflate and LZMA ---- */

static bool inflates_to(const unsigned char *in, size_t n, const uint8_t *want, size_t out)
{
    uint8_t *o = malloc(out + 16);
    memset(o, 0xCD, out + 16);
    bool ok = nm_inflate(in, n, o, out) == NM_OK && !memcmp(o, want, out);
    for (int i = 0; i < 16; i++) ok &= o[out + i] == 0xCD;
    free(o);
    return ok;
}

static void test_inflate(void)
{
    uint8_t want[6000];
    gen(want, 200, 0);
    CHECK(inflates_to(vec_deflate_stored, sizeof vec_deflate_stored, want, 200));
    CHECK(inflates_to(vec_deflate_fixed, sizeof vec_deflate_fixed, (const uint8_t *)"abcabcabcabc hello hello hello", 30));
    gen(want, 6000, 0);
    CHECK(inflates_to(vec_deflate_dynamic, sizeof vec_deflate_dynamic, want, 6000));
    /* a stream must fill exactly the size it was announced with */
    uint8_t out[7000];
    CHECK(nm_inflate(vec_deflate_dynamic, sizeof vec_deflate_dynamic, out, 5999) != NM_OK);
    CHECK(nm_inflate(vec_deflate_dynamic, sizeof vec_deflate_dynamic, out, 6001) != NM_OK);
    CHECK(nm_inflate(vec_deflate_dynamic, 0, out, 6000) != NM_OK);
    for (size_t cut = 0; cut < sizeof vec_deflate_dynamic; cut += 7)       /* truncated at many points */
        CHECK(nm_inflate(vec_deflate_dynamic, cut, out, 6000) != NM_OK);
    /* flipped bits: any answer, but never a write outside the output */
    int accepted = 0;
    for (size_t i = 0; i < sizeof vec_deflate_dynamic; i++)
        for (int bit = 0; bit < 8; bit += 3) {
            unsigned char m[sizeof vec_deflate_dynamic];
            memcpy(m, vec_deflate_dynamic, sizeof m);
            m[i] ^= (unsigned char)(1 << bit);
            uint8_t *o = malloc(6016);
            memset(o + 6000, 0xCD, 16);
            accepted += nm_inflate(m, sizeof m, o, 6000) == NM_OK;
            for (int k = 0; k < 16; k++) CHECK(o[6000 + k] == 0xCD);
            free(o);
        }
    printf("inflate: %d of %zu flipped streams still decode\n", accepted, sizeof vec_deflate_dynamic * 3);
}

static void test_lzma(void)
{
    uint8_t want[8000], out[8016];
    gen(want, 8000, 0);
    const uint8_t *props = vec_lzma_alone, *data = vec_lzma_alone + 13;
    size_t dn = sizeof vec_lzma_alone - 13;
    memset(out, 0xCD, sizeof out);
    CHECK(nm_lzma_decode(props, data, dn, out, 8000) == NM_OK && !memcmp(out, want, 8000));
    for (int i = 8000; i < 8016; i++) CHECK(out[i] == 0xCD);
    CHECK(nm_lzma_decode(props, data, dn, out, 3000) == NM_OK && !memcmp(out, want, 3000));   /* a prefix is fine */
    CHECK(nm_lzma_decode(props, data, dn / 2, out, 8000) != NM_OK);                           /* input ends early */
    CHECK(nm_lzma_decode(props, data, 0, out, 8000) != NM_OK);
    uint8_t bad[5] = { 225, 0, 0, 0, 0 };                                                      /* lc + lp + pb out of range */
    CHECK(nm_lzma_decode(bad, data, dn, out, 8000) != NM_OK);
    for (size_t i = 0; i < dn; i += 3) {
        uint8_t *m = malloc(dn);
        memcpy(m, data, dn);
        m[i] ^= 0x40;
        memset(out + 8000, 0xCD, 16);
        (void)nm_lzma_decode(props, m, dn, out, 8000);
        for (int k = 8000; k < 8016; k++) CHECK(out[k] == 0xCD);
        free(m);
    }
}

/* ---- zip ---- */

typedef struct zentry { const char *name; int method; const uint8_t *stored; size_t csize, usize; } zentry;

static void zip_build(buf *z, const zentry *e, int n)
{
    uint32_t off[16];
    for (int i = 0; i < n; i++) {
        off[i] = (uint32_t)z->n;
        u32(z, 0x04034B50); u16(z, 20); u16(z, 0); u16(z, (unsigned)e[i].method); u32(z, 0); u32(z, 0);
        u32(z, (uint32_t)e[i].csize); u32(z, (uint32_t)e[i].usize); u16(z, (unsigned)strlen(e[i].name)); u16(z, 0);
        put(z, e[i].name, strlen(e[i].name));
        put(z, e[i].stored, e[i].csize);
    }
    uint32_t cd = (uint32_t)z->n;
    for (int i = 0; i < n; i++) {
        u32(z, 0x02014B50); u16(z, 20); u16(z, 20); u16(z, 0); u16(z, (unsigned)e[i].method); u32(z, 0); u32(z, 0);
        u32(z, (uint32_t)e[i].csize); u32(z, (uint32_t)e[i].usize); u16(z, (unsigned)strlen(e[i].name)); u16(z, 0); u16(z, 0);
        u16(z, 0); u16(z, 0); u32(z, 0); u32(z, off[i]);
        put(z, e[i].name, strlen(e[i].name));
    }
    uint32_t cdn = (uint32_t)z->n - cd;
    u32(z, 0x06054B50); u16(z, 0); u16(z, 0); u16(z, (unsigned)n); u16(z, (unsigned)n); u32(z, cdn); u32(z, cd); u16(z, 0);
}

static void test_zip(void)
{
    uint8_t plain[8000];
    gen(plain, 8000, 0);
    /* LZMA as the TF2 pak lump stores it ("LZMA", sizes, 5 property bytes) and as standard zip method 14 does */
    buf valve = { 0 }, standard = { 0 };
    put(&valve, "LZMA", 4); u32(&valve, 8000); u32(&valve, (uint32_t)sizeof vec_lzma_alone - 13);
    put(&valve, vec_lzma_alone, 5); put(&valve, vec_lzma_alone + 13, sizeof vec_lzma_alone - 13);
    u16(&standard, 0x0200); u16(&standard, 5); put(&standard, vec_lzma_alone, 5);
    put(&standard, vec_lzma_alone + 13, sizeof vec_lzma_alone - 13);
    const zentry e[] = {
        { "materials/stored.vmt", 0, (const uint8_t *)"stored data", 11, 11 },
        { "Models/Deflate.BIN", 8, vec_deflate_dynamic, sizeof vec_deflate_dynamic, 6000 },
        { "sound/valve_lzma.bin", 14, valve.p, valve.n, 8000 },
        { "sound/standard_lzma.bin", 14, standard.p, standard.n, 8000 },
        { "folder/", 0, (const uint8_t *)"", 0, 0 },
        { "bad/size.bin", 0, (const uint8_t *)"abc", 3, 4 },                    /* stored sizes disagree */
        { "bad/method.bin", 9, (const uint8_t *)"abc", 3, 3 },                  /* not supported */
    };
    buf z = { 0 };
    zip_build(&z, e, 7);
    nm_content *c = nm_content_create(NULL);
    CHECK(nm_content_mount_zip(c, z.p, z.n) == NM_OK);
    CHECK(same(c, "materials/stored.vmt", "stored data", 11));
    uint8_t six[6000];
    gen(six, 6000, 0);
    CHECK(same(c, "MODELS\\deflate.bin", six, 6000));                            /* case and slash direction do not matter */
    CHECK(same(c, "sound/valve_lzma.bin", plain, 8000));
    CHECK(same(c, "sound/standard_lzma.bin", plain, 8000));
    uint8_t *d; size_t n;
    CHECK(nm_content_read(c, "bad/size.bin", &d, &n) != NM_OK && !d);
    CHECK(nm_content_read(c, "bad/method.bin", &d, &n) != NM_OK);
    CHECK(!nm_content_exists(c, "folder"));
    CHECK(nm_content_exists(c, "materials/stored.vmt") && !nm_content_exists(c, "materials/none.vmt"));
    CHECK(nm_content_read(c, "../materials/stored.vmt", &d, &n) != NM_OK);       /* no climbing out of a mount */
    CHECK(nm_content_read(c, "", &d, &n) != NM_OK);
    nm_content_destroy(c);

    buf map = { 0 };                                /* the same archive in the middle of a file, as in a BSP */
    put(&map, plain, 777);
    put(&map, z.p, z.n);
    put(&map, plain, 99);
    write_file(ROOT "/inside.bin", map.p, map.n);
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_zip_at(c, ROOT "/absent.bin", 777, z.n) == NM_ERR_IO);
    CHECK(nm_content_mount_zip_at(c, ROOT "/inside.bin", 776, z.n) != NM_OK);
    CHECK(nm_content_mount_zip_at(c, ROOT "/inside.bin", 777, z.n) == NM_OK);
    CHECK(same(c, "materials/stored.vmt", "stored data", 11));
    CHECK(same(c, "models/deflate.bin", six, 6000));
    CHECK(same(c, "sound/valve_lzma.bin", plain, 8000));
    CHECK(nm_content_read(c, "bad/size.bin", &d, &n) != NM_OK && !d);
    nm_content_destroy(c);
    free(map.p);

    /* damaged archives: every cut and many flipped bytes either mount or fail, and reading never crashes */
    int mounted = 0, tried = 0;
    for (size_t cut = 0; cut < z.n; cut += 5) {
        c = nm_content_create(NULL);
        tried++;
        if (nm_content_mount_zip(c, z.p, cut) == NM_OK) {
            mounted++;
            (void)nm_content_read(c, "materials/stored.vmt", &d, &n);
            free(d);
        }
        nm_content_destroy(c);
    }
    for (size_t i = 0; i < z.n; i++) {
        uint8_t *m = malloc(z.n);
        memcpy(m, z.p, z.n);
        m[i] ^= 0xFF;
        c = nm_content_create(NULL);
        tried++;
        if (nm_content_mount_zip(c, m, z.n) == NM_OK) {
            static const char *names[] = { "materials/stored.vmt", "models/deflate.bin", "sound/valve_lzma.bin", "sound/standard_lzma.bin" };
            for (int k = 0; k < 4; k++) {
                if (nm_content_read(c, names[k], &d, &n) == NM_OK) free(d);
            }
        }
        nm_content_destroy(c);
        free(m);
    }
    printf("zip: %d damaged copies tried, %d of the truncated ones mounted\n", tried, mounted);
    CHECK(nm_content_mount_zip(nm_content_create(NULL), z.p, 10) != NM_OK);
    free(z.p); free(valve.p); free(standard.p);
}

/* ---- VPK ---- */

static void vpk_entry(buf *t, uint32_t crc, unsigned pre_len, unsigned arch, uint32_t ofs, uint32_t len, const char *pre)
{
    u32(t, crc); u16(t, pre_len); u16(t, arch); u32(t, ofs); u32(t, len); u16(t, 0xFFFF);
    put(t, pre, pre_len);
}

static void vpk_write(int version, const char *name)
{
    buf t = { 0 }, f = { 0 };
    str(&t, "txt");
    str(&t, "sound/ambient");
    str(&t, "hello"); vpk_entry(&t, 1, 0, 0x7FFF, 0, 11, "");                 /* in the dir file */
    str(&t, "pre");   vpk_entry(&t, 2, 5, 0x7FFF, 11, 3, "ABCDE");            /* 5 preload bytes, then 3 from the dir file */
    str(&t, "only");  vpk_entry(&t, 3, 4, 0x7FFF, 0, 0, "wxyz");              /* preload only */
    u8(&t, 0);
    u8(&t, 0);
    str(&t, "vmt");
    str(&t, " ");
    str(&t, "root"); vpk_entry(&t, 4, 0, 0, 4, 6, "");                        /* archive pak01_000.vpk, root folder */
    u8(&t, 0);
    u8(&t, 0);
    str(&t, " ");
    str(&t, "cfg");
    str(&t, "autoexec"); vpk_entry(&t, 5, 0, 0x7FFF, 14, 4, "");              /* no extension */
    u8(&t, 0);
    u8(&t, 0);
    u8(&t, 0);
    u32(&f, 0x55AA1234); u32(&f, (uint32_t)version); u32(&f, (uint32_t)t.n);
    if (version == 2) { u32(&f, 18); u32(&f, 0); u32(&f, 0); u32(&f, 0); }
    put(&f, t.p, t.n);
    put(&f, "hello worldFGHcfg!", 18);
    char path[256];
    snprintf(path, sizeof path, "%s/%s_dir.vpk", ROOT, name);
    write_file(path, f.p, f.n);
    snprintf(path, sizeof path, "%s/%s_000.vpk", ROOT, name);
    write_file(path, "0123abcdef9", 11);
    free(t.p); free(f.p);
}

static void test_vpk(void)
{
    for (int v = 1; v <= 2; v++) {
        char name[32], path[256];
        snprintf(name, sizeof name, "pak_v%d", v);
        vpk_write(v, name);
        snprintf(path, sizeof path, "%s/%s_dir.vpk", ROOT, name);
        nm_content *c = nm_content_create(NULL);
        CHECK(nm_content_mount_vpk(c, path) == NM_OK);
        CHECK(nm_content_mount_vpk(c, path) == NM_OK);                           /* twice: ignored */
        CHECK(same(c, "sound/ambient/hello.txt", "hello world", 11));
        CHECK(same(c, "Sound\\Ambient\\HELLO.TXT", "hello world", 11));
        CHECK(same(c, "sound/ambient/pre.txt", "ABCDEFGH", 8));                  /* preload then archive bytes */
        CHECK(same(c, "sound/ambient/only.txt", "wxyz", 4));
        CHECK(same(c, "root.vmt", "abcdef", 6));
        CHECK(same(c, "cfg/autoexec", "cfg!", 4));
        CHECK(!nm_content_exists(c, "sound/ambient/none.txt"));
        nm_content_destroy(c);

        /* damage: a cut anywhere, or one flipped byte anywhere in the tree, never crashes */
        uint8_t *f; size_t fs;
        CHECK(nm_read_file(path, &f, &fs) == NM_OK);
        char dmg[256];
        snprintf(dmg, sizeof dmg, "%s/dmg_v%d_dir.vpk", ROOT, v);
        int mounted = 0, tried = 0;
        for (size_t i = 0; i < fs; i++) {
            uint8_t *m = malloc(fs);
            memcpy(m, f, fs);
            m[i] ^= 0xA5;
            write_file(dmg, m, fs);
            free(m);
            c = nm_content_create(NULL);
            tried++;
            if (nm_content_mount_vpk(c, dmg) == NM_OK) {
                mounted++;
                uint8_t *d; size_t n;
                if (nm_content_read(c, "sound/ambient/pre.txt", &d, &n) == NM_OK) free(d);
                if (nm_content_read(c, "root.vmt", &d, &n) == NM_OK) free(d);
            }
            nm_content_destroy(c);
        }
        for (size_t cut = 0; cut < fs; cut += 3) {
            write_file(dmg, f, cut);
            c = nm_content_create(NULL);
            tried++;
            mounted += nm_content_mount_vpk(c, dmg) == NM_OK;
            nm_content_destroy(c);
        }
        printf("vpk v%d: %d damaged copies tried, %d mounted\n", v, tried, mounted);
        free(f);
    }
    nm_content *c = nm_content_create(NULL);
    CHECK(nm_content_mount_vpk(c, ROOT "/absent_dir.vpk") == NM_ERR_IO);
    write_file(ROOT "/notvpk_dir.vpk", "this is not a vpk file at all", 29);
    CHECK(nm_content_mount_vpk(c, ROOT "/notvpk_dir.vpk") == NM_ERR_FORMAT);
    nm_content_destroy(c);
}

/* ---- GMA ---- */

static void gma_write_plain(const char *path, int version)
{
    buf b = { 0 };
    put(&b, "GMAD", 4); u8(&b, (unsigned)version); u64(&b, 1); u64(&b, 2);
    if (version > 1) str(&b, "");
    str(&b, "name"); str(&b, "desc"); str(&b, "author"); u32(&b, 1);
    u32(&b, 1); str(&b, "lua/autorun/a.lua"); u64(&b, 5); u32(&b, 0);
    u32(&b, 2); str(&b, "Sound/Test/B.wav"); u64(&b, 3); u32(&b, 0);
    u32(&b, 0);
    put(&b, "12345abc", 8);
    u32(&b, 0);
    write_file(path, b.p, b.n);
    free(b.p);
}

typedef struct gjob { const nm_content *c; int bad; } gjob;
static void gma_reader(void *user, size_t b, size_t e, int worker)
{
    gjob *j = user;
    uint8_t *big = malloc(700000);
    gen(big, 700000, 0);
    for (size_t i = b; i < e; i++) {
        if (!same(j->c, "data/big.bin", big, 700000) || !same(j->c, "lua/first.lua", "print('first')\n", 15) ||
            !same(j->c, "z/last.txt", "the end\n", 8))
            j->bad++;       /* racy, only ever written when something is already wrong */
    }
    free(big);
}

static void test_gma(void)
{
    for (int v = 1; v <= 3; v++) {
        char path[256];
        snprintf(path, sizeof path, "%s/plain_v%d.gma", ROOT, v);
        gma_write_plain(path, v);
        nm_content *c = nm_content_create(NULL);
        CHECK(nm_content_mount_gma(c, path) == NM_OK);
        CHECK(same(c, "lua/autorun/a.lua", "12345", 5));
        CHECK(same(c, "sound/test/b.wav", "abc", 3));
        CHECK(!nm_content_exists(c, "lua/missing.lua"));
        nm_content_destroy(c);
    }
    write_file(ROOT "/plain_v4.gma", "GMAD\x04____________________________", 33);
    nm_content *c = nm_content_create(NULL);
    CHECK(nm_content_mount_gma(c, ROOT "/plain_v4.gma") == NM_ERR_VERSION);
    nm_content_destroy(c);

    /* LZMA packed workshop file: only the file table is unpacked when mounting, the rest on first read */
    write_file(ROOT "/packed.gma", vec_gma_packed, sizeof vec_gma_packed);
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_gma(c, ROOT "/packed.gma") == NM_OK);
    uint8_t *big = malloc(700000);
    gen(big, 700000, 0);
    CHECK(same(c, "lua/first.lua", "print('first')\n", 15));
    CHECK(same(c, "data/big.bin", big, 700000));
    CHECK(same(c, "z/last.txt", "the end\n", 8));
    nm_content_destroy(c);

    /* a table bigger than the first prefix that is unpacked: the prefix grows until the table fits */
    write_file(ROOT "/bigtable.gma", vec_gma_bigtable, sizeof vec_gma_bigtable);
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_gma(c, ROOT "/bigtable.gma") == NM_OK);
    char name[400], want[2];
    int found = 0;
    for (int i = 0; i < 1300; i++) {
        char x[241];
        memset(x, 'x', 240);
        x[240] = 0;
        snprintf(name, sizeof name, "lua/%s%05d.lua", x, i);
        snprintf(want, sizeof want, "%d", i % 10);
        found += same(c, name, want, 1);
    }
    CHECK(found == 1300);
    nm_content_destroy(c);

    /* the first read after mounting unpacks the file; many threads asking at once must all get the right bytes */
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_gma(c, ROOT "/packed.gma") == NM_OK);
    gjob job = { c, 0 };
    nm_ctx ctx = { .threads = 8 };
    CHECK(nm_parallel_for(&ctx, 32, 1, gma_reader, &job) == NM_OK);
    CHECK(job.bad == 0);
    nm_content_destroy(c);

    /* damaged packed files: flipped bytes and cuts never crash and never read past the data */
    uint8_t *f = malloc(sizeof vec_gma_packed);
    int tried = 0, mounted = 0;
    for (size_t i = 0; i < sizeof vec_gma_packed; i += 11) {
        memcpy(f, vec_gma_packed, sizeof vec_gma_packed);
        f[i] ^= 0x5A;
        write_file(ROOT "/dmg.gma", f, sizeof vec_gma_packed);
        c = nm_content_create(NULL);
        tried++;
        if (nm_content_mount_gma(c, ROOT "/dmg.gma") == NM_OK) {
            mounted++;
            uint8_t *d; size_t n;
            if (nm_content_read(c, "z/last.txt", &d, &n) == NM_OK) free(d);
        }
        nm_content_destroy(c);
    }
    for (size_t cut = 0; cut < sizeof vec_gma_packed; cut += 97) {
        write_file(ROOT "/dmg.gma", vec_gma_packed, cut);
        c = nm_content_create(NULL);
        tried++;
        if (nm_content_mount_gma(c, ROOT "/dmg.gma") == NM_OK) {
            mounted++;
            uint8_t *d; size_t n;
            if (nm_content_read(c, "z/last.txt", &d, &n) == NM_OK) free(d);
        }
        nm_content_destroy(c);
    }
    printf("gma: %d damaged packed files tried, %d mounted\n", tried, mounted);
    free(f); free(big);
}

/* ---- gameinfo.txt ---- */

static void test_gameinfo(void)
{
    const char *base = ROOT "/gi/common/mygame";
    char p[400];
    static const struct { const char *path, *text; } files[] = {
        { "gameinfo.txt", "// a comment\n\"GameInfo\"\n{\n  game \"My Game\"\n  FileSystem\n  {\n    SteamAppId 1\n    SearchPaths\n    {\n"
                          "      Game+Mod   |gameinfo_path|custom/*\n      game       |gameinfo_path|.\n"
                          "      game       |all_source_engine_paths|hl2\n      game       \"missing/dir\"\n    }\n  }\n}\n" },
        { "custom/addonb/sound/x.txt", "B" }, { "custom/addona/sound/x.txt", "A" }, { "custom/addona/sound/onlya.txt", "a" },
        { "sound/x.txt", "G" }, { "sound/g.txt", "g" },
    };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        snprintf(p, sizeof p, "%s/%s", base, files[i].path);
        write_file(p, files[i].text, strlen(files[i].text));
    }
    write_file(ROOT "/gi/common/hl2/sound/hl2.txt", "h", 1);
    write_file(ROOT "/gi/outside.txt", "secret", 6);
    nm_content *c = nm_content_create(NULL);
    CHECK(nm_content_mount_game(c, base) == NM_OK);
    CHECK(same(c, "sound/x.txt", "A", 1));                          /* the custom subfolders come first, in name order */
    CHECK(same(c, "sound/onlya.txt", "a", 1));
    CHECK(same(c, "sound/g.txt", "g", 1));                          /* then the game folder */
    CHECK(same(c, "sound/hl2.txt", "h", 1));                        /* |all_source_engine_paths| is the folder holding the game */
    CHECK(!nm_content_exists(c, "sound/none.txt"));
    uint8_t *d; size_t n;
    CHECK(nm_content_read(c, "../../outside.txt", &d, &n) != NM_OK);
    nm_content_destroy(c);

    /* no gameinfo.txt: the folder is mounted as it is */
    write_file(ROOT "/gi/common/plain/sound/p.txt", "p", 1);
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_game(c, ROOT "/gi/common/plain") == NM_OK);
    CHECK(same(c, "sound/p.txt", "p", 1));
    nm_content_destroy(c);
    c = nm_content_create(NULL);
    CHECK(nm_content_mount_game(c, ROOT "/gi/common/nothing_here") == NM_ERR_IO);
    nm_content_destroy(c);

    /* a damaged gameinfo.txt: cut anywhere, then flipped bytes; never a crash */
    snprintf(p, sizeof p, "%s/gameinfo.txt", base);
    size_t len = strlen(files[0].text);
    char *t = malloc(len + 1);
    for (size_t i = 0; i < len; i += 2) {
        memcpy(t, files[0].text, len);
        if (i % 4) t[i] = (char)(t[i] ^ 0x1F);
        write_file(p, t, i % 4 ? len : i);
        c = nm_content_create(NULL);
        (void)nm_content_mount_game(c, base);
        nm_content_destroy(c);
    }
    write_file(p, files[0].text, strlen(files[0].text));
    free(t);
}

int main(void)
{
    mkdirs(ROOT);
    test_inflate();
    test_lzma();
    test_zip();
    test_vpk();
    test_gma();
    test_gameinfo();
    return nm_test_done();
}
