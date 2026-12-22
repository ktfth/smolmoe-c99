/* Tests of the Windows collection of smolmoe-inventario (make inventario, on Windows).
 *
 * Pure parts with hostile values; opening rules against real links, streams and denied
 * files in a temporary folder; and an integration run that adds its own value to
 * HKCU\...\Run and must see exactly that line in the real --comparar. The value has a
 * random name, points to a file that does not exist, and is removed by a parent process
 * that outlives the one that created it. Nothing else on the machine is changed. */
#include "inventory_win.h"
#include "sha256.h"

#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winioctl.h>

static int failures;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        if (!(cond)) {                                           \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
            ++failures;                                          \
        }                                                        \
    } while (0)

#define CHILD_MS 300000
#define RUN L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define GHOST L"\"C:\\smolmoe-teste-inexistente\\nada.exe\" /teste"

static wchar_t tmp[MAX_PATH]; /* this run's own folder */

static const char *find(const InvList *l, const char *prefix) {
    size_t i;
    for (i = 0; i < l->count; ++i)
        if (!strncmp(l->items[i], prefix, strlen(prefix))) return l->items[i];
    return NULL;
}

static int has(const InvList *l, const char *part) {
    size_t i;
    for (i = 0; i < l->count; ++i)
        if (strstr(l->items[i], part)) return 1;
    return 0;
}

/* The value itself, whatever its type: 1 ours, 0 absent, -1 something else. */
static int run_value_state(const wchar_t *name) {
    HKEY k;
    DWORD type = 0, bytes = 0;
    LSTATUS r = RegOpenKeyExW(HKEY_CURRENT_USER, RUN, 0, KEY_QUERY_VALUE, &k);
    unsigned char *data;
    int ours;
    if (r) return r == ERROR_FILE_NOT_FOUND ? 0 : -1;
    data = win_reg_value(k, name, &type, &bytes, &r);
    RegCloseKey(k);
    if (!data) return r == ERROR_FILE_NOT_FOUND ? 0 : -1;
    ours = type == REG_SZ && bytes == sizeof(GHOST) && !memcmp(data, GHOST, bytes);
    free(data);
    return ours ? 1 : -1;
}

static wchar_t *in_tmp(const wchar_t *name) {
    wchar_t *dir = win_join(tmp, L"\\"), *p = win_join(dir, name);
    free(dir);
    return p;
}

static void put_file(const wchar_t *path, const char *text) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD n = 0;
    CHECK(h != INVALID_HANDLE_VALUE, "cannot create %ls: %lu", path, GetLastError());
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, text, (DWORD)strlen(text), &n, NULL);
    CloseHandle(h);
}

/* ---- pure parts --------------------------------------------------------------- */

static void test_text(void) {
    static const wchar_t accents[] = L"C:\\Usu\x00e1rios\\\x65e5\x672c \xD83D\xDE00";
    wchar_t big[3000];
    char *a = win_utf8(accents, 4000), *b;
    Str s = {0}, t = {0};
    size_t i;
    CHECK(!strcmp(a, "C:\\Usu\303\241rios\\\346\227\245\346\234\254 \360\237\230\200"), "utf-8: %s", a);
    free(a);
    /* Lossy values keep a digest, so two of them never look the same. */
    a = win_utf8(L"a\tb", 100), b = win_utf8(L"a\nb", 100);
    CHECK(!strncmp(a, "a?b [sha256:", 12) && strcmp(a, b), "%s / %s", a, b);
    free(a), free(b);
    a = win_utf8(L"x\xD800y", 100);
    CHECK(!strncmp(a, "x?y [sha256:", 12), "lone surrogate: %s", a);
    free(a);
    /* A value written to look like a digested one is not taken for it. */
    b = win_utf8(L"a\tb", 100);
    {
        wchar_t *forged = win_wide(b);
        a = win_utf8(forged, 4000);
        CHECK(strcmp(a, b), "forged mark: %s", a);
        free(forged), free(a), free(b);
    }
    /* A change after the cut shows, and no character is split. */
    for (i = 0; i < 2999; ++i) big[i] = 0x00e1;
    big[2999] = 0;
    str_wide(&s, big, 2999, 101);
    big[2990] = L'x';
    str_wide(&t, big, 2999, 101);
    CHECK(strcmp(s.s, t.s) && s.n < 200 && !strncmp(s.s + 100, " [sha256:", 9), "cut: %s", s.s);
    str_free(&s), str_free(&t);
}

static void test_registry_text(void) {
    static const unsigned char none[] = {'C', 0, ':', 0}, odd_size[] = {'C', 0, ':', 0, 'x'};
    static const unsigned char tail[] = {'a', 0, 0, 0, 'b', 0}, two[] = {'a', 0, 0, 0, 0, 0};
    int odd;
    wchar_t *w = win_reg_text(none, sizeof(none), &odd);
    CHECK(!wcscmp(w, L"C:") && !odd, "no terminator");
    free(w), w = win_reg_text(odd_size, sizeof(odd_size), &odd);
    CHECK(!wcscmp(w, L"C:") && odd, "odd byte count");
    free(w), w = win_reg_text(tail, sizeof(tail), &odd);
    CHECK(!wcscmp(w, L"a") && odd, "data after the NUL");
    free(w), w = win_reg_text(two, sizeof(two), &odd);
    CHECK(!wcscmp(w, L"a") && !odd, "extra NULs are not data");
    free(w), w = win_reg_text(NULL, 0, &odd);
    CHECK(!*w && !odd, "empty value");
    free(w);
}

static void expect_expand(const WinEnv *e, const wchar_t *in, const wchar_t *want, int missing) {
    int m;
    wchar_t *got = win_expand(in, e, &m);
    CHECK(!wcscmp(got, want) && m == missing, "expand %ls -> %ls (%d)", in, got, m);
    free(got);
}

