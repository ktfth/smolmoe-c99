/* smolmoe-inventario on Windows: what starts by itself (Run keys and Startup folders
 * here; services, tasks and WMI in their own files), who listens, who administers, and
 * the hash and signature of every program those point to.
 *
 * Read only, native APIs only, and no network: see win_open() for paths and
 * win_signature() for certificates. What cannot be read becomes a note. */
#include "inventory_win.h"
#include "sha256.h"

#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HASH_MAX (256ull << 20) /* as on Linux: one huge file must not hold the whole run */
#define TEXT_MAX 2000           /* bytes of one command or value in a detail */
#define KEY_TEXT_MAX 3000       /* bytes of a path or value name in a key */
#define LINK_MAX (1u << 20)     /* bytes of a .lnk */
#define VALUE_MAX (16u << 20)
#define CURRENT L"Software\\Microsoft\\Windows\\CurrentVersion"
#define CURRENT32 L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion"
#define PROFILES L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList"
#define SESSION L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment"

/* ---- registry -------------------------------------------------------------------- */

unsigned char *win_reg_value(HKEY key, const wchar_t *name, DWORD *type, DWORD *bytes, LSTATUS *status) {
    DWORD cap = 512;
    unsigned char *data = NULL;
    for (;;) {
        *bytes = cap;
        data = (unsigned char *)win_alloc(data, cap);
        *status = RegQueryValueExW(key, name, NULL, type, data, bytes);
        /* The value may grow between two calls, so the size is only ever a hint. */
        if (*status != ERROR_MORE_DATA || cap >= VALUE_MAX) break;
        cap = *bytes > cap ? *bytes : cap * 2;
        if (cap > VALUE_MAX) cap = VALUE_MAX;
    }
    if (*status == ERROR_SUCCESS) return data;
    free(data);
    return NULL;
}

wchar_t *win_reg_string_or(HKEY root, const wchar_t *path, const wchar_t *name, LSTATUS *status) {
    HKEY key;
    DWORD type, bytes;
    unsigned char *data;
    wchar_t *text = NULL;
    int odd;
    *status = RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (*status) return NULL;
    data = win_reg_value(key, name, &type, &bytes, status);
    if (data && (type == REG_SZ || type == REG_EXPAND_SZ)) text = win_reg_text(data, bytes, &odd);
    else if (data) *status = ERROR_INVALID_DATA;
    free(data);
    RegCloseKey(key);
    return text;
}

wchar_t *win_reg_string(HKEY root, const wchar_t *path, const wchar_t *name) {
    LSTATUS ignored;
    return win_reg_string_or(root, path, name, &ignored);
}

void win_add(WinCtx *c, const char *category, const char *key, const Str *detail) {
    if (strlen(category) + strlen(key) + detail->n + 2 > INV_ITEM_MAX - 1) {
        char hex[65];
        Str d = {0};
        sha256_hex(detail->s, detail->n, 32, hex);
        str_fmt(&d, "sha256_detalhe=%s %s", hex, detail->s);
        inv_add(c->out, category, key, d.s);
        str_free(&d);
    } else {
        inv_add(c->out, category, key, detail->s);
    }
}

static const char *type_name(DWORD type) {
    static const char *const names[] = {"REG_NONE", "REG_SZ", "REG_EXPAND_SZ", "REG_BINARY", "REG_DWORD",
                                        "REG_DWORD_BE", "REG_LINK", "REG_MULTI_SZ"};
    return type < sizeof(names) / sizeof(names[0]) ? names[type] : "outro";
}

static void run_value(WinCtx *c, const char *shown, const wchar_t *name, size_t name_len, DWORD type,
                      const unsigned char *data, DWORD bytes, const WinEnv *env) {
    Str key = {0}, detail = {0};
    str_fmt(&key, "%s\\", shown);
    str_wide(&key, name, name_len, KEY_TEXT_MAX);
    str_fmt(&detail, "tipo=%s", type_name(type));
    if (type == REG_SZ || type == REG_EXPAND_SZ) {
        int odd;
        wchar_t *text = win_reg_text(data, bytes, &odd);
        str_add(&detail, " ");
        win_describe(c, &detail, "comando", text, WIN_CMDLINE, env, key.s);
        if (odd) {
            char hex[65];
            sha256_hex(data, bytes, 32, hex);
            str_fmt(&detail, " dados_depois_do_texto=sim sha256_dados=%s", hex);
        }
        free(text);
    } else {
        char hex[65];
        sha256_hex(data, bytes, 32, hex);
        str_fmt(&detail, " bytes=%lu sha256_dados=%s", bytes, hex);
    }
    win_add(c, "inicio", key.s, &detail);
    str_free(&key), str_free(&detail);
}

