/* Unit tests for the log reader (logtext.h, chatlog.h's argument parsing, platform.h's read_file_tail):
 * encodings, what is refused, records, repeated ones, and the piece picked for a small context. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatlog.h"
#include "logtext.h"
#include "platform.h"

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

static void expect_text(const char *what, const char *raw, size_t n, const char *want) {
    char *out, err[512] = "";
    size_t len;
    const int ok = log_decode((const unsigned char *)raw, n, NULL, 0, &out, &len, err, sizeof(err));
    CHECK(ok && len == strlen(want) && !strcmp(out, want), "%s: got '%s' %s", what, ok ? out : "(refused)", err);
    free(out);
}

static void expect_refused(const char *what, const char *raw, size_t n, const char *reason) {
    char *out, err[512] = "";
    size_t len;
    CHECK(!log_decode((const unsigned char *)raw, n, NULL, 0, &out, &len, err, sizeof(err)) && strstr(err, reason),
          "%s: not refused with '%s': '%s'", what, reason, err);
    free(out);
}

#define TEXT(s) s, sizeof(s) - 1

static void test_decode(void) {
    expect_text("ASCII, CRLF", TEXT("um\r\ndois\r\n"), "um\ndois");
    expect_text("UTF-8", TEXT("falha na conex\303\243o"), "falha na conexão");
    expect_text("UTF-8 with BOM", TEXT("\357\273\277a\303\247\303\243o"), "ação");
    expect_text("UTF-16 LE", TEXT("\377\376a\0\347\0\343\0o\0\r\0\n\0=\330\0\336"), "ação\n😀");
    expect_text("UTF-16 BE", TEXT("\376\377\0a\0\347\0\343\0o"), "ação");
    expect_text("UTF-16 cut in half a unit", TEXT("\377\376a\0b"), "a\357\277\275");
    expect_text("CP850, cmd.exe", TEXT("N\306o foi poss\241vel iniciar o servi\207o"), "Não foi possível iniciar o serviço");
    expect_text("CP1252, Set-Content", TEXT("N\343o foi poss\355vel iniciar o servi\347o"), "Não foi possível iniciar o serviço");
    expect_text("UTF-8 with one broken byte", TEXT("conex\303\243o \377 servi\303\247o"), "conexão \357\277\275 serviço");
    expect_text("colors and a title", TEXT("\033[1;31mERRO\033[0m x\033]0;janela\007 y"), "ERRO x y");
    expect_text("an escape cut by the end of the line", TEXT("a\033[1\nb"), "a\nb");
    expect_text("a progress bar and a bell", TEXT("10%\r100%\007\n"), "10%\n100%");
    expect_text("empty", "", 0, "");
    expect_refused("binary", TEXT("MZ\220\0\3\0"), "binário");
    expect_refused("evtx", TEXT("ElfFile\0\0\0"), "wevtutil");
    { /* the end of a large UTF-16 file: the first, partial line goes */
        const char tail[] = "x\0\n\0o\0k\0";
        char *out, err[512] = "";
        size_t len;
        CHECK(log_decode((const unsigned char *)tail, sizeof(tail) - 1, (const unsigned char *)"\377\376a\0a\0a\0", 8, &out,
                         &len, err, sizeof(err)) &&
                  !strcmp(out, "ok"),
              "tail of a UTF-16 file: %s", err);
        free(out);
    }
}

static void test_severity(void) {
    static const struct {
        const char *text;
        int want;
    } cases[] = {{"E: Unable to locate package x", 2}, {"W: Some index files failed to download", 2},
                 {"W: Target Packages is configured multiple times", 1},
                 {"warning: /etc/pacman.conf installed as /etc/pacman.conf.pacnew", 1},
                 {"kernel: BUG: unable to handle page fault", 2}, {"java.io.IOException: x", 2},
                 {"level=error msg=x", 2}, {"Não foi possível abrir", 2}, {"O tempo limite foi atingido", 1},
                 {"DEBUG: tudo certo", 0}, {"terror e ferro", 0}, {"um texto escrito", 0}, {"started ok", 0}, {"", 0}};
    size_t i;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(log_severity(cases[i].text, strlen(cases[i].text)) == cases[i].want, "severity of '%s'", cases[i].text);
}

