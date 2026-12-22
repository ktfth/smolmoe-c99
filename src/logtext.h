/* Logs for the model: turns a file's (or a command's) raw bytes into clean
 * UTF-8 and picks the part worth the few hundred tokens a small context has.
 * No model and no I/O here; the chat's /ler and /analisar use it (chatlog.h). */
#ifndef SMOLMOE_LOGTEXT_H
#define SMOLMOE_LOGTEXT_H

#include <stddef.h>

/* Decodes n raw bytes into a malloc'd, NUL-terminated UTF-8 text (*out, *out_len).
 * The encoding, in this order: a UTF-16 or UTF-8 byte order mark; UTF-8, also with a
 * few broken bytes; otherwise CP850 or CP1252, whichever reads as Portuguese (the
 * Windows console's redirected output and Set-Content of PowerShell 5.1).
 * Line endings become "\n"; terminal escapes and other control bytes are dropped.
 * `head` is the first head_len bytes of the file when `raw` is only its end
 * (then raw's first, partial line is dropped); NULL when raw is the whole text.
 * Returns 0 with a reason in err for a binary file, an .evtx, or no memory. */
int log_decode(const unsigned char *raw, size_t n, const unsigned char *head, size_t head_len, char **out,
               size_t *out_len, char *err, size_t errlen);

typedef struct LogPick {
    size_t lines;      /* in the text */
    size_t kept_lines; /* in out, not counting the marks of what was left out */
    int filtered;      /* 0: the whole text fit */
} LogPick;

/* Copies text to out (cap bytes with the NUL) when it fits. Otherwise it picks whole
 * records (a line with its indented continuation, an Event Log "Event[n]" block, or a
 * block of Format-List), in this order:
 *  1. the last ones, up to a quarter of the room;
 *  2. those that speak of an error, then of a warning, the latest first;
 *  3. more of the end.
 * Records equal but for numbers and dates count as one, its latest, marked "(×N)".
 * What was left out is marked with its number of lines. The original order is kept.
 * Returns the bytes written, 0 without memory or when cap is under LOG_PICK_MIN. */
#define LOG_PICK_MIN 256u
size_t log_pick(const char *text, size_t len, char *out, size_t cap, LogPick *pick);

/* 2: the record speaks of an error, 1: of a warning, 0: neither. */
int log_severity(const char *s, size_t n);

#endif
