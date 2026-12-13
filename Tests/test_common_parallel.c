#include "navmaker/nm_common.h"
#include "nm_test.h"
#include <stdlib.h>
#include <string.h>

static void square(void *user, size_t b, size_t e, int worker)
{ uint32_t *v = user; for (size_t i = b; i < e; i++) v[i] = (uint32_t)(i * i); }

static void stop(void *user, size_t b, size_t e, int worker) { atomic_store(&((nm_ctx *)user)->cancel, 1); }

int main(void)
{
    static uint32_t v[10007];
    nm_ctx ctx = { .threads = 8 };
    CHECK(nm_parallel_for(&ctx, 10007, 16, square, v) == NM_OK);
    bool ok = true;
    for (size_t i = 0; i < 10007; i++) ok &= v[i] == (uint32_t)(i * i);
    CHECK(ok);
    CHECK(nm_parallel_for(&ctx, 0, 16, square, v) == NM_OK);
    CHECK(nm_parallel_for(&ctx, 1000, 1, stop, &ctx) == NM_ERR_CANCELLED);

    const char *path = "build/t\xC3\xA9st.bin";          /* non-ASCII path */
    uint8_t *data; size_t size;
    CHECK(nm_write_file_atomic(path, "abc", 3) == NM_OK);
    CHECK(nm_write_file_atomic(path, "defg", 4) == NM_OK);
    CHECK(nm_read_file(path, &data, &size) == NM_OK && size == 4 && !memcmp(data, "defg", 5));
    free(data);
    CHECK(nm_read_file("build/absent", &data, &size) == NM_ERR_IO);
    return nm_test_done();
}
