#include "pingo.h"

#include "desktop.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PINGO_CONTEXT 2048u
#define PINGO_REPLY_TOKENS 12u /* the longest action takes about five */
#define PINGO_REPLY_BYTES 128u
#define PINGO_MESSAGE_BYTES 1024u

struct Pingo {
    Desktop *desktop;
    char reply[PINGO_REPLY_BYTES];
    size_t reply_len;
    int overflow, refused, timed_out;
    uint32_t request;
    double deadline; /* 0: none */
    char error[DESKTOP_ERROR_BYTES];
};

/* Shared by the worker and the interface, which load the same library. */
static uint32_t cancelled_through;
static int stage;

static int is_cancelled(uint32_t request) {
    return request <= __atomic_load_n(&cancelled_through, __ATOMIC_ACQUIRE);
}

static void set_stage(int value) { __atomic_store_n(&stage, value, __ATOMIC_RELEASE); }

static void on_text(void *ctx, const unsigned char *bytes, uint32_t n) {
    Pingo *p = (Pingo *)ctx;
    if (p->overflow || n > sizeof(p->reply) - 1 - p->reply_len) {
        p->overflow = 1;
        return;
    }
    memcpy(p->reply + p->reply_len, bytes, n);
    p->reply_len += n;
}

static void on_reply_end(void *ctx) { (void)ctx; }

/* Without tools, a notice while answering says the message did not fit. */
static void on_notice(void *ctx, const char *line) {
    (void)line;
    ((Pingo *)ctx)->refused = 1;
}

static int on_stop(void *ctx) {
    Pingo *p = (Pingo *)ctx;
    if (p->deadline > 0 && now_seconds() >= p->deadline) p->timed_out = 1;
    return p->overflow || p->timed_out || is_cancelled(p->request);
}

static void on_stage(void *ctx, DesktopStage s) {
    (void)ctx;
    set_stage(s == DESKTOP_CHECKING ? 1 : 2);
}

/* Well-formed UTF-8 without NUL: a reply can end in the middle of a character. */
static int valid_utf8(const char *text, size_t len) {
    const unsigned char *s = (const unsigned char *)text, *end = s + len;
    while (s < end) {
        unsigned c = *s++, min, more;
        if (c < 0x80) {
            if (!c) return 0;
            continue;
        }
        if (c >= 0xc2 && c <= 0xdf) { more = 1; min = 0x80; c &= 0x1f; }
        else if ((c & 0xf0) == 0xe0) { more = 2; min = 0x800; c &= 0x0f; }
        else if (c >= 0xf0 && c <= 0xf4) { more = 3; min = 0x10000; c &= 0x07; }
        else return 0;
        if ((size_t)(end - s) < more) return 0;
        while (more--) {
            if ((*s & 0xc0) != 0x80) return 0;
            c = c << 6 | (*s++ & 0x3fu);
        }
        if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
    }
    return 1;
}

int pingo_abi(void) { return PINGO_ABI; }

int pingo_stage(void) { return __atomic_load_n(&stage, __ATOMIC_ACQUIRE); }

void pingo_cancel(uint32_t request) {
    uint32_t seen = __atomic_load_n(&cancelled_through, __ATOMIC_RELAXED);
    while (seen < request && !__atomic_compare_exchange_n(&cancelled_through, &seen, request, 0, __ATOMIC_RELEASE,
                                                          __ATOMIC_RELAXED)) {
    }
}

Pingo *pingo_open(const char *path, const char *system, uint32_t threads, char *err, size_t err_cap) {
    DesktopOptions o;
    Pingo *p;
    if (err && err_cap) err[0] = 0;
    if (!path || !system) {
        if (err && err_cap) snprintf(err, err_cap, "%s", "faltou o modelo ou o manual");
        return NULL;
    }
    p = (Pingo *)calloc(1, sizeof(*p));
    if (!p) {
        if (err && err_cap) snprintf(err, err_cap, "%s", "sem memória");
        return NULL;
    }
    memset(&o, 0, sizeof(o));
    o.path = path;
    o.context = PINGO_CONTEXT;
    o.threads = threads;
    o.sink.ctx = p;
    o.sink.text = on_text;
    o.sink.reply_end = on_reply_end;
    o.sink.notice = on_notice;
    o.sink.stop = on_stop;
    o.stage = on_stage;
    o.system = system;
    o.max_reply = PINGO_REPLY_TOKENS;
    o.no_tools = 1;
    p->desktop = desktop_open(&o, p->error);
    if (!p->desktop) {
        if (err && err_cap) snprintf(err, err_cap, "%s", p->error);
        free(p);
        set_stage(0);
        return NULL;
    }
    set_stage(3);
    return p;
}

int pingo_ask(Pingo *p, uint32_t request, const char *text, size_t len, uint32_t timeout_ms, char *out,
              size_t out_cap) {
    int rc;
    if (out && out_cap) out[0] = 0;
    if (!p || !p->desktop || !text || !out || !out_cap) return PINGO_FAILED;
    p->error[0] = 0;
    if (is_cancelled(request)) return PINGO_CANCELLED;
    if (!len || !valid_utf8(text, len)) {
        snprintf(p->error, sizeof(p->error), "%s", "a mensagem está vazia ou não é UTF-8");
        return PINGO_FAILED;
    }
    if (len > PINGO_MESSAGE_BYTES) return PINGO_TOO_LONG;
    p->reply_len = 0;
    p->overflow = p->refused = p->timed_out = 0;
    p->request = request;
    p->deadline = timeout_ms ? now_seconds() + timeout_ms / 1000.0 : 0;
    desktop_reset(p->desktop);
    rc = desktop_send(p->desktop, text, len);
    if (is_cancelled(request)) return PINGO_CANCELLED;
    if (rc < 0) {
        snprintf(p->error, sizeof(p->error), "%s", sm_last_error());
        return PINGO_FAILED;
    }
    if (p->timed_out) return PINGO_TIMEOUT;
    if (p->overflow || p->refused || p->reply_len >= out_cap) return PINGO_TOO_LONG;
    if (!valid_utf8(p->reply, p->reply_len)) {
        snprintf(p->error, sizeof(p->error), "%s", "o modelo respondeu com texto inválido");
        return PINGO_FAILED;
    }
    memcpy(out, p->reply, p->reply_len);
    out[p->reply_len] = 0;
    return PINGO_OK;
}

const char *pingo_error(const Pingo *p) { return p ? p->error : ""; }

void pingo_close(Pingo *p) {
    if (!p) return;
    desktop_close(p->desktop);
    free(p);
    set_stage(0);
}