void win_run_key(WinCtx *c, HKEY root, const char *root_name, const wchar_t *path, const WinEnv *env) {
    HKEY key;
    Str shown = {0};
    DWORD i, name_cap = 16384, data_cap = 4096;
    wchar_t *name;
    unsigned char *data;
    LSTATUS r = RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (r == ERROR_FILE_NOT_FOUND) return;
    str_fmt(&shown, "%s\\", root_name);
    str_wide(&shown, path, wcslen(path), KEY_TEXT_MAX);
    if (r) {
        if (r == ERROR_ACCESS_DENIED) win_note(c->notes, "sem acesso: %s", shown.s);
        else win_note(c->notes, "%s: erro %ld do Windows", shown.s, r);
        str_free(&shown);
        return;
    }
    name = (wchar_t *)win_alloc(NULL, name_cap * sizeof(*name)); /* the registry's own limit is 16383 */
    data = (unsigned char *)win_alloc(NULL, data_cap);
    for (i = 0;; ++i) {
        DWORD name_len = name_cap, bytes = data_cap, type = 0;
        r = RegEnumValueW(key, i, name, &name_len, NULL, &type, data, &bytes);
        if (r == ERROR_MORE_DATA && data_cap < VALUE_MAX) {
            data_cap = bytes > data_cap && bytes <= VALUE_MAX ? bytes : data_cap * 2;
            data = (unsigned char *)win_alloc(data, data_cap);
            --i;
            continue;
        }
        if (r) break;
        run_value(c, shown.s, name, name_len, type, data, bytes, env);
    }
    if (r != ERROR_NO_MORE_ITEMS) win_note(c->notes, "%s: leitura interrompida, erro %ld do Windows", shown.s, r);
    free(name), free(data);
    RegCloseKey(key);
    str_free(&shown);
}

/* ---- binaries ---------------------------------------------------------------------- */

/* What must not move between the first byte hashed and the last one verified. */
typedef struct Version {
    LONGLONG size, written, changed;
} Version;

static int file_version(HANDLE h, Version *v) {
    FILE_BASIC_INFO times;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || !GetFileInformationByHandleEx(h, FileBasicInfo, &times, sizeof(times))) return 0;
    v->size = size.QuadPart, v->written = times.LastWriteTime.QuadPart, v->changed = times.ChangeTime.QuadPart;
    return 1;
}

static int same_version(HANDLE h, const Version *v) {
    Version now;
    return file_version(h, &now) && now.size == v->size && now.written == v->written && now.changed == v->changed;
}

/* Whole-file SHA-256, or why not. Leaves h at the start: the signature check reads it too. */
static const char *hash_file(HANDLE h, char hex[65], Version *version) {
    static unsigned char buf[1 << 16];
    unsigned char digest[32];
    unsigned long long total = 0;
    LARGE_INTEGER zero;
    Sha256 s;
    DWORD got = 0;
    size_t i;
    if (!file_version(h, version)) return "erro de leitura";
    if ((unsigned long long)version->size > HASH_MAX) return "maior que 256 MiB";
    zero.QuadPart = 0;
    sha256_init(&s);
    do {
        if (!ReadFile(h, buf, sizeof(buf), &got, NULL)) return "erro de leitura";
        total += got;
        if (total > HASH_MAX) return "maior que 256 MiB";
        sha256_update(&s, buf, got);
    } while (got);
    sha256_final(&s, digest);
    for (i = 0; i < 32; ++i) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    if (!SetFilePointerEx(h, zero, NULL, FILE_BEGIN)) return "erro de leitura";
    return same_version(h, version) ? NULL : "mudou durante a leitura";
}

