#include "engine.h"
#include "config.h"
#include "kernels.h"
#include "platform.h"
#include "prefixcache.h"
#include "sha256.h"
#include "threadpool.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLOSE_RESERVE 4u     /* "<|im_end|>\n" after a reply */
#define MAX_CALLS 4u         /* tool calls run from one reply */
#define CALL_BYTES 512u      /* JSON text of one call */
#define CALL_SHOWN 160u      /* bytes of a call shown in a notice */
#define RESPONSE_BYTES (MAX_CALLS * (TOOL_RESULT_MAX + 40u))
#define NOTICE_BYTES 1024u

/* The longest notice ("[ferramenta] name: call... -> result") always fits. */
typedef char notice_fits[13 + TOOL_NAME_MAX + 2 + CALL_SHOWN + 3 + 4 + TOOL_RESULT_MAX < NOTICE_BYTES ? 1 : -1];

/* Tool calls captured from one reply instead of being shown. */
typedef struct Calls {
    char text[MAX_CALLS][CALL_BYTES];
    uint32_t len[MAX_CALLS], count, dropped;
    int open, truncated[MAX_CALLS];
} Calls;

/* A notice being written; text past the end is cut. */
typedef struct Notice {
    char text[NOTICE_BYTES];
    size_t len;
} Notice;

static void notice_put(Notice *n, const char *s) {
    for (; *s && n->len + 1 < sizeof(n->text); ++s) n->text[n->len++] = *s;
    n->text[n->len] = 0;
}

/* Control bytes from the model (terminal escape sequences) are not echoed. */
static void notice_visible(Notice *n, unsigned char ch) {
    char s[2];
    s[0] = (char)(ch < 0x20 || ch == 0x7f ? '?' : ch);
    s[1] = 0;
    notice_put(n, s);
}

static void notice_name(Notice *n, const char *name) {
    for (; *name; ++name) notice_visible(n, (unsigned char)*name);
}

/* The call as the model wrote it, on one line. */
static void notice_call(Notice *n, const Calls *calls, uint32_t k) {
    uint32_t i, shown = 0;
    for (i = 0; i < calls->len[k] && shown < CALL_SHOWN; ++i) {
        unsigned char ch = (unsigned char)calls->text[k][i];
        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
        if (ch == ' ' && (!shown || i + 1 == calls->len[k])) continue;
        notice_visible(n, ch);
        ++shown;
    }
    if (calls->truncated[k] || i < calls->len[k]) notice_put(n, "...");
}

static void say(const Engine *e, const char *line) { e->sink.notice(e->sink.ctx, line); }

static uint32_t next_token(Sampler *s, const float *logits) {
    uint32_t token = 0;
    if (sampler_next(s, logits, &token) != SM_OK) return 0;
    return token;
}

/* The turn log is the token ids after the system prompt. Replaying it from
 * system_len rebuilds the KV cache with RoPE at the new positions; the system
 * prompt itself stays where engine_start put it. */
static void remember(Engine *e, const uint32_t *ids, uint32_t n) {
    if (!n) return;
    if (e->hist_len + n > e->hist_cap) sm_fail(SM_ERR_STATE, "internal error: history overflow");
    memcpy(e->hist + e->hist_len, ids, n * sizeof(uint32_t));
    e->hist_len += n;
}

static uint32_t committed(const Engine *e) {
    uint32_t i, n = 0;
    for (i = 0; i < e->nturns; ++i) n += e->turns[i];
    return n;
}

static void close_turn(Engine *e) {
    uint32_t done = committed(e);
    if (e->hist_len < done || e->nturns >= e->hist_cap) sm_fail(SM_ERR_STATE, "internal error: turn log");
    e->turns[e->nturns++] = e->hist_len - done;
}

/* keep is a turn boundary: the prefix of turns that sums to it. */
static void trim_hist(Engine *e, uint32_t keep) {
    uint32_t n = 0, i;
    if (keep > e->hist_len) sm_fail(SM_ERR_STATE, "internal error: trim past the history");
    for (i = 0; i < e->nturns; ++i) {
        if (n + e->turns[i] > keep) break;
        n += e->turns[i];
    }
    if (n != keep) sm_fail(SM_ERR_STATE, "internal error: trim is not on a turn boundary");
    e->nturns = i;
    e->hist_len = keep;
    e->pos = e->system_len + keep;
}

static void open_call(Calls *calls) {
    calls->open = 1;
    if (calls->count < MAX_CALLS) {
        calls->len[calls->count] = 0;
        calls->truncated[calls->count] = 0;
        ++calls->count;
    } else {
        ++calls->dropped;
    }
}

/* Decoded bytes of one token: into the open call, or to the user. Returns the
 * bytes shown, and the last one in *last. */
static uint32_t emit(const Engine *e, Calls *calls, uint32_t token, unsigned char *last) {
    uint32_t len = tokenizer_decode(e->tok, token, e->piece);
    if (calls->open) {
        uint32_t k = calls->count - 1;
        if (calls->dropped) return 0;
        if (calls->len[k] + len >= CALL_BYTES) {
            calls->truncated[k] = 1;
        } else {
            memcpy(calls->text[k] + calls->len[k], e->piece, len);
            calls->len[k] += len;
        }
        return 0;
    }
    e->sink.text(e->sink.ctx, e->piece, len);
    if (len) *last = e->piece[len - 1];
    return len;
}

static const char *chosen_tool(const Engine *e) {
    const char *tool = tools_forced_choice(e->words, e->pasted);
    return tool ? tool : tools_date_choice(e->words, e->pasted);
}

/* Streams one reply; every generated token is fed back, it is history. With a
 * prefix, the reply starts inside a call the runtime opened (forced choice):
 * the prefix is the call text already in the context. */
