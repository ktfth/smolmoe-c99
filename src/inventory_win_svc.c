/* Services and drivers for the Windows collection: the service manager's list, checked
 * against the registry it is made from. */
#include "inventory_win.h"

#include <winsvc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SERVICES L"SYSTEM\\CurrentControlSet\\Services"
#define NAME_BYTES 1000
/* Not in every winnt.h: a template that Windows copies for each logon, and such a copy. */
#define USER_SERVICE 0x40u
#define USER_INSTANCE 0x80u
#define DRIVERS 0x0Bu /* kernel, file system, recognizer */
#define WIN32_TYPES 0x30u

wchar_t *win_service_template(const wchar_t *name) {
    const wchar_t *u = wcsrchr(name, L'_'), *p;
    if (!u || u == name || !u[1]) return NULL;
    for (p = u + 1; *p; ++p)
        if (!((*p >= L'0' && *p <= L'9') || (*p >= L'a' && *p <= L'f') || (*p >= L'A' && *p <= L'F'))) return NULL;
    return win_dup(name, (size_t)(u - name));
}

typedef struct Service {
    DWORD type, start;
    int delayed, failure_used; /* -1: not known */
    wchar_t *image, *account, *failure;
} Service;

static void free_service(Service *s) { free(s->image), free(s->account), free(s->failure); }

static DWORD reg_dword(const wchar_t *path, const wchar_t *name, DWORD fallback) {
    HKEY key;
    DWORD type = 0, bytes = 0, value = fallback;
    LSTATUS status;
    unsigned char *data;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key)) return fallback;
    data = win_reg_value(key, name, &type, &bytes, &status);
    if (data && type == REG_DWORD && bytes == sizeof(value)) memcpy(&value, data, sizeof(value));
    free(data);
    RegCloseKey(key);
    return value;
}

static wchar_t *service_key(const wchar_t *name, const wchar_t *tail) {
    wchar_t *a = win_join(SERVICES L"\\", name), *b = win_join(a, tail);
    free(a);
    return b;
}

/* From the registry, for templates and for services this user may not query. */
static int read_registry(const wchar_t *name, Service *s) {
    wchar_t *path = service_key(name, L"");
    memset(s, 0, sizeof(*s));
    s->type = reg_dword(path, L"Type", 0);
    s->start = reg_dword(path, L"Start", 99);
    s->delayed = reg_dword(path, L"DelayedAutostart", 0) != 0;
    s->image = win_reg_string(HKEY_LOCAL_MACHINE, path, L"ImagePath");
    s->account = win_reg_string(HKEY_LOCAL_MACHINE, path, L"ObjectName");
    s->failure = win_reg_string(HKEY_LOCAL_MACHINE, path, L"FailureCommand");
    s->failure_used = -1;
    free(path);
    return s->type != 0;
}

