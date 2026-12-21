/* Entry points of the browser build: a WebAssembly reactor (no main). The
 * page's worker (web/engine-worker.ts) copies a .smoe (plus its config and
 * tokenizer when they are not embedded) into memory from sm_alloc(), opens it
 * with sm_open(), processes the system prompt with sm_start() (or loads the
 * copy it kept, found by sm_kv_key() and made by sm_kv_export()) and sends
 * messages with sm_send(); the engine's output comes back through the
 * imported smolmoe.* functions. Same defaults as the terminal chat: greedy
 * decoding, the default system prompt, tools when the model has them. Fatal
 * errors go through die() (stderr, then proc_exit), which the worker reports
 * to the page. */
#include "config.h"
#include "engine.h"
#include "kernels.h"
#include "modelfile.h"
#include "recipes.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WEB_IMPORT(name) __attribute__((import_module("smolmoe"), import_name(name)))
#define WEB_EXPORT(name) __attribute__((export_name(name)))

#define WEB_MEMORY_LIMIT (1024u * 1048576u) /* weights are outside the budget: they are the caller's */
#define WEB_BATCH 32u
#define WEB_REPLY_TOKENS 512u
#define WEB_THINKING_REPLY_TOKENS 1024u /* a reasoning model writes its thoughts before the answer */
#define WEB_MAX_CONTEXT 8192u
#define WEB_BYTES_PER_TOKEN 4u

WEB_IMPORT("text") void host_text(const unsigned char *bytes, uint32_t n);
WEB_IMPORT("reply_end") void host_reply_end(void);
WEB_IMPORT("notice") void host_notice(const char *line);
WEB_IMPORT("progress") void host_progress(uint32_t done, uint32_t total);
/* Nonzero once the page asked to stop the reply (a flag it shares with the worker). */
WEB_IMPORT("stop") int host_stop(void);

/* One chat per module instance. */
static struct {
    int open, started;
    char kv_key[65];
    unsigned char identity[32];
    Memory mem;
    ModelFile mf;
    Config c;
    Model model;
    Sampler sampler;
    Tokenizer *tok;
    Pool *pool;
    Engine engine;
    ToolClock clock;
    char *message;
    uint32_t message_cap;
    const char *backend;
    RecipeOS os;
    double stats[6];
} web;

static void sink_text(void *ctx, const unsigned char *bytes, uint32_t n) {
    (void)ctx;
    host_text(bytes, n);
}

static void sink_reply_end(void *ctx) {
    (void)ctx;
    host_reply_end();
}

static void sink_notice(void *ctx, const char *line) {
    (void)ctx;
    host_notice(line);
}

static void sink_progress(void *ctx, uint32_t done, uint32_t total) {
    (void)ctx;
    host_progress(done, total);
}

static int sink_stop(void *ctx) {
    (void)ctx;
    return host_stop();
}

/* The file the page opened separately (bytes[0..len)), else the one embedded in the .smoe. */
static void part(const char *name, const char *file, const unsigned char *bytes, uint32_t len,
                 const unsigned char **data, size_t *size) {
    const Tensor *t;
    if (bytes && len) {
        *data = bytes;
        *size = len;
        return;
    }
    t = modelfile_blob(&web.mf, name);
    if (!t) die("este .smoe não traz o %s embutido: abra junto o %s da pasta do modelo, ou a pasta inteira", file, file);
    *data = t->data;
    *size = (size_t)t->bytes;
}

WEB_EXPORT("sm_alloc") void *sm_alloc(uint32_t size) { return malloc(size); }
WEB_EXPORT("sm_free") void sm_free(void *p) { free(p); }

/* Opens the model in data[0..size), with its config and tokenizer from
 * config[0..config_len) and tokenizer[0..tokenizer_len) or, when those are
 * empty, from inside it; all of them must stay allocated. identity: NULL, or
 * the file's engine_checkpoint_id (32 bytes) the page worked out while
 * reading it. The context has `context` tokens (0: the model's, capped), with
 * up to `threads` threads. The system prompt waits for sm_start(). Returns 0
 * when a model is already open. */
