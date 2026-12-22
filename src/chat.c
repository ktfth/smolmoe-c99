#include "chat.h"
#include "chatlog.h"
#include "cmdcheck.h"
#include "config.h"
#include "manual.h"
#include "mdterm.h"
#include "papel.h"
#include "platform.h"
#include "process.h"
#include "recipes.h"
#include "risco.h"
#include "tools.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PASTE_MS 100u         /* lines closer than this were pasted together: nobody types that fast */
#define CONFIRM_MS 800u       /* an answer sooner than this after the question was not typed by someone who read it */
#define PASTE_FOLLOW_MS 1000u /* a later piece of that paste; longer than PASTE_MS because the reply may already be done */
#define LINE_ROOM 16u         /* the least room worth reading another pasted line into */
#define PASTE_START "\033[200~" /* bracketed paste markers (POSIX terminals, process.h) */
#define PASTE_END "\033[201~"
#define MARKER_LEN 6

/* Inside a bracketed paste: the terminal sent the start marker but not the end
 * one yet. The end can come after the newline of the last pasted line, so the
 * state carries over to the next read. One chat per process. */
static int in_paste;
/* This line's own text follows a paste-end marker (the marker started the line). */
static int after_bracket;
/* The message just read started that way; the next line is a new action. */
static int message_after_bracket;
/* The previous message may still be receiving pieces (not a finished bracketed paste). */
static int follow_paste;
static double last_line_s;

static int is_blank(const char *s) {
    for (; *s; ++s)
        if (*s != ' ' && *s != '\t') return 0;
    return 1;
}

static int is_command(const char *line, const char *a, const char *b) {
    return !strcmp(line, a) || !strcmp(line, b);
}

/* Removes the paste markers from line[0..*len) and tells whether any of it was
 * pasted: text read inside the markers, or a line that starts or ends a paste. */
static int strip_paste_markers(char *line, int *len) {
    int r = 0, w = 0, pasted = in_paste;
    after_bracket = 0;
    while (r < *len) {
        if (!strncmp(line + r, PASTE_START, MARKER_LEN)) {
            in_paste = pasted = 1;
            r += MARKER_LEN;
        } else if (!strncmp(line + r, PASTE_END, MARKER_LEN)) {
            if (!w) { /* the end of a paste that came before this line's own text */
                pasted = 0;
                after_bracket = 1;
            }
            in_paste = 0;
            r += MARKER_LEN;
        } else {
            pasted |= in_paste;
            line[w++] = line[r++];
        }
    }
    line[w] = 0;
    *len = w;
    return pasted || in_paste;
}

static int read_line(char *buf, size_t cap, int *cut, int *pasted) {
    int len = read_line_utf8(buf, cap, cut);
    if (len >= 0 && strip_paste_markers(buf, &len)) *pasted = 1;
    return len;
}

/* One message from the user: a line plus the lines pasted along with it. A
 * pasted "!" line is text for the model, never a command. A paste shows as:
 *  - the terminal's paste markers, where there are any (bracketed paste);
 *  - lines arriving within PASTE_MS of each other: nobody types that fast;
 *  - text already waiting when the prompt shows, so not typed in answer to it
 *    (the rest of a paste that came in pieces, or typing ahead);
 *  - a line that follows the previous message within PASTE_FOLLOW_MS, when that
 *    message was not a finished bracketed paste. A fast reply shows the prompt
 *    again before the next piece arrives; a person does not type a new command
 *    that soon. A line that begins at the paste-end marker is a new action.
 * Piped input stays one message per line. */
static int read_message(const ChatContext *c, int *truncated, int *pasted) {
    int len, resumed;
    *pasted = c->terminal && input_pending(0);
    len = read_line(c->line, c->line_cap, truncated, pasted);
    message_after_bracket = 0;
    if (len < 0 || !c->terminal) return len;
    resumed = after_bracket;
    message_after_bracket = resumed;
    if (!*pasted && follow_paste && !resumed && (now_seconds() - last_line_s) * 1000.0 < PASTE_FOLLOW_MS)
        *pasted = 1;
    while (input_pending(PASTE_MS)) {
        size_t room = c->line_cap - (size_t)len;
        char spill[256];
        int more, cut;
        *pasted = 1;
        if (room < LINE_ROOM) { /* full: the rest of the paste is read and dropped */
            if (read_line(spill, sizeof(spill), &cut, pasted) < 0) break;
            *truncated = 1;
            continue;
        }
        c->line[len] = '\n';
        more = read_line(c->line + len + 1, room - 1, &cut, pasted);
        if (more < 0) {
            c->line[len] = 0;
            break;
        }
        len += 1 + more;
        *truncated |= cut;
    }
    last_line_s = now_seconds();
    return len;
}

/* The last recipe shown (recipes.h): "/rodar" runs it. */
static const char *last_recipe;

/* Answers a request that a recipe covers, without the model: the command
 * checked for this shell, and how to run it. Returns 1 when it answered. The
 * model does not see this exchange. */
static int recipe_reply(const ChatContext *c, int truncated) {
    Recipe r;
    char text[2048];
    int n;
    if (!c->shell || truncated || !recipe_find(c->line, c->shell->kind, recipe_host_os(), &r)) return 0;
    n = snprintf(text, sizeof(text), "Comando para ver %s no %s:\n\n    %s\n\n%s\n", r.topic, c->shell->name, r.command,
                 c->run_commands ? "Digite /rodar para executá-lo."
                                 : "Para executá-lo, copie a linha para o seu terminal (ou inicie o chat com --shell-escape "
                                   "e digite /rodar).");
    if (n < 0 || (size_t)n >= sizeof(text)) return 0;
    output_bytes(c->out, (const unsigned char *)text, (uint32_t)n);
    output_finish(c->out);
    if (fflush(c->out->f)) die("output flush failed");
    last_recipe = r.command;
    return 1;
}

