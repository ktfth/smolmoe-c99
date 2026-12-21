#include "manual.h"

#include "book.h"
#include "platform.h"
#include "textfold.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANUAL_FILE_MAX ((long)64 << 20)
#define STEM_CAP 7       /* book_stem: six letters and the NUL */
#define PREFIX_STEM 5    /* a stem this long also matches the longer ones it starts */
#define QUERY_MAX 48     /* message words searched; one bit each in a uint64_t */
#define NAME_MAX_LEN 64
#define NAME_CANDIDATES 4 /* commands named in one message that are weighed */
#define FLAG_BY_NAME 1
#define FLAG_TRANSLATED 2
#define COUNT_MAX 50000000   /* any count in the header: far above the tldr's, far below INT_MAX */
#define WEIGHT_MAX 1000000   /* a stem's weight, thousandths: ln(1 + examples) stays below 20000 */

typedef struct MPage {
    const char *name, *platform, *desc;
    int flags, first, count;
} MPage;

typedef struct MExample {
    const char *desc, *cmd;
    int first_stem, nstems;
} MExample;

struct Manual {
    const char **stop;
    int nstop;
    const char **stem;
    int *weight;
    int nstem;
    const char **gkey;
    int *gfirst, *gcount, *gstems;
    int ngloss;
    MPage *page;
    int npage;
    MExample *ex;
    int nex;
    int *ex_stems;
    int task_points, task_words; /* manual_find_task's thresholds, from the header */
};

/* ---- loading ---------------------------------------------------------------------------------------------------- */

static int compare_str(const void *key, const void *item) { return strcmp((const char *)key, *(const char *const *)item); }

static int find_str(const char *s, const char *const *list, int n) {
    const char *const *p = (const char *const *)bsearch(s, list, (size_t)n, sizeof(*list), compare_str);
    return p ? (int)(p - list) : -1;
}

/* The next field of a line: up to `sep` (made a NUL) or the line's end. */
static char *cut(char **p, char sep) {
    char *start = *p, *end = strchr(start, sep);
    if (end) {
        *end = 0;
        *p = end + 1;
    } else {
        *p = start + strlen(start);
    }
    return start;
}

/* Space-separated words in [s, end): the same range stem_list() later fills from. */
static long count_words(const char *s, const char *end) {
    long n = 0;
    while (s < end) {
        while (s < end && *s == ' ') ++s;
        if (s == end) break;
        ++n;
        while (s < end && *s != ' ') ++s;
    }
    return n;
}

/* A whole decimal field in [lo, hi]. */
static int parse_int(const char *s, long lo, long hi, int *out) {
    char *end;
    long v;
    if (!*s || *s == ' ' || *s == '+') return 0;
    errno = 0;
    v = strtol(s, &end, 10);
    if (errno || *end || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}

/* Text that goes into the prompt or stderr: no control bytes, and no code fence that would close the block it is
 * shown in. */
static int clean_text(const char *s) {
    for (; *s; ++s)
        if ((unsigned char)*s < 0x20 || *s == 0x7f || (s[0] == '`' && s[1] == '`' && s[2] == '`')) return 0;
    return 1;
}

static int sorted(const char *const *list, int n) {
    int i;
    for (i = 1; i < n; ++i)
        if (strcmp(list[i - 1], list[i]) >= 0) return 0;
    return 1;
}

static char *read_all(const char *path, Memory *mem, size_t *size) {
    FILE *f = open_file(path, "rb");
    long n;
    char *buf;
    if (!f) return (char *)(sm_set(SM_ERR_IO, "cannot open the manuals %s", path), NULL);
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || n > MANUAL_FILE_MAX || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return (char *)(sm_set(SM_ERR_FORMAT, "the manuals %s are not a readable file of at most 64 MiB", path), NULL);
    }
    buf = (char *)mem_alloc(mem, (size_t)n + 1, 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        return buf ? (char *)(sm_set(SM_ERR_IO, "cannot read the manuals %s", path), NULL) : NULL;
    }
    fclose(f);
    buf[n] = 0;
    *size = (size_t)n;
    return buf;
}

