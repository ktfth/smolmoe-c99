/* Command line and report file of smolmoe-inventario on Windows. */
#include "inventory_win.h"

#include <fcntl.h>
#include <io.h>
#include <sddl.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

char **win_args(int *argc) {
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), argc);
    char **args;
    int i;
    if (!wide) {
        fputs("smolmoe-inventario: linha de comando ilegível\n", stderr);
        exit(2);
    }
    args = (char **)win_alloc(NULL, ((size_t)*argc + 1) * sizeof(*args));
    for (i = 0; i < *argc; ++i) {
        /* Not win_utf8: a path must arrive whole. */
        int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        args[i] = (char *)win_alloc(NULL, (size_t)n + 1);
        args[i][0] = 0;
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, args[i], n, NULL, NULL);
    }
    args[i] = NULL;
    LocalFree(wide);
    return args;
}

void win_host(char *out, size_t cap) {
    wchar_t name[256];
    DWORD n = 256;
    char *utf8;
    if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, name, &n)) {
        snprintf(out, cap, "?");
        return;
    }
    utf8 = win_utf8(name, cap > 100 ? cap - 100 : cap);
    snprintf(out, cap, "%s", utf8);
    free(utf8);
}

/* ---- the report ----------------------------------------------------------------- */

static int fail(char *err, size_t cap, const char *path, const char *why, DWORD error) {
    if (why) snprintf(err, cap, "%s: %s", path, why);
    else snprintf(err, cap, "%s: erro %lu do Windows", path, error);
    return 0;
}

/* Full control for this user and Administrators, nothing inherited, nobody else. */
static PSECURITY_DESCRIPTOR private_access(void) {
    union {
        TOKEN_USER user;
        BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } token;
    HANDLE t;
    DWORD got = 0;
    LPWSTR sid = NULL;
    wchar_t sddl[320];
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL ok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return NULL;
    ok = GetTokenInformation(t, TokenUser, &token, sizeof(token), &got);
    CloseHandle(t);
    if (!ok || !ConvertSidToStringSidW(token.user.User.Sid, &sid)) return NULL;
    swprintf(sddl, 320, L"D:P(A;;FA;;;BA)(A;;FA;;;%ls)", sid);
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) return NULL;
    return sd;
}

/* The full destination, on a local volume that keeps permissions (not FAT32 or exFAT). Its
 * folders stay held in *f, so the names used later still lead to the place checked here. */
static wchar_t *destination(const char *path, WinFile *f, char *err, size_t cap) {
    wchar_t *wide = win_wide(path), *full = NULL, *local = NULL, *folder = NULL;
    DWORD n = GetFullPathNameW(wide, 0, NULL, NULL), flags = 0;
    WinPathKind kind = WIN_RELATIVE;
    WinOpen r;
    wchar_t *slash;
    if (n) {
        full = (wchar_t *)win_alloc(NULL, ((size_t)n + 1) * sizeof(*full));
        full[0] = 0;
        if (GetFullPathNameW(wide, n + 1, full, NULL) <= n) kind = win_path_kind(full, &local);
    }
    free(wide), free(full);
    if (kind == WIN_LOCAL && (wcschr(local + 2, L':') || !local[3])) {
        free(local);
        fail(err, cap, path, "não é um nome de arquivo", 0);
        return NULL;
    }
    if (kind != WIN_LOCAL) {
        fail(err, cap, path, kind == WIN_REMOTE ? "é um caminho de rede; use uma pasta desta máquina" : "não é um arquivo local", 0);
        return NULL;
    }
    slash = wcsrchr(local, L'\\');
    folder = win_dup(local, slash == local + 2 ? 3 : (size_t)(slash - local));
    r = win_open(folder, 1, f);
    if (r != WIN_OPENED) {
        fail(err, cap, path, r == WIN_MISSING ? "a pasta não existe" : r == WIN_DENIED ? "sem acesso à pasta" : f->why, 0);
    } else {
        /* The folder may lead to another drive: the volume asked is the one it ended in. */
        wchar_t root[4], *base = f->path[3] ? win_join(f->path, L"\\") : win_dup(f->path, 3);
        wchar_t *there = win_join(base, slash + 1);
        swprintf(root, 4, L"%.3ls", f->path);
        free(base), free(local);
        local = there;
        if (!GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, NULL, 0)) {
            fail(err, cap, path, NULL, GetLastError());
            r = WIN_FAILED;
        } else if (!(flags & FILE_PERSISTENT_ACLS)) {
            fail(err, cap, path, "este volume (FAT32 ou exFAT) não guarda permissões e o relatório ficaria legível para "
                                 "qualquer um; grave num disco NTFS e copie depois", 0);
            r = WIN_FAILED;
        }
    }
    free(folder);
    if (r == WIN_OPENED) return local;
    free(local);
    return NULL;
}

