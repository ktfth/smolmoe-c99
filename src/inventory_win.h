/* Windows side of smolmoe-inventario. Internal: only inventory_win*.c, the
 * inventory's main and tests/test_inventory_win.c include it.
 *
 * Every path that comes from the system (a Run value, a service, a shortcut) is
 * hostile: it may name a share, and merely opening one sends the user's NTLM
 * credentials to it. So nothing here opens, or even probes, such a path except
 * through win_open(), which refuses remote and device paths before touching
 * them and walks links itself, one component at a time. */
#ifndef SMOLMOE_INVENTORY_WIN_H
#define SMOLMOE_INVENTORY_WIN_H

/* The catalog API needs Windows 8 (WINTRUST_CATALOG_INFO.hCatAdmin); the rest of
 * the runtime keeps the older target of the Makefile. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#  define COBJMACROS
#endif
#include <windows.h>

#include "inventory.h"

/* ---- text (inventory_win_text.c) ------------------------------------------- */

void *win_alloc(void *p, size_t n); /* realloc that exits with a message when out of memory */
wchar_t *win_dup(const wchar_t *s, size_t n);
wchar_t *win_join(const wchar_t *a, const wchar_t *b); /* a + b */

/* A growable UTF-8 string; s is never NULL after the first str_add. */
typedef struct Str {
    char *s;
    size_t n, cap;
} Str;
void str_add(Str *b, const char *s);
void str_fmt(Str *b, const char *fmt, ...);
/* UTF-8 of n UTF-16 units. Control characters and lone surrogates become '?', and more
 * than max bytes are cut; in both cases " [sha256:...]" of the original UTF-16 follows,
 * so two different values never read the same and a change after the cut still shows. */
void str_wide(Str *b, const wchar_t *w, size_t n, size_t max);
void str_free(Str *b);
char *win_utf8(const wchar_t *w, size_t max); /* the same, as a new string */
wchar_t *win_wide(const char *utf8);
void win_note(InvList *notes, const char *fmt, ...);

/* Registry text as Windows reads it: UTF-16 up to the first NUL or the end of the data,
 * which need not have one. *odd is set when bytes are left over after that. */
wchar_t *win_reg_text(const unsigned char *data, size_t bytes, int *odd);

/* Environment of one context (the machine, or one user), names case-insensitive. */
typedef struct WinEnv {
    wchar_t **name, **value;
    size_t count;
} WinEnv;
void win_env_set(WinEnv *e, const wchar_t *name, const wchar_t *value);
const wchar_t *win_env_get(const WinEnv *e, const wchar_t *name, size_t n);
void win_env_copy(WinEnv *to, const WinEnv *from);
void win_env_free(WinEnv *e);
/* %NAME% from e only, never from this process. *missing counts names kept as written: those e
 * lacks, and those that would make the text longer than a Windows command line. */
wchar_t *win_expand(const wchar_t *s, const WinEnv *e, int *missing);

/* ---- paths and commands (inventory_win_path.c) ------------------------------ */

typedef enum WinPathKind { WIN_LOCAL, WIN_REMOTE, WIN_DEVICE, WIN_RELATIVE } WinPathKind;
/* Lexical only. For WIN_LOCAL, *local is a new "X:\a\b" without "." or "..". */
WinPathKind win_path_kind(const wchar_t *path, wchar_t **local);

typedef enum WinOpen { WIN_OPENED, WIN_MISSING, WIN_DENIED, WIN_REFUSED, WIN_FAILED } WinOpen;
typedef struct WinFile {
    HANDLE h;
    HANDLE *dirs; /* the folders on the way, held open so none is swapped for a link */
    size_t ndirs;
    wchar_t *path; /* where the links led, with the case on disk */
    char why[256]; /* WIN_REFUSED and WIN_FAILED: the reason */
} WinFile;
WinOpen win_open(const wchar_t *path, int folder, WinFile *f);
void win_close(WinFile *f);

typedef enum WinCommand {
    WIN_CMDLINE,    /* a command line, split as CreateProcess does */
    WIN_FILE,       /* a whole path, spaces included */
    WIN_DRIVER_FILE /* a whole path, relative to the Windows folder */
} WinCommand;
typedef struct WinTarget {
    wchar_t *path; /* NULL when the command names nothing */
    int found;
    int unquoted; /* the program's path has spaces and no quotes */
} WinTarget;
/* 1 a file, 0 not, -1 cannot tell (a denied folder answers the same for any name in it) */
typedef int (*WinExists)(void *ctx, const wchar_t *path);
/* The program a command starts. exists is asked in the order Windows tries the candidates;
 * folders (';'-separated) is searched for a bare name. */
