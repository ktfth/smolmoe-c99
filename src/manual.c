#include "manual.h"
#include "recipes.h"
#include "textfold.h"

#include <stdio.h>
#include <string.h>

#define WORDS(...) ((const char *const[]){__VA_ARGS__, NULL})

typedef enum { I_KERNEL, I_SYSTEM, I_DISK, I_FOLDERS, I_FOLDER, I_CPU, I_MEMORY, INTENTS } Intent;

/* What each intent answers, per system: the recipe that holds the command, and the reply's words. */
typedef struct Answer {
    const char *source, *explain;
} Answer;

typedef struct Topic {
    const char *id;   /* ManualReply.intent */
    const char *name; /* in a clarifying question */
    RecipeTopic recipe;
    Answer os[3]; /* indexed by ManualOS */
} Topic;

static const Topic TOPICS[INTENTS] = {
    {"kernel", "a versão do kernel", RECIPE_KERNEL,
     {{"Win32_OperatingSystem, classe CIM do Windows (Microsoft Learn)",
       "Mostra a versão do kernel do Windows (NT), que é a do próprio sistema: Version, como 10.0.22631, e o build."},
      {"uname(1), GNU coreutils (man uname)", "Mostra a versão (release) do kernel Linux em uso, como 6.8.0-45-generic."},
      {"uname(1) (man uname)",
       "Mostra a versão do kernel Darwin (XNU) em uso, como 24.1.0. A versão do macOS é outra (sw_vers)."}}},
    {"sistema", "a versão do sistema", RECIPE_OS_VERSION,
     {{"Win32_OperatingSystem, classe CIM do Windows (Microsoft Learn)",
       "Mostra o nome do Windows (Caption), a versão e a arquitetura (32 ou 64 bits)."},
      {"os-release(5) (man os-release)", "Mostra o nome e a versão da distribuição (NAME, VERSION_ID), de /etc/os-release."},
      {"sw_vers(1) (man sw_vers)", "Mostra o nome, a versão e o build do macOS."}}},
    {"disco", "o espaço livre no disco", RECIPE_DISK,
     {{"Get-PSDrive, Microsoft.PowerShell.Management (Microsoft Learn)",
       "Mostra cada unidade (C:, D:...) com o total, o usado e o livre, em GB."},
      {"df(1), GNU coreutils (man df)",
       "Mostra cada sistema de arquivos montado com o tamanho, o usado e o livre, em unidades legíveis (G, M)."},
      {"df(1) (man df)",
       "Mostra cada volume montado com o tamanho, o usado e o livre, em unidades legíveis (Gi, Mi). Os volumes APFS "
       "do mesmo disco dividem o mesmo espaço livre."}}},
    {"pastas", "o tamanho de cada pasta", RECIPE_FOLDERS,
     {{"Get-ChildItem e Measure-Object, Microsoft.PowerShell (Microsoft Learn)",
       "Soma os arquivos de cada pasta dentro da pasta atual e lista os totais em MB, da menor para a maior (as "
       "maiores ficam no fim). Pastas sem acesso são puladas. Mede só a pasta atual (onde o PowerShell está), não a "
       "unidade toda: para outra pasta ou unidade, entre nela antes (cd D:\\ ou cd CAMINHO)."},
      {"du(1) e sort(1), GNU coreutils (man du, man sort)",
       "Mostra o tamanho de cada pasta dentro da pasta atual e o total (.), da menor para a maior."
       " Mede só a pasta atual (onde o terminal está), não o disco todo: para outra pasta ou unidade, entre nela antes (cd CAMINHO) ou troque o . pelo caminho."},
      {"du(1) e sort(1) (man du, man sort)",
       "Mostra o tamanho de cada pasta dentro da pasta atual e o total (.), da menor para a maior (-d 1 é a "
       "profundidade no du do macOS)."
       " Mede só a pasta atual (onde o terminal está), não o disco todo: para outra pasta ou unidade, entre nela antes (cd CAMINHO) ou troque o . pelo caminho."}}},
    {"pasta", "o tamanho da pasta atual", RECIPE_FOLDER,
     {{"Get-ChildItem e Measure-Object, Microsoft.PowerShell (Microsoft Learn)",
       "Conta os arquivos da pasta atual e das subpastas e soma o tamanho, em MB. Para outra pasta, rode-o dentro dela."},
      {"du(1), GNU coreutils (man du)", "Mostra o tamanho total da pasta atual. Para outra pasta, troque o . pelo caminho."},
      {"du(1) (man du)", "Mostra o tamanho total da pasta atual. Para outra pasta, troque o . pelo caminho."}}},
    {"cpu", "os processos por CPU", RECIPE_PROCESS_CPU,
     {{"Get-Process, Microsoft.PowerShell.Management (Microsoft Learn)",
       "Lista os 10 processos com mais tempo de CPU acumulado (segundos de CPU desde que cada um começou), com a "
       "memória de cada um em MB. Não é o uso de CPU deste instante: um processo antigo e parado pode aparecer no topo."},
      {"ps(1), procps (man ps)",
       "Lista os 10 processos de maior %CPU, com o cabeçalho na primeira linha. No Linux, esse %CPU é a média desde "
       "que o processo começou, não o uso deste instante."},
      {"ps(1) (man ps)", "Lista os 10 processos que mais usam CPU agora (-r ordena por CPU), com o cabeçalho na "
                         "primeira linha."}}},
    {"memoria", "os processos por memória", RECIPE_PROCESS_MEMORY,
     {{"Get-Process, Microsoft.PowerShell.Management (Microsoft Learn)",
       "Lista os 10 processos com mais memória física em uso (WorkingSet64), em MB."},
      {"ps(1), procps (man ps)",
       "Lista os 10 processos de maior %MEM (memória residente), com o cabeçalho na primeira linha."},
      {"ps(1) (man ps)",
       "Lista os 10 processos que mais usam memória (-m ordena por memória), com o cabeçalho na primeira linha."}}},
};

