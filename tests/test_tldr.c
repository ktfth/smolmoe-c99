/* Unit tests for the command manuals (tldr.h) on a small file generated from
 * a few real tldr-pages (tests/fixtures/manuais/tldr-mini, by
 * scripts/manuais/gen.ts with its own thresholds; tests/manuais.test.ts keeps
 * it in step): loading, the search by name and by task, the platform each
 * chat prefers, the prompt prefix, and the order against the command book.
 * Run from the repository root, or pass the file's path. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "tldr.h"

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

static const char *platform_of(const Tldr *m, const TldrHit *hit, char *out, size_t cap) {
    char text[TLDR_PREFIX_MAX];
    size_t n = tldr_prefix(m, hit, text, sizeof(text));
    /* The fence names the shell, and the page's own commands follow it: an empty or broken prefix is neither. */
    const char *kind = !n ? "none"
                       : strstr(text, "```powershell\n") ? "windows"
                       : strstr(text, "```bash\n") ? "posix"
                                                     : "unknown";
    snprintf(out, cap, "%s", kind);
    return out;
}

static int has_command(const Tldr *m, const TldrHit *hit, const char *cmd) {
    char text[TLDR_PREFIX_MAX];
    return tldr_prefix(m, hit, text, sizeof(text)) > 0 && strstr(text, cmd) != NULL;
}

static int found_name(const Tldr *m, const char *message, int windows, const char *want) {
    TldrHit hit;
    if (!tldr_find_name(m, message, windows, &hit)) return want == NULL;
    return want && !strcmp(tldr_page_name(m, hit.page), want);
}

