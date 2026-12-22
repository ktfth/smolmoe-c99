/* The chat's "/ler ARQUIVO [pergunta]" and "/analisar COMANDO": a log, or what a
 * command wrote, as one message to the model, cut to what the context holds
 * (logtext.h). */
#ifndef SMOLMOE_CHATLOG_H
#define SMOLMOE_CHATLOG_H

#include <stddef.h>
#include <stdint.h>

#include "engine.h"
#include "logtext.h"
#include "platform.h"

/* A log message takes at most this many tokens: reading them takes seconds on a CPU, and what a
 * small model does with more is worse, not better. */
#define LOG_TOKENS_MAX 1500u
/* Below this there is no room for a useful piece of a log. */
#define LOG_TOKENS_MIN 160u
#define LOG_READ_MAX (8u << 20) /* a larger file is read by its end */

/* Splits "ARQUIVO [pergunta]", ARQUIVO in "..." or '...' when it has spaces, with "~/" from `home` (or NULL).
 * *question points into args, "" when there is none. 0 when there is no path or it does not fit. */
int log_arguments(const char *args, const char *home, char *path, size_t cap, const char **question);

typedef struct LogMessage {
    char *text; /* malloc'd: what it is, the log in a fence, then the question */
    uint32_t len;
    uint32_t prefix; /* where the question starts: the tools decide from it alone (engine_send_prefixed) */
    LogPick pick;
} LogMessage;

/* Builds the message for this conversation, with at most max_tokens (LOG_TOKENS_MAX or less). max_bytes is what tokenizer_prepare() was given.
 * 0 with a reason in err: binary, empty, no room in the context, or no memory. */
int log_message(Engine *e, size_t max_bytes, uint32_t max_tokens, const char *title, const FileTail *raw, const char *question,
                LogMessage *out, char *err, size_t errlen);

#endif
