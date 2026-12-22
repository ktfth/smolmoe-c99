#include "chat.h"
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
 * paste markers, or more lines came with it). Returns 1 when it may run. */
static int confirmed(const ChatContext *c, const PapelLido *papel, const char *command) {
    RiscoAchado a;
    char machine[256], answer[ANSWER_MAX];
    int len, cut = 0, pasted;
    double asked;
    if (!papel_age_como_producao(papel->papel)) return 1;
    risco_classificar(command, c->shell->kind, &a);
    if (a.risco == RISCO_LEITURA) return 1;
    machine_name(machine, sizeof(machine));
    fprintf(stderr, "%s Este comando %s: %s.\n  máquina: %s\n  comando: %s\n", papel_marca(papel->papel),
            risco_nome(a.risco), a.motivo, machine, command);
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
        if (confirmed(c, papel, last_recipe)) shell_execute(c->shell, last_recipe, !c->terminal);
    }
}

static int has_command_line(const char *text) {
    return text[0] == '!' || strstr(text, "\n!") != NULL;
}

/* A "!comando" line typed on its own runs in the shell, with --shell-escape.
 * Returns 1 when the message was such a line (run, or refused because it was
 * cut or execution is off). */
static int command_line(const ChatContext *c, const PapelLido *papel, int truncated, int pasted) {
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
    else if (confirmed(c, papel, c->line + 1)) shell_execute(c->shell, c->line + 1, !c->terminal);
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
    r->text = (char *)malloc(REPLY_KEPT);
    if (!r->text) {
        snprintf(err, cap, "sem memória");
        return 0;
    }
    if ((r->checker = cmdcheck_start(c->check_shell, 1, err, cap)) != NULL) return 1;
    free(r->text);
    r->text = NULL;
    return 0;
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
    checking = start_check(c, &reply, check_err, sizeof(check_err));
    if (papel_age_como_producao(papel.papel)) {
        reply.hold = 1;
        reply.marca = papel_marca(papel.papel);
        reply.kind = c->shell ? c->shell->kind : c->check_shell ? c->check_shell->kind : HOST_SHELL;
        if (!reply.text && (reply.text = (char *)malloc(REPLY_KEPT)) == NULL) {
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
        fprintf(stderr, "Comandos: !comando roda no %s; /rodar executa o comando sugerido.\n", c->shell->name);
    else if (c->shell)
        fprintf(stderr, "Comandos sugeridos são só para ler; !comando e /rodar executam no %s só com --shell-escape.\n",
                c->shell->name);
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
        fprintf(stderr, "Manuais: %d páginas (tldr-pages); um comando citado leva os exemplos dele ao modelo.\n",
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
            last_recipe = NULL;
            follow_paste = 0;
            fputs("(conversa reiniciada)\n", stderr);
            continue;
        }
        if (!truncated && manual_line(c)) {
            follow_paste = 0;
            continue;
        }
        if (command_line(c, &papel, truncated, pasted)) {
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
        e->pasted = pasted; /* a pasted log line forces no tool */
        reply.sent = now_seconds();
        if (send_message(c, message, len) < 0) die("%s", sm_last_error());
        follow_paste = !message_after_bracket;
    }
    cmdcheck_stop(reply.checker);
    free(reply.text);
    free(message);
}
