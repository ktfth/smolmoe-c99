/* smolmoe-inventario: writes a read-only inventory of this machine, or compares two.
 * Exit codes: 0 ok / no change, 1 changes found (--comparar), 2 error. */
#if !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "inventory.h"
#if defined(_WIN32)
#  include "inventory_win.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(_WIN32)
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static void usage(void) {
    fputs("uso: smolmoe-inventario [--raiz PASTA] [--saida ARQUIVO]\n"
          "     smolmoe-inventario --comparar ANTES DEPOIS\n"
          "\n"
          "  Sem opções, lê esta máquina (só leitura) e escreve o relatório no stdout:\n"
#if defined(_WIN32)
          "  chaves Run, pastas Inicializar, serviços, drivers, tarefas agendadas, WMI,\n"
          "  portas em escuta, usuários, administradores, e o hash e a assinatura de cada\n"
          "  binário apontado. Rode como administrador para ver mais.\n"
          "  --raiz PASTA     só no Linux\n"
          "  --saida ARQUIVO  grava o relatório em ARQUIVO, legível só por você e pelos\n"
          "                   administradores (disco local NTFS, substituição atômica)\n"
#else
          "  portas em escuta, usuários com login, grupos administrativos, binários SUID,\n"
          "  caminhos graváveis por todos, pontos de inicialização, chaves SSH autorizadas\n"
          "  e configurações de segurança (com hash). Rode como root para cobertura completa.\n"
          "  --raiz PASTA     lê um sistema montado em PASTA (ex.: disco de outra máquina)\n"
          "  --saida ARQUIVO  grava o relatório em ARQUIVO (permissão 0600, substituição atômica)\n"
#endif
          "  --comparar A B   mostra o que mudou de A para B: + novo, - removido, ~ alterado;\n"
          "                   notas de cobertura (caminhos sem acesso) também entram.\n"
          "                   Sai com 0 sem mudanças, 1 com mudanças, 2 em erro.\n",
          stderr);
    exit(2);
}

static void summary(const InvList *items, const InvList *notes) {
    size_t i = 0;
    fputs("smolmoe-inventario:", stderr);
    while (i < items->count) {
        const char *s = items->items[i];
        size_t len = strcspn(s, "\t"), n = 0;
        while (i < items->count && !strncmp(items->items[i], s, len) && items->items[i][len] == '\t') ++i, ++n;
        fprintf(stderr, " %.*s=%zu", (int)len, s, n);
    }
    fprintf(stderr, " (%zu notas)\n", notes->count);
}

#if defined(_WIN32)
/* Reports and messages are UTF-8; a console left in another code page would garble them. */
static UINT console_cp;
static void restore_console(void) { SetConsoleOutputCP(console_cp); }
static void utf8_console(void) {
    console_cp = GetConsoleOutputCP();
    if (console_cp && console_cp != CP_UTF8 && SetConsoleOutputCP(CP_UTF8)) atexit(restore_console);
}
#endif

/* Notes (unreadable paths, skipped mounts) are compared too: losing coverage is a change.
 * inventory_read gives them as items "nota\t<texto>\t", ready to join the others. */
static void add_notes(InvList *items, const InvList *notes) {
    size_t i;
    for (i = 0; i < notes->count; ++i) {
        size_t n = strlen(notes->items[i]) + 1;
        char *copy = (char *)malloc(n);
        if (!copy) {
            fputs("smolmoe-inventario: sem memória\n", stderr);
            exit(2);
        }
        memcpy(copy, notes->items[i], n);
        if (items->count == items->cap) {
            items->cap = items->cap ? items->cap * 2 : 64;
            items->items = (char **)realloc(items->items, items->cap * sizeof(*items->items));
            if (!items->items) {
                fputs("smolmoe-inventario: sem memória\n", stderr);
                exit(2);
            }
        }
        items->items[items->count++] = copy;
    }
    inv_finish(items);
}

