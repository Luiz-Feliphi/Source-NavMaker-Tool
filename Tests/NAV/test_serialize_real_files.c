/* The acceptance test: every NAV the installed games ship (Garry's Mod folders, the TF2 misc VPK) is read and written
 * again and must come out byte for byte identical. The TF2 files come from the VPK read right here, so the test
 * does not wait for nm_content. */
#include "nav_util.h"

static int files, bad_files;

/* NM_NAV_DUMP=<dir>: also leaves each file there as <game>__<name>.nav for the engine-reader check. */
static void dump(const char *game, const char *name, const uint8_t *data, size_t size)
{
    const char *dir = getenv("NM_NAV_DUMP");
    if (!dir) return;
    const char *base = strrchr(name, '/'); base = base ? base + 1 : name;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s__%s", dir, game, base);
    nm_write_file_atomic(path, data, size);
}

static void roundtrip(const char *game, const char *name, const uint8_t *data, size_t size)
{
    dump(game, name, data, size);
    nm_mesh *m = NULL;
    void *out = NULL; size_t out_size = 0;
    files++;
    nm_status st = nm_nav_read(&nav_quiet, data, size, &m);
    bool same = st == NM_OK && nm_nav_write(&nav_quiet, m, &out, &out_size) == NM_OK && out_size == size && !memcmp(out, data, size);
    if (!same) { bad_files++; printf("NOT IDENTICAL: %s (read status %d)\n", name, st); }
    CHECK(same);
    if (m) {
        CHECK(m->version == 16 && m->num_areas > 0);
        for (uint32_t i = 0; i < m->num_areas && i < 50; i++) CHECK(m->areas[i].nw.x < m->areas[i].se.x);
    }
    nm_mesh_free(m); free(out);
}

static void gmod(const char *root)
{
    static const char *rel[] = {
        "GarrysMod/garrysmod/maps/gm_construct.nav", "GarrysMod/garrysmod/maps/gm_flatgrass.nav",
        "GarrysMod/garrysmod/addons/stalker_texture/maps/anarchycell_l01_escape.nav",
        "GarrysMod/garrysmod/addons/gm_prosperity_d/maps/gm_prosperity.nav" };
    for (int i = 0; i < 4; i++) {
        char path[1024]; uint8_t *d; size_t n;
        snprintf(path, sizeof path, "%s/%s", root, rel[i]);
        if (nm_read_file(path, &d, &n) != NM_OK) continue;
        roundtrip("gmod", rel[i], d, n);
        free(d);
    }
}

/* ---- VPK v1/v2 directory walk: only what is needed to pull out maps/*.nav ---- */
static uint32_t u32at(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void tf2(const char *root)
{
    char dir[1024]; uint8_t *d; size_t n;
    snprintf(dir, sizeof dir, "%s/Team Fortress 2/tf/tf2_misc_dir.vpk", root);
    if (nm_read_file(dir, &d, &n) != NM_OK) return;
    if (n < 28 || u32at(d) != 0x55AA1234u) { CHECK(!"vpk signature"); free(d); return; }
    uint32_t ver = u32at(d + 4), tree = u32at(d + 8), head = ver == 2 ? 28 : 12;
    const uint8_t *p = d + head, *end = p + tree;
    size_t data_base = head + tree;
    while (p < end && *p) {
        const char *ext = (const char *)p; p += strlen(ext) + 1;
        while (p < end && *p) {
            const char *path = (const char *)p; p += strlen(path) + 1;
            while (p < end && *p) {
                const char *name = (const char *)p; p += strlen(name) + 1;
                if (p + 18 > end) { free(d); CHECK(!"vpk entry"); return; }
                uint32_t pre = p[4] | p[5] << 8, arch = p[6] | p[7] << 8, off = u32at(p + 8), len = u32at(p + 12);
                const uint8_t *preload = p + 18;
                p += 18 + pre;
                if (strcmp(ext, "nav") || strcmp(path, "maps")) continue;
                uint8_t *buf = malloc(pre + len + 1);
                memcpy(buf, preload, pre);
                if (arch == 0x7FFF) memcpy(buf + pre, d + data_base + off, len);
                else {
                    char fn[1100];
                    snprintf(fn, sizeof fn, "%.*s_%03u.vpk", (int)(strlen(dir) - 8), dir, arch);
                    FILE *f = nm_fopen(fn, "rb");
                    CHECK(f && !fseek(f, (long)off, SEEK_SET) && fread(buf + pre, 1, len, f) == len);
                    if (f) fclose(f);
                }
                char label[300]; snprintf(label, sizeof label, "tf2_misc:maps/%s.nav", name);
                roundtrip("tf2", label, buf, pre + len);
                free(buf);
            }
            p++;
        }
        p++;
    }
    free(d);
}

int main(void)
{
    const char *root = getenv("NM_STEAM");
    if (!root) root = "C:/Program Files (x86)/Steam/steamapps/common";
    gmod(root);
    tf2(root);
    if (!files) { puts("no NAV files found; skipped"); return NM_SKIP; }
    printf("%d real NAV files, %d not identical\n", files, bad_files);
    return nm_test_done();
}