/* QueryServiceConfig2 in a new buffer, or NULL. */
static void *config2(SC_HANDLE h, DWORD level) {
    DWORD need = 0;
    void *p;
    if (QueryServiceConfig2W(h, level, NULL, 0, &need) || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return NULL;
    p = win_alloc(NULL, need);
    if (QueryServiceConfig2W(h, level, (BYTE *)p, need, &need)) return p;
    free(p);
    return NULL;
}

static DWORD read_manager(SC_HANDLE manager, const wchar_t *name, Service *s) {
    SC_HANDLE h = OpenServiceW(manager, name, SERVICE_QUERY_CONFIG);
    QUERY_SERVICE_CONFIGW *q = NULL;
    SERVICE_DELAYED_AUTO_START_INFO *delayed;
    SERVICE_FAILURE_ACTIONSW *failure;
    DWORD need = 0, error;
    memset(s, 0, sizeof(*s));
    if (!h) return GetLastError();
    QueryServiceConfigW(h, NULL, 0, &need);
    q = (QUERY_SERVICE_CONFIGW *)win_alloc(NULL, need);
    if (!QueryServiceConfigW(h, q, need, &need)) {
        error = GetLastError();
        free(q);
        CloseServiceHandle(h);
        return error;
    }
    s->type = q->dwServiceType, s->start = q->dwStartType;
    if (q->lpBinaryPathName) s->image = win_dup(q->lpBinaryPathName, wcslen(q->lpBinaryPathName));
    if (q->lpServiceStartName) s->account = win_dup(q->lpServiceStartName, wcslen(q->lpServiceStartName));
    free(q);
    delayed = (SERVICE_DELAYED_AUTO_START_INFO *)config2(h, SERVICE_CONFIG_DELAYED_AUTO_START_INFO);
    s->delayed = delayed && delayed->fDelayedAutostart;
    free(delayed);
    failure = (SERVICE_FAILURE_ACTIONSW *)config2(h, SERVICE_CONFIG_FAILURE_ACTIONS);
    if (failure && failure->lpCommand && failure->lpCommand[0]) {
        DWORD i;
        s->failure = win_dup(failure->lpCommand, wcslen(failure->lpCommand));
        for (i = 0; i < failure->cActions; ++i) s->failure_used |= failure->lpsaActions[i].Type == SC_ACTION_RUN_COMMAND;
    }
    free(failure);
    CloseServiceHandle(h);
    return 0;
}

static const char *start_name(const Service *s) {
    static const char *const names[] = {"boot", "sistema", "automatico", "manual", "desativado"};
    if (s->start == 2 && s->delayed) return "automatico-atrasado";
    return s->start < sizeof(names) / sizeof(names[0]) ? names[s->start] : "?";
}

/* The code of a service that runs inside svchost.exe is this DLL. */
static void describe_dll(WinCtx *c, const wchar_t *name, Str *detail, const char *origin) {
    static const wchar_t *const places[] = {L"\\Parameters", L""};
    size_t i;
    for (i = 0; i < 2; ++i) {
        wchar_t *path = service_key(name, places[i]), *dll = win_reg_string(HKEY_LOCAL_MACHINE, path, L"ServiceDll");
        HKEY key;
        LSTATUS r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
        if (!r) RegCloseKey(key);
        if (r == ERROR_ACCESS_DENIED) win_note(c->notes, "sem acesso à DLL do serviço %s", origin);
        free(path);
        if (dll) {
            str_add(detail, " ");
            win_describe(c, detail, "servicedll", dll, WIN_FILE, &c->env, origin);
            free(dll);
            return;
        }
    }
}

static void add_service(WinCtx *c, const wchar_t *name, const Service *s, const wchar_t *dll_from, const char *extra) {
    char *key = win_utf8(name, NAME_BYTES);
    Str detail = {0};
    int driver = (s->type & DRIVERS) != 0;
    const char *category = driver ? "driver" : (s->type & USER_INSTANCE) ? "servico_usuario" : "servico";
    str_fmt(&detail, "inicio=%s", start_name(s));
    if (driver) {
        wchar_t *usual = NULL;
        str_fmt(&detail, " tipo=%s ", (s->type & 1) ? "kernel" : "sistema-de-arquivos");
        /* Without a path the kernel loads System32\drivers\<name>.sys. */
        if (!s->image || !*s->image) {
            wchar_t *a = win_join(L"System32\\drivers\\", name);
            usual = win_join(a, L".sys");
            free(a);
        }
        win_describe(c, &detail, usual ? "padrao" : "imagem", usual ? usual : s->image, WIN_DRIVER_FILE, &c->env, key);
        free(usual);
    } else {
        str_add(&detail, " conta=");
        if (s->account && *s->account) str_wide(&detail, s->account, wcslen(s->account), 500);
        else str_add(&detail, (s->type & (USER_SERVICE | USER_INSTANCE)) ? "do-usuário" : "LocalSystem");
        str_add(&detail, " ");
        win_describe(c, &detail, "comando", s->image ? s->image : L"", WIN_CMDLINE, &c->env, key);
        describe_dll(c, dll_from, &detail, key);
    }
    if (s->failure && *s->failure) {
        str_add(&detail, " ");
        win_describe(c, &detail, "comando_em_falha", s->failure, WIN_CMDLINE, &c->env, key);
        /* Many services keep a command that none of their failure actions runs. */
        str_fmt(&detail, " usado=%s", s->failure_used < 0 ? "?" : s->failure_used ? "sim" : "não");
    }
    str_add(&detail, extra);
    win_add(c, category, key, &detail);
    str_free(&detail);
    free(key);
}

static void remember_pid(WinCtx *c, DWORD pid, const wchar_t *name) {
    c->services = (WinPidName *)win_alloc(c->services, (c->nservices + 1) * sizeof(*c->services));
    c->services[c->nservices].pid = pid;
    c->services[c->nservices++].name = win_dup(name, wcslen(name));
}

/* All pages, since the list may not fit in one answer. */
static ENUM_SERVICE_STATUS_PROCESSW **list_services(WinCtx *c, SC_HANDLE manager, size_t *pages, DWORD **counts) {
    ENUM_SERVICE_STATUS_PROCESSW **page = NULL;
    DWORD resume = 0, size = 256 * 1024;
    *pages = 0, *counts = NULL;
    for (;;) {
        DWORD need = 0, count = 0, error = 0;
        BYTE *buf = (BYTE *)win_alloc(NULL, size);
        if (!EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, DRIVERS | WIN32_TYPES | USER_SERVICE | USER_INSTANCE,
                                   SERVICE_STATE_ALL, buf, size, &need, &count, &resume, NULL))
            error = GetLastError();
        if (error && error != ERROR_MORE_DATA) {
            win_note(c->notes, "lista de serviços: erro %lu do Windows", error);
            free(buf);
            break;
        }
        page = (ENUM_SERVICE_STATUS_PROCESSW **)win_alloc(page, (*pages + 1) * sizeof(*page));
        *counts = (DWORD *)win_alloc(*counts, (*pages + 1) * sizeof(**counts));
        page[*pages] = (ENUM_SERVICE_STATUS_PROCESSW *)(void *)buf;
        (*counts)[(*pages)++] = count;
        if (!error) break;
        if (!count) size = need > size ? need : size * 2;
    }
    return page;
}

