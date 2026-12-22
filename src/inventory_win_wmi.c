/* WMI permanent subscriptions (ROOT\subscription) for the Windows collection: the filter
 * (when), the consumer (what runs) and the binding between them. */
#include "inventory_win.h"

#include <objbase.h>
#include <oleauto.h>
#include <sddl.h>
#include <wbemidl.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define STEP_MS 2000
#define TOTAL_MS 30000 /* waiting for one class; hashing what it names is not counted */
#define PROP_MAX 1500
#define LIST_MAX 256 /* strings of one property */

/* A binary SID stored as an array of bytes (CreatorSID). */
static wchar_t *sid_text(const VARIANT *v) {
    LONG lo = 0, hi = -1;
    void *bytes = NULL;
    LPWSTR text = NULL;
    wchar_t *copy = NULL;
    if (v->vt != (VT_ARRAY | VT_UI1) || SafeArrayGetDim(v->parray) != 1) return NULL;
    SafeArrayGetLBound(v->parray, 1, &lo), SafeArrayGetUBound(v->parray, 1, &hi);
    if (hi - lo + 1 < 8 || FAILED(SafeArrayAccessData(v->parray, &bytes))) return NULL;
    if (IsValidSid(bytes) && GetLengthSid(bytes) <= (DWORD)(hi - lo + 1) && ConvertSidToStringSidW(bytes, &text)) {
        copy = win_dup(text, wcslen(text));
        LocalFree(text);
    }
    SafeArrayUnaccessData(v->parray);
    return copy;
}

static wchar_t *joined_strings(const VARIANT *v) {
    LONG lo = 0, hi = -1, i;
    wchar_t *all;
    if (SafeArrayGetDim(v->parray) != 1) return win_dup(L"(lista)", 7);
    all = win_dup(L"", 0);
    SafeArrayGetLBound(v->parray, 1, &lo), SafeArrayGetUBound(v->parray, 1, &hi);
    for (i = lo; i <= hi && i - lo < LIST_MAX; ++i) {
        BSTR s = NULL;
        wchar_t *a, *b;
        if (FAILED(SafeArrayGetElement(v->parray, &i, &s))) break;
        a = win_join(all, i > lo ? L"|" : L"");
        b = win_join(a, s ? s : L"");
        free(all), free(a);
        all = b;
        SysFreeString(s);
    }
    return all;
}

static wchar_t *value_text(const VARIANT *v) {
    VARIANT s;
    wchar_t *text = NULL;
    if (v->vt == VT_NULL || v->vt == VT_EMPTY) return NULL;
    if (v->vt == (VT_ARRAY | VT_BSTR)) return joined_strings(v);
    if (v->vt & VT_ARRAY) {
        text = sid_text(v);
        return text ? text : win_dup(L"(lista)", 7);
    }
    VariantInit(&s);
    /* The invariant locale, so a report does not depend on the user's language. */
    if (SUCCEEDED(VariantChangeTypeEx(&s, (VARIANT *)(uintptr_t)v, LOCALE_INVARIANT, VARIANT_ALPHABOOL, VT_BSTR)) && s.bstrVal)
        text = win_dup(s.bstrVal, wcslen(s.bstrVal));
    VariantClear(&s);
    return text;
}

static wchar_t *property(IWbemClassObject *o, const wchar_t *name) {
    VARIANT v;
    wchar_t *text;
    VariantInit(&v);
    if (FAILED(IWbemClassObject_Get(o, name, 0, &v, NULL, NULL))) return NULL;
    text = value_text(&v);
    VariantClear(&v);
    return text;
}

/* What a CommandLineEventConsumer or an ActiveScriptEventConsumer runs. */
static void consumer_binary(WinCtx *c, IWbemClassObject *o, Str *d, const char *origin) {
    wchar_t *exe = property(o, L"ExecutablePath"), *line = property(o, L"CommandLineTemplate");
    wchar_t *script = property(o, L"ScriptFileName");
    if (exe && *exe) {
        str_add(d, " ");
        win_describe(c, d, "executavel", exe, WIN_FILE, &c->env, origin);
    } else if (line && *line) {
        str_add(d, " ");
        win_describe(c, d, "executavel", line, WIN_CMDLINE, &c->env, origin);
    }
    if (script && *script) {
        str_add(d, " ");
        win_describe(c, d, "script", script, WIN_FILE, &c->env, origin);
    }
    free(exe), free(line), free(script);
}