static uint32_t reply(Engine *e, Calls *calls, const char *prefix, uint32_t prefix_len) {
    Model *m = e->model;
    uint32_t i, generated = 0, shown = 0;
    unsigned char last = 0;
    int aborted = 0;
    memset(calls, 0, sizeof(*calls));
    if (prefix) {
        open_call(calls);
        memcpy(calls->text[0], prefix, prefix_len);
        calls->len[0] = prefix_len;
    }
    for (i = 0; i < e->max_reply; ++i) {
        uint32_t token;
        /* A stop before the first token leaves an empty reply: still a valid turn. */
        if (e->sink.stop && e->sink.stop(e->sink.ctx)) {
            e->stopped = 1;
            break;
        }
        /* Never an empty reply: with the tool markers banned, the model's next
         * choice after a call it wanted to make was often <|im_end|>. */
        e->banned[EOS_ID] = (unsigned char)(i == 0);
        token = (i == 0 && prefix_len >= 2 && prefix[prefix_len - 1] == '}' && prefix[prefix_len - 2] == '}')
              ? e->tool_close
              : next_token(e->sampler, m->logits);
        if (sm_failed()) return generated;
        if (i == 0 && !prefix && e->tools) {
            if (!e->banned[e->tool_open] && token != e->tool_open && chosen_tool(e)) {
                aborted = 1;
                break;
            }
            if (e->banned[e->tool_open]) {
                /* When tools are banned, prevent a raw JSON/XML/codeblock leak ('{', '[', '<', '`') on the first token. */
                uint32_t banned_toks[8], nb = 0, k;
                while (nb < 8 && token != EOS_ID && tokenizer_decode(e->tok, token, e->piece) > 0 &&
                       (e->piece[0] == '{' || e->piece[0] == '[' || e->piece[0] == '<' || e->piece[0] == '`')) {
                    banned_toks[nb++] = token;
                    e->banned[token] = 1;
                    if (sampler_next(e->sampler, m->logits, &token) != SM_OK) {
                        for (k = 0; k < nb; ++k) e->banned[banned_toks[k]] = 0;
                        return generated;
                    }
                }
                for (k = 0; k < nb; ++k) e->banned[banned_toks[k]] = 0;
            }
        }
        if (token == EOS_ID) break;
        if (!e->stats.generated && !generated) e->stats.first_token_seconds = now_seconds() - e->sent_at;
        if (e->tools && token == e->tool_open) open_call(calls);
        else if (e->tools && token == e->tool_close) calls->open = 0;
        else shown += emit(e, calls, token, &last);
        if (sm_failed()) return generated;
        if (prefix && calls->open && !calls->truncated[0] && calls->len[0] > prefix_len &&
            calls->text[0][calls->len[0] - 1] == '}' &&
            tool_call_grounded(calls->text[0], calls->len[0], e->words)) {
            calls->open = 0;
        }
        if (model_forward(m, &token, 1, e->pos, LOGITS_LAST) != SM_OK) return generated;
        remember(e, &token, 1);
        if (sm_failed()) return generated;
        ++e->pos;
        ++generated;
        if (prefix && !calls->open) break;
    }
    e->banned[EOS_ID] = 0;
    if (i == e->max_reply) e->cut = 1;
    if (aborted) return generated;
    /* A reply that called tools ends its line only if it showed an unfinished
     * one; the answer comes in the next reply. */
    if (!calls->count || (shown && last != '\n')) e->sink.text(e->sink.ctx, (const unsigned char *)"\n", 1);
    e->sink.reply_end(e->sink.ctx);
    return generated;
}

/* Prefills `n` tokens already in e->ids, streams the reply and closes it. */
static void assistant_turn(Engine *e, uint32_t n, Calls *calls, const char *prefix, uint32_t prefix_len) {
    double t0 = now_seconds(), t1;
    if (model_prefill(e->model, e->ids, n, e->pos, 1) != SM_OK) return;
    remember(e, e->ids, n);
    if (sm_failed()) return;
    e->pos += n;
    t1 = now_seconds();
    e->stats.generated += reply(e, calls, prefix, prefix_len);
    if (sm_failed()) return;
    e->stats.prefill_seconds += t1 - t0;
    e->stats.decode_seconds += now_seconds() - t1;
    e->stats.prompt_tokens += n;
    n = tokenizer_chat_close(e->tok, e->ids);
    if (sm_failed()) return;
    if (model_prefill(e->model, e->ids, n, e->pos, 0) != SM_OK) return;
    remember(e, e->ids, n);
    if (sm_failed()) return;
    e->pos += n;
    close_turn(e);
}

/* Runs the captured calls and encodes their results as one user turn, as the
 * Qwen2.5 template does for consecutive tool messages. Returns its tokens. */
static uint32_t tool_results(Engine *e, const Calls *calls) {
    char response[RESPONSE_BYTES], name[TOOL_NAME_MAX], result[TOOL_RESULT_MAX];
    ToolClock now = e->fixed_clock ? *e->fixed_clock : tool_clock_now();
    size_t used = 0;
    if (sm_failed()) return 0;
    uint32_t k;
    if (e->model->c.gemma3) {
        int w = snprintf(response, sizeof(response), "%s", e->words);
        if (w < 0 || (size_t)w >= sizeof(response)) return sm_set(SM_ERR_STATE, "internal error: tool response overflow");
        used = (size_t)w;
    }
    for (k = 0; k < calls->count; ++k) {
        Notice n;
        int w;
        tool_run(calls->text[k], calls->truncated[k] ? 0 : calls->len[k], e->words, &now, name, result);
        n.len = 0;
        notice_put(&n, "[ferramenta] ");
        notice_name(&n, name);
        notice_put(&n, ": ");
        notice_call(&n, calls, k);
        notice_put(&n, " -> ");
        notice_put(&n, result);
        say(e, n.text);
        if (e->model->c.gemma3) {
            char summary[TOOL_RESULT_MAX];
            if (!tool_result_string(result, "resumo", summary, sizeof(summary)) &&
                !tool_result_string(result, "erro", summary, sizeof(summary)))
                snprintf(summary, sizeof(summary), "%s", result);
            w = snprintf(response + used, sizeof(response) - used,
                         "\n(Informação exata: %s Responda em português em uma frase curta.)", summary);
        } else {
            w = snprintf(response + used, sizeof(response) - used, "%s<tool_response>\n%s\n</tool_response>",
                         k ? "\n" : "", result);
        }
        if (w < 0 || (size_t)w >= sizeof(response) - used) return sm_set(SM_ERR_STATE, "internal error: tool response overflow");
        used += (size_t)w;
        ++e->stats.tool_calls;
    }
    if (calls->dropped) {
        char line[64];
        snprintf(line, sizeof(line), "(%u chamada(s) extra ignorada(s))", calls->dropped);
        say(e, line);
    }
    return tokenizer_chat_turn(e->tok, "user", (const unsigned char *)response, (uint32_t)used, 1, e->ids);
}

