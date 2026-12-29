/* Incremental recognizer of one JSON text (RFC 8259) in strict UTF-8, fed any
 * byte split. The whole state is a small value: copy it to try bytes without
 * committing them. No allocation, no dependencies.
 * As in the RFC grammar, a \uXXXX escape takes any four hex digits: surrogate
 * escapes need not pair. Raw bytes must be UTF-8 (no overlongs, surrogates or
 * code points above U+10FFFF) and a byte order mark is refused. */
#ifndef SMOLMOE_JSON_STATE_H
#define SMOLMOE_JSON_STATE_H

#include <stddef.h>
#include <stdint.h>

/* Arrays and objects open at once; one more is refused. At most 64 (the bits of objects). */
#define JSON_MAX_DEPTH 64

/* Opaque to callers. No padding, and equal bytes mean equal futures. */
typedef struct JsonState {
    uint64_t objects; /* bit d: the container at depth d+1 is an object */
    uint8_t mode, depth;
    uint8_t literal, index; /* which of true/false/null and how far; hex digits of \u */
    uint8_t key;            /* the open string is a member name */
    uint8_t utf8_need, utf8_lo, utf8_hi; /* continuation bytes owed; range of the next */
} JsonState;

void json_state_init(JsonState *s);
/* 1: the bytes so far can still become a JSON text, and *s advances.
 * 0: they cannot, and *s is unchanged. */
int json_state_feed(JsonState *s, const unsigned char *bytes, size_t n);
/* 1: the bytes so far are a complete JSON text (a top-level number counts,
 * although more digits could follow). */
int json_state_complete(const JsonState *s);

#endif