/* The item of one path; returns its key. */
static char *add_binary(WinCtx *c, const wchar_t *path) {
    WinFile f;
    WinOpen r = win_open(path, 0, &f);
    Str detail = {0};
    char *key;
    if (r == WIN_OPENED) {
        char hex[65];
        Version version;
        const char *why = c->no_digest ? NULL : hash_file(f.h, hex, &version);
        key = win_utf8(f.path, KEY_TEXT_MAX);
        if (c->no_digest) {
            str_add(&detail, "arquivo=presente");
        } else {
            if (!why) {
                str_fmt(&detail, "sha256=%s", hex);
                win_signature(f.path, f.h, &detail);
                if (!same_version(f.h, &version)) why = "mudou durante a leitura";
            }
            if (why) {
                str_free(&detail);
                str_fmt(&detail, "sha256=? assinatura=não-verificada (%s)", why);
                win_note(c->notes, "sem hash nem assinatura: %s: %s", key, why);
            }
        }
    } else {
        /* Nothing on disk to take the case from: one spelling for all the sources. */
        wchar_t *lower = win_dup(f.path ? f.path : path, wcslen(f.path ? f.path : path));
        CharLowerW(lower);
        key = win_utf8(lower, KEY_TEXT_MAX);
        free(lower);
        if (r == WIN_MISSING) {
            str_add(&detail, "arquivo=ausente");
        } else if (r == WIN_DENIED) {
            str_add(&detail, "arquivo=sem-acesso");
            win_note(c->notes, "sem acesso: %s", key);
        } else {
            str_fmt(&detail, "arquivo=não-aberto (%s)", f.why);
            win_note(c->notes, "não aberto: %s: %s", key, f.why);
        }
    }
    win_close(&f);
    win_add(c, "binario", key, &detail);
    str_free(&detail);
    return key;
}

const char *win_binary(WinCtx *c, const wchar_t *path) {
    size_t i;
    for (i = 0; i < c->nseen; ++i)
        if (!_wcsicmp(c->seen[i], path)) return c->seen_key[i];
    c->seen = (wchar_t **)win_alloc(c->seen, (i + 1) * sizeof(*c->seen));
    c->seen_key = (char **)win_alloc(c->seen_key, (i + 1) * sizeof(*c->seen_key));
    c->seen[i] = win_dup(path, wcslen(path));
    c->seen_key[i] = add_binary(c, path);
    c->nseen = i + 1;
    return c->seen_key[i];
}

void win_describe(WinCtx *c, Str *detail, const char *label, const wchar_t *cmd, WinCommand kind, const WinEnv *env,
                  const char *origin) {
    int missing;
    wchar_t *full = win_expand(cmd, env, &missing);
    WinTarget t;
    str_fmt(detail, "%s=", label);
    str_wide(detail, cmd, wcslen(cmd), TEXT_MAX);
    t = win_target(full, kind, c->windir, c->folders, win_exists, NULL);
    /* Unknown only in the arguments does not matter; in the program's path it does. */
    if (missing && t.path && !t.found && wcschr(t.path, L'%')) {
        char *shown = win_utf8(cmd, 500);
        win_note(c->notes, "variável desconhecida, binário não verificado: %s: %s", origin, shown);
        free(shown);
        str_add(detail, " binario=?");
    } else if (!t.path) {
        str_add(detail, " binario=nenhum");
    } else if (win_path_kind(t.path, NULL) == WIN_RELATIVE) {
        char *shown = win_utf8(t.path, 500);
        win_note(c->notes, "binário não localizado: %s: %s", origin, shown);
        free(shown);
        str_add(detail, " binario=?");
    } else {
        str_fmt(detail, " binario=%s", win_binary(c, t.path));
        if (t.unquoted) str_add(detail, " sem_aspas=sim");
    }
    free(t.path), free(full);
}

/* ---- who: machine and users ----------------------------------------------------------- */

static void env_from_registry(WinEnv *e, const wchar_t *name, const wchar_t *key, const wchar_t *value) {
    wchar_t *text = win_reg_string(HKEY_LOCAL_MACHINE, key, value);
    int missing;
    if (text) {
        wchar_t *full = win_expand(text, e, &missing);
        win_env_set(e, name, full);
        free(full), free(text);
    }
}

/* Adds the variables stored in an Environment key, expanded with what e already has. */
static void env_from_key(WinEnv *e, HKEY root, const wchar_t *path) {
    HKEY key;
    DWORD i;
    static wchar_t name[16384];
    if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key)) return;
    for (i = 0;; ++i) {
        DWORD n = 16384;
        wchar_t *text, *full;
        int missing;
        if (RegEnumValueW(key, i, name, &n, NULL, NULL, NULL, NULL)) break;
        text = win_reg_string(root, path, name);
        if (!text) continue;
        full = win_expand(text, e, &missing);
        win_env_set(e, name, full);
        free(full), free(text);
    }
    RegCloseKey(key);
}

