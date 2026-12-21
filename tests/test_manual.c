/* Unit tests for the command manuals (manual.h) on a small file generated from
 * a few real tldr-pages (tests/fixtures/manuais/tldr-mini, by
 * scripts/manuais/gen.ts with its own thresholds; tests/manuais.test.ts keeps
 * it in step): loading, the search by name and by task, the platform each
 * chat prefers, the prompt prefix, and the order against the command book.
 * Run from the repository root, or pass the file's path. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "manual.h"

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

static const char *platform_of(const Manual *m, const ManualHit *hit, char *out, size_t cap) {
    char text[MANUAL_PREFIX_MAX];
    size_t n = manual_prefix(m, hit, text, sizeof(text));
    /* The fence names the shell, and the page's own commands follow it: an empty or broken prefix is neither. */
    const char *kind = !n ? "none"
                       : strstr(text, "```powershell\n") ? "windows"
                       : strstr(text, "```bash\n") ? "posix"
                                                     : "unknown";
    snprintf(out, cap, "%s", kind);
    return out;
}

static int has_command(const Manual *m, const ManualHit *hit, const char *cmd) {
    char text[MANUAL_PREFIX_MAX];
    return manual_prefix(m, hit, text, sizeof(text)) > 0 && strstr(text, cmd) != NULL;
}

static int found_name(const Manual *m, const char *message, int windows, const char *want) {
    ManualHit hit;
    if (!manual_find_name(m, message, windows, &hit)) return want == NULL;
    return want && !strcmp(manual_page_name(m, hit.page), want);
}

