/* Entity lump: text of { "key" "value" ... } blocks. Repeated keys and order are kept; damage is skipped. */
#include "bsp_internal.h"
#include <stdlib.h>

typedef struct { char *p, *end; } scan;

static void skip_ws(scan *s)
{
    for (;;) {
        while (s->p < s->end && ((unsigned char)*s->p <= ' ')) s->p++;
        if (s->end - s->p >= 2 && s->p[0] == '/' && s->p[1] == '/') { while (s->p < s->end && *s->p != '\n') s->p++; continue; }
        return;
    }
}

/* A quoted string, terminated in place, or NULL when the next token is not one. */
static char *quoted(scan *s)
{
    skip_ws(s);
    if (s->p >= s->end || *s->p != '"') return NULL;
    char *start = ++s->p;
    while (s->p < s->end && *s->p != '"') s->p++;
    if (s->p >= s->end) return NULL;                       /* unterminated: the rest of the lump is junk */
    *s->p++ = 0;
    return start;
}

static int ci_eq(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

nm_status bsp_parse_entities(nm_ctx *ctx, bsp_arena *a, const uint8_t *text, size_t size, nm_bsp *b)
{
    a->entity_text = malloc(size + 1);
    if (!a->entity_text) return NM_ERR_MEMORY;
    memcpy(a->entity_text, text, size);
    a->entity_text[size] = 0;
    scan s = { a->entity_text, a->entity_text + strlen(a->entity_text) };      /* a NUL ends the text */
    uint32_t ecap = 0, kcap = 0;
    static const char empty[] = "";

    for (;;) {
        skip_ws(&s);
        if (s.p >= s.end) break;
        if (*s.p != '{') {                                  /* junk between entities */
            if (*s.p == '"') { if (!quoted(&s)) break; } else s.p++;
            continue;
        }
        s.p++;
        if (b->num_entities == ecap) {
            ecap = ecap ? ecap * 2 : 256;
            nm_bsp_entity *t = realloc(b->entities, (size_t)ecap * sizeof *t);
            if (!t) return NM_ERR_MEMORY;
            b->entities = t;
        }
        nm_bsp_entity *e = &b->entities[b->num_entities++];
        *e = (nm_bsp_entity){ .classname = empty, .first_kv = b->num_kvs, .model = -1 };
        for (;;) {
            skip_ws(&s);
            if (s.p >= s.end) break;
            if (*s.p == '}') { s.p++; break; }
            if (*s.p == '{') break;                         /* previous entity lacked its '}' */
            char *k = quoted(&s);
            if (!k) { if (s.p < s.end && *s.p != '"') s.p++; else if (s.p >= s.end) break; continue; }
            skip_ws(&s);
            if (s.p < s.end && *s.p != '"') continue;       /* key without value */
            char *v = quoted(&s);
            if (!v) break;
            if (b->num_kvs == kcap) {
                kcap = kcap ? kcap * 2 : 2048;
                nm_kv *t = realloc(b->kvs, (size_t)kcap * sizeof *t);
                if (!t) return NM_ERR_MEMORY;
                b->kvs = t;
            }
            b->kvs[b->num_kvs++] = (nm_kv){ k, v };
            e->num_kv++;
        }
    }
    for (uint32_t i = 0; i < b->num_entities; i++) {
        nm_bsp_entity *e = &b->entities[i];
        for (uint32_t k = 0; k < e->num_kv; k++) {
            const nm_kv *kv = &b->kvs[e->first_kv + k];
            if (e->classname == empty && ci_eq(kv->key, "classname")) e->classname = kv->value;
            if (e->model < 0 && ci_eq(kv->key, "model") && kv->value[0] == '*') {
                long n = strtol(kv->value + 1, NULL, 10);
                if (n >= 0 && n < (long)b->num_models) e->model = (int32_t)n;
            }
        }
    }
    nm_log(ctx, NM_DEBUG, "bsp: %u entities, %u keys", b->num_entities, b->num_kvs);
    return NM_OK;
}
