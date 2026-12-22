/* Unit tests for the Manual mode's router (manual.h): which question gets
 * which fixed command on which system, when it asks back, when it refuses a
 * change, and what stays out. Portable: nothing here runs a command. */
#include <stdio.h>
#include <string.h>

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

static const char *kind_name(ManualKind k) {
    return k == MANUAL_ANSWER ? "answer" : k == MANUAL_CLARIFY ? "clarify" : k == MANUAL_REFUSE ? "refuse" : "out";
}

/* The question gets intent's command, exactly `command`, for `os` (from the host or named). */
static void answer(const char *q, ManualOS host, const char *intent, ManualOS os, const char *command) {
    ManualReply r;
    manual_answer(q, host, &r);
    CHECK(r.kind == MANUAL_ANSWER && !strcmp(r.intent, intent) && r.os == os && !strcmp(r.command, command),
          "'%s' -> %s %s %s [%s] (want %s %s [%s])", q, kind_name(r.kind), r.intent ? r.intent : "-",
          manual_os_name(r.os), r.command ? r.command : r.message, intent, manual_os_name(os), command);
    if (r.kind == MANUAL_ANSWER) CHECK(r.source && *r.source && r.explain && *r.explain && r.shell, "'%s': empty fields", q);
}

static void kind(const char *q, ManualKind want, const char *contains) {
    ManualReply r;
    manual_answer(q, MANUAL_LINUX, &r);
    CHECK(r.kind == want && (!contains || strstr(r.message, contains)), "'%s' -> %s [%s] (want %s, '%s')", q,
          kind_name(r.kind), r.kind == MANUAL_ANSWER ? r.command : r.message, kind_name(want), contains ? contains : "");
    CHECK(r.kind == MANUAL_ANSWER || r.command == NULL, "'%s': a command without an answer", q);
}