static void test_by_name(const Tldr *m) {
    TldrHit hit;
    char text[TLDR_PREFIX_MAX], where[16];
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
    CHECK(tldr_find_name(m, "para que serve o ipconfig?", 0, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"),
          "ipconfig from a posix chat: the windows/ page, in a powershell block");

    CHECK(tldr_find_name(m, "como desligar com shutdown", 1, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"),
          "shutdown in a Windows chat: the windows/ page");
    CHECK(tldr_find_name(m, "como desligar com shutdown", 0, &hit) &&
              !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix"),
          "shutdown elsewhere: the linux/ page");

    /* The examples that match the question, in page order. */
    CHECK(tldr_find_name(m, "nmap: escanear uma lista de portas", 0, &hit) && hit.count >= 1, "nmap examples");
    CHECK(tldr_prefix(m, &hit, text, sizeof(text)) > 0 && strstr(text, "-p port1,port2") != NULL,
          "the ports example is shown: %s", text);
    CHECK(tldr_find_name(m, "hydra", 0, &hit) && hit.count == TLDR_EXAMPLES, "the matching example, then the first ones");
    CHECK(tldr_prefix(m, &hit, text, sizeof(text)) > 0 && strstr(text, "hydra-wizard") != NULL,
          "the page's first example: %s", text);
}

static void test_by_task(const Tldr *m) {
    TldrHit hit;
    CHECK(tldr_find_task(m, "como adivinhar a senha do ssh com uma lista de senhas?", 0, &hit) &&
              !strcmp(tldr_page_name(m, hit.page), "hydra"),
          "the glossary takes senha and adivinhar to hydra's examples");
    CHECK(!tldr_find_task(m, "bom dia, tudo bem?", 0, &hit), "small talk finds nothing");
    CHECK(!tldr_find_task(m, "senha", 0, &hit), "one word is not enough");
    {
        char where[16];
        /* Both shells have a shutdown page in the fixture: each must get its own, every time. */
        int found = tldr_find_task(m, "como reiniciar a máquina imediatamente", 1, &hit);
        CHECK(found && !strcmp(tldr_page_name(m, hit.page), "shutdown") &&
                  !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows") && has_command(m, &hit, "shutdown /r /t 0"),
              "a Windows chat gets windows/shutdown by task, with its commands");
        found = tldr_find_task(m, "como reiniciar a máquina imediatamente", 0, &hit);
        CHECK(found && !strcmp(tldr_page_name(m, hit.page), "shutdown") &&
                  !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix") && has_command(m, &hit, "shutdown -r now"),
              "a posix chat gets linux/shutdown by task, with its commands");
        found = tldr_find_name(m, "shutdown", 1, &hit);
        CHECK(found && !strcmp(platform_of(m, &hit, where, sizeof(where)), "windows"), "and by name");
        found = tldr_find_name(m, "shutdown", 0, &hit);
        CHECK(found && !strcmp(platform_of(m, &hit, where, sizeof(where)), "posix"), "and by name, posix");
    }
}

static void test_prefix(const Tldr *m) {
    TldrHit hit;
    char text[TLDR_PREFIX_MAX], tiny[40];
    CHECK(tldr_find_name(m, "nmap", 0, &hit), "nmap");
    CHECK(tldr_prefix(m, &hit, text, sizeof(text)) > 0, "prefix");
    CHECK(!strncmp(text, "Exemplos do manual de nmap (tldr-pages): Ferramenta de exploração de redes", 74),
          "header: %s", text);
    CHECK(strstr(text, "\n```bash\n# Escaneia as 1000 portas") != NULL, "bash block, example description: %s", text);
    CHECK(strlen(text) > 5 && !strcmp(text + strlen(text) - 5, "```\n\n"), "ends the block and a blank line");
    CHECK(tldr_prefix(m, &hit, tiny, sizeof(tiny)) == 0, "does not fit: 0");
    CHECK(tldr_find_name(m, "ipconfig", 1, &hit) && tldr_prefix(m, &hit, text, sizeof(text)) > 0 &&
              strstr(text, "```powershell\n") != NULL,
          "a windows/ page in a powershell block");
}

static void test_context(const Tldr *m) {
    char text[CONTEXT_PREFIX_MAX], note[160];
    size_t n = context_prefix(m, 1, BOOK_POWERSHELL, "como usar o tasklist para ver os processos?", text,
                              sizeof(text), note, sizeof(note));
    CHECK(n > 0 && !strcmp(note, "(manual: tasklist)"), "a named command wins: %s", note);
    n = context_prefix(m, 1, BOOK_POWERSHELL, "quanto espaço livre tem cada disco?", text, sizeof(text), note,
                       sizeof(note));
    CHECK(n > 0 && !strncmp(note, "(livro de comandos:", 19), "then the book: %s", note);
    n = context_prefix(m, 0, BOOK_POWERSHELL, "bom dia, tudo bem?", text, sizeof(text), note, sizeof(note));
    CHECK(n == 0 && note[0] == 0, "nothing for small talk");
    n = context_prefix(NULL, 0, BOOK_LINUX, "como usar o nmap?", text, sizeof(text), note, sizeof(note));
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
    snprintf(path, sizeof(path), "%s/smolmoe-test-tldr-%lu-%lu.smman", dir, (unsigned long)time(NULL),
             (unsigned long)clock());
    CHECK(tldr_load("nao-existe.smman", &mem) == NULL && sm_failed(), "missing file");
    write_file(path, "nada aqui\n");
    CHECK(tldr_load(path, &mem) == NULL, "not a manuals file");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-zz\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "an example with a stem the table lacks");
    write_file(path, "SMMAN1\tx\t1\t2\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "fewer examples than the header says");
    write_file(path, "SMMAN1\tx\t1x\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "a count with letters after it");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t99999999999\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "a weight out of range");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd ```\n");
    CHECK(tldr_load(path, &mem) == NULL, "a code fence in a command would close the prompt's block");
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tmac\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "an unknown platform");
    write_file(path, "SMMAN1\tx\t2\t2\t1\t0\t1\t10\t1\n!a\n~b\t5\n@zeta\tcommon\tn\td\n-b\td\n\tcmd\n"
                     "@alfa\tcommon\tn\td\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "pages out of order: the search by name would miss them");
    {
        static const char nul[] = "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n\0@y";
        write_bytes(path, nul, sizeof(nul) - 1);
        CHECK(tldr_load(path, &mem) == NULL, "a NUL byte with more after it");
    }
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tcommon\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) != NULL, "the smallest good file: %s", sm_last_error());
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
        CHECK(tldr_load(path, &mem) != NULL, "3000 stems in one list: %s", sm_last_error());
    }
    remove(path);
    mem_release(&mem);
}

/* SMMAN2: several sources, and platforms only searched when the message names them. */
#define V2_HEAD "SMMAN2\tx\t7\t7\t4\t1\t1\t10\t1\n!no\n~creat\t9\n~index\t9\n~instal\t9\n~updat\t9\n=indic\tindex\n"
static const char V2[] = V2_HEAD
    "@create-index\tsqlserver\tn\tMicrosoft Learn\td\n-creat index\tCreate an index\n\tCREATE INDEX ms ON t (c);\n"
    "@create-index\tpostgres\tn\tPostgreSQL\td\n-creat index\tCreate an index\n\tCREATE INDEX pg ON t (c);\n"
    "@input\tandroid\tn\ttldr-pages\td\n-updat\tx\n\tinput tap\n"
    "@pg_dump\tcommon\tn\ttldr-pages\td\n-creat\tDump\n\tpg_dump db\n"
    "@pm-list-packages\tandroid\tn\ttldr-pages\td\n-instal\tList\n\tpm list packages\n"
    "@postgres\tcommon\tn\ttldr-pages\td\n-creat\tServer\n\tpostgres -D d\n"
    "@update\tpostgres\tn\tPostgreSQL\td\n-updat\tUpdate rows\n\tUPDATE t SET a = 1;\n";

