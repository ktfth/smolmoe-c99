/* Decoding and picking the useful part of a log: see logtext.h. */
#include "logtext.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- decoding ------------------------------------------------------------ */

/* Bytes 0x80-0xFF. */
static const uint16_t CP850[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC,
    0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00F8,
    0x00A3, 0x00D8, 0x00D7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x00AE,
    0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
    0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C,
    0x00E3, 0x00C3, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4, 0x00F0, 0x00D0, 0x00CA, 0x00CB,
    0x00C8, 0x0131, 0x00CD, 0x00CE, 0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580, 0x00D3, 0x00DF,
    0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE, 0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
    0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8, 0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2,
    0x25A0, 0x00A0};
/* Bytes 0x80-0x9F; from 0xA0 on CP1252 is Latin-1. */
static const uint16_t CP1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D,
    0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
    0x0153, 0x009D, 0x017E, 0x0178};

typedef enum { ENC_UTF8, ENC_UTF16LE, ENC_UTF16BE, ENC_CP850, ENC_CP1252 } Encoding;

/* Length of the valid UTF-8 sequence at s, 0 when there is none. */
static size_t utf8_len(const unsigned char *s, size_t n) {
    size_t need = s[0] < 0x80 ? 1 : s[0] >= 0xc2 && s[0] < 0xe0 ? 2 : (s[0] & 0xf0) == 0xe0 ? 3 : s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : 0;
    size_t i;
    if (!need || need > n) return 0;
    for (i = 1; i < need; ++i)
        if ((s[i] & 0xc0) != 0x80) return 0;
    if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] >= 0xa0) || (s[0] == 0xf0 && s[1] < 0x90) ||
        (s[0] == 0xf4 && s[1] >= 0x90))
        return 0;
    return need;
}

/* CP850 has its accented letters at 0x80-0xA7 and 0xC6 (ã); CP1252 has them at 0xC0-0xFF, where CP850 has
 * box drawing and capitals that Portuguese hardly uses. */
static Encoding ansi_or_oem(const unsigned char *s, size_t n) {
    size_t i, oem = 0, ansi = 0;
    for (i = 0; i < n; ++i) {
        if ((s[i] >= 0x80 && s[i] <= 0xa7) || s[i] == 0xc6 || s[i] == 0xe4) ++oem;
        else if (s[i] >= 0xe0 && s[i] != 0xff) ++ansi;
    }
    return ansi > oem ? ENC_CP1252 : ENC_CP850;
}

static Encoding guess(const unsigned char *s, size_t n) {
    size_t i = 0, good = 0, bad = 0;
    while (i < n) {
        size_t k = utf8_len(s + i, n - i);
        if (!k) ++bad, ++i;
        else {
            if (k > 1) ++good;
            i += k;
        }
    }
    return bad <= good ? ENC_UTF8 : ansi_or_oem(s, n);
}

/* The next code point; U+FFFD for what is not valid. */
static uint32_t next_char(const unsigned char *s, size_t n, Encoding enc, size_t *i) {
    const unsigned char *p = s + *i;
    size_t left = n - *i, k;
    if (enc == ENC_UTF16LE || enc == ENC_UTF16BE) {
        const int hi = enc == ENC_UTF16LE;
        uint32_t a, b;
        if (left < 2) return *i = n, 0xfffd;
        a = (uint32_t)p[hi] << 8 | p[!hi];
        *i += 2;
        if (a < 0xd800 || a > 0xdfff) return a;
        if (a > 0xdbff || left < 4) return 0xfffd;
        b = (uint32_t)p[2 + hi] << 8 | p[2 + !hi];
        if (b < 0xdc00 || b > 0xdfff) return 0xfffd;
        *i += 2;
        return 0x10000 + ((a - 0xd800) << 10) + (b - 0xdc00);
    }
    if (p[0] < 0x80) return ++*i, p[0];
    if (enc == ENC_CP850) return ++*i, CP850[p[0] - 0x80];
    if (enc == ENC_CP1252) return ++*i, p[0] < 0xa0 ? CP1252[p[0] - 0x80] : p[0];
    k = utf8_len(p, left);
    if (!k) return ++*i, 0xfffd;
    *i += k;
    if (k == 2) return (uint32_t)(p[0] & 0x1f) << 6 | (p[1] & 0x3f);
    if (k == 3) return (uint32_t)(p[0] & 0x0f) << 12 | (uint32_t)(p[1] & 0x3f) << 6 | (p[2] & 0x3f);
    return (uint32_t)(p[0] & 0x07) << 18 | (uint32_t)(p[1] & 0x3f) << 12 | (uint32_t)(p[2] & 0x3f) << 6 | (p[3] & 0x3f);
}

