/* One conversation with a chat model, independent of where its text goes: the
 * terminal chat (chat.c), the browser build (web.c) and the desktop window
 * (desktop.c) drive the same engine.
 * The KV cache is kept across messages, so each one only processes new tokens.
 * With tools on, calls the model writes between <tool_call> markers are run by
 * the runtime and their results fed back before the model answers. */
#ifndef SMOLMOE_ENGINE_H
#define SMOLMOE_ENGINE_H

#include <stdint.h>

#include "engine_sink.h"
#include "model.h"
#include "sampler.h"
#include "tokenizer.h"
#include "tools.h"
#include "util.h"

/* The chat's system prompt unless the user gives one (--system). */
#define CHAT_DEFAULT_SYSTEM                                                                                   \
    "Responda somente em português do Brasil. Seja breve e direto. Quando pedirem um comando, devolva "       \
    "apenas o comando pronto para copiar e colar em um bloco de código, com saída legível (GB/MB quando "     \
    "couber), sem explicar a menos que peçam."
/* A small model with the command book in its prompt (the terminal's chat): there the rule about commands above made the
 * Qwen 0.5B answer "Meu nome é Ana" with hostnamectl, from the book's task on the machine's name. This shorter prompt
 * does as well on requests for commands (53 against 50 of 120, docs/DECISIONS.md, iteration 17). */
#define CHAT_SMALL_SYSTEM "Responda somente em português do Brasil. Não misture outros idiomas. Seja breve e direto."
/* Phi-4-mini read the rule about commands above as one for every message: it
 * answered "Olá" with print("Olá") and `ls -l`. Saying first that it converses,
 * and that a command is only for an explicit request, keeps both. */
#define CHAT_PHI_SYSTEM                                                                                       \
    "Você é um assistente prestativo que conversa em português do Brasil, de forma breve e direta. "         \
    "Responda saudações e perguntas com texto normal. Somente se o usuário pedir explicitamente um comando, " \
    "devolva apenas o comando em um bloco de código, com saída legível (GB/MB quando couber)."
/* The chat's system prompt for this model when the user gives none. */
const char *engine_default_system(const Tokenizer *tok);
/* Room for the "# Tools" section the chat appends to the system prompt. */
#define TOOLS_PROMPT_BYTES 4096u

typedef struct ChatStats {
    uint32_t turns, prompt_tokens, generated, tool_calls;
    /* first_token_seconds: from the first answered message entering engine_send to its first token, a first try that
     * was redone included. The system prompt is not in it: it is system_seconds. */
    double prefill_seconds, decode_seconds, first_token_seconds;
    /* Parts of the time, for the bench: the system prompt's cache key, the system prompt (prefilled or loaded,
     * key included), the history replayed after the context filled, and the first byte the user saw after a
     * message (set by the chat; tool calls and hidden thinking are not visible). */
    double key_seconds, system_seconds, replay_seconds, first_visible_seconds;
    /* 0: no disk cache, or one only read that does not know this model file; 1: the system prompt was prefilled,
     * no valid record; 2: loaded from disk. */
    int system_kv;
    int prefix_cache; /* PrefixCacheState of the system prompt */
} ChatStats;

/* What the automatic cache may do in the user cache directory, where it lives
 * when SMOLMOE_KV_CACHE is unset or empty. That variable wins over it: 0 turns
 * the cache off, a directory is read and written. */
typedef enum UserCache {
    USER_CACHE_OFF = 0,
    /* The terminal: a valid record is used, but nothing is created or written,
     * and a model file whose identity is not kept there is not hashed. */
    USER_CACHE_READ,
    USER_CACHE_WRITE /* the window */
} UserCache;

