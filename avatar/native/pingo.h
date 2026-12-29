/* The avatar's bridge to the runtime: a small C interface over src/desktop.h
 * that LuaJIT's FFI can call from a worker thread. No callback reaches Lua:
 * a reply is collected in a bounded buffer and returned whole.
 *
 * One Pingo is used by one thread at a time. pingo_cancel() and pingo_stage()
 * may be called by any thread. */
#ifndef PINGO_H
#define PINGO_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  define PINGO_API __declspec(dllexport)
#else
#  define PINGO_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PINGO_ABI 1

typedef struct Pingo Pingo;

typedef enum PingoStatus {
    PINGO_OK = 0,
    PINGO_CANCELLED = 1, /* pingo_cancel() reached this request */
    PINGO_TIMEOUT = 2,
    PINGO_TOO_LONG = 3,  /* the message or the reply did not fit */
    PINGO_FAILED = 4     /* pingo_error() has the reason; the next request may work */
} PingoStatus;

PINGO_API int pingo_abi(void);

/* Opens a model with `system` as its processed system prompt, no tools and a
 * very short reply. NULL with a message in err on failure. */
PINGO_API Pingo *pingo_open(const char *path, const char *system, uint32_t threads, char *err, size_t err_cap);

/* Answers one independent message: earlier ones are forgotten, the system
 * prompt is kept. out always receives valid, NUL-terminated UTF-8 (empty unless
 * the status is PINGO_OK). Request ids are positive and increase. The timeout
 * is checked between tokens; 0 means none. */
PINGO_API int pingo_ask(Pingo *p, uint32_t request, const char *text, size_t len, uint32_t timeout_ms, char *out,
                        size_t out_cap);

/* Cancels every request up to and including this id, started or not. */
PINGO_API void pingo_cancel(uint32_t request);

/* 0: not opening, 1: checking the weights, 2: preparing, 3: ready. */
PINGO_API int pingo_stage(void);

PINGO_API const char *pingo_error(const Pingo *p);
PINGO_API void pingo_close(Pingo *p);

#ifdef __cplusplus
}
#endif

#endif