static size_t put_utf8(char *out, uint32_t c) {
    if (c < 0x80) return out[0] = (char)c, 1;
    if (c < 0x800) return out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 0x3f)), 2;
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | c >> 12), out[1] = (char)(0x80 | (c >> 6 & 0x3f)), out[2] = (char)(0x80 | (c & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | c >> 18), out[1] = (char)(0x80 | (c >> 12 & 0x3f));
    out[2] = (char)(0x80 | (c >> 6 & 0x3f)), out[3] = (char)(0x80 | (c & 0x3f));
    return 4;
}

/* Terminal escapes: ESC [ ... letter (colors), ESC ] ... BEL or ESC \ (titles), ESC and one character. */
typedef enum { TEXT, ESCAPE, CSI, OSC, OSC_ESCAPE } EscState;

static int escaped(EscState *st, uint32_t c) {
    switch (*st) {
    case TEXT:
        if (c != 0x1b) return 0;
        *st = ESCAPE;
        return 1;
    case ESCAPE:
        *st = c == '[' ? CSI : c == ']' ? OSC : TEXT;
        return 1;
    case CSI:
        if (c == '\n') return *st = TEXT, 0; /* cut short: the line goes on as text */
        if (c >= 0x40 && c <= 0x7e) *st = TEXT;
        return 1;
    case OSC:
        if (c == '\n') return *st = TEXT, 0;
        if (c == 0x07) *st = TEXT;
        else if (c == 0x1b) *st = OSC_ESCAPE;
        return 1;
    default:
        *st = TEXT;
        return 1;
    }
}

int log_decode(const unsigned char *raw, size_t n, const unsigned char *head, size_t head_len, char **out,
               size_t *out_len, char *err, size_t errlen) {
    const unsigned char *bom = head ? head : raw;
    const size_t bom_len = head ? head_len : n;
    size_t i = 0, w = 0, unit = 1;
    int skip_line = head != NULL;
    uint32_t last = 0;
    EscState st = TEXT;
    Encoding enc;
    char *text;
    *out = NULL;
    *out_len = 0;
    if (bom_len >= 7 && !memcmp(bom, "ElfFile", 7)) {
        snprintf(err, errlen, "é um .evtx, o formato binário do Event Log. Exporte como texto e leia o resultado: "
                              "wevtutil qe System /c:500 /rd:true /f:text > eventos.txt");
        return 0;
    }
    if (bom_len >= 2 && bom[0] == 0xff && bom[1] == 0xfe) enc = ENC_UTF16LE, unit = 2;
    else if (bom_len >= 2 && bom[0] == 0xfe && bom[1] == 0xff) enc = ENC_UTF16BE, unit = 2;
    else if (memchr(raw, 0, n)) {
        snprintf(err, errlen, "é um arquivo binário, não um texto");
        return 0;
    } else if (bom_len >= 3 && !memcmp(bom, "\357\273\277", 3)) enc = ENC_UTF8;
    else enc = guess(raw, n);
    if (!head) i = unit == 2 ? 2 : bom_len >= 3 && !memcmp(bom, "\357\273\277", 3) ? 3 : 0;
    /* One input byte gives at most three output bytes. */
    text = n > (SIZE_MAX - 1) / 3 ? NULL : (char *)malloc(n * 3 + 1);
    if (!text) {
        snprintf(err, errlen, "sem memória");
        return 0;
    }
    while (i < n) {
        uint32_t c = next_char(raw, n, enc, &i);
        if (skip_line) { /* the end of a larger file starts in the middle of a line */
            if (c == '\n') skip_line = 0;
            continue;
        }
        if (escaped(&st, c)) continue;
        if (c == '\n' && last == '\r') { /* already written as the line's end */
            last = c;
            continue;
        }
        last = c;
        if (c == '\r') c = '\n';
        if ((c < 0x20 && c != '\n' && c != '\t') || (c >= 0x7f && c < 0xa0) || c == 0xfeff) continue;
        w += put_utf8(text + w, c);
    }
    while (w && (text[w - 1] == '\n' || text[w - 1] == ' ' || text[w - 1] == '\t')) --w;
    text[w] = 0;
    *out = text;
    *out_len = w;
    return 1;
}