typedef struct Engine {
    /* Set by the caller before engine_start(). */
    Model *model;
    Tokenizer *tok;
    Sampler *sampler;
    uint32_t *ids;          /* tokenizer_prepare() capacity */
    unsigned char *piece;   /* tokenizer_max_piece() bytes */
    const char *system;     /* already including the tool declarations when tools are on */
    uint32_t max_reply;
    int tools;              /* tool declarations are in the system prompt */
    uint32_t tool_open, tool_close;
    unsigned char *banned;  /* the sampler's ban list: the markers are allowed per message */
    const ToolClock *fixed_clock; /* NULL: the tools read the local clock at each call */
    const char *prefix_cache;     /* NULL, or the file caching the processed system prompt (prefixcache.h) */
    /* NULL, or a processed system prompt kept by the caller (engine_export_system_kv,
     * the browser's cache): loaded instead of the prefill when it matches this
     * model and prompt (engine_system_kv_key). */
    const unsigned char *system_kv;
    size_t system_kv_len;
    /* NULL, or the model file's identity (engine_checkpoint_id) worked out by
     * the caller on the way in: the key then skips reading the whole file. */
    const unsigned char *checkpoint_id;
    /* NULL, or the stamp (MappedFile.stamp) of the file the checkpoint is
     * mapped from: the identity worked out once is kept in the automatic
     * cache under it, so the next start does not hash the whole file again. */
    const uint64_t *checkpoint_stamp;
    UserCache user_cache;
    EngineSink sink;
    Memory *mem; /* turn log; set before engine_start() */
    /* State. */
    double sent_at; /* when the message being answered entered engine_send() */
    uint32_t pos, system_len;
    uint32_t *hist, *turns; /* tokens after the system prompt, and each committed turn's length */
    uint32_t hist_cap, hist_len, nturns;
    uint32_t anchor; /* history index where the current message starts; older turns may be dropped */
    int stopped;            /* the last engine_send() was ended by sink.stop */
    int cut;                /* a reply of its message ran out of max_reply before the model ended it */
    int pasted;             /* set before engine_send(): the message was pasted, so no tool is forced; cleared by it */
    const char *message;    /* the user message being answered */
    const char *words;      /* the user's own words in it, after any prefix: what the tools decide from */
    /* The processed system prompt's key (engine_system_kv_key), when
     * engine_start worked it out: what engine_export_system_kv stamps. */
    unsigned char system_key[32];
    int system_keyed;
    ChatStats stats;
} Engine;

/* The system prompt with the tool declarations, allocated from mem, when the
 * vocabulary has the call markers (filled in) and the declarations take at
 * most half of `context` tokens. Otherwise NULL: the chat runs with `system`
 * and the markers banned; *needed is then the context the declarations would
 * need, or 0 when the model has no tools at all. ids: tokenizer_prepare() room
 * for system + TOOLS_PROMPT_BYTES bytes. */
const char *engine_tools_prompt(Tokenizer *tok, const char *system, uint32_t context, uint32_t *ids,
                                uint32_t *tool_open, uint32_t *tool_close, uint32_t *needed, Memory *mem);

/* Processes the system prompt. SM_ERR_RANGE when it does not fit in the context;
 * the message is sm_last_error(). */
sm_status engine_start(Engine *e);

/* The key of the processed system prompt for this model, prompt and build (the
 * name of its file in the automatic cache). 0 when there is none. */
int engine_system_kv_key(Engine *e, unsigned char key[32]);

/* A model file's identity in that key: the SHA-256 of the SHA-256s of its
 * consecutive ENGINE_ID_BLOCK-byte blocks (the last one may be shorter), so a
 * host reading the file in blocks can work it out with its own SHA-256. With
 * a pool (or NULL) its threads hash the blocks; the identity is the same. */
#define ENGINE_ID_BLOCK (8u << 20)
void engine_checkpoint_id(const unsigned char *bytes, uint64_t n, Pool *pool, unsigned char id[32]);

/* After engine_start(): the processed system prompt, in the automatic cache's
 * file format (stamped with its key), written to out when cap is enough.
 * Returns its size; 0 when there is no key for it (a model not in memory).
 * The first call may hash the whole model file, unless checkpoint_id is set.
 * Between turns only: it reuses the engine's token buffer. */
size_t engine_export_system_kv(Engine *e, unsigned char *out, size_t cap);

/* Answers one user message: len bytes followed by a NUL (the tools read it as a
 * string). When the conversation no longer fits, the oldest turns are dropped
 * and the rest is replayed after the system prompt. Returns 0, with a notice,
 * when the message alone does not fit.
 * Returns -1, with sm_last_error() set and the conversation rolled back to the
 * system prompt, when a forward pass or the sampler fails (a non-finite
 * activation included). When sink.stop ends a reply, e->stopped is set and the
 * reply stays in the history as far as it got, unless it was inside a tool
 * call: then the whole message leaves the history, so it never holds a call
 * without its result.
 * Set e->pasted first when the text was pasted: no tool is then forced. */
int engine_send(Engine *e, const char *text, uint32_t len);

/* engine_send for a message whose first prefix_len bytes are not the user's
 * (the command book's examples, book.h): the model reads all of it, but the
 * tools decide from the user's words alone, so an example cannot ask for one. */
int engine_send_prefixed(Engine *e, const char *text, uint32_t len, uint32_t prefix_len);

/* Tokens left for one message after the system prompt and a full reply, once older turns leave; and the tokens a
 * message takes (len up to the bytes tokenizer_prepare() was given). Between turns only. */
uint32_t engine_message_room(const Engine *e);
uint32_t engine_message_tokens(Engine *e, const char *text, uint32_t len);

/* Forgets the conversation, keeping the processed system prompt. */
void engine_reset(Engine *e);

#endif