static int prefix_has(const Tldr *m, const char *message, const char *want) {
    char text[CONTEXT_PREFIX_MAX], note[160];
    size_t n = context_prefix(m, 0, BOOK_LINUX, message, text, sizeof(text), note, sizeof(note));
    return want ? n > 0 && strstr(text, want) != NULL : n == 0;
}

static void test_sources(const char *dir) {
    Memory mem;
    Tldr *m;
    char path[1024];
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)16 << 20;
    snprintf(path, sizeof(path), "%s/smolmoe-test-fontes-%lu-%lu.smman", dir, (unsigned long)time(NULL),
             (unsigned long)clock());
    write_file(path, V2);
    m = tldr_load(path, &mem);
    CHECK(m != NULL, "several sources: %s", sm_last_error());
    if (m) {
        CHECK(prefix_has(m, "CREATE INDEX no Postgres", "(PostgreSQL): d\n```sql\n# Create an index\nCREATE INDEX pg"),
              "the named database's page, credited, in an sql block, capitals and all");
        CHECK(prefix_has(m, "create index no SQL Server?", "CREATE INDEX ms"), "a platform named by two words");
        CHECK(prefix_has(m, "índice no postgres", "CREATE INDEX pg"), "by task among the named database's pages");
        CHECK(prefix_has(m, "backup com pg_dump no postgres", "pg_dump db"), "a common/ command named with it");
        CHECK(prefix_has(m, "o que é o postgres?", "postgres -D d"), "the platform's word alone is still the command");
        CHECK(prefix_has(m, "pm list packages no android", "pm list packages"), "a name of three words");
        CHECK(prefix_has(m, "o input do formulário", NULL), "an android page needs android in the message");
        CHECK(prefix_has(m, "update dos preços", NULL), "an SQL page needs its database in the message");
        CHECK(prefix_has(m, "create index", NULL), "no database named: neither is guessed");
    }
    write_file(path, "SMMAN2\tx\t3\t3\t3\t0\t1\t10\t2\n!no\n~drop\t9\n~reconst\t9\n~table\t9\n"
                     "@a-drop-table\tpostgres\tn\tP\td\n-drop table\tx\n\tLONG\n@drop-table\tpostgres\tn\tP\td\n-drop table\tx\n\tSHORT\n"
                     "@zz\tpostgres\tnt\tS\tReconstruir table\n-table\tx\n\tOWN\n");
    m = tldr_load(path, &mem);
    CHECK(m == NULL, "a stem of seven letters");
    write_file(path, "SMMAN2\tx\t3\t3\t3\t0\t1\t10\t2\n!no\n~drop\t9\n~recons\t9\n~table\t9\n"
                     "@a-drop-table\tpostgres\tn\tP\td\n-drop table\tx\n\tLONG\n@drop-table\tpostgres\tn\tP\td\n-drop table\tx\n\tSHORT\n"
                     "@zz\tpostgres\tnt\tS\tReconstruir table\n-table\tx\n\tOWN\n");
    m = tldr_load(path, &mem);
    CHECK(m != NULL, "ties: %s", sm_last_error());
    if (m) {
        CHECK(prefix_has(m, "table: drop, no postgres", "SHORT"), "a tie goes to the shorter name");
        CHECK(prefix_has(m, "reconstruir table no postgres", "OWN"), "a Portuguese description counts as the name");
    }
    write_file(path, "SMMAN1\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tpostgres\tn\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "version 1 has only common, linux and windows");
    write_file(path, "SMMAN2\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tlinux\tn\tf```\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "a code fence in the source's name");
    write_file(path, "SMMAN2\tx\t1\t1\t1\t0\t1\t10\t1\n!a\n~b\t5\n@x\tlinux\tn\t\tdesc\n-b\td\n\tcmd\n");
    CHECK(tldr_load(path, &mem) == NULL, "a page without a source");
    remove(path);
    mem_release(&mem);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "tests/fixtures/manuais/mini.smman";
    const char *tmp = getenv("TEMP") ? getenv("TEMP") : getenv("TMPDIR") ? getenv("TMPDIR") : ".";
    Memory mem;
    Tldr *m;
    memset(&mem, 0, sizeof(mem));
    mem.limit = (size_t)64 << 20;
    m = tldr_load(path, &mem);
    if (!m) {
        fprintf(stderr, "FAIL: %s\n", sm_last_error());
        return 1;
    }
    CHECK(tldr_page_count(m) == 15, "pages: %d", tldr_page_count(m));
    test_by_name(m);
    test_by_task(m);
    test_prefix(m);
    test_context(m);
    mem_release(&mem);
    test_bad_files(tmp);
    test_sources(tmp);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("test-tldr: ok\n");
    return 0;
}