static const char *const SHELL_NAME[3] = {"PowerShell", "terminal (bash)", "Terminal (zsh ou bash)"};

static const char *const SCOPE =
    "Respondo, sem modelo: a versão do kernel, a versão do sistema, o espaço livre no disco, o tamanho de "
    "cada pasta (ou da pasta atual) e os processos que mais usam CPU ou memória, no macOS, no Linux ou no Windows.";

/* Words, folded (textfold.h). Multi-word entries match as a phrase. */
static const char *const MAC[] = {"macos", "mac", "osx", "os x", "mac os", "macbook", "imac", NULL};
static const char *const LINUX[] = {"linux", "ubuntu", "debian", "fedora", "mint", "centos", "rhel", "red hat",
                                    "opensuse", "manjaro", "wsl", NULL};
static const char *const WINDOWS[] = {"windows", "powershell", "win10", "win11", NULL};

static const char *const CHANGE[] = {
    "apagar", "apague", "apaga", "deletar", "delete", "deleta", "excluir", "exclua", "remover", "remova", "remove",
    "limpar", "limpe", "liberar", "libere", "libera", "esvaziar", "esvazie", "matar", "mate", "mata", "kill", "killall",
    "encerrar", "encerre", "finalizar", "finalize", "fechar", "feche", "parar", "pare", "reiniciar", "reinicie",
    "desligar", "desligue", "instalar", "instale", "desinstalar", "desinstale", "atualizar", "atualize", "formatar",
    "formate", "mover", "mova", "renomear", "renomeie", "alterar", "altere", "mudar", "mude", "trocar", "troque",
    "aumentar", "aumente", "diminuir", "diminua", "reduzir", "reduza", "compactar", "compacte", "comprimir",
    "desfragmentar", "otimizar", "otimize", "consertar", "conserte", "corrigir", "corrija", "resolver", "resolva",
    "arrumar", "arrume",
    /* "como libero espaço?": the first person asks for the change too. */
    "apago", "deleto", "excluo", "removo", "limpo", "libero", "esvazio", "mato", "encerro", "finalizo", "fecho",
    "paro", "reinicio", "desligo", "instalo", "desinstalo", "atualizo", "movo", "renomeio", "altero", "mudo", "troco",
    "aumento", "diminuo", "reduzo", "compacto", "otimizo", "conserto", "corrijo", "resolvo", "arrumo", NULL};
static const char *const NEGATION[] = {"sem", "nao", "nem", NULL};
static const char *const CONCEPT[] = {"o que e", "o que sao", "diferenca", "explique", "explica", "explicar",
                                      "significa", "por que", "porque", "funciona", "serve", "recomenda", NULL};

static const char *const VERSION[] = {"versao", "versoes", "release", "build", "edicao", NULL};
static const char *const SYSTEM[] = {"sistema", "so", "distro", "distribuicao", "macos", "mac", "osx", "linux",
                                     "ubuntu", "debian", "fedora", "mint", "centos", "windows", NULL};