static int compare(const char *a, const char *b) {
    InvList before, after, nb, na;
    char err[512];
    size_t changes;
    inv_init(&before);
    inv_init(&after);
    inv_init(&nb);
    inv_init(&na);
    if (!inventory_read(a, &before, &nb, err, sizeof(err)) || !inventory_read(b, &after, &na, err, sizeof(err))) {
        fprintf(stderr, "smolmoe-inventario: %s\n", err);
        return 2;
    }
    add_notes(&before, &nb);
    add_notes(&after, &na);
    changes = inventory_diff(&before, &after, stdout);
    if (fflush(stdout) || ferror(stdout)) {
        fputs("smolmoe-inventario: erro ao escrever a comparação\n", stderr);
        return 2;
    }
    fprintf(stderr, "smolmoe-inventario: %zu mudança(s)\n", changes);
    if (na.count)
        fprintf(stderr, "smolmoe-inventario: aviso: cobertura incompleta (%zu notas em %s)\n", na.count, b);
    inv_free(&before);
    inv_free(&after);
    inv_free(&nb);
    inv_free(&na);
    return changes ? 1 : 0;
}

int main(int argc, char **argv) {
    const char *root = "", *output = NULL;
    char host[256] = "?", when[32] = "?";
#if defined(_WIN32)
    char err[4600] = "";
#else
    char tmp[4096];
#endif
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    InvList items, notes;
    FILE *f = stdout;
    int a;
#if defined(_WIN32)
    argv = win_args(&argc);
    utf8_console();
#endif

    for (a = 1; a < argc; ++a) {
        if (!strcmp(argv[a], "--comparar")) {
            if (a != 1 || argc != 4) usage();
            return compare(argv[2], argv[3]);
        }
        if (a + 1 >= argc) usage();
        if (!strcmp(argv[a], "--raiz")) root = argv[++a];
        else if (!strcmp(argv[a], "--saida")) output = argv[++a];
        else usage();
    }

#if defined(_WIN32)
    win_host(host, sizeof(host));
#else
    if (gethostname(host, sizeof(host) - 1)) snprintf(host, sizeof(host), "?");
#endif
    if (tm) strftime(when, sizeof(when), "%Y-%m-%dT%H:%M", tm);

    inv_init(&items);
    inv_init(&notes);
    if (!inventory_collect(root, &items, &notes)) {
        /* No baseline from a typo in --raiz: say why and write nothing. */
        size_t i;
        for (i = 0; i < notes.count; ++i) fprintf(stderr, "smolmoe-inventario: %s\n", notes.items[i]);
        return 2;
    }

#if defined(_WIN32)
    if (output) {
        if (!win_save(output, &items, &notes, host, when, err, sizeof(err))) {
            fprintf(stderr, "smolmoe-inventario: %s\n", err);
            return 2;
        }
    } else {
        inventory_write(f, &items, &notes, host, when, root);
        if (fflush(f) || ferror(f)) return 2;
    }
#else
    if (output) {
        /* A fresh, exclusive temporary file (mkstemp: 0600, never an existing path or link),
         * renamed over the output: the report is root's view of the system, not for other users. */
        int fd;
        if (snprintf(tmp, sizeof(tmp), "%s.XXXXXX", output) >= (int)sizeof(tmp) || (fd = mkstemp(tmp)) < 0 ||
            !(f = fdopen(fd, "wb"))) {
            fprintf(stderr, "smolmoe-inventario: %s: %s\n", output, strerror(errno));
            return 2;
        }
    }
    inventory_write(f, &items, &notes, host, when, root);
    if (output) {
        int bad = ferror(f);
        if (fclose(f)) bad = 1;
        if (bad || rename(tmp, output)) {
            fprintf(stderr, "smolmoe-inventario: %s: %s\n", output, strerror(errno));
            remove(tmp);
            return 2;
        }
    } else if (fflush(stdout) || ferror(stdout)) {
        return 2;
    }
#endif
    summary(&items, &notes);
    inv_free(&items);
    inv_free(&notes);
    return 0;
}