/* A text built line by line. */
static char text[1 << 20];
static size_t used;
static void start_text(void) { used = 0, text[0] = 0; }
static void add(const char *line) { used += (size_t)snprintf(text + used, sizeof(text) - used, "%s\n", line); }

static char out[1 << 16];

static size_t pick(size_t cap, LogPick *p) {
    size_t n;
    memset(out, '#', sizeof(out));
    n = log_pick(text, used, out, cap, p);
    CHECK(n < cap && out[n] == 0 && strlen(out) == n, "wrote %zu of %zu", n, cap);
    CHECK(out[cap] == '#', "wrote past the %zu bytes given", cap);
    return n;
}

static void test_pick(void) {
    LogPick p;
    char line[256];
    int i;
    start_text();
    add("um"), add("dois");
    pick(1000, &p);
    CHECK(!strcmp(out, "um\ndois\n") && !p.filtered && p.kept_lines == p.lines, "a short text goes whole: '%s'", out);

    /* one error, early in a long quiet log, with its indented stack */
    start_text();
    for (i = 0; i < 2000; ++i) {
        if (i == 300) add("10:00:07 disk ERROR: write failed on /dev/sdb1\n    at journal_commit\n    at sync");
        snprintf(line, sizeof(line), "10:%02d:%02d worker %c finished batch %d", i / 60 % 60, i % 60, 'a' + i % 26, i);
        add(line);
    }
    pick(1500, &p);
    CHECK(p.filtered && strstr(out, "write failed on /dev/sdb1\n    at journal_commit\n    at sync\n"), "the error is lost:\n%s", out);
    CHECK(strstr(out, "batch 1999") != NULL, "the end is lost:\n%s", out);
    CHECK(strstr(out, "linhas omitidas ...]") != NULL, "what was left out is not marked:\n%s", out);
    CHECK(strstr(out, "write failed") < strstr(out, "batch 1999"), "out of order");

    /* the same error 500 times, last, does not hide a different one before it */
    start_text();
    add("11:59:59 app: cannot open config.toml: permission denied");
    for (i = 0; i < 500; ++i) {
        snprintf(line, sizeof(line), "12:%02d:%02d usb 1-%d: device descriptor read error 0x%x", i / 60, i % 60, i % 4, 0xa0 + i);
        add(line);
    }
    pick(1000, &p);
    CHECK(strstr(out, "permission denied") != NULL, "hidden by repetition:\n%s", out);
    CHECK(strstr(out, "(×500)") != NULL, "repetition not counted:\n%s", out);

    /* Event Log: a record is a block, its level and its text stay together */
    start_text();
    for (i = 0; i < 200; ++i) {
        snprintf(line, sizeof(line), "Event[%d]\n  Source: %s\n  Level: %s\n  Description:\n%s %c%c\n", i,
                 i == 40 ? "disk" : "Service", i == 40 ? "Erro" : "Informações",
                 i == 40 ? "O dispositivo tem um bloco defeituoso." : "O serviço entrou no estado", 'a' + i % 26, 'a' + i / 26);
        add(line);
    }
    pick(1500, &p);
    CHECK(strstr(out, "Event[40]\n  Source: disk\n  Level: Erro\n  Description:\nO dispositivo tem um bloco defeituoso.") != NULL,
          "the event was split:\n%s", out);
    CHECK(!strstr(out, "[... 0 linha"), "a mark for nothing:\n%s", out);

    /* Format-List: blocks between blank lines */
    start_text();
    for (i = 0; i < 200; ++i) {
        snprintf(line, sizeof(line), "TimeCreated : 22/12/2026 10:%02d:00\nId          : %s\nMessage     : %s %c%c\n", i % 60,
                 i == 20 ? "7031" : "7036", i == 20 ? "O serviço Spooler falhou" : "O serviço mudou de estado", 'a' + i % 26,
                 'a' + i / 26);
        add(line);
    }
    pick(1200, &p);
    CHECK(strstr(out, "Id          : 7031\nMessage     : O serviço Spooler falhou") != NULL, "the block was split:\n%s", out);

    /* a single huge line is cut at a character, and every size is respected */
    start_text();
    for (i = 0; i < 9000; ++i) used += (size_t)snprintf(text + used, sizeof(text) - used, "ç");
    pick(1001, &p);
    CHECK(strstr(out, "ç...") != NULL, "a long line was not cut cleanly:\n%s", out);
    start_text();
    for (i = 0; i < 3000; ++i) {
        snprintf(line, sizeof(line), "%s %c%c%c %.*s", i % 3 ? "erro" : "aviso", 'g' + i % 20, 'g' + i / 20 % 20, 'g' + i / 400,
                 i % 90, "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz");
        add(line);
    }
    for (i = LOG_PICK_MIN; i < 6000; i += 37) pick((size_t)i, &p);
    CHECK(!log_pick(text, used, out, LOG_PICK_MIN - 1, &p), "a room too small was accepted");
}

