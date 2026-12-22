/* Scheduled tasks for the Windows collection. Each task is read from its XML definition,
 * which has every action (the MinGW headers lack IComHandlerAction), with a parser that
 * refuses DTDs and so never loads anything the XML names. */
#include "inventory_win.h"
#include "sha256.h"

#include <initguid.h> /* xmllite's IID is in no import library */
#include <objbase.h>
#include <shlwapi.h>
#include <taskschd.h>
#include <xmllite.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define DEPTH 32
#define TRIGGER_MAX 300 /* bytes of one trigger field */
#define TRIGGERS_MAX 1500
#define ARGS_MAX 1500
#define FOLDER_DEPTH 64

/* ---- the definition --------------------------------------------------------------- */

void win_task_free(WinTask *t) {
    size_t i;
    for (i = 0; i < t->nactions; ++i) {
        WinAction *a = &t->actions[i];
        free(a->kind), free(a->command), free(a->arguments), free(a->folder), free(a->clsid), free(a->data);
    }
    free(t->actions), free(t->user), free(t->group), free(t->level);
    str_free(&t->triggers);
    memset(t, 0, sizeof(*t));
}

/* Text may come in pieces (around an entity or CDATA). */
static void append(wchar_t **to, const wchar_t *text) {
    wchar_t *joined = win_join(*to ? *to : L"", text);
    free(*to);
    *to = joined;
}

typedef struct Parse {
    WinTask *t;
    wchar_t *at[DEPTH]; /* element names from the root down */
    int in_trigger;
} Parse;

static int is(const Parse *p, unsigned depth, const wchar_t *name) {
    return depth < DEPTH && p->at[depth] && !wcscmp(p->at[depth], name);
}

static void on_element(Parse *p, unsigned depth, const wchar_t *name) {
    WinTask *t = p->t;
    unsigned i;
    for (i = depth; i < DEPTH; ++i) free(p->at[i]), p->at[i] = NULL;
    p->at[depth] = win_dup(name, wcslen(name));
    if (depth != 2) return;
    if (is(p, 1, L"Triggers")) {
        if (p->in_trigger) str_add(&t->triggers, "} ");
        str_wide(&t->triggers, name, wcslen(name), TRIGGER_MAX);
        str_add(&t->triggers, "{");
        p->in_trigger = 1;
    } else if (is(p, 1, L"Actions")) {
        t->actions = (WinAction *)win_alloc(t->actions, (t->nactions + 1) * sizeof(*t->actions));
        memset(&t->actions[t->nactions], 0, sizeof(*t->actions));
        t->actions[t->nactions++].kind = win_dup(name, wcslen(name));
    }
}

/* An element that says something by being there: <Monday/>. */
static void on_empty(Parse *p, unsigned depth, const wchar_t *name) {
    WinTask *t = p->t;
    if (!is(p, 1, L"Triggers") || depth < 3) return;
    if (t->triggers.n && t->triggers.s[t->triggers.n - 1] != '{') str_add(&t->triggers, " ");
    str_wide(&t->triggers, name, wcslen(name), TRIGGER_MAX);
}

/* depth is the text's: its element is one level up. */
static void on_text(Parse *p, unsigned depth, const wchar_t *text) {
    WinTask *t = p->t;
    const wchar_t *name = depth && depth <= DEPTH ? p->at[depth - 1] : NULL;
    if (!name) return;
    if (is(p, 1, L"Triggers") && depth > 3) {
        if (t->triggers.n && t->triggers.s[t->triggers.n - 1] != '{') str_add(&t->triggers, " ");
        str_wide(&t->triggers, name, wcslen(name), TRIGGER_MAX);
        str_add(&t->triggers, "=");
        str_wide(&t->triggers, text, wcslen(text), TRIGGER_MAX);
    } else if (is(p, 1, L"Principals") && depth == 4) {
        if (!wcscmp(name, L"UserId")) append(&t->user, text);
        else if (!wcscmp(name, L"GroupId")) append(&t->group, text);
        else if (!wcscmp(name, L"RunLevel")) append(&t->level, text);
    } else if (is(p, 1, L"Settings") && depth == 3 && !wcscmp(name, L"Hidden")) {
        t->hidden = !wcscmp(text, L"true") || !wcscmp(text, L"1");
    } else if (is(p, 1, L"Actions") && depth > 3 && t->nactions) {
        WinAction *a = &t->actions[t->nactions - 1];
        if (!wcscmp(name, L"Command")) append(&a->command, text);
        else if (!wcscmp(name, L"Arguments")) append(&a->arguments, text);
        else if (!wcscmp(name, L"WorkingDirectory")) append(&a->folder, text);
        else if (!wcscmp(name, L"ClassId")) append(&a->clsid, text);
        else append(&a->data, text);
    }
}

