/* Interactive multi-turn chat (ChatML) over stdin/stdout: reads the user's
 * messages and drives the conversation engine (engine.h). Replies go to
 * stdout, the runtime's notices to stderr. */
#ifndef SMOLMOE_CHAT_H
#define SMOLMOE_CHAT_H

#include <stdint.h>

#include "book.h"
#include "engine.h"
#include "tldr.h"
#include "output.h"
#include "shell.h"

typedef struct ChatContext {
    Engine *engine;         /* set up by the caller; chat_run starts it and wires its sink */
    Output *out;
    char *line;
    uint32_t line_cap;
    const Shell *shell;     /* the chat's shell: recipes are written for it, and "!comando" runs there; NULL: none */
    int run_commands;       /* --shell-escape: a typed "!comando" and "/rodar" run in shell; 0: they only explain */
    const Shell *check_shell; /* the PowerShell that looks up each reply's commands (cmdcheck.h); NULL: off */
    int terminal;           /* stdin is a terminal: lines pasted together form one message */
    int book;               /* the command book's examples go before the messages that match a task (book.h) */
    BookShell book_shell;   /* whose examples: PowerShell, bash (GNU) or macOS */
    const Tldr *tldr;   /* the command manuals (tldr.h), or NULL */
} ChatContext;

/* Runs until EOF or "/sair". "/limpar" restarts the conversation, keeping the
 * already-processed system prompt. With c->run_commands, a line typed on its
 * own as "!comando" runs in c->shell and "/rodar" runs the last recipe;
 * without it they only say how to turn that on, and recipes are shown to read.
 * The model sees what a "!comando" wrote: with the next question when it worked, at once when it failed, to
 * correct it. A correction runs by itself only when it just reads, outside production; otherwise it is asked about.
 * "!!comando" runs without the model seeing it. The "!" line itself never reaches the model as a message. After each reply, its commands are
 * looked up in c->check_shell and a notice goes to stderr. With c->book, a
 * message that matches the command book's tasks reaches the model after their
 * example commands, and stderr names the tasks. Statistics end up in
 * c->engine. */
void chat_run(const ChatContext *c);

#endif
