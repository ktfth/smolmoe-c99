/* test-json: src/json_state.c and src/json_mask.c, driven by tests/json.test.ts.
 *
 * Without arguments, reads records "<bytes>\n" followed by those bytes from
 * stdin and answers "<viable prefix length> <complete 0|1>" for each. It exits 1
 * if feeding the bytes at once, one by one or split at any point disagree, or
 * if a refused feed changes the state.
 *
 * With a tokenizer file: checks the mask over its first 260 ids.
 *
 * "--schema FILE": the same records against that schema (src/json_schema.c);
 * exit 3 with the message when the schema is refused.
 * "--schema FILE TOKENIZER": the mask under that schema, sharing its cache with
 * the plain JSON one. */
#include "config.h"
#include "json_mask.h"
#include "json_schema.h"
#include "json_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#  include <fcntl.h>
#  include <io.h>
#endif

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "test-json: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define SPLIT_EVERY 512u /* longer inputs are split at a stride */

static void check_record(const unsigned char *p, size_t n) {
    JsonState bytewise, whole, split, before;
    size_t viable, k;
    int ok;
    json_state_init(&bytewise);
    for (viable = 0; viable < n; ++viable) {
        before = bytewise;
        if (!json_state_feed(&bytewise, p + viable, 1)) {
            CHECK(!memcmp(&before, &bytewise, sizeof(before)));
            break;
        }
    }
    json_state_init(&whole);
    before = whole;
    ok = json_state_feed(&whole, p, n);
    CHECK(ok == (viable == n));
    CHECK(!memcmp(&whole, ok ? &bytewise : &before, sizeof(whole)));
    for (k = 0; k <= n; k += n > SPLIT_EVERY ? n / SPLIT_EVERY : 1) {
        json_state_init(&split);
        CHECK(json_state_feed(&split, p, k) == (k <= viable));
        if (k > viable) continue;
        before = split;
        CHECK(json_state_feed(&split, p + k, n - k) == ok);
        CHECK(!memcmp(&split, ok ? &bytewise : &before, sizeof(split)));
    }
    printf("%lu %d\n", (unsigned long)viable, ok && json_state_complete(&whole));
}

static void check_mask(const char *path) {
    static const char *const prefixes[] = {"", "[", "{", "{\"a", "{\"a\":", "\"\xc3", "-", "12", "true", "[1] "};
    enum { VOCAB = 260 };
    Memory mem;
    Tokenizer *tok;
    JsonMask m;
    unsigned char control[VOCAB] = {0}, *piece;
    size_t k;
    uint32_t i;
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)16 << 20;
    tok = tokenizer_load(path, VOCAB, &mem);
    CHECK(tok);
    piece = (unsigned char *)mem_alloc(&mem, tokenizer_max_piece(tok), 1);
    control[(unsigned char)'7'] = 1;
    CHECK(json_mask_init(&m, tok, VOCAB, control, piece, &mem) == SM_OK);
    for (k = 0; k < sizeof(prefixes) / sizeof(*prefixes); ++k) {
        JsonState s;
        uint32_t allowed = 0, count;
        json_state_init(&s);
        CHECK(json_state_feed(&s, (const unsigned char *)prefixes[k], strlen(prefixes[k])));
        count = json_mask_update(&m, &s);
        for (i = 0; i < VOCAB; ++i) {
            JsonState next = s;
            int want;
            if (i == EOS_ID) want = json_state_complete(&s);
            else if (i == BOS_ID || control[i]) want = 0;
            else {
                uint32_t len = tokenizer_decode(tok, i, piece);
                want = len && json_state_feed(&next, piece, len);
            }
            CHECK(m.banned[i] == !want);
            allowed += (uint32_t)want;
        }
        CHECK(count == allowed && json_mask_update(&m, &s) == count); /* the repeat is the cached mask */
    }
    /* Nothing left to sample: no token while incomplete, only EOS once complete. */
    memset(control, 1, sizeof(control));
    CHECK(json_mask_init(&m, tok, VOCAB, control, piece, &mem) == SM_OK);
    {
        JsonState s;
        json_state_init(&s);
        CHECK(json_mask_update(&m, &s) == 0);
        CHECK(json_state_feed(&s, (const unsigned char *)"1", 1));
        CHECK(json_mask_update(&m, &s) == 1 && !m.banned[EOS_ID]);
    }
    mem_release(&mem);
}

