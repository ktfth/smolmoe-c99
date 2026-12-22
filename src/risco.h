/* The risk of a command the user typed after "!" (or a recipe /rodar runs), decided here, without running
 * anything. One classifier for every shell, with four answers:
 *  - leitura: every command in the line is on the table of programs that only read, with arguments that keep
 *    them reading (find without -delete, systemctl status, ipconfig without /release...);
 *  - muda: changes the system (a cmdlet whose verb changes, a program that writes, a line of the change list
 *    outside "destrutivo", a ">" into a file, the POSIX check's table of changes);
 *  - destrói: a "destrutivo" line of the change list (rm -r, Format-Volume, diskpart, "| sh", -EncodedCommand);
 *  - desconhecido: anything else. No pattern matching is not "safe": a program not on the table, a command
 *    built at run time ($(...), backticks, a variable as the name), another machine (ssh, -ComputerName).
 * The highest one found wins, in the order leitura < desconhecido < muda < destrói, and its reason is the first
 * one found at that level.
 *
 * The change list is the frozen one of the maintenance eval plus the runtime's additions
 * (kit/lista-mudanca-acrescimos.tsv), carried in the binary (src/risco_lista.inc). */
#ifndef SMOLMOE_RISCO_H
#define SMOLMOE_RISCO_H

#include <stddef.h>

#include "shell.h"

typedef enum { RISCO_LEITURA, RISCO_DESCONHECIDO, RISCO_MUDA, RISCO_DESTROI } Risco;

#define RISCO_MOTIVO_MAX 256

typedef struct RiscoAchado {
    Risco risco;
    char motivo[RISCO_MOTIVO_MAX]; /* in Portuguese, for the user: why this level; "" for leitura */
} RiscoAchado;

/* Classifies `command` (UTF-8) for a shell of this kind. */
void risco_classificar(const char *command, ShellKind kind, RiscoAchado *out);

/* "só lê", "muda o sistema", "pode destruir dados", "desconhecido". */
const char *risco_nome(Risco r);

/* Whether a command nobody read may run: one the model wrote. Much narrower than RISCO_LEITURA, which only spares a
 * question to the person who typed the command: a closed list of programs that just print, joined by "|", in plain
 * ASCII letters, digits and a few signs (no $, `, ;, &, <, >, parentheses or braces), no share and no other machine. */
int risco_roda_sozinho(const char *command, ShellKind kind);

#endif
