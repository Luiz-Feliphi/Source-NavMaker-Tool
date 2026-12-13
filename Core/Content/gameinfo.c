/* gameinfo.txt SearchPaths, plus what Garry's Mod mounts besides them (addons, cfg/mount.cfg, game depots). */
#include "content_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p, *end; } tk;
enum { T_END, T_STR, T_OPEN, T_CLOSE };

static int tk_next(tk *t, char *buf, size_t cap)
{
    for (;;) {
        while (t->p < t->end && (unsigned char)*t->p <= ' ') t->p++;
        if (t->end - t->p >= 2 && t->p[0] == '/' && t->p[1] == '/') {
            while (t->p < t->end && *t->p != '\n') t->p++;
            continue;
        }
        break;
    }
    if (t->p >= t->end) return T_END;
    if (*t->p == '{') { t->p++; return T_OPEN; }
    if (*t->p == '}') { t->p++; return T_CLOSE; }
    size_t n = 0;
    if (*t->p == '"') {
        for (t->p++; t->p < t->end && *t->p != '"'; t->p++)
            if (n + 1 < cap) buf[n++] = *t->p;
        if (t->p < t->end) t->p++;
    } else {
        while (t->p < t->end && (unsigned char)*t->p > ' ' && *t->p != '{' && *t->p != '}' && *t->p != '"')
            if (n + 1 < cap) buf[n++] = *t->p++; else t->p++;
    }
    buf[n] = 0;
    return T_STR;
}

/* Calls fn(key, value) for each "key" "value" pair inside the block opened by `block` (case-insensitive). */
static void kv_block(const char *text, size_t size, const char *block, void (*fn)(void *, const char *, const char *),
                     void *user)
{
    tk t = { text, text + size };
    char a[1024], b[1024];
    int ty;
    while ((ty = tk_next(&t, a, sizeof a)) != T_END) {
        if (ty != T_STR || nm_icmp(a, block)) continue;
        tk save = t;
        if (tk_next(&t, b, sizeof b) != T_OPEN) { t = save; continue; }
        while ((ty = tk_next(&t, a, sizeof a)) == T_STR) {
            int vt = tk_next(&t, b, sizeof b);
            if (vt == T_STR) fn(user, a, b);
            else break;                                     /* nested block or damage: stop reading this one */
        }
        return;
    }
}

/* ---- mounting helpers ---- */

static void join(char *out, size_t cap, const char *a, const char *b)
{
    size_t n = (size_t)snprintf(out, cap, "%s/%s", a, b);
    if (n >= cap) { out[0] = 0; return; }
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
    for (;;) {                                                  /* "x/." and "x/" */
        size_t l = strlen(out);
        if (l > 2 && out[l - 1] == '.' && out[l - 2] == '/') out[l - 2] = 0;
        else if (l > 1 && out[l - 1] == '/') out[l - 1] = 0;
        else break;
    }
}

static void add_vpk(nm_content *c, const char *path)
{
    char dir[2048];
    if (!nm_ends_with(path, "_dir.vpk") && nm_ends_with(path, ".vpk")) {
        snprintf(dir, sizeof dir, "%.*s_dir.vpk", (int)(strlen(path) - 4), path);
        if (nm_path_kind(dir) == 1) path = dir;
    }
    nm_status st = nm_content_mount_vpk(c, path);
    if (st != NM_OK && nm_path_kind(path) == 1) nm_log(nm_content_ctx(c), NM_WARN, "cannot mount %s: %s", path, nm_status_text(st));
}

/* A search path folder: its loose files first, then every *_dir.vpk inside it. */
static void add_folder(nm_content *c, const char *path)
{
    if (nm_content_mount_dir(c, path) != NM_OK) return;
    nm_dirent *e;
    size_t n;
    if (nm_list_dir(path, &e, &n) != NM_OK) return;
    for (size_t i = 0; i < n; i++) {
        if (e[i].dir || !nm_ends_with(e[i].name, "_dir.vpk")) continue;
        char full[2048];
        join(full, sizeof full, path, e[i].name);
        add_vpk(c, full);
    }
    nm_free_dir(e, n);
}

/* "dir" + star: every subfolder, plus VPKs and GMAs sitting directly inside dir. */
static void add_wildcard(nm_content *c, const char *dir)
{
    nm_dirent *e;
    size_t n;
    if (nm_list_dir(dir, &e, &n) != NM_OK) return;
    for (size_t i = 0; i < n; i++) {
        char full[2048];
        join(full, sizeof full, dir, e[i].name);
        if (e[i].dir) add_folder(c, full);
        else if (nm_ends_with(e[i].name, ".gma")) {
            nm_status st = nm_content_mount_gma(c, full);
            if (st != NM_OK) nm_log(nm_content_ctx(c), NM_WARN, "cannot mount %s: %s", full, nm_status_text(st));
        } else if (nm_ends_with(e[i].name, ".vpk")) {
            size_t l = strlen(e[i].name);
            bool numbered = l > 8 && e[i].name[l - 8] == '_' && e[i].name[l - 7] >= '0' && e[i].name[l - 7] <= '9';
            if (!numbered) add_vpk(c, full);                   /* _000.vpk are data files of a _dir.vpk */
        }
    }
    nm_free_dir(e, n);
}

typedef struct { nm_content *c; char game_dir[1536], root[1536]; bool gmod; int depth; } gctx;

static bool wanted_key(const char *key)
{
    char k[256];
    snprintf(k, sizeof k, "%.255s", key);
    for (char *tok = k, *next; tok; tok = next) {
        next = strchr(tok, '+');
        if (next) *next++ = 0;
        if (!nm_icmp(tok, "game") || !nm_icmp(tok, "mod") || !nm_icmp(tok, "custom_mod") || !nm_icmp(tok, "download"))
            return true;
    }
    return false;
}