/* ---- what a record speaks of --------------------------------------------- */

/* Each matches at the start of a word, in any ASCII case. The accented ones are lower case only. */
static const char *const ERRORS[] = {
    "erro", "fail", "falh", "fatal", "critical", "crític", "critic", "panic", "oops", "bug:", "segfault", "call trace",
    "denied", "negad", "refused", "recusad", "corrupt", "corromp", "exception", "exceç", "unable", "cannot", "can't",
    "could not", "não foi possível", "no space left", "out of memory", "sem espaço", "sem memória", "killed process",
    "unreachable", "inacessível", "not found", "não encontrad"};
static const char *const WARNINGS[] = {"warn", "aviso", "timeout", "timed out", "tempo limite", "inesperad", "unexpected",
                                       "pacnew", "deprecat", "retry", "expir"};

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int is_letter(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }

/* A word starts after a non-letter, or at the capital of a CamelCase name (IOException). */
static int word_start(const unsigned char *s, size_t n, size_t i) {
    if (!i || !is_letter(s[i - 1])) return 1;
    return s[i] >= 'A' && s[i] <= 'Z' && i + 1 < n && s[i + 1] >= 'a' && s[i + 1] <= 'z';
}

static int starts(const unsigned char *s, size_t n, const char *word) {
    size_t k;
    for (k = 0; word[k]; ++k)
        if (k >= n || lower(s[k]) != (unsigned char)word[k]) return 0;
    return 1;
}

int log_severity(const char *text, size_t n) {
    const unsigned char *s = (const unsigned char *)text;
    size_t i, k;
    int found = 0;
    /* apt's "E: ..." and "W: ..." */
    if (n > 2 && s[1] == ':' && s[2] == ' ') {
        if (s[0] == 'E') return 2;
        if (s[0] == 'W') found = 1;
    }
    for (i = 0; i < n; ++i) {
        if (!is_letter(s[i]) || !word_start(s, n, i)) continue;
        for (k = 0; k < sizeof(ERRORS) / sizeof(ERRORS[0]); ++k)
            if (starts(s + i, n - i, ERRORS[k])) return 2;
        for (k = 0; !found && k < sizeof(WARNINGS) / sizeof(WARNINGS[0]); ++k) found = starts(s + i, n - i, WARNINGS[k]);
    }
    return found;
}

/* ---- records ------------------------------------------------------------- */

typedef struct Record {
    size_t start, len; /* without the last newline */
    uint64_t shape;    /* the text without numbers */
    uint32_t times;    /* how many records have this shape; 0: a later one stands for it */
    unsigned char severity, keep;
} Record;

typedef enum { BY_LINE, BY_EVENT, BY_BLANK } Split;

static size_t line_end(const char *s, size_t len, size_t p) {
    const char *nl = (const char *)memchr(s + p, '\n', len - p);
    return nl ? (size_t)(nl - s) : len;
}

static int blank(const char *s, size_t n) {
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) --n;
    return !n;
}

/* A "Name   : value" line, as Format-List writes. */
static int list_field(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && (is_letter((unsigned char)s[i]) || is_digit((unsigned char)s[i]))) ++i;
    if (!i) return 0;
    while (i < n && s[i] == ' ') ++i;
    return i + 1 < n && s[i] == ':' && s[i + 1] == ' ';
}

