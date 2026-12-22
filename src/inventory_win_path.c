/* Paths for the Windows collection: what a path is, opening it without ever leaving
 * this machine, and which program a command line starts. */
#include "inventory_win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winioctl.h>

#define MAX_LINKS 16
#define MAX_PARTS 128
#define MAX_CANDIDATES 64 /* spaces tried in one unquoted command */
#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static int slash(wchar_t c) { return c == L'\\' || c == L'/'; }

static int drive(const wchar_t *p) {
    return ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':';
}

/* "X:\a\b" without empty, "." and ".." parts. verbatim (\\?\) keeps trailing dots and spaces. */
static wchar_t *normalize(const wchar_t *p, int verbatim) {
    size_t cap = wcslen(p) + 2, n = 2;
    wchar_t *out = (wchar_t *)win_alloc(NULL, cap * sizeof(*out));
    out[0] = p[0] >= L'a' ? (wchar_t)(p[0] - 32) : p[0];
    out[1] = L':';
    p += 2;
    while (*p) {
        size_t len = 0, keep;
        while (slash(*p)) ++p;
        while (p[len] && !slash(p[len])) ++len;
        keep = len;
        if (len == 2 && p[0] == L'.' && p[1] == L'.') {
            while (n > 2 && out[n - 1] != L'\\') --n;
            if (n > 2) --n;
            keep = 0;
        } else if (!verbatim) {
            while (keep && (p[keep - 1] == L'.' || p[keep - 1] == L' ')) --keep;
        }
        if (keep) {
            out[n++] = L'\\';
            memcpy(out + n, p, keep * sizeof(*out));
            n += keep;
        }
        p += len;
    }
    if (n == 2) out[n++] = L'\\';
    out[n] = 0;
    return out;
}

WinPathKind win_path_kind(const wchar_t *p, wchar_t **local) {
    int verbatim = 0;
    if (local) *local = NULL;
    /* \\?\ and \\.\ (either slash works in the second), and the NT form \??\ */
    if ((slash(p[0]) && slash(p[1]) && (p[2] == L'?' || p[2] == L'.') && slash(p[3])) ||
        (p[0] == L'\\' && p[1] == L'?' && p[2] == L'?' && p[3] == L'\\')) {
        verbatim = p[2] == L'?';
        p += 4;
        if (!_wcsnicmp(p, L"UNC", 3) && slash(p[3])) return WIN_REMOTE;
        if (!drive(p) || !slash(p[2])) return WIN_DEVICE;
    } else if (slash(p[0]) && slash(p[1])) {
        return WIN_REMOTE;
    }
    if (!drive(p) || !slash(p[2])) return WIN_RELATIVE;
    if (local) *local = normalize(p, verbatim);
    return WIN_LOCAL;
}

/* ---- opening ---------------------------------------------------------------------- */

static WinOpen refuse(WinFile *f, const char *why) {
    snprintf(f->why, sizeof(f->why), "%s", why);
    return WIN_REFUSED;
}

static WinOpen failed(WinFile *f, DWORD error) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_INVALID_NAME ||
        error == ERROR_NOT_READY || error == ERROR_DIRECTORY || error == ERROR_INVALID_DRIVE)
        return WIN_MISSING;
    if (error == ERROR_ACCESS_DENIED) return WIN_DENIED;
    snprintf(f->why, sizeof(f->why), "erro %lu do Windows", error);
    return WIN_FAILED;
}

/* A drive letter may be a share or, with subst, a folder. In the second case *path is rewritten. */
static WinOpen check_drive(WinFile *f, wchar_t **path, int *again) {
    wchar_t name[3], root[4], target[1024];
    *again = 0;
    swprintf(name, 3, L"%lc:", (*path)[0]);
    swprintf(root, 4, L"%lc:\\", (*path)[0]);
    if (!QueryDosDeviceW(name, target, 1024)) return failed(f, GetLastError());
    if (!wcsncmp(target, L"\\??\\", 4)) {
        wchar_t *joined = win_join(target, *path + 2), *next = NULL;
        WinPathKind kind = win_path_kind(joined, &next);
        free(joined);
        if (kind != WIN_LOCAL) return refuse(f, "unidade que aponta para um caminho de rede");
        free(*path);
        *path = next;
        *again = 1;
        return WIN_OPENED;
    }
    /* Redirectors: \Device\LanmanRedirector, \Device\Mup, \Device\WebDavRedirector... */
    if (wcsstr(target, L"Redirector") || wcsstr(target, L"\\Mup") || GetDriveTypeW(root) == DRIVE_REMOTE)
        return refuse(f, "unidade de rede");
    return WIN_OPENED;
}