static void test_expand(void) {
    WinEnv a = {0}, b = {0};
    win_env_set(&a, L"APPDATA", L"C:\\Users\\ana\\AppData");
    win_env_set(&b, L"APPDATA", L"C:\\Users\\bob\\AppData");
    SetEnvironmentVariableW(L"SMOLMOE_SO_AQUI", L"vazou");
    expect_expand(&a, L"%appdata%\\x.exe", L"C:\\Users\\ana\\AppData\\x.exe", 0);
    expect_expand(&b, L"%APPDATA%\\x.exe", L"C:\\Users\\bob\\AppData\\x.exe", 0);
    expect_expand(&a, L"%SMOLMOE_SO_AQUI%\\x", L"%SMOLMOE_SO_AQUI%\\x", 1); /* never this process's */
    expect_expand(&a, L"100% %APPDATA%", L"100% C:\\Users\\ana\\AppData", 0);
    expect_expand(&a, L"%", L"%", 0);
    win_env_set(&a, L"appdata", L"D:\\");
    CHECK(a.count == 1 && !wcscmp(a.value[0], L"D:\\"), "names are case-insensitive");
    /* A small value that asks for hundreds of MiB stops at what a command line can hold. */
    {
        wchar_t *big = (wchar_t *)win_alloc(NULL, 30001 * sizeof(wchar_t)), *many = win_dup(L"", 0), *got;
        size_t i;
        int m;
        for (i = 0; i < 30000; ++i) big[i] = L'x';
        big[i] = 0;
        win_env_set(&a, L"B", big);
        for (i = 0; i < 100; ++i) {
            wchar_t *next = win_join(many, L"%B%");
            free(many);
            many = next;
        }
        got = win_expand(many, &a, &m);
        CHECK(m == 99 && wcslen(got) == 30000 + 99 * 3, "bounded: %d, %zu", m, wcslen(got));
        free(got), free(many), free(big);
    }
    win_env_free(&a), win_env_free(&b);
}

static void expect_kind(const wchar_t *in, WinPathKind want, const wchar_t *local) {
    wchar_t *got = NULL;
    WinPathKind k = win_path_kind(in, &got);
    CHECK(k == want && (local ? got && !wcscmp(got, local) : !got), "kind of %ls: %d %ls", in, (int)k, got ? got : L"-");
    free(got);
}

static void test_kinds(void) {
    expect_kind(L"C:\\a\\.\\b\\..\\c.exe", WIN_LOCAL, L"C:\\a\\c.exe");
    expect_kind(L"c:/a//b.exe", WIN_LOCAL, L"C:\\a\\b.exe");
    expect_kind(L"C:\\..\\..\\a", WIN_LOCAL, L"C:\\a");
    expect_kind(L"C:\\a. \\b.exe ", WIN_LOCAL, L"C:\\a\\b.exe"); /* Win32 drops trailing dots and spaces */
    expect_kind(L"\\\\?\\C:\\a\\b", WIN_LOCAL, L"C:\\a\\b");
    expect_kind(L"\\??\\C:\\a\\b", WIN_LOCAL, L"C:\\a\\b");
    expect_kind(L"\\\\.\\C:\\a", WIN_LOCAL, L"C:\\a");
    expect_kind(L"\\\\srv\\c$\\a.exe", WIN_REMOTE, NULL);
    expect_kind(L"//srv/share/a.exe", WIN_REMOTE, NULL);
    expect_kind(L"\\/srv\\share", WIN_REMOTE, NULL);
    expect_kind(L"\\\\?\\UNC\\srv\\share\\a", WIN_REMOTE, NULL);
    expect_kind(L"\\\\?\\unc\\srv\\share\\a", WIN_REMOTE, NULL);
    expect_kind(L"\\??\\UNC\\srv\\share\\a", WIN_REMOTE, NULL);
    expect_kind(L"\\\\srv@SSL\\DavWWWRoot\\a", WIN_REMOTE, NULL);
    expect_kind(L"\\\\?\\GLOBALROOT\\Device\\Mup\\srv\\a", WIN_DEVICE, NULL);
    expect_kind(L"\\\\.\\pipe\\x", WIN_DEVICE, NULL);
    expect_kind(L"\\\\.\\PhysicalDrive0", WIN_DEVICE, NULL);
    expect_kind(L"C:", WIN_RELATIVE, NULL);
    expect_kind(L"C:a.exe", WIN_RELATIVE, NULL);
    expect_kind(L"\\a.exe", WIN_RELATIVE, NULL);
    expect_kind(L"a.exe", WIN_RELATIVE, NULL);
    expect_kind(L"", WIN_RELATIVE, NULL);
}

/* A fake disk: the ';'-separated paths that exist, and "?folder" for one this user may not
 * look into. Fails the test on any remote probe. */
static int fake_exists(void *ctx, const wchar_t *path) {
    const wchar_t *p = *(const wchar_t *const *)ctx;
    size_t n = wcslen(path);
    CHECK(win_path_kind(path, NULL) == WIN_LOCAL, "probed %ls", path);
    while (*p) {
        size_t len = wcscspn(p, L";");
        if (*p == L'?' && len - 1 < n && !_wcsnicmp(p + 1, path, len - 1) && path[len - 1] == L'\\') return -1;
        if (len == n && !_wcsnicmp(p, path, n)) return 1;
        p += len + (p[len] == L';');
    }
    return 0;
}

static void expect_target(const wchar_t *disk, const wchar_t *cmd, WinCommand kind, const wchar_t *want, int found,
                          int unquoted) {
    WinTarget t = win_target(cmd, kind, L"C:\\Windows", L"C:\\Windows\\System32;C:\\Windows", fake_exists, &disk);
    CHECK(t.path ? want && !_wcsicmp(t.path, want) : !want, "target of %ls: %ls", cmd, t.path ? t.path : L"-");
    CHECK(t.found == found && t.unquoted == unquoted, "target of %ls: found %d unquoted %d", cmd, t.found, t.unquoted);
    free(t.path);
}