WinTarget win_target(const wchar_t *cmd, WinCommand kind, const wchar_t *windir, const wchar_t *folders,
                     WinExists exists, void *ctx);
int win_exists(void *ctx, const wchar_t *path); /* the real one, through win_open */

/* ---- collection ------------------------------------------------------------- */

typedef struct WinUser {
    wchar_t *sid, *profile;
    int loaded; /* its hive is under HKEY_USERS */
    WinEnv env;
} WinUser;
typedef struct WinPidName {
    DWORD pid;
    wchar_t *name;
} WinPidName;
typedef struct WinCtx {
    InvList *out, *notes;
    WinEnv env; /* machine variables */
    wchar_t *windir, *folders;
    WinUser *users;
    size_t nusers;
    wchar_t **seen; /* binaries already asked for, and the key each one got */
    char **seen_key;
    size_t nseen;
    WinPidName *services; /* running services by process */
    size_t nservices;
    int elevated, no_digest;
} WinCtx;

enum {
    WIN_PART_RUN = 1,
    WIN_PART_STARTUP = 2,
    WIN_PART_SERVICES = 4,
    WIN_PART_TASKS = 8,
    WIN_PART_WMI = 16,
    WIN_PART_PORTS = 32,
    WIN_PART_ACCOUNTS = 64,
    WIN_PART_ALL = 127,
    WIN_NO_DIGEST = 128 /* binaries by name only, for tests of the rest */
};
int win_collect(unsigned parts, InvList *out, InvList *notes);

const WinUser *win_user(const WinCtx *c, const wchar_t *sid);
/* Adds the item "binario" of a path (once) and returns its key. */
const char *win_binary(WinCtx *c, const wchar_t *path);
/* Expands and resolves a command, records its binary and appends "label=... binario=..." to detail. */
void win_describe(WinCtx *c, Str *detail, const char *label, const wchar_t *cmd, WinCommand kind, const WinEnv *env,
                  const char *origin);
/* A registry value of any size; NULL with the error in *status. */
unsigned char *win_reg_value(HKEY key, const wchar_t *name, DWORD *type, DWORD *bytes, LSTATUS *status);
/* A text value of root\path (64-bit view), or NULL. The second form tells an absent value
 * (ERROR_FILE_NOT_FOUND) from one that could not be read. */
wchar_t *win_reg_string(HKEY root, const wchar_t *path, const wchar_t *name);
wchar_t *win_reg_string_or(HKEY root, const wchar_t *path, const wchar_t *name, LSTATUS *status);
/* Adds an item. One too long for a report line starts with the digest of its whole detail, so a
 * change in the part that is cut still shows. */
void win_add(WinCtx *c, const char *category, const char *key, const Str *detail);
void win_run_key(WinCtx *c, HKEY root, const char *root_name, const wchar_t *path, const WinEnv *env);

/* " assinatura=..." of an open file: embedded first, then the local catalogs. Never fetches anything. */
void win_signature(const wchar_t *path, HANDLE h, Str *detail);

/* With WIN_PART_PORTS, the ports too, while the process of each service is still fresh. */
void win_collect_services(WinCtx *c, unsigned parts);
/* The template's name when name is template + "_" + hex digits (a per-user service), else NULL. */
wchar_t *win_service_template(const wchar_t *name);

typedef struct WinAction {
    wchar_t *kind, *command, *arguments, *folder, *clsid, *data;
} WinAction;
typedef struct WinTask {
    wchar_t *user, *group, *level;
    Str triggers;
    WinAction *actions;
    size_t nactions;
    int hidden;
} WinTask;
int win_task_parse(const wchar_t *xml, WinTask *t); /* 0 on malformed XML or a DTD */
void win_task_free(WinTask *t);
void win_collect_tasks(WinCtx *c);
void win_collect_wmi(WinCtx *c);

void win_collect_ports(WinCtx *c);
/* "tcp 0.0.0.0:445", from bytes in network order; returns whether it is outside loopback. */
int win_endpoint(char *out, size_t cap, const char *proto, const unsigned char *addr, int v6, unsigned long scope,
                 unsigned long port_field);
void win_collect_accounts(WinCtx *c);

/* ---- command line and output (inventory_win_out.c) --------------------------- */

char **win_args(int *argc); /* the command line in UTF-8 */
void win_host(char *out, size_t cap);
/* Writes a report readable only by this user and Administrators, replacing path at once
 * or leaving it as it was. 0 with err filled on failure. */
int win_save(const char *path, const InvList *items, const InvList *notes, const char *host, const char *when,
             char *err, size_t cap);

#endif
