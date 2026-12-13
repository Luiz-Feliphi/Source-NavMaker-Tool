/* Shared types: vectors, status codes, job context (log, progress, cancel), parallel loop. */
#ifndef NM_COMMON_H
#define NM_COMMON_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct nm_vec3 { float x, y, z; } nm_vec3;

static inline nm_vec3 nm_v3(float x, float y, float z) { nm_vec3 v = { x, y, z }; return v; }
static inline nm_vec3 nm_add(nm_vec3 a, nm_vec3 b) { return nm_v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline nm_vec3 nm_sub(nm_vec3 a, nm_vec3 b) { return nm_v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline nm_vec3 nm_scale(nm_vec3 a, float s) { return nm_v3(a.x * s, a.y * s, a.z * s); }
static inline float nm_dot(nm_vec3 a, nm_vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline nm_vec3 nm_cross(nm_vec3 a, nm_vec3 b)
{ return nm_v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }

typedef enum nm_status {
    NM_OK = 0,
    NM_ERR_IO,            /* cannot open, read or write */
    NM_ERR_FORMAT,        /* not the expected file type, or corrupt data */
    NM_ERR_VERSION,       /* recognised file, unsupported version */
    NM_ERR_MEMORY,
    NM_ERR_ARGUMENT,
    NM_ERR_NO_SEED,       /* no walkable start position */
    NM_ERR_CANCELLED
} nm_status;

typedef enum nm_level { NM_DEBUG, NM_INFO, NM_WARN, NM_ERROR } nm_level;

typedef struct nm_progress {
    const char *stage;       /* stable id, e.g. "sample", "areas", "visibility" */
    uint64_t done, total;    /* total == 0 when unknown */
    uint32_t areas, connections;
} nm_progress;

/* One per job. Callbacks may be NULL; they are serialised, so they need no lock of their own. */
typedef struct nm_ctx {
    int threads;                                        /* 0 = all logical processors */
    void *user;
    void (*log)(void *user, nm_level level, const char *message);
    void (*progress)(void *user, const nm_progress *p);
    atomic_int cancel;                                  /* set to 1 from any thread */
} nm_ctx;

/* ctx may be NULL in all four. */
void nm_log(nm_ctx *ctx, nm_level level, const char *fmt, ...) __attribute__((format(gnu_printf, 3, 4)));
void nm_report(nm_ctx *ctx, const nm_progress *p);
bool nm_cancelled(nm_ctx *ctx);
int  nm_thread_count(const nm_ctx *ctx);                /* always >= 1 */

const char *nm_status_text(nm_status s);

/* Calls fn(user, begin, end, worker) over [0, count) in blocks of `grain`, 0 <= worker < nm_thread_count.
 * Blocks are handed out dynamically, so results must be stored by index, never in completion order.
 * Returns NM_ERR_CANCELLED if the job was cancelled before all blocks ran. */
typedef void (*nm_range_fn)(void *user, size_t begin, size_t end, int worker);
nm_status nm_parallel_for(nm_ctx *ctx, size_t count, size_t grain, nm_range_fn fn, void *user);

/* Whole file in memory, with one extra NUL byte after the data. Free with free(). UTF-8 path. */
nm_status nm_read_file(const char *path, uint8_t **data, size_t *size);
/* Writes to "<path>.tmp" and renames, so a crash or cancel never damages an existing file. */
nm_status nm_write_file_atomic(const char *path, const void *data, size_t size);
/* Returns a FILE*. fopen with a UTF-8 path on every platform. */
void *nm_fopen(const char *path, const char *mode);

double nm_now(void);                                    /* seconds, monotonic */

#endif