static void test_targets(void) {
    static const wchar_t app[] = L"C:\\Program Files\\App\\a b.exe";
    expect_target(app, L"\"C:\\Program Files\\App\\a b.exe\" /x \"y z\"", WIN_CMDLINE, app, 1, 0);
    expect_target(app, L"C:\\Program Files\\App\\a b.exe /x y", WIN_CMDLINE, app, 1, 1);
    /* What Windows would start first, not what the author meant. */
    expect_target(L"C:\\Program.exe;C:\\Program Files\\App\\a b.exe", L"C:\\Program Files\\App\\a b.exe /x", WIN_CMDLINE,
                  L"C:\\Program.exe", 1, 0);
    expect_target(L"", L"C:\\Program Files\\App\\some.exe -k", WIN_CMDLINE, L"C:\\Program Files\\App\\some.exe", 0, 1);
    expect_target(L"", L"C:\\x\\a.exe -k", WIN_CMDLINE, L"C:\\x\\a.exe", 0, 0);
    expect_target(L"C:\\Windows\\System32\\svchost.exe", L"svchost -k a", WIN_CMDLINE,
                  L"C:\\Windows\\System32\\svchost.exe", 1, 0);
    expect_target(L"C:\\v1.2\\run.exe", L"C:\\v1.2\\run -k", WIN_CMDLINE, L"C:\\v1.2\\run.exe", 1, 0);
    /* A denied folder answers "denied" for every name in it: that is not a file. */
    expect_target(L"?C:\\so root", L"C:\\so root\\a b.exe -x", WIN_CMDLINE, L"C:\\so root\\a b.exe", 1, 1);
    expect_target(L"?C:\\Windows\\System32", L"not used", WIN_CMDLINE, L"not", 0, 0);
    expect_target(L"?C:\\Windows\\System32;C:\\Windows\\x.cmd", L"x.cmd", WIN_CMDLINE, L"C:\\Windows\\x.cmd", 1, 0);
    expect_target(L"", L"nada.exe", WIN_CMDLINE, L"nada.exe", 0, 0);
    expect_target(L"", L"   ", WIN_CMDLINE, NULL, 0, 0);
    expect_target(L"", L"\"\" x", WIN_CMDLINE, NULL, 0, 0);
    expect_target(L"C:\\a b\\c.exe", L"\"C:\\a b\\c.exe", WIN_CMDLINE, L"C:\\a b\\c.exe", 1, 0);
    expect_target(app, app, WIN_FILE, app, 1, 0);
    expect_target(app, L"\"C:\\Program Files\\App\\a b.exe\"", WIN_FILE, app, 1, 0);
    expect_target(L"", L"\\\\srv\\a b\\x.exe /q", WIN_CMDLINE, L"\\\\srv\\a b\\x.exe", 0, 1);
    expect_target(L"C:\\Windows\\System32\\drivers\\d.sys", L"System32\\drivers\\d.sys", WIN_DRIVER_FILE,
                  L"C:\\Windows\\System32\\drivers\\d.sys", 1, 0);
    expect_target(L"C:\\Windows\\System32\\drivers\\d.sys", L"\\SystemRoot\\System32\\drivers\\d.sys", WIN_DRIVER_FILE,
                  L"C:\\Windows\\System32\\drivers\\d.sys", 1, 0);
    expect_target(L"C:\\Windows\\d.sys", L"\"\\SystemRoot\\d.sys\"", WIN_DRIVER_FILE, L"C:\\Windows\\d.sys", 1, 0);
    expect_target(L"C:\\d.sys", L"\\??\\C:\\d.sys", WIN_DRIVER_FILE, L"C:\\d.sys", 1, 0);
}

static void test_service_names(void) {
    wchar_t *t = win_service_template(L"CDPUserSvc_5f3a1");
    CHECK(t && !wcscmp(t, L"CDPUserSvc"), "per-user name");
    free(t);
    CHECK(!win_service_template(L"CDPUserSvc") && !win_service_template(L"a_") && !win_service_template(L"_12") &&
              !win_service_template(L"svc_12g"),
          "not per-user names");
}

static void test_endpoints(void) {
    static const unsigned char any4[4] = {0}, lo4[4] = {127, 9, 0, 1}, lan[4] = {192, 168, 0, 2};
    unsigned char v6[16] = {0};
    char s[96];
    /* The table keeps the port in network order in the low 16 bits; the rest may be garbage. */
    CHECK(win_endpoint(s, sizeof(s), "tcp", any4, 0, 0, 0xABCDBD01ul) && !strcmp(s, "tcp 0.0.0.0:445"), "%s", s);
    CHECK(!win_endpoint(s, sizeof(s), "tcp", lo4, 0, 0, 0xBD01) && !strcmp(s, "tcp 127.9.0.1:445"), "%s", s);
    CHECK(win_endpoint(s, sizeof(s), "udp", lan, 0, 0, 0x3500) && !strcmp(s, "udp 192.168.0.2:53"), "%s", s);
    CHECK(win_endpoint(s, sizeof(s), "tcp", v6, 1, 0, 0xBD01) && !strcmp(s, "tcp [::]:445"), "%s", s);
    v6[15] = 1;
    CHECK(!win_endpoint(s, sizeof(s), "tcp", v6, 1, 0, 0xBD01) && !strcmp(s, "tcp [::1]:445"), "%s", s);
    v6[10] = v6[11] = 0xff, v6[12] = 127;
    CHECK(!win_endpoint(s, sizeof(s), "tcp", v6, 1, 0, 0xBD01), "mapped loopback: %s", s);
    memset(v6, 0, sizeof(v6));
    v6[0] = 0xfe, v6[1] = 0x80, v6[15] = 1;
    CHECK(win_endpoint(s, sizeof(s), "tcp", v6, 1, 7, 0xBD01) && !strcmp(s, "tcp [fe80::1%7]:445"), "%s", s);
}

#define TASK(principal, triggers, actions)                                                                       \
    L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"                                                           \
    L"<Task version=\"1.4\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\"><Triggers>" triggers \
    L"</Triggers><Principals><Principal id=\"A\">" principal L"</Principal></Principals><Settings><Hidden>true"  \
    L"</Hidden></Settings><Actions Context=\"A\">" actions L"</Actions></Task>"

