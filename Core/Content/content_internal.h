/* Private to nm_content. */
#ifndef NM_CONTENT_INTERNAL_H
#define NM_CONTENT_INTERNAL_H
#include "navmaker/nm_content.h"

/* Raw deflate stream that must expand to exactly out_size bytes. */
nm_status nm_inflate(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size);


/* ---- path helpers (pathutil.c) ---- */
/* Lower-case, forward slashes, no leading "/" or "./", no empty parts. Returns the length, or 0 when `in` is empty,
 * too long for cap, or holds a ".." part (nothing may climb out of a mount). */
size_t nm_norm_path(const char *in, char *out, size_t cap);
uint32_t nm_hash_path(const char *normalised);
int nm_path_kind(const char *path);                      /* 0 missing, 1 file, 2 directory */
typedef struct { char *name; bool dir; } nm_dirent;
/* Names only, sorted case-insensitively; "." and ".." left out. Free with nm_free_dir. */
nm_status nm_list_dir(const char *path, nm_dirent **out, size_t *count);
void nm_free_dir(nm_dirent *e, size_t count);
/* Positioned read of exactly n bytes from a file opened and closed inside the call (thread-safe). */
nm_status nm_read_at(const char *path, uint64_t ofs, void *buf, size_t n);
bool nm_ends_with(const char *s, const char *suffix);    /* case-insensitive */
int nm_icmp(const char *a, const char *b);

/* ---- search paths (gameinfo.c) ---- */
bool nm_content_has(const nm_content *c, const char *path);   /* was this source already mounted? */
nm_ctx *nm_content_ctx(const nm_content *c);

#endif
