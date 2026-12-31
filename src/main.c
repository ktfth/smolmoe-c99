/* smolmoe command-line interface. */
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "book.h"
#include "bundle.h"
#include "chat.h"
#include "cmdcheck.h"
#include "config.h"
#include "json_mask.h"
#include "json_schema.h"
#include "kernels.h"
#include "manual.h"
#include "tldr.h"
#include "model.h"
#include "modelfile.h"
#include "output.h"
#include "platform.h"
#include "prefixcache.h"
#include "process.h"
#include "recipes.h"
#include "sampler.h"
#include "threadpool.h"
#include "tokenizer.h"
#include "tools.h"
#include "util.h"

#define DEFAULT_CONTEXT 2048u
#define DEFAULT_BATCH 32u
#define DEFAULT_TOKENS 64u
#define DEFAULT_CHAT_TOKENS 512u
#define MAX_BATCH 512u
#define MAX_THREADS 256u
#define PROMPT_BYTES_PER_TOKEN 4u
#define EXIT_JSON_INCOMPLETE 2

typedef struct Options {
    const char *model, *config, *tokenizer, *prompt, *prompt_file, *system;
    const char *stats, *trace, *token_ids, *prefix_cache;
    const char *asm_status;
    int asm_dot;
    const char *shell; /* --shell */
    const char *tools; /* --tools: the names on offer, or NULL for all */
    const char *check_commands; /* --check-commands: check a reply file and exit */
    const char *manuais; /* --manuais: the command manuals file (tldr.h), or NULL: SMOLMOE_MANUAIS, else none */
    TldrMode manuals_mode; /* --modo-manuais: preciso (default) or rapido; nothing to do with --fast */
    uint32_t tokens, context, memory_mib, seed, threads, batch, top_k;
    size_t memory_budget; /* optional ceiling for the model mapping plus tracked heap */
    float temperature, top_p;
    int scalar, fast, chat, hash_logits, tokenize_only, perplexity, interactive, tokens_given, no_tools, fixed_clock,
        profile;
    int kv_f16;
    const char *schema; /* --schema: the reply is an object of this file (json_schema.h); sets json */
    int json; /* --json: the reply is constrained to one JSON text */
    int shell_escape; /* "!comando" and "/rodar" run: 1 with --shell-escape; 0 (default) and -1 off; the last flag wins */
    int command_check; /* looking up the reply's commands: 0 on in a terminal, 1 also on piped input, -1 off */
    int book; /* the command book before chat messages: 0 on in the interactive chat, 1 also with --chat, -1 off */
    int memory_given; /* --memory-mib: otherwise the KV cache is added to the default budget */
    int manual; /* --manual: fixed read-only commands (manual.h), no model */
    int find_manual; /* --buscar-manual: print the manual's examples for --prompt and exit, no model */
    const char *not_for_find; /* the first argument --buscar-manual does not take, or NULL */
    ToolClock clock; /* --now */
} Options;

typedef struct Stats {
    double start, loaded, prefill_end, ended, first;
    double verify_start, verified, inited; /* the open, the payload check and the model's setup end here */
    double key, system, replay, first_visible; /* chat: ChatStats' parts of the time */
    uint32_t prompt_tokens, generated, processed, tool_calls;
    const char *prefix_cache; /* chat: PrefixCacheState name, or NULL */
    uint64_t logits_hash;
#if defined(SM_ASM_DOT) && defined(SM_HAVE_AVX2) && defined(SM_DOT_TEST)
    uint32_t prefill_calls[3];
#endif
    double nll;
    uint32_t nll_tokens;
    int system_kv;
    double *token_intervals; /* --profile, one shot: elapsed between emitted token steps */
    uint64_t mapped_file_bytes;
    int json_complete;      /* --json: the output is one complete JSON text */
    const char *stop_reason; /* --json: eos, token_limit or impossible */
    uint32_t json_mask_hits, json_mask_builds;
} Stats;

/* Where the weights (and possibly the embedded config/tokenizer) come from. */
typedef struct Source {
    MappedFile file;
    ModelFile mf;
    int present;
} Source;

/* ---- command line ------------------------------------------------------ */

static void usage(FILE *out) {
    fputs("smolmoe " SMOLMOE_VERSION " - CPU inference for SMOEQ8 checkpoints\n\n"
          "usage: smolmoe [--model] <FILE|DIR|qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin|deepseek|granite|kimi-k3|kimi-k3-q5|stories> [--prompt TEXT] [options]\n"
          "       qwen-pt.exe [--prompt TEXT] [options]     (self-contained bundle: no files needed)\n"
          "  Without a prompt, a chat model starts an interactive conversation.\n"
          "  --config/--tokenizer default to config.ini and tokenizer.qbp/.spb beside the model,\n"
          "  or to the copies embedded by smolmoe-bundle.\n\n"
          "input\n"
          "  --prompt-file FILE   raw UTF-8/byte prompt instead of --prompt\n"
          "  --chat               wrap the prompt in the model's single-turn chat template\n"
          "  --interactive, -i    multi-turn chat on stdin/stdout (default without a prompt)\n"
          "  --system TEXT        chat system message (default: Brazilian Portuguese)\n"
          "  --prefix-cache FILE  keep the processed system prompt in FILE: later chats skip its prefill\n"
          "                       (checked against this model and prompt at every start; rebuilt when stale)\n"
          "  --inspect-prefix-cache FILE   validate a named cache and print its metadata as JSON; use alone\n"
          "  --no-tools           chat without the built-in tools (date, days until a date, calc, convert, count)\n"
          "  --tools LIST         only these tools, comma-separated: data_atual,dias_ate,calcular,converter,contar\n"
          "  --now YYYY-MM-DDTHH:MM  fixed local time for the tools (default: the clock)\n"
          "  --shell NAME|PATH    the chat's shell (recipes, and \"!command\" with --shell-escape): pwsh, cmd, bash, sh...\n"
          "                       (default: the shell that started smolmoe, else the system's)\n"
          "  --shell-escape       let a typed \"!command\" and /rodar run in the shell (off by default)\n"
          "  --no-shell-escape    never run them (the default; the last of the two flags wins)\n"
          "  --no-command-check   do not look up the reply's commands on this machine (PowerShell or sh)\n"
          "  --command-check      also look them up when input is piped (off there by default)\n"
          "  --no-book            no command book examples before maintenance questions (PowerShell or bash)\n"
          "  --book               also put them before a --chat prompt (off there by default)\n"
          "  --manuais FILE       command manuals (make manuais) or guides (make manuais-pt-br manuais-rfc)\n"
          "                       for chat or Kimi continuation (default: SMOLMOE_MANUAIS, else none)\n", out);
    fputs("  --modo-manuais MODE  preciso (default): by name, then by task, with the closest examples; rapido: only the\n"
          "                       first command named, with one example (independent of --fast)\n"
          "generation\n"
          "  --tokens N           max new tokens (default 64; 512 per reply in chat)\n"
          "  --temperature X      0 = greedy (default), positive = sample\n"
          "  --top-k N            sample among the N most likely tokens (default 40, 0 = all)\n"
          "  --top-p X            nucleus sampling mass in (0,1] (default 0.95)\n"
          "  --seed N             nonzero sampling seed (default 1)\n"
          "  --json               constrain a one-shot reply to one JSON text; the stats report json_complete and\n"
          "                       stop_reason. Exit code 2: the output is not complete JSON\n"
          "  --schema FILE        constrain a one-shot reply to a flat JSON object with the given schema.\n"
          "                       Use type object, properties, additionalProperties false and optional required.\n"
          "                       Fields support string, integer, number, boolean, null and string enums\n", out);
    fputs("resources\n"
          "  --context N          KV cache positions (default min(config, 2048))\n"
          "  --threads N          worker threads (default: physical cores)\n"
          "  --batch N            prompt tokens per forward pass (default 32)\n"
          "  --memory-mib N       heap ceiling, excluding mapped weights (default 512 plus the KV cache of up to 2048 positions)\n"
          "  --memory-budget N    mapped model file plus tracked heap ceiling, bytes or suffix K/M/G (powers of 1024)\n"
          "  --kv-f16             store the KV cache in float16 (half the memory; opt-in, numerics change)\n"
          "  --scalar             disable SIMD kernels\n"
          "  --asm-dot[2]         experimental single-vector dots (2 unrolls Q5), see asm_dot in stats\n"
          "  --fast               lane-wise FMA dots; not bit-identical to the default\n"
          "diagnostics\n"
          "  --stats FILE         JSON statistics (always printed to stderr)\n"
          "  --trace FILE         exact hexadecimal logits of every processed token\n"
          "  --hash-logits        FNV-1a64 of every raw logit, reported in the stats\n"
          "  --profile            forward-pass time split by phase, reported in the stats\n"
          "  --token-ids FILE     prompt and generated token IDs, one per line\n"
          "  --perplexity         score the prompt (teacher-forced NLL, perplexity); no generation\n"
          "  --tokenize-only      encode and render the prompt; no weights needed\n"
          "  --manual             Manual mode, no weights: one fixed read-only command (kernel, system version,\n"
          "                       free disk space, size of each folder, processes by CPU or memory) per question,\n"
          "                       with its source; never runs it. With --prompt: one question; otherwise interactive\n"
          "  --buscar-manual      no weights: print the examples --manuais has for the --prompt question, with their\n"
          "                       source, and exit; runs nothing. Takes only --prompt, --manuais,\n"
          "                       --modo-manuais and --shell.\n"
          "                       Exit code 2: no page for the question; 1: bad usage or manuals file\n"
          "  --check-commands FILE  look up the commands in FILE (a reply) on this machine (--shell: which),\n"
          "                       as the chat does after each reply; no weights needed\n"
          "  --version, --help\n"
          "\n"
          "SMOLMOE_KV_CACHE=DIR makes the chat keep each system prompt's KV in DIR and reload it on\n"
          "the next launches; the first one with a model hashes the whole file to identify it. By\n"
          "default the chat only reuses what is already valid in the user cache directory and writes\n"
          "nothing there; SMOLMOE_KV_CACHE=0 ignores that too. --prefix-cache FILE keeps one prompt\n"
          "in a file you name, without the hash.\n", out);
}