static void test_task_xml(void) {
    WinTask t;
    CHECK(win_task_parse(TASK(L"<UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel>",
                              L"<LogonTrigger><Enabled>true</Enabled></LogonTrigger><CalendarTrigger><StartBoundary>2026"
                              L"</StartBoundary><ScheduleByWeek><WeeksInterval>1</WeeksInterval><DaysOfWeek><Monday /><Friday /></DaysOfWeek></ScheduleByWeek></CalendarTrigger>",
                              L"<Exec><Command>C:\\a &amp; b\\x.exe</Command><Arguments>/q \x00e1</Arguments></Exec>"
                              L"<ComHandler><ClassId>{AA}</ClassId><Data><![CDATA[d]]></Data></ComHandler>"),
                         &t),
          "valid task");
    CHECK(t.hidden && t.user && !wcscmp(t.user, L"S-1-5-18") && t.level && !wcscmp(t.level, L"HighestAvailable"),
          "principal");
    CHECK(t.triggers.s && !strcmp(t.triggers.s, "LogonTrigger{Enabled=true} CalendarTrigger{StartBoundary=2026 "
                                                "WeeksInterval=1 Monday Friday}"),
          "triggers: %s", t.triggers.s ? t.triggers.s : "-");
    CHECK(t.nactions == 2, "%zu actions", t.nactions);
    if (t.nactions == 2) {
        CHECK(!wcscmp(t.actions[0].command, L"C:\\a & b\\x.exe") && !wcscmp(t.actions[0].arguments, L"/q \x00e1"), "exec");
        CHECK(!wcscmp(t.actions[1].kind, L"ComHandler") && !wcscmp(t.actions[1].clsid, L"{AA}") &&
                  !wcscmp(t.actions[1].data, L"d"),
              "handler");
    }
    win_task_free(&t);
    CHECK(!win_task_parse(L"<Task><Actions>", &t), "cut XML");
    win_task_free(&t);
    CHECK(!win_task_parse(L"<!DOCTYPE Task [<!ENTITY x SYSTEM \"\\\\srv\\s\\x\">]><Task>&x;</Task>", &t), "DTD");
    win_task_free(&t);
}

/* ---- opening -------------------------------------------------------------------- */

static WinOpen open_state(const wchar_t *path, char why[256]) {
    WinFile f;
    WinOpen r = win_open(path, 0, &f);
    snprintf(why, 256, "%s", f.why);
    win_close(&f);
    return r;
}

/* mklink /J without cmd: a mount point whose substitute name is target. */
static int make_junction(const wchar_t *link, const wchar_t *target) {
    union {
        DWORD d[512];
        WORD w[1024];
        unsigned char b[2048];
    } buf;
    size_t bytes = wcslen(target) * 2;
    DWORD got;
    HANDLE h;
    BOOL ok;
    memset(&buf, 0, sizeof(buf));
    if (!CreateDirectoryW(link, NULL)) return 0;
    h = CreateFileW(link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                    NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    buf.d[0] = (DWORD)IO_REPARSE_TAG_MOUNT_POINT;
    buf.w[2] = (WORD)(8 + bytes + 4); /* ReparseDataLength */
    buf.w[5] = (WORD)bytes;           /* SubstituteNameLength */
    buf.w[6] = (WORD)(bytes + 2);     /* PrintNameOffset */
    memcpy(buf.b + 16, target, bytes);
    ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &buf, (DWORD)(8 + 8 + bytes + 4), NULL, 0, &got, NULL);
    CloseHandle(h);
    return ok != 0;
}

static void test_links(void) {
    wchar_t *dir = in_tmp(L"real"), *link = in_tmp(L"link"), *deep, *p, *nt;
    char why[256];
    WinFile f;
    PSECURITY_DESCRIPTOR sd = NULL;
    CreateDirectoryW(dir, NULL);
    deep = in_tmp(L"real\\x.exe");
    put_file(deep, "x");
    p = in_tmp(L"link\\x.exe");
    /* A junction is followed by hand, so its target passes the same rules. */
    nt = win_join(L"\\??\\", dir);
    CHECK(make_junction(link, nt), "junction: %lu", GetLastError());
    CHECK(win_open(p, 0, &f) == WIN_OPENED && f.path && wcsstr(f.path, L"\\real\\x.exe"), "through a junction: %s", f.why);
    win_close(&f);
    free(nt);
    RemoveDirectoryW(link);
    if (make_junction(link, L"\\??\\UNC\\127.0.0.1\\c$"))
        CHECK(open_state(p, why) == WIN_REFUSED && strstr(why, "rede"), "junction to a share: %s", why);
    else puts("test-inventory-win: o Windows recusou a junção para a rede; esse caso não rodou");
    RemoveDirectoryW(link);
    /* A link to itself ends. */
    nt = win_join(L"\\??\\", link);
    CHECK(make_junction(link, nt), "loop: %lu", GetLastError());
    CHECK(open_state(p, why) == WIN_REFUSED, "loop: %s", why);
    free(p), free(nt);
    RemoveDirectoryW(link);
    /* Creating symbolic links needs a privilege or developer mode: checked where it exists. */
    p = in_tmp(L"sym.exe");
    if (CreateSymbolicLinkW(p, L"\\\\127.0.0.1\\c$\\x.exe", 0x2))
        CHECK(open_state(p, why) == WIN_REFUSED && strstr(why, "rede"), "symlink to a share: %s", why);
    else puts("test-inventory-win: sem privilégio para criar link simbólico; esse caso não rodou");
    DeleteFileW(p);
    if (CreateSymbolicLinkW(p, L"real\\x.exe", 0x2)) {
        CHECK(win_open(p, 0, &f) == WIN_OPENED && f.path && wcsstr(f.path, L"\\real\\x.exe"), "relative symlink: %s", f.why);
        win_close(&f);
    }
    DeleteFileW(p);
    free(p);
    /* Denied is not missing. */
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;FA;;;WD)", SDDL_REVISION_1, &sd, NULL), "sddl");
    CHECK(SetFileSecurityW(deep, DACL_SECURITY_INFORMATION, sd), "deny");
    CHECK(open_state(deep, why) == WIN_DENIED, "denied: %s", why);
    LocalFree(sd);
    DeleteFileW(deep);
    RemoveDirectoryW(dir);
    free(deep), free(dir), free(link);
}