WEB_EXPORT("sm_open") int sm_open(const unsigned char *data, uint32_t size, const unsigned char *config,
                                  uint32_t config_len, const unsigned char *tokenizer, uint32_t tokenizer_len,
                                  const unsigned char *identity, uint32_t context, uint32_t threads) {
    const unsigned char *bytes;
    size_t len;
    unsigned char *banned;
    uint32_t i, ids, needed, open_marker = 0, close_marker = 0, encode_cap;
    const char *tools;
    if (web.open) return 0;
    web.mem.limit = WEB_MEMORY_LIMIT;
    sm_check(modelfile_parse(&web.mf, data, size, &web.mem));
    part(BLOB_CONFIG, "config.ini", config, config_len, &bytes, &len);
    sm_check(config_parse(bytes, len, &web.c));
    part(BLOB_TOKENIZER, "tokenizer.qbp", tokenizer, tokenizer_len, &bytes, &len);
    web.tok = tokenizer_parse(bytes, len, web.c.vocab, &web.mem);
    if (!web.tok) die("%s", sm_last_error());
    if (!tokenizer_supports_chat(web.tok)) die("this model has no chat template");
    if (!context || context > web.c.max_context) context = web.c.max_context;
    if (context > WEB_MAX_CONTEXT) context = WEB_MAX_CONTEXT;
    web.backend = kernels_select(0);
    web.pool = pool_create(threads, &web.mem);
    if (!web.pool) die("%s", sm_last_error());
    sm_check(modelfile_verify_payload(&web.mf, web.pool));
    sm_check(model_init(&web.model, &web.c, &web.mf, context, WEB_BATCH < context ? WEB_BATCH : context, 1, web.pool,
                        &web.mem, 0));

    web.message_cap = context * WEB_BYTES_PER_TOKEN;
    encode_cap = (uint32_t)strlen(engine_default_system(web.tok)) + TOOLS_PROMPT_BYTES;
    ids = tokenizer_prepare(web.tok, encode_cap > web.message_cap ? encode_cap : web.message_cap, &web.mem);
    if (sm_failed() || !ids) die("%s", sm_last_error());
    web.message = (char *)mem_alloc(&web.mem, (size_t)web.message_cap + 1, 1);
    web.engine.ids = (uint32_t *)mem_alloc(&web.mem, ids, sizeof(uint32_t));
    web.engine.piece = (unsigned char *)mem_alloc(&web.mem, tokenizer_max_piece(web.tok), 1);
    banned = (unsigned char *)mem_alloc(&web.mem, web.c.vocab, 1);
    if (sm_failed()) die("%s", sm_last_error());
    for (i = 0; i < web.c.vocab; ++i) banned[i] = (unsigned char)tokenizer_is_control(web.tok, i);
    tools = engine_tools_prompt(web.tok, engine_default_system(web.tok), context, web.engine.ids, &open_marker,
                                &close_marker, &needed, &web.mem);
    if (sm_failed()) die("%s", sm_last_error());
    sm_check(sampler_init(&web.sampler, web.c.vocab, banned, 0.0f, 40, 0.95f, 1, &web.mem));

    web.engine.model = &web.model;
    web.engine.tok = web.tok;
    web.engine.sampler = &web.sampler;
    web.engine.system = tools ? tools : engine_default_system(web.tok);
    web.engine.max_reply = tokenizer_thinks(web.tok) ? WEB_THINKING_REPLY_TOKENS : WEB_REPLY_TOKENS;
    web.engine.tools = tools != NULL;
    web.engine.tool_open = open_marker;
    web.engine.tool_close = close_marker;
    web.engine.banned = banned;
    web.engine.fixed_clock = &web.clock;
    web.engine.mem = &web.mem;
    web.engine.sink.text = sink_text;
    web.engine.sink.reply_end = sink_reply_end;
    web.engine.sink.notice = sink_notice;
    web.engine.sink.progress = sink_progress;
    web.engine.sink.stop = sink_stop;
    if (identity) {
        memcpy(web.identity, identity, sizeof(web.identity));
        web.engine.checkpoint_id = web.identity;
    }
    web.open = 1;
    return 1;
}

/* The key of the processed system prompt for this model, prompt and build, as
 * 64 hex digits: what the page files its copy under. "" when there is none. */
WEB_EXPORT("sm_kv_key") const char *sm_kv_key(void) {
    static const char hex[] = "0123456789abcdef";
    unsigned char key[32];
    uint32_t i;
    if (!web.open || !engine_system_kv_key(&web.engine, key)) return "";
    for (i = 0; i < 32; ++i) {
        web.kv_key[2 * i] = hex[key[i] >> 4];
        web.kv_key[2 * i + 1] = hex[key[i] & 15];
    }
    web.kv_key[64] = 0;
    return web.kv_key;
}

/* Processes the system prompt, reporting progress, or loads kv[0..len) (from
 * sm_kv_export, filed under sm_kv_key) when it matches; kv is freed. Returns
 * 1 when the copy was used, 0 when the prompt was processed. */