typedef union LinkData {
    DWORD tag;
    struct {
        DWORD tag;
        WORD length, reserved, name_offset, name_length, print_offset, print_length;
        wchar_t path[1]; /* a mount point's; a symlink has 4 bytes of flags before it */
    } head;
    unsigned char bytes[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
} LinkData;

/* The new path when h, the first `used` units of path, is a link; NULL with f->why otherwise.
 * *trusted: a tag that leads nowhere else (a synchronized folder), not a link. */
static wchar_t *follow(WinFile *f, HANDLE h, const wchar_t *path, size_t used, int *trusted) {
    LinkData *d = (LinkData *)win_alloc(NULL, sizeof(*d));
    wchar_t *target = NULL, *full, *next = NULL;
    DWORD got = 0;
    size_t at;
    WinPathKind kind;
    *trusted = 0;
    memset(d, 0, sizeof(*d));
    if (!DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, d, sizeof(*d), &got, NULL)) {
        failed(f, GetLastError());
        free(d);
        return NULL;
    }
    if (d->tag == (DWORD)IO_REPARSE_TAG_WOF || (d->tag & 0xFFFF0FFFu) == (DWORD)IO_REPARSE_TAG_CLOUD) {
        *trusted = 1;
        free(d);
        return NULL;
    }
    at = d->tag == (DWORD)IO_REPARSE_TAG_SYMLINK ? 20 : 16;
    if ((d->tag != (DWORD)IO_REPARSE_TAG_SYMLINK && d->tag != (DWORD)IO_REPARSE_TAG_MOUNT_POINT) ||
        at + d->head.name_offset + d->head.name_length > got) {
        snprintf(f->why, sizeof(f->why), "ponto de nova análise 0x%08lX, não seguido", d->tag);
        free(d);
        return NULL;
    }
    target = (wchar_t *)win_alloc(NULL, d->head.name_length + sizeof(wchar_t));
    memcpy(target, d->bytes + at + d->head.name_offset, d->head.name_length);
    target[d->head.name_length / 2] = 0;
    free(d);
    kind = win_path_kind(target, NULL);
    if (kind == WIN_RELATIVE) {
        /* Relative to the link's folder, or "\x" to its drive. */
        size_t base = 2;
        wchar_t *folder;
        if (!slash(target[0]))
            for (base = used; base > 2 && path[base - 1] != L'\\'; --base) {}
        folder = win_dup(path, base);
        full = win_join(folder, target);
        free(folder), free(target);
        target = full;
    }
    full = win_join(target, path + used);
    kind = win_path_kind(full, &next);
    if (kind == WIN_REMOTE) refuse(f, "link para um caminho de rede");
    else if (kind != WIN_LOCAL) refuse(f, "link para um volume ou dispositivo, não seguido");
    free(full), free(target);
    return next;
}

static void close_dirs(WinFile *f) {
    size_t i;
    for (i = 0; i < f->ndirs; ++i) CloseHandle(f->dirs[i]);
    f->ndirs = 0;
}

static HANDLE open_verbatim(const wchar_t *path, size_t n, DWORD access, DWORD share, DWORD flags) {
    wchar_t *part = win_dup(path, n), *full = win_join(L"\\\\?\\", part);
    HANDLE h = CreateFileW(full, access, share, NULL, OPEN_EXISTING, flags | FILE_FLAG_OPEN_NO_RECALL, NULL);
    DWORD error = GetLastError();
    free(part), free(full);
    SetLastError(error);
    return h;
}

/* A folder on the way. Without FILE_SHARE_DELETE, and with a right that counts for sharing
 * (listing or crossing), it cannot be renamed or replaced by a link while it is held. A folder
 * that cannot be held is an error: its owner could be holding it open to swap it. */
static HANDLE hold(const wchar_t *path, size_t n) {
    const DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
    HANDLE h;
    int i;
    for (i = 0;; ++i) {
        h = open_verbatim(path, n, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, share, flags);
        if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
            h = open_verbatim(path, n, FILE_TRAVERSE | FILE_READ_ATTRIBUTES, share, flags);
        if (h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION || i == 10) return h;
        Sleep(20);
    }
}