static size_t parse_memory_budget(const char *text) {
    char *end;
    uintmax_t value, unit = 1;
    if (*text < '0' || *text > '9') die("--memory-budget expects a positive byte count or a K/M/G suffix");
    errno = 0;
    value = strtoumax(text, &end, 10);
    if (*end) {
        if (!strcmp(end, "K")) unit = UINTMAX_C(1024);
        else if (!strcmp(end, "M")) unit = UINTMAX_C(1048576);
        else if (!strcmp(end, "G")) unit = UINTMAX_C(1073741824);
        else die("--memory-budget uses bytes or one of the suffixes K, M and G");
    }
    if (errno == ERANGE || !value || value > SIZE_MAX / unit) die("--memory-budget is outside the addressable range");
    return (size_t)(value * unit);
}

static void parse_value(Options *o, const char *opt, const char *value) {
    if (!strcmp(opt, "--model")) o->model = value;
    else if (!strcmp(opt, "--config")) o->config = value;
    else if (!strcmp(opt, "--tokenizer")) o->tokenizer = value;
    else if (!strcmp(opt, "--prompt")) o->prompt = value;
    else if (!strcmp(opt, "--prompt-file")) o->prompt_file = value;
    else if (!strcmp(opt, "--manuais")) o->manuais = value;
    else if (!strcmp(opt, "--modo-manuais")) {
        if (!strcmp(value, "preciso")) o->manuals_mode = TLDR_PRECISE;
        else if (!strcmp(value, "rapido")) o->manuals_mode = TLDR_FAST;
        else die("--modo-manuais must be preciso or rapido, not %s", value);
    }
    else if (!strcmp(opt, "--system")) o->system = value;
    else if (!strcmp(opt, "--schema")) o->schema = value;
    else if (!strcmp(opt, "--stats")) o->stats = value;
    else if (!strcmp(opt, "--trace")) o->trace = value;
    else if (!strcmp(opt, "--prefix-cache")) o->prefix_cache = value;
    else if (!strcmp(opt, "--token-ids")) o->token_ids = value;
    else if (!strcmp(opt, "--shell")) o->shell = value;
    else if (!strcmp(opt, "--tools")) {
        if (!tools_select(value)) die("--tools takes names among data_atual,dias_ate,calcular,converter,contar");
        o->tools = value;
    }
    else if (!strcmp(opt, "--check-commands")) o->check_commands = value;
    else if (!strcmp(opt, "--now")) {
        if (!tool_clock_parse(value, &o->clock)) die("--now must be a local date and time as YYYY-MM-DDTHH:MM");
        o->fixed_clock = 1;
    }
    else if (!strcmp(opt, "--tokens")) {
        o->tokens = parse_u32(value, MAX_CONTEXT, "tokens");
        o->tokens_given = 1;
    } else if (!strcmp(opt, "--context")) o->context = parse_u32(value, MAX_CONTEXT, "context");
    else if (!strcmp(opt, "--memory-mib")) {
        o->memory_mib = parse_u32(value, 1048576, "memory-mib");
        o->memory_given = 1;
    }
    else if (!strcmp(opt, "--memory-budget")) o->memory_budget = parse_memory_budget(value);
    else if (!strcmp(opt, "--seed")) o->seed = parse_u32(value, UINT32_MAX, "seed");
    else if (!strcmp(opt, "--threads")) o->threads = parse_u32(value, MAX_THREADS, "threads");
    else if (!strcmp(opt, "--batch")) o->batch = parse_u32(value, MAX_BATCH, "batch");
    else if (!strcmp(opt, "--top-k")) o->top_k = parse_u32(value, UINT32_MAX, "top-k");
    else if (!strcmp(opt, "--top-p")) {
        double p = parse_real(value, "top-p");
        sm_check(sm_last_status());
        if (!(p > 0 && p <= 1)) die("top-p must be in (0, 1]");
        o->top_p = (float)p;
    } else if (!strcmp(opt, "--temperature")) {
        double t = parse_real(value, "temperature");
        sm_check(sm_last_status());
        if (t < 0 || t > 100 || (t > 0 && t < 1e-6)) die("temperature must be 0 or in [1e-6, 100]");
        o->temperature = (float)t;
    } else {
        die("unknown option: %s", opt);
    }
    sm_check(sm_last_status());
}

static int is_blank_text(const char *s) { return s[strspn(s, " \t\r\n")] == 0; }

/* The only arguments of --buscar-manual: any other names another mode, a model or a file to write, or would be ignored. */
static int find_manual_takes(const char *opt) {
    return !strcmp(opt, "--buscar-manual") || !strcmp(opt, "--prompt") || !strcmp(opt, "--manuais") ||
           !strcmp(opt, "--modo-manuais") || !strcmp(opt, "--shell");
}