static Split split_of(const char *s, size_t len) {
    size_t p = 0, seen = 0, fields = 0, blanks = 0;
    while (p < len && seen < 60) {
        const size_t e = line_end(s, len, p);
        if (!strncmp(s + p, "Event[", 6)) return BY_EVENT;
        if (blank(s + p, e - p)) ++blanks;
        else {
            ++seen;
            /* the wrapped rest of a long value is indented */
            if (s[p] == ' ' || list_field(s + p, e - p)) ++fields;
        }
        p = e + 1;
    }
    return blanks && seen && fields == seen ? BY_BLANK : BY_LINE;
}

static int begins_record(const char *s, size_t p, size_t e, Split split, int after_blank) {
    if (split == BY_EVENT) return !strncmp(s + p, "Event[", 6);
    if (split == BY_BLANK) return after_blank;
    return s[p] != ' ' && s[p] != '\t' && e > p;
}

/* FNV-1a over the letters and signs: numbers, and words of hexadecimal digits with a number in them, are left out. */
static uint64_t shape_of(const char *text, size_t n) {
    const unsigned char *s = (const unsigned char *)text;
    uint64_t h = 1469598103934665603u;
    size_t i = 0, k;
    while (i < n) {
        int number = 0, hex = 1;
        for (k = i; k < n && (is_letter(s[k]) || is_digit(s[k])); ++k) {
            const int c = lower(s[k]);
            if (is_digit(c)) number = 1;
            else if (c > 'f' && !(c == 'x' && k == i + 1)) hex = 0;
        }
        if (k == i) k = i + 1;
        else if (number && hex) {
            i = k;
            continue;
        }
        for (; i < k; ++i)
            if (!is_digit(s[i]) && s[i] != ' ') h = (h ^ s[i]) * 1099511628211u;
    }
    return h;
}

/* The records of the text; NULL without memory. */
static Record *records_of(const char *s, size_t len, size_t *count) {
    const Split split = split_of(s, len);
    size_t cap = 256, n = 0, p = 0;
    int after_blank = 1;
    Record *r = (Record *)malloc(cap * sizeof(*r));
    while (r && p < len) {
        const size_t e = line_end(s, len, p);
        const int empty = blank(s + p, e - p);
        if (!n || (!empty && begins_record(s, p, e, split, after_blank))) {
            if (n == cap) {
                Record *more = (Record *)realloc(r, 2 * cap * sizeof(*r));
                if (!more) {
                    free(r);
                    return NULL;
                }
                r = more, cap *= 2;
            }
            memset(&r[n], 0, sizeof(*r));
            r[n++].start = p;
        }
        if (!empty) r[n - 1].len = e - r[n - 1].start; /* blank lines after a record are not part of it */
        after_blank = empty;
        p = e + 1;
    }
    *count = n;
    return r;
}

/* The latest record of each shape stands for the others. Returns 0 without memory. */
static int merge_repeated(Record *r, size_t n) {
    size_t slots = 16, i, *table;
    while (slots < 2 * n) slots *= 2;
    table = (size_t *)calloc(slots, sizeof(*table));
    if (!table) return 0;
    for (i = n; i-- > 0;) {
        size_t at = (size_t)(r[i].shape ^ r[i].shape >> 32) & (slots - 1);
        while (table[at] && r[table[at] - 1].shape != r[i].shape) at = (at + 1) & (slots - 1);
        if (!table[at]) table[at] = i + 1;
        ++r[table[at] - 1].times;
    }
    free(table);
    return 1;
}

/* ---- picking ------------------------------------------------------------- */

#define MARK_ROOM 48u /* "[... 123456 linhas omitidas ...]\n" */
#define TIMES_ROOM 16u /* " (×123456)\n" */

static size_t shown_len(const Record *r, size_t longest) { return r->len < longest ? r->len : longest; }