typedef struct Counts {
    int stop, stem, gloss, page, ex, task_points, task_words;
    long ex_stems, gloss_stems;
} Counts;

static int header(char *line, Counts *c) {
    char *p = line;
    if (strcmp(cut(&p, '\t'), "SMMAN1")) return 0;
    (void)cut(&p, '\t'); /* the tldr commit */
    return parse_int(cut(&p, '\t'), 1, COUNT_MAX, &c->page) && parse_int(cut(&p, '\t'), 1, COUNT_MAX, &c->ex) &&
           parse_int(cut(&p, '\t'), 1, COUNT_MAX, &c->stem) && parse_int(cut(&p, '\t'), 0, COUNT_MAX, &c->gloss) &&
           parse_int(cut(&p, '\t'), 1, COUNT_MAX, &c->stop) &&
           parse_int(cut(&p, '\t'), 1, (long)QUERY_MAX * WEIGHT_MAX, &c->task_points) &&
           parse_int(cut(&p, '\t'), 1, QUERY_MAX, &c->task_words) && !*p;
}

/* How many stems the examples and the glossary list: the room their index arrays need. */
static void count_lists(const char *text, Counts *c) {
    const char *line = text;
    c->ex_stems = c->gloss_stems = 0;
    while (*line) {
        const char *end = strchr(line, '\n'), *tab;
        if (!end) end = line + strlen(line);
        /* The tab is looked for inside the line only, and only on the two records that have one: a run of lines
         * without tabs is not scanned again for each of them. */
        tab = (*line == '-' || *line == '=') ? (const char *)memchr(line, '\t', (size_t)(end - line)) : NULL;
        if (*line == '-' && tab) c->ex_stems += count_words(line + 1, tab);
        else if (*line == '=' && tab) c->gloss_stems += count_words(tab + 1, end);
        line = *end ? end + 1 : end;
    }
}

static int allocate(Manual *m, const Counts *c, Memory *mem) {
    m->stop = (const char **)mem_alloc(mem, (size_t)c->stop, sizeof(char *));
    m->stem = (const char **)mem_alloc(mem, (size_t)c->stem, sizeof(char *));
    m->weight = (int *)mem_alloc(mem, (size_t)c->stem, sizeof(int));
    m->gkey = (const char **)mem_alloc(mem, (size_t)c->gloss + 1, sizeof(char *));
    m->gfirst = (int *)mem_alloc(mem, (size_t)c->gloss + 1, sizeof(int));
    m->gcount = (int *)mem_alloc(mem, (size_t)c->gloss + 1, sizeof(int));
    m->gstems = (int *)mem_alloc(mem, (size_t)c->gloss_stems + 1, sizeof(int));
    m->page = (MPage *)mem_alloc(mem, (size_t)c->page, sizeof(MPage));
    m->ex = (MExample *)mem_alloc(mem, (size_t)c->ex, sizeof(MExample));
    m->ex_stems = (int *)mem_alloc(mem, (size_t)c->ex_stems + 1, sizeof(int));
    return !sm_failed();
}

/* Space-separated stems -> their indices in the stem table, appended at *at (out holds cap). Unknown ones are
 * skipped for the glossary (an English stem no example has) and are an error for an example; so is no room. */
static int stem_list(Manual *m, char *words, int *out, long *at, long cap, int strict) {
    char *p = words;
    int n = 0;
    while (*p) {
        char *w;
        int s;
        while (*p == ' ') ++p;
        if (!*p) break;
        w = cut(&p, ' ');
        if ((s = find_str(w, m->stem, m->nstem)) < 0) {
            if (strict) return -1;
            continue;
        }
        if (*at >= cap) return -1; /* count_lists counted this same range: only a bug gets here */
        out[(*at)++] = s;
        ++n;
    }
    return n;
}