/* Walks *path from its drive. WIN_OPENED with *again set means a link changed *path. */
static WinOpen walk(WinFile *f, wchar_t **path, int folder, int *again) {
    wchar_t *p = *path;
    size_t n = wcslen(p), end = 2;
    WinOpen r = check_drive(f, path, again);
    if (r != WIN_OPENED || *again) return r;
    if (n == 3) return folder ? WIN_OPENED : refuse(f, "é uma pasta");
    while (end < n) {
        FILE_ATTRIBUTE_TAG_INFO info;
        const wchar_t *sep = wcschr(p + end + 1, L'\\');
        int last = !sep, trusted = 0;
        HANDLE h;
        end = last ? n : (size_t)(sep - p);
        h = last && !folder ? open_verbatim(p, end, FILE_READ_ATTRIBUTES, SHARE_ALL,
                                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT)
                            : hold(p, end);
        if (h == INVALID_HANDLE_VALUE) return failed(f, GetLastError());
        if (f->ndirs == MAX_PARTS) {
            CloseHandle(h);
            return refuse(f, "pastas demais no caminho");
        }
        f->dirs[f->ndirs++] = h;
        if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &info, sizeof(info))) {
            BY_HANDLE_FILE_INFORMATION old; /* some FAT drivers lack the class above */
            if (!GetFileInformationByHandle(h, &old)) return failed(f, GetLastError());
            info.FileAttributes = old.dwFileAttributes;
        }
        if ((info.FileAttributes & (FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) ||
            (last && !folder && (info.FileAttributes & FILE_ATTRIBUTE_OFFLINE)))
            return refuse(f, "conteúdo sob demanda (nuvem), que seria baixado");
        if (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            wchar_t *next = follow(f, h, p, end, &trusted);
            if (next) {
                free(*path);
                *path = next;
                *again = 1;
                return WIN_OPENED;
            }
            if (!trusted) return WIN_REFUSED;
        }
        if (last && !folder && (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return refuse(f, "é uma pasta");
        if ((!last || folder) && !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return WIN_MISSING;
    }
    if (folder) return WIN_OPENED;
    /* Never followed by the system: a file swapped for a link now is read as the link itself. */
    f->h = open_verbatim(p, n, GENERIC_READ, SHARE_ALL, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
    if (f->h == INVALID_HANDLE_VALUE) return failed(f, GetLastError());
    if (GetFileType(f->h) != FILE_TYPE_DISK) return refuse(f, "não é um arquivo comum");
    return WIN_OPENED;
}

/* The path with the case on disk, so one file has one name whatever the source wrote. */
static wchar_t *final_path(HANDLE h, wchar_t *path) {
    DWORD n = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS), m;
    wchar_t *w, *local = NULL;
    if (!n) return path;
    w = (wchar_t *)win_alloc(NULL, ((size_t)n + 1) * sizeof(*w));
    m = GetFinalPathNameByHandleW(h, w, n + 1, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (m && m <= n && win_path_kind(w, &local) == WIN_LOCAL) {
        free(path);
        path = local;
    }
    free(w);
    return path;
}

WinOpen win_open(const wchar_t *path, int folder, WinFile *f) {
    wchar_t *p = NULL;
    WinPathKind kind = win_path_kind(path, &p);
    WinOpen r = WIN_OPENED;
    int links, again = 1;
    memset(f, 0, sizeof(*f));
    f->h = INVALID_HANDLE_VALUE;
    if (kind == WIN_REMOTE) return refuse(f, "caminho de rede");
    if (kind == WIN_DEVICE) return refuse(f, "caminho de dispositivo");
    if (kind == WIN_RELATIVE) return refuse(f, "caminho relativo");
    f->dirs = (HANDLE *)win_alloc(NULL, MAX_PARTS * sizeof(HANDLE));
    for (links = 0; again && r == WIN_OPENED; ++links) {
        close_dirs(f);
        again = 0;
        if (links == MAX_LINKS) r = refuse(f, "links demais no caminho");
        else r = walk(f, &p, folder, &again);
    }
    if (r == WIN_OPENED && f->h != INVALID_HANDLE_VALUE) p = final_path(f->h, p);
    f->path = p;
    return r;
}

void win_close(WinFile *f) {
    if (f->h != INVALID_HANDLE_VALUE) CloseHandle(f->h);
    close_dirs(f);
    free(f->dirs), free(f->path);
    f->h = INVALID_HANDLE_VALUE;
    f->dirs = NULL, f->path = NULL;
}

/* ---- commands ------------------------------------------------------------------------ */

int win_exists(void *ctx, const wchar_t *path) {
    WinFile f;
    WinOpen r = win_open(path, 0, &f);
    int folder = r == WIN_REFUSED && !strcmp(f.why, "é uma pasta");
    (void)ctx;
    win_close(&f);
    if (r == WIN_OPENED) return 1;
    return r == WIN_MISSING || folder ? 0 : -1;
}

static const wchar_t *file_name(const wchar_t *p) {
    const wchar_t *name = p;
    for (; *p; ++p)
        if (slash(*p) || *p == L':') name = p + 1;
    return name;
}

static int known_extension(const wchar_t *p) {
    static const wchar_t *const list[] = {L".exe", L".dll", L".com", L".bat", L".cmd", L".sys", L".scr", L".vbs",
                                          L".js",  L".ps1", L".msi", L".cpl", L".ocx", L".pif"};
    const wchar_t *dot = wcsrchr(file_name(p), L'.');
    size_t i;
    for (i = 0; dot && i < sizeof(list) / sizeof(list[0]); ++i)
        if (!_wcsicmp(dot, list[i])) return 1;
    return 0;
}

typedef struct Search {
    const wchar_t *folders;
    WinExists exists;
    void *ctx;
} Search;

/* name as given, then with ".exe" when it has no extension. Only local paths are probed.
 * With doubt, a program-like name that cannot be looked at is taken as the one meant. */
static wchar_t *probe(const Search *s, const wchar_t *name, int doubt) {
    int i;
    for (i = 0; i < 2; ++i) {
        wchar_t *full = i ? win_join(name, L".exe") : win_dup(name, wcslen(name)), *local = NULL;
        WinPathKind kind = win_path_kind(full, &local);
        int there = kind == WIN_LOCAL ? s->exists(s->ctx, local) : 0;
        free(full);
        if (there > 0 || (there < 0 && doubt && !i && known_extension(local))) return local;
        free(local);
        if (wcschr(file_name(name), L'.')) break;
    }
    return NULL;
}

static wchar_t *locate(const Search *s, const wchar_t *name) {
    const wchar_t *p = s->folders;
    if (win_path_kind(name, NULL) != WIN_RELATIVE) return probe(s, name, 1);
    if (file_name(name) != name) return NULL; /* "a\b.exe" depends on a current folder nobody knows */
    while (*p) {
        size_t n = wcscspn(p, L";");
        if (n) {
            wchar_t *dir = win_dup(p, n), *sep = win_join(dir, L"\\"), *full = win_join(sep, name), *hit = probe(s, full, 0);
            free(dir), free(sep), free(full);
            if (hit) return hit;
        }
        p += n + (p[n] == L';');
    }
    return NULL;
}

/* A path relative to the Windows folder: "\SystemRoot\x", "System32\x". */
static wchar_t *driver_path(const wchar_t *p, const wchar_t *windir) {
    wchar_t *base, *full;
    if (!_wcsnicmp(p, L"\\SystemRoot\\", 12)) p += 12;
    else if (win_path_kind(p, NULL) != WIN_RELATIVE || slash(p[0])) return win_dup(p, wcslen(p));
    base = win_join(windir, L"\\");
    full = win_join(base, p);
    free(base);
    return full;
}

static wchar_t *trimmed(const wchar_t *s) {
    size_t n;
    while (*s == L' ' || *s == L'\t') ++s;
    n = wcslen(s);
    while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t')) --n;
    return win_dup(s, n);
}

/* Unquoted: CreateProcess tries what comes before each space, shortest first. When none exists,
 * the first candidate that ends like a program is the best guess at what was meant. */
static wchar_t *unquoted(const Search *s, const wchar_t *cmd, int *found) {
    wchar_t *guess = NULL;
    size_t i, n = wcslen(cmd), tried = 0;
    for (i = 1; i <= n && tried < MAX_CANDIDATES; ++i) {
        wchar_t *part, *hit;
        if (i < n && cmd[i] != L' ' && cmd[i] != L'\t') continue;
        if (cmd[i - 1] == L' ' || cmd[i - 1] == L'\t') continue;
        ++tried;
        part = win_dup(cmd, i);
        hit = locate(s, part);
        if (hit) {
            free(part), free(guess);
            *found = 1;
            return hit;
        }
        if (!guess && known_extension(part)) guess = part;
        else free(part);
    }
    return guess ? guess : win_dup(cmd, wcscspn(cmd, L" \t"));
}

WinTarget win_target(const wchar_t *command, WinCommand kind, const wchar_t *windir, const wchar_t *folders,
                     WinExists exists, void *ctx) {
    WinTarget t = {NULL, 0, 0};
    Search s;
    wchar_t *cmd = trimmed(command), *name = NULL;
    s.folders = folders, s.exists = exists, s.ctx = ctx;
    if (cmd[0] == L'"') {
        name = win_dup(cmd + 1, wcscspn(cmd + 1, L"\""));
        if (kind == WIN_DRIVER_FILE && *name) {
            wchar_t *full = driver_path(name, windir);
            free(name);
            name = full;
        }
    } else if (kind == WIN_DRIVER_FILE) {
        name = cmd[0] ? driver_path(cmd, windir) : win_dup(cmd, 0);
    } else if (kind == WIN_FILE) {
        name = win_dup(cmd, wcslen(cmd));
    } else if (cmd[0]) {
        t.path = unquoted(&s, cmd, &t.found);
        t.unquoted = win_path_kind(cmd, NULL) != WIN_RELATIVE && wcschr(t.path, L' ') != NULL;
    }
    if (name && *name) {
        t.path = locate(&s, name);
        t.found = t.path != NULL;
        if (!t.path) {
            t.path = name;
            name = NULL;
        }
    }
    free(name), free(cmd);
    return t;
}