/* Built from the registry, not from this process, whose variables its user chose. */
static void machine_env(WinCtx *c) {
    wchar_t dir[MAX_PATH], letter[3], *sys, *both, *path;
    int missing;
    if (!GetSystemWindowsDirectoryW(dir, MAX_PATH)) wcscpy(dir, L"C:\\Windows");
    c->windir = win_dup(dir, wcslen(dir));
    swprintf(letter, 3, L"%.2ls", dir);
    win_env_set(&c->env, L"SystemRoot", dir);
    win_env_set(&c->env, L"windir", dir);
    win_env_set(&c->env, L"SystemDrive", letter);
    env_from_registry(&c->env, L"ProgramFiles", CURRENT, L"ProgramFilesDir");
    env_from_registry(&c->env, L"ProgramW6432", CURRENT, L"ProgramFilesDir");
    env_from_registry(&c->env, L"ProgramFiles(x86)", CURRENT, L"ProgramFilesDir (x86)");
    env_from_registry(&c->env, L"CommonProgramFiles", CURRENT, L"CommonFilesDir");
    env_from_registry(&c->env, L"CommonProgramW6432", CURRENT, L"CommonFilesDir");
    env_from_registry(&c->env, L"CommonProgramFiles(x86)", CURRENT, L"CommonFilesDir (x86)");
    env_from_registry(&c->env, L"ProgramData", PROFILES, L"ProgramData");
    env_from_registry(&c->env, L"ALLUSERSPROFILE", PROFILES, L"ProgramData");
    env_from_registry(&c->env, L"PUBLIC", PROFILES, L"Public");
    env_from_key(&c->env, HKEY_LOCAL_MACHINE, SESSION);
    /* Where Windows looks for a bare name: System32, the Windows folder, then the machine's PATH. */
    sys = win_join(dir, L"\\System32;");
    both = win_join(sys, dir);
    path = win_env_get(&c->env, L"Path", 4) ? win_join(L";", win_env_get(&c->env, L"Path", 4)) : win_dup(L"", 0);
    free(sys);
    sys = win_join(both, path);
    c->folders = win_expand(sys, &c->env, &missing);
    free(sys), free(both), free(path);
}

const WinUser *win_user(const WinCtx *c, const wchar_t *sid) {
    size_t i;
    for (i = 0; i < c->nusers; ++i)
        if (!_wcsicmp(c->users[i].sid, sid)) return &c->users[i];
    return NULL;
}

static void user_env(const WinCtx *c, WinUser *u) {
    wchar_t *p, *key;
    win_env_copy(&u->env, &c->env);
    if (u->profile) {
        win_env_set(&u->env, L"USERPROFILE", u->profile);
        p = win_join(u->profile, L"\\AppData\\Roaming");
        win_env_set(&u->env, L"APPDATA", p);
        free(p);
        p = win_join(u->profile, L"\\AppData\\Local");
        win_env_set(&u->env, L"LOCALAPPDATA", p);
        free(p);
        if (wcslen(u->profile) > 2) win_env_set(&u->env, L"HOMEPATH", u->profile + 2);
        p = win_dup(u->profile, wcslen(u->profile) < 2 ? wcslen(u->profile) : 2);
        win_env_set(&u->env, L"HOMEDRIVE", p);
        free(p);
    }
    /* Last, as Windows does: a user may redefine %windir% for their own programs. */
    if (u->loaded) {
        wchar_t *machine_path = win_env_get(&u->env, L"Path", 4)
                                    ? win_dup(win_env_get(&u->env, L"Path", 4), wcslen(win_env_get(&u->env, L"Path", 4)))
                                    : NULL;
        /* What the logon set (USERNAME, a redirected APPDATA), then the user's own. */
        key = win_join(u->sid, L"\\Volatile Environment");
        env_from_key(&u->env, HKEY_USERS, key);
        free(key);
        key = win_join(u->sid, L"\\Environment");
        env_from_key(&u->env, HKEY_USERS, key);
        free(key);
        if (machine_path) win_env_set(&u->env, L"Path", machine_path);
        free(machine_path);
    }
}