/* A new file next to the destination, private from its first byte. */
static HANDLE create_temporary(const wchar_t *target) {
    PSECURITY_DESCRIPTOR sd = private_access();
    SECURITY_ATTRIBUTES sa;
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD error = GetLastError();
    int i;
    if (!sd) return h;
    sa.nLength = sizeof(sa), sa.lpSecurityDescriptor = sd, sa.bInheritHandle = FALSE;
    for (i = 0; i < 100 && h == INVALID_HANDLE_VALUE; ++i) {
        LARGE_INTEGER q;
        wchar_t tail[64], *name, *full;
        QueryPerformanceCounter(&q);
        swprintf(tail, 64, L".%lx%llx%d.tmp", GetCurrentProcessId(), (unsigned long long)q.QuadPart, i);
        name = win_join(target, tail);
        full = win_join(L"\\\\?\\", name);
        /* CREATE_NEW: never an existing file or link. Not shared: nobody opens it meanwhile. */
        h = CreateFileW(full, GENERIC_WRITE | DELETE, 0, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        error = GetLastError();
        free(name), free(full);
        if (h == INVALID_HANDLE_VALUE && error != ERROR_FILE_EXISTS) break;
    }
    LocalFree(sd);
    SetLastError(error);
    return h;
}

/* Renames the open file itself, so what is published is what was written. */
static BOOL publish(HANDLE h, const wchar_t *target) {
    wchar_t *full = win_join(L"\\\\?\\", target);
    size_t bytes = wcslen(full) * sizeof(*full), size = sizeof(FILE_RENAME_INFO) + bytes + sizeof(*full);
    FILE_RENAME_INFO *info = (FILE_RENAME_INFO *)win_alloc(NULL, size);
    BOOL ok;
    DWORD error;
    memset(info, 0, size);
    info->ReplaceIfExists = TRUE;
    info->FileNameLength = (DWORD)bytes;
    memcpy(info->FileName, full, bytes);
    ok = SetFileInformationByHandle(h, FileRenameInfo, info, (DWORD)size);
    error = GetLastError();
    free(info), free(full);
    SetLastError(error);
    return ok;
}

int win_save(const char *path, const InvList *items, const InvList *notes, const char *host, const char *when,
             char *err, size_t cap) {
    WinFile folder;
    wchar_t *target;
    HANDLE h;
    FILE *f;
    int fd, ok;
    DWORD error = 0;
    memset(&folder, 0, sizeof(folder));
    folder.h = INVALID_HANDLE_VALUE;
    target = destination(path, &folder, err, cap);
    if (!target) {
        win_close(&folder);
        return 0;
    }
    h = create_temporary(target);
    if (h == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        free(target);
        win_close(&folder);
        return fail(err, cap, path, error == ERROR_ACCESS_DENIED ? "sem permissão para gravar na pasta" : NULL, error);
    }
    fd = _open_osfhandle((intptr_t)h, _O_BINARY);
    f = fd < 0 ? NULL : _fdopen(fd, "wb");
    ok = f != NULL;
    if (ok) {
        inventory_write(f, items, notes, host, when, "");
        ok = !ferror(f) && !fflush(f) && FlushFileBuffers(h) && publish(h, target);
        error = GetLastError();
    }
    if (!ok) {
        FILE_DISPOSITION_INFO gone;
        gone.DeleteFile = TRUE;
        fail(err, cap, path, error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION
                                 ? "não foi possível substituir o arquivo (em uso ou sem permissão)" : NULL, error);
        if (!SetFileInformationByHandle(h, FileDispositionInfo, &gone, sizeof(gone)))
            fail(err, cap, path, "falhou, e sobrou um arquivo .tmp ao lado dele", 0);
    }
    if (f) fclose(f);
    else if (fd >= 0) _close(fd);
    else CloseHandle(h);
    free(target);
    win_close(&folder);
    return ok;
}
