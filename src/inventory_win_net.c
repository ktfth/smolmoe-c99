/* Listening ports and local accounts for the Windows collection. */
#include "inventory_win.h"

/* winsock2 after windows.h is fine here: WIN32_LEAN_AND_MEAN keeps the old one out. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <lm.h>
#include <sddl.h>
#include <tlhelp32.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define TABLE_TRIES 8

/* ---- ports ---------------------------------------------------------------------- */

int win_endpoint(char *out, size_t cap, const char *proto, const unsigned char *a, int v6, unsigned long scope,
                 unsigned long port_field) {
    static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    static const unsigned char one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned port = (unsigned)((port_field & 0xff) << 8 | ((port_field >> 8) & 0xff));
    char text[64] = "?", zone[24] = "";
    if (!v6) {
        snprintf(out, cap, "%s %u.%u.%u.%u:%u", proto, a[0], a[1], a[2], a[3], port);
        return a[0] != 127;
    }
    inet_ntop(AF_INET6, a, text, sizeof(text));
    if (scope) snprintf(zone, sizeof(zone), "%%%lu", scope);
    snprintf(out, cap, "%s [%s%s]:%u", proto, text, zone, port);
    if (!memcmp(a, mapped, 12)) return a[12] != 127;
    return memcmp(a, one, 16) != 0;
}

typedef struct Processes {
    PROCESSENTRY32W *e;
    size_t n;
} Processes;

static Processes list_processes(WinCtx *c) {
    Processes p = {NULL, 0};
    PROCESSENTRY32W e;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    BOOL more;
    memset(&e, 0, sizeof(e));
    e.dwSize = sizeof(e);
    if (h == INVALID_HANDLE_VALUE) {
        win_note(c->notes, "lista de processos: erro %lu do Windows", GetLastError());
        return p;
    }
    for (more = Process32FirstW(h, &e); more; more = Process32NextW(h, &e)) {
        p.e = (PROCESSENTRY32W *)win_alloc(p.e, (p.n + 1) * sizeof(*p.e));
        p.e[p.n++] = e;
    }
    CloseHandle(h);
    return p;
}

/* Name always (when the process still exists), path when this user may ask. */
static void describe_owner(WinCtx *c, const Processes *p, DWORD pid, Str *d) {
    static wchar_t path[32768];
    DWORD n = 32768;
    HANDLE h;
    size_t i;
    int first = 1;
    str_add(d, "processo=");
    for (i = 0; i < p->n && p->e[i].th32ProcessID != pid; ++i) {}
    if (pid == 4) str_add(d, "System");
    else if (!pid || i == p->n) str_add(d, "?");
    else str_wide(d, p->e[i].szExeFile, wcslen(p->e[i].szExeFile), 300);
    if (pid && pid != 4) {
        h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h && QueryFullProcessImageNameW(h, 0, path, &n)) {
            str_add(d, " caminho=");
            str_wide(d, path, wcslen(path), 1000);
        } else {
            str_add(d, GetLastError() == ERROR_ACCESS_DENIED ? " caminho=sem-acesso" : " caminho=?"); /* it may have ended */
        }
        if (h) CloseHandle(h);
    }
    for (i = 0; i < c->nservices; ++i) {
        if (!pid || c->services[i].pid != pid) continue;
        str_add(d, first ? " servicos=" : "+");
        str_wide(d, c->services[i].name, wcslen(c->services[i].name), 300);
        first = 0;
    }
}

static void add_port(WinCtx *c, const Processes *p, const char *proto, const void *addr, int v6, DWORD scope, DWORD port,
                     DWORD pid) {
    char key[128];
    int exposed = win_endpoint(key, sizeof(key), proto, (const unsigned char *)addr, v6, scope, port);
    Str d = {0};
    describe_owner(c, p, pid, &d);
    str_fmt(&d, " exposta=%s", exposed ? "sim" : "não");
    inv_add(c->out, "porta", key, d.s);
    str_free(&d);
}