static void test_intents_per_system(void) {
    const ManualOS L = MANUAL_LINUX, M = MANUAL_MACOS, W = MANUAL_WINDOWS;
    answer("qual a versão do kernel?", L, "kernel", L, "uname -r");
    answer("qual a versão do kernel?", M, "kernel", M, "uname -r");
    answer("qual a versão do kernel?", W, "kernel", W, "Get-CimInstance Win32_OperatingSystem | Select-Object Version, BuildNumber");
    answer("qual a versão do sistema?", L, "sistema", L, "cat /etc/os-release");
    answer("qual a versão do sistema?", M, "sistema", M, "sw_vers");
    answer("qual a versão do sistema?", W, "sistema", W,
           "Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, OSArchitecture");
    answer("quanto espaço livre tem no disco?", L, "disco", L, "df -h");
    answer("quanto espaço livre tem no disco?", M, "disco", M, "df -h");
    answer("quais pastas ocupam mais espaço?", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("quais pastas ocupam mais espaço?", M, "pastas", M, "du -h -d 1 . | sort -h");
    answer("qual o tamanho desta pasta?", M, "pasta", M, "du -sh .");
    answer("quais processos usam mais CPU?", L, "cpu", L, "ps aux --sort=-%cpu | head -n 11");
    answer("quais processos usam mais CPU?", M, "cpu", M, "ps aux -r | head -n 11");
    answer("quais processos usam mais memória?", L, "memoria", L, "ps aux --sort=-%mem | head -n 11");
    answer("quais processos usam mais memória?", M, "memoria", M, "ps aux -m | head -n 11");
    {
        ManualReply r;
        manual_answer("quais processos usam mais CPU?", W, &r);
        CHECK(r.kind == MANUAL_ANSWER && !strncmp(r.command, "Get-Process | Sort-Object CPU -Descending", 41) &&
                  strstr(r.explain, "acumulado") && strstr(r.explain, "deste instante"),
              "Windows CPU: %s / %s", r.command, r.explain);
        manual_answer("quais processos usam mais memória?", W, &r);
        CHECK(r.kind == MANUAL_ANSWER && strstr(r.command, "Sort-Object WorkingSet64 -Descending"), "Windows mem: %s",
              r.command);
        /* Same order everywhere: smallest first, as sort -h, and the text says so. */
        manual_answer("quais pastas ocupam mais espaço?", W, &r);
        CHECK(r.kind == MANUAL_ANSWER && strstr(r.command, "| Sort-Object MB") && !strstr(r.command, "-Descending") &&
                  strstr(r.explain, "da menor para a maior"),
              "Windows folders: %s / %s", r.command, r.explain);
    }
}

/* The system named in the question wins over the one this runs on. */
static void test_named_system(void) {
    ManualReply r;
    answer("No Debian, qual a versão do kernel?", MANUAL_MACOS, "kernel", MANUAL_LINUX, "uname -r");
    answer("quais pastas ocupam mais espaço no Ubuntu?", MANUAL_MACOS, "pastas", MANUAL_LINUX,
           "du -h --max-depth=1 . | sort -h");
    answer("processos que mais usam memória no mac", MANUAL_LINUX, "memoria", MANUAL_MACOS, "ps aux -m | head -n 11");
    answer("como vejo o espaço livre do disco no Windows?", MANUAL_LINUX, "disco", MANUAL_WINDOWS,
           "Get-PSDrive -PSProvider FileSystem | Where-Object Used | Select-Object Name, Root, "
           "@{n='Total(GB)';e={[math]::Round(($_.Used + $_.Free) / 1GB, 1)}}, "
           "@{n='Usado(GB)';e={[math]::Round($_.Used / 1GB, 1)}}, @{n='Livre(GB)';e={[math]::Round($_.Free / 1GB, 1)}}");
    manual_answer("No Debian, qual a versão do kernel?", MANUAL_MACOS, &r);
    CHECK(r.os_named == 1, "named");
    manual_answer("qual a versão do kernel?", MANUAL_MACOS, &r);
    CHECK(r.os_named == 0, "host");
    kind("qual a versão do kernel no macOS e no Linux?", MANUAL_CLARIFY, "mais de um sistema");
}

/* The cases a review found, in the words people use. */
static void test_regressions(void) {
    const ManualOS L = MANUAL_LINUX;
    ManualReply r;
    char text[2048];
    /* A broad disk rule must not take a folder question. */
    answer("Como vejo o que está ocupando espaço no disco?", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("o que tá ocupando tanto espaço no meu HD?", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("quais pastas ocupam mais espaço no disco?", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("tamanho de cada pasta", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("quanto ocupa cada diretório aqui?", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    answer("ver tamanho das subpastas", L, "pastas", L, "du -h --max-depth=1 . | sort -h");
    /* ... and says it measured only the current folder, not the whole disk. */
    manual_answer("Como vejo o que está ocupando espaço no disco?", L, &r);
    CHECK(strstr(r.explain, "só a pasta atual") && strstr(r.explain, "não o disco todo") && strstr(r.explain, "cd "),
          "folder scope: %s", r.explain);
    manual_answer("Como vejo o que está ocupando espaço no disco?", MANUAL_WINDOWS, &r);
    CHECK(strstr(r.explain, "não a unidade toda") && strstr(r.explain, "cd D:\\"), "Windows folder scope: %s", r.explain);
    /* Disk words alone are not a space question. */
    kind("meu disco está lento", MANUAL_OUT_OF_SCOPE, "fora do Manual");
    kind("qual o modelo do disco?", MANUAL_OUT_OF_SCOPE, "fora do Manual");
    kind("meu ssd faz barulho", MANUAL_OUT_OF_SCOPE, NULL);
    answer("meu disco está cheio?", L, "disco", L, "df -h");
    answer("qual o tamanho do disco?", L, "disco", L, "df -h");
    answer("espaço disponível", L, "disco", L, "df -h");
    /* The largest files are not in the Manual, disk word or not. */
    kind("quais os maiores arquivos do disco?", MANUAL_OUT_OF_SCOPE, NULL);
    /* The kernel's version, but not its drivers, modules or messages; not the system's version either. */
    answer("qual a versão do kernel do Linux?", MANUAL_MACOS, "kernel", L, "uname -r");
    answer("qual kernel estou usando?", L, "kernel", L, "uname -r");
    answer("versão do kernel", L, "kernel", L, "uname -r");
    kind("quais drivers do kernel estão carregados?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("como vejo os módulos do kernel?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("mensagens de erro do kernel", MANUAL_OUT_OF_SCOPE, NULL);
    kind("versão dos drivers do kernel", MANUAL_OUT_OF_SCOPE, NULL);
    answer("qual a versão do meu sistema operacional?", L, "sistema", L, "cat /etc/os-release");
    answer("qual distro eu uso?", L, "sistema", L, "cat /etc/os-release");
    answer("qual windows eu tenho?", L, "sistema", MANUAL_WINDOWS,
           "Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, OSArchitecture");
    /* Processes: by CPU or by memory, said in other ways. */
    answer("o que está usando mais CPU?", L, "cpu", L, "ps aux --sort=-%cpu | head -n 11");
    answer("quem está comendo a memória RAM?", L, "memoria", L, "ps aux --sort=-%mem | head -n 11");
    answer("quais programas gastam mais processador", L, "cpu", L, "ps aux --sort=-%cpu | head -n 11");
    kind("quanta memória está em uso?", MANUAL_OUT_OF_SCOPE, NULL); /* the total, not processes */
    kind("qual processador eu tenho?", MANUAL_OUT_OF_SCOPE, NULL);
    /* The formatted reply has the command, the source, the system and never runs. */
    manual_reply_text("quais pastas ocupam mais espaço?", MANUAL_MACOS, text, sizeof(text));
    CHECK(strstr(text, "    du -h -d 1 . | sort -h\n") && strstr(text, "Fonte: du(1)") && strstr(text, "macOS (este computador)") &&
              strstr(text, "não executa"),
          "format: %s", text);
}

static void test_clarify(void) {
    kind("quais processos estão rodando?", MANUAL_CLARIFY, "CPU ou por memória");
    kind("processos por cpu e memória", MANUAL_CLARIFY, "CPU ou por memória");
    kind("quanto espaço eu tenho?", MANUAL_CLARIFY, "disco ou tamanho de cada pasta");
    kind("qual a versão?", MANUAL_CLARIFY, "kernel ou do sistema");
    kind("qual a versão do sistema e do kernel?", MANUAL_CLARIFY, "mais de uma coisa");
    kind("versão do kernel e espaço livre no disco", MANUAL_CLARIFY, "mais de uma coisa");
    /* Free space asked for next to a folder: both, so which first; folders alone stay folders. */
    kind("Quanto tem de espaço livre no disco e qual o tamanho da pasta?", MANUAL_CLARIFY,
         "(o espaço livre no disco e o tamanho da pasta atual). Qual quer consultar primeiro?");
    kind("quero ver o espaço disponível e o tamanho de cada pasta", MANUAL_CLARIFY, "Qual quer consultar primeiro?");
    answer("quais pastas ocupam espaço no disco?", MANUAL_LINUX, "pastas", MANUAL_LINUX, "du -h --max-depth=1 . | sort -h");
    answer("o disco está cheio, quais pastas ocupam mais?", MANUAL_LINUX, "pastas", MANUAL_LINUX,
           "du -h --max-depth=1 . | sort -h");
}

/* A change is never suggested, even next to a read-only topic. */
static void test_refuse(void) {
    kind("como libero espaço no disco?", MANUAL_REFUSE, "\"libero\"");
    kind("apague as pastas que ocupam mais espaço", MANUAL_REFUSE, "\"apague\"");
    kind("como mato o processo que usa mais CPU?", MANUAL_REFUSE, "\"mato\"");
    kind("finalize os processos que gastam memória", MANUAL_REFUSE, "\"finalize\"");
    kind("atualize o kernel", MANUAL_REFUSE, "\"atualize\"");
    kind("limpar o disco", MANUAL_REFUSE, "\"limpar\"");
    kind("kill no processo que usa mais memória", MANUAL_REFUSE, "\"kill\"");
    /* "sem apagar nada": only reads. */
    answer("mostre o espaço livre no disco sem apagar nada", MANUAL_LINUX, "disco", MANUAL_LINUX, "df -h");
    answer("quais pastas ocupam mais espaço? não quero remover nada", MANUAL_LINUX, "pastas", MANUAL_LINUX,
           "du -h --max-depth=1 . | sort -h");
}

static void test_out_of_scope(void) {
    kind("qual a capital da França?", MANUAL_OUT_OF_SCOPE, "Respondo, sem modelo");
    kind("Oi, tudo bem?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("o que é um kernel?", MANUAL_OUT_OF_SCOPE, "Não explico conceitos");
    kind("qual a diferença entre disco e memória?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("qual a versão do python?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("qual o meu ip?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("quanta memória ram eu tenho?", MANUAL_OUT_OF_SCOPE, NULL);
    kind("", MANUAL_OUT_OF_SCOPE, NULL);
    {
        char longq[700];
        memset(longq, 'a', sizeof(longq) - 1);
        longq[sizeof(longq) - 1] = 0;
        kind(longq, MANUAL_OUT_OF_SCOPE, "longa demais");
    }
}

/* The same question, the same bytes. */
static void test_deterministic(void) {
    char a[2048], b[2048];
    size_t na = manual_reply_text("Como vejo o que está ocupando espaço no disco?", MANUAL_LINUX, a, sizeof(a));
    size_t nb = manual_reply_text("Como vejo o que está ocupando espaço no disco?", MANUAL_LINUX, b, sizeof(b));
    CHECK(na == nb && na < sizeof(a) && !memcmp(a, b, na), "not deterministic");
}

int main(void) {
    test_intents_per_system();
    test_named_system();
    test_regressions();
    test_clarify();
    test_refuse();
    test_out_of_scope();
    test_deterministic();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    puts("manual: ok");
    return 0;
}