/* Tools are declared once, in the system prompt, but offered per message: the
 * sampler may produce a call only when the message is about dates or time. */
static void offer_tools(const Engine *e, int offered) {
    if (!e->tools) return;
    e->banned[e->tool_open] = (unsigned char)!offered;
    e->banned[e->tool_close] = (unsigned char)!offered;
}

/* Whether every captured call fits the user's message (tool_call_grounded);
 * reports those that do not. */
static int all_grounded(const Engine *e, const Calls *calls) {
    uint32_t k;
    int grounded = 1;
    for (k = 0; k < calls->count; ++k) {
        Notice n;
        if (!calls->truncated[k] && tool_call_grounded(calls->text[k], calls->len[k], e->words)) continue;
        n.len = 0;
        notice_put(&n, "(chamada de ferramenta descartada: ");
        notice_call(&n, calls, k);
        notice_put(&n, ")");
        say(e, n.text);
        grounded = 0;
    }
    return grounded;
}

static int fits_at(const Engine *e, uint32_t pos, uint32_t n) {
    uint64_t need = (uint64_t)pos + n + e->max_reply + CLOSE_RESERVE;
    return need <= e->model->context;
}

/* Drop whole turns that end at or before e->anchor until n tokens fit, then
 * replay what remains. The system prompt's KV is left in place. */
static void replay(Engine *e) {
    double t0 = now_seconds();
    e->pos = e->system_len;
    if (e->hist_len) {
        /* On failure pos stays at system_len with the history kept: the
         * caller sees the error and engine_send rolls everything back. */
        if (model_prefill(e->model, e->hist, e->hist_len, e->pos, 0) != SM_OK) return;
        e->pos += e->hist_len;
    }
    e->stats.prefill_seconds += now_seconds() - t0;
    e->stats.replay_seconds += now_seconds() - t0;
    e->stats.prompt_tokens += e->hist_len;
}

static int ensure_room(Engine *e, uint32_t n) {
    uint32_t drop = 0, skip = 0;
    if (e->pos != e->system_len + e->hist_len) {
        sm_set(SM_ERR_STATE, "internal error: history and KV diverged");
        return 0;
    }
    if (fits_at(e, e->pos, n)) return 1;
    if (e->anchor > e->hist_len) {
        sm_set(SM_ERR_STATE, "internal error: anchor past the history");
        return 0;
    }
    while (drop < e->nturns && skip + e->turns[drop] <= e->anchor &&
           !fits_at(e, e->system_len + (e->hist_len - skip), n)) {
        skip += e->turns[drop++];
    }
    if (!fits_at(e, e->system_len + (e->hist_len - skip), n)) return 0;
    if (!drop) return 1;
    memmove(e->hist, e->hist + skip, (e->hist_len - skip) * sizeof(uint32_t));
    memmove(e->turns, e->turns + drop, (e->nturns - drop) * sizeof(uint32_t));
    e->hist_len -= skip;
    e->nturns -= drop;
    e->anchor -= skip;
    replay(e);
    if (sm_failed()) return 0;
    say(e, "(contexto cheio: mensagens antigas saíram da conversa)");
    return 1;
}

/* The message clearly needs one tool (tools_forced_choice) but the model
 * picked another: the runtime writes <tool_call> and the call up to the
 * argument, and the model only writes the argument. Returns 0 when there is
 * no forced choice or no room for it. */
static int forced_reply(Engine *e, Calls *calls, uint32_t len) {
    char prefix[CALL_BYTES];
    const char *tool = chosen_tool(e);
    Notice note;
    uint32_t n, plen;
    if (!tool || !(plen = (uint32_t)tools_call_prefix(tool, prefix, sizeof(prefix)))) return 0;
    n = tokenizer_chat_turn(e->tok, "user", (const unsigned char *)e->message, len, 1, e->ids);
    if (sm_failed()) return 0;
    e->ids[n++] = e->tool_open;
    n += tokenizer_encode(e->tok, (const unsigned char *)prefix, plen, e->ids + n, 0, NULL);
    if (sm_failed() || !ensure_room(e, n)) return 0;
    note.len = 0;
    notice_put(&note, "(chamada refeita com ");
    notice_name(&note, tool);
    notice_put(&note, ")");
    say(e, note.text);
    offer_tools(e, 1);
    assistant_turn(e, n, calls, prefix, plen);
    return 1;
}

/* A reply stopped inside a tool call leaves the history without this message;
 * one stopped in plain text stays as far as it got. */
static void drop_stopped_call(Engine *e, Calls *calls) {
    if (!calls->count) return;
    calls->count = 0;
    trim_hist(e, e->anchor);
    say(e, "(resposta interrompida durante uma ferramenta: a mensagem saiu da conversa)");
}

/* The first reply to a user message. If any call in it does not fit the
 * message, the whole reply is rolled back to the anchor (the history never
 * holds a call without its result). Then, when the message clearly needs one
 * tool, that call is opened for the model; otherwise, or if that call does not
 * fit either, the model answers again with the tools banned. */
static void first_reply(Engine *e, Calls *calls, uint32_t len) {
    const unsigned char *text = (const unsigned char *)e->message;
    uint32_t n = tokenizer_chat_turn(e->tok, "user", text, len, 1, e->ids);
    if (sm_failed()) return;
    offer_tools(e, e->tools && tools_relevant(e->words));
    assistant_turn(e, n, calls, NULL, 0);
    if (sm_failed()) return;
    if (e->stopped) {
        drop_stopped_call(e, calls);
        return;
    }
    if (calls->count ? all_grounded(e, calls) : (!e->tools || !chosen_tool(e))) return;
    trim_hist(e, e->anchor);
    if (sm_failed()) return;
    if (forced_reply(e, calls, len)) {
        if (sm_failed()) return;
        if (e->stopped) {
            drop_stopped_call(e, calls);
            return;
        }
        if (calls->count && all_grounded(e, calls)) return;
        trim_hist(e, e->anchor);
    }
    /* forced_reply's 0 may carry an error; the tokenizer below would clear it. */
    if (sm_failed()) return;
    offer_tools(e, 0);
    n = tokenizer_chat_turn(e->tok, "user", text, len, 1, e->ids);
    if (sm_failed()) return;
    assistant_turn(e, n, calls, NULL, 0);
}