static void parse_args(int argc, char **argv, Options *o) {
    int a;
    memset(o, 0, sizeof(*o));
    o->system = NULL; /* engine_default_system() once the tokenizer is loaded */
    o->tokens = DEFAULT_TOKENS;
    o->memory_mib = 512;
    o->seed = 1;
    o->batch = DEFAULT_BATCH;
    o->top_k = 40;
    o->top_p = 0.95f;
    for (a = 1; a < argc; ++a) {
        const char *opt = argv[a];
        if (!strcmp(opt, "--help") || !strcmp(opt, "-h")) { usage(stdout); exit(0); }
        if (!strcmp(opt, "--version")) { puts("smolmoe " SMOLMOE_VERSION); exit(0); }
        if (!o->not_for_find && !find_manual_takes(opt)) o->not_for_find = opt;
        if (!strcmp(opt, "--buscar-manual")) { o->find_manual = 1; continue; }
        if (!strcmp(opt, "--scalar")) { o->scalar = 1; continue; }
        if (!strcmp(opt, "--asm-dot")) { o->asm_dot = 1; continue; }
        if (!strcmp(opt, "--asm-dot2")) { o->asm_dot = 2; continue; }
        if (!strcmp(opt, "--fast")) { o->fast = 1; continue; }
        if (!strcmp(opt, "--chat")) { o->chat = 1; continue; }
        if (!strcmp(opt, "--interactive") || !strcmp(opt, "-i")) { o->interactive = 1; continue; }
        if (!strcmp(opt, "--hash-logits")) { o->hash_logits = 1; continue; }
        if (!strcmp(opt, "--tokenize-only")) { o->tokenize_only = 1; continue; }
        if (!strcmp(opt, "--perplexity")) { o->perplexity = 1; continue; }
        if (!strcmp(opt, "--no-tools")) { o->no_tools = 1; continue; }
        if (!strcmp(opt, "--shell-escape")) { o->shell_escape = 1; continue; }
        if (!strcmp(opt, "--no-shell-escape")) { o->shell_escape = -1; continue; }
        if (!strcmp(opt, "--command-check")) { o->command_check = 1; continue; }
        if (!strcmp(opt, "--no-command-check")) { o->command_check = -1; continue; }
        if (!strcmp(opt, "--book")) { o->book = 1; continue; }
        if (!strcmp(opt, "--no-book")) { o->book = -1; continue; }
        if (!strcmp(opt, "--profile")) { o->profile = 1; continue; }
        if (!strcmp(opt, "--kv-f16")) { o->kv_f16 = 1; continue; }
        if (!strcmp(opt, "--json")) { o->json = 1; continue; }
        if (!strcmp(opt, "--manual")) { o->manual = 1; continue; }
        if (opt[0] != '-' && !o->model) { o->model = opt; continue; }
        if (a + 1 >= argc) die("missing argument for %s", opt);
        parse_value(o, opt, argv[++a]);
    }
    if (o->find_manual) {
        if (o->not_for_find)
            die("--buscar-manual takes only --prompt, --manuais, --modo-manuais and --shell, not %s", o->not_for_find);
        if (!o->prompt || is_blank_text(o->prompt)) die("--buscar-manual needs a question in --prompt");
        return;
    }
    if (o->schema) o->json = 1;
    if (o->json && (o->interactive || o->tokenize_only || o->perplexity || o->manual || o->check_commands ||
                    (!o->prompt && !o->prompt_file)))
        die("%s constrains a one-shot generation: it needs --prompt or --prompt-file and cannot be combined "
            "with --interactive, --tokenize-only, --perplexity, --manual or --check-commands",
            o->schema ? "--schema" : "--json");
    if (o->check_commands) return;
    if (o->manual) {
        if (o->model || o->prompt_file) die("--manual needs no model: pass the question with --prompt, or none to type them");
        return;
    }
    if (o->prompt && o->prompt_file) { usage(stderr); exit(1); }
    if (!o->prompt && !o->prompt_file) {
        if (o->tokenize_only || o->perplexity) die("--tokenize-only and --perplexity need --prompt or --prompt-file");
        o->interactive = 1;
    }
    if (o->interactive && (o->prompt || o->prompt_file || o->trace || o->hash_logits || o->token_ids))
        die("interactive chat cannot be combined with a prompt or with --trace/--hash-logits/--token-ids");
    if (o->prefix_cache && !o->interactive) die("--prefix-cache is for the interactive chat");
    if (o->tools && o->no_tools) die("--tools and --no-tools contradict each other");
    if (o->interactive && !o->tokens_given) o->tokens = DEFAULT_CHAT_TOKENS;
    if (!o->seed || !o->memory_mib || !o->batch) die("seed, memory budget and batch must be nonzero");
    if (o->perplexity) o->tokens = 0;
}

static void check_output_paths(const Options *o) {
    const char *const inputs[] = {o->model, o->config, o->tokenizer, o->prompt_file, o->manuais, o->schema};
    const char *const outputs[] = {o->stats, o->trace, o->token_ids, o->prefix_cache};
    size_t i, j;
    for (i = 0; i < sizeof(outputs) / sizeof(*outputs); ++i) {
        if (!outputs[i]) continue;
        for (j = 0; j < sizeof(inputs) / sizeof(*inputs); ++j)
            if (same_file(outputs[i], inputs[j])) die("output path aliases an input: %s", outputs[i]);
        for (j = 0; j < i; ++j)
            if (same_file(outputs[i], outputs[j])) die("output paths alias each other: %s", outputs[i]);
    }
}

static uint32_t read_prompt(const Options *o, unsigned char *buf, uint32_t cap) {
    size_t n;
    if (o->prompt_file) {
        FILE *f = open_file(o->prompt_file, "rb");
        if (!f) die("cannot open prompt file %s", o->prompt_file);
        n = fread(buf, 1, cap, f);
        if (ferror(f)) die("prompt read error");
        if (n == cap && fgetc(f) != EOF) die("prompt too long: at most %u bytes for this --context", cap);
        fclose(f);
    } else {
        n = strlen(o->prompt);
        if (n > cap) die("prompt too long: at most %u bytes for this --context", cap);
        memcpy(buf, o->prompt, n);
    }
    return (uint32_t)n;
}

/* --schema FILE, parsed into the arena: refused before any weight is read. */
static const JsonSchema *load_schema(const char *path, Memory *mem) {
    FileTail file;
    char err[256];
    JsonSchema *schema;
    unsigned char *text;
    if (!read_file_tail(path, JSON_SCHEMA_MAX_BYTES, &file, err, sizeof(err)))
        die("--schema: cannot read %s: %s", path, err);
    if (file.cut || file.size > JSON_SCHEMA_MAX_BYTES) {
        free(file.data);
        die("--schema: %s is larger than %u bytes", path, JSON_SCHEMA_MAX_BYTES);
    }
    if (file.n != file.size) {
        free(file.data);
        die("--schema: %s was not read in full", path);
    }
    text = (unsigned char *)mem_alloc(mem, file.n + 1, 1);
    schema = (JsonSchema *)mem_alloc(mem, 1, sizeof(*schema));
    if (!text || !schema) {
        free(file.data);
        die("%s", sm_last_error());
    }
    memcpy(text, file.data, file.n);
    free(file.data);
    if (json_schema_parse(schema, text, file.n) != SM_OK) die("--schema: %s: %s", path, sm_last_error());
    return schema;
}

/* Whose examples the command book gives: those of `chosen` (the shell the chat
 * uses), else of --shell, else of the system's shell (PowerShell on Windows).
 * A POSIX shell gets the macOS list on macOS and the GNU one elsewhere (Linux,
 * WebAssembly, Git Bash and MSYS2 on Windows). */
static BookShell book_shell(const Options *o, const Shell *chosen) {
    Shell named;
    if (!chosen && o->shell && shell_classify(o->shell, &named)) chosen = &named;
    if (chosen && chosen->kind != SHELL_POSIX) return BOOK_POWERSHELL;
#ifdef _WIN32
    if (!chosen) return BOOK_POWERSHELL;
#endif
    return recipe_host_os() == RECIPE_MACOS ? BOOK_MACOS : BOOK_LINUX;
}

/* --chat or Kimi with manuals: the prompt (n bytes of buf, which holds cap + 1) after the examples of a manual (--manuais) or, with
 * --book, of the command book, as the chat does (context_prefix). */
static uint32_t book_before_prompt(const Options *o, const Tldr *m, unsigned char *buf, uint32_t n, uint32_t cap) {
    char prefix[CONTEXT_PREFIX_MAX], note[160];
    size_t len;
    buf[n] = 0;
    len = context_prefix(m, o->book > 0, book_shell(o, NULL), (const char *)buf, prefix, sizeof(prefix), note,
                         sizeof(note));
    if (!len) return n;
    if (len > cap - n) die("prompt too long for the examples before it: at most %u bytes for this --context", cap);
    memmove(buf + len, buf, n);
    memcpy(buf, prefix, len);
    fprintf(stderr, "%s\n", note);
    return n + (uint32_t)len;
}

/* --manuais, else SMOLMOE_MANUAIS: set before check_output_paths, so no output can overwrite the file read. */
static void resolve_manuals(Options *o) {
    static char path[1024];
    int got;
    if (o->manuais) return;
    got = env_utf8("SMOLMOE_MANUAIS", path, sizeof(path));
    if (got == 2) die("SMOLMOE_MANUAIS is longer than %u bytes", (unsigned)sizeof(path) - 1);
    if (got == 1 && path[0]) o->manuais = path;
}