int win_task_parse(const wchar_t *xml, WinTask *t) {
    Parse p;
    IStream *stream = NULL;
    IXmlReaderInput *input = NULL;
    IXmlReader *reader = NULL;
    XmlNodeType type;
    HRESULT r = E_FAIL;
    unsigned i;
    memset(t, 0, sizeof(*t));
    memset(&p, 0, sizeof(p));
    p.t = t;
    stream = SHCreateMemStream((const BYTE *)xml, (UINT)(wcslen(xml) * sizeof(*xml)));
    if (stream && SUCCEEDED(CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL)) &&
        SUCCEEDED(IXmlReader_SetProperty(reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) &&
        SUCCEEDED(CreateXmlReaderInputWithEncodingName((IUnknown *)stream, NULL, L"utf-16", FALSE, NULL, &input)) &&
        SUCCEEDED(IXmlReader_SetInput(reader, (IUnknown *)input))) {
        while ((r = IXmlReader_Read(reader, &type)) == S_OK) {
            const wchar_t *text = NULL;
            UINT depth = 0;
            if (type != XmlNodeType_Element && type != XmlNodeType_Text && type != XmlNodeType_CDATA) continue;
            if (FAILED(IXmlReader_GetDepth(reader, &depth)) || depth >= DEPTH) {
                r = E_FAIL;
                break;
            }
            if (type == XmlNodeType_Element) {
                if (SUCCEEDED(IXmlReader_GetLocalName(reader, &text, NULL))) {
                    on_element(&p, depth, text);
                    if (IXmlReader_IsEmptyElement(reader)) on_empty(&p, depth, text);
                }
            } else if (SUCCEEDED(IXmlReader_GetValue(reader, &text, NULL))) {
                on_text(&p, depth, text);
            }
        }
    }
    if (p.in_trigger) str_add(&t->triggers, "}");
    for (i = 0; i < DEPTH; ++i) free(p.at[i]);
    if (reader) IXmlReader_Release(reader);
    if (input) IUnknown_Release((IUnknown *)input);
    if (stream) IStream_Release(stream);
    return r == S_FALSE; /* the end of a well-formed document */
}

/* ---- COM handlers ------------------------------------------------------------------- */

/* The file registered for a class under one Classes tree. The class is never created.
 * 1 found, 0 not there, -1 could not be read. */
static int class_file(WinCtx *c, HKEY root, const wchar_t *classes, const wchar_t *clsid, const WinEnv *env, Str *detail,
                      const char *label, const char *origin) {
    static const wchar_t *const servers[] = {L"\\InprocServer32", L"\\LocalServer32"};
    size_t i;
    int found = 0;
    for (i = 0; i < 2; ++i) {
        LSTATUS status;
        wchar_t *a = win_join(classes, clsid), *path = win_join(a, servers[i]);
        wchar_t *file = win_reg_string_or(root, path, NULL, &status);
        if (status && status != ERROR_FILE_NOT_FOUND) {
            win_note(c->notes, "classe COM da tarefa %s: erro %ld do Windows", origin, status);
            found = found ? found : -1;
        }
        if (file && *file) {
            str_add(detail, " ");
            win_describe(c, detail, label, file, i ? WIN_CMDLINE : WIN_FILE, env, origin);
            found = 1;
        }
        free(a), free(path), free(file);
    }
    return found;
}

/* A user's own registration of the class wins over the machine's in that user's tasks,
 * so each loaded hive that has one is shown. */