/* One tool round: run the calls, then the model answers with the tools banned
 * (a 0.5B model chains calls badly). Returns 0 when the results do not fit. */
static int tool_round(Engine *e, Calls *calls) {
    uint32_t n;
    if (!calls->count) return 1;
    if (e->model->c.gemma3) trim_hist(e, e->anchor);
    n = tool_results(e, calls);
    if (sm_failed() || !ensure_room(e, n)) return 0;
    offer_tools(e, 0);
    assistant_turn(e, n, calls, NULL, 0);
    return 1;
}

/* One user message: the reply and its tool round. A tool result that still
 * does not fit after the older turns are dropped leaves the history without
 * that attempt. */
static void answer(Engine *e, uint32_t len) {
    Calls calls;
    /* reply() fills it, but a prefill that fails returns before reply(). */
    memset(&calls, 0, sizeof(calls));
    first_reply(e, &calls, len);
    if (sm_failed() || e->stopped || tool_round(e, &calls)) return;
    if (sm_failed()) return;
    trim_hist(e, e->anchor);
    say(e, "(o resultado da ferramenta não cabe no contexto; aumente --context)");
}

const char *engine_default_system(const Tokenizer *tok) {
    return tokenizer_is_phi(tok) ? CHAT_PHI_SYSTEM : CHAT_DEFAULT_SYSTEM;
}

const char *engine_tools_prompt(Tokenizer *tok, const char *system, uint32_t context, uint32_t *ids,
                                uint32_t *tool_open, uint32_t *tool_close, uint32_t *needed, Memory *mem) {
    size_t cap = strlen(system) + TOOLS_PROMPT_BYTES;
    char *text;
    uint32_t n;
    *needed = 0;
    if (!tokenizer_tool_markers(tok, tool_open, tool_close)) return NULL;
    text = (char *)mem_alloc(mem, cap, 1);
    if (!text) return NULL;
    if (!tools_system_prompt(system, text, cap)) {
        sm_set(SM_ERR_STATE, "internal error: tool declarations do not fit");
        return NULL;
    }
    n = tokenizer_chat_turn(tok, "system", (const unsigned char *)text, (uint32_t)strlen(text), 0, ids);
    if (sm_failed()) return NULL;
    if (n > context / 2) {
        *needed = 2 * n;
        return NULL;
    }
    return text;
}

/* Bump when a stored system-prompt prefix would no longer match a fresh prefill.
 * smkv2: the model enters the key by engine_checkpoint_id. */
#define SYSTEM_KV_EPOCH "smkv2"
#define CACHE_PATH 4096u

static void hash_u32(Sha256 *s, uint32_t x) {
    unsigned char b[4];
    b[0] = (unsigned char)x;
    b[1] = (unsigned char)(x >> 8);
    b[2] = (unsigned char)(x >> 16);
    b[3] = (unsigned char)(x >> 24);
    sha256_update(s, b, 4);
}

static void hash_mem(Sha256 *s, const void *p, size_t n) { sha256_update(s, p, n); }

static void to_hex(const unsigned char d[32], char out[65]) {
    static const char h[] = "0123456789abcdef";
    uint32_t i;
    for (i = 0; i < 32; ++i) {
        out[2 * i] = h[d[i] >> 4];
        out[2 * i + 1] = h[d[i] & 15];
    }
    out[64] = 0;
}

static int write_u32(FILE *f, uint32_t x) {
    unsigned char b[4] = {(unsigned char)x, (unsigned char)(x >> 8), (unsigned char)(x >> 16), (unsigned char)(x >> 24)};
    return fwrite(b, 1, 4, f) == 4;
}

static unsigned char *put_u32(unsigned char *p, uint32_t x) {
    p[0] = (unsigned char)x;
    p[1] = (unsigned char)(x >> 8);
    p[2] = (unsigned char)(x >> 16);
    p[3] = (unsigned char)(x >> 24);
    return p + 4;
}

/* Where a processed system prompt is read from: a cache file, or bytes the
 * caller kept (Engine.system_kv). */
typedef struct KvSource {
    FILE *f;
    const unsigned char *p;
    size_t left;
} KvSource;

static int kv_read(KvSource *src, void *dst, size_t n) {
    if (src->f) return fread(dst, 1, n, src->f) == n;
    if (n > src->left) return 0;
    memcpy(dst, src->p, n);
    src->p += n;
    src->left -= n;
    return 1;
}

static int kv_read_u32(KvSource *src, uint32_t *x) {
    unsigned char b[4];
    if (!kv_read(src, b, 4)) return 0;
    *x = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    return 1;
}

/* The automatic cache's directory and what may be done in it: USER_CACHE_OFF
 * when the cache is off or the directory cannot be created. A directory only
 * read is not created, and may not exist. WebAssembly has no environment in
 * the browser host: calling getenv would pull WASI's environ init, which exits
 * if environ_sizes_get is missing. */
static UserCache kv_directory(const Engine *e, char *buf, size_t cap) {
#if defined(__wasm__)
    (void)e;
    (void)buf;
    (void)cap;
    return USER_CACHE_OFF;
#else
    const char *env = getenv("SMOLMOE_KV_CACHE");
    size_t n;
    if (env && env[0] == '0' && !env[1]) return USER_CACHE_OFF;
    if (env && env[0]) {
        if (strlen(env) + 1 > cap) return USER_CACHE_OFF;
        memcpy(buf, env, strlen(env) + 1);
        return ensure_directory(buf) ? USER_CACHE_WRITE : USER_CACHE_OFF;
    }
    if (e->user_cache == USER_CACHE_OFF || !user_cache_dir(buf, cap)) return USER_CACHE_OFF;
    n = strlen(buf);
    if (n + 9 >= cap) return USER_CACHE_OFF;
    memcpy(buf + n, "/smolmoe", 9);
    if (e->user_cache == USER_CACHE_READ) return USER_CACHE_READ;
    return ensure_directory(buf) ? USER_CACHE_WRITE : USER_CACHE_OFF;
#endif
}