#define ANSWER_MAX 64

/* In production and in the conservative mode, a command that does not only read (risco.h: muda, destrói or
 * desconhecido) runs only after "sim" typed in answer to the question, which shows the command, this machine and
 * the reason. Never from piped input, the end of input or a paste (the answer was already waiting, came inside
 * paste markers, or more lines came with it). A command the model wrote (`from_model`) is asked about in
 * development too when it does not only read, and always in production. Returns 1 when it may run. */
static int confirmed(const ChatContext *c, const PapelLido *papel, const char *command, int from_model) {
    RiscoAchado a;
    char machine[256], answer[ANSWER_MAX];
    int len, cut = 0, pasted;
    double asked;
    const int production = papel_age_como_producao(papel->papel);
    if (!production && (!from_model || risco_roda_sozinho(command, c->shell->kind))) return 1;
    risco_classificar(command, c->shell->kind, &a);
    if (a.risco == RISCO_LEITURA && !from_model) return 1;
    machine_name(machine, sizeof(machine));
    fprintf(stderr, "%s %s %s: %s.\n  máquina: %s\n  comando: ", papel_marca(papel->papel),
            from_model ? "O modelo propôs este comando, que" : "Este comando", risco_nome(a.risco), a.motivo, machine);
    /* a control byte (ESC, CR) could rewrite the lines the person decides by */
    for (; *command; ++command) fputc((unsigned char)*command < 0x20 || *command == 0x7f ? '?' : *command, stderr);
    fputc('\n', stderr);
    if (!c->terminal) {
        fputs("(a entrada não é um terminal, e um comando assim só roda com \"sim\" digitado: não executado)\n", stderr);
        return 0;
    }
    fputs("Digite sim para executar (qualquer outra resposta cancela): ", stderr);
    fflush(stderr);
    asked = now_seconds();
    pasted = input_pending(0); /* typed ahead, or pasted before the question showed */
    len = read_line(answer, sizeof(answer), &cut, &pasted);
    /* a paste that came in pieces, with no paste markers (an old console, a slow ssh): too soon to be typed */
    if (len >= 0 && (now_seconds() - asked) * 1000.0 < CONFIRM_MS) pasted = 1;
    if (len < 0) {
        fputs("\n(fim da entrada: não executado)\n", stderr);
        return 0;
    }
    if (input_pending(PASTE_MS)) pasted = 1; /* more lines came with it: the answer is part of a paste */
    if (pasted) {
        fputs("(resposta colada: não executado; a confirmação precisa ser digitada)\n", stderr);
        follow_paste = 1; /* the rest of that paste is not a new command either */
        last_line_s = now_seconds();
        return 0;
    }
    if (cut || strcmp(answer, "sim")) {
        fputs("(cancelado: não executado)\n", stderr);
        return 0;
    }
    return 1;
}

/* "/manual PERGUNTA": the Manual mode's fixed answer (manual.h), without the model, which does not see
 * the exchange. Nothing runs, and /rodar does not run it either. Returns 1 when the line was one. */
static int manual_line(const ChatContext *c) {
    char reply[2048];
    size_t n;
    if (strncmp(c->line, "/manual", 7) || (c->line[7] && c->line[7] != ' ')) return 0;
    n = manual_reply_text(c->line[7] ? c->line + 8 : "", manual_host_os(), reply, sizeof(reply));
    if (n >= sizeof(reply)) n = sizeof(reply) - 1;
    output_bytes(c->out, (const unsigned char *)reply, (uint32_t)n);
    output_finish(c->out);
    if (fflush(c->out->f)) die("output flush failed");
    last_recipe = NULL;
    return 1;
}

/* "/rodar": runs the last recipe, only when typed (a pasted line runs nothing). */
static void run_recipe(const ChatContext *c, const PapelLido *papel, int pasted) {
    if (!c->shell) fputs("(comandos desligados: sem shell para o !)\n", stderr);
    else if (!c->run_commands) fputs("(/rodar desligado: o chat só executa comandos quando é iniciado com --shell-escape)\n", stderr);
    else if (pasted) fputs("(texto colado: /rodar só executa quando é digitado sozinho)\n", stderr);
    else if (!last_recipe) fputs("(nenhum comando sugerido ainda)\n", stderr);
    else {
        fprintf(stderr, "(rodando: %s)\n", last_recipe);
        if (confirmed(c, papel, last_recipe, 0)) shell_execute(c->shell, last_recipe, !c->terminal);
    }
}

struct Reply;

static int has_command_line(const char *text) {
    return text[0] == '!' || strstr(text, "\n!") != NULL;
}

static void run_typed(const ChatContext *c, const PapelLido *papel, struct Reply *r, const char *command);

/* A "!comando" line typed on its own runs in the shell, with --shell-escape, and the model sees what it
 * wrote (run_typed); "!!comando" runs on the terminal itself, and the model sees nothing.
 * Returns 1 when the message was such a line (run, or refused because it was
 * cut or execution is off). */
static int command_line(const ChatContext *c, const PapelLido *papel, struct Reply *r, int truncated, int pasted) {
    const int direct = c->line[0] == '!' && c->line[1] == '!';
    const char *command = c->line + 1 + direct;
    if (!c->shell) return 0;
    if (!c->run_commands) {
        if (pasted || c->line[0] != '!') return 0;
        fputs("(comandos com ! desligados: o chat só executa quando é iniciado com --shell-escape; nada rodou)\n", stderr);
        return 1;
    }
    if (pasted) {
        if (has_command_line(c->line))
            fputs("(texto colado: vai para o modelo como uma mensagem só; um comando com ! só roda quando é digitado "
                  "sozinho)\n", stderr);
        return 0;
    }
    if (c->line[0] != '!') return 0;
    if (truncated) fputs("(comando longo demais: não executado)\n", stderr);
    else if (confirmed(c, papel, command, 0)) {
        if (direct) shell_execute(c->shell, command, !c->terminal);
        else run_typed(c, papel, r, command);
    }
    return 1;
}