static void test_open(void) {
    wchar_t *file = in_tmp(L"a b \x00e1\x65e5.exe"), *stream, *p;
    char why[256];
    WinFile f;
    put_file(file, "oi");
    CHECK(win_open(file, 0, &f) == WIN_OPENED, "local file: %s", f.why);
    CHECK(f.path && !wcscmp(wcsrchr(f.path, L'\\'), wcsrchr(file, L'\\')), "final path");
    win_close(&f);
    stream = win_join(file, L":oculto.exe");
    put_file(stream, "x");
    CHECK(win_open(stream, 0, &f) == WIN_OPENED && f.path && wcsstr(f.path, L":oculto.exe"), "alternate stream: %s", f.why);
    win_close(&f);
    CHECK(win_open(tmp, 1, &f) == WIN_OPENED, "folder: %s", f.why);
    win_close(&f);
    CHECK(open_state(tmp, why) == WIN_REFUSED, "a folder is not a file");
    p = in_tmp(L"nao-existe\\x.exe");
    CHECK(open_state(p, why) == WIN_MISSING, "missing");
    CHECK(open_state(L"\\\\127.0.0.1\\c$\\x.exe", why) == WIN_REFUSED && strstr(why, "rede"), "share: %s", why);
    CHECK(open_state(L"\\\\.\\pipe\\x", why) == WIN_REFUSED, "pipe: %s", why);
    DeleteFileW(file);
    free(p), free(stream), free(file);
}

/* ---- binaries and signatures ------------------------------------------------------ */

static void signature_of(const wchar_t *path, Str *s) {
    WinFile f;
    str_add(s, "");
    if (win_open(path, 0, &f) == WIN_OPENED) win_signature(f.path, f.h, s);
    else str_add(s, "não aberto");
    win_close(&f);
}

/* One byte changed in the middle: the embedded signature no longer matches. */
static void check_tampered(const wchar_t *path) {
    wchar_t *copy = in_tmp(L"copia.exe");
    HANDLE h;
    DWORD n = 0;
    char byte = 0;
    Str bad = {0};
    CHECK(CopyFileW(path, copy, FALSE), "copy: %lu", GetLastError());
    SetFileAttributesW(copy, FILE_ATTRIBUTE_NORMAL);
    h = CreateFileW(copy, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE, "open the copy: %lu", GetLastError());
    SetFilePointer(h, 8192, NULL, FILE_BEGIN);
    CHECK(ReadFile(h, &byte, 1, &n, NULL) && n == 1, "read the copy");
    byte = (char)(byte ^ 1);
    SetFilePointer(h, 8192, NULL, FILE_BEGIN);
    CHECK(WriteFile(h, &byte, 1, &n, NULL), "change the copy");
    CloseHandle(h);
    signature_of(copy, &bad);
    CHECK(strstr(bad.s, "assinatura=inválida("), "tampered: %s", bad.s);
    str_free(&bad);
    DeleteFileW(copy);
    free(copy);
}

static void test_signatures(void) {
    static const wchar_t *const names[] = {L"cmd.exe", L"notepad.exe", L"svchost.exe", L"ntoskrnl.exe", L"ntdll.dll",
                                           L"kernel32.dll", L"services.exe", L"lsass.exe", L"drivers\\tcpip.sys"};
    wchar_t sys[MAX_PATH], self[MAX_PATH], *dir;
    int embedded = 0, catalog = 0;
    size_t i;
    Str s = {0};
    GetSystemDirectoryW(sys, MAX_PATH);
    dir = win_join(sys, L"\\");
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        wchar_t *p = win_join(dir, names[i]);
        Str d = {0};
        signature_of(p, &d);
        if (strstr(d.s, "assinatura=válida(catálogo)")) catalog = 1;
        if (strstr(d.s, "assinatura=válida(embutida)") && !embedded) {
            embedded = 1;
            check_tampered(p);
        }
        str_free(&d);
        free(p);
    }
    CHECK(embedded, "no Windows file with a valid embedded signature");
    CHECK(catalog, "no Windows file with a valid catalog signature");
    GetModuleFileNameW(NULL, self, MAX_PATH);
    signature_of(self, &s);
    CHECK(strstr(s.s, "assinatura=ausente"), "this test is not signed: %s", s.s);
    str_free(&s);
    free(dir);
}

static void set_raw(HKEY k, const wchar_t *name, DWORD type, const void *data, size_t bytes) {
    CHECK(RegSetValueExW(k, name, 0, type, (const BYTE *)data, (DWORD)bytes) == ERROR_SUCCESS, "set %ls", name);
}

static void set_text(HKEY k, const wchar_t *name, DWORD type, const wchar_t *text, int terminated) {
    set_raw(k, name, type, text, (wcslen(text) + (terminated ? 1 : 0)) * sizeof(wchar_t));
}

