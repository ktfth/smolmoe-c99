/* One TSV row per independent prefix. No choices are shown to the model. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "kernels.h"
#include "model.h"
#include "modelfile.h"
#include "platform.h"
#include "sampler.h"
#include "threadpool.h"
#include "tokenizer.h"
#include "util.h"

#define LINE_SIZE 2048
#define CONTEXT 256

static uint32_t encode(Tokenizer *tok, const char *text, uint32_t *ids, unsigned char *piece) {
    size_t offset = 0, len = strlen(text);
    uint32_t i, n = tokenizer_encode(tok, (const unsigned char *)text, (uint32_t)len, ids, 0, NULL);
    sm_check(sm_last_status());
    for (i = 0; i < n; ++i) {
        uint32_t bytes = tokenizer_decode(tok, ids[i], piece);
        if (bytes > len - offset || memcmp(text + offset, piece, bytes))
            die("tokenizer round trip failed: %s", text);
        offset += bytes;
    }
    if (!n || offset != len) die("incomplete text: %s", text);
    return n;
}

static uint32_t choice(Tokenizer *tok, const char *word, uint32_t *ids, unsigned char *piece) {
    char text[LINE_SIZE] = " ";
    if (!*word || strlen(word) + 2 > sizeof(text)) die("invalid answer");
    strcpy(text + 1, word);
    if (encode(tok, text, ids, piece) != 1 || tokenizer_is_control(tok, ids[0]))
        die("expected a single ordinary token: %s", text);
    return ids[0];
}

int main(int argc, char **argv) {
    Memory mem = {0};
    Config c;
    Tokenizer *tok;
    uint32_t *ids, cap, count = 0;
    unsigned char *piece;
    MappedFile file;
    ModelFile mf;
    Model model;
    Sampler sampler;
    Pool *pool = NULL;
    char line[LINE_SIZE];
    platform_init(&argc, &argv);
    if (argc != 3 && argc != 4) die("usage: kimi-pt-br CONFIG TOKENIZER [MODEL]");
    mem.limit = (size_t)512 << 20;
    sm_check(config_read(argv[1], &c));
    if (!c.kimi_k3) die("expected Kimi K3");
    tok = tokenizer_load(argv[2], c.vocab, &mem);
    sm_check(sm_last_status());
    cap = tokenizer_prepare(tok, LINE_SIZE, &mem);
    sm_check(sm_last_status());
    ids = mem_alloc(&mem, cap, sizeof(*ids));
    piece = mem_alloc(&mem, tokenizer_max_piece(tok), 1);
    if (argc == 4) {
        unsigned char *banned = mem_alloc(&mem, c.vocab, 1);
        uint32_t i;
        map_file(argv[3], &file);
        sm_check(modelfile_parse(&mf, file.data, file.size, &mem));
        kernels_select(0);
        pool = pool_create(4, &mem);
        if (!pool) die("%s", sm_last_error());
        sm_check(modelfile_verify_payload(&mf, pool));
        sm_check(model_init(&model, &c, &mf, CONTEXT, 32, 1, pool, &mem, 0));
        for (i = 0; i < c.vocab; ++i) banned[i] = (unsigned char)tokenizer_is_control(tok, i);
        sm_check(sampler_init(&sampler, c.vocab, banned, 0.0f, 40, 0.95f, 1, &mem));
    }
    while (fgets(line, sizeof(line), stdin)) {
        char *right, *wrong;
        uint32_t a, b, n;
        if (!strchr(line, '\n')) die("truncated row");
        line[strcspn(line, "\r\n")] = 0;
        right = strchr(line, '\t');
        if (!right) die("missing answer");
        *right++ = 0;
        wrong = strchr(right, '\t');
        if (!wrong || strchr(wrong + 1, '\t')) die("expected three columns");
        *wrong++ = 0;
        a = choice(tok, right, ids, piece);
        b = choice(tok, wrong, ids, piece);
        n = encode(tok, line, ids, piece);
        if (a == b || n >= CONTEXT) die("invalid case: %s", line);
        printf("%u\t%u\t%u", n, a, b);
        if (pool) {
            uint32_t top;
            sm_check(model_prefill(&model, ids, n, 0, 1));
            sm_check(sampler_next(&sampler, model.logits, &top));
            if (!isfinite(model.logits[a]) || !isfinite(model.logits[b])) die("nonfinite logit");
            printf("\t%u\t%.9g\t%.9g", top, model.logits[a], model.logits[b]);
        }
        putchar('\n');
        if (pool && ++count % 1000 == 0) fprintf(stderr, "%u casos avaliados\n", count);
    }
    if (ferror(stdin) || fflush(stdout)) die("evaluation I/O failed");
    if (pool) {
        pool_destroy(pool);
        unmap_file(&file);
    }
    mem_release(&mem);
    return 0;
}