/* Services in the registry that the manager did not list: templates of per-user services,
 * and whatever it kept from this user (it leaves those out without an error). */
static void check_registry(WinCtx *c, ENUM_SERVICE_STATUS_PROCESSW **page, const DWORD *counts, size_t pages) {
    HKEY key;
    DWORD i;
    wchar_t name[300];
    LSTATUS r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICES, 0, KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &key);
    if (r) {
        win_note(c->notes, "chave Services: erro %ld do Windows", r);
        return;
    }
    for (i = 0;; ++i) {
        DWORD n = 300, k;
        size_t p;
        int listed = 0;
        Service s;
        r = RegEnumKeyExW(key, i, name, &n, NULL, NULL, NULL, NULL);
        if (r) break;
        for (p = 0; p < pages && !listed; ++p)
            for (k = 0; k < counts[p] && !listed; ++k) listed = !_wcsicmp(page[p][k].lpServiceName, name);
        if (listed) continue;
        /* Many keys here only hold settings: a service has a type and something to run. */
        if (read_registry(name, &s) && ((s.type & DRIVERS) || ((s.type & WIN32_TYPES) && s.image))) {
            if (s.type & USER_SERVICE) {
                add_service(c, name, &s, name, " modelo_por_usuario=sim");
            } else {
                char *shown = win_utf8(name, NAME_BYTES);
                win_note(c->notes, "serviço no Registro que o Windows não listou: %s", shown);
                free(shown);
                add_service(c, name, &s, name, " fonte=registro");
            }
        }
        free_service(&s);
    }
    if (r != ERROR_NO_MORE_ITEMS) win_note(c->notes, "chave Services: leitura interrompida, erro %ld do Windows", r);
    RegCloseKey(key);
}

/* Neither the manager nor the registry says how it is set up: say that, and nothing else. */
static void add_unreadable(WinCtx *c, const wchar_t *name, DWORD type) {
    char *key = win_utf8(name, NAME_BYTES);
    Str d = {0};
    str_add(&d, "configuracao=ilegível");
    win_add(c, (type & DRIVERS) ? "driver" : (type & USER_INSTANCE) ? "servico_usuario" : "servico", key, &d);
    str_free(&d);
    free(key);
}

void win_collect_services(WinCtx *c, unsigned parts) {
    SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
    ENUM_SERVICE_STATUS_PROCESSW **page = NULL;
    DWORD *counts = NULL, k;
    size_t pages = 0, p;
    if (!manager) win_note(c->notes, "gerenciador de serviços: erro %lu do Windows; lido só o Registro", GetLastError());
    else page = list_services(c, manager, &pages, &counts);
    if (parts & WIN_PART_PORTS) {
        for (p = 0; p < pages; ++p)
            for (k = 0; k < counts[p]; ++k)
                if (page[p][k].ServiceStatusProcess.dwProcessId)
                    remember_pid(c, page[p][k].ServiceStatusProcess.dwProcessId, page[p][k].lpServiceName);
        win_collect_ports(c);
    }
    for (p = 0; p < pages; ++p)
        for (k = 0; k < counts[p]; ++k) {
            const wchar_t *name = page[p][k].lpServiceName;
            DWORD error;
            wchar_t *template = NULL;
            Service s;
            const char *extra = "";
            error = read_manager(manager, name, &s);
            if (error) {
                char *shown = win_utf8(name, NAME_BYTES);
                win_note(c->notes, "configuração do serviço %s lida só do Registro: erro %lu do Windows", shown, error);
                free(shown);
                free_service(&s);
                if (!read_registry(name, &s)) {
                    add_unreadable(c, name, page[p][k].ServiceStatusProcess.dwServiceType);
                    free_service(&s);
                    continue;
                }
                extra = " fonte=registro";
            }
            /* The copy made at a logon keeps its DLL in the template's key. */
            if (s.type & USER_INSTANCE) template = win_service_template(name);
            add_service(c, name, &s, template ? template : name, extra);
            free(template);
            free_service(&s);
        }
    check_registry(c, page, counts, pages);
    for (p = 0; p < pages; ++p) free(page[p]);
    free(page), free(counts);
    if (manager) CloseServiceHandle(manager);
}