/* ---- engine output: replies to stdout, notices to stderr ---------------- */

#define REPLY_KEPT 32768u /* reply bytes kept for the command check; a 512-token reply is far less */
#define WARN_MAX 4u
#if defined(_WIN32)
#  define HOST_SHELL SHELL_POWERSHELL
#else
#  define HOST_SHELL SHELL_POSIX
#endif       /* suggested commands a production warning names */

/* The reply as it is written, kept for the command check at its end. In production (and the conservative mode) the
 * reply still streams, but from the first ``` fence on it is held: at its end the warnings come first, then the
 * commands they are about (plan, phase 1, item 3). */
typedef struct Reply {
    MdTerm md;
    CmdChecker *checker; /* NULL: no check */
    char *text;
    size_t len;
    int full; /* a piece did not fit: the rest is dropped too, so the kept text has no gaps */
    int hold;             /* production: hold the reply from its first fence */
    ShellKind kind;       /* the shell the suggested commands are classified for */
    const char *marca;    /* "[PRODUÇÃO]" or "[conservador]" */
    size_t shown;         /* text[0..shown) went to the terminal */
    int holding;          /* a fence was seen: nothing more is shown until the end */
    int line_decided;     /* the line at `shown` cannot be a fence */
    ChatStats *stats;     /* first_visible_seconds, of the first message */
    int silent;           /* only kept in text: the runtime reads this reply, the user does not see it */
    int ended;            /* replies that ended while silent: a tool call, also a refused one, brings another */
    double sent;          /* when the message went to the model; 0: its first byte was already seen */
} Reply;

/* Bytes the user sees. The first ones after the first message are what the bench calls the first visible byte:
 * tool calls and the hold before a fence are not visible. */
static void visible(Reply *r, const unsigned char *bytes, uint32_t n) {
    if (n && r->sent > 0) {
        if (r->stats && r->stats->first_visible_seconds == 0) r->stats->first_visible_seconds = now_seconds() - r->sent;
        r->sent = 0;
    }
    mdterm_bytes(&r->md, bytes, n);
}

static void show(Reply *r, size_t upto) {
    if (upto <= r->shown) return;
    visible(r, (const unsigned char *)r->text + r->shown, (uint32_t)(upto - r->shown));
    r->shown = upto;
}

/* Shows what cannot start a fence: whole lines, and the start of a line once it is clearly not "```" (so the reply
 * still streams word by word). Stops at a fence line. */
static void release(Reply *r) {
    while (!r->holding && r->shown < r->len) {
        size_t i;
        if (!r->line_decided) {
            size_t p = r->shown, ticks = 0;
            while (p < r->len && (r->text[p] == ' ' || r->text[p] == '\t')) ++p;
            while (p < r->len && r->text[p] == '`' && ticks < 3) ++p, ++ticks;
            if (ticks == 3) {
                r->holding = 1;
                return;
            }
            if (p == r->len) return; /* blanks or backticks so far: it may still become a fence */
            r->line_decided = 1;
        }
        for (i = r->shown; i < r->len && r->text[i] != '\n'; ++i) {
        }
        if (i < r->len) {
            show(r, i + 1);
            r->line_decided = 0;
        } else {
            show(r, r->len);
        }
    }
}

static void reply_text(void *ctx, const unsigned char *bytes, uint32_t n) {
    Reply *r = (Reply *)ctx;
    if (r->silent) {
        if (n > REPLY_KEPT - r->len) r->full = 1;
        if (r->full) return;
        memcpy(r->text + r->len, bytes, n);
        r->len += n;
        return;
    }
    if (!r->hold) {
        visible(r, bytes, n);
        if (fflush(r->md.out->f)) die("output flush failed");
        if (!r->checker || r->full) return;
        if (n > REPLY_KEPT - r->len) {
            r->full = 1;
            return;
        }
        memcpy(r->text + r->len, bytes, n);
        r->len += n;
        return;
    }
    if (r->full || n > REPLY_KEPT - r->len) { /* too long to hold: show it all, as without the hold */
        if (!r->full) {
            if (r->holding) /* the block shows before the check: say so instead of keeping quiet */
                fprintf(stderr, "\n%s Resposta longa demais para reter: confira cada comando antes de rodar.\n",
                        r->marca);
            show(r, r->len);
        }
        r->full = 1;
        r->holding = 0;
        visible(r, bytes, n);
    } else {
        memcpy(r->text + r->len, bytes, n);
        r->len += n;
        release(r);
    }
    if (fflush(r->md.out->f)) die("output flush failed");
}

/* A command line of a fenced block, without a prompt ("$ ", "# " is a comment, "PS C:\x> "). 0: not a command;
 * -1: a command too long for out. */
static int command_of(const char *line, size_t n, char *out, size_t cap) {
    size_t i = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i + 1 < n && line[i] == '$' && line[i + 1] == ' ') i += 2;
    else if (i + 3 < n && !strncmp(line + i, "PS ", 3)) {
        size_t k;
        for (k = i; k + 1 < n && !(line[k] == '>' && line[k + 1] == ' '); ++k) {
        }
        if (k + 1 < n) i = k + 2;
    }
    while (n > i && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '\r')) --n;
    if (i >= n || line[i] == '#') return 0;
    if (n - i >= cap) return -1;
    memcpy(out, line + i, n - i);
    out[n - i] = 0;
    return 1;
}

/* The model's text in a warning: a control byte (ESC, CR) could rewrite the line the warning is on. */
static void printable(char *s) {
    for (; *s; ++s)
        if ((unsigned char)*s < 0x20 || *s == 0x7f) *s = '?';
}