static int parse_line(Manual *m, char *line, const Counts *c, long *gs, long *es) {
    char *p = line + 1;
    switch (line[0]) {
    case '!':
        if (m->nstop >= c->stop) return 0;
        m->stop[m->nstop++] = p;
        return 1;
    case '~':
        if (m->nstem >= c->stem) return 0;
        m->stem[m->nstem] = cut(&p, '\t');
        return strlen(m->stem[m->nstem]) < STEM_CAP && parse_int(p, 0, WEIGHT_MAX, &m->weight[m->nstem++]);
    case '=':
        if (m->ngloss >= c->gloss) return 0;
        m->gkey[m->ngloss] = cut(&p, '\t');
        m->gfirst[m->ngloss] = (int)*gs;
        return (m->gcount[m->ngloss++] = stem_list(m, p, m->gstems, gs, c->gloss_stems, 0)) >= 0;
    case '@': {
        MPage *pg;
        const char *flags;
        if (m->npage >= c->page) return 0;
        pg = &m->page[m->npage++];
        pg->name = cut(&p, '\t');
        pg->platform = cut(&p, '\t');
        flags = cut(&p, '\t');
        pg->flags = (strchr(flags, 'n') ? FLAG_BY_NAME : 0) | (strchr(flags, 't') ? FLAG_TRANSLATED : 0);
        pg->desc = p;
        pg->first = m->nex;
        return *pg->name && strlen(pg->name) < NAME_MAX_LEN && clean_text(pg->name) && clean_text(pg->desc) &&
               (!strcmp(pg->platform, "common") || !strcmp(pg->platform, "linux") || !strcmp(pg->platform, "windows"));
    }
    case '-': {
        MExample *x;
        if (!m->npage || m->nex >= c->ex) return 0;
        x = &m->ex[m->nex++];
        x->first_stem = (int)*es;
        x->nstems = stem_list(m, cut(&p, '\t'), m->ex_stems, es, c->ex_stems, 1);
        x->desc = p;
        x->cmd = NULL;
        ++m->page[m->npage - 1].count;
        return x->nstems >= 0 && clean_text(x->desc);
    }
    case '\t':
        if (!m->nex || m->ex[m->nex - 1].cmd) return 0;
        m->ex[m->nex - 1].cmd = p;
        return *p && clean_text(p);
    default:
        return line[0] == 0;
    }
}

Manual *manual_load(const char *path, Memory *mem) {
    size_t size = 0;
    char *text, *line, *next;
    Manual *m;
    Counts c;
    long gs = 0, es = 0;
    int i, k;
    sm_set(SM_OK, "%s", ""); /* mem_alloc and allocate() check sm_failed(): an earlier error is not this load's */
    text = read_all(path, mem, &size);
    if (!text) return NULL;
    /* A NUL inside would end the text early: what follows it would never be read or checked. */
    if (strlen(text) != size) return (Manual *)(sm_set(SM_ERR_FORMAT, "%s: a NUL byte inside the manuals", path), NULL);
    next = strchr(text, '\n');
    if (!next) return (Manual *)(sm_set(SM_ERR_FORMAT, "%s is not a manuals file (SMMAN1)", path), NULL);
    *next = 0;
    if (!header(text, &c)) return (Manual *)(sm_set(SM_ERR_FORMAT, "%s is not a manuals file (SMMAN1)", path), NULL);
    count_lists(next + 1, &c);
    if (c.ex_stems > INT_MAX / 2 || c.gloss_stems > INT_MAX / 2)
        return (Manual *)(sm_set(SM_ERR_FORMAT, "%s: too many stems", path), NULL);
    m = (Manual *)mem_alloc(mem, 1, sizeof(Manual));
    if (!m || !allocate(m, &c, mem)) return NULL;
    m->task_points = c.task_points;
    m->task_words = c.task_words;
    for (line = next + 1; *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        else next = line + strlen(line);
        if (!parse_line(m, line, &c, &gs, &es))
            return (Manual *)(sm_set(SM_ERR_FORMAT, "%s: a malformed manuals record", path), NULL);
    }
    for (i = 0; i < m->nex && m->ex[i].cmd; ++i) {}
    /* named_page() searches the pages by name: they must be in order (one name may repeat, once per platform). */
    for (k = 1; k < m->npage; ++k)
        if (strcmp(m->page[k - 1].name, m->page[k].name) > 0)
            return (Manual *)(sm_set(SM_ERR_FORMAT, "%s: the pages are not sorted by name", path), NULL);
    if (m->nstop != c.stop || m->nstem != c.stem || m->ngloss != c.gloss || m->npage != c.page || m->nex != c.ex ||
        i != m->nex || !sorted(m->stop, m->nstop) || !sorted(m->stem, m->nstem) || !sorted(m->gkey, m->ngloss))
        return (Manual *)(sm_set(SM_ERR_FORMAT, "%s: the manuals' counts or order do not match its header", path), NULL);
    return m;
}

