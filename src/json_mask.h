/* The sampler's ban mask for --json: a token is allowed when all its decoded
 * bytes keep the output a JSON prefix (json_state.h); EOS only when the output
 * is complete. Control, empty and undecodable tokens are never allowed.
 *
 * Cost: a new parser state tries all 256 first bytes, then decodes and tries
 * only the tokens whose first byte it accepts. A small FIFO retains masks for
 * exact parser states. The arena allocates all mask storage before generation. */
#ifndef SMOLMOE_JSON_MASK_H
#define SMOLMOE_JSON_MASK_H

#include <stdint.h>

#include "json_schema.h"
#include "json_state.h"
#include "tokenizer.h"
#include "util.h"

#define JSON_MASK_SLOTS 8u
#define JSON_MASK_EXCLUDED 256u /* never allowed, whatever the state */

typedef struct JsonMaskEntry {
    const JsonSchema *schema; /* the grammar of state: NULL is any JSON text */
    union {
        JsonState json;
        SchemaState schema;
    } state;
    uint32_t allowed;
} JsonMaskEntry;

typedef struct JsonMask {
    Tokenizer *tok;
    const unsigned char *banned; /* the sampler's mask, set by json_mask_update */
    unsigned char *masks;
    uint16_t *first;         /* per token: its first byte, or JSON_MASK_EXCLUDED */
    unsigned char *piece;    /* tokenizer_max_piece() bytes, borrowed */
    uint32_t vocab, used, next, hits, builds;
    JsonMaskEntry entries[JSON_MASK_SLOTS];
} JsonMask;

/* control[id] != 0 excludes a token for good. Returns SM_OK or the allocation's error. */
sm_status json_mask_init(JsonMask *m, Tokenizer *tok, uint32_t vocab, const unsigned char *control,
                         unsigned char *piece, Memory *mem);
/* Fills m->banned for state s and returns how many tokens are allowed. */
uint32_t json_mask_update(JsonMask *m, const JsonState *s);
/* The same for the objects of a --schema (json_schema.h): EOS once the object is closed. */
uint32_t json_mask_update_schema(JsonMask *m, const JsonSchema *schema, const SchemaState *s);

#endif