static void test_by_name(const Manual *m) {
    ManualHit hit;
    char text[MANUAL_PREFIX_MAX], where[16];
    CHECK(found_name(m, "como usar o nmap para escanear as portas de um host?", 0, "nmap"), "nmap");
    CHECK(found_name(m, "Rode o NMAP.", 0, "nmap"), "uppercase and a full stop");
    CHECK(found_name(m, "git commit com mensagem", 0, "git-commit"), "two words are git-commit");
    CHECK(found_name(m, "para que serve o git?", 0, "git"), "git alone");
    CHECK(found_name(m, "nmap -sV no servidor", 0, "nmap"), "an option is not a name");
    CHECK(found_name(m, "use o date para ver a hora", 0, NULL), "date is an everyday word: not by name");
    CHECK(found_name(m, "bom dia, tudo bem?", 0, NULL), "no command named");
    CHECK(found_name(m, "hydra", 1, "hydra"), "common/ pages for Windows too");
    CHECK(found_name(m, "ataque de força bruta no ssh com o hydra", 0, "hydra"), "the tool that runs the other");
    CHECK(found_name(m, "como entrar por ssh no servidor?", 0, "ssh"), "ssh alone");
    CHECK(found_name(m, "conexões abertas no host", 0, NULL), "no name cut at an accent, host is a noun");
    CHECK(found_name(m, "o que tem em /opt/nmap/scripts?", 0, NULL), "a piece of a path is not a name");
    CHECK(found_name(m, "abra C:\\tar\\dados", 1, NULL), "nor of a Windows path");
    CHECK(found_name(m, "o que é TAR GZ?", 0, NULL), "two words in capitals are terms, not commands");
    CHECK(found_name(m, "o que é TAR GZ no tar?", 0, "tar"), "the command still counts when written as one");
    CHECK(found_name(m, "como uso TAR em /tmp/dados?", 0, "tar"), "one word in capitals is a command");
    CHECK(found_name(m, "como uso TAR em /TMP/dados?", 0, "tar"), "a path in capitals is not a second word");
    CHECK(found_name(m, "como uso TAR com -XZF?", 0, "tar"), "nor an option in capitals");
    /* The policy: a page only for the other shell still comes when the message names it (a Windows command
     * asked about from Linux), in its own shell's block. */
    CHECK(manual_find_name(m, "para que serve o ipconfig?", 0, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"),
          "ipconfig from a posix chat: the windows/ page, in a powershell block");

    CHECK(manual_find_name(m, "como desligar com shutdown", 1, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"),
          "shutdown in a Windows chat: the windows/ page");
    CHECK(manual_find_name(m, "como desligar com shutdown", 0, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix"),
          "shutdown elsewhere: the linux/ page");

    /* The examples that match the question, in page order. */
    CHECK(manual_find_name(m, "nmap: escanear uma lista de portas", 0, &hit) && hit.count >= 1, "nmap examples");
    CHECK(manual_prefix(m, &hit, text, sizeof(text)) > 0 && strstr(text, "-p port1,port2") != NULL,
          "the ports example is shown: %s", text);
    CHECK(manual_find_name(m, "hydra", 0, &hit) && hit.count == MANUAL_EXAMPLES, "the matching example, then the first ones");
    CHECK(manual_prefix(m, &hit, text, sizeof(text)) > 0 && strstr(text, "hydra-wizard") != NULL,
          "the page's first example: %s", text);
}

static void test_by_task(const Manual *m) {
    ManualHit hit;
    CHECK(manual_find_task(m, "como adivinhar a senha do ssh com uma lista de senhas?", 0, &hit) &&
              !strcmp(manual_page_name(m, hit.page), "hydra"),
          "the glossary takes senha and adivinhar to hydra's examples");
    CHECK(!manual_find_task(m, "bom dia, tudo bem?", 0, &hit), "small talk finds nothing");
    CHECK(!manual_find_task(m, "senha", 0, &hit), "one word is not enough");
    {
        char where[16];
        /* Both shells have a shutdown page in the fixture: each must get its own, every time. */
        int found = manual_find_task(m, "como reiniciar a máquina imediatamente", 1, &hit);
        CHECK(found && !strcmp(manual_page_name(m, hit.page), "shutdown") &&
                  !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows") && has_command(m, &hit, "shutdown /r /t 0"),
              "a Windows chat gets windows/shutdown by task, with its commands");
        found = manual_find_task(m, "como reiniciar a máquina imediatamente", 0, &hit);
        CHECK(found && !strcmp(manual_page_name(m, hit.page), "shutdown") &&
                  !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix") && has_command(m, &hit, "shutdown -r now"),
              "a posix chat gets linux/shutdown by task, with its commands");
        found = manual_find_name(m, "shutdown", 1, &hit);
        CHECK(found && !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"), "and by name");
        found = manual_find_name(m, "shutdown", 0, &hit);
        CHECK(found && !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix"), "and by name, posix");
    }
}

static void test_prefix(const Manual *m) {
    ManualHit hit;
    char text[MANUAL_PREFIX_MAX], tiny[40];
    CHECK(manual_find_name(m, "nmap", 0, &hit), "nmap");
    CHECK(manual_prefix(m, &hit, text, sizeof(text)) > 0, "prefix");
    CHECK(!strncmp(text, "Exemplos do manual de nmap (tldr-pages): Ferramenta de exploração de redes", 74),
          "header: %s", text);
    CHECK(strstr(text, "\n```bash\n# Escaneia as 1000 portas") != NULL, "bash block, example description: %s", text);
    CHECK(strlen(text) > 5 && !strcmp(text + strlen(text) - 5, "```\n\n"), "ends the block and a blank line");
    CHECK(manual_prefix(m, &hit, tiny, sizeof(tiny)) == 0, "does not fit: 0");
    CHECK(manual_find_name(m, "ipconfig", 1, &hit) && manual_prefix(m, &hit, text, sizeof(text)) > 0 &&
              strstr(text, "```powershell\n") != NULL,
          "a windows/ page in a powershell block");
}

static void test_context(const Manual *m) {
    char text[CONTEXT_PREFIX_MAX], note[160];
    size_t n = context_prefix(m, 1, BOOK_POWERSHELL, "como usar o tasklist para ver os processos?", text,
                              sizeof(text), note, sizeof(note));
    CHECK(n > 0 && !strcmp(note, "(manual: tasklist)"), "a named command wins: %s", note);
    n = context_prefix(m, 1, BOOK_POWERSHELL, "quanto espaço livre tem cada disco?", text, sizeof(text), note,
                       sizeof(note));
    CHECK(n > 0 && !strncmp(note, "(livro de comandos:", 19), "then the book: %s", note);
    n = context_prefix(m, 0, BOOK_POWERSHELL, "bom dia, tudo bem?", text, sizeof(text), note, sizeof(note));
    CHECK(n == 0 && note[0] == 0, "nothing for small talk");
    n = context_prefix(NULL, 0, BOOK_POSIX, "como usar o nmap?", text, sizeof(text), note, sizeof(note));
    CHECK(n == 0, "no manuals, no book: nothing");
}

/* A test file that could not be written stops the run: a check on it would test nothing. */
static void write_bytes(const char *path, const char *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, n, f) != n || fclose(f) != 0) {
        fprintf(stderr, "FAIL: cannot write the test file %s\n", path);
        exit(1);
    }
}

static void write_file(const char *path, const char *text) { write_bytes(path, text, strlen(text)); }

static void test_bad_files(const char *dir) {
    Memory mem;
    char path[1024];
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)16 << 20;
    /* Its own name, so two runs at once do not write each other's file. */
    snprintf(path, sizeof(path), "%s/smolmoe-test-manual-%lu-%lu.smman", dir, (unsigned long)time(NULL),
             (unsigned long)clock());
    CHECK(manual_load("nao-existe.smman", &mem) == NULL && sm_failed(), "missing file");
    write_file(path, "nada aqui\n");
    CHECK(manual_load(path, &mem) == NULL, "not a manuals file");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-zz\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "an example with a stem the table lacks");
    write_file(path, "SMMAN1\tx\t1\t2\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "fewer examples than the header says");
    write_file(path, "SMMAN1\tx\t1x\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "a count with letters after it");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t99999999999\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "a weight out of range");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd ```\n");
    CHECK(manual_load(path, &mem) == NULL, "a code fence in a command would close the prompt's block");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tmac\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "an unknown platform");
    write_file(path, "SMMAN1\tx\t2\t2\t1\t0\t1\t10\t1\n!a\n~b\t5\n@zeta\tcommon\tn\td\n-b\td\n\tcmd\n"
                     "@alfa\tcommon\tn\td\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) == NULL, "pages out of order: the search by name would miss them");
    {
        static const char nul[] = "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n\0@y";
        write_bytes(path, nul, sizeof(nul) - 1);
        CHECK(manual_load(path, &mem) == NULL, "a NUL byte with more after it");
    }
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(manual_load(path, &mem) != NULL, "the smallest good file: %s", sm_last_error());
    {
        /* A stem list far longer than any line buffer: counted and filled over the same range. */
        static char big[16384];
        size_t at = (size_t)snprintf(big, sizeof(big), "SMMAN1\tx\t1\t1\t1\t1\t1\t10\t1\n!a\n~b\t5\n=c\t");
        int k;
        for (k = 0; k < 3000; ++k) at += (size_t)snprintf(big + at, sizeof(big) - at, "b ");
        at += (size_t)snprintf(big + at, sizeof(big) - at, "\n@x\tcommon\tn\tdesc\n-");
        for (k = 0; k < 3000; ++k) at += (size_t)snprintf(big + at, sizeof(big) - at, "b ");
        snprintf(big + at, sizeof(big) - at, "\td\n\tcmd\n");
        write_file(path, big);
        CHECK(manual_load(path, &mem) != NULL, "3000 stems in one list: %s", sm_last_error());
    }
    remove(path);
    mem_release(&mem);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "tests/fixtures/manuais/mini.smman";
    const char *tmp = getenv("TEMP") ? getenv("TEMP") : getenv("TMPDIR") ? getenv("TMPDIR") : ".";
    Memory mem;
    Manual *m;
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)64 << 20;
    m = manual_load(path, &mem);
    if (!m) {
        fprintf(stderr, "FAIL: %s\n", sm_last_error());
        return 1;
    }
    CHECK(manual_page_count(m) == 15, "pages: %d", manual_page_count(m));
    test_by_name(m);
    test_by_task(m);
    test_prefix(m);
    test_context(m);
    mem_release(&mem);
    test_bad_files(tmp);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("test-manual: ok\n");
    return 0;
}