static void check_schema_record(const JsonSchema *schema, const unsigned char *p, size_t n) {
    SchemaState bytewise, whole, split, before;
    size_t viable, k;
    int ok;
    schema_state_init(&bytewise);
    for (viable = 0; viable < n; ++viable) {
        before = bytewise;
        if (!schema_state_feed(schema, &bytewise, p + viable, 1)) {
            CHECK(!memcmp(&before, &bytewise, sizeof(before)));
            break;
        }
    }
    schema_state_init(&whole);
    before = whole;
    ok = schema_state_feed(schema, &whole, p, n);
    CHECK(ok == (viable == n));
    CHECK(!memcmp(&whole, ok ? &bytewise : &before, sizeof(whole)));
    for (k = 0; k <= n; k += n > SPLIT_EVERY ? n / SPLIT_EVERY : 1) {
        schema_state_init(&split);
        CHECK(schema_state_feed(schema, &split, p, k) == (k <= viable));
        if (k > viable) continue;
        before = split;
        CHECK(schema_state_feed(schema, &split, p + k, n - k) == ok);
        CHECK(!memcmp(&split, ok ? &bytewise : &before, sizeof(split)));
    }
    printf("%lu %d\n", (unsigned long)viable, ok && schema_state_complete(&whole));
}

/* Every prefix of two conforming objects of the test's schema (tests/json.test.ts, MASK_SCHEMA). */
static void check_schema_mask(const JsonSchema *schema, const char *path) {
    static const char *const documents[] = {
        "{\"c\":\"red\",\"n\":-12,\"s\":\"a\\n\xc3\xa9\",\"b\":true} ",
        "{ \"b\" : false , \"x\" : 1.5e+2 , \"z\" : null , \"c\" : \"rose\" }",
    };
    enum { VOCAB = 260 };
    Memory mem;
    Tokenizer *tok;
    JsonMask m;
    JsonState plain;
    unsigned char control[VOCAB] = {0}, *piece;
    size_t d, k;
    uint32_t i;
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)16 << 20;
    tok = tokenizer_load(path, VOCAB, &mem);
    CHECK(tok);
    piece = (unsigned char *)mem_alloc(&mem, tokenizer_max_piece(tok), 1);
    CHECK(json_mask_init(&m, tok, VOCAB, control, piece, &mem) == SM_OK);
    json_state_init(&plain);
    for (d = 0; d < sizeof(documents) / sizeof(*documents); ++d) {
        for (k = 0; k <= strlen(documents[d]); ++k) {
            SchemaState s;
            uint32_t allowed = 0, count, plain_count;
            schema_state_init(&s);
            CHECK(schema_state_feed(schema, &s, (const unsigned char *)documents[d], k));
            count = json_mask_update_schema(&m, schema, &s);
            for (i = 0; i < VOCAB; ++i) {
                SchemaState next = s;
                int want;
                if (i == EOS_ID) want = schema_state_complete(&s);
                else if (i == BOS_ID) want = 0;
                else {
                    uint32_t len = tokenizer_decode(tok, i, piece);
                    want = len && schema_state_feed(schema, &next, piece, len);
                }
                CHECK(m.banned[i] == !want);
                allowed += (uint32_t)want;
            }
            CHECK(count == allowed && count > 0);
            plain_count = json_mask_update(&m, &plain); /* another grammar in the same cache */
            CHECK(json_mask_update_schema(&m, schema, &s) == count);
            CHECK(json_mask_update(&m, &plain) == plain_count);
        }
    }
    mem_release(&mem);
}

static int read_records(const JsonSchema *schema) {
    unsigned long n;
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    while (scanf("%lu", &n) == 1) {
        unsigned char *p;
        CHECK(getchar() == '\n');
        p = (unsigned char *)malloc(n + 1);
        CHECK(p && fread(p, 1, n, stdin) == n);
        if (schema) check_schema_record(schema, p, n);
        else check_record(p, n);
        free(p);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--schema")) {
        static JsonSchema schema;
        static unsigned char text[JSON_SCHEMA_MAX_BYTES + 1];
        FILE *f = fopen(argv[2], "rb");
        size_t size;
        CHECK(f);
        size = fread(text, 1, sizeof(text), f);
        fclose(f);
        if (json_schema_parse(&schema, text, size) != SM_OK) {
            fprintf(stderr, "%s\n", sm_last_error());
            return 3;
        }
        if (argc > 3) {
            check_schema_mask(&schema, argv[3]);
            return 0;
        }
        return read_records(&schema);
    }
    if (argc > 1) {
        check_mask(argv[1]);
        return 0;
    }
    return read_records(NULL);
}
