/* The Manual mode: fixed answers, without a model, to a few read-only
 * questions about this kind of machine: the kernel's version, the system's
 * version, free disk space, the size of each folder and the processes using
 * the most CPU or memory. Each answer is one command for that system, where
 * it is documented, and what it shows. The same question always gets the same
 * answer; nothing is guessed: a question that fits two answers gets a
 * question back, and one that asks to change the system gets no command.
 * The Manual never runs what it suggests.
 *
 * Shared by the terminal (smolmoe --manual, /manual in the chat) and the
 * desktop window. Needs no other runtime header, so C++ includes it directly. */
#ifndef SMOLMOE_MANUAL_H
#define SMOLMOE_MANUAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { MANUAL_WINDOWS, MANUAL_LINUX, MANUAL_MACOS } ManualOS;

typedef enum {
    MANUAL_ANSWER,      /* command, shell, source and explain are set */
    MANUAL_CLARIFY,     /* message asks which of two readings was meant */
    MANUAL_REFUSE,      /* the question asks to change something: no command */
    MANUAL_OUT_OF_SCOPE /* not one of the Manual's questions: message says which they are */
} ManualKind;

typedef struct ManualReply {
    ManualKind kind;
    ManualOS os;         /* the system the answer is for */
    int os_named;        /* the question named it (otherwise: the system this runs on) */
    const char *intent;  /* MANUAL_ANSWER: "kernel", "sistema", "disco", "pasta", "pastas", "cpu", "memoria" */
    const char *command; /* the exact line; never run by the Manual */
    const char *shell;   /* where to type it: "PowerShell", "Terminal (zsh ou bash)", "bash" */
    const char *source;  /* where the command is documented */
    const char *explain; /* what it shows, in one or two sentences */
    char message[320];   /* the reply for the other kinds */
} ManualReply;

/* The system this binary was built for (WebAssembly and other POSIX count as Linux). */
ManualOS manual_host_os(void);
const char *manual_os_name(ManualOS os);

/* Routes one question (UTF-8). `host` is used when the question names no system. */
void manual_answer(const char *question, ManualOS host, ManualReply *out);

/* The reply as the terminal and the window show it. Returns the length, or the
 * length it would have had when cap was too small (as snprintf). */
size_t manual_format(const ManualReply *r, char *out, size_t cap);

/* Answers and formats in one call. */
size_t manual_reply_text(const char *question, ManualOS host, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