WEB_EXPORT("sm_start") int sm_start(unsigned char *kv, uint32_t len) {
    if (!web.open || web.started) die("sm_start without an open model");
    web.engine.system_kv = kv;
    web.engine.system_kv_len = len;
    sm_check(engine_start(&web.engine));
    web.engine.system_kv = NULL;
    web.engine.system_kv_len = 0;
    free(kv);
    web.started = 1;
    return web.engine.stats.system_kv == 2;
}

/* The processed system prompt for the page to keep: sm_kv_size() bytes, written
 * to out[0..cap) by sm_kv_export, which returns how many it wrote (0: too small). */
WEB_EXPORT("sm_kv_size") uint32_t sm_kv_size(void) {
    return web.started ? (uint32_t)engine_export_system_kv(&web.engine, NULL, 0) : 0;
}

WEB_EXPORT("sm_kv_export") uint32_t sm_kv_export(unsigned char *out, uint32_t cap) {
    size_t size = sm_kv_size();
    if (!size || cap < size) return 0;
    return (uint32_t)engine_export_system_kv(&web.engine, out, cap);
}

/* Where the page writes a message (UTF-8) before sm_send, and its room. */
WEB_EXPORT("sm_message") char *sm_message(void) { return web.message; }
WEB_EXPORT("sm_message_cap") uint32_t sm_message_cap(void) { return web.message_cap; }

/* Host OS reported by the browser (0: Windows/PowerShell, 1: macOS/sh, 2: Linux/sh). */
WEB_EXPORT("sm_set_os") void sm_set_os(int os) {
    web.os = os == 1 ? RECIPE_MACOS : os == 2 ? RECIPE_LINUX : RECIPE_WINDOWS;
}

/* Answers the message in sm_message()[0..len). The tools answer from the
 * page's local time (WebAssembly has no time zone). Returns 0 when nothing
 * is open or the message alone does not fit in the context. */
WEB_EXPORT("sm_send") int sm_send(uint32_t len, int year, int month, int day, int hour, int minute) {
    if (!web.started) return 0;
    if (len > web.message_cap) len = web.message_cap;
    web.message[len] = 0;
    web.clock.year = year;
    web.clock.month = month;
    web.clock.day = day;
    web.clock.hour = hour;
    web.clock.minute = minute;
    {
        Recipe r;
        ShellKind sh = web.os == RECIPE_WINDOWS ? SHELL_POWERSHELL : SHELL_POSIX;
        if (recipe_find(web.message, sh, web.os, &r)) {
            char reply[1024], notice[256];
            const char *lang = sh == SHELL_POWERSHELL ? "powershell" : "bash";
            int rn = snprintf(reply, sizeof(reply), "```%s\n%s\n```", lang, r.command);
            if (rn > 0 && (size_t)rn < sizeof(reply)) {
                /* The reply is the recipe book's, not the model's: the page shows it as an
                 * answer (a reasoning model's reply would start inside <think>) and says so. */
                snprintf(notice, sizeof(notice), "[receita] %s", r.topic);
                host_notice(notice);
                host_text((const unsigned char *)reply, (uint32_t)rn);
                host_reply_end();
                return 1;
            }
        }
    }
    {
        int rc = engine_send(&web.engine, web.message, len);
        if (rc < 0) die("%s", sm_last_error());
        return rc;
    }
}

WEB_EXPORT("sm_reset") void sm_reset(void) {
    if (web.started) engine_reset(&web.engine);
}

/* [generated tokens, decode seconds, prompt tokens, prefill seconds, threads,
 * context] so far. */
WEB_EXPORT("sm_stats") const double *sm_stats(void) {
    const ChatStats *s = &web.engine.stats;
    web.stats[0] = s->generated;
    web.stats[1] = s->decode_seconds;
    web.stats[2] = s->prompt_tokens;
    web.stats[3] = s->prefill_seconds;
    web.stats[4] = web.pool ? pool_threads(web.pool) : 0;
    web.stats[5] = web.open ? web.model.context : 0;
    return web.stats;
}

WEB_EXPORT("sm_backend") const char *sm_backend(void) { return web.backend ? web.backend : ""; }

/* What the open model does: 1 = it calls the local tools, 2 = it reasons first,
 * then writes </think> before the answer (tokenizer_thinks). */
WEB_EXPORT("sm_traits") uint32_t sm_traits(void) {
    if (!web.open) return 0;
    return (web.engine.tools ? 1u : 0u) | (tokenizer_thinks(web.tok) ? 2u : 0u);
}