static WinUser *add_user(WinCtx *c, const wchar_t *sid) {
    WinUser *u;
    size_t i;
    for (i = 0; i < c->nusers; ++i)
        if (!_wcsicmp(c->users[i].sid, sid)) return &c->users[i];
    c->users = (WinUser *)win_alloc(c->users, (i + 1) * sizeof(*c->users));
    u = &c->users[i];
    memset(u, 0, sizeof(*u));
    u->sid = win_dup(sid, wcslen(sid));
    c->nusers = i + 1;
    return u;
}

static int user_cmp(const void *a, const void *b) {
    return _wcsicmp(((const WinUser *)a)->sid, ((const WinUser *)b)->sid);
}

/* Profiles on this machine and hives loaded now. .DEFAULT is another name of S-1-5-18. */
static void find_users(WinCtx *c) {
    HKEY key;
    DWORD i;
    wchar_t name[256];
    size_t j;
    LSTATUS r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROFILES, 0, KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &key);
    if (r) {
        win_note(c->notes, "lista de perfis: erro %ld do Windows", r);
    } else {
        for (i = 0;; ++i) {
            DWORD n = 256;
            r = RegEnumKeyExW(key, i, name, &n, NULL, NULL, NULL, NULL);
            if (r) break;
            if (!wcsncmp(name, L"S-1-", 4) && !wcschr(name, L'.')) add_user(c, name); /* not "<sid>.bak" */
        }
        if (r != ERROR_NO_MORE_ITEMS) win_note(c->notes, "lista de perfis interrompida: erro %ld do Windows", r);
        RegCloseKey(key);
    }
    for (i = 0;; ++i) {
        DWORD n = 256;
        r = RegEnumKeyExW(HKEY_USERS, i, name, &n, NULL, NULL, NULL, NULL);
        if (r) break;
        if (wcsncmp(name, L"S-1-", 4) || wcsstr(name, L"_Classes")) continue;
        add_user(c, name)->loaded = 1;
    }
    if (r != ERROR_NO_MORE_ITEMS) win_note(c->notes, "HKU: erro %ld do Windows", r);
    if (c->nusers) qsort(c->users, c->nusers, sizeof(*c->users), user_cmp);
    for (j = 0; j < c->nusers; ++j) {
        WinUser *u = &c->users[j];
        wchar_t *slash = win_join(PROFILES L"\\", u->sid), *path = win_reg_string(HKEY_LOCAL_MACHINE, slash, L"ProfileImagePath");
        int missing;
        if (path) u->profile = win_expand(path, &c->env, &missing);
        free(path), free(slash);
        user_env(c, u);
    }
}

/* ---- Run keys and Startup folders --------------------------------------------------------- */

static void collect_run(WinCtx *c) {
    static const wchar_t *const keys[] = {CURRENT L"\\Run", CURRENT L"\\RunOnce", CURRENT32 L"\\Run", CURRENT32 L"\\RunOnce"};
    size_t i, k;
    for (k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k) win_run_key(c, HKEY_LOCAL_MACHINE, "HKLM", keys[k], &c->env);
    for (i = 0; i < c->nusers; ++i) {
        const WinUser *u = &c->users[i];
        if (!u->loaded) {
            char *sid = win_utf8(u->sid, 200);
            win_note(c->notes, "usuário %s sem sessão aberta: as chaves Run dele não foram lidas, e a pasta Inicializar lida é a padrão", sid);
            free(sid);
            continue;
        }
        for (k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k) {
            wchar_t *user = win_join(u->sid, L"\\"), *path = win_join(user, keys[k]);
            win_run_key(c, HKEY_USERS, "HKU", path, &u->env);
            free(user), free(path);
        }
    }
}

/* The target written in a shortcut. It is parsed from bytes already read and never
 * resolved: IShellLink::Resolve searches the network and may rewrite the file. */