/* The manuals of o->manuais, in their own budget (they are not the model's). NULL: none. */
static const Tldr *load_manuals(const Options *o) {
    static Memory tldr_mem;
    Tldr *m;
    if (!o->manuais) return NULL;
    tldr_mem.limit = (size_t)256 << 20;
    m = tldr_load_mode(o->manuais, &tldr_mem, o->manuals_mode);
    if (!m) die("%s", sm_last_error());
    return m;
}

static FILE *open_output(const char *path) {
    FILE *f;
    if (!path) return NULL;
    f = open_file(path, "wb");
    if (!f) die("cannot open output %s", path);
    return f;
}

static void close_output(FILE *f, const char *what) {
    if (f && fclose(f)) die("%s close failed", what);
}

/* ---- diagnostics ------------------------------------------------------- */

static void trace_logits(FILE *f, uint32_t pos, const float *logits, uint32_t vocab) {
    uint32_t i;
    fprintf(f, "%u", pos);
    for (i = 0; i < vocab; ++i) fprintf(f, " %a", (double)logits[i]);
    fputc('\n', f);
    if (ferror(f)) die("logit trace write failed");
}

static uint64_t hash_logits(uint64_t h, const float *logits, uint32_t vocab) {
    uint32_t i, j;
    for (i = 0; i < vocab; ++i) {
        uint32_t bits;
        memcpy(&bits, logits + i, 4);
        for (j = 0; j < 4; ++j) { h ^= (bits >> (j * 8)) & 255u; h *= UINT64_C(1099511628211); }
    }
    return h;
}

/* -log softmax(logits)[target], in double. */
static double token_nll(const float *logits, uint32_t vocab, uint32_t target) {
    double high = logits[0], sum = 0;
    uint32_t i;
    for (i = 1; i < vocab; ++i)
        if (logits[i] > high) high = logits[i];
    for (i = 0; i < vocab; ++i) sum += exp((double)logits[i] - high);
    return high + log(sum) - (double)logits[target];
}

/* Traces, hashes and scores rows of logits for positions pos0.. . */
static void record_logits(const Options *o, FILE *trace, Stats *st, const float *logits, uint32_t rows,
                          uint32_t pos0, uint32_t vocab, const uint32_t *ids, uint32_t np) {
    uint32_t r;
    for (r = 0; r < rows; ++r) {
        const float *row = logits + (size_t)r * vocab;
        uint32_t pos = pos0 + r;
        if (trace) trace_logits(trace, pos, row, vocab);
        if (o->hash_logits) st->logits_hash = hash_logits(st->logits_hash, row, vocab);
        if (o->perplexity && pos + 1 < np) {
            st->nll += token_nll(row, vocab, ids[pos + 1]);
            ++st->nll_tokens;
        }
    }
}

static void print_counter(FILE *f, const char *key, int valid, uint64_t value) {
    if (valid) fprintf(f, ",\"%s\":%" PRIu64, key, value);
    else fprintf(f, ",\"%s\":null", key);
}

static void print_stats(FILE *f, const char *backend, const Options *o, const Model *m, const Memory *mem,
                        uint64_t mapped, const Stats *st, const ProcessCounters *counters) {
    double prefill = st->prefill_end - st->loaded, decode = st->ended - st->prefill_end;
    uint32_t decode_forwards = st->processed - st->prompt_tokens;
    fprintf(f,
            "{\"version\":\"%s\",\"backend\":\"%s\",\"threads\":%u,\"batch\":%u,"
            "\"budget_bytes\":%zu,\"tracked_peak_bytes\":%zu,\"rss_peak_bytes\":%" PRIu64 ","
            "\"mapped_bytes\":%" PRIu64 ",\"kv_bytes\":%zu,"
            "\"prompt_tokens\":%u,\"generated_tokens\":%u,\"processed_tokens\":%u,"
            "\"load_seconds\":%.6f,\"prefill_seconds\":%.6f,\"decode_seconds\":%.6f,\"ttft_seconds\":%.6f,"
            "\"prefill_tokens_per_second\":%.3f,\"decode_tokens_per_second\":%.3f,"
            "\"open_seconds\":%.6f,\"verify_seconds\":%.6f,\"init_seconds\":%.6f,"
            "\"expert_calls\":%" PRIu64 ",\"logits_hash\":\"%016" PRIx64 "\"",
            SMOLMOE_VERSION, backend, pool_threads(m->pool), m->batch, mem->limit, mem->peak, rss_peak_bytes(),
            mapped, model_kv_bytes(m), st->prompt_tokens, st->generated, st->processed,
            st->loaded - st->start, prefill, decode, st->first > 0 ? st->first - st->start : 0,
            prefill > 0 ? st->prompt_tokens / prefill : 0, decode > 0 ? decode_forwards / decode : 0,
            st->verify_start - st->start, st->verified - st->verify_start, st->inited - st->verified, m->expert_calls, o->hash_logits ? st->logits_hash : 0);
    if (o->asm_status) fprintf(f, ",\"asm_dot\":\"%s\"", o->asm_status);
#if defined(SM_ASM_DOT) && defined(SM_HAVE_AVX2) && defined(SM_DOT_TEST)
    if (!o->interactive) {
        const uint32_t *p = st->prefill_calls;
        fprintf(f, ",\"prefill_calls\":[%u,%u,%u],\"decode_calls\":[%u,%u,%u]", p[0], p[1], p[2],
                dot_calls[0] - p[0], dot_calls[1] - p[1], dot_calls[2] - p[2]);
    }
#endif
    print_counter(f, "minor_faults", counters->split_faults_valid, counters->minor_faults);
    print_counter(f, "major_faults", counters->split_faults_valid, counters->major_faults);
    print_counter(f, "page_faults", counters->page_faults_valid, counters->page_faults);
    print_counter(f, "io_read_bytes", counters->io_read_valid, counters->io_read_bytes);
    fprintf(f, ",\"mapped_file_bytes\":%" PRIu64, st->mapped_file_bytes);
    if (o->memory_budget) fprintf(f, ",\"memory_budget_bytes\":%zu", o->memory_budget);
    if (o->perplexity) {
        double mean = st->nll_tokens ? st->nll / st->nll_tokens : 0;
        fprintf(f, ",\"perplexity_tokens\":%u,\"nll\":%.6f,\"perplexity\":%.6f", st->nll_tokens, mean, exp(mean));
    }
    if (o->interactive) {
        const char *kv = st->system_kv == 2 ? "hit" : (st->system_kv == 1 ? "miss" : "off");
        fprintf(f, ",\"tool_calls\":%u,\"system_kv\":\"%s\"", st->tool_calls, kv);
        fprintf(f, ",\"key_seconds\":%.6f,\"system_seconds\":%.6f,\"replay_seconds\":%.6f,\"first_visible_seconds\":%.6f",
                st->key, st->system, st->replay, st->first_visible);
    }
    if (o->json)
        fprintf(f, ",\"json_complete\":%s,\"stop_reason\":\"%s\",\"json_mask_hits\":%u,\"json_mask_builds\":%u",
                st->json_complete ? "true" : "false", st->stop_reason, st->json_mask_hits, st->json_mask_builds);
    if (st->prefix_cache) fprintf(f, ",\"prefix_cache\":\"%s\"", st->prefix_cache);
    if (o->profile) {
        uint32_t p;
        fputs(",\"profile\":{", f);
        for (p = 0; p < MODEL_PHASES; ++p)
            fprintf(f, "%s\"%s\":%.6f", p ? "," : "", model_phase_name((ModelPhase)p), m->phase_seconds[p]);
        fputc('}', f);
        fputs(",\"layer_seconds\":[", f);
        for (p = 0; p < m->c.layers; ++p) fprintf(f, "%s%.6f", p ? "," : "", m->layer_seconds[p]);
        fputc(']', f);
        if (st->token_intervals) {
            fputs(",\"token_intervals_seconds\":[", f);
            for (p = 1; p < st->generated; ++p) fprintf(f, "%s%.6f", p > 1 ? "," : "", st->token_intervals[p - 1]);
            fputc(']', f);
        }
        if (m->routed_activations) {
            fputs(",\"routed_expert_activations\":[", f);
            for (p = 0; p < m->c.layers; ++p) {
                uint32_t e;
                const uint64_t *row = m->routed_activations + (size_t)p * m->c.experts;
                fputs(p ? ",[" : "[", f);
                for (e = 0; e < m->c.experts; ++e) fprintf(f, "%s%" PRIu64, e ? "," : "", row[e]);
                fputc(']', f);
            }
            fputc(']', f);
        }
    }
    fputs("}\n", f);
    if (ferror(f)) die("statistics write failed");
}