const char *manual_page_name(const Manual *m, int page) { return page >= 0 && page < m->npage ? m->page[page].name : ""; }

int manual_page_count(const Manual *m) { return m->npage; }

/* ---- the message's words ------------------------------------------------------------------------------------------ */

typedef struct Query {
    char stem[QUERY_MAX][STEM_CAP];
    int n;
} Query;

static void query_stems(const Manual *m, const char *message, Query *q) {
    char folded[BOOK_TEXT_MAX], word[BOOK_TEXT_MAX], s[STEM_CAP];
    const char *p = folded;
    q->n = 0;
    text_fold_tail(message, folded, sizeof(folded));
    while (*p && q->n < QUERY_MAX) {
        const char *start;
        size_t len;
        int i;
        while (*p && !((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) ++p;
        start = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) ++p;
        len = (size_t)(p - start);
        if (len < 2) continue;
        memcpy(word, start, len);
        word[len] = 0;
        if (find_str(word, m->stop, m->nstop) >= 0) continue;
        book_stem(word, len, s);
        for (i = 0; i < q->n && strcmp(q->stem[i], s); ++i) {}
        if (i == q->n) memcpy(q->stem[q->n++], s, STEM_CAP);
    }
}

/* The first stem at or after s in the sorted table. */
static int lower_bound(const Manual *m, const char *s) {
    int lo = 0, hi = m->nstem;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(m->stem[mid], s) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* Marks with `bit` the stems that s matches: itself, and when it is long enough the stems it starts and its own
 * prefixes of PREFIX_STEM letters or more. */
static void mark(const Manual *m, const char *s, uint64_t bit, uint64_t *marks) {
    size_t len = strlen(s), k;
    int i;
    if (len > STEM_CAP - 1) len = STEM_CAP - 1; /* stems are at most six letters */
    if (len >= PREFIX_STEM) {
        for (i = lower_bound(m, s); i < m->nstem && !strncmp(m->stem[i], s, len); ++i) marks[i] |= bit;
        for (k = PREFIX_STEM; k < len; ++k) {
            char pre[STEM_CAP];
            memcpy(pre, s, k);
            pre[k] = 0;
            if ((i = find_str(pre, m->stem, m->nstem)) >= 0) marks[i] |= bit;
        }
    } else if ((i = find_str(s, m->stem, m->nstem)) >= 0) {
        marks[i] |= bit;
    }
}

/* Each stem's bits: which of the message's words (with their glossary words) it matches. NULL without memory. */
static uint64_t *query_marks(const Manual *m, const char *message) {
    Query q;
    uint64_t *marks = (uint64_t *)calloc((size_t)m->nstem, sizeof(uint64_t));
    int i, j, g;
    if (!marks) return NULL;
    query_stems(m, message, &q);
    for (i = 0; i < q.n; ++i) {
        uint64_t bit = (uint64_t)1 << i;
        mark(m, q.stem[i], bit, marks);
        if ((g = find_str(q.stem[i], m->gkey, m->ngloss)) >= 0)
            for (j = 0; j < m->gcount[g]; ++j) mark(m, m->stem[m->gstems[m->gfirst[g] + j]], bit, marks);
    }
    return marks;
}

static int bits(uint64_t x) {
    int n = 0;
    for (; x; x &= x - 1) ++n;
    return n;
}

static int example_score(const Manual *m, int e, const uint64_t *marks, int *words) {
    const MExample *x = &m->ex[e];
    uint64_t seen = 0;
    int64_t score = 0; /* weights are at most WEIGHT_MAX; capped at INT_MAX below */
    int i;
    for (i = 0; i < x->nstems; ++i) {
        int s = m->ex_stems[x->first_stem + i];
        if (marks[s]) {
            score += m->weight[s];
            seen |= marks[s];
        }
    }
    if (words) *words = bits(seen);
    return score > INT_MAX ? INT_MAX : (int)score;
}

/* The page's best-scoring examples, then its first ones up to MANUAL_EXAMPLES, in page order. */
static void choose_examples(const Manual *m, int page, const uint64_t *marks, ManualHit *hit) {
    const MPage *p = &m->page[page];
    int best[MANUAL_EXAMPLES], score[MANUAL_EXAMPLES], n = 0, i, j;
    for (i = 0; i < p->count; ++i) {
        int s = marks ? example_score(m, p->first + i, marks, NULL) : 0, at;
        if (s <= 0) continue;
        for (at = n; at > 0 && score[at - 1] < s; --at) {}
        if (at >= MANUAL_EXAMPLES) continue;
        for (j = (n < MANUAL_EXAMPLES ? n : MANUAL_EXAMPLES - 1); j > at; --j) {
            best[j] = best[j - 1];
            score[j] = score[j - 1];
        }
        best[at] = i;
        score[at] = s;
        if (n < MANUAL_EXAMPLES) ++n;
    }
    for (i = 0; n < MANUAL_EXAMPLES && i < p->count; ++i) {
        for (j = 0; j < n && best[j] != i; ++j) {}
        if (j == n) best[n++] = i;
    }
    for (i = 1; i < n; ++i) /* back to page order */
        for (j = i; j > 0 && best[j - 1] > best[j]; --j) {
            int t = best[j];
            best[j] = best[j - 1];
            best[j - 1] = t;
        }
    hit->page = page;
    hit->count = n;
    for (i = 0; i < n; ++i) hit->examples[i] = p->first + best[i];
}

/* ---- by name ------------------------------------------------------------------------------------------------------- */

static int platform_rank(const char *platform, int windows) {
    if (!strcmp(platform, "common")) return 1;
    return !strcmp(platform, windows ? "windows" : "linux") ? 0 : 2;
}

/* The page named `name` for this platform, or -1. */
static int named_page(const Manual *m, const char *name, int windows) {
    int lo = 0, hi = m->npage, best = -1, i;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(m->page[mid].name, name) < 0) lo = mid + 1;
        else hi = mid;
    }
    for (i = lo; i < m->npage && !strcmp(m->page[i].name, name); ++i) {
        if (!(m->page[i].flags & FLAG_BY_NAME)) return -1;
        if (best < 0 || platform_rank(m->page[i].platform, windows) < platform_rank(m->page[best].platform, windows))
            best = i;
    }
    return best;
}

