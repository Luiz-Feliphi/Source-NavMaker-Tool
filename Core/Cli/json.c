#include "cli.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static bool room(jbuf *j, size_t more)
{
    if (j->failed) return false;
    if (j->n + more + 1 <= j->cap) return true;
    size_t cap = (j->n + more + 1) * 2;
    char *v = realloc(j->v, cap);
    if (!v) {
        j->failed = true;
        return false;
    }
    j->v = v;
    j->cap = cap;
    return true;
}

void j_raw(jbuf *j, const char *fmt, ...)
{
    va_list a, b;
    va_start(a, fmt);
    va_copy(b, a);
    int n = vsnprintf(NULL, 0, fmt, a);
    va_end(a);
    if (n >= 0 && room(j, (size_t)n)) {
        vsnprintf(j->v + j->n, (size_t)n + 1, fmt, b);
        j->n += (size_t)n;
    }
    va_end(b);
}

/* Length of the valid UTF-8 sequence at s, 0 when broken. Names from maps may use any code page. */
static int utf8_length(const unsigned char *s)
{
    int n = s[0] < 0x80 ? 1 : s[0] >= 0xc2 && s[0] < 0xe0 ? 2 : (s[0] & 0xf0) == 0xe0 ? 3 : s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : 0;
    for (int i = 1; i < n; i++)
        if ((s[i] & 0xc0) != 0x80) return 0;
    if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] > 0x9f) || (s[0] == 0xf0 && s[1] < 0x90) ||
        (s[0] == 0xf4 && s[1] > 0x8f))
        return 0;
    return n;
}

static void quoted(jbuf *j, const char *text)
{
    const unsigned char *s = (const unsigned char *)(text ? text : "");
    j_raw(j, "\"");
    while (*s) {
        int n = utf8_length(s);
        if (*s == '"' || *s == '\\') j_raw(j, "\\%c", *s);
        else if (*s < 0x20) j_raw(j, "\\u%04x", *s);
        else if (n == 0) j_raw(j, "?");
        else j_raw(j, "%.*s", n, (const char *)s);
        s += n ? n : 1;
    }
    j_raw(j, "\"");
}

static void key_part(jbuf *j, const char *key)
{
    if (j->n && j->v[j->n - 1] != '{' && j->v[j->n - 1] != '[') j_raw(j, ",");
    if (key) {
        quoted(j, key);
        j_raw(j, ":");
    }
}

void j_open(jbuf *j, const char *key, char bracket)
{
    key_part(j, key);
    j_raw(j, "%c", bracket);
}

void j_close(jbuf *j, char bracket) { j_raw(j, "%c", bracket); }

void j_str(jbuf *j, const char *key, const char *value)
{
    key_part(j, key);
    quoted(j, value);
}

static void number(jbuf *j, double v)
{
    if (!(v > -1e300 && v < 1e300)) v = 0;                    /* JSON has no infinity and no NaN */
    if (v == (double)(int64_t)v) j_raw(j, "%lld", (long long)v);
    else j_raw(j, "%.7g", v);
}

void j_num(jbuf *j, const char *key, double value)
{
    key_part(j, key);
    number(j, value);
}

void j_bool(jbuf *j, const char *key, bool value)
{
    key_part(j, key);
    j_raw(j, value ? "true" : "false");
}

void j_vec(jbuf *j, const char *key, nm_vec3 v)
{
    key_part(j, key);
    j_raw(j, "[");
    number(j, v.x);
    j_raw(j, ",");
    number(j, v.y);
    j_raw(j, ",");
    number(j, v.z);
    j_raw(j, "]");
}

void j_free(jbuf *j)
{
    free(j->v);
    *j = (jbuf){ 0 };
}
