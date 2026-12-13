#include "navmaker/nm_common.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static pthread_mutex_t callback_lock = PTHREAD_MUTEX_INITIALIZER;

void nm_log(nm_ctx *ctx, nm_level level, const char *fmt, ...)
{
    if (!ctx || !ctx->log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&callback_lock);
    ctx->log(ctx->user, level, buf);
    pthread_mutex_unlock(&callback_lock);
}

void nm_report(nm_ctx *ctx, const nm_progress *p)
{
    if (!ctx || !ctx->progress) return;
    pthread_mutex_lock(&callback_lock);
    ctx->progress(ctx->user, p);
    pthread_mutex_unlock(&callback_lock);
}

bool nm_cancelled(nm_ctx *ctx) { return ctx && atomic_load_explicit(&ctx->cancel, memory_order_relaxed); }

int nm_thread_count(const nm_ctx *ctx)
{
    if (ctx && ctx->threads > 0) return ctx->threads;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#endif
}

const char *nm_status_text(nm_status s)
{
    switch (s) {
    case NM_OK: return "ok";
    case NM_ERR_IO: return "cannot read or write the file";
    case NM_ERR_FORMAT: return "invalid or corrupt data";
    case NM_ERR_VERSION: return "unsupported file version";
    case NM_ERR_MEMORY: return "out of memory";
    case NM_ERR_ARGUMENT: return "invalid argument";
    case NM_ERR_NO_SEED: return "no walkable start position";
    case NM_ERR_CANCELLED: return "cancelled";
    }
    return "unknown error";
}

typedef struct job {
    nm_ctx *ctx;
    size_t count, grain;
    nm_range_fn fn;
    void *user;
    atomic_size_t next;
    atomic_int next_worker;
} job;

static void *run_job(void *arg)
{
    job *j = arg;
    int worker = atomic_fetch_add(&j->next_worker, 1);
    while (!nm_cancelled(j->ctx)) {
        size_t b = atomic_fetch_add(&j->next, j->grain);
        if (b >= j->count) break;
        size_t e = j->count - b < j->grain ? j->count : b + j->grain;
        j->fn(j->user, b, e, worker);
    }
    return NULL;
}

nm_status nm_parallel_for(nm_ctx *ctx, size_t count, size_t grain, nm_range_fn fn, void *user)
{
    job j = { .ctx = ctx, .count = count, .grain = grain ? grain : 1, .fn = fn, .user = user };
    int n = nm_thread_count(ctx);
    size_t blocks = (count + j.grain - 1) / j.grain;
    if ((size_t)n > blocks) n = blocks ? (int)blocks : 1;
    pthread_t *t = n > 1 ? malloc((size_t)(n - 1) * sizeof *t) : NULL;
    int started = 0;
    /* The calling thread works too, so failing to start helpers only makes it slower. */
    if (t)
        while (started < n - 1 && pthread_create(&t[started], NULL, run_job, &j) == 0) started++;
    run_job(&j);
    for (int i = 0; i < started; i++) pthread_join(t[i], NULL);
    free(t);
    return nm_cancelled(ctx) ? NM_ERR_CANCELLED : NM_OK;
}

#ifdef _WIN32
static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n ? malloc((size_t)n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
#endif

void *nm_fopen(const char *path, const char *mode)
{
#ifdef _WIN32
    wchar_t *p = widen(path), *m = widen(mode);
    FILE *f = p && m ? _wfopen(p, m) : NULL;
    free(p);
    free(m);
    return f;
#else
    return fopen(path, mode);
#endif
}

nm_status nm_read_file(const char *path, uint8_t **data, size_t *size)
{
    *data = NULL;
    *size = 0;
    FILE *f = nm_fopen(path, "rb");
    if (!f) return NM_ERR_IO;
    nm_status st = NM_ERR_IO;
    uint8_t *buf = NULL;
    if (fseeko(f, 0, SEEK_END) == 0) {
        long long n = ftello(f);
        if (n >= 0 && fseeko(f, 0, SEEK_SET) == 0) {
            buf = malloc((size_t)n + 1);
            if (!buf) st = NM_ERR_MEMORY;
            else if (fread(buf, 1, (size_t)n, f) == (size_t)n) {
                buf[n] = 0;
                *data = buf;
                *size = (size_t)n;
                st = NM_OK;
            }
        }
    }
    if (st != NM_OK) free(buf);
    fclose(f);
    return st;
}

nm_status nm_write_file_atomic(const char *path, const void *data, size_t size)
{
    size_t n = strlen(path);
    char *tmp = malloc(n + 5);
    if (!tmp) return NM_ERR_MEMORY;
    memcpy(tmp, path, n);
    memcpy(tmp + n, ".tmp", 5);
    nm_status st = NM_ERR_IO;
    FILE *f = nm_fopen(tmp, "wb");
    if (f) {
        bool ok = fwrite(data, 1, size, f) == size;
        ok = fclose(f) == 0 && ok;
#ifdef _WIN32
        wchar_t *a = widen(tmp), *b = widen(path);
        if (ok && a && b && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) st = NM_OK;
        if (st != NM_OK && a) DeleteFileW(a);
        free(a);
        free(b);
#else
        if (ok && rename(tmp, path) == 0) st = NM_OK;
        if (st != NM_OK) remove(tmp);
#endif
    }
    free(tmp);
    return st;
}

double nm_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
