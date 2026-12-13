/* Path and directory helpers shared by the content mounts. */
#include "content_internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

size_t nm_norm_path(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    const char *p = in;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        const char *e = p;
        while (*e && *e != '/' && *e != '\\') e++;
        size_t len = (size_t)(e - p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return 0;
        if (len && !(len == 1 && p[0] == '.')) {
            if (n + len + 2 > cap) return 0;
            if (n) out[n++] = '/';
            for (size_t i = 0; i < len; i++) out[n++] = (char)tolower((unsigned char)p[i]);
        }
        p = e;
    }
    if (cap) out[n] = 0;
    return n;
}

uint32_t nm_hash_path(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

int nm_icmp(const char *a, const char *b)
{
    for (; *a && tolower((unsigned char)*a) == tolower((unsigned char)*b); a++, b++) {}
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

bool nm_ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && nm_icmp(s + a - b, suffix) == 0;
}

#ifdef _WIN32
static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n ? malloc((size_t)n * sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *narrow(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = n ? malloc((size_t)n) : NULL;
    if (s) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}
#endif

int nm_path_kind(const char *path)
{
#ifdef _WIN32
    wchar_t *w = widen(path);
    DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    return a & FILE_ATTRIBUTE_DIRECTORY ? 2 : 1;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 2 : 1;
#endif
}

static int dirent_cmp(const void *a, const void *b)
{ return nm_icmp(((const nm_dirent *)a)->name, ((const nm_dirent *)b)->name); }

nm_status nm_list_dir(const char *path, nm_dirent **out, size_t *count)
{
    nm_dirent *v = NULL;
    size_t n = 0, cap = 0;
    *out = NULL;
    *count = 0;
#ifdef _WIN32
    size_t pl = strlen(path);
    char *pat = malloc(pl + 3);
    if (!pat) return NM_ERR_MEMORY;
    memcpy(pat, path, pl);
    memcpy(pat + pl, "/*", 3);
    wchar_t *wp = widen(pat);
    free(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = wp ? FindFirstFileW(wp, &fd) : INVALID_HANDLE_VALUE;
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return NM_ERR_IO;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            nm_dirent *t = realloc(v, cap * sizeof *v);
            if (!t) { nm_free_dir(v, n); FindClose(h); return NM_ERR_MEMORY; }
            v = t;
        }
        v[n].name = narrow(fd.cFileName);
        v[n].dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (v[n].name) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(path);
    if (!d) return NM_ERR_IO;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            nm_dirent *t = realloc(v, cap * sizeof *v);
            if (!t) { nm_free_dir(v, n); closedir(d); return NM_ERR_MEMORY; }
            v = t;
        }
        size_t fl = strlen(path) + strlen(e->d_name) + 2;
        char *full = malloc(fl);
        if (!full) continue;
        snprintf(full, fl, "%s/%s", path, e->d_name);
        v[n].dir = nm_path_kind(full) == 2;
        free(full);
        v[n].name = strdup(e->d_name);
        if (v[n].name) n++;
    }
    closedir(d);
#endif
    if (n > 1) qsort(v, n, sizeof *v, dirent_cmp);
    *out = v;
    *count = n;
    return NM_OK;
}

void nm_free_dir(nm_dirent *e, size_t count)
{
    for (size_t i = 0; i < count; i++) free(e[i].name);
    free(e);
}

nm_status nm_read_at(const char *path, uint64_t ofs, void *buf, size_t n)
{
    FILE *f = nm_fopen(path, "rb");
    if (!f) return NM_ERR_IO;
    nm_status st = NM_ERR_IO;
#ifdef _WIN32
    int sk = _fseeki64(f, (long long)ofs, SEEK_SET);
#else
    int sk = fseeko(f, (off_t)ofs, SEEK_SET);
#endif
    if (sk == 0 && (n == 0 || fread(buf, 1, n, f) == n)) st = NM_OK;
    fclose(f);
    return st;
}
