/* Damaged input: truncation at every offset, hostile counts at every 4-byte slot, random byte flips.
 * Every outcome must be an error or a usable mesh; the test stays fast because no count may drive an allocation
 * bigger than the file. */
#include "nav_util.h"

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }

/* A result that came back OK must survive every other operation. */
static void use(nm_mesh *m)
{
    void *d; size_t n;
    if (nm_nav_write(NULL, m, &d, &n) == NM_OK) free(d);
    nm_mesh *c = nm_mesh_clone(m);
    CHECK(c != NULL);
    if (c && c->num_areas > 1) {
        uint8_t *rm = calloc(c->num_areas, 1);
        rm[0] = 1;
        nm_mesh_remove_areas(c, rm);
        free(rm);
    }
    nm_mesh_free(c);
    nm_mesh_free(m);
}

static void attack(const uint8_t *good, size_t n)
{
    nm_mesh *m;
    for (size_t k = 0; k < n; k++) {      /* a shorter file is an error, unless only trailing bytes (3, ignored by the engine) are lost */
        nm_status st = nm_nav_read(NULL, good, k, &m);
        CHECK(k + 3 >= n || (st != NM_OK && m == NULL));
        if (st == NM_OK) nm_mesh_free(m);
    }
    CHECK(nm_nav_read(NULL, good, n, &m) == NM_OK); use(m);
    uint8_t *b = malloc(n);
    static const uint32_t hostile[] = { 0xFFFFFFFFu, 0x7FFFFFFFu, 0x80000000u, 0x00010000u, 0x01000000u };
    for (size_t off = 0; off + 4 <= n; off++)
        for (int h = 0; h < 5; h++) {
            memcpy(b, good, n);
            for (int i = 0; i < 4; i++) b[off + i] = (uint8_t)(hostile[h] >> (8 * i));
            if (nm_nav_read(NULL, b, n, &m) == NM_OK) use(m);
        }
    for (int it = 0; it < 20000; it++) {
        memcpy(b, good, n);
        for (uint32_t f = 1 + rnd() % 4; f; f--) b[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8));
        if (nm_nav_read(NULL, b, n, &m) == NM_OK) use(m);
    }
    free(b);
}

int main(void)
{
    for (uint32_t sub = 0; sub < 3; sub++) {
        nm_mesh *m = make_mesh(sub);
        void *d; size_t n;
        CHECK(nm_nav_write(&nav_quiet, m, &d, &n) == NM_OK);
        attack(d, n);
        free(d); nm_mesh_free(m);
    }
    return nm_test_done();
}
