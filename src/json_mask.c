#include "json_mask.h"

#include <string.h>

#include "config.h"

sm_status json_mask_init(JsonMask *m, Tokenizer *tok, uint32_t vocab, const unsigned char *control,
                         unsigned char *piece, Memory *mem) {
    uint32_t i;
    memset(m, 0, sizeof(*m));
    m->tok = tok;
    m->vocab = vocab;
    m->piece = piece;
    m->masks = (unsigned char *)mem_alloc(mem, vocab, JSON_MASK_SLOTS);
    m->first = (uint16_t *)mem_alloc(mem, vocab, sizeof(*m->first));
    if (!m->masks || !m->first) return sm_last_status();
    for (i = 0; i < vocab; ++i) {
        uint32_t len = 0;
        if (!control[i] && i != BOS_ID && i != EOS_ID) {
            len = tokenizer_decode(tok, i, piece);
            if (sm_failed()) len = 0; /* an id the tokenizer cannot write */
        }
        m->first[i] = (uint16_t)(len ? piece[0] : JSON_MASK_EXCLUDED);
    }
    return sm_set(SM_OK, "%s", "");
}

/* schema NULL: state is a JsonState; else a SchemaState under that schema. */
static int state_complete(const JsonSchema *schema, const void *state) {
    return schema ? schema_state_complete((const SchemaState *)state) : json_state_complete((const JsonState *)state);
}

static int state_accepts(const JsonSchema *schema, const void *state, const unsigned char *bytes, size_t n) {
    if (schema) {
        SchemaState next = *(const SchemaState *)state;
        return schema_state_feed(schema, &next, bytes, n);
    } else {
        JsonState next = *(const JsonState *)state;
        return json_state_feed(&next, bytes, n);
    }
}

static uint32_t mask_update(JsonMask *m, const JsonSchema *schema, const void *state, size_t size) {
    uint32_t i;
    JsonMaskEntry *entry;
    unsigned char *mask;
    unsigned char viable[JSON_MASK_EXCLUDED + 1]; /* indexed by first[] */
    for (i = 0; i < m->used; ++i) {
        if (m->entries[i].schema == schema && !memcmp(&m->entries[i].state, state, size)) {
            m->banned = m->masks + (size_t)i * m->vocab;
            ++m->hits;
            return m->entries[i].allowed;
        }
    }
    entry = &m->entries[m->next];
    mask = m->masks + (size_t)m->next * m->vocab;
    entry->schema = schema;
    memcpy(&entry->state, state, size);
    entry->allowed = 0;
    m->next = (m->next + 1) % JSON_MASK_SLOTS;
    if (m->used < JSON_MASK_SLOTS) ++m->used;
    /* Feeding stops at the first refused byte, so a token whose first byte is
     * refused needs no decoding. */
    for (i = 0; i < JSON_MASK_EXCLUDED; ++i) {
        const unsigned char byte = (unsigned char)i;
        viable[i] = (unsigned char)state_accepts(schema, state, &byte, 1);
    }
    viable[JSON_MASK_EXCLUDED] = 0;
    for (i = 0; i < m->vocab; ++i) {
        int ok = 0;
        if (i == EOS_ID) ok = state_complete(schema, state);
        else if (viable[m->first[i]]) {
            uint32_t len = tokenizer_decode(m->tok, i, m->piece);
            ok = state_accepts(schema, state, m->piece, len);
        }
        mask[i] = (unsigned char)!ok;
        entry->allowed += (uint32_t)ok;
    }
    m->banned = mask;
    ++m->builds;
    return entry->allowed;
}

uint32_t json_mask_update(JsonMask *m, const JsonState *s) { return mask_update(m, NULL, s, sizeof(*s)); }

uint32_t json_mask_update_schema(JsonMask *m, const JsonSchema *schema, const SchemaState *s) {
    return mask_update(m, schema, s, sizeof(*s));
}