static void describe_link(WinCtx *c, HANDLE h, Str *detail, const WinEnv *env, const char *origin) {
    unsigned char *bytes = (unsigned char *)win_alloc(NULL, LINK_MAX);
    static wchar_t text[32768];
    IShellLinkW *link = NULL;
    IPersistStream *persist = NULL;
    IStream *stream = NULL;
    DWORD got = 0;
    int ok = 0;
    if (ReadFile(h, bytes, LINK_MAX, &got, NULL) && got < LINK_MAX && (stream = SHCreateMemStream(bytes, got)) != NULL &&
        SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)) &&
        SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistStream, (void **)&persist)))
        ok = SUCCEEDED(IPersistStream_Load(persist, stream));
    if (!ok) {
        str_add(detail, " destino=?");
        win_note(c->notes, "atalho ilegível: %s", origin);
    } else {
        text[0] = 0;
        if (IShellLinkW_GetPath(link, text, 32768, NULL, SLGP_RAWPATH) == S_OK && text[0]) {
            str_add(detail, " ");
            win_describe(c, detail, "destino", text, WIN_FILE, env, origin);
        } else {
            str_add(detail, " destino=nenhum-arquivo"); /* a packaged app or a shell object */
        }
        text[0] = 0;
        if (SUCCEEDED(IShellLinkW_GetArguments(link, text, 32768)) && text[0]) {
            str_add(detail, " argumentos=");
            str_wide(detail, text, wcslen(text), TEXT_MAX);
        }
    }
    if (persist) IPersistStream_Release(persist);
    if (link) IShellLinkW_Release(link);
    if (stream) IStream_Release(stream);
    free(bytes);
}

static void startup_file(WinCtx *c, const wchar_t *path, const WinEnv *env) {
    WinFile f;
    const wchar_t *dot = wcsrchr(path, L'.');
    char *key, hex[65];
    Str detail = {0};
    const char *why;
    Version version;
    if (!dot || _wcsicmp(dot, L".lnk")) {
        key = win_utf8(path, KEY_TEXT_MAX);
        str_fmt(&detail, "binario=%s", win_binary(c, path));
    } else if (win_open(path, 0, &f) != WIN_OPENED) {
        win_close(&f);
        key = win_utf8(path, KEY_TEXT_MAX);
        str_fmt(&detail, "binario=%s", win_binary(c, path)); /* says why it was not read */
    } else {
        key = win_utf8(f.path, KEY_TEXT_MAX);
        why = hash_file(f.h, hex, &version);
        str_fmt(&detail, "sha256=%s", why ? "?" : hex);
        if (why) win_note(c->notes, "sem hash: %s: %s", key, why);
        else describe_link(c, f.h, &detail, env, key);
        win_close(&f);
    }
    win_add(c, "inicio", key, &detail);
    str_free(&detail);
    free(key);
}

static void startup_folder(WinCtx *c, const wchar_t *folder, const WinEnv *env) {
    WinFile f;
    WinOpen r = win_open(folder, 1, &f);
    WIN32_FIND_DATAW d;
    wchar_t *verbatim, *pattern;
    HANDLE h;
    if (r != WIN_OPENED) {
        char *shown = win_utf8(folder, 1000);
        if (r == WIN_DENIED) win_note(c->notes, "sem acesso: %s", shown);
        else if (r != WIN_MISSING) win_note(c->notes, "não aberto: %s: %s", shown, f.why);
        free(shown);
        win_close(&f);
        return;
    }
    verbatim = win_join(L"\\\\?\\", f.path);
    pattern = win_join(verbatim, L"\\*");
    h = FindFirstFileW(pattern, &d);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        char *shown = win_utf8(f.path, 1000);
        if (error == ERROR_ACCESS_DENIED) win_note(c->notes, "sem acesso: %s", shown);
        else if (error != ERROR_FILE_NOT_FOUND) win_note(c->notes, "não listada: %s: erro %lu do Windows", shown, error);
        free(shown);
    } else {
        do {
            wchar_t *base, *full;
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue; /* Explorer does not start folders' contents */
            base = win_join(f.path, L"\\");
            full = win_join(base, d.cFileName);
            startup_file(c, full, env);
            free(base), free(full);
        } while ((SetLastError(0), FindNextFileW(h, &d)));
        if (GetLastError() != ERROR_NO_MORE_FILES) {
            char *shown = win_utf8(f.path, 1000);
            win_note(c->notes, "lista interrompida: %s: erro %lu do Windows", shown, GetLastError());
            free(shown);
        }
        FindClose(h);
    }
    free(verbatim), free(pattern);
    win_close(&f);
}