/* A key of our own under HKCU\Software (volatile, and not one Windows runs), with hostile values. */
static void test_run_key(void) {
    wchar_t path[96], *file = in_tmp(L"com espa\x00e7o.exe"), *cmd = win_join(file, L" /x");
    char key[400], hex[65], want[400];
    HKEY k = NULL;
    WinCtx c;
    InvList out, notes;
    WinEnv env = {0};
    PSECURITY_DESCRIPTOR sd = NULL;
    size_t i, n = 0;
    DWORD made = 0;
    swprintf(path, 96, L"Software\\smolmoe-teste-%lu-%llu", GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    snprintf(key, sizeof(key), "inicio\tHKCU\\%ls\\", path);
    inv_init(&out), inv_init(&notes);
    memset(&c, 0, sizeof(c));
    c.out = &out, c.notes = &notes, c.windir = win_dup(L"C:\\Windows", 10), c.folders = win_dup(L"", 0);
    put_file(file, "abc");
    win_env_set(&env, L"PASTA_TESTE", tmp);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &k, &made) ||
        made != REG_CREATED_NEW_KEY) {
        CHECK(0, "%ls is not a new key", path);
        return;
    }
    set_text(k, L"espaco", REG_SZ, cmd, 1);
    set_text(k, L"var", REG_EXPAND_SZ, L"\"%PASTA_TESTE%\\com espa\x00e7o.exe\"", 1);
    set_text(k, L"sem-nulo", REG_SZ, L"C:\\sem nulo\\x.exe", 0);
    set_text(k, L"\x65e5\x672c", REG_SZ, L"\\\\127.0.0.1\\s\\x.exe", 1);
    set_raw(k, L"binario", REG_BINARY, "\1\2", 2);
    set_text(k, L"sem-var", REG_EXPAND_SZ, L"%NAO_EXISTE_AQUI%\\x.exe", 1);
    set_text(k, L"arg-sem-var", REG_EXPAND_SZ, L"\"%PASTA_TESTE%\\com espa\x00e7o.exe\" %NEM_ESTA%", 1);
    win_run_key(&c, HKEY_CURRENT_USER, "HKCU", path, &env);
    inv_finish(&out);
    for (i = 0; i < out.count; ++i) n += !strncmp(out.items[i], key, strlen(key));
    CHECK(n == 7, "%zu of 7 values", n);
    CHECK(!has(&notes, "NEM_ESTA"), "a variable missing in the arguments hid the program");
    sha256_hex("abc", 3, 32, hex);
    snprintf(want, sizeof(want), "sha256=%s", hex);
    CHECK(has(&out, want) && has(&out, "com espa\303\247o.exe\t"), "binary with its hash");
    CHECK(has(&out, "espaco\t") && has(&out, "sem_aspas=sim"), "unquoted path with spaces");
    CHECK(has(&out, "comando=C:\\sem nulo\\x.exe"), "value without a terminator");
    CHECK(has(&out, "c:\\sem nulo\\x.exe\tarquivo=ausente"), "missing binary is an item");
    CHECK(has(&out, "\346\227\245\346\234\254\t"), "Unicode name");
    CHECK(has(&notes, "caminho de rede"), "share is a note");
    CHECK(has(&notes, "NAO_EXISTE_AQUI"), "unknown variable is a note");
    CHECK(has(&out, "tipo=REG_BINARY"), "other types are reported");

    inv_free(&notes);
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;SDWD;;;WD)", SDDL_REVISION_1, &sd, NULL);
    CHECK(RegSetKeySecurity(k, DACL_SECURITY_INFORMATION, sd) == 0, "deny key");
    LocalFree(sd);
    win_run_key(&c, HKEY_CURRENT_USER, "HKCU", path, &env);
    CHECK(has(&notes, "sem acesso: HKCU\\"), "denied key is a note");
    inv_free(&notes);
    win_run_key(&c, HKEY_CURRENT_USER, "HKCU", L"Software\\smolmoe-nao-existe", &env);
    CHECK(!notes.count, "a missing key is not a note");

    RegCloseKey(k);
    CHECK(RegDeleteKeyW(HKEY_CURRENT_USER, path) == 0, "delete %ls", path);
    DeleteFileW(file);
    win_env_free(&env);
    inv_free(&out), inv_free(&notes);
    free(file), free(cmd);
}

/* ---- the report file ---------------------------------------------------------------- */

typedef union Token {
    TOKEN_USER user;
    BYTE bytes[256];
} Token;

static PSID my_sid(Token *t) {
    HANDLE h = NULL;
    DWORD got = 0;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &h);
    CHECK(GetTokenInformation(h, TokenUser, t, sizeof(*t), &got), "token");
    CloseHandle(h);
    return t->user.User.Sid;
}

/* Exactly this user and Administrators, once each, with full control, and nothing inherited. */
static int private_acl(const wchar_t *path) {
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL acl = NULL;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD rev, i, size = SECURITY_MAX_SID_SIZE;
    int ok, mine = 0, theirs = 0;
    BYTE admins[SECURITY_MAX_SID_SIZE];
    Token token;
    PSID me = my_sid(&token);
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size);
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &acl, NULL, &sd)) return 0;
    /* No DACL at all means everybody. */
    ok = acl && GetSecurityDescriptorControl(sd, &control, &rev) && (control & SE_DACL_PROTECTED) && acl->AceCount == 2;
    for (i = 0; ok && i < acl->AceCount; ++i) {
        void *ace = NULL;
        ACCESS_ALLOWED_ACE *a;
        if (!GetAce(acl, i, &ace)) {
            ok = 0;
            break;
        }
        a = (ACCESS_ALLOWED_ACE *)ace;
        ok = a->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && a->Mask == FILE_ALL_ACCESS;
        mine += EqualSid(&a->SidStart, me) != 0, theirs += EqualSid(&a->SidStart, admins) != 0;
    }
    LocalFree(sd);
    return ok && mine == 1 && theirs == 1;
}

/* The check itself: it must refuse what a careless one accepts. */
static void test_acl_check(void) {
    static const wchar_t *const bad[] = {L"D:NO_ACCESS_CONTROL", L"D:P(A;;FA;;;BA)(A;;FA;;;BA)", L"D:P(A;;FA;;;BA)",
                                         L"D:P(A;;FA;;;BA)(A;;FR;;;WD)", L"D:P"};
    wchar_t *path = in_tmp(L"acl.txt");
    size_t i;
    put_file(path, "x");
    CHECK(!private_acl(path), "an inherited DACL passed");
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        PSECURITY_DESCRIPTOR sd = NULL;
        CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(bad[i], SDDL_REVISION_1, &sd, NULL) &&
                  SetFileSecurityW(path, DACL_SECURITY_INFORMATION, sd),
              "set %ls: %lu", bad[i], GetLastError());
        LocalFree(sd);
        CHECK(!private_acl(path), "%ls passed", bad[i]);
    }
    DeleteFileW(path);
    free(path);
}

static size_t files_in_tmp(void) {
    WIN32_FIND_DATAW d;
    wchar_t *p = in_tmp(L"*");
    HANDLE h = FindFirstFileW(p, &d);
    size_t n = 0;
    free(p);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do n += !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    while (FindNextFileW(h, &d));
    FindClose(h);
    return n;
}

