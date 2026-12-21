/* Command manuals: the tldr-pages (CC BY 4.0) turned into one file by
 * scripts/manuais/gen.ts (format there). A chat message that names a command
 * ("como usar o hydra para...") gets that command's examples closest to the
 * question before it; a message that names none may still get the examples
 * of the command whose descriptions share the most rare words with it. Like
 * the command book (book.h), so the model starts from a real command line.
 *
 * The search, on the message folded like the book's (lowercase, no accents):
 *  - by name: a word of the message that is a page's name, flagged as safe to
 *    find by name (not an everyday Portuguese word); two words joined by "-"
 *    first ("git commit" is git-commit); a word with a non-ASCII letter is
 *    never a name ("força" is not `for`). Windows chats prefer the windows/
 *    page of a name, others the linux/ one, then common/. Of several named
 *    commands, the one whose examples run the most of the others wins ("no
 *    ssh com o hydra" is hydra), else the first;
 *  - by task: the message's stems (the book's stemmer, its stopwords out),
 *    each with the English stems the glossary gives it, against each example's
 *    stems; a stem of 5 letters or more also matches a longer one it starts
 *    ("escan" and "escane"). An example scores the weights of the stems it
 *    matches; the best needs enough points from enough different words
 *    of the message, both thresholds from the file's header (the generator
 *    sets them for its size). Only the pages of the chat's platform and common/.
 * The examples shown are the page's best-scoring ones, in page order, else
 * its first ones. */
#ifndef SMOLMOE_MANUAL_H
#define SMOLMOE_MANUAL_H

#include <stddef.h>

#include "book.h"
#include "util.h"

#define MANUAL_EXAMPLES 3
#define MANUAL_PREFIX_MAX 4096

typedef struct Manual Manual;

typedef struct ManualHit {
    int page;
    int examples[MANUAL_EXAMPLES];
    int count;
} ManualHit;

/* Reads a manuals file. NULL with sm_last_error() when it cannot be read or
 * is not one. */
Manual *manual_load(const char *path, Memory *mem);

/* The page a message names, and its examples for it. Returns 1 when found. */
int manual_find_name(const Manual *m, const char *message, int windows, ManualHit *hit);

/* The page whose examples best match the message's words. Returns 1 when one
 * reaches the thresholds. */
int manual_find_task(const Manual *m, const char *message, int windows, ManualHit *hit);

/* The text that goes before the message:
 *   Exemplos do manual de nmap (tldr-pages): <its description>
 *   ```bash
 *   # <example description>
 *   <command>
 *   ```
 *   <blank line>
 * ("powershell" for a windows/ page). Returns its length, NUL-terminated; 0
 * when it does not fit. */
size_t manual_prefix(const Manual *m, const ManualHit *hit, char *out, size_t cap);

const char *manual_page_name(const Manual *m, int page);
int manual_page_count(const Manual *m);

#define CONTEXT_PREFIX_MAX (BOOK_PREFIX_MAX > MANUAL_PREFIX_MAX ? BOOK_PREFIX_MAX : MANUAL_PREFIX_MAX)

/* What goes before a chat message, the first that applies: the manual of a
 * command it names, the command book's tasks it matches (when book), the
 * manual of the task it matches. m NULL: no manuals. Returns the prefix's
 * length (0: none) and, in note, the line for stderr: "(manual: nmap)" or
 * "(livro de comandos: a, b)". out holds at least CONTEXT_PREFIX_MAX bytes. */
size_t context_prefix(const Manual *m, int book, BookShell shell, const char *message, char *out, size_t cap,
                      char *note, size_t note_cap);

#endif