static int name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' || c == '-';
}

/* The message's words as command names would be written: lowercase ASCII, with . _ + - inside; trailing
 * punctuation off; options ("-sV") left out. Returns how many, each NUL-terminated in words[]. */
/* At least two letters, all of them capitals. */
static int all_caps(const char *w, size_t len) {
    size_t k;
    int upper = 0;
    for (k = 0; k < len; ++k) {
        if (w[k] >= 'a' && w[k] <= 'z') return 0;
        upper += w[k] >= 'A' && w[k] <= 'Z';
    }
    return upper >= 2;
}

static int word_char(char c) { return name_char(c) || (c >= 'A' && c <= 'Z'); }

static int path_sep(char c) { return c == '/' || c == '\\'; }

/* The words in capitals that could be names: pieces of a path ("/TMP/dados") and options ("-SV") are left out
 * before counting, as name_words() leaves them out. */
static int count_capital_words(const char *s) {
    size_t i = 0;
    int n = 0;
    while (s[i]) {
        size_t start, end;
        while (s[i] && !word_char(s[i])) ++i;
        start = i;
        while (word_char(s[i])) ++i;
        end = i;
        if (end == start) {
            if (s[i]) ++i;
            continue;
        }
        if ((start > 0 && path_sep(s[start - 1])) || path_sep(s[end]) || s[start] == '-') continue;
        n += all_caps(s + start, end - start);
    }
    return n;
}

