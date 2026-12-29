#include "json_state.h"

#include <string.h>

enum {
    VALUE,          /* a value must start: top level, after ':' or an array ',' */
    VALUE_OR_CLOSE, /* after '[' */
    KEY_OR_CLOSE,   /* after '{' */
    KEY,            /* after an object ',' */
    COLON,
    AFTER_VALUE,    /* ',' or the closing bracket; at depth 0 only whitespace */
    STRING,
    ESCAPE,
    HEX,
    LITERAL,
    MINUS, /* number states from here on */
    ZERO,
    INTEGER,
    DOT,
    FRACTION,
    EXPONENT_MARK,
    EXPONENT_SIGN,
    EXPONENT
};

static const char *const literals[] = {"true", "false", "null"};

void json_state_init(JsonState *s) { memset(s, 0, sizeof(*s)); }

static int is_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int is_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static int is_hex(unsigned char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

/* A number that may end here. */
static int number_ends(uint8_t mode) {
    return mode == ZERO || mode == INTEGER || mode == FRACTION || mode == EXPONENT;
}

static int open_container(JsonState *s, int object) {
    if (s->depth >= JSON_MAX_DEPTH) return 0;
    if (object) s->objects |= UINT64_C(1) << s->depth;
    ++s->depth;
    s->mode = object ? KEY_OR_CLOSE : VALUE_OR_CLOSE;
    return 1;
}

static int close_container(JsonState *s, int object) {
    uint64_t bit;
    if (!s->depth) return 0;
    bit = UINT64_C(1) << (s->depth - 1);
    if (((s->objects & bit) != 0) != object) return 0;
    s->objects &= ~bit;
    --s->depth;
    s->mode = AFTER_VALUE;
    return 1;
}

static int start_value(JsonState *s, unsigned char c) {
    if (c == '{') return open_container(s, 1);
    if (c == '[') return open_container(s, 0);
    if (c == '"') s->mode = STRING;
    else if (c == '-') s->mode = MINUS;
    else if (c == '0') s->mode = ZERO;
    else if (is_digit(c)) s->mode = INTEGER;
    else if (c == 't' || c == 'f' || c == 'n') {
        s->mode = LITERAL;
        s->literal = c == 't' ? 0 : c == 'f' ? 1 : 2;
        s->index = 1;
    } else return 0;
    return 1;
}

/* The lead byte of a multi-byte character, with the range of its second byte. */
static int utf8_lead(JsonState *s, unsigned char c) {
    s->utf8_lo = 0x80;
    s->utf8_hi = 0xbf;
    if (c >= 0xc2 && c <= 0xdf) s->utf8_need = 1;
    else if (c >= 0xe0 && c <= 0xef) {
        s->utf8_need = 2;
        if (c == 0xe0) s->utf8_lo = 0xa0; /* below: overlong */
        if (c == 0xed) s->utf8_hi = 0x9f; /* above: surrogates */
    } else if (c >= 0xf0 && c <= 0xf4) {
        s->utf8_need = 3;
        if (c == 0xf0) s->utf8_lo = 0x90; /* below: overlong */
        if (c == 0xf4) s->utf8_hi = 0x8f; /* above: beyond U+10FFFF */
    } else return 0;
    return 1;
}

static int string_byte(JsonState *s, unsigned char c) {
    if (s->utf8_need) {
        if (c < s->utf8_lo || c > s->utf8_hi) return 0;
        --s->utf8_need;
        s->utf8_lo = s->utf8_need ? 0x80 : 0;
        s->utf8_hi = s->utf8_need ? 0xbf : 0;
        return 1;
    }
    if (c >= 0x80) return utf8_lead(s, c);
    if (c < 0x20) return 0;
    if (c == '\\') s->mode = ESCAPE;
    else if (c == '"') {
        s->mode = s->key ? COLON : AFTER_VALUE;
        s->key = 0;
    }
    return 1;
}

/* The next byte of an open number; 0 when c is not part of it. */
static int number_byte(JsonState *s, unsigned char c) {
    const int digit = is_digit(c), e = c == 'e' || c == 'E';
    switch (s->mode) {
    case MINUS:
        if (!digit) return 0;
        s->mode = c == '0' ? ZERO : INTEGER;
        return 1;
    case ZERO:
    case INTEGER:
        if (digit && s->mode == INTEGER) return 1;
        if (c == '.') s->mode = DOT;
        else if (e) s->mode = EXPONENT_MARK;
        else return 0;
        return 1;
    case DOT:
    case FRACTION:
        if (digit) s->mode = FRACTION;
        else if (e && s->mode == FRACTION) s->mode = EXPONENT_MARK;
        else return 0;
        return 1;
    default: /* EXPONENT_MARK, EXPONENT_SIGN, EXPONENT */
        if (digit) s->mode = EXPONENT;
        else if ((c == '+' || c == '-') && s->mode == EXPONENT_MARK) s->mode = EXPONENT_SIGN;
        else return 0;
        return 1;
    }
}

static int step(JsonState *s, unsigned char c) {
    if (s->mode >= MINUS) {
        if (number_byte(s, c)) return 1;
        if (!number_ends(s->mode)) return 0;
        s->mode = AFTER_VALUE; /* c is what follows the number */
    }
    switch (s->mode) {
    case STRING:
        return string_byte(s, c);
    case ESCAPE:
        if (c == 'u') {
            s->mode = HEX;
            s->index = 0;
        } else if (c && strchr("\"\\/bfnrt", c)) s->mode = STRING;
        else return 0;
        return 1;
    case HEX:
        if (!is_hex(c)) return 0;
        if (++s->index == 4) {
            s->mode = STRING;
            s->index = 0;
        }
        return 1;
    case LITERAL:
        if (c != (unsigned char)literals[s->literal][s->index]) return 0;
        if (!literals[s->literal][++s->index]) {
            s->mode = AFTER_VALUE;
            s->literal = s->index = 0;
        }
        return 1;
    default:
        break;
    }
    if (is_space(c)) return 1;
    switch (s->mode) {
    case VALUE_OR_CLOSE:
        if (c == ']') return close_container(s, 0);
        return start_value(s, c);
    case VALUE:
        return start_value(s, c);
    case KEY_OR_CLOSE:
    case KEY:
        if (c == '}' && s->mode == KEY_OR_CLOSE) return close_container(s, 1);
        if (c != '"') return 0;
        s->mode = STRING;
        s->key = 1;
        return 1;
    case COLON:
        if (c != ':') return 0;
        s->mode = VALUE;
        return 1;
    default: /* AFTER_VALUE */
        if (c == ']') return close_container(s, 0);
        if (c == '}') return close_container(s, 1);
        if (c != ',' || !s->depth) return 0;
        s->mode = (s->objects >> (s->depth - 1)) & 1u ? KEY : VALUE;
        return 1;
    }
}

int json_state_feed(JsonState *s, const unsigned char *bytes, size_t n) {
    JsonState next = *s;
    size_t i;
    for (i = 0; i < n; ++i)
        if (!step(&next, bytes[i])) return 0;
    *s = next;
    return 1;
}

int json_state_complete(const JsonState *s) {
    return !s->depth && (s->mode == AFTER_VALUE || number_ends(s->mode));
}