/* ---- model source ------------------------------------------------------ */

static int file_exists(const char *path) {
    FILE *f = open_file(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static char *beside_path(const char *path, const char *name, Memory *mem) {
    size_t dir = strlen(path);
    char *joined;
    while (dir && path[dir - 1] != '/' && path[dir - 1] != '\\') --dir;
    joined = (char *)mem_alloc(mem, add_size(dir, strlen(name) + 1), 1);
    if (!joined) die("%s", sm_last_error());
    memcpy(joined, path, dir);
    strcpy(joined + dir, name);
    return file_exists(joined) ? joined : NULL;
}

static const char *resolve_model_target(const char *arg, Memory *mem) {
    size_t len;
    char *joined;
    if (!arg) return NULL;
    if (!strcmp(arg, "qwen") || !strcmp(arg, "qwen-pt")) return "models/qwen2.5-0.5b-instruct/model.smoe";
    if (!strcmp(arg, "qwen-q5") || !strcmp(arg, "qwen-pt-q5")) return "models/qwen2.5-0.5b-instruct/model-q5.smoe";
    if (!strcmp(arg, "qwen-1.5b")) return "models/qwen2.5-1.5b-instruct/model.smoe";
    if (!strcmp(arg, "gemma") || !strcmp(arg, "gemma-3") || !strcmp(arg, "gemma-3-1b"))
        return "models/gemma-3-1b-it/model.smoe";
    if (!strcmp(arg, "gemma-270m") || !strcmp(arg, "gemma-3-270m"))
        return "models/gemma-3-270m-it/model.smoe";
    if (!strcmp(arg, "phi") || !strcmp(arg, "phi-4") || !strcmp(arg, "phi-4-mini"))
        return "models/phi-4-mini-instruct/model.smoe";
    if (!strcmp(arg, "dolphin") || !strcmp(arg, "dolphin-1b") || !strcmp(arg, "llama"))
        return "models/dolphin3.0-llama3.2-1b/model.smoe";
    if (!strcmp(arg, "dolphin-q5") || !strcmp(arg, "llama-q5")) return "models/dolphin3.0-llama3.2-1b/model-q5.smoe";
    if (!strcmp(arg, "deepseek") || !strcmp(arg, "deepseek-r1") || !strcmp(arg, "deepseek-1.5b"))
        return "models/deepseek-r1-distill-qwen-1.5b/model.smoe";
    if (!strcmp(arg, "kimi-k3-q5")) return "models/kimi-k3-0.40b/model-q5.smoe";
    if (!strcmp(arg, "kimi-k3")) return "models/kimi-k3-0.40b/model.smoe";
    if (!strcmp(arg, "granite") || !strcmp(arg, "granite-1b")) return "models/granite-3.1-1b-a400m-instruct/model.smoe";
    if (!strcmp(arg, "stories") || !strcmp(arg, "tinystories")) return "models/tinystories-15m/model.smoe";
    len = strlen(arg);
    if (len < 5 || strcmp(arg + len - 5, ".smoe") != 0) {
        int sep = len && (arg[len - 1] == '/' || arg[len - 1] == '\\');
        const char *suffix = sep ? "model.smoe" : "/model.smoe";
        joined = (char *)mem_alloc(mem, add_size(len, strlen(suffix) + 1), 1);
        if (!joined) die("%s", sm_last_error());
        memcpy(joined, arg, len);
        strcpy(joined + len, suffix);
        if (file_exists(joined)) return joined;
    }
    return arg;
}

/* --model wins; otherwise look for a container appended to this executable,
 * or default to the local Qwen chat model when starting an interactive terminal. */
static void open_source(Options *o, Source *s, Memory *mem) {
    const char *self;
    char err[512];
    uint64_t offset, length;
    memset(s, 0, sizeof(*s));
    if (o->model) {
        map_file(o->model, &s->file);
        sm_check(modelfile_parse(&s->mf, s->file.data, s->file.size, mem));
        s->present = 1;
        return;
    }
    self = self_executable_path();
    /* Not being able to read our own file just means "no bundle". */
    if (self && try_map_file(self, &s->file, err, sizeof(err))) {
        if (bundle_find(s->file.data, s->file.size, &offset, &length)) {
            sm_check(modelfile_parse(&s->mf, s->file.data + offset, length, mem));
            s->present = 1;
            return;
        }
        if (sm_failed()) die("%s", sm_last_error());
        unmap_file(&s->file);
    }
    /* Windows cannot run an executable of 4 GiB or more. `make` then leaves
     * the runtime unbundled and writes <stem>.smoe next to it. */
    if (self) {
        char sibling[4112];
        if (bundle_sibling_path(self, sibling, sizeof(sibling)) && file_exists(sibling)) {
            size_t n = strlen(sibling);
            char *stored = (char *)mem_alloc(mem, n + 1, 1);
            if (!stored) die("%s", sm_last_error());
            memcpy(stored, sibling, n + 1);
            o->model = stored;
            check_output_paths(o);
            map_file(o->model, &s->file);
            sm_check(modelfile_parse(&s->mf, s->file.data, s->file.size, mem));
            s->present = 1;
            return;
        }
    }
    if (o->interactive && stdin_is_terminal() && file_exists("models/qwen2.5-0.5b-instruct/model.smoe")) {
        o->model = "models/qwen2.5-0.5b-instruct/model.smoe";
        map_file(o->model, &s->file);
        sm_check(modelfile_parse(&s->mf, s->file.data, s->file.size, mem));
        s->present = 1;
    }
}

static const Tensor *embedded(const Source *s, const char *name) {
    return s->present ? modelfile_blob(&s->mf, name) : NULL;
}

/* Converted model folders have both config.ini and tokenizer.qbp/.spb beside model.smoe. */
static const char *sidecar_tokenizer(const Options *o, Memory *mem) {
    const char *p;
    if (!o->model) return NULL;
    p = beside_path(o->model, "tokenizer.qbp", mem);
    return p ? p : beside_path(o->model, "tokenizer.spb", mem);
}

static Config load_config(const Options *o, const Source *s, Memory *mem) {
    Config c;
    const Tensor *blob;
    const char *cfg;
    if (o->config) {
        sm_check(config_read(o->config, &c));
        return c;
    }
    blob = embedded(s, BLOB_CONFIG);
    if (blob) {
        sm_check(config_parse(blob->data, (size_t)blob->bytes, &c));
        return c;
    }
    if ((o->tokenizer || sidecar_tokenizer(o, mem)) && (cfg = beside_path(o->model, "config.ini", mem)) != NULL) {
        sm_check(config_read(cfg, &c));
        return c;
    }
    die("no config: pass --config, or embed it with smolmoe-bundle");
    return c;
}

static Tokenizer *load_tokenizer(const Options *o, const Source *s, uint32_t vocab, Memory *mem) {
    const Tensor *blob;
    const char *tok;
    Tokenizer *t = NULL;
    if (o->tokenizer) t = tokenizer_load(o->tokenizer, vocab, mem);
    else if ((blob = embedded(s, BLOB_TOKENIZER)) != NULL) t = tokenizer_parse(blob->data, (size_t)blob->bytes, vocab, mem);
    else if ((tok = sidecar_tokenizer(o, mem)) != NULL) t = tokenizer_load(tok, vocab, mem);
    else die("no tokenizer: pass --tokenizer, or embed it with smolmoe-bundle");
    if (!t) die("%s", sm_last_error());
    return t;
}

/* ---- generation -------------------------------------------------------- */

typedef struct Run {
    const Options *o;
    Model *model;
    Tokenizer *tok;
    Sampler *sampler;
    uint32_t *ids;
    unsigned char *prompt, *piece;
    uint32_t prompt_cap, np;
    FILE *trace, *ids_out;
    int default_system; /* no --system */
    Output *out;
    Stats *st;
    const char *system; /* chat: --system, plus the tool declarations when tools are on */
    int tools;
    uint32_t tool_open, tool_close;
    unsigned char *banned; /* the sampler's; the chat allows the tool markers per message */
    Memory *mem;
    const uint64_t *stamp; /* the weights' file (MappedFile.stamp), or NULL */
    const Tldr *tldr; /* --manuais, or NULL */
    JsonMask *json;   /* --json or --schema, or NULL */
    const JsonSchema *schema; /* --schema, or NULL */
} Run;

static uint32_t default_threads(void) {
    uint32_t n = cpu_physical_cores();
    return n > MAX_THREADS ? MAX_THREADS : n;
}

/* Batched prefill; every logit is kept when traced, hashed or scored. */
static uint32_t prefill_prompt(const Run *r) {
    const uint32_t vocab = r->model->c.vocab;
    const int every_logit = r->trace || r->o->hash_logits || r->o->perplexity;
    uint32_t pos = 0;
    while (pos < r->np) {
        uint32_t n = r->np - pos < r->model->batch ? r->np - pos : r->model->batch;
        int last = pos + n == r->np;
        LogitsMode mode = every_logit ? LOGITS_ALL : last ? LOGITS_LAST : LOGITS_NONE;
        sm_check(model_forward(r->model, r->ids + pos, n, pos, mode));
        if (mode == LOGITS_ALL) record_logits(r->o, r->trace, r->st, r->model->logits, n, pos, vocab, r->ids, r->np);
        if (mode == LOGITS_ALL && last)
            memmove(r->model->logits, r->model->logits + (size_t)(n - 1) * vocab, vocab * sizeof(float));
        pos += n;
    }
    return pos;
}

/* Single prompt: prefill, then sample until EOS or --tokens. */
static void run_prompt(const Run *r) {
    const uint32_t vocab = r->model->c.vocab;
    const int every_logit = r->trace || r->o->hash_logits || r->o->perplexity;
    Stats *st = r->st;
    uint32_t pos, i;
    double last_emission = 0;
    JsonState json;
    SchemaState shape; /* --schema, instead of json */
    const char *flag = r->schema ? "--schema" : "--json";
    if (r->json) {
        json_state_init(&json);
        schema_state_init(&shape);
        st->stop_reason = "token_limit";
    }
    st->loaded = now_seconds();
    pos = prefill_prompt(r);
#if defined(SM_ASM_DOT) && defined(SM_HAVE_AVX2) && defined(SM_DOT_TEST)
    memcpy(st->prefill_calls, dot_calls, sizeof(dot_calls));
#endif
    st->processed = st->prompt_tokens = r->np;
    st->prefill_end = now_seconds();
    for (i = 0; i < r->o->tokens; ++i) {
        uint32_t token, len;
        if (r->json) {
            if (!(r->schema ? json_mask_update_schema(r->json, r->schema, &shape)
                            : json_mask_update(r->json, &json))) {
                st->stop_reason = "impossible";
                break;
            }
            r->sampler->banned = r->json->banned;
        }
        sm_check(sampler_next(r->sampler, r->model->logits, &token));
        if (r->ids_out) fprintf(r->ids_out, "%u\n", token);
        if (token == EOS_ID) {
            if (r->json) st->stop_reason = "eos";
            break;
        }
        len = tokenizer_decode(r->tok, token, r->piece);
        if (r->json && !(r->schema ? schema_state_feed(r->schema, &shape, r->piece, len)
                                   : json_state_feed(&json, r->piece, len)))
            die("%s: the sampler chose a banned token", flag);
        output_bytes(r->out, r->piece, len);
        if (fflush(stdout)) die("output flush failed");
        ++st->generated;
        if (st->first == 0) st->first = last_emission = now_seconds();
        else if (st->token_intervals) {
            double emitted = now_seconds();
            st->token_intervals[st->generated - 2] = emitted - last_emission;
            last_emission = emitted;
        }
        if (i + 1 < r->o->tokens) {
            LogitsMode mode = every_logit ? LOGITS_ALL : LOGITS_LAST;
            sm_check(model_forward(r->model, &token, 1, pos, mode));
            if (mode == LOGITS_ALL) record_logits(r->o, r->trace, st, r->model->logits, 1, pos, vocab, r->ids, r->np);
            ++pos;
            ++st->processed;
        }
    }
    if (r->json) {
        st->json_complete = r->schema ? schema_state_complete(&shape) : json_state_complete(&json);
        st->json_mask_hits = r->json->hits;
        st->json_mask_builds = r->json->builds;
        /* A cut in the middle of a UTF-8 code point is incomplete JSON. Keep
         * stdout valid UTF-8 by dropping the unwritten tail. */
        if (!st->json_complete) r->out->n = 0;
    }
    output_finish(r->out);
    st->ended = now_seconds();
    if (r->json) {
        if (!strcmp(st->stop_reason, "impossible"))
            fprintf(stderr, "smolmoe: %s: no token of this vocabulary can continue the output\n", flag);
        else if (!st->json_complete)
            fprintf(stderr, "smolmoe: %s: token limit reached before the JSON was complete; raise --tokens\n", flag);
    }
}

/* The chat's shell: in a terminal (recipes are written for it), or on piped
 * input with --shell-escape. Running "!comando" and "/rodar" in it is a
 * separate opt-in (chat_run_commands), so by default nothing typed runs. An
 * unknown --shell is an error. */
static const Shell *chat_shell(const Options *o, int terminal, Shell *shell) {
    char parent[SHELL_PATH_MAX], err[SHELL_PATH_MAX + 128];
    int on = o->shell_escape > 0 || terminal;
    if (!o->shell && !on) return NULL;
    if (!shell_choose(o->shell, parent_executable(parent, sizeof(parent)) ? parent : NULL, shell, err, sizeof(err))) {
        if (o->shell) die("--shell: %s", err);
        if (o->shell_escape > 0) fprintf(stderr, "(comandos com ! desativados: %s)\n", err);
        return NULL;
    }
    return on ? shell : NULL;
}

/* The shell that looks up each reply's commands (cmdcheck_shell): on in a
 * terminal, on piped input only with --command-check. Without one the check is
 * off, and the chat says so: a silent "off" would read as "nothing to report". */
static const Shell *chat_check_shell(const Options *o, int terminal, const Shell *chat, Shell *sh) {
    char err[SHELL_PATH_MAX + 128];
    int on = o->command_check > 0 || (!o->command_check && terminal);
    if (!on) return NULL;
    if (cmdcheck_shell(NULL, chat, sh, err, sizeof(err))) return sh;
    fprintf(stderr, "(conferência dos comandos desligada: %s)\n", err);
    return NULL;
}

#define CHECK_FILE_MAX (256u * 1024u)

/* --check-commands: prints what the chat would print after a reply holding
 * FILE's text. Needs no model; the checking shell starts only when there is a command
 * to look up. */
static int check_commands_file(const Options *o) {
    char err[SHELL_PATH_MAX + 128], notice[CMDCHECK_NOTICE_MAX], *text = (char *)malloc(CHECK_FILE_MAX);
    Shell ps;
    CmdChecker *checker;
    FILE *f;
    size_t n;
    if (!text) die("out of memory");
    f = open_file(o->check_commands, "rb");
    if (!f) die("--check-commands: cannot open %s", o->check_commands);
    n = fread(text, 1, CHECK_FILE_MAX, f);
    if (ferror(f)) die("--check-commands: read error in %s", o->check_commands);
    fclose(f);
    if (!cmdcheck_shell(o->shell, NULL, &ps, err, sizeof(err))) die("--check-commands: %s", err);
    checker = cmdcheck_start(&ps, 0, err, sizeof(err));
    if (!checker) die("--check-commands: %s", err);
    cmdcheck_reply(checker, text, n, notice, sizeof(notice));
    cmdcheck_stop(checker);
    fputs(notice, stdout);
    free(text);
    return 0;
}

#define MANUAL_LINE 1024u

/* --manual: answers each question with manual.h, no model; never runs a command. */
static int run_manual(const Options *o) {
    char line[MANUAL_LINE], reply[2048];
    const ManualOS host = manual_host_os();
    if (o->prompt) {
        manual_reply_text(o->prompt, host, reply, sizeof(reply));
        fputs(reply, stdout);
        return fflush(stdout) ? 1 : 0;
    }
    fprintf(stderr, "smolmoe " SMOLMOE_VERSION " - Manual (sem modelo): comandos fixos de leitura para o %s, ou para o "
                    "sistema citado na pergunta. Nada é executado. /sair encerra.\n",
            manual_os_name(host));
    for (;;) {
        int cut, len;
        fputs("\nmanual > ", stderr);
        fflush(stderr);
        len = read_line_utf8(line, sizeof(line), &cut);
        if (len < 0 || !strcmp(line, "/sair") || !strcmp(line, "/exit")) break;
        if (!len) continue;
        if (cut) {
            fputs("Manual: a pergunta é longa demais: faça uma pergunta curta, de uma linha.\n", stdout);
            continue;
        }
        manual_reply_text(line, host, reply, sizeof(reply));
        fputs(reply, stdout);
        if (fflush(stdout)) return 1;
    }
    return 0;
}

/* Whose pages --buscar-manual prefers, as in the chat: --shell, else the shell that started smolmoe, else the
 * system's. The shell is only named, never started, so it need not be installed. */
static BookShell find_manual_shell(const Options *o) {
    char parent[SHELL_PATH_MAX], err[SHELL_PATH_MAX + 128];
    Shell sh;
    if (o->shell) {
        if (!shell_classify(o->shell, &sh))
            die("--shell: shell desconhecido: '%s' (use pwsh, powershell, cmd, bash, sh ou o caminho de um deles)", o->shell);
        return book_shell(o, &sh);
    }
    if (shell_choose(NULL, parent_executable(parent, sizeof(parent)) ? parent : NULL, &sh, err, sizeof(err)))
        return book_shell(o, &sh);
    return book_shell(o, NULL);
}

#define EXIT_NO_PAGE 2

/* --buscar-manual: prints what the chat would put before the question from the manuals, without the command book.
 * Opens no model (not even the one in this executable) and runs nothing. */
static int find_manual(Options *o) {
    char text[CONTEXT_PREFIX_MAX], note[160];
    const Tldr *m;
    size_t n;
    resolve_manuals(o);
    if (!o->manuais) die("--buscar-manual needs a manuals file: --manuais FILE or SMOLMOE_MANUAIS (make manuais)");
    m = load_manuals(o);
    n = context_prefix(m, 0, find_manual_shell(o), o->prompt, text, sizeof(text), note, sizeof(note));
    if (!n) {
        fputs("smolmoe: nenhum trecho dos manuais para esta pergunta; tente citar o assunto ou o comando pelo nome\n", stderr);
        return EXIT_NO_PAGE;
    }
    while (n > 1 && text[n - 1] == '\n' && text[n - 2] == '\n') --n; /* the blank line before the chat's message */
    if (fwrite(text, 1, n, stdout) != n || fflush(stdout)) die("output write failed");
    return 0;
}

static void run_chat(const Run *r) {
    Engine engine;
    ChatContext cc;
    const ChatStats *cs = &engine.stats;
    Shell shell, check_shell;
    Stats *st = r->st;
    memset(&engine, 0, sizeof(engine));
    engine.model = r->model;
    engine.tok = r->tok;
    engine.sampler = r->sampler;
    engine.ids = r->ids;
    engine.piece = r->piece;
    engine.system = r->system;
    engine.tools = r->tools;
    engine.tool_open = r->tool_open;
    engine.tool_close = r->tool_close;
    engine.fixed_clock = r->o->fixed_clock ? &r->o->clock : NULL;
    engine.banned = r->banned;
    engine.mem = r->mem;
    engine.max_reply = r->o->tokens;
    engine.prefix_cache = r->o->prefix_cache;
    engine.checkpoint_stamp = r->stamp;
    engine.user_cache = USER_CACHE_READ;
    cc.engine = &engine;
    cc.out = r->out;
    cc.line = (char *)r->prompt;
    cc.line_cap = r->prompt_cap;
    cc.terminal = stdin_is_terminal();
    cc.shell = chat_shell(r->o, cc.terminal, &shell);
    cc.run_commands = r->o->shell_escape > 0;
    cc.check_shell = chat_check_shell(r->o, cc.terminal, cc.shell, &check_shell);
    cc.book = r->o->book >= 0;
    cc.book_shell = book_shell(r->o, cc.check_shell ? cc.check_shell : cc.shell);
    cc.tldr = r->tldr;
    st->loaded = now_seconds();
    chat_run(&cc);
    /* Stats count time spent computing, not time spent waiting for the user. */
    st->prompt_tokens = cs->prompt_tokens;
    st->generated = cs->generated;
    st->processed = cs->prompt_tokens + cs->generated;
    st->prefill_end = st->loaded + cs->prefill_seconds;
    st->ended = st->prefill_end + cs->decode_seconds;
    /* The user waits for the system prompt (its cache key included) before the first message can be answered. */
    st->first = cs->generated ? st->loaded + cs->system_seconds + cs->first_token_seconds : 0;
    st->tool_calls = cs->tool_calls;
    st->system_kv = cs->system_kv;
    st->prefix_cache = prefix_cache_state_name((PrefixCacheState)cs->prefix_cache);
    st->key = cs->key_seconds;
    st->system = cs->system_seconds;
    st->replay = cs->replay_seconds;
    st->first_visible = cs->first_visible_seconds;
}

/* Narrower models (Qwen2.5-0.5B: 896) read the tool declarations as part of the
 * question: with the command book's examples too, the 0.5B answered a maintenance
 * question with the tool descriptions, repeated (docs/DECISIONS.md, iteration 14). */
#define SMALL_MODEL_DIM 1024

/* Chat tools are on when the vocabulary has the call markers, --no-tools is
 * absent and the declarations fit in half the context. A small model with the
 * command book on chats without them unless --tools asks. Otherwise the chat
 * runs with the plain system prompt and the markers stay banned. */
static void enable_tools(Run *r, uint32_t context, uint32_t dim, Memory *mem) {
    uint32_t needed = 0, open, close;
    int small_book = dim < SMALL_MODEL_DIM && r->o->book >= 0;
    int small = small_book && !r->o->tools && !r->o->no_tools;
    const char *text = r->o->no_tools || small ? NULL
                                               : engine_tools_prompt(r->tok, r->o->system, context, r->ids,
                                                                     &r->tool_open, &r->tool_close, &needed, mem);
    if (needed) fprintf(stderr, "(ferramentas desativadas: o contexto é pequeno; use --context %u ou mais)\n", needed);
    if (small && tokenizer_tool_markers(r->tok, &open, &close))
        fputs("(ferramentas desligadas neste modelo pequeno: com o livro de comandos ele confunde as duas coisas; "
              "--tools as religa e --no-book desliga o livro)\n",
              stderr);
    r->system = text ? text : small_book && r->default_system ? CHAT_SMALL_SYSTEM : r->o->system;
    r->tools = text != NULL;
}

static int inspect_prefix_cache(const char *path) {
    PrefixCacheInfo info;
    char error[256];
    if (!prefix_cache_inspect(path, &info, error, sizeof(error))) die("--inspect-prefix-cache: %s", error);
    if (printf("{\"format\":\"SMKVPRE1\",\"version\":%u,\"tokens\":%u,\"layers\":%u,\"kv_dim\":%u,"
               "\"vocab\":%u,\"element_bytes\":%u,\"payload_bytes\":%zu}\n",
               info.version, info.tokens, info.layers, info.kv_dim, info.vocab, info.element_bytes,
               info.payload_bytes) < 0 || fflush(stdout)) die("prefix cache metadata write failed");
    return 0;
}

int main(int argc, char **argv) {
    Options o;
    Stats st;
    Memory mem;
    Source src;
    Config c;
    Model model;
    Sampler sampler;
    Pool *pool;
    Output out;
    Run run;
    FILE *stats_out;
    unsigned char *banned;
    JsonMask json_mask;
    uint32_t id_cap, i, context;
    const char *backend;

    memset(&st, 0, sizeof(st));
    memset(&run, 0, sizeof(run));
    st.start = now_seconds();
    st.logits_hash = UINT64_C(14695981039346656037);
    platform_init(&argc, &argv);
    if (argc >= 2 && !strcmp(argv[1], "--inspect-prefix-cache")) {
        if (argc != 3) die("--inspect-prefix-cache needs exactly one file path");
        return inspect_prefix_cache(argv[2]);
    }
    parse_args(argc, argv, &o);
    if (o.find_manual) return find_manual(&o);
    if (o.check_commands) return check_commands_file(&o);
    if (o.manual) return run_manual(&o);
    check_output_paths(&o);
    if (sizeof(float) != 4 || FLT_RADIX != 2 || FLT_MANT_DIG != 24) die("requires IEEE binary32 floats");

    memset(&mem, 0, sizeof(mem));
    mem.limit = mul_size(o.memory_mib, 1048576);
    /* Resolve "qwen" or a directory first: the output check must see the
     * file that will be read, or --stats DIR/model.smoe overwrites it. */
    o.model = resolve_model_target(o.model, &mem);
    resolve_manuals(&o);
    check_output_paths(&o);
    if (o.schema) run.schema = load_schema(o.schema, &mem);
    open_source(&o, &src, &mem);
    if (!src.present && !o.tokenize_only) {
        usage(stderr);
        return 1;
    }
    c = load_config(&o, &src, &mem);
    if (c.kimi_k3 && (o.chat || o.interactive)) die("Kimi K3 0.40B is a text continuation test model; pass --prompt");
    context = o.context ? o.context : (c.max_context < DEFAULT_CONTEXT ? c.max_context : DEFAULT_CONTEXT);
    if (context > c.max_context) die("--context exceeds the model's max_context (%u)", c.max_context);
    /* The KV cache grows with the model and the context; the default budget
     * covers it up to the default context, so a 4B model opens without
     * --memory-mib while a huge --context still needs an explicit budget. */
    if (!o.memory_given)
        mem.limit = add_size(mem.limit, kv_cache_bytes(&c, context < DEFAULT_CONTEXT ? context : DEFAULT_CONTEXT,
                                                      o.kv_f16));
    st.mapped_file_bytes = src.present ? src.file.size : 0;
    if (o.memory_budget) {
        size_t available;
        if (st.mapped_file_bytes >= o.memory_budget ||
            mem.used > o.memory_budget - (size_t)st.mapped_file_bytes)
            die("--memory-budget is too small for the mapped model and its metadata");
        available = o.memory_budget - (size_t)st.mapped_file_bytes;
        if (available < mem.limit) mem.limit = available;
    }

    run.o = &o;
    run.stamp = src.present ? src.file.stamp : NULL;
    run.st = &st;
    run.out = &out;
    run.tok = load_tokenizer(&o, &src, c.vocab, &mem);
    if (!o.system) {
        o.system = engine_default_system(run.tok);
        run.default_system = 1;
    }
    if (o.chat || o.interactive || c.kimi_k3) run.tldr = load_manuals(&o);
    if ((o.chat || o.interactive) && !tokenizer_supports_chat(run.tok))
        die("chat needs a chat model (a tokenizer with a chat template); pass --prompt for plain text continuation");
    run.prompt_cap = (uint32_t)(context < MAX_CONTEXT / PROMPT_BYTES_PER_TOKEN ? context * PROMPT_BYTES_PER_TOKEN
                                                                               : MAX_CONTEXT);
    {
        /* The chat's system message (with tool declarations) can exceed a small context's prompt cap. */
        size_t system_bytes = o.interactive ? strlen(o.system) + TOOLS_PROMPT_BYTES : 0;
        uint32_t encode_cap = system_bytes > run.prompt_cap ? (uint32_t)system_bytes : run.prompt_cap;
        if (system_bytes > MAX_CONTEXT * PROMPT_BYTES_PER_TOKEN) die("--system is too long");
        id_cap = tokenizer_prepare(run.tok, encode_cap, &mem);
        sm_check(sm_last_status());
    }
    run.prompt = (unsigned char *)mem_alloc(&mem, (size_t)run.prompt_cap + 1, 1);
    run.ids = (uint32_t *)mem_alloc(&mem, id_cap, sizeof(uint32_t));
    run.piece = (unsigned char *)mem_alloc(&mem, tokenizer_max_piece(run.tok), 1);
    if (sm_failed()) die("%s", sm_last_error());
    out = output_to(stdout);
    if (!o.interactive) {
        uint32_t n = read_prompt(&o, run.prompt, run.prompt_cap);
        if ((o.chat && (o.book > 0 || run.tldr)) || (c.kimi_k3 && run.tldr))
            n = book_before_prompt(&o, run.tldr, run.prompt, n, run.prompt_cap);
        run.np = tokenizer_encode(run.tok, run.prompt, n, run.ids, o.chat, o.system);
        if (sm_failed()) die("%s", sm_last_error());
        if (run.np > context) die("encoded prompt (%u tokens) exceeds --context (%u)", run.np, context);
    }

    run.ids_out = open_output(o.token_ids);
    if (run.ids_out)
        for (i = 0; i < run.np; ++i) fprintf(run.ids_out, "%u\n", run.ids[i]);
    if (o.tokenize_only) {
        tokenizer_render_prompt(run.tok, run.ids, run.np, run.piece, output_bytes, &out);
        output_finish(&out);
        close_output(run.ids_out, "token ID output");
        if (src.present) unmap_file(&src.file);
        mem_release(&mem);
        return 0;
    }
    if (!o.interactive && o.tokens > context - run.np)
        die("prompt + --tokens exceeds --context; increase context or reduce tokens");

    if (o.fast) kernels_set_fast(1);
    backend = kernels_select(o.scalar);
    if (o.asm_dot) o.asm_status = kernels_try_asm(o.asm_dot == 2);
    pool = pool_create(o.threads ? o.threads : default_threads(), &mem);
    if (!pool) die("%s", sm_last_error());
    st.verify_start = now_seconds();
    sm_check(modelfile_verify_payload(&src.mf, pool));
    st.verified = now_seconds();
    {
        uint32_t batch = o.batch < context ? o.batch : context;
        int every_logit = o.trace || o.hash_logits || o.perplexity;
        sm_check(model_init(&model, &c, &src.mf, context, batch, every_logit ? batch : 1, pool, &mem, o.kv_f16));
        model.profiling = o.profile;
        if (o.profile) {
            model.layer_seconds = (double *)mem_alloc(&mem, c.layers, sizeof(*model.layer_seconds));
            if (!o.interactive && o.tokens > 1)
                st.token_intervals = (double *)mem_alloc(&mem, o.tokens - 1, sizeof(*st.token_intervals));
            if (c.experts > 1)
                model.routed_activations = (uint64_t *)mem_alloc(&mem, mul_size(c.layers, c.experts),
                                                               sizeof(*model.routed_activations));
            sm_check(sm_last_status());
        }
    }
    st.inited = now_seconds();
    banned = (unsigned char *)mem_alloc(&mem, c.vocab, 1);
    if (!banned) die("%s", sm_last_error());
    for (i = 0; i < c.vocab; ++i) banned[i] = (unsigned char)tokenizer_is_control(run.tok, i);
    run.banned = banned;
    if (o.json) {
        sm_check(json_mask_init(&json_mask, run.tok, c.vocab, banned, run.piece, &mem));
        run.json = &json_mask;
    }
    if (o.interactive) enable_tools(&run, context, c.dim, &mem);
    sm_check(sampler_init(&sampler, c.vocab, banned, o.temperature, o.top_k, o.top_p, o.seed, &mem));
    run.model = &model;
    run.mem = &mem;
    run.sampler = &sampler;
    run.trace = open_output(o.trace);
    stats_out = open_output(o.stats); /* before the chat: "!cd" moves relative paths */

    if (o.interactive) run_chat(&run);
    else run_prompt(&run);

    close_output(run.trace, "trace");
    close_output(run.ids_out, "token ID output");
    {
        ProcessCounters counters = process_counters();
        print_stats(stderr, backend, &o, &model, &mem, src.mf.size, &st, &counters);
        if (stats_out) {
            print_stats(stats_out, backend, &o, &model, &mem, src.mf.size, &st, &counters);
            close_output(stats_out, "stats");
        }
    }
    pool_destroy(pool);
    unmap_file(&src.file);
    mem_release(&mem);
    return o.json && !st.json_complete ? EXIT_JSON_INCOMPLETE : 0;
}