/* Keeps a record if it fits, with the marks it may bring. */
static int keep(Record *r, size_t longest, size_t *left) {
    const size_t cost = shown_len(r, longest) + TIMES_ROOM + MARK_ROOM;
    if (r->keep || !r->times) return 1;
    if (cost > *left) return 0;
    r->keep = 1;
    *left -= cost;
    return 1;
}

static size_t count_lines(const char *s, size_t n) {
    size_t i, lines = 0;
    for (i = 0; i < n; ++i) lines += s[i] == '\n';
    return lines;
}

/* Lines with something in them: the blank ones between records are not worth a mark. */
static size_t count_written(const char *s, size_t n) {
    size_t p = 0, lines = 0;
    while (p < n) {
        const size_t e = line_end(s, n, p);
        lines += !blank(s + p, e - p);
        p = e + 1;
    }
    return lines;
}

static size_t put_mark(char *out, size_t cap, size_t lines) {
    int n = lines ? snprintf(out, cap, "[... %zu linha%s omitida%s ...]\n", lines, lines == 1 ? "" : "s",
                             lines == 1 ? "" : "s")
                  : 0;
    return n < 0 ? 0 : (size_t)n;
}

static size_t write_kept(const char *s, size_t len, const Record *r, size_t n, size_t longest, char *out, size_t cap,
                         LogPick *pick) {
    size_t i, w = 0, from = 0;
    for (i = 0; i < n; ++i) {
        size_t take = shown_len(&r[i], longest);
        if (!r[i].keep) continue;
        w += put_mark(out + w, cap - w, count_written(s + from, r[i].start - from));
        while (take < r[i].len && take && ((unsigned char)s[r[i].start + take] & 0xc0) == 0x80) --take;
        memcpy(out + w, s + r[i].start, take);
        w += take;
        pick->kept_lines += count_lines(s + r[i].start, take) + 1;
        if (take < r[i].len) w += (size_t)snprintf(out + w, cap - w, "...");
        if (r[i].times > 1) w += (size_t)snprintf(out + w, cap - w, " (×%u)", (unsigned)r[i].times);
        out[w++] = '\n';
        from = r[i].start + r[i].len;
        if (from < len) ++from; /* its newline */
    }
    if (from < len) w += put_mark(out + w, cap - w, count_written(s + from, len - from));
    while (w && out[w - 1] == '\n') --w;
    out[w] = 0;
    return w;
}

size_t log_pick(const char *text, size_t len, char *out, size_t cap, LogPick *pick) {
    size_t n = 0, i, longest, left, tail, w;
    int level;
    Record *r;
    memset(pick, 0, sizeof(*pick));
    if (cap < LOG_PICK_MIN) return 0;
    pick->lines = len ? count_lines(text, len) + 1 : 0;
    if (len < cap) {
        memcpy(out, text, len);
        out[len] = 0;
        pick->kept_lines = pick->lines;
        return len;
    }
    r = records_of(text, len, &n);
    if (!r) return 0;
    for (i = 0; i < n; ++i) {
        r[i].shape = shape_of(text + r[i].start, r[i].len);
        r[i].severity = (unsigned char)log_severity(text + r[i].start, r[i].len);
    }
    if (!merge_repeated(r, n)) {
        free(r);
        return 0;
    }
    pick->filtered = 1;
    longest = cap / 4;                 /* one huge record does not take the whole room */
    left = cap - 1 - 2 * MARK_ROOM;    /* the last mark, and a "..." */
    tail = left / 4 > longest + TIMES_ROOM + MARK_ROOM ? left / 4 : longest + TIMES_ROOM + MARK_ROOM;
    if (tail > left) tail = left;
    left -= tail;
    for (i = n; i-- > 0 && keep(&r[i], longest, &tail);) {
    }
    left += tail;
    for (level = 2; level >= 1; --level)
        for (i = n; i-- > 0;)
            if (r[i].severity == level) keep(&r[i], longest, &left);
    for (i = n; i-- > 0 && keep(&r[i], longest, &left);) {
    }
    w = write_kept(text, len, r, n, longest, out, cap, pick);
    free(r);
    return w;
}