static void search_path(void *user, const char *key, const char *value)
{
    gctx *g = user;
    if (!wanted_key(key)) return;
    char full[2048];
    static const char gi[] = "|gameinfo_path|", all[] = "|all_source_engine_paths|";
    if (!nm_icmp(value, "") ) return;
    if (!strncmp(value, gi, sizeof gi - 1)) join(full, sizeof full, g->game_dir, value + sizeof gi - 1);
    else if (!strncmp(value, all, sizeof all - 1)) join(full, sizeof full, g->root, value + sizeof all - 1);
    else join(full, sizeof full, g->root, value);
    size_t l = strlen(full);
    if (l >= 2 && full[l - 1] == '*' && full[l - 2] == '/') { full[l - 2] = 0; add_wildcard(g->c, full); }
    else if (nm_ends_with(full, ".vpk")) add_vpk(g->c, full);
    else add_folder(g->c, full);
}

static void mount_game_rec(nm_content *c, const char *game_dir, int depth);

static void mount_cfg_entry(void *user, const char *key, const char *value)
{
    gctx *g = user;
    if (g->depth < 3) mount_game_rec(g->c, value, g->depth + 1);
}

static void depot_entry(void *user, const char *key, const char *value)
{
    static const char *const known[][3] = {
        { "hl2", "Half-Life 2", "hl2" }, { "cstrike", "Counter-Strike Source", "cstrike" },
        { "tf", "Team Fortress 2", "tf" }, { "dod", "Day of Defeat Source", "dod" },
        { "lostcoast", "Half-Life 2", "lostcoast" }, { "episodic", "Half-Life 2", "episodic" },
        { "ep2", "Half-Life 2", "ep2" } };
    gctx *g = user;
    if (strcmp(value, "1") || g->depth >= 3) return;
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        if (nm_icmp(key, known[i][0])) continue;
        char dir[2048], rel[512];
        snprintf(rel, sizeof rel, "../%s/%s", known[i][1], known[i][2]);
        join(dir, sizeof dir, g->root, rel);
        /* g->root is <steam>/common/<Game>; the sibling games live next to it */
        if (nm_path_kind(dir) == 2) mount_game_rec(g->c, dir, g->depth + 1);
    }
}

static void mount_game_rec(nm_content *c, const char *game_dir, int depth)
{
    gctx g = { .c = c, .depth = depth };
    join(g.game_dir, sizeof g.game_dir, game_dir, ".");
    char *slash = strrchr(g.game_dir, '/');
    const char *leaf = slash ? slash + 1 : g.game_dir;
    snprintf(g.root, sizeof g.root, "%.*s", slash ? (int)(slash - g.game_dir) : 0, g.game_dir);
    if (!slash) snprintf(g.root, sizeof g.root, ".");

    char path[2048];
    join(path, sizeof path, g.game_dir, "gameinfo.txt");
    uint8_t *text = NULL;
    size_t size = 0;
    g.gmod = !nm_icmp(leaf, "garrysmod");
    if (nm_read_file(path, &text, &size) == NM_OK) {
        kv_block((const char *)text, size, "searchpaths", search_path, &g);
        free(text);
    } else {
        nm_log(nm_content_ctx(c), NM_WARN, "no gameinfo.txt in %s; mounting the folder and its VPKs only", g.game_dir);
        add_folder(c, g.game_dir);
    }
    if (!g.gmod) return;
    join(path, sizeof path, g.game_dir, "cfg/mount.cfg");
    if (nm_read_file(path, &text, &size) == NM_OK) {
        kv_block((const char *)text, size, "mountcfg", mount_cfg_entry, &g);
        free(text);
    }
    join(path, sizeof path, g.game_dir, "cfg/mountdepots.txt");
    if (nm_read_file(path, &text, &size) == NM_OK) {
        /* g.root for a depot lookup is the GMod install folder, whose parent holds the other games */
        kv_block((const char *)text, size, "gamedepotsystem", depot_entry, &g);
        free(text);
    }
    /* Subscribed workshop addons: <steam>/steamapps/workshop/content/4000/<id>, every .gma (and LZMA *_legacy.bin). */
    char ws[2048];
    join(ws, sizeof ws, g.root, "../../workshop/content/4000");
    nm_dirent *ids;
    size_t nids;
    if (depth == 0 && nm_list_dir(ws, &ids, &nids) == NM_OK) {
        for (size_t i = 0; i < nids; i++) {
            char sub[2048];
            join(sub, sizeof sub, ws, ids[i].name);
            nm_dirent *files;
            size_t nf;
            if (!ids[i].dir || nm_list_dir(sub, &files, &nf) != NM_OK) continue;
            for (size_t k = 0; k < nf; k++) {
                if (!nm_ends_with(files[k].name, ".gma") && !nm_ends_with(files[k].name, "_legacy.bin")) continue;
                char full[2048];
                join(full, sizeof full, sub, files[k].name);
                nm_status st = nm_content_mount_gma(c, full);
                if (st != NM_OK) nm_log(nm_content_ctx(c), NM_WARN, "cannot mount %s: %s", full, nm_status_text(st));
            }
            nm_free_dir(files, nf);
        }
        nm_free_dir(ids, nids);
    }
}

nm_status nm_content_mount_game(nm_content *c, const char *game_dir)
{
    if (nm_path_kind(game_dir) != 2) return NM_ERR_IO;
    mount_game_rec(c, game_dir, 0);
    return NM_OK;
}