static void describe_class(WinCtx *c, const wchar_t *clsid, Str *detail, const char *origin) {
    size_t i;
    int found = 0, unknown = 0, r;
    r = class_file(c, HKEY_LOCAL_MACHINE, L"Software\\Classes\\CLSID\\", clsid, &c->env, detail, "dll", origin);
    found |= r > 0, unknown |= r < 0;
    r = class_file(c, HKEY_LOCAL_MACHINE, L"Software\\Classes\\WOW6432Node\\CLSID\\", clsid, &c->env, detail, "dll32", origin);
    found |= r > 0, unknown |= r < 0;
    for (i = 0; i < c->nusers; ++i) {
        const WinUser *u = &c->users[i];
        wchar_t *classes, *classes32;
        char *sid;
        Str label = {0};
        if (!u->loaded) continue;
        classes = win_join(u->sid, L"_Classes\\CLSID\\");
        classes32 = win_join(u->sid, L"_Classes\\WOW6432Node\\CLSID\\");
        sid = win_utf8(u->sid, 200);
        str_fmt(&label, "dll[%s]", sid);
        r = class_file(c, HKEY_USERS, classes, clsid, &u->env, detail, label.s, origin);
        found |= r > 0, unknown |= r < 0;
        str_free(&label);
        str_fmt(&label, "dll32[%s]", sid);
        r = class_file(c, HKEY_USERS, classes32, clsid, &u->env, detail, label.s, origin);
        found |= r > 0, unknown |= r < 0;
        str_free(&label);
        free(classes), free(classes32), free(sid);
    }
    if (!found) str_add(detail, unknown ? " dll=?" : " dll=não-registrada");
}

/* ---- items ------------------------------------------------------------------------------ */

static void field(Str *d, const char *label, const wchar_t *value, size_t max) {
    if (!value || !*value) return;
    str_fmt(d, " %s=", label);
    str_wide(d, value, wcslen(value), max);
}

static void describe_actions(WinCtx *c, const WinTask *t, Str *d, const char *origin) {
    const WinUser *u = t->user ? win_user(c, t->user) : NULL;
    size_t i;
    for (i = 0; i < t->nactions; ++i) {
        const WinAction *a = &t->actions[i];
        str_fmt(d, " acao%zu=", i + 1);
        str_wide(d, a->kind, wcslen(a->kind), 100);
        if (a->command) {
            str_add(d, " ");
            win_describe(c, d, "comando", a->command, WIN_FILE, u ? &u->env : &c->env, origin);
        }
        field(d, "argumentos", a->arguments, ARGS_MAX);
        field(d, "pasta", a->folder, 500);
        if (a->clsid) {
            field(d, "classe", a->clsid, 100);
            describe_class(c, a->clsid, d, origin);
        }
        field(d, "dados", a->data, 500);
    }
}

static const char *state_name(TASK_STATE s) {
    switch (s) {
    case TASK_STATE_DISABLED: return "desabilitada";
    case TASK_STATE_QUEUED: return "na-fila";
    case TASK_STATE_READY: return "pronta";
    case TASK_STATE_RUNNING: return "em-execução";
    default: return "?";
    }
}

static void add_task(WinCtx *c, IRegisteredTask *task) {
    BSTR path = NULL, xml = NULL;
    VARIANT_BOOL enabled = VARIANT_FALSE;
    TASK_STATE state = TASK_STATE_UNKNOWN;
    WinTask t;
    Str d = {0};
    char *key, hex[65];
    HRESULT r;
    if (FAILED(IRegisteredTask_get_Path(task, &path)) || !path) {
        inv_note(c->notes, "tarefa agendada sem caminho legível");
        return;
    }
    key = win_utf8(path, 3000);
    str_fmt(&d, "habilitada=%s",
            FAILED(IRegisteredTask_get_Enabled(task, &enabled)) ? "?" : enabled != VARIANT_FALSE ? "sim" : "não");
    r = IRegisteredTask_get_Xml(task, &xml);
    if (FAILED(r) || !xml) {
        win_note(c->notes, "definição da tarefa %s: erro 0x%08lX", key, (unsigned long)r);
        str_add(&d, " definicao=?");
    } else {
        int whole = win_task_parse(xml, &t);
        sha256_hex(xml, wcslen(xml) * sizeof(*xml), 32, hex);
        if (!whole) win_note(c->notes, "definição da tarefa %s: XML inválido, lida em parte", key);
        str_fmt(&d, " oculta=%s", t.hidden ? "sim" : whole ? "não" : "?");
        field(&d, "conta", t.user, 300);
        field(&d, "grupo", t.group, 300);
        field(&d, "nivel", t.level, 100);
        str_fmt(&d, " definicao=%s", hex); /* before the long fields: a cut line still has it */
        if (t.triggers.s) {
            wchar_t *w = win_wide(t.triggers.s);
            field(&d, "gatilhos", w, TRIGGERS_MAX);
            free(w);
        }
        describe_actions(c, &t, &d, key);
        win_task_free(&t);
    }
    win_add(c, "tarefa", key, &d);
    if (FAILED(IRegisteredTask_get_State(task, &state))) state = TASK_STATE_UNKNOWN;
    inv_add(c->out, "tarefa_estado", key, state_name(state));
    str_free(&d);
    free(key);
    SysFreeString(path), SysFreeString(xml);
}