static void test_save(void) {
    wchar_t *path = in_tmp(L"relat\x00f3rio \x65e5.txt");
    char *utf8 = win_utf8(path, 4000), err[512] = "";
    InvList items, notes, back;
    HANDLE h;
    inv_init(&items), inv_init(&notes), inv_init(&back);
    inv_add(&items, "inicio", "k", "v");
    inv_finish(&items);
    put_file(path, "antigo, com as permissões da pasta");
    CHECK(win_save(utf8, &items, &notes, "h", "d", err, sizeof(err)), "save: %s", err);
    CHECK(private_acl(path), "the report is not private");
    CHECK(inventory_read(utf8, &back, NULL, err, sizeof(err)) && back.count == 1, "read back a Unicode path: %s", err);
    CHECK(files_in_tmp() == 1, "a temporary file was left");
    /* The old report survives a failed replacement, and no temporary stays. */
    h = CreateFileW(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    inv_add(&items, "inicio", "k2", "v");
    err[0] = 0;
    CHECK(!win_save(utf8, &items, &notes, "h", "d", err, sizeof(err)) && *err, "replaced an open file");
    CloseHandle(h);
    inv_free(&back);
    CHECK(inventory_read(utf8, &back, NULL, err, sizeof(err)) && back.count == 1, "the old report changed");
    CHECK(files_in_tmp() == 1, "a temporary file was left after the failure");
    CHECK(!win_save("\\\\127.0.0.1\\c$\\x.txt", &items, &notes, "h", "d", err, sizeof(err)) && strstr(err, "rede"),
          "saved to a share: %s", err);
    {
        char *stream = win_utf8(path, 4000);
        Str s = {0};
        str_fmt(&s, "%s:fluxo", stream);
        CHECK(!win_save(s.s, &items, &notes, "h", "d", err, sizeof(err)), "saved to a stream");
        str_free(&s), free(stream);
    }
    CHECK(!win_save("NUL", &items, &notes, "h", "d", err, sizeof(err)), "saved to a device");
    DeleteFileW(path);
    inv_free(&items), inv_free(&notes), inv_free(&back);
    free(utf8), free(path);
}

/* ---- the whole machine ----------------------------------------------------------------- */

/* The categories docs/INVENTARIO.md declares volatile on Windows. */
static int volatile_item(const char *s) {
    static const char *const v[] = {"porta\t", "tarefa_estado\t", "servico_usuario\t"};
    size_t i;
    for (i = 0; i < sizeof(v) / sizeof(v[0]); ++i)
        if (!strncmp(s, v[i], strlen(v[i]))) return 1;
    return 0;
}

static void drop_volatile(InvList *l) {
    size_t i, n = 0;
    for (i = 0; i < l->count; ++i) {
        if (volatile_item(l->items[i])) free(l->items[i]);
        else l->items[n++] = l->items[i];
    }
    l->count = n;
}

/* The machine itself may change between two collections: Windows switches the BITS service between delayed and manual
 * start on its own. An unstable collection differs every time, so one equal pair in a few tries is enough. */
#define STABLE_TRIES 4

static size_t differences(const InvList *a, const InvList *b, const InvList *na, const InvList *nb) {
    size_t i, n = inventory_diff(a, b, stderr);
    if (na->count != nb->count) {
        fprintf(stderr, "%zu and %zu notes\n", na->count, nb->count);
        return n + 1;
    }
    for (i = 0; i < na->count; ++i)
        if (strcmp(na->items[i], nb->items[i])) {
            fprintf(stderr, "note: %s / %s\n", na->items[i], nb->items[i]);
            ++n;
        }
    return n;
}

static void test_machine(void) {
    static const char *const expected[] = {"servico\t", "driver\t", "tarefa\t", "porta\t", "usuario\t", "admin\t",
                                           "binario\t", "servico\tEventLog\t", "servico\tRpcSs\t", "wmi_filtro\t",
                                           "wmi_consumidor\t", "wmi_vinculo\t", "tarefa_estado\t",
                                           "tarefa\t\\Microsoft\\Windows\\"};
    InvList a, b, na, nb;
    size_t i, differ;
    int runs;
    inv_init(&a), inv_init(&b), inv_init(&na), inv_init(&nb);
    CHECK(win_collect(WIN_PART_ALL, &a, &na), "collect");
    CHECK(win_collect(WIN_PART_ALL, &b, &nb), "collect again");
    /* Two empty lists are equal too: the sources must have given something first. */
    for (i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i)
        CHECK(find(&a, expected[i]) && find(&b, expected[i]), "nothing in %s", expected[i]);
    CHECK(has(&a, " servicedll=") && has(&a, "assinatura=válida(catálogo)"), "service DLLs and catalog signatures");
    CHECK(has(&a, "=ComHandler classe={") && has(&a, "} dll=") && has(&a, " oculta=sim"), "COM handlers and hidden tasks");
    for (i = 0; i < a.count; ++i) CHECK(strlen(a.items[i]) < INV_ITEM_MAX, "long item");
    drop_volatile(&a), drop_volatile(&b);
    inv_finish(&na), inv_finish(&nb);
    for (runs = 2; (differ = differences(&a, &b, &na, &nb)) != 0 && runs < STABLE_TRIES; ++runs) {
        inv_free(&a), inv_free(&na);
        a = b, na = nb; /* the next collection is compared with the latest */
        inv_init(&b), inv_init(&nb);
        CHECK(win_collect(WIN_PART_ALL, &b, &nb), "collect again");
        drop_volatile(&b), inv_finish(&nb);
    }
    CHECK(!differ, "each of %d collections differs from the one before", runs);
    inv_free(&a), inv_free(&b), inv_free(&na), inv_free(&nb);
}

/* Runs this program, or one next to it, with arguments; its stdout goes to a file. */
static DWORD run(const wchar_t *exe, const wchar_t *args, const wchar_t *output) {
    wchar_t self[MAX_PATH], line[4096];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    DWORD code = 99;
    HANDLE f = INVALID_HANDLE_VALUE;
    GetModuleFileNameW(NULL, self, MAX_PATH);
    if (exe) wcscpy(wcsrchr(self, L'\\') + 1, exe);
    swprintf(line, 4096, L"\"%ls\" %ls", self, args);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (output) {
        f = CreateFileW(output, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, NULL);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = f, si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    }
    if (CreateProcessW(self, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, CHILD_MS) == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 98);
            WaitForSingleObject(pi.hProcess, INFINITE);
        }
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    return code;
}