static void add_object(WinCtx *c, IWbemClassObject *o, const char *category) {
    wchar_t *path = property(o, L"__RELPATH");
    char *key = win_utf8(path ? path : L"?", 3000);
    Str d = {0};
    BSTR name = NULL;
    VARIANT v;
    HRESULT r;
    if (!path) win_note(c->notes, "WMI %s: objeto sem identidade", category);
    str_add(&d, "");
    VariantInit(&v);
    r = IWbemClassObject_BeginEnumeration(o, WBEM_FLAG_NONSYSTEM_ONLY);
    if (SUCCEEDED(r)) {
        while ((r = IWbemClassObject_Next(o, 0, &name, &v, NULL, NULL)) == WBEM_S_NO_ERROR) {
            wchar_t *text = value_text(&v);
            if (text) {
                if (d.n) str_add(&d, " ");
                str_wide(&d, name, wcslen(name), 200);
                str_add(&d, "=");
                str_wide(&d, text, wcslen(text), PROP_MAX);
            }
            free(text);
            VariantClear(&v);
            SysFreeString(name);
            name = NULL;
        }
        IWbemClassObject_EndEnumeration(o);
    }
    if (FAILED(r)) win_note(c->notes, "WMI %s: propriedades lidas em parte: erro 0x%08lX", key, (unsigned long)r);
    consumer_binary(c, o, &d, key);
    win_add(c, category, key, &d);
    str_free(&d);
    free(key), free(path);
}

static void query(WinCtx *c, IWbemServices *services, const wchar_t *class_name, const char *category) {
    wchar_t *text = win_join(L"SELECT * FROM ", class_name);
    BSTR wql = SysAllocString(L"WQL"), q = SysAllocString(text);
    IEnumWbemClassObject *all = NULL;
    ULONGLONG waited = 0;
    HRESULT r = IWbemServices_ExecQuery(services, wql, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &all);
    while (SUCCEEDED(r)) {
        IWbemClassObject *batch[16];
        ULONG got = 0, i;
        ULONGLONG start = GetTickCount64();
        r = IEnumWbemClassObject_Next(all, STEP_MS, 16, batch, &got);
        waited += GetTickCount64() - start;
        /* A batch cut short by the end or by the wait still carries objects. */
        for (i = 0; i < got; ++i) {
            add_object(c, batch[i], category);
            IWbemClassObject_Release(batch[i]);
        }
        if (r == WBEM_S_FALSE) break;
        if (waited > TOTAL_MS) {
            win_note(c->notes, "WMI %s: lista interrompida depois de %d s", category, TOTAL_MS / 1000);
            break;
        }
    }
    if (FAILED(r)) win_note(c->notes, "WMI %s: erro 0x%08lX", category, (unsigned long)r);
    if (all) IEnumWbemClassObject_Release(all);
    SysFreeString(wql), SysFreeString(q);
    free(text);
}

void win_collect_wmi(WinCtx *c) {
    IWbemLocator *locator = NULL;
    IWbemServices *services = NULL;
    BSTR space = SysAllocString(L"\\\\.\\ROOT\\subscription"); /* "." is this machine */
    HRESULT r = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator);
    if (SUCCEEDED(r))
        r = IWbemLocator_ConnectServer(locator, space, NULL, NULL, NULL, WBEM_FLAG_CONNECT_USE_MAX_WAIT, NULL, NULL, &services);
    if (SUCCEEDED(r))
        r = CoSetProxyBlanket((IUnknown *)services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL,
                              RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
    if (FAILED(r)) {
        win_note(c->notes, "WMI ROOT\\subscription: erro 0x%08lX", (unsigned long)r);
    } else {
        query(c, services, L"__EventFilter", "wmi_filtro");
        query(c, services, L"__EventConsumer", "wmi_consumidor");
        query(c, services, L"__FilterToConsumerBinding", "wmi_vinculo");
    }
    if (services) IWbemServices_Release(services);
    if (locator) IWbemLocator_Release(locator);
    SysFreeString(space);
}