/* The shell a fence names (```powershell), or fallback. A model on a Linux machine still writes PowerShell when it is
 * asked for it, and Remove-Item read as sh is only an unknown program. */
static ShellKind fence_shell(const char *tag, size_t n, ShellKind fallback) {
    static const struct {
        const char *name;
        ShellKind kind;
    } names[] = {{"powershell", SHELL_POWERSHELL}, {"pwsh", SHELL_POWERSHELL}, {"ps1", SHELL_POWERSHELL},
                 {"cmd", SHELL_CMD}, {"bat", SHELL_CMD}, {"batch", SHELL_CMD},
                 {"bash", SHELL_POSIX}, {"sh", SHELL_POSIX}, {"zsh", SHELL_POSIX}, {"shell", SHELL_POSIX}};
    size_t i, len = 0;
    char low[16];
    while (len < n && len + 1 < sizeof(low) && tag[len] > ' ') {
        low[len] = (char)(tag[len] >= 'A' && tag[len] <= 'Z' ? tag[len] + 32 : tag[len]);
        ++len;
    }
    low[len] = 0;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(low, names[i].name)) return names[i].kind;
    return fallback;
}

/* Production: names the suggested commands that change or destroy, from this classifier alone, so the warning is
 * there even when the check's shell is missing or fails. */
static void warn_local(const Reply *r) {
    size_t p = 0, warned = 0, more = 0;
    int fenced = 0;
    ShellKind block = r->kind;
    while (p < r->len) {
        size_t e = p, s = p;
        char command[1024];
        int got = 0;
        while (e < r->len && r->text[e] != '\n') ++e;
        while (s < e && (r->text[s] == ' ' || r->text[s] == '\t')) ++s;
        if (e - s >= 3 && !strncmp(r->text + s, "```", 3)) {
            fenced = !fenced;
            block = fence_shell(r->text + s + 3, e - s - 3, r->kind);
        }
        else if (fenced && (got = command_of(r->text + p, e - p, command, sizeof(command))) != 0) {
            RiscoAchado a;
            if (got < 0) {
                fprintf(stderr, "\n%s Atenção: um comando longo demais para conferir; leia-o inteiro antes de rodar.\n",
                        r->marca);
                p = e + 1;
                continue;
            }
            risco_classificar(command, r->kind, &a);
            if (block != r->kind) { /* the worse of the two: it may be run in either */
                RiscoAchado b;
                risco_classificar(command, block, &b);
                if (b.risco > a.risco) a = b;
            }
            printable(command);
            if (a.risco >= RISCO_MUDA) {
                if (warned == WARN_MAX) ++more;
                else {
                    if (!warned) fprintf(stderr, "\n%s Atenção, antes de rodar o que vem a seguir:\n", r->marca);
                    fprintf(stderr, "  %s: %s (%s)\n", command, risco_nome(a.risco), a.motivo);
                    ++warned;
                }
            }
        }
        p = e + 1;
    }
    if (more) fprintf(stderr, "  e mais %u comando(s) que mudam o sistema\n", (unsigned)more);
}

static void reply_end(void *ctx) {
    Reply *r = (Reply *)ctx;
    char notice[CMDCHECK_NOTICE_MAX];
    if (r->silent) {
        ++r->ended;
        return;
    }
    if (!r->hold) mdterm_finish(&r->md);
    else if (r->holding) warn_local(r);
    if (r->checker && r->len && cmdcheck_reply(r->checker, r->text, r->len, notice, sizeof(notice)))
        fprintf(stderr, "\n%s", notice);
    if (r->hold) {
        if (r->holding) fputc('\n', stderr);
        fflush(stderr);
        show(r, r->len);
        mdterm_finish(&r->md);
        if (fflush(r->md.out->f)) die("output flush failed");
    }
    r->len = r->shown = 0;
    r->full = r->holding = r->line_decided = 0;
}

/* Starts the check's PowerShell after the system prompt, so it warms up while
 * the user types instead of competing with the prefill, and before the banner:
 * starting it takes a moment, and a line typed after the banner but before the
 * prompt would be read as typed ahead (a paste). Returns 0 with a reason in err. */
static int start_check(const ChatContext *c, Reply *r, char *err, size_t cap) {
    if (!c->check_shell) return 1;
    if (!r->text) {
        snprintf(err, cap, "sem memória");
        return 0;
    }
    return (r->checker = cmdcheck_start(c->check_shell, 1, err, cap)) != NULL;
}

/* ---- the command book ----------------------------------------------------- */

/* Sends the message, after the examples of a manual or of the command book
 * when it matches one (context_prefix). `message` has room for line_cap +
 * CONTEXT_PREFIX_MAX bytes; NULL: neither. Returns what engine_send returns
 * (-1: sm_last_error()). */
static int send_message(const ChatContext *c, char *message, int len) {
    char note[160];
    size_t prefix;
    if (!message ||
        (prefix = context_prefix(c->tldr, c->book, c->book_shell, c->line, message, CONTEXT_PREFIX_MAX, note,
                                 sizeof(note))) == 0) {
        return engine_send(c->engine, c->line, (uint32_t)len);
    }
    memcpy(message + prefix, c->line, (size_t)len + 1);
    fprintf(stderr, "%s\n", note);
    return engine_send_prefixed(c->engine, message, (uint32_t)(prefix + (size_t)len), (uint32_t)prefix);
}

/* ---- logs: /ler and /analisar --------------------------------------------- */

#define LOG_PATH_MAX 4096
#define LOG_QUESTION "Explique em poucas linhas o que há de errado neste log e o que verificar primeiro."
#define OUTPUT_QUESTION "Explique em poucas linhas o que esta saída mostra e aponte o que parecer errado."