static void folder_note(WinCtx *c, ITaskFolder *folder, const char *what, HRESULT r) {
    BSTR path = NULL;
    char *shown;
    ITaskFolder_get_Path(folder, &path);
    shown = win_utf8(path ? path : L"?", 1000);
    win_note(c->notes, "pasta de tarefas %s: %s: erro 0x%08lX", shown, what, (unsigned long)r);
    free(shown);
    SysFreeString(path);
}

static VARIANT number(LONG i) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = i;
    return v;
}

static void walk_folder(WinCtx *c, ITaskFolder *folder, int depth) {
    IRegisteredTaskCollection *tasks = NULL;
    ITaskFolderCollection *folders = NULL;
    LONG n = 0, i;
    HRESULT r = ITaskFolder_GetTasks(folder, TASK_ENUM_HIDDEN, &tasks);
    if (SUCCEEDED(r)) r = IRegisteredTaskCollection_get_Count(tasks, &n);
    if (FAILED(r)) folder_note(c, folder, "tarefas não listadas", r);
    for (i = 1; SUCCEEDED(r) && i <= n; ++i) {
        IRegisteredTask *task = NULL;
        HRESULT one = IRegisteredTaskCollection_get_Item(tasks, number(i), &task);
        if (FAILED(one)) {
            folder_note(c, folder, "tarefa não lida", one);
            continue;
        }
        add_task(c, task);
        IRegisteredTask_Release(task);
    }
    if (tasks) IRegisteredTaskCollection_Release(tasks);
    r = ITaskFolder_GetFolders(folder, 0, &folders);
    n = 0;
    if (SUCCEEDED(r)) r = ITaskFolderCollection_get_Count(folders, &n);
    if (FAILED(r) || depth == FOLDER_DEPTH) folder_note(c, folder, "subpastas não listadas", r);
    for (i = 1; SUCCEEDED(r) && depth < FOLDER_DEPTH && i <= n; ++i) {
        ITaskFolder *sub = NULL;
        HRESULT one = ITaskFolderCollection_get_Item(folders, number(i), &sub);
        if (FAILED(one)) {
            folder_note(c, folder, "subpasta não lida", one);
            continue;
        }
        walk_folder(c, sub, depth + 1);
        ITaskFolder_Release(sub);
    }
    if (folders) ITaskFolderCollection_Release(folders);
}

void win_collect_tasks(WinCtx *c) {
    ITaskService *service = NULL;
    ITaskFolder *root = NULL;
    BSTR top = SysAllocString(L"\\");
    VARIANT none;
    HRESULT r;
    VariantInit(&none);
    r = CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&service);
    if (SUCCEEDED(r)) r = ITaskService_Connect(service, none, none, none, none); /* this machine, this user */
    if (SUCCEEDED(r)) r = ITaskService_GetFolder(service, top, &root);
    if (FAILED(r)) win_note(c->notes, "agendador de tarefas: erro 0x%08lX", (unsigned long)r);
    else walk_folder(c, root, 0);
    if (root) ITaskFolder_Release(root);
    if (service) ITaskService_Release(service);
    SysFreeString(top);
}
