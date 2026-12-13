#include "cli.h"
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

static job *g_job;                                            /* for the signal handler */

static const char *const LEVELS[] = { "debug", "info", "warn", "error" };

size_t job_memory(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS m = { .cb = sizeof m };
    return GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m) ? m.WorkingSetSize : 0;
#else
    long total = 0, resident = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f && fscanf(f, "%ld %ld", &total, &resident) != 2) resident = 0;
    if (f) fclose(f);
    return (size_t)resident * (size_t)sysconf(_SC_PAGESIZE);
#endif
}

void job_line(jbuf *line)
{
    j_raw(line, "\n");
    if (!line->failed) {
        fwrite(line->v, 1, line->n, stdout);                  /* one call, so lines never mix */
        fflush(stdout);
    }
    j_free(line);
}

static void on_log(void *user, nm_level level, const char *message)
{
    job *j = user;
    if (!j->json) {
        if (level != NM_DEBUG) fprintf(stderr, "%s: %s\n", LEVELS[level], message);
        return;
    }
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "log");
    j_str(&b, "level", LEVELS[level]);
    j_str(&b, "msg", message);
    j_close(&b, '}');
    job_line(&b);
}

static void finish_stage(job *j)
{
    if (!j->stage[0]) return;
    double seconds = nm_now() - j->stage_start;
    if (j->json) {
        jbuf b = { 0 };
        j_open(&b, NULL, '{');
        j_str(&b, "t", "stage");
        j_str(&b, "stage", j->stage);
        j_num(&b, "seconds", seconds);
        j_close(&b, '}');
        job_line(&b);
    } else {
        fprintf(stderr, "  %-12s %7.2f s\n", j->stage, seconds);
    }
    j->stage[0] = 0;
}

static void on_progress(void *user, const nm_progress *p)
{
    job *j = user;
    double now = nm_now();
    bool changed = strcmp(j->stage, p->stage) != 0;
    if (changed) {
        finish_stage(j);
        snprintf(j->stage, sizeof j->stage, "%s", p->stage);
        j->stage_start = now;
    }
    if (!j->json || (!changed && now - j->last_line < 0.1)) return;
    j->last_line = now;
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "progress");
    j_str(&b, "stage", p->stage);
    j_num(&b, "done", (double)p->done);
    j_num(&b, "total", (double)p->total);
    j_num(&b, "areas", p->areas);
    j_num(&b, "connections", p->connections);
    j_num(&b, "elapsed", now - j->start);
    j_num(&b, "memory", (double)job_memory());
    j_close(&b, '}');
    job_line(&b);
}

void job_stage(job *j, const char *stage)
{
    nm_progress p = { .stage = stage };
    nm_report(&j->ctx, &p);
}

static void on_signal(int sig)
{
    (void)sig;
    if (g_job) atomic_store(&g_job->ctx.cancel, 1);
    signal(SIGINT, on_signal);                                /* Windows resets it after each use */
}

/* Plain read(): a thread that sits in fgets() holds the stdin lock, and exit() would wait for it. */
static void *read_stdin(void *user)
{
    job *j = user;
    char line[32];
    size_t n = 0;
    char c;
    while (read(0, &c, 1) == 1) {
        if (c == '\r') continue;
        if (c != '\n') {
            if (n < sizeof line - 1) line[n++] = c;
            continue;
        }
        line[n] = 0;
        n = 0;
        if (strcmp(line, "cancel") == 0) atomic_store(&j->ctx.cancel, 1);
    }
    return NULL;
}

void job_begin(job *j, const char *command, bool json, int threads)
{
    *j = (job){ .json = json, .start = nm_now(),
                .ctx = { .threads = threads, .user = j, .log = on_log, .progress = on_progress } };
    g_job = j;
    signal(SIGINT, on_signal);
    if (!json) return;
    pthread_t t;
    if (pthread_create(&t, NULL, read_stdin, j) == 0) pthread_detach(t);
    jbuf b = { 0 };
    j_open(&b, NULL, '{');
    j_str(&b, "t", "start");
    j_str(&b, "command", command);
    j_str(&b, "version", NM_VERSION);
    j_num(&b, "threads", nm_thread_count(&j->ctx));
    j_close(&b, '}');
    job_line(&b);
}

int job_end(job *j, nm_status st, const char *error)
{
    finish_stage(j);
    nm_world_destroy(j->world);
    nm_content_destroy(j->content);
    nm_bsp_free(j->bsp);
    const char *text = error && error[0] ? error : nm_status_text(st);
    const bool cancelled = st == NM_ERR_CANCELLED;
    if (j->json) {
        jbuf b = { 0 };
        j_open(&b, NULL, '{');
        j_str(&b, "t", "end");
        j_str(&b, "status", st == NM_OK ? "ok" : cancelled ? "cancelled" : "failed");
        if (st != NM_OK) j_str(&b, "error", text);
        j_num(&b, "seconds", nm_now() - j->start);
        j_close(&b, '}');
        job_line(&b);
    } else if (st != NM_OK) {
        fprintf(stderr, "%s%s\n", cancelled ? "" : "failed: ", text);
    }
    return st == NM_OK ? EXIT_DONE : cancelled ? EXIT_CANCELLED : EXIT_FAILED;
}