/* Above this a file's pages are let go once hashed, as the payload check
 * does (modelfile.c), so the identity of a 34 GB mixture of experts does not
 * fill the working set with experts the forward pass may never use. */
#define ID_RELEASE_ABOVE ((uint64_t)8 << 30)

typedef struct IdTask {
    const unsigned char *bytes;
    uint64_t n;
    uint32_t blocks;
    unsigned char *digests; /* 32 bytes per block */
} IdTask;

static void id_block(const IdTask *t, uint32_t b, unsigned char digest[32]) {
    uint64_t at = (uint64_t)b * ENGINE_ID_BLOCK;
    size_t len = (size_t)(t->n - at < ENGINE_ID_BLOCK ? t->n - at : ENGINE_ID_BLOCK);
    Sha256 one;
    if (t->n >= ID_RELEASE_ABOVE) prefetch_range(t->bytes + at, len);
    sha256_init(&one);
    sha256_update(&one, t->bytes + at, len);
    sha256_final(&one, digest);
    if (t->n >= ID_RELEASE_ABOVE) release_range(t->bytes + at, len);
}

static void id_task(void *ctx, uint32_t index, uint32_t count) {
    IdTask *t = (IdTask *)ctx;
    uint32_t b, begin, end;
    split_range(t->blocks, index, count, &begin, &end);
    for (b = begin; b < end; ++b) id_block(t, b, t->digests + (size_t)b * 32);
}

void engine_checkpoint_id(const unsigned char *bytes, uint64_t n, Pool *pool, unsigned char id[32]) {
    IdTask t;
    Sha256 all;
    unsigned char digest[32];
    uint32_t b;
    t.bytes = bytes;
    t.n = n;
    t.blocks = (uint32_t)((n + ENGINE_ID_BLOCK - 1) / ENGINE_ID_BLOCK);
    t.digests = pool && pool_threads(pool) > 1 && t.blocks > 1 ? (unsigned char *)malloc((size_t)t.blocks * 32) : NULL;
    sha256_init(&all);
    if (t.digests) {
        /* The blocks are independent: each thread hashes its share, and the
         * digests are joined in file order, so the identity is the same. */
        pool_run(pool, id_task, &t);
        sha256_update(&all, t.digests, (size_t)t.blocks * 32);
        free(t.digests);
    } else {
        for (b = 0; b < t.blocks; ++b) {
            id_block(&t, b, digest);
            sha256_update(&all, digest, 32);
        }
    }
    sha256_final(&all, id);
}

/* The memo of a model file's identity: "id-" and the hex of its name, the
 * SHA-256 of the file's stamp, the checkpoint's size and its first and last
 * ID_EDGE bytes (a bundle maps the program, so the edges tell apart two
 * checkpoints of one file). It holds the magic, the name and the identity. */
static const unsigned char ID_MAGIC[8] = {'S', 'M', 'I', 'D', '0', '1', 0, 1};
#define ID_EDGE ((uint64_t)64 << 10)
#define ID_MEMO_BYTES (8u + 32u + 32u)

/* What may be done with the memo at path; USER_CACHE_OFF: there is none. */
static UserCache identity_memo_path(const Engine *e, char *path, size_t cap, unsigned char name[32]) {
    const Model *m = e->model;
    const uint64_t *stamp = e->checkpoint_stamp;
    uint64_t edge = m->checkpoint_bytes < ID_EDGE ? m->checkpoint_bytes : ID_EDGE;
    char dir[CACHE_PATH], hex[65];
    Sha256 s;
    uint32_t i;
    int npath;
    UserCache use;
    if (!stamp || !(stamp[0] | stamp[1] | stamp[2] | stamp[3])) return USER_CACHE_OFF;
    use = kv_directory(e, dir, sizeof(dir));
    if (use == USER_CACHE_OFF) return USER_CACHE_OFF;
    sha256_init(&s);
    sha256_update(&s, ID_MAGIC, sizeof(ID_MAGIC));
    for (i = 0; i < 4; ++i) hash_mem(&s, &stamp[i], sizeof(stamp[i]));
    hash_mem(&s, &m->checkpoint_bytes, sizeof(m->checkpoint_bytes));
    sha256_update(&s, m->checkpoint, (size_t)edge);
    sha256_update(&s, m->checkpoint + (m->checkpoint_bytes - edge), (size_t)edge);
    sha256_final(&s, name);
    to_hex(name, hex);
    npath = snprintf(path, cap, "%s/id-%s", dir, hex);
    return npath > 0 && (size_t)npath < cap ? use : USER_CACHE_OFF;
}

static int read_identity_memo(const char *path, const unsigned char name[32], unsigned char id[32]) {
    unsigned char buf[ID_MEMO_BYTES + 1];
    FILE *f = open_file(path, "rb");
    size_t got;
    if (!f) return 0;
    got = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (got != ID_MEMO_BYTES || memcmp(buf, ID_MAGIC, 8) || memcmp(buf + 8, name, 32)) return 0;
    memcpy(id, buf + 40, 32);
    return 1;
}

static void write_identity_memo(const char *path, const unsigned char name[32], const unsigned char id[32]) {
    char tmp[CACHE_PATH];
    FILE *f;
    int npath = snprintf(tmp, sizeof(tmp), "%s.%u.tmp", path, process_id()), wrote;
    if (npath < 0 || npath >= (int)sizeof(tmp) || !(f = open_file(tmp, "wb"))) return;
    wrote = fwrite(ID_MAGIC, 1, 8, f) == 8 && fwrite(name, 1, 32, f) == 32 && fwrite(id, 1, 32, f) == 32;
    if (fclose(f) || !wrote || !replace_file(tmp, path)) remove(tmp);
}

/* The model file's identity: the caller's (checkpoint_id), else the memo kept
 * under the file's stamp, else the hash of the whole file, then kept where
 * the cache is written. Without hash_file that last one is not worked out: 0
 * when the identity is not known yet. */
