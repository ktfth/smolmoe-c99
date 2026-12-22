/* A log as a message to the model: see chatlog.h. */
#include "chatlog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIT_TRIES 8
#define FRAME_ROOM 160u /* the words around the title, the log and the question */

int log_arguments(const char *args, const char *home, char *path, size_t cap, const char **question) {
    const char *end;
    size_t n, used = 0;
    while (*args == ' ' || *args == '\t') ++args;
    if (*args == '"' || *args == '\'') {
        end = strchr(args + 1, *args);
        if (!end) return 0;
        n = (size_t)(end - ++args);
        ++end;
    } else {
        n = strcspn(args, " \t");
        end = args + n;
    }
    if (!n) return 0;
    if (home && args[0] == '~' && n > 1 && (args[1] == '/' || args[1] == '\\')) {
        used = strlen(home);
        if (used >= cap) return 0;
        memcpy(path, home, used);
        ++args, --n;
    }
    if (used + n >= cap) return 0;
    memcpy(path + used, args, n);
    path[used + n] = 0;
    while (*end == ' ' || *end == '\t') ++end;
    *question = end;
    return 1;
}

static uint32_t frame(char *out, size_t cap, const char *title, const LogPick *pick, const char *log,
                      const char *question, uint32_t *prefix) {
    int n;
    if (pick->filtered)
        n = snprintf(out, cap, "%s (partes escolhidas de %zu linhas):\n```\n%s\n```\n\n", title, pick->lines, log);
    else n = snprintf(out, cap, "%s:\n```\n%s\n```\n\n", title, log);
    *prefix = (uint32_t)n;
    return (uint32_t)(n + snprintf(out + n, cap - (size_t)n, "%s", question));
}

int log_message(Engine *e, size_t max_bytes, uint32_t max_tokens, const char *title, const FileTail *raw, const char *question,
                LogMessage *out, char *err, size_t errlen) {
    const uint32_t free_tokens = engine_message_room(e);
    /* A quarter stays free, so a short question after this one does not push the log out at once. */
    const uint32_t target = free_tokens / 4 * 3 < max_tokens ? free_tokens / 4 * 3 : max_tokens;
    const size_t around = strlen(title) + strlen(question) + FRAME_ROOM;
    char *text = NULL, *log = NULL;
    size_t len = 0, room;
    int tries;
    memset(out, 0, sizeof(*out));
    if (target < LOG_TOKENS_MIN || max_bytes < around + LOG_PICK_MIN) {
        snprintf(err, errlen, "o contexto não tem espaço para um log; inicie o chat com --context 4096");
        return 0;
    }
    if (!log_decode(raw->data, raw->n, raw->cut ? raw->head : NULL, sizeof(raw->head), &text, &len, err, errlen)) return 0;
    { /* a fence in the log would end ours, and the rest would read as the user's words */
        char *fence = text;
        while ((fence = strstr(fence, "```")) != NULL) memset(fence, '\'', 3);
    }
    if (!len) {
        snprintf(err, errlen, "não há texto nele");
        free(text);
        return 0;
    }
    room = max_bytes - around;
    log = (char *)malloc(room);
    out->text = (char *)malloc(max_bytes);
    if (!log || !out->text) snprintf(err, errlen, "sem memória");
    for (tries = 0; log && out->text && tries < FIT_TRIES && room >= LOG_PICK_MIN; ++tries) {
        uint32_t tokens;
        if (!log_pick(text, len, log, room, &out->pick)) {
            snprintf(err, errlen, "sem memória");
            break;
        }
        out->len = frame(out->text, max_bytes, title, &out->pick, log, question, &out->prefix);
        tokens = engine_message_tokens(e, out->text, out->len);
        if (sm_failed()) {
            snprintf(err, errlen, "%s", sm_last_error());
            break;
        }
        if (tokens <= target) {
            free(log);
            free(text);
            return 1;
        }
        /* Fewer bytes, by what these bytes took, and a little less than that. */
        snprintf(err, errlen, "a pergunta e o log não cabem no contexto; inicie o chat com --context 4096");
        if (room > out->len) room = out->len;
        room = (size_t)((double)room * target / tokens * 0.95);
    }
    free(log);
    free(text);
    free(out->text);
    out->text = NULL;
    return 0;
}
