/* Read-only game file system: loose folders, VPK (v1/v2), GMA, zip (BSP pak lump).
 * Needed because static prop collision lives in .mdl/.phy files, not in the BSP. */
#ifndef NM_CONTENT_H
#define NM_CONTENT_H
#include "nm_common.h"

typedef struct nm_content nm_content;

nm_content *nm_content_create(nm_ctx *ctx);
void nm_content_destroy(nm_content *c);

/* Later mounts have lower priority. Missing paths return NM_ERR_IO and leave the object usable. */
nm_status nm_content_mount_dir(nm_content *c, const char *path);
nm_status nm_content_mount_vpk(nm_content *c, const char *dir_vpk_path);
nm_status nm_content_mount_gma(nm_content *c, const char *path);
/* Copies `data`. Entries: stored, deflate, and LZMA (method 14, used by the TF2 pak lump). */
nm_status nm_content_mount_zip(nm_content *c, const void *data, size_t size);
/* A zip inside a larger file, read piece by piece when needed: the pak lump of a big map is over 1 GB. */
nm_status nm_content_mount_zip_at(nm_content *c, const char *path, uint64_t ofs, uint64_t size);
/* Mounts everything the gameinfo.txt SearchPaths name, plus GMod addon folders and its mounted content.
 * game_dir is the folder that holds gameinfo.txt, e.g. ".../Team Fortress 2/tf". */
nm_status nm_content_mount_game(nm_content *c, const char *game_dir);

/* Thread-safe after mounting. path: any case, either slash, e.g. "models/props/x.phy". Free with free(). */
nm_status nm_content_read(const nm_content *c, const char *path, uint8_t **data, size_t *size);
bool nm_content_exists(const nm_content *c, const char *path);

/* Raw LZMA stream with its 5 property bytes; also what compressed BSP lumps hold after their header. */
nm_status nm_lzma_decode(const uint8_t props[5], const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size);

#endif