static int model_identity(const Engine *e, int hash_file, unsigned char id[32]) {
    const Model *m = e->model;
    char path[CACHE_PATH];
    unsigned char name[32];
    UserCache memo;
    if (e->checkpoint_id) {
        memcpy(id, e->checkpoint_id, 32);
        return 1;
    }
    memo = identity_memo_path(e, path, sizeof(path), name);
    if (memo != USER_CACHE_OFF && read_identity_memo(path, name, id)) return 1;
    if (!hash_file) return 0;
    engine_checkpoint_id(m->checkpoint, m->checkpoint_bytes, m->pool, id);
    if (memo == USER_CACHE_WRITE) write_identity_memo(path, name, id);
    return 1;
}

static int system_kv_key(const Engine *e, const uint32_t *ids, uint32_t n, int hash_file, unsigned char out[32]) {
    const Config *c = &e->model->c;
    const Model *m = e->model;
    Sha256 s;
    unsigned char dtype = (unsigned char)m->kv_f16, id[32];
    uint32_t i;
    if (!m->checkpoint || m->checkpoint_bytes > SIZE_MAX || !model_identity(e, hash_file, id)) return 0;
    sha256_init(&s);
    sha256_update(&s, SYSTEM_KV_EPOCH, sizeof(SYSTEM_KV_EPOCH) - 1);
    sha256_update(&s, SMOLMOE_VERSION, strlen(SMOLMOE_VERSION));
    sha256_update(&s, &dtype, 1);
    hash_u32(&s, c->dim);
    hash_u32(&s, c->hidden);
    hash_u32(&s, c->layers);
    hash_u32(&s, c->heads);
    hash_u32(&s, c->kv_heads);
    hash_u32(&s, c->experts);
    hash_u32(&s, c->top_k);
    hash_u32(&s, c->vocab);
    hash_u32(&s, c->shared);
    hash_u32(&s, c->qkv_bias);
    hash_u32(&s, c->gemma3);
    if (c->router_softmax) hash_u32(&s, c->qk_norm * 2 + c->router_softmax); /* only softmax routing: older hashes stay */
    hash_u32(&s, c->head_dim);
    hash_u32(&s, c->rotary_dim);
    hash_u32(&s, c->sliding_window);
    hash_mem(&s, &c->eps, sizeof(c->eps));
    hash_mem(&s, &c->theta, sizeof(c->theta));
    hash_mem(&s, &c->local_theta, sizeof(c->local_theta));
    hash_mem(&s, &c->rope_factor, sizeof(c->rope_factor));
    hash_u32(&s, c->llama3_rope);
    hash_u32(&s, c->llama3_original);
    hash_mem(&s, &c->llama3_factor, sizeof(c->llama3_factor));
    hash_mem(&s, &c->llama3_low, sizeof(c->llama3_low));
    hash_mem(&s, &c->llama3_high, sizeof(c->llama3_high));
    {
        unsigned char fast = (unsigned char)kernels_fast();
        sha256_update(&s, &fast, 1);
    }
    hash_u32(&s, n);
    for (i = 0; i < n; ++i) hash_u32(&s, ids[i]);
    sha256_update(&s, id, 32);
    sha256_final(&s, out);
    return 1;
}

static void hash_prefix(Model *m, uint32_t ntok, Sha256 *s) {
    uint32_t layer;
    size_t bytes = mul_size(mul_size(ntok, m->kv_dim), m->kv_f16 ? 2u : 4u);
    for (layer = 0; layer < m->c.layers; ++layer) {
        sha256_update(s, model_kv_layer(m, layer, 0), bytes);
        sha256_update(s, model_kv_layer(m, layer, 1), bytes);
    }
}

/* SMKVC2: the magic, the key the record was made for (system_kv_key), the
 * dimensions, each layer's keys and values, and the SHA-256 of that KV.
 * SMKVC1 records had no key, so any same-sized record passed. */
static const unsigned char KV_MAGIC[8] = {'S', 'M', 'K', 'V', 'C', '2', 0, 1};
#define KV_HEADER_BYTES (8u + 32u + 16u)

static int kv_at_end(KvSource *src) { return src->f ? fgetc(src->f) == EOF : src->left == 0; }

/* Loads positions [0, n) when the record is this key's and intact, to the
 * last byte. A short, foreign or corrupt record leaves those positions dirty;
 * the caller prefills them. Returns 1 on a hit. */
static int read_system_kv(Engine *e, KvSource *src, uint32_t n, const unsigned char key[32]) {
    Model *m = e->model;
    unsigned char got[32], expect[32], magic[8], stamped[32];
    uint32_t kn, layers, kv_dim, elem, layer;
    size_t bytes;
    Sha256 s;
    if (!kv_read(src, magic, 8) || memcmp(magic, KV_MAGIC, 8) || !kv_read(src, stamped, 32) ||
        memcmp(stamped, key, 32) || !kv_read_u32(src, &kn) || !kv_read_u32(src, &layers) ||
        !kv_read_u32(src, &kv_dim) || !kv_read_u32(src, &elem))
        return 0;
    if (kn != n || layers != m->c.layers || kv_dim != m->kv_dim || elem != (m->kv_f16 ? 2u : 4u)) return 0;
    bytes = mul_size(mul_size(n, m->kv_dim), elem);
    for (layer = 0; layer < layers; ++layer) {
        if (!kv_read(src, model_kv_layer(m, layer, 0), bytes) || !kv_read(src, model_kv_layer(m, layer, 1), bytes))
            return 0;
    }
    if (!kv_read(src, got, 32) || !kv_at_end(src)) return 0;
    sha256_init(&s);
    hash_prefix(m, n, &s);
    sha256_final(&s, expect);
    return memcmp(got, expect, 32) == 0;
}

static int load_system_kv(Engine *e, const char *path, uint32_t n, const unsigned char key[32]) {
    KvSource src;
    int ok;
    memset(&src, 0, sizeof(src));
    src.f = open_file(path, "rb");
    if (!src.f) return 0;
    ok = read_system_kv(e, &src, n, key);
    fclose(src.f);
    return ok;
}

static uint32_t system_tokens(Engine *e);