/* The text after "/ler" or "/analisar" when the line is that command; else NULL. */
static const char *after_command(const char *line, const char *name) {
    const size_t n = strlen(name);
    if (strncmp(line, name, n) || (line[n] && line[n] != ' ' && line[n] != '\t')) return NULL;
    for (line += n; *line == ' ' || *line == '\t'; ++line) {
    }
    return line;
}

/* A title cut in the middle of a character loses the rest of it. */
static void whole_characters(char *s) {
    size_t n = strlen(s), i = n;
    while (i && ((unsigned char)s[i - 1] & 0xc0) == 0x80) --i;
    if (i && (unsigned char)s[i - 1] >= 0xc0) {
        const unsigned char lead = (unsigned char)s[i - 1];
        if (n - i + 1 < (lead >= 0xf0 ? 4u : lead >= 0xe0 ? 3u : 2u)) s[i - 1] = 0;
    }
}

/* Sends the raw text as a message. `own`: the question is the user's words, which may ask for a tool. */
static void send_log(const ChatContext *c, Reply *r, const char *title, const FileTail *raw, const char *question, int own) {
    LogMessage m;
    char err[512];
    if (!log_message(c->engine, c->line_cap, LOG_TOKENS_MAX, title, raw, question, &m, err, sizeof(err))) {
        fprintf(stderr, "(nada foi para o modelo: %s)\n", err);
        return;
    }
    if (m.pick.filtered)
        fprintf(stderr, "(%zu linhas; vão para o modelo %zu: as do fim, e antes delas as que falam de erro ou aviso)\n",
                m.pick.lines, m.pick.kept_lines);
    else fprintf(stderr, "(%zu linha%s, inteiro)\n", m.pick.lines, m.pick.lines == 1 ? "" : "s");
    c->engine->pasted = !own;
    r->sent = now_seconds();
    if (engine_send_prefixed(c->engine, m.text, m.len, m.prefix) < 0) die("%s", sm_last_error());
    free(m.text);
}

/* "/ler ARQUIVO [pergunta]": the model reads a file the user names. Nothing runs, so a path that was
 * dropped on the terminal (which pastes it) is fine; a block of pasted lines is not a command. */
static int read_log(const ChatContext *c, Reply *r, int truncated) {
    const char *args = after_command(c->line, "/ler"), *question, *name, *s;
    char path[LOG_PATH_MAX], home[LOG_PATH_MAX], title[256], err[512];
    FileTail raw;
    if (!args || strchr(c->line, '\n')) return 0;
    if (truncated || !log_arguments(args, home_directory(home, sizeof(home)) ? home : NULL, path, sizeof(path), &question)) {
        fputs("(use: /ler ARQUIVO pergunta; o caminho vai entre aspas quando tem espaços)\n", stderr);
        return 1;
    }
    if (!read_file_tail(path, LOG_READ_MAX, &raw, err, sizeof(err))) {
        fprintf(stderr, "(não consegui ler %s: %s)\n", path, err);
        return 1;
    }
    if (raw.cut) fprintf(stderr, "(arquivo de %.0f MB: só os últimos %u MB foram lidos)\n", (double)raw.size / 1048576.0,
                         LOG_READ_MAX >> 20);
    for (name = s = path; *s; ++s)
        if (*s == '/' || *s == '\\') name = s + 1;
    snprintf(title, sizeof(title), "Conteúdo do arquivo %.180s", name);
    whole_characters(title);
    send_log(c, r, title, &raw, *question ? question : LOG_QUESTION, *question != 0);
    free(raw.data);
    return 1;
}

/* "/analisar COMANDO": runs it like "!COMANDO", with the same confirmation, and sends what it wrote to the
 * model. "!" alone never does: the user chooses, by the command, what the model sees. */
static int analyze_command(const ChatContext *c, const PapelLido *papel, Reply *r, int truncated, int pasted) {
    const char *command = after_command(c->line, "/analisar");
    char title[256], shown[168];
    Capture copy;
    FileTail raw;
    int status = 0;
    if (!command) return 0;
    if (pasted) fputs("(texto colado: /analisar só executa quando é digitado sozinho)\n", stderr);
    else if (!c->shell || !c->run_commands)
        fputs("(/analisar desligado: o chat só executa comandos quando é iniciado com --shell-escape; nada rodou)\n", stderr);
    else if (truncated) fputs("(comando longo demais: não executado)\n", stderr);
    else if (!*command) fputs("(use: /analisar COMANDO; ele roda, e a saída vai para o modelo)\n", stderr);
    else if (confirmed(c, papel, command, 0)) {
        memset(&copy, 0, sizeof(copy));
        memset(&raw, 0, sizeof(raw));
        if (shell_execute_copy(c->shell, command, !c->terminal, &copy, &status)) {
            if (copy.cut) fputs("(a saída passou do limite: só o começo vai para o modelo)\n", stderr);
            raw.data = (unsigned char *)copy.data;
            raw.n = copy.len;
            raw.size = copy.len;
            snprintf(shown, sizeof(shown), "%.160s", command);
            whole_characters(shown);
            snprintf(title, sizeof(title), "Saída do comando `%s` (código de saída %d)", shown, status);
            if (!copy.len) fputs("(o comando não escreveu nada: não há o que analisar)\n", stderr);
            else send_log(c, r, title, &raw, OUTPUT_QUESTION, 0);
        }
        free(copy.data);
    }
    return 1;
}

/* ---- "!comando": the model sees the output, and corrects a command that failed ------------- */

#define FIX_TRIES 3
#define FIX_COMMAND_MAX 1024
#define UNASKED_SECONDS 20u /* a correction that ran without a question does not hold the chat (tail -f) */
#define SEEN_TOKENS_MAX 400u /* an output that goes with the next question: every token of it delays that answer */
#define LAST_ERROR_LINES 6

typedef struct Attempt {
    char command[FIX_COMMAND_MAX];
    int status;
    Capture copy;
} Attempt;

