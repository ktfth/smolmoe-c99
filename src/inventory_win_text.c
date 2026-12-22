/* Text for the Windows collection: UTF-16 to bounded UTF-8, registry strings and
 * environment expansion. No system state is read here. */
#include "inventory_win.h"
#include "sha256.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define EXPANDED_MAX 32767 /* units; what a Windows command line can hold */

void *win_alloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fputs("smolmoe-inventario: sem memória\n", stderr);
        exit(2);
    }
    return q;
}

wchar_t *win_dup(const wchar_t *s, size_t n) {
    wchar_t *d = (wchar_t *)win_alloc(NULL, (n + 1) * sizeof(*d));
    memcpy(d, s, n * sizeof(*d));
    d[n] = 0;
    return d;
}

wchar_t *win_join(const wchar_t *a, const wchar_t *b) {
    size_t n = wcslen(a), m = wcslen(b);
    wchar_t *d = (wchar_t *)win_alloc(NULL, (n + m + 1) * sizeof(*d));
    memcpy(d, a, n * sizeof(*d));
    memcpy(d + n, b, (m + 1) * sizeof(*d));
    return d;
}

/* ---- UTF-8 -------------------------------------------------------------------- */

static void grow(Str *b, size_t more) {
    if (b->n + more + 1 <= b->cap) return;
    b->cap = (b->n + more + 1) * 2;
    b->s = (char *)win_alloc(b->s, b->cap);
}

void str_add(Str *b, const char *s) {
    size_t n = strlen(s);
    grow(b, n);
    memcpy(b->s + b->n, s, n + 1);
    b->n += n;
}

void str_fmt(Str *b, const char *fmt, ...) {
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    grow(b, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(b->s + b->n, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)n;
}

void str_free(Str *b) {
    free(b->s);
    memset(b, 0, sizeof(*b));
}

/* One code point at w[*i], advancing it; -1 for a lone surrogate. */
static long next_code(const wchar_t *w, size_t n, size_t *i) {
    unsigned a = (unsigned)w[(*i)++], b;
    if (a < 0xD800 || a > 0xDFFF) return (long)a;
    if (a > 0xDBFF || *i == n) return -1;
    b = (unsigned)w[*i];
    if (b < 0xDC00 || b > 0xDFFF) return -1;
    ++*i;
    return (long)(0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00));
}

static size_t put_code(char out[4], unsigned long c) {
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xC0 | (c >> 6));
        out[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 63));
        out[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 63));
    out[2] = (char)(0x80 | ((c >> 6) & 63));
    out[3] = (char)(0x80 | (c & 63));
    return 4;
}

void str_wide(Str *b, const wchar_t *w, size_t n, size_t max) {
    size_t i = 0, used = 0;
    /* A value that already reads like the mark below gets one of its own. */
    int lossy = 0, k = 0;
    static const wchar_t mark[] = L"[sha256:";
    grow(b, 0);
    b->s[b->n] = 0;
    while (i < n) {
        char u[4];
        size_t len;
        long c = next_code(w, n, &i);
        k = c == (long)mark[k] ? k + 1 : c == (long)mark[0];
        if (!mark[k]) lossy = 1, k = 0;
        if (c < 32 || c == 127) lossy = 1, c = '?';
        len = put_code(u, (unsigned long)c);
        if (used + len > max) {
            lossy = 1;
            break;
        }
        grow(b, len);
        memcpy(b->s + b->n, u, len);
        b->n += len;
        b->s[b->n] = 0;
        used += len;
    }
    if (lossy) {
        char hex[65];
        sha256_hex(w, n * sizeof(*w), 32, hex);
        str_fmt(b, " [sha256:%s]", hex);
    }
}

char *win_utf8(const wchar_t *w, size_t max) {
    Str b = {0};
    str_wide(&b, w, wcslen(w), max);
    return b.s;
}

wchar_t *win_wide(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    wchar_t *w = (wchar_t *)win_alloc(NULL, ((size_t)(n > 0 ? n : 0) + 1) * sizeof(*w));
    w[0] = 0;
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    return w;
}

void win_note(InvList *notes, const char *fmt, ...) {
    Str b = {0};
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    grow(&b, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(b.s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    inv_note(notes, b.s);
    str_free(&b);
}

/* ---- registry strings ----------------------------------------------------------- */

wchar_t *win_reg_text(const unsigned char *data, size_t bytes, int *odd) {
    size_t n = bytes / 2, len = 0, i;
    wchar_t *w = (wchar_t *)win_alloc(NULL, (n + 1) * sizeof(*w));
    if (n) memcpy(w, data, n * 2); /* data has no alignment to rely on */
    w[n] = 0;
    while (len < n && w[len]) ++len;
    *odd = (int)(bytes & 1);
    for (i = len; i < n; ++i) *odd |= w[i] != 0;
    return w;
}

/* ---- environment ------------------------------------------------------------------ */

static size_t env_index(const WinEnv *e, const wchar_t *name, size_t n) {
    size_t i;
    for (i = 0; i < e->count; ++i)
        if (wcslen(e->name[i]) == n && !_wcsnicmp(e->name[i], name, n)) break;
    return i;
}

void win_env_set(WinEnv *e, const wchar_t *name, const wchar_t *value) {
    size_t i = env_index(e, name, wcslen(name));
    wchar_t *copy = win_dup(value, wcslen(value));
    if (i == e->count) {
        e->name = (wchar_t **)win_alloc(e->name, (i + 1) * sizeof(*e->name));
        e->value = (wchar_t **)win_alloc(e->value, (i + 1) * sizeof(*e->value));
        e->name[i] = win_dup(name, wcslen(name));
        ++e->count;
    } else {
        free(e->value[i]);
    }
    e->value[i] = copy;
}

const wchar_t *win_env_get(const WinEnv *e, const wchar_t *name, size_t n) {
    size_t i = env_index(e, name, n);
    return i < e->count ? e->value[i] : NULL;
}

void win_env_copy(WinEnv *to, const WinEnv *from) {
    size_t i;
    for (i = 0; i < from->count; ++i) win_env_set(to, from->name[i], from->value[i]);
}

void win_env_free(WinEnv *e) {
    size_t i;
    for (i = 0; i < e->count; ++i) free(e->name[i]), free(e->value[i]);
    free(e->name), free(e->value);
    memset(e, 0, sizeof(*e));
}

wchar_t *win_expand(const wchar_t *s, const WinEnv *e, int *missing) {
    size_t n = 0, cap = wcslen(s) + 1;
    wchar_t *out = (wchar_t *)win_alloc(NULL, cap * sizeof(*out));
    *missing = 0;
    while (*s) {
        const wchar_t *end = *s == L'%' ? wcschr(s + 1, L'%') : NULL, *value;
        size_t len = end ? (size_t)(end - s - 1) : 0, copy = 1;
        value = len ? win_env_get(e, s + 1, len) : NULL;
        if (value && n + wcslen(value) <= EXPANDED_MAX) {
            size_t v = wcslen(value);
            cap += v;
            out = (wchar_t *)win_alloc(out, cap * sizeof(*out));
            memcpy(out + n, value, v * sizeof(*out));
            n += v;
            s = end + 1;
            continue;
        }
        /* An unknown name is kept whole. In "100% %X%" what follows the first '%' is not a name. */
        if (value || (len && wcscspn(s + 1, L" \\/:\"%") == len)) {
            ++*missing;
            copy = len + 2;
        }
        memcpy(out + n, s, copy * sizeof(*out));
        n += copy;
        s += copy;
    }
    out[n] = 0;
    return out;
}