/* The system prompt's key, worked out once per engine and kept. ids[0..n) is
 * the prompt; hash_file: hash the whole model file if its identity is not
 * known yet (model_identity), else there is no key for now. */
static int known_key(Engine *e, const uint32_t *ids, uint32_t n, int hash_file) {
    if (!e->system_keyed) e->system_keyed = system_kv_key(e, ids, n, hash_file, e->system_key);
    return e->system_keyed;
}

/* The key the export stamps, once engine_start processed the prompt. */
static int export_key(Engine *e) {
    uint32_t n;
    if (e->system_keyed) return 1;
    n = system_tokens(e);
    return !sm_failed() && n == e->system_len && known_key(e, e->ids, n, 1);
}

size_t engine_export_system_kv(Engine *e, unsigned char *out, size_t cap) {
    if (e->model->kimi) return 0;
    Model *m = e->model;
    uint32_t n = e->system_len, layer, elem = m->kv_f16 ? 2u : 4u;
    size_t bytes = mul_size(mul_size(n, m->kv_dim), elem);
    size_t size = add_size(add_size(KV_HEADER_BYTES, mul_size(mul_size(bytes, 2), m->c.layers)), 32);
    unsigned char *p = out;
    Sha256 s;
    if (sm_failed() || !export_key(e)) return 0;
    if (!out || cap < size) return size;
    memcpy(p, KV_MAGIC, 8);
    memcpy(p + 8, e->system_key, 32);
    p = put_u32(p + 40, n);
    p = put_u32(p, m->c.layers);
    p = put_u32(p, m->kv_dim);
    p = put_u32(p, elem);
    for (layer = 0; layer < m->c.layers; ++layer) {
        memcpy(p, model_kv_layer(m, layer, 0), bytes);
        memcpy(p + bytes, model_kv_layer(m, layer, 1), bytes);
        p += 2 * bytes;
    }
    sha256_init(&s);
    hash_prefix(m, n, &s);
    sha256_final(&s, p);
    return size;
}

static void save_system_kv(Engine *e, const char *dir, const unsigned char key[32], uint32_t n) {
    Model *m = e->model;
    char final_path[CACHE_PATH], tmp[CACHE_PATH], hex[65];
    unsigned char digest[32];
    uint32_t layer;
    size_t bytes;
    Sha256 s;
    FILE *f;
    int wrote, npath;
    to_hex(key, hex);
    npath = snprintf(final_path, sizeof(final_path), "%s/%s", dir, hex);
    if (npath < 0 || npath >= (int)sizeof(final_path)) return;
    npath = snprintf(tmp, sizeof(tmp), "%s.%u.tmp", final_path, process_id());
    if (npath < 0 || npath >= (int)sizeof(tmp)) return;
    f = open_file(tmp, "wb");
    if (!f) return;
    bytes = mul_size(mul_size(n, m->kv_dim), m->kv_f16 ? 2u : 4u);
    wrote = fwrite(KV_MAGIC, 1, 8, f) == 8 && fwrite(key, 1, 32, f) == 32 && write_u32(f, n) && write_u32(f, m->c.layers) && write_u32(f, m->kv_dim) &&
            write_u32(f, m->kv_f16 ? 2u : 4u);
    for (layer = 0; wrote && layer < m->c.layers; ++layer)
        wrote = fwrite(model_kv_layer(m, layer, 0), 1, bytes, f) == bytes &&
                fwrite(model_kv_layer(m, layer, 1), 1, bytes, f) == bytes;
    sha256_init(&s);
    hash_prefix(m, n, &s);
    sha256_final(&s, digest);
    wrote = wrote && fwrite(digest, 1, 32, f) == 32;
    if (fclose(f) || !wrote) {
        remove(tmp);
        return;
    }
    if (!replace_file(tmp, final_path)) remove(tmp);
}

/* The system prompt's prefill, batch by batch when someone watches its
 * progress: the same forward passes as one model_prefill call. */
static sm_status prefill_system(Engine *e, uint32_t n) {
    uint32_t done = 0, step = e->model->batch;
    if (!e->sink.progress) return model_prefill(e->model, e->ids, n, 0, 0);
    e->sink.progress(e->sink.ctx, 0, n);
    while (done < n) {
        uint32_t chunk = n - done < step ? n - done : step;
        sm_status st = model_prefill(e->model, e->ids + done, chunk, done, 0);
        if (st != SM_OK) return st;
        done += chunk;
        e->sink.progress(e->sink.ctx, done, n);
    }
    return SM_OK;
}

/* The automatic cache of the system prompt's KV: the copy the caller kept
 * (Engine.system_kv), else the directory SMOLMOE_KV_CACHE names, else the user
 * cache directory as far as Engine.user_cache allows, keyed by the model, the
 * prompt and this build. */
static void auto_system_kv(Engine *e, uint32_t n) {
    char dir[CACHE_PATH];
    unsigned char *key = e->system_key;
    UserCache use = kv_directory(e, dir, sizeof(dir));
    int keyed;
    double t0;
    /* The key may take hashing the whole model file: only for a record that
     * will be written, or one the caller kept. */
    if (use != USER_CACHE_OFF || e->system_kv || e->checkpoint_id) {
        double k0 = now_seconds();
        known_key(e, e->ids, n, use == USER_CACHE_WRITE || e->system_kv != NULL);
        e->stats.key_seconds = now_seconds() - k0;
    }
    if (e->system_kv && e->system_keyed) {
        KvSource src;
        memset(&src, 0, sizeof(src));
        src.p = e->system_kv;
        src.left = e->system_kv_len;
        if (read_system_kv(e, &src, n, key)) {
            e->stats.system_kv = 2;
            return;
        }
    }
    keyed = use != USER_CACHE_OFF && e->system_keyed;
    if (keyed) {
        char path[CACHE_PATH], hex[65];
        int npath;
        to_hex(key, hex);
        npath = snprintf(path, sizeof(path), "%s/%s", dir, hex);
        if (npath > 0 && npath < (int)sizeof(path) && load_system_kv(e, path, n, key)) e->stats.system_kv = 2;
    }
    if (e->stats.system_kv == 2) return;
    t0 = now_seconds();
    if (prefill_system(e, n) != SM_OK) return;
    e->stats.prefill_seconds = now_seconds() - t0;
    e->stats.prompt_tokens = n;
    if (keyed) {
        e->stats.system_kv = 1;
        if (use == USER_CACHE_WRITE) save_system_kv(e, dir, key, n);
    }
}