/* The last "!comando" and the corrections tried after it, for /detalhes. */
static Attempt attempts[1 + FIX_TRIES];
static int attempt_count;
/* The output of the last command that worked goes with the next question. */
static int output_pending;

static void forget_attempts(void) {
    int i;
    for (i = 0; i < attempt_count; ++i) free(attempts[i].copy.data);
    memset(attempts, 0, sizeof(attempts));
    attempt_count = output_pending = 0;
}

static void raw_of(const Capture *copy, FileTail *raw) {
    memset(raw, 0, sizeof(*raw));
    raw->data = (unsigned char *)copy->data;
    raw->n = copy->len;
    raw->size = copy->len;
}

static void command_title(char *out, size_t cap, const char *what, const Attempt *a) {
    char shown[168];
    snprintf(shown, sizeof(shown), "%.160s", a->command);
    whole_characters(shown);
    snprintf(out, cap, "%s `%s` (código de saída %d)", what, shown, a->status);
}

/* Prints an output already captured: raw, as the terminal would have got it, or only its last lines. */
static void print_output(const Capture *copy, int last_lines) {
    char *text, err[256];
    size_t len, from;
    if (!copy->len || !log_decode((const unsigned char *)copy->data, copy->len, NULL, 0, &text, &len, err, sizeof(err)))
        return;
    for (from = last_lines ? len : 0; from > 0; --from)
        if (text[from - 1] == '\n' && !--last_lines) break;
    fwrite(text + from, 1, len - from, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    free(text);
}

/* The one command of a reply: the only command line of its fenced blocks, or a reply of a single line, with or
 * without backticks, that does not end as a sentence does. 0 when there is none, or more than one (the runtime does not choose). */
static int only_command(const char *text, size_t n, char *out, size_t cap) {
    size_t p = 0;
    int fenced = 0, found = 0;
    char line[FIX_COMMAND_MAX];
    while (n && (text[n - 1] == '\n' || text[n - 1] == ' ')) --n;
    if (n && !memchr(text, '\n', n)) {
        const int ticks = n > 2 && text[0] == '`' && text[n - 1] == '`';
        if (!ticks && strchr(".:?!", text[n - 1])) return 0;
        return command_of(text + ticks, n - 2 * (size_t)ticks, out, cap) == 1;
    }
    while (p < n) {
        size_t e = p, s;
        int got;
        while (e < n && text[e] != '\n') ++e;
        for (s = p; s < e && (text[s] == ' ' || text[s] == '\t'); ++s) {
        }
        if (e - s >= 3 && !strncmp(text + s, "```", 3)) fenced = !fenced;
        else if (fenced && (got = command_of(text + p, e - p, line, sizeof(line))) != 0) {
            if (got < 0 || ++found > 1 || strlen(line) >= cap) return 0;
            strcpy(out, line);
        }
        p = e + 1;
    }
    return found == 1;
}

/* The real names similar to those of the failed command that do not exist here, as the command check
 * (cmdcheck.h) finds them. "" without a check or with nothing missing. */
static void known_names(const Reply *r, const Attempt *failed, ShellKind kind, char *out, size_t cap) {
    char block[FIX_COMMAND_MAX + 32], notes[CMDCHECK_NOTICE_MAX];
    char *line = notes, *next;
    size_t used = 0;
    int n;
    out[0] = 0;
    if (!r->checker) return;
    n = snprintf(block, sizeof(block), "```%s\n%s\n```\n",
                 kind == SHELL_POWERSHELL ? "powershell" : kind == SHELL_CMD ? "cmd" : "sh", failed->command);
    if (n < 0 || (size_t)n >= sizeof(block) || !cmdcheck_reply(r->checker, block, (size_t)n, notes, sizeof(notes))) return;
    for (; line; line = next) {
        const char *similar;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        similar = strstr(line, "Parecidos: ");
        if (!similar) continue;
        n = snprintf(out + used, cap - used, "%s ", similar + strlen("Parecidos: "));
        if (n < 0 || (size_t)n >= cap - used) {
            out[used] = 0;
            return;
        }
        used += (size_t)n;
    }
}

/* Asks the model for the corrected command, without showing the reply. 1 with the command in out; 0 when the
 * reply has no single command. -1 when nothing could be asked. */
static int ask_correction(const ChatContext *c, Reply *r, const Attempt *failed, char *out, size_t cap) {
    char title[256], names[400], question[600 + FIX_COMMAND_MAX], err[512];
    LogMessage m;
    FileTail raw;
    int rc, got;
    if (!r->text) return -1;
    raw_of(&failed->copy, &raw);
    command_title(title, sizeof(title), "Erro do comando", failed);
    known_names(r, failed, c->shell->kind, names, sizeof(names));
    snprintf(question, sizeof(question),
             "%s%s%sEscreva o comando inteiro `%s` corrigido para o %s. Responda só com o comando, em uma linha.",
             *names ? "Nomes que existem aqui: " : "", names, *names ? "\n" : "", failed->command, c->shell->name);
    if (!log_message(c->engine, c->line_cap, SEEN_TOKENS_MAX, title, &raw, question, &m, err, sizeof(err))) {
        fprintf(stderr, "(o modelo não viu o erro: %s)\n", err);
        return -1;
    }
    c->engine->pasted = 1; /* a number in the error is not a sum to work out */
    r->silent = 1;
    r->ended = 0;
    r->len = 0;
    r->full = 0;
    rc = engine_send_prefixed(c->engine, m.text, m.len, m.prefix);
    r->silent = 0;
    free(m.text);
    if (rc < 0) die("%s", sm_last_error());
    /* Whole, and the only one: with a tool call the text would be of two replies. */
    got = rc && !c->engine->stopped && !c->engine->cut && !r->full && r->ended == 1 ? only_command(r->text, r->len, out, cap) : -1;
    r->len = r->shown = 0; /* nothing of it stays for the next reply */
    r->full = 0;
    return got;
}

/* One line per correction, over the previous one where the terminal allows. */
static void show_try(int number, const char *command) {
    char shown[88];
    snprintf(shown, sizeof(shown), "%.80s", command);
    whole_characters(shown);
    printable(shown);
    if (stderr_color()) fprintf(stderr, "\r\033[K(corrigindo, tentativa %d de %d: %s)", number, FIX_TRIES, shown);
    else fprintf(stderr, "(corrigindo, tentativa %d de %d: %s)\n", number, FIX_TRIES, shown);
    fflush(stderr);
}

static int tried_before(const char *command) {
    int i;
    for (i = 0; i < attempt_count; ++i)
        if (!strcmp(attempts[i].command, command)) return 1;
    return 0;
}

/* The model corrects the command that just failed, up to FIX_TRIES times. The failures in between do not show:
 * only the result that worked, or the last error. */
static void correct_command(const ChatContext *c, const PapelLido *papel, Reply *r) {
    const char *end = stderr_color() ? "\r\033[K" : "";
    char command[FIX_COMMAND_MAX], full[FIX_COMMAND_MAX];
    int i;
    fputs("(falhou; o modelo está lendo o erro para corrigir)", stderr);
    if (!stderr_color()) fputc('\n', stderr);
    fflush(stderr);
    for (i = 1; i <= FIX_TRIES; ++i) {
        Attempt *a;
        const int got = ask_correction(c, r, &attempts[attempt_count - 1], command, sizeof(command));
        fputs(end, stderr);
        if (got < 0) return;
        if (!got) {
            fputs("(o modelo não propôs um comando; pergunte a ele o que houve)\n", stderr);
            break;
        }
        snprintf(full, sizeof(full), "%s", command);
        printable(full);
        if (tried_before(command)) {
            fprintf(stderr, "(o modelo repetiu um comando que já falhou: %s)\n", full);
            break;
        }
        if (!confirmed(c, papel, command, 1)) {
            fprintf(stderr, "(correção proposta, não executada: %s)\n", full);
            return;
        }
        show_try(i, command);
        a = &attempts[attempt_count];
        snprintf(a->command, sizeof(a->command), "%s", command);
        a->copy.quiet = 1;
        if (risco_roda_sozinho(command, c->shell->kind)) a->copy.seconds = UNASKED_SECONDS;
        ++attempt_count;
        /* No stdin: a hidden command must not wait for an answer nobody knows it asked for. */
        if (!shell_execute_copy(c->shell, command, 1, &a->copy, &a->status)) return;
        if (a->copy.timed_out) {
            fprintf(stderr, "%s(parei %s: passou de %u segundos; /detalhes mostra o que saiu)\n", end, full, UNASKED_SECONDS);
            return;
        }
        if (shell_interrupted(a->status)) {
            fprintf(stderr, "%s(interrompido)\n", end);
            return;
        }
        if (!a->status) {
            fprintf(stderr, "%s(corrigido: %s)\n", end, full);
            print_output(&a->copy, 0);
            output_pending = a->copy.len != 0;
            if (i > 1) fprintf(stderr, "(%d tentativa%s antes desta; /detalhes mostra)\n", i - 1,
                               i > 2 ? "s falharam" : " falhou");
            return;
        }
        if (!a->copy.len) break; /* nothing for the model to read */
    }
    fputs(end, stderr);
    if (attempt_count > 1) {
        fprintf(stderr, "(não consegui corrigir: %d tentativa%s; o último erro foi este, e /detalhes mostra todos)\n",
                attempt_count - 1, attempt_count > 2 ? "s falharam" : " falhou");
        print_output(&attempts[attempt_count - 1].copy, LAST_ERROR_LINES);
    }
}

static void run_typed(const ChatContext *c, const PapelLido *papel, Reply *r, const char *command) {
    Attempt *a = &attempts[0];
    forget_attempts();
    while (*command == ' ' || *command == '\t') ++command;
    if (strlen(command) >= sizeof(a->command)) { /* too long to correct or to quote: as before */
        shell_execute(c->shell, command, !c->terminal);
        return;
    }
    strcpy(a->command, command);
    if (!shell_execute_copy(c->shell, command, !c->terminal, &a->copy, &a->status)) {
        forget_attempts();
        return;
    }
    attempt_count = 1;
    if (!a->status) output_pending = a->copy.len != 0;
    /* Failing without a word (exit 1, a grep that found nothing) gives the model nothing to correct from. */
    else if (a->copy.len && !shell_interrupted(a->status)) correct_command(c, papel, r);
}

/* "/detalhes": every attempt of the last "!comando", with its output. */
static void show_details(void) {
    int i;
    if (!attempt_count) fputs("(nenhum comando com ! nesta conversa)\n", stderr);
    for (i = 0; i < attempt_count; ++i) {
        char shown[FIX_COMMAND_MAX];
        strcpy(shown, attempts[i].command);
        printable(shown);
        fprintf(stderr, "--- %s: %s (código de saída %d)\n", i ? "correção" : "comando", shown, attempts[i].status);
        print_output(&attempts[i].copy, 0);
    }
}

/* The question after a "!comando" that worked takes its output along. 1 when it was sent. */
static int send_with_output(const ChatContext *c, Reply *r, int pasted) {
    const Attempt *a;
    char title[256], err[512];
    LogMessage m;
    FileTail raw;
    if (!output_pending) return 0;
    output_pending = 0;
    a = &attempts[attempt_count - 1];
    raw_of(&a->copy, &raw);
    command_title(title, sizeof(title), "Saída do comando", a);
    if (!log_message(c->engine, c->line_cap, SEEN_TOKENS_MAX, title, &raw, c->line, &m, err, sizeof(err))) return 0;
    fputs("(a saída do último comando vai junto da pergunta)\n", stderr);
    c->engine->pasted = pasted;
    r->sent = now_seconds();
    if (engine_send_prefixed(c->engine, m.text, m.len, m.prefix) < 0) die("%s", sm_last_error());
    free(m.text);
    return 1;
}

static void notice(void *ctx, const char *line) {
    (void)ctx;
    fprintf(stderr, "%s\n", line);
}

void chat_run(const ChatContext *c) {
    Engine *e = c->engine;
    PapelLido papel;
    Reply reply;
    char check_err[256], *message = NULL;
    int checking;
    papel_do_ambiente(&papel);
    memset(&reply, 0, sizeof(reply));
    mdterm_init(&reply.md, c->out, c->terminal && stdout_color());
    e->sink.ctx = &reply;
    reply.stats = &e->stats;
    e->sink.text = reply_text;
    e->sink.reply_end = reply_end;
    e->sink.notice = notice;
    sm_check(engine_start(e));
    reply.text = (char *)malloc(REPLY_KEPT);
    checking = start_check(c, &reply, check_err, sizeof(check_err));
    if (papel_age_como_producao(papel.papel)) {
        reply.hold = 1;
        reply.marca = papel_marca(papel.papel);
        reply.kind = c->shell ? c->shell->kind : c->check_shell ? c->check_shell->kind : HOST_SHELL;
        if (!reply.text) {
            reply.hold = 0;
            fputs("(aviso antes dos comandos desligado: sem memória)\n", stderr);
        }
    }
    if ((c->book || c->tldr) && (message = (char *)malloc((size_t)c->line_cap + CONTEXT_PREFIX_MAX)) == NULL)
        fputs("(livro de comandos e manuais desligados: sem memória)\n", stderr);
    if (c->terminal) {
        terminal_input_unbuffered();
        bracketed_paste_start();
    }
    fprintf(stderr, "smolmoe " SMOLMOE_VERSION " - chat local. Digite sua mensagem; /limpar reinicia, /sair encerra, "
                    "/manual PERGUNTA responde sem o modelo.\n");
    if (e->tools) {
        char names[128];
        tools_on_offer(names, sizeof(names));
        fprintf(stderr, "Ferramentas: %s.\n", names);
    }
    if (c->shell && c->run_commands)
        fprintf(stderr, "Comandos: !comando roda no %s, e o modelo vê a saída e tenta corrigir o que falhar; !!comando roda sem o "
                "modelo ver; /rodar executa o comando sugerido.\n", c->shell->name);
    else if (c->shell)
        fprintf(stderr, "Comandos sugeridos são só para ler; !comando e /rodar executam no %s só com --shell-escape.\n",
                c->shell->name);
    fprintf(stderr, "Logs: /ler ARQUIVO pergunta manda um arquivo ao modelo%s.\n",
            c->shell && c->run_commands ? "; /analisar COMANDO roda e manda a saída" : "");
    if (reply.checker)
        fprintf(stderr,
                "Conferência: os comandos das respostas são procurados no %s desta máquina (nada da resposta roda).\n",
                c->check_shell->name);
    else if (!checking)
        fprintf(stderr, "(conferência dos comandos desligada: %s)\n", check_err);
    if (message && c->book)
        fprintf(stderr, "Livro de comandos: perguntas de manutenção levam ao modelo exemplos reais de %s.\n",
                book_shell_name(c->book_shell));
    if (message && c->tldr)
        fprintf(stderr, "Manuais: %d páginas; um comando citado leva os exemplos dele ao modelo.\n",
                tldr_page_count(c->tldr));
    papel_anunciar(&papel, stderr_color(), stderr);
    for (;;) {
        int len, truncated, pasted;
        fprintf(stderr, "\n%s > ", papel_marca(papel.papel));
        fflush(stderr);
        len = read_message(c, &truncated, &pasted);
        if (len < 0 || is_command(c->line, "/sair", "/exit")) break;
        if (is_blank(c->line)) {
            if (message_after_bracket) follow_paste = 0; /* a paste-end marker on its own line */
            continue;
        }
        if (truncated)
            fprintf(stderr, "(mensagem cortada em %d bytes; aumente --context para mensagens maiores)\n", len);
        if (is_command(c->line, "/limpar", "/reset")) {
            engine_reset(e);
            forget_attempts();
            last_recipe = NULL;
            follow_paste = 0;
            fputs("(conversa reiniciada)\n", stderr);
            continue;
        }
        if (!truncated && manual_line(c)) {
            follow_paste = 0;
            continue;
        }
        if (is_command(c->line, "/detalhes", "/details")) {
            show_details();
            follow_paste = 0;
            continue;
        }
        if (read_log(c, &reply, truncated) || analyze_command(c, &papel, &reply, truncated, pasted)) {
            last_recipe = NULL;
            follow_paste = 0;
            continue;
        }
        if (command_line(c, &papel, &reply, truncated, pasted)) {
            follow_paste = 0;
            continue;
        }
        if (is_command(c->line, "/rodar", "/run")) {
            run_recipe(c, &papel, pasted);
            follow_paste = 0;
            continue;
        }
        /* Pasted text (a log) goes to the model, as it forces no tool: a recipe would answer without reading it. */
        if (!pasted && recipe_reply(c, truncated)) {
            follow_paste = !message_after_bracket;
            continue;
        }
        last_recipe = NULL; /* /rodar runs only the answer to the question just asked */
        if (send_with_output(c, &reply, pasted)) {
            follow_paste = !message_after_bracket;
            continue;
        }
        e->pasted = pasted; /* a pasted log line forces no tool */
        reply.sent = now_seconds();
        if (send_message(c, message, len) < 0) die("%s", sm_last_error());
        follow_paste = !message_after_bracket;
    }
    cmdcheck_stop(reply.checker);
    forget_attempts();
    free(reply.text);
    free(message);
}