static void test_arguments(void) {
    char path[64];
    const char *q;
    CHECK(log_arguments(" a.log o que houve?", NULL, path, sizeof(path), &q) && !strcmp(path, "a.log") &&
              !strcmp(q, "o que houve?"), "plain path");
    CHECK(log_arguments("\"C:\\meus logs\\a.log\"", NULL, path, sizeof(path), &q) && !strcmp(path, "C:\\meus logs\\a.log") && !*q,
          "quoted path");
    CHECK(log_arguments("'a b' x", NULL, path, sizeof(path), &q) && !strcmp(path, "a b") && !strcmp(q, "x"), "single quotes");
    CHECK(log_arguments("~/a.log", "/home/ana", path, sizeof(path), &q) && !strcmp(path, "/home/ana/a.log"), "home");
    CHECK(!log_arguments("  ", NULL, path, sizeof(path), &q), "no path");
    CHECK(!log_arguments("\"a", NULL, path, sizeof(path), &q), "open quote");
    CHECK(!log_arguments("0123456789012345678901234567890123456789012345678901234567890123", NULL, path, sizeof(path), &q),
          "a path that does not fit");
}

static void test_file(void) {
    static const char *const name = "test-logtext-\303\247.tmp";
    FileTail t;
    char err[512] = "";
    FILE *f = open_file(name, "wb"), *again;
    CHECK(f != NULL, "cannot write here");
    if (!f) return;
    fputs("0123456789abcdef", f);
    fflush(f);
    /* still open for writing, as a log is */
    CHECK(read_file_tail(name, 100, &t, err, sizeof(err)) && t.n == 16 && !t.cut && !memcmp(t.data, "0123456789abcdef", 16),
          "whole file: %s", err);
    free(t.data);
    CHECK(read_file_tail(name, 5, &t, err, sizeof(err)) && t.cut && t.size == 16 && !memcmp(t.head, "01234567", 8) &&
              t.n == 6 && !memcmp(t.data, "abcdef", 6), "from an even offset to the end: %zu %s", t.n, err);
    free(t.data);
    CHECK(read_file_tail(name, 15, &t, err, sizeof(err)) && !t.cut && t.n == 16, "one byte over the limit goes whole: %s", err);
    free(t.data);
    fclose(f);
    again = open_file(name, "wb");
    if (again) fclose(again);
    CHECK(read_file_tail(name, 5, &t, err, sizeof(err)) && !t.n && !t.cut, "empty file: %s", err);
    free(t.data);
    CHECK(replace_file(name, "test-logtext.tmp") && !remove("test-logtext.tmp"), "cannot remove the file");
    CHECK(!read_file_tail(name, 5, &t, err, sizeof(err)) && *err, "a missing file");
    CHECK(!read_file_tail(".", 5, &t, err, sizeof(err)), "a directory");
#if !defined(_WIN32) && !defined(__wasm__)
    CHECK(!read_file_tail("/dev/zero", 5, &t, err, sizeof(err)), "a device");
#endif
}

int main(void) {
    test_decode();
    test_severity();
    test_pick();
    test_arguments();
    test_file();
    if (failures) {
        fprintf(stderr, "%d logtext failure(s)\n", failures);
        return 1;
    }
    puts("logtext tests passed");
    return 0;
}