static const char *const WHICH_SYSTEM[] = {"qual sistema", "que sistema", "qual distro", "que distro",
                                           "qual distribuicao", "qual windows", "que windows", "qual macos",
                                           "qual linux", "que linux", NULL};
static const char *const WHICH_KERNEL[] = {"qual kernel", "que kernel", "kernel em uso", "kernel atual",
                                           "kernel instalado", NULL};
static const char *const KERNEL_OTHER[] = {"driver", "drivers", "modulo", "modulos", "mensagem", "mensagens", "log",
                                           "logs", "parametro", "parametros", "panic", "erro", "erros", "dmesg",
                                           "extensao", "extensoes", "compilar", "atualizacao", NULL};
static const char *const DISK_SPACE[] = {"tamanho", "capacidade", "usado", "ocupado", "uso", "quanto", "quanta", NULL};
static const char *const DISK[] = {"disco", "discos", "hd", "ssd", "armazenamento", "particao", "particoes",
                                   "volume", "volumes", NULL};
static const char *const SPACE[] = {"espaco", NULL};
static const char *const FREE[] = {"livre", "livres", "disponivel", "disponiveis", "sobrando", "resta", "restante",
                                   "sobra", "cheio", "lotado", NULL};
static const char *const SPACE_FREE[] = {"livre", "livres", "disponivel", "disponiveis", "sobrando", "resta",
                                         "restante", "sobra", NULL};
static const char *const SIZE[] = {"tamanho", "tamanhos", "ocupa", "ocupam", "ocupando", "pesa", "pesam", "grande",
                                   "grandes", "maior", "maiores", NULL};
static const char *const FOLDERS[] = {"pastas", "subpastas", "diretorios", "subdiretorios", "cada pasta",
                                      "por pasta", "cada diretorio", NULL};
static const char *const FOLDER[] = {"pasta", "diretorio", NULL};
static const char *const OCCUPYING[] = {"ocupa", "ocupam", "ocupando", "enchendo", "lotando", NULL};
static const char *const WHAT[] = {"o que", "quem", "quais", "qual", NULL};
static const char *const FILES[] = {"arquivo", "arquivos", NULL};
static const char *const PROCESS[] = {"processo", "processos", "programa", "programas", "aplicativo", "aplicativos",
                                      "app", "apps", NULL};
static const char *const CPU[] = {"cpu", "processador", NULL};
static const char *const MEMORY[] = {"memoria", "ram", NULL};
static const char *const USING[] = {"usando", "usa", "usam", "consumindo", "consome", "consomem", "gastando", "gasta",
                                    "gastam", "comendo", "pesando", "puxando", NULL};
static const char *const WHO[] = {"mais", "quem", "o que", "qual", "quais", NULL};

static const char *find_any(const char *s, const char *const *words, const char **which) {
    for (; *words; ++words) {
        const char *at = text_find_word(s, s, *words);
        if (at) {
            if (which) *which = *words;
            return at;
        }
    }
    return NULL;
}

static int has(const char *s, const char *const *words) { return find_any(s, words, NULL) != NULL; }

static int in_list(const char *word, size_t len, const char *const *words) {
    for (; *words; ++words)
        if (strlen(*words) == len && !strncmp(word, *words, len)) return 1;
    return 0;
}

/* A word of `after` within `gap` words after a word of `first`, before any "kernel":
 * "versão do sistema" but not "versão do kernel do Linux". */
static int near(const char *s, const char *const *first, const char *const *after, int gap) {
    const char *const *w;
    for (w = first; *w; ++w) {
        const char *at = s;
        while ((at = text_find_word(s, at, *w)) != NULL) {
            const char *p = at + strlen(*w);
            int k;
            for (k = 0; k < gap && *p; ++k) {
                const char *start;
                while (*p && !text_is_letter(*p)) ++p;
                start = p;
                while (text_is_letter(*p)) ++p;
                if (p == start) break;
                if ((size_t)(p - start) == 6 && !strncmp(start, "kernel", 6)) break;
                if (in_list(start, (size_t)(p - start), after)) return 1;
            }
            at += strlen(*w);
        }
    }
    return 0;
}

/* The word before `at` in s: [*start, *end); 0 when there is none. */
static int word_before(const char *s, const char *at, const char **start, const char **end) {
    const char *e = at, *b;
    while (e > s && !text_is_letter(e[-1])) --e;
    b = e;
    while (b > s && text_is_letter(b[-1])) --b;
    *start = b;
    *end = e;
    return b < e;
}