/* The folder in User Shell Folders, which a user can point elsewhere, or the usual one. */
static void startup_of(WinCtx *c, HKEY root, const wchar_t *key, const wchar_t *value, const wchar_t *fallback,
                       const WinEnv *env) {
    LSTATUS status;
    wchar_t *set = win_reg_string_or(root, key, value, &status), *full;
    int missing;
    if (!set && status != ERROR_FILE_NOT_FOUND) {
        char *shown = win_utf8(key, 1000);
        win_note(c->notes, "pasta Inicializar configurada em %s: erro %ld do Windows; lida a padrão", shown, status);
        free(shown);
    }
    full = win_expand(set ? set : fallback, env, &missing);
    if (missing) {
        char *shown = win_utf8(full, 1000);
        win_note(c->notes, "pasta de inicialização com variável desconhecida: %s", shown);
        free(shown);
    } else {
        startup_folder(c, full, env);
    }
    free(set), free(full);
}

static void collect_startup(WinCtx *c) {
    size_t i;
    startup_of(c, HKEY_LOCAL_MACHINE, CURRENT L"\\Explorer\\User Shell Folders", L"Common Startup",
               L"%ProgramData%\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", &c->env);
    for (i = 0; i < c->nusers; ++i) {
        const WinUser *u = &c->users[i];
        wchar_t *key;
        if (!u->profile && !u->loaded) continue;
        key = win_join(u->sid, L"\\" CURRENT L"\\Explorer\\User Shell Folders");
        startup_of(c, HKEY_USERS, key, L"Startup", L"%APPDATA%\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", &u->env);
        free(key);
    }
}

/* ---- the whole ----------------------------------------------------------------------------- */

static int elevated(void) {
    HANDLE t;
    TOKEN_ELEVATION e;
    DWORD got = 0;
    int r = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return 0;
    if (GetTokenInformation(t, TokenElevation, &e, sizeof(e), &got)) r = e.TokenIsElevated != 0;
    CloseHandle(t);
    return r;
}

static void free_ctx(WinCtx *c) {
    size_t i;
    for (i = 0; i < c->nusers; ++i) {
        free(c->users[i].sid), free(c->users[i].profile);
        win_env_free(&c->users[i].env);
    }
    for (i = 0; i < c->nseen; ++i) free(c->seen[i]), free(c->seen_key[i]);
    for (i = 0; i < c->nservices; ++i) free(c->services[i].name);
    free(c->users), free(c->seen), free(c->seen_key), free(c->services);
    free(c->windir), free(c->folders);
    win_env_free(&c->env);
}

int win_collect(unsigned parts, InvList *out, InvList *notes) {
    WinCtx c;
    /* No "insert a disk" box, and COM for shortcuts, tasks and WMI. */
    UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    memset(&c, 0, sizeof(c));
    c.out = out, c.notes = notes;
    c.elevated = elevated();
    c.no_digest = (parts & WIN_NO_DIGEST) != 0;
    if (!c.elevated)
        inv_note(notes, "sem elevação: o Windows omite sem avisar serviços e tarefas que este usuário não pode ver");
#if !defined(_WIN64)
    inv_note(notes, "programa de 32 bits: System32 é redirecionada e os hashes de lá podem ser de outro arquivo");
#endif
    if (FAILED(com)) win_note(notes, "COM indisponível (0x%08lX): sem tarefas, WMI e atalhos", (unsigned long)com);
    machine_env(&c);
    find_users(&c);
    if (parts & WIN_PART_RUN) collect_run(&c);
    if (parts & WIN_PART_STARTUP) collect_startup(&c);
    if (parts & (WIN_PART_SERVICES | WIN_PART_PORTS)) win_collect_services(&c, parts); /* and the ports they open */
    if ((parts & WIN_PART_TASKS) && SUCCEEDED(com)) win_collect_tasks(&c);
    if ((parts & WIN_PART_WMI) && SUCCEEDED(com)) win_collect_wmi(&c);
    if (parts & WIN_PART_ACCOUNTS) win_collect_accounts(&c);
    free_ctx(&c);
    if (SUCCEEDED(com)) CoUninitialize();
    SetErrorMode(mode);
    inv_finish(out);
    return 1;
}

int inventory_collect(const char *root, InvList *out, InvList *notes) {
    if (root && *root) {
        inv_note(notes, "--raiz só existe no Linux: no Windows a coleta lê esta máquina");
        return 0;
    }
    return win_collect(WIN_PART_ALL, out, notes);
}