/* A whole table; it can grow between asking its size and reading it. */
static void *table(WinCtx *c, int udp, ULONG family) {
    DWORD size = 64 * 1024, r = ERROR_INSUFFICIENT_BUFFER;
    void *t = NULL;
    int i;
    for (i = 0; i < TABLE_TRIES && r == ERROR_INSUFFICIENT_BUFFER; ++i) {
        DWORD cap = size + 4096;
        t = win_alloc(t, cap);
        size = cap;
        r = udp ? GetExtendedUdpTable(t, &size, TRUE, family, UDP_TABLE_OWNER_PID, 0)
                : GetExtendedTcpTable(t, &size, TRUE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
    }
    if (r == NO_ERROR) return t;
    if (r == ERROR_NOT_SUPPORTED)
        win_note(c->notes, "portas %s%s: não disponíveis nesta máquina", udp ? "udp" : "tcp", family == AF_INET6 ? "6" : "");
    else
        win_note(c->notes, "portas %s%s: erro %lu do Windows", udp ? "udp" : "tcp", family == AF_INET6 ? "6" : "", r);
    free(t);
    return NULL;
}

void win_collect_ports(WinCtx *c) {
    Processes p = list_processes(c);
    MIB_TCPTABLE_OWNER_PID *t4 = (MIB_TCPTABLE_OWNER_PID *)table(c, 0, AF_INET);
    MIB_TCP6TABLE_OWNER_PID *t6 = (MIB_TCP6TABLE_OWNER_PID *)table(c, 0, AF_INET6);
    MIB_UDPTABLE_OWNER_PID *u4 = (MIB_UDPTABLE_OWNER_PID *)table(c, 1, AF_INET);
    MIB_UDP6TABLE_OWNER_PID *u6 = (MIB_UDP6TABLE_OWNER_PID *)table(c, 1, AF_INET6);
    DWORD i;
    for (i = 0; t4 && i < t4->dwNumEntries; ++i)
        add_port(c, &p, "tcp", &t4->table[i].dwLocalAddr, 0, 0, t4->table[i].dwLocalPort, t4->table[i].dwOwningPid);
    for (i = 0; t6 && i < t6->dwNumEntries; ++i)
        add_port(c, &p, "tcp", t6->table[i].ucLocalAddr, 1, t6->table[i].dwLocalScopeId, t6->table[i].dwLocalPort,
                 t6->table[i].dwOwningPid);
    for (i = 0; u4 && i < u4->dwNumEntries; ++i)
        add_port(c, &p, "udp", &u4->table[i].dwLocalAddr, 0, 0, u4->table[i].dwLocalPort, u4->table[i].dwOwningPid);
    for (i = 0; u6 && i < u6->dwNumEntries; ++i)
        add_port(c, &p, "udp", u6->table[i].ucLocalAddr, 1, u6->table[i].dwLocalScopeId, u6->table[i].dwLocalPort,
                 u6->table[i].dwOwningPid);
    free(t4), free(t6), free(u4), free(u6), free(p.e);
}

/* ---- accounts ----------------------------------------------------------------------- */

typedef struct Account {
    wchar_t *sid, *name;
} Account;

/* The SID from the account database itself: LookupAccountName could ask a domain. */
static wchar_t *account_sid(const wchar_t *name) {
    BYTE *buf = NULL;
    LPWSTR text = NULL;
    wchar_t *copy = NULL;
    if (NetUserGetInfo(NULL, name, 23, &buf) == NERR_Success) {
        USER_INFO_23 *u = (USER_INFO_23 *)(void *)buf;
        if (u->usri23_user_sid && ConvertSidToStringSidW(u->usri23_user_sid, &text)) {
            copy = win_dup(text, wcslen(text));
            LocalFree(text);
        }
    }
    if (buf) NetApiBufferFree(buf);
    return copy;
}

static Account *list_accounts(WinCtx *c, size_t *count) {
    Account *a = NULL;
    DWORD resume = 0, got = 0, total = 0, i;
    NET_API_STATUS r;
    *count = 0;
    do {
        BYTE *buf = NULL;
        r = NetUserEnum(NULL, 20, FILTER_NORMAL_ACCOUNT, &buf, MAX_PREFERRED_LENGTH, &got, &total, &resume);
        for (i = 0; (r == NERR_Success || r == ERROR_MORE_DATA) && i < got; ++i) {
            const USER_INFO_20 *u = &((const USER_INFO_20 *)(void *)buf)[i];
            char *key = win_utf8(u->usri20_name, 1000), *sid;
            Str d = {0};
            a = (Account *)win_alloc(a, (*count + 1) * sizeof(*a));
            a[*count].sid = account_sid(u->usri20_name);
            a[*count].name = win_dup(u->usri20_name, wcslen(u->usri20_name));
            sid = win_utf8(a[*count].sid ? a[*count].sid : L"?", 200);
            if (!a[*count].sid) win_note(c->notes, "SID da conta local %s não lido", key);
            ++*count;
            str_fmt(&d, "sid=%s ativa=%s senha_exigida=%s senha_expira=%s", sid,
                    (u->usri20_flags & UF_ACCOUNTDISABLE) ? "não" : "sim", (u->usri20_flags & UF_PASSWD_NOTREQD) ? "não" : "sim",
                    (u->usri20_flags & UF_DONT_EXPIRE_PASSWD) ? "não" : "sim");
            inv_add(c->out, "usuario", key, d.s);
            str_free(&d);
            free(key), free(sid);
        }
        if (buf) NetApiBufferFree(buf);
    } while (r == ERROR_MORE_DATA);
    if (r != NERR_Success) win_note(c->notes, "usuários locais: erro %lu do Windows", (unsigned long)r);
    return a;
}

/* Members come as SIDs and only local ones get a name: naming a domain member would ask its controller. */
static void collect_admins(WinCtx *c, const Account *a, size_t count) {
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(sid), name_n = 256, domain_n = 256, got = 0, total = 0, i;
    DWORD_PTR resume = 0;
    wchar_t group[256], domain[256];
    char *shown;
    SID_NAME_USE use;
    NET_API_STATUS r;
    /* The group by its fixed SID: its name changes with the language and can be changed by hand. */
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, sid, &size) ||
        !LookupAccountSidW(NULL, sid, group, &name_n, domain, &domain_n, &use)) {
        win_note(c->notes, "grupo de administradores (S-1-5-32-544): erro %lu do Windows", GetLastError());
        return;
    }
    shown = win_utf8(group, 300);
    do {
        BYTE *buf = NULL;
        r = NetLocalGroupGetMembers(NULL, group, 0, &buf, MAX_PREFERRED_LENGTH, &got, &total, &resume);
        for (i = 0; (r == NERR_Success || r == ERROR_MORE_DATA) && i < got; ++i) {
            PSID member = ((const LOCALGROUP_MEMBERS_INFO_0 *)(void *)buf)[i].lgrmi0_sid;
            LPWSTR text = NULL;
            Str key = {0}, d = {0};
            size_t k;
            if (!ConvertSidToStringSidW(member, &text)) {
                win_note(c->notes, "membro de %s com SID ilegível", shown);
                continue;
            }
            str_add(&key, "S-1-5-32-544:");
            str_wide(&key, text, wcslen(text), 200);
            str_fmt(&d, "grupo=%s nome=", shown);
            for (k = 0; k < count && !(a[k].sid && !wcscmp(a[k].sid, text)); ++k) {}
            if (k < count) str_wide(&d, a[k].name, wcslen(a[k].name), 1000);
            else str_add(&d, "? (fora das contas locais lidas)");
            inv_add(c->out, "admin", key.s, d.s);
            str_free(&key), str_free(&d);
            LocalFree(text);
        }
        if (buf) NetApiBufferFree(buf);
    } while (r == ERROR_MORE_DATA);
    if (r != NERR_Success) win_note(c->notes, "membros de %s: erro %lu do Windows", shown, (unsigned long)r);
    free(shown);
}

void win_collect_accounts(WinCtx *c) {
    size_t n, i;
    Account *a = list_accounts(c, &n);
    collect_admins(c, a, n);
    for (i = 0; i < n; ++i) free(a[i].sid), free(a[i].name);
    free(a);
}
