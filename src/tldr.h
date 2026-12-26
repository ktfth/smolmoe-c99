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
#ifndef SMOLMOE_TLDR_H
#define SMOLMOE_TLDR_H

#include <stddef.h>

#include "book.h"
#include "util.h"

#define TLDR_EXAMPLES 3
#define TLDR_PREFIX_MAX 4096

typedef struct Tldr Tldr;

typedef struct TldrHit {
    int page;
    int examples[TLDR_EXAMPLES];
    int count;
} TldrHit;

/* How the manuals are searched, fixed when they are loaded.
 *  - TLDR_PRECISE: by name, then by task, with the examples closest to the message;
 *  - TLDR_FAST: by name only, with the same platform and joined-name rules: the first command named, and its page's
 *    example closest to the message, else its first. The stems are not indexed, so the searches by task find nothing. */
typedef enum TldrMode { TLDR_PRECISE, TLDR_FAST } TldrMode;

/* Reads a manuals file. NULL with sm_last_error() when it cannot be read or
 * is not one. Both modes check the format, the counts, the order and every text shown; only the precise one checks
 * that each stem an example lists is in the stem table (the fast one ignores those that are not). */
Tldr *tldr_load_mode(const char *path, Memory *mem, TldrMode mode);

/* tldr_load_mode() with TLDR_PRECISE. */
Tldr *tldr_load(const char *path, Memory *mem);

/* The page a message names, and its examples for it. Returns 1 when found. */
int tldr_find_name(const Tldr *m, const char *message, int windows, TldrHit *hit);

/* The page whose examples best match the message's words. Returns 1 when one
 * reaches the thresholds. */
int tldr_find_task(const Tldr *m, const char *message, int windows, TldrHit *hit);

/* The page for a system or database the message names that is not the chat's own ("no postgres", "no SQL Server", "no
 * android"; only in the files of scripts/manuais/todos.ts): by name among its pages, then by name among the others,
 * then by task among its pages. Returns 0 when none is named or the file has no page for it. */
int tldr_find_asked(const Tldr *m, const char *message, int windows, TldrHit *hit);

/* The text that goes before the message:
 *   Exemplos do manual de nmap (tldr-pages): <its description>
 *   ```bash
 *   # <example description>
 *   <command>
 *   ```
 *   <blank line>
 * ("powershell" for a windows/ page, "sql" for a database; the page's source in the parentheses). Returns its length, NUL-terminated; 0
 * when it does not fit. */
size_t tldr_prefix(const Tldr *m, const TldrHit *hit, char *out, size_t cap);

const char *tldr_page_name(const Tldr *m, int page);
int tldr_page_count(const Tldr *m);

#define CONTEXT_PREFIX_MAX (BOOK_PREFIX_MAX > TLDR_PREFIX_MAX ? BOOK_PREFIX_MAX : TLDR_PREFIX_MAX)

/* What goes before a chat message, the first that applies: the manual of a
 * command it names (first for a system or database it names), the command book's tasks it matches (when book), the
 * manual of the task it matches. m NULL: no manuals. Returns the prefix's
 * length (0: none) and, in note, the line for stderr: "(manual: nmap)" or
 * "(livro de comandos: a, b)". out holds at least CONTEXT_PREFIX_MAX bytes. */
size_t context_prefix(const Tldr *m, int book, BookShell shell, const char *message, char *out, size_t cap,
                      char *note, size_t note_cap);

#endif