static void save_run_part(const wchar_t *name) {
    wchar_t *path = in_tmp(name);
    char *utf8 = win_utf8(path, 4000), err[512] = "";
    InvList items, notes;
    inv_init(&items), inv_init(&notes);
    CHECK(win_collect(WIN_PART_RUN | WIN_NO_DIGEST, &items, &notes) && win_save(utf8, &items, &notes, "h", "d", err, sizeof(err)),
          "report: %s", err);
    inv_free(&items), inv_free(&notes);
    free(utf8), free(path);
}

/* The child: creates the value, takes the second snapshot and leaves the cleanup to its parent. */
static int child(const wchar_t *name, const wchar_t *dir, int crash) {
    HKEY k;
    if (wcslen(dir) >= MAX_PATH || wcsncmp(name, L"smolmoe-teste-", 14)) return 2;
    wcscpy(tmp, dir);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) return 2;
    set_text(k, name, REG_SZ, GHOST, 1);
    RegCloseKey(k);
    if (crash == 2) TerminateProcess(GetCurrentProcess(), 77);
    save_run_part(L"depois.txt");
    if (crash) TerminateProcess(GetCurrentProcess(), 77);
    return failures ? 1 : 0;
}

/* Only the value with our random name and exactly our bytes. */
static void remove_ours(const wchar_t *name) {
    HKEY k;
    if (run_value_state(name) == 1 && !RegOpenKeyExW(HKEY_CURRENT_USER, RUN, 0, KEY_SET_VALUE, &k)) {
        RegDeleteValueW(k, name);
        RegCloseKey(k);
    }
}

static char *slurp(const wchar_t *path) {
    FILE *f = _wfopen(path, L"rb");
    char *s = (char *)win_alloc(NULL, 65536);
    size_t n = f ? fread(s, 1, 65535, f) : 0;
    s[n] = 0;
    if (f) fclose(f);
    return s;
}

static void test_integration(int crash) {
    wchar_t name[64], args[4096], *diff = in_tmp(L"diff.txt"), *before = in_tmp(L"antes.txt"), *after = in_tmp(L"depois.txt");
    char want[1024], *text, *line, *sid;
    Token token;
    DWORD code;
    LPWSTR sid_text = NULL;
    unsigned plus = 0;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    swprintf(name, 64, L"smolmoe-teste-%lu-%llx", GetCurrentProcessId(), (unsigned long long)q.QuadPart);
    if (run_value_state(name) != 0) {
        CHECK(0, "the value already exists, or Run cannot be read");
        return;
    }
    ConvertSidToStringSidW(my_sid(&token), &sid_text);
    sid = win_utf8(sid_text, 200);
    LocalFree(sid_text);

    save_run_part(L"antes.txt");
    swprintf(args, 4096, L"--filho %ls \"%ls\" %d", name, tmp, crash);
    code = run(NULL, args, NULL);
    remove_ours(name); /* before any check, so nothing below can skip it */
    CHECK(code == (crash ? 77u : 0u), "child: %lu", code);
    CHECK(run_value_state(name) == 0, "the value was left behind");
    if (crash == 2) { /* died before its snapshot: only the cleanup is at stake */
        DeleteFileW(before);
        free(before), free(after), free(diff), free(sid);
        return;
    }

    swprintf(args, 4096, L"--comparar \"%ls\" \"%ls\"", before, after);
    code = run(L"smolmoe-inventario.exe", args, diff);
    CHECK(code == 1, "--comparar with a change: %lu", code);
    text = slurp(diff);
    snprintf(want, sizeof(want),
             "+\tinicio\tHKU\\%s\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\%ls\ttipo=REG_SZ "
             "comando=\"C:\\smolmoe-teste-inexistente\\nada.exe\" /teste binario=c:\\smolmoe-teste-inexistente\\nada.exe\r\n", /* a text stream */
             sid, name);
    CHECK(strstr(text, want), "missing line:\n%s\nin:\n%s", want, text);
    CHECK(strstr(text, "+\tbinario\tc:\\smolmoe-teste-inexistente\\nada.exe\tarquivo=ausente"), "missing binary:\n%s", text);
    for (line = text; *line; line += strcspn(line, "\n"), line += *line == '\n') plus += *line == '+';
    CHECK(plus == 2, "%u additions:\n%s", plus, text);
    free(text);

    save_run_part(L"depois.txt");
    code = run(L"smolmoe-inventario.exe", args, diff);
    CHECK(code == 0, "--comparar after the removal: %lu", code);
    DeleteFileW(before), DeleteFileW(after), DeleteFileW(diff);
    free(before), free(after), free(diff), free(sid);
}

int main(void) {
    int argc = 0;
    char **args = win_args(&argc);
    wchar_t base[MAX_PATH];
    if (argc == 5 && !strcmp(args[1], "--filho")) {
        wchar_t *name = win_wide(args[2]), *dir = win_wide(args[3]);
        return child(name, dir, atoi(args[4]));
    }
    GetTempPathW(MAX_PATH, base);
    GetLongPathNameW(base, base, MAX_PATH); /* TEMP is often the 8.3 name */
    swprintf(tmp, MAX_PATH, L"%lssmolmoe-inv-%lu", base, GetCurrentProcessId());
    if (!CreateDirectoryW(tmp, NULL)) {
        fprintf(stderr, "test-inventory-win: cannot create %ls\n", tmp);
        return 1;
    }
    test_text();
    test_registry_text();
    test_expand();
    test_kinds();
    test_targets();
    test_service_names();
    test_endpoints();
    test_task_xml();
    test_open();
    test_links();
    test_signatures();
    test_run_key();
    test_acl_check();
    test_save();
    test_integration(0);
    test_integration(1);
    test_integration(2);
    test_machine();
    CHECK(RemoveDirectoryW(tmp), "the temporary folder is not empty");
    if (failures) {
        fprintf(stderr, "test-inventory-win: %d failure(s)\n", failures);
        return 1;
    }
    puts("test-inventory-win: ok");
    return 0;
}