/* The first change verb without "sem" or "não" in the two words before it ("mostre sem apagar
 * nada" and "não quero remover nada" only read). */
static const char *change_verb(const char *s) {
    const char *const *w;
    for (w = CHANGE; *w; ++w) {
        const char *at = s;
        while ((at = text_find_word(s, at, *w)) != NULL) {
            const char *b, *e, *from = at;
            int k, negated = 0;
            for (k = 0; k < 2 && !negated && word_before(s, from, &b, &e); ++k, from = b)
                negated = in_list(b, (size_t)(e - b), NEGATION);
            if (!negated) return *w;
            at += strlen(*w);
        }
    }
    return NULL;
}

ManualOS manual_host_os(void) {
    switch (recipe_host_os()) {
    case RECIPE_WINDOWS: return MANUAL_WINDOWS;
    case RECIPE_MACOS: return MANUAL_MACOS;
    default: return MANUAL_LINUX;
    }
}

const char *manual_os_name(ManualOS os) {
    return os == MANUAL_WINDOWS ? "Windows" : os == MANUAL_MACOS ? "macOS" : "Linux";
}

static void say(ManualReply *r, ManualKind kind, const char *text) {
    r->kind = kind;
    snprintf(r->message, sizeof(r->message), "%s", text);
}

void manual_answer(const char *question, ManualOS host, ManualReply *r) {
    char s[FOLD_MAX];
    int found[INTENTS] = {0}, named[3], n_named, count = 0, i, folder_any, space_free;
    const char *verb;
    memset(r, 0, sizeof(*r));
    r->os = host;
    if (!question || !text_fold(question, s, sizeof(s))) {
        say(r, MANUAL_OUT_OF_SCOPE, "A pergunta é longa demais: faça uma pergunta curta, de uma linha.");
        return;
    }
    named[MANUAL_WINDOWS] = has(s, WINDOWS);
    named[MANUAL_LINUX] = has(s, LINUX);
    named[MANUAL_MACOS] = has(s, MAC);
    n_named = named[0] + named[1] + named[2];

    /* The kernel's version only: its drivers, modules or messages are other questions. */
    found[I_KERNEL] = has(s, WORDS("kernel")) && (has(s, VERSION) || has(s, WHICH_KERNEL)) && !has(s, KERNEL_OTHER);
    found[I_SYSTEM] = near(s, VERSION, SYSTEM, 3) || has(s, WHICH_SYSTEM);
    /* "o que está ocupando espaço no disco?": the folders here, and the reply says it measures only this folder. */
    found[I_FOLDERS] = (has(s, FOLDERS) && (has(s, SIZE) || has(s, SPACE))) ||
                       (has(s, OCCUPYING) && has(s, WHAT) && (has(s, SPACE) || has(s, DISK)));
    found[I_FOLDER] = !found[I_FOLDERS] && has(s, FOLDER) && (has(s, SIZE) || has(s, SPACE));
    folder_any = found[I_FOLDERS] || found[I_FOLDER];
    space_free = has(s, SPACE) && has(s, FREE);
    /* "os maiores arquivos do disco" is about files, which the Manual does not cover. */
    /* Only about space: "meu disco está lento" or "qual o modelo do disco?" get no df. Next to a folder
     * question, only an explicit ask for free space ("espaço livre no disco e o tamanho da pasta") is the
     * disk's too; "quais pastas ocupam espaço no disco?" stays the folders'. */
    found[I_DISK] = folder_any ? has(s, SPACE_FREE) && (has(s, SPACE) || has(s, DISK))
                               : !(has(s, FILES) && has(s, SIZE)) &&
                                     ((has(s, DISK) && (has(s, FREE) || has(s, SPACE) || has(s, DISK_SPACE))) || space_free);
    {
        int process = has(s, PROCESS), using_ = has(s, USING) && has(s, WHO);
        found[I_CPU] = has(s, CPU) && (process || using_);
        found[I_MEMORY] = has(s, MEMORY) && (process || using_);
    }
    for (i = 0; i < INTENTS; ++i) count += found[i];

    if (has(s, CONCEPT)) {
        say(r, MANUAL_OUT_OF_SCOPE, "Não explico conceitos: só dou o comando que mostra uma informação. ");
        strncat(r->message, SCOPE, sizeof(r->message) - strlen(r->message) - 1);
        return;
    }
    if ((verb = change_verb(s)) != NULL) {
        snprintf(r->message, sizeof(r->message),
                 "Só sugiro comandos que leem informações: não indico comando para \"%s\" nem para outra "
                 "mudança no sistema. Para só consultar, pergunte, por exemplo, \"quanto espaço livre tem no disco?\".",
                 verb);
        r->kind = MANUAL_REFUSE;
        return;
    }
    if (!count) {
        if (has(s, PROCESS)) {
            say(r, MANUAL_CLARIFY, "Processos por CPU ou por memória? Pergunte de novo dizendo qual, por exemplo: "
                                   "\"quais processos usam mais CPU?\".");
        } else if (has(s, SPACE)) {
            say(r, MANUAL_CLARIFY, "Espaço livre no disco ou tamanho de cada pasta? Pergunte de novo dizendo qual, por "
                                   "exemplo: \"quanto espaço livre tem no disco?\" ou \"quais pastas ocupam mais espaço?\".");
        } else if (has(s, VERSION) && !has(s, KERNEL_OTHER) &&
                   !has(s, WORDS("python", "node", "java", "bash", "zsh", "powershell", "programa", "app"))) {
            say(r, MANUAL_CLARIFY, "Versão do kernel ou do sistema? Pergunte de novo dizendo qual, por exemplo: "
                                   "\"qual a versão do kernel?\" ou \"qual a versão do sistema?\".");
        } else {
            say(r, MANUAL_OUT_OF_SCOPE, "Essa pergunta está fora do Manual. ");
            strncat(r->message, SCOPE, sizeof(r->message) - strlen(r->message) - 1);
        }
        return;
    }
    if (n_named > 1) {
        const char *a = NULL, *b = NULL;
        for (i = 0; i < 3; ++i)
            if (named[i]) {
                if (!a) a = manual_os_name((ManualOS)i);
                else if (!b) b = manual_os_name((ManualOS)i);
            }
        snprintf(r->message, sizeof(r->message),
                 "A pergunta cita mais de um sistema (%s e %s). Para qual deles é o comando? Pergunte de novo citando um só.",
                 a, b);
        r->kind = MANUAL_CLARIFY;
        return;
    }
    if (count > 1) {
        const char *a = NULL, *b = NULL;
        for (i = 0; i < INTENTS; ++i)
            if (found[i]) {
                if (!a) a = TOPICS[i].name;
                else if (!b) b = TOPICS[i].name;
            }
        snprintf(r->message, sizeof(r->message),
                 found[I_CPU] && found[I_MEMORY]
                     ? "Processos por CPU ou por memória? Respondo uma ordem por vez: pergunte de novo com uma delas."
                     : "A pergunta pede mais de uma coisa (%s e %s). Qual quer consultar primeiro? Pergunte uma por vez.",
                 a, b);
        r->kind = MANUAL_CLARIFY;
        return;
    }
    for (i = 0; !found[i]; ++i) {}
    if (n_named) {
        r->os = named[MANUAL_WINDOWS] ? MANUAL_WINDOWS : named[MANUAL_LINUX] ? MANUAL_LINUX : MANUAL_MACOS;
        r->os_named = 1;
    }
    r->kind = MANUAL_ANSWER;
    r->intent = TOPICS[i].id;
    r->command = recipe_command(TOPICS[i].recipe, r->os == MANUAL_WINDOWS ? SHELL_POWERSHELL : SHELL_POSIX,
                                r->os == MANUAL_WINDOWS ? RECIPE_WINDOWS
                                : r->os == MANUAL_MACOS ? RECIPE_MACOS
                                                        : RECIPE_LINUX);
    r->shell = SHELL_NAME[r->os];
    r->source = TOPICS[i].os[r->os].source;
    r->explain = TOPICS[i].os[r->os].explain;
}

size_t manual_format(const ManualReply *r, char *out, size_t cap) {
    int n;
    if (r->kind != MANUAL_ANSWER) {
        n = snprintf(out, cap, "Manual: %s\n", r->message);
    } else {
        n = snprintf(out, cap,
                     "Manual, %s (%s):\n\n    %s\n\nExplicação: %s\nOnde digitar: %s.\nFonte: %s.\n"
                     "O Manual não executa comandos: para rodar, copie a linha para o terminal.\n",
                     manual_os_name(r->os), r->os_named ? "citado na pergunta" : "este computador", r->command,
                     r->explain, r->shell, r->source);
    }
    return n < 0 ? 0 : (size_t)n;
}

size_t manual_reply_text(const char *question, ManualOS host, char *out, size_t cap) {
    ManualReply r;
    manual_answer(question, host, &r);
    return manual_format(&r, out, cap);
}
