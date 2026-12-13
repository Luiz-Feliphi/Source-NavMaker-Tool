/* Where the games are: Steam's own list of library folders, and the folder a map lies in. */
#include "cli.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static const char *const DIRS[NM_NUM_GAMES] = {
    [NM_GAME_GMOD] = "GarrysMod/garrysmod", [NM_GAME_TF2] = "Team Fortress 2/tf",
    [NM_GAME_CSS] = "Counter-Strike Source/cstrike", [NM_GAME_HL2MP] = "Half-Life 2 Deathmatch/hl2mp",
};

bool path_exists(const char *path)
{
#ifdef _WIN32
    wchar_t w[PATH_SIZE];
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, PATH_SIZE) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
#else
    return access(path, F_OK) == 0;
#endif
}

static bool has_gameinfo(const char *dir)
{
    char p[PATH_SIZE + 16];
    snprintf(p, sizeof p, "%s/gameinfo.txt", dir);
    return path_exists(p);
}

static bool steam_root(char out[PATH_SIZE])
{
#ifdef _WIN32
    wchar_t w[PATH_SIZE];
    DWORD size = sizeof w;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, NULL, w, &size) == 0 &&
           WideCharToMultiByte(CP_UTF8, 0, w, -1, out, PATH_SIZE, NULL, NULL) > 0;
#else
    const char *home = getenv("HOME");
    return home && snprintf(out, PATH_SIZE, "%s/.steam/steam", home) < PATH_SIZE;
#endif
}

static bool in_library(const char *common, nm_game g, char dir[PATH_SIZE])
{
    return snprintf(dir, PATH_SIZE, "%s/%s", common, DIRS[g]) < PATH_SIZE && has_gameinfo(dir);
}

/* The value of the next "path" line at *at, with \\ turned into /. */
static bool next_path(const char **at, char out[PATH_SIZE])
{
    const char *p = strstr(*at, "\"path\"");
    if (!p || !(p = strchr(p + 6, '"'))) return false;
    size_t n = 0;
    for (p++; *p && *p != '"' && n < PATH_SIZE - 1; p++) {
        if (*p == '\\' && p[1] == '\\') p++;
        out[n++] = *p == '\\' ? '/' : *p;
    }
    out[n] = 0;
    *at = p;
    return true;
}

bool game_find(nm_game g, char dir[PATH_SIZE])
{
    const char *fixed = getenv("NM_STEAM");
    if (fixed) return in_library(fixed, g, dir);
    char root[PATH_SIZE], path[PATH_SIZE + 64];
    if (!steam_root(root)) return false;
    snprintf(path, sizeof path, "%s/steamapps/libraryfolders.vdf", root);
    uint8_t *text = NULL;
    size_t size;
    bool found = false;
    if (nm_read_file(path, &text, &size) == NM_OK) {
        const char *at = (const char *)text;
        while (!found && next_path(&at, root)) {
            snprintf(path, sizeof path, "%s/steamapps/common", root);
            found = in_library(path, g, dir);
        }
        free(text);
    } else {
        snprintf(path, sizeof path, "%s/steamapps/common", root);
        found = in_library(path, g, dir);
    }
    return found;
}

bool game_dir_above(const char *file, char dir[PATH_SIZE])
{
    if (snprintf(dir, PATH_SIZE, "%s", file) >= PATH_SIZE) return false;
    for (char *p = dir; *p; p++)
        if (*p == '\\') *p = '/';
    for (char *cut; (cut = strrchr(dir, '/'));) {
        *cut = 0;
        if (has_gameinfo(dir)) return true;
    }
    return false;
}

bool game_guess(const char *dir, nm_game *g)
{
    const char *name = strrchr(dir, '/');
    name = name ? name + 1 : dir;
    for (int i = 0; i < NM_NUM_GAMES; i++)
        if (strcasecmp(name, strrchr(DIRS[i], '/') + 1) == 0) return *g = (nm_game)i, true;
    return false;
}