/* --prefix-cache FILE: the file the caller named, checked by the logits of
 * the last prefix position at every start (prefixcache.h). It replaces the
 * automatic cache for this chat. */
static void named_prefix_cache(Engine *e, uint32_t n) {
    double t0 = now_seconds();
    e->stats.prefix_cache = (int)prefix_cache_prefill(e->model, e->ids, n, e->prefix_cache);
    if (sm_failed()) return;
    e->stats.prefill_seconds = now_seconds() - t0;
    e->stats.prompt_tokens = n;
    if (e->sink.notice && e->stats.prefix_cache == PREFIX_CACHE_REBUILT)
        say(e, "(o cache do prompt de sistema não conferiu com este modelo e prompt: refeito)");
    if (e->sink.notice && e->stats.prefix_cache == PREFIX_CACHE_UNWRITABLE)
        say(e, "(não consegui gravar o cache do prompt de sistema; o chat segue sem ele)");
}

/* The system prompt's tokens, into e->ids (for Gemma 3, without the tools section). */
static uint32_t system_tokens(Engine *e) {
    const char *tools_hdr = e->model->c.gemma3 ? strstr(e->system, "\n\n# Tools") : NULL;
    uint32_t sys_len = tools_hdr ? (uint32_t)(tools_hdr - e->system) : (uint32_t)strlen(e->system);
    return tokenizer_chat_turn(e->tok, "system", (const unsigned char *)e->system, sys_len, 0, e->ids);
}

int engine_system_kv_key(Engine *e, unsigned char key[32]) {
    uint32_t n = e->system_keyed ? 0 : system_tokens(e);
    if (sm_failed() || !known_key(e, e->ids, n, 1)) return 0;
    memcpy(key, e->system_key, 32);
    return 1;
}

static void engine_start_body(Engine *e) {
    if (e->model->kimi) sm_fail(SM_ERR_FORMAT, "Kimi K3 0.40B has no chat template");
    uint32_t n = system_tokens(e);
    if (!e->mem) sm_fail(SM_ERR_STATE, "internal error: engine has no heap");
    memset(&e->stats, 0, sizeof(e->stats));
    if (sm_failed()) return;
    if (!e->hist) {
        e->hist_cap = e->model->context;
        e->hist = (uint32_t *)mem_alloc(e->mem, e->hist_cap, sizeof(uint32_t));
        e->turns = (uint32_t *)mem_alloc(e->mem, e->hist_cap, sizeof(uint32_t));
        if (sm_failed()) return;
    }
    e->hist_len = e->nturns = e->anchor = 0;
    if (n + CLOSE_RESERVE + 16 > e->model->context) sm_fail(SM_ERR_RANGE, "the system prompt does not fit in --context");
    {
        double s0 = now_seconds();
        if (e->prefix_cache) named_prefix_cache(e, n);
        else auto_system_kv(e, n);
        e->stats.system_seconds = now_seconds() - s0;
    }
    if (sm_failed()) return;
    e->system_len = e->pos = n;
    e->message = e->words = NULL;
}

typedef struct EngineStartArgs {
    Engine *e;
} EngineStartArgs;

static void engine_start_protected(void *ctx) { engine_start_body(((EngineStartArgs *)ctx)->e); }

sm_status engine_start(Engine *e) {
    EngineStartArgs a;
    a.e = e;
    return sm_protect(engine_start_protected, &a);
}

static int engine_send_body(Engine *e, const char *text, uint32_t len, uint32_t prefix_len) {
    uint32_t n;
    e->sent_at = now_seconds();
    n = tokenizer_chat_turn(e->tok, "user", (const unsigned char *)text, len, 1, e->ids);
    e->stopped = e->cut = 0;
    /* Anything already committed may leave; the message about to be added may not. */
    e->anchor = e->hist_len;
    if (!ensure_room(e, n)) {
        if (!sm_failed()) say(e, "(mensagem longa demais para o contexto; aumente --context)");
        return 0;
    }
    e->message = text;
    e->words = text + prefix_len;
    answer(e, len);
    e->message = e->words = NULL;
    ++e->stats.turns;
    return 1;
}

typedef struct EngineSendArgs {
    Engine *e;
    const char *text;
    uint32_t len, prefix_len;
    int rc;
} EngineSendArgs;

static void engine_send_protected(void *ctx) {
    EngineSendArgs *a = (EngineSendArgs *)ctx;
    a->rc = engine_send_body(a->e, a->text, a->len, a->prefix_len);
}

int engine_send(Engine *e, const char *text, uint32_t len) { return engine_send_prefixed(e, text, len, 0); }

int engine_send_prefixed(Engine *e, const char *text, uint32_t len, uint32_t prefix_len) {
    EngineSendArgs a;
    sm_status st;
    a.e = e;
    a.text = text;
    a.len = len;
    a.prefix_len = prefix_len;
    a.rc = -1;
    st = sm_protect(engine_send_protected, &a);
    e->pasted = 0; /* holds for one message, whatever the outcome */
    if (st != SM_OK) {
        /* Back to the system prompt, history and KV position together, as
         * engine.h promises; the reply-time ban on EOS goes with them. */
        engine_reset(e);
        e->banned[EOS_ID] = 0;
        e->message = e->words = NULL;
        e->stopped = 1;
        return -1;
    }
    return a.rc;
}

uint32_t engine_message_room(const Engine *e) {
    const uint64_t taken = (uint64_t)e->system_len + e->max_reply + CLOSE_RESERVE;
    return taken < e->model->context ? e->model->context - (uint32_t)taken : 0;
}

uint32_t engine_message_tokens(Engine *e, const char *text, uint32_t len) {
    return tokenizer_chat_turn(e->tok, "user", (const unsigned char *)text, len, 1, e->ids);
}

void engine_reset(Engine *e) {
    e->pos = e->system_len;
    e->hist_len = 0;
    e->nturns = 0;
    e->anchor = 0;
    e->stopped = 0;
}
