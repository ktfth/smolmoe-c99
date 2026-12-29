/* --schema: a STRICT subset of JSON Schema, and the incremental recognizer of
 * the objects it describes. This is not a JSON Schema validator: anything
 * outside the subset is refused, never ignored.
 *
 * Schema: one UTF-8 JSON object with exactly these members:
 *   "type": "object", "properties": {...}, "additionalProperties": false
 *   and optionally "required": [names of declared properties, no repeats].
 * A property schema is {"type": T} with T one of "string", "integer",
 * "number", "boolean", "null"; or {"enum": [strings]}, optionally with
 * "type": "string". No escape sequence may appear anywhere in the schema, so
 * every name and enum string is its own literal spelling.
 *
 * Output: one flat object, members in any order, each at most once and only
 * declared ones, every required one present; JSON whitespace between tokens.
 * Names and enum strings are written literally (no \u or other escapes);
 * "string" values are any JSON string; "integer" is -?(0|[1-9][0-9]*) with no
 * fraction or exponent; "number" is any JSON number. */
#ifndef SMOLMOE_JSON_SCHEMA_H
#define SMOLMOE_JSON_SCHEMA_H

#include <stddef.h>
#include <stdint.h>

#include "json_state.h"
#include "util.h"

#define JSON_SCHEMA_MAX_BYTES 16384u
#define JSON_SCHEMA_MAX_PROPERTIES 16u /* at most 32: a bit of SchemaState.candidates each */
#define JSON_SCHEMA_MAX_ENUM 32u       /* likewise */
#define JSON_SCHEMA_MAX_NAME 64u       /* bytes */
#define JSON_SCHEMA_MAX_VALUE 128u     /* bytes of one enum string */

/* A string of the schema text, without its quotes. */
typedef struct SchemaText {
    const unsigned char *bytes;
    uint32_t length;
} SchemaText;

typedef struct SchemaProperty {
    SchemaText name;
    SchemaText values[JSON_SCHEMA_MAX_ENUM];
    uint32_t type, count; /* count: enum entries */
} SchemaProperty;

typedef struct JsonSchema {
    SchemaProperty properties[JSON_SCHEMA_MAX_PROPERTIES];
    uint32_t count;
    uint32_t required; /* bit i: properties[i] */
} JsonSchema;

/* Where the output is. Opaque to callers. No padding, and equal bytes mean
 * equal futures under one schema: copy it to try bytes without committing. */
typedef struct SchemaState {
    JsonState value;     /* the open free string, number or literal */
    uint32_t candidates; /* names or enum strings that still match */
    uint32_t used;       /* bit i: properties[i] has been written */
    uint16_t position;   /* bytes matched of the open name or enum string */
    uint8_t phase, property;
    uint8_t reserved[4];
} SchemaState;

/* Fills *s from the n bytes of text, which s borrows. On refusal returns a
 * status whose message says what is wrong. */
sm_status json_schema_parse(JsonSchema *s, const unsigned char *text, size_t n);
void schema_state_init(SchemaState *state);
/* 1: the bytes so far can still become a conforming object, and *state
 * advances. 0: they cannot, and *state is unchanged. */
int schema_state_feed(const JsonSchema *s, SchemaState *state, const unsigned char *bytes, size_t n);
/* 1: the object is closed (whitespace may still follow). */
int schema_state_complete(const SchemaState *state);

#endif