static int name_words(const char *message, char words[][NAME_MAX_LEN], int cap) {
    char low[BOOK_TEXT_MAX];
    size_t len = strlen(message), i, from = len > sizeof(low) - 1 ? len - (sizeof(low) - 1) : 0;
    int n = 0, capitals = count_capital_words(message + from);
    for (i = 0; from + i < len; ++i) {
        char c = message[from + i];
        low[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    low[i] = 0;
    for (i = 0; low[i] && n < cap;) {
        size_t start, end;
        while (low[i] && !name_char(low[i])) ++i;
        start = i;
        int foreign = 0; /* a byte of a non-ASCII letter: "força" is not `for` */
        while (name_char(low[i]) || (unsigned char)low[i] >= 0x80) foreign |= (unsigned char)low[i++] >= 0x80;
        end = i;
        /* A piece of a path ("/opt/lab", "C:\Windows") names a folder, not a command. */
        if ((start > 0 && (low[start - 1] == '/' || low[start - 1] == '\\')) || low[i] == '/' || low[i] == '\\') continue;
        /* Words in capitals, two or more of them ("HTTP HEAD"), are acronyms and terms; one alone ("Rode o NMAP")
         * is a command written loud. */
        if (capitals >= 2 && all_caps(message + from + start, end - start)) continue;
        while (end > start && (low[end - 1] == '.' || low[end - 1] == '-' || low[end - 1] == '_')) --end;
        if (!foreign && end > start && low[start] != '-' && low[start] != '.' && end - start < NAME_MAX_LEN) {
            memcpy(words[n], low + start, end - start);
            words[n++][end - start] = 0;
        }
    }
    return n;
}

/* Whether one of the page's example commands runs `name` (as a word: "ssh" in "hydra ... ssh", not in "sshd"). */
static int page_uses(const Manual *m, int page, const char *name) {
    const MPage *p = &m->page[page];
    size_t len = strlen(name);
    int i;
    for (i = 0; i < p->count; ++i) {
        const char *cmd = m->ex[p->first + i].cmd, *at = cmd;
        while ((at = strstr(at, name)) != NULL) {
            if ((at == cmd || !name_char(at[-1])) && !name_char(at[len])) return 1;
            ++at;
        }
    }
    return 0;
}

int manual_find_name(const Manual *m, const char *message, int windows, ManualHit *hit) {
    char words[QUERY_MAX][NAME_MAX_LEN], pair[2 * NAME_MAX_LEN + 1];
    int n = name_words(message, words, QUERY_MAX), i, j, page, found[NAME_CANDIDATES], nfound = 0, best = 0;
    int uses[NAME_CANDIDATES];
    uint64_t *marks;
    for (i = 0; i < n && nfound < NAME_CANDIDATES; ++i) {
        page = -1;
        if (i + 1 < n) {
            size_t a = strlen(words[i]), b = strlen(words[i + 1]);
            memcpy(pair, words[i], a); /* each is shorter than NAME_MAX_LEN */
            pair[a] = '-';
            memcpy(pair + a + 1, words[i + 1], b + 1);
            if ((page = named_page(m, pair, windows)) >= 0) ++i;
        }
        if (page < 0) page = named_page(m, words[i], windows);
        for (j = 0; j < nfound && found[j] != page; ++j) {}
        if (page >= 0 && j == nfound) found[nfound++] = page;
    }
    if (!nfound) return 0;
    /* Several commands named: the one whose examples run the others is the tool asked about ("o ssh com o hydra"). */
    for (i = 0; i < nfound; ++i) {
        uses[i] = 0;
        for (j = 0; j < nfound; ++j)
            if (j != i && page_uses(m, found[i], m->page[found[j]].name)) ++uses[i];
        if (uses[i] > uses[best]) best = i;
    }
    marks = query_marks(m, message);
    choose_examples(m, found[best], marks, hit);
    free(marks);
    return 1;
}

/* ---- by task ------------------------------------------------------------------------------------------------------- */

int manual_find_task(const Manual *m, const char *message, int windows, ManualHit *hit) {
    uint64_t *marks = query_marks(m, message);
    const char *other = windows ? "linux" : "windows";
    int p, e, best_page = -1, best = 0;
    if (!marks) return 0;
    for (p = 0; p < m->npage; ++p) {
        if (!strcmp(m->page[p].platform, other)) continue;
        for (e = m->page[p].first; e < m->page[p].first + m->page[p].count; ++e) {
            int words, s = example_score(m, e, marks, &words);
            if (s > best && s >= m->task_points && words >= m->task_words) {
                best = s;
                best_page = p;
            }
        }
    }
    if (best_page >= 0) choose_examples(m, best_page, marks, hit);
    free(marks);
    return best_page >= 0;
}

/* ---- the prompt's text --------------------------------------------------------------------------------------------- */

static int put(char *out, size_t cap, size_t *at, const char *text) {
    size_t n = strlen(text);
    if (*at + n >= cap) return 0;
    memcpy(out + *at, text, n + 1);
    *at += n;
    return 1;
}

size_t manual_prefix(const Manual *m, const ManualHit *hit, char *out, size_t cap) {
    const MPage *p;
    size_t at = 0;
    int i, ok;
    if (!cap || hit->page < 0 || hit->page >= m->npage) return 0;
    p = &m->page[hit->page];
    out[0] = 0;
    ok = put(out, cap, &at, "Exemplos do manual de ") && put(out, cap, &at, p->name) &&
         put(out, cap, &at, " (tldr-pages)") && (!*p->desc || (put(out, cap, &at, ": ") && put(out, cap, &at, p->desc))) &&
         put(out, cap, &at, strcmp(p->platform, "windows") ? "\n```bash\n" : "\n```powershell\n");
    for (i = 0; ok && i < hit->count; ++i) {
        const MExample *x = &m->ex[hit->examples[i]];
        ok = put(out, cap, &at, "# ") && put(out, cap, &at, x->desc) && put(out, cap, &at, "\n") &&
             put(out, cap, &at, x->cmd) && put(out, cap, &at, "\n");
    }
    ok = ok && put(out, cap, &at, "```\n\n");
    return ok ? at : 0;
}

/* ---- manuals and the command book together ------------------------------------------------------------------------- */

static size_t from_manual(const Manual *m, const ManualHit *hit, char *out, size_t cap, char *note, size_t note_cap) {
    size_t n = manual_prefix(m, hit, out, cap);
    if (n) snprintf(note, note_cap, "(manual: %s)", manual_page_name(m, hit->page));
    return n;
}

size_t context_prefix(const Manual *m, int book, BookShell shell, const char *message, char *out, size_t cap,
                      char *note, size_t note_cap) {
    ManualHit hit;
    int found[BOOK_FOUND_MAX], n, i, windows = shell == BOOK_POWERSHELL;
    size_t len;
    note[0] = 0;
    if (m && manual_find_name(m, message, windows, &hit)) return from_manual(m, &hit, out, cap, note, note_cap);
    if (book && (n = book_find(message, shell, found)) > 0 && (len = book_prefix(found, n, shell, out, cap)) > 0) {
        size_t at = (size_t)snprintf(note, note_cap, "(livro de comandos:");
        for (i = 0; i < n && at < note_cap; ++i)
            at += (size_t)snprintf(note + at, note_cap - at, "%s %s", i ? "," : "", book_task_id(found[i]));
        if (at < note_cap) snprintf(note + at, note_cap - at, ")");
        return len;
    }
    if (m && manual_find_task(m, message, windows, &hit)) return from_manual(m, &hit, out, cap, note, note_cap);
    return 0;
}
