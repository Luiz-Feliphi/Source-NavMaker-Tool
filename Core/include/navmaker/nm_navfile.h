/* NAV file reading and writing. Layout: source-sdk-2013/src/game/server/nav_file.cpp. */
#ifndef NM_NAVFILE_H
#define NM_NAVFILE_H
#include "nm_mesh.h"

typedef enum nm_game { NM_GAME_GMOD, NM_GAME_TF2, NM_GAME_CSS, NM_GAME_HL2MP, NM_NUM_GAMES } nm_game;

typedef struct nm_game_format { const char *id, *name; uint32_t version, subversion; } nm_game_format;
const nm_game_format *nm_game_format_of(nm_game g);
bool nm_game_from_id(const char *id, nm_game *out);       /* "gmod", "tf2", "css", "hl2mp" */

/* Reads versions 5..16. A file that ends early is an error. Game-specific bytes whose layout is known for the
 * subversion go to the custom fields; a subversion we do not know is refused instead of guessed. */
nm_status nm_nav_read(nm_ctx *ctx, const void *data, size_t size, nm_mesh **out);
nm_status nm_nav_load(nm_ctx *ctx, const char *path, nm_mesh **out);

/* Writes mesh->version / subversion. Refuses (NM_ERR_FORMAT, with a log line) a mesh that the engine would
 * reject or misread: dangling IDs, counts over the field size, duplicate IDs. Buffer freed with free(). */
nm_status nm_nav_write(nm_ctx *ctx, const nm_mesh *m, void **data, size_t *size);
nm_status nm_nav_save(nm_ctx *ctx, const nm_mesh *m, const char *path);     /* atomic */

/* Convert a mesh to what a game expects (version, subversion, custom data). Logs what was dropped. */
nm_status nm_nav_retarget(nm_ctx *ctx, nm_mesh *m, nm_game game);

#endif
