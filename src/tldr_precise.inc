/* Part of src/tldr.c: pages chosen from an action and its object, both in the
 * user's own words. Rules are independent; when two of them point to different
 * pages the message is not unequivocal and none is returned. */
#include <stddef.h>
#include <string.h>

#include "book.h"
#include "textfold.h"

/* Whether folded text contains any of `terms`, phrases included, at word limits. */
static int precise_has(const char *text, const char *const *terms, size_t count) {
    size_t i;
    for (i = 0; i < count; i++)
        if (text_find_word(text, text, terms[i])) return 1;
    return 0;
}

#define PRECISE_HAS(t, ...) \
    precise_has((t), (const char *const[]){__VA_ARGS__}, \
                sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))
#define PRECISE_GAP 8 /* most filler words between an action and its object */

typedef enum { PRECISE_NONE, PRECISE_LINUX, PRECISE_MAC, PRECISE_WINDOWS, PRECISE_DOS, PRECISE_SQL } PreciseSystem;

/* Words that may stand between an action and its object without changing it. */
static const char *const PRECISE_FILLER[] = {
    "o", "a", "os", "as", "um", "uma", "uns", "umas", "de", "do", "da", "dos", "das", "no", "na", "nos", "nas",
    "em", "meu", "minha", "meus", "minhas", "este", "esta", "esse", "essa", "estes", "estas", "esses", "essas",
    "deste", "desta", "desse", "dessa", "todo", "toda", "todos", "todas", "novo", "nova", "qual", "quais", "e",
    "me", "atual", "the", "new", "if", "exists", "not", "nome", "nomes", "lista", "so", "apenas", "somente",
    "ordem", "alfabetica", "alfabeticamente", "crescente", "decrescente", NULL};

static const char *const PRECISE_CREATE[] = {"criar", "crie", "cria", "crio", "criando", "create", "definir", "defina",
    "define", "defino", NULL};
static const char *const PRECISE_DROP[] = {"excluir", "exclua", "exclui", "excluo", "apagar", "apague", "apago",
    "deletar", "delete", "deleto", "remover", "remova", "removo", "remove", "eliminar", "elimine", "elimina", "elimino", "dropar", "drop", NULL};
static const char *const PRECISE_TABLE[] = {"tabela", "tabelas", "table", NULL};
static const char *const PRECISE_SHOW[] = {"listar", "liste", "lista", "listo", "mostrar", "mostre", "mostra", "mostro",
    "exibir", "exiba", "exibe", "exibo", "ver", "veja", "vejo", "visualizar", "visualize", "visualizo", "consultar",
    "consulte", NULL};
static const char *const PRECISE_READ[] = {"ler", "leia", "leio", "le", "lendo", "mostrar", "mostre", "mostra", "mostro", "exibir",
    "exiba", "exibe", "exibo", "ver", "veja", "vejo", "visualizar", "visualize", "visualizo", "imprimir", "imprima", NULL};
static const char *const PRECISE_FILES[] = {"arquivos", "ficheiros", "pastas", "diretorios", "subpastas",
    "conteudo da pasta", "conteudo de uma pasta", "conteudo do diretorio", "conteudo de um diretorio", NULL};
static const char *const PRECISE_ONE_FILE[] = {"arquivo", "ficheiro", "conteudo do arquivo", "conteudo de um arquivo",
    "conteudo deste arquivo", "conteudo desse arquivo", "documento de texto", "conteudo do documento de texto",
    "conteudo de um documento de texto", "conteudo de arquivo", "conteudo de arquivos", "conteudo dos arquivos",
    "texto do arquivo", "texto de um arquivo", NULL};
/* Only listing verbs: "mostrar o diretorio atual" asks for its path. */
static const char *const PRECISE_LIST[] = {"listar", "liste", "lista", "listo", NULL};
static const char *const PRECISE_ONE_FOLDER[] = {"diretorio", "subdiretorio", "subdiretorios", "pasta", "subpasta", NULL};
static const char *const PRECISE_ITEMS[] = {"itens", "elementos", NULL};
static const char *const PRECISE_LINES[] = {"linhas", "linha", NULL};
static const char *const PRECISE_COUNT[] = {"contar", "conte", "conta", "conto", "quantas", "numero", "quantidade",
    "total", "contagem", NULL};
static const char *const PRECISE_FIRST[] = {"primeiras", "primeira", "linhas iniciais", NULL};
static const char *const PRECISE_LAST[] = {"ultimas", "ultima", "linhas finais", NULL};
static const char *const PRECISE_START[] = {"inicio", "comeco", "topo", NULL};
static const char *const PRECISE_END[] = {"fim", "final", NULL};
static const char *const PRECISE_FILE_OR_LOG[] = {"arquivo", "ficheiro", "log", "documento de texto", NULL};
static const char *const PRECISE_ORDER[] = {"ordenar", "ordene", "ordena", "ordeno", "ordenando", "classificar",
    "classifique", NULL};
static const char *const PRECISE_ORDERED[] = {"linhas", "conteudo", "arquivo de texto", "arquivo texto", "arquivo txt",
    "arquivo csv", "documento de texto", NULL};
static const char *const PRECISE_EXTRACT[] = {"extrair", "extraia", "extrai", "extraio", "descompactar", "descompacte",
    "descompacto", "descompacta", "descomprimir", "descomprima", "descomprime", "deszipar", "deszipe", "deszipa",
    "dezipar", "extraindo", "unzip", NULL};
static const char *const PRECISE_TAKE[] = {"tirar", "tire", "tira", "tiro", "retirar", "retire", "retira", "retiro", NULL};
static const char *const PRECISE_PACKED[] = {"arquivo", "arquivos", "ficheiros", "documentos", "itens", "conteudo",
    "pacote", "zip", "ficheiro", "documento", "fotos", "pasta", "pastas", "tudo", NULL};
static const char *const PRECISE_RENAME[] = {"renomear", "renomeie", "renomeia", "renomeio", "mudar o nome",
    "mude o nome", "mudo o nome", "trocar o nome", "troco o nome", "alterar o nome", "altero o nome",
    "mudar nome", "trocar nome", "alterar nome", "dar outro nome", "dar novo nome", NULL};
static const char *const PRECISE_DOCUMENT[] = {"documento", "documentos", NULL};
static const char *const PRECISE_NAMED[] = {"arquivo", "arquivos", "ficheiro", "pasta", "pastas", "diretorio",
    "diretorios", "subdiretorio", "subpasta", "documento de texto", "extensao", NULL};
static const char *const PRECISE_VERSION[] = {"versao", "version", NULL};
static const char *const PRECISE_BUILD[] = {"build", NULL};
static const char *const PRECISE_KERNEL[] = {"kernel", NULL};
static const char *const PRECISE_OS[] = {"sistema operacional", "sistema", "linux", "ubuntu", "debian", "fedora",
    "distro", "distribuicao", "windows", "macos", "mac os", "mac", "osx", NULL};
static const char *const PRECISE_PROCESS[] = {"processo", "processos", NULL};
static const char *const PRECISE_SERVICE[] = {"servico", "servicos", NULL};
static const char *const PRECISE_KILL[] = {"matar", "mate", "mato", "encerrar", "encerre", "encerro", "finalizar",
    "finalize", "finalizo", "terminar", "parar", "pare", "kill", NULL};
static const char *const PRECISE_STOP[] = {"parar", "pare", "paro", "interromper", "interrompa", "stop", NULL};
static const char *const PRECISE_BEGIN[] = {"iniciar", "inicie", "inicio", "start", NULL};
static const char *const PRECISE_RESTART[] = {"reiniciar", "reinicie", "reinicio", "restart", NULL};

/* "nao apague", "sem extrair": the action right after a negation is not asked for. */
static int precise_negated(const char *t, const char *p) {
    static const char *const no[] = {"nao ", "sem ", "nunca ", "nao quero ", "nao preciso "};
    size_t i, n, before = (size_t)(p - t);
    for (i = 0; i < sizeof no / sizeof *no; i++) {
        n = strlen(no[i]);
        if (before >= n && !memcmp(p - n, no[i], n) && (before == n || !text_is_letter(p[-(ptrdiff_t)n - 1]))) return 1;
    }
    return 0;
}

static int precise_in(const char *w, size_t n, const char *const *list) {
    for (; *list; list++)
        if (strlen(*list) == n && !memcmp(*list, w, n)) return 1;
    return 0;
}

/* An action whose direct object is one of `objects`: only numbers and filler
 * words between them, so "excluir linhas da tabela" is not "excluir tabela". */
static int precise_near(const char *t, const char *const *actions, const char *const *objects) {
    for (; *actions; actions++) {
        const char *p = t;
        while ((p = text_find_word(t, p, *actions)) != NULL) {
            const char *q = p + strlen(*actions);
            int gap;
            for (gap = 0; gap <= PRECISE_GAP && !precise_negated(t, p); gap++) {
                const char *const *o;
                const char *e;
                int digits = 1;
                while (*q == ' ') q++;
                for (o = objects; *o; o++)
                    if (!strncmp(q, *o, strlen(*o)) && text_find_word(t, q, *o) == q) return 1;
                for (e = q; text_is_letter(*e) || (*e >= '0' && *e <= '9'); e++)
                    if (text_is_letter(*e)) digits = 0;
                if (e == q || (!digits && !precise_in(q, (size_t)(e - q), PRECISE_FILLER))) break;
                q = e;
            }
            p++;
        }
    }
    return 0;
}

/* Something comes out of a zip: "de .zip", "do meu arquivo zip", "de fotos.zip"; not "o arquivo zip da pasta". */
static int precise_from_zip(const char *t) {
    static const char *const from[] = {"de", "do", "dos", "deste", "desse", NULL};
    static const char *const between[] = {"um", "uns", "meu", "meus", "arquivo", "arquivos", "ficheiro", "pacote", NULL};
    const char *p = t;
    while ((p = text_find_word(t, p, "zip")) != NULL) {
        const char *q = p, *end;
        while (q > t && q[-1] != ' ') q--; /* the whole of "fotos.zip" */
        while (q > t) {
            end = --q; /* the space */
            while (q > t && q[-1] != ' ') q--;
            if (precise_in(q, (size_t)(end - q), from)) return 1;
            if (!precise_in(q, (size_t)(end - q), between)) break;
        }
        p++;
    }
    return 0;
}

static int precise_any(const char *t, const char *const *actions) {
    for (; *actions; actions++) {
        const char *p = t;
        while ((p = text_find_word(t, p, *actions)) != NULL) {
            if (!precise_negated(t, p)) return 1;
            p++;
        }
    }
    return 0;
}

/* One of the words closes the message, but for numbers and punctuation. */
static int precise_ends(const char *t, const char *const *words) {
    for (; *words; words++) {
        const char *p = t;
        while ((p = text_find_word(t, p, *words)) != NULL) {
            const char *q = p + strlen(*words);
            while (*q && !text_is_letter(*q)) q++;
            if (!*q) return 1;
            p++;
        }
    }
    return 0;
}

static int precise_says_linux(const char *t) {
    return PRECISE_HAS(t, "linux", "gnu", "ubuntu", "debian", "fedora", "centos", "redhat", "red hat", "rhel",
                       "opensuse", "manjaro", "kubuntu", "xubuntu", "lubuntu", "wsl");
}

static int precise_says_windows(const char *t) {
    return PRECISE_HAS(t, "windows", "powershell", "power shell", "pwsh", "win10", "win11");
}

static int precise_says_mac(const char *t) {
    return PRECISE_HAS(t, "macos", "mac os", "osx", "os x", "mac", "macbook", "imac");
}

/* The system asked about: the caller's platform, else the only one named, else the chat's. */
static PreciseSystem precise_system(const char *t, BookShell shell, const char *platform) {
    int l, w, m;
    if (platform && *platform) {
        if (!strcmp(platform, "postgres") || !strcmp(platform, "sqlserver")) return PRECISE_SQL;
        if (!strcmp(platform, "dos")) return PRECISE_DOS;
        if (!strcmp(platform, "osx")) return PRECISE_MAC;
        if (!strcmp(platform, "linux")) return PRECISE_LINUX;
        if (!strcmp(platform, "windows")) return PRECISE_WINDOWS;
        if (strcmp(platform, "common")) return PRECISE_NONE; /* android, cisco-ios: no rules here */
    }
    l = precise_says_linux(t);
    w = precise_says_windows(t);
    m = precise_says_mac(t);
    if (l + w + m == 1) return l ? PRECISE_LINUX : w ? PRECISE_WINDOWS : PRECISE_MAC;
    return shell == BOOK_POWERSHELL ? PRECISE_WINDOWS : shell == BOOK_MACOS ? PRECISE_MAC : PRECISE_LINUX;
}

static int precise_machine(const char *t) {
    return PRECISE_HAS(t, "computador", "maquina", "servidor", "sistema", "pc", "notebook", "laptop", "vps") ||
           precise_says_linux(t) || precise_says_windows(t) || precise_says_mac(t);
}

/* Everyday senses of the words the rules rely on. */
static int precise_music(const char *t) {
    return PRECISE_HAS(t, "musica", "musicas", "musical", "album", "albuns", "vinil", "banda", "cantor", "cantora",
                       "lp", "vitrola", "toca-discos", "faixa", "faixas", "gravadora", "disco voador",
                       "hernia", "freio", "disco music");
}

static int precise_remembering(const char *t) {
    return PRECISE_HAS(t, "lembranca", "lembrancas", "infancia", "saudade", "saudades", "afetiva", "afetivas",
                       "memorias", "lembrar", "esquecer", "esquecimento", "alzheimer", "cerebro", "em memoria de");
}

static int precise_other_folder(const char *t) {
    return PRECISE_HAS(t, "pasta de dente", "pasta de dentes", "pasta dental", "pasta dentifricia",
                       "pasta de amendoim", "pasta de alho", "pasta americana", "pasta de couro", "pasta base",
                       "creme dental");
}

static int precise_other_process(const char *t) {
    return PRECISE_HAS(t, "judicial", "judiciais", "seletivo", "seletivos", "trabalhista", "trabalhistas", "tribunal",
                       "advogado", "advogada", "juiz", "inss", "criativo", "criativos", "quimico", "quimicos",
                       "licitatorio", "administrativo", "inscricao", "aprendizagem");
}

/* Programs in a language or office documents: a shell page is not the answer.
 * A "planilha" said to be CSV or plain text is a text file like any other. */
static int precise_other_tool(const char *t) {
    return PRECISE_HAS(t, "python", "javascript", "typescript", "node", "java", "php", "ruby", "rust", "golang",
                       "excel", "pdf", "docx", "xlsx", "pandas", "libreoffice", "google sheets") ||
           (PRECISE_HAS(t, "planilha", "planilhas") &&
            !PRECISE_HAS(t, "csv", "txt", "arquivo texto", "arquivo de texto", "documento de texto"));
}

/* The message changes something rather than looking at it. */
static int precise_changes(const char *t) {
    static const char *const changes[] = {"adicionar", "adicione", "acrescentar", "acrescente", "inserir", "insira",
        "substituir", "substitua", "trocar", "troque", "alterar", "altere", "editar", "edite", "mover", "mova",
        "copiar", "copie", "escrever", "escreva", "atualizar", "atualize", "instalar", "instale", "liberar", "libere",
        "limpar", "limpe", "formatar", "formate", "comprar", "aumentar", NULL};
    return precise_any(t, PRECISE_DROP) || precise_any(t, PRECISE_CREATE) || precise_any(t, changes);
}

static int precise_file(const char *t) {
    return PRECISE_HAS(t, "arquivo", "arquivos", "ficheiro", "ficheiros", "log", "logs", "txt", "csv", "json", "conf",
                       "documento de texto", "documentos de texto");
}

static int precise_folder(const char *t) {
    return !precise_other_folder(t) &&
           PRECISE_HAS(t, "pasta", "pastas", "diretorio", "diretorios", "subpasta", "subpastas", "subdiretorio",
                       "subdiretorios");
}

/* Asks to look at something, besides PRECISE_SHOW. */
static const char *const PRECISE_ASK[] = {"qual", "quais", "quais sao", "o que", "saber", "saber quais", "verificar",
    "verifique", "verifica", "conferir", "confira", "checar", "descobrir", "inspecionar", "comparar", "compare", "compara",
    "confirmar se", NULL};
/* Changes that precise_changes() does not know: the third person, and what is done to a repository or a row. */
static const char *const PRECISE_WRITES[] = {"apaga", "deleta", "altera", "adiciona", "insere", "atualiza", "copia",
    "substitui", "mudar", "mude", "troca", "renomear", "renomeie", "renomeia", "configurar", "configure", "configura",
    "desfazer", "desfaca", "desfaz", "reverter", "reverta", "reverte", "restaurar", "restaure", "restaura", "descartar",
    "descarte", "descarta", "mesclar", "mescle", "mescla", "juntar", "junte", "junta", "voltar", "resetar", "ignorar",
    "ignore", "ignora", "guardar", "guarde", "guarda", "salvar", "salve", "salva", "aplicar", "aplique", "aplica",
    "reescrever", "reescreve", "preparar", "prepare", "prepara", "recuperar", "recupere", "recupera", "sincronizar",
    "publicar", "clonar", "truncar", "trunca", "importar", "exportar", NULL};

static int precise_reads(const char *t) {
    return (precise_any(t, PRECISE_SHOW) || precise_any(t, PRECISE_ASK)) && !precise_changes(t) &&
           !precise_any(t, PRECISE_WRITES);
}

/* Git's page for something to look at; NULL when git is not named, or the intent is not clear or not only one. */
static const char *precise_git(const char *t) {
    static const char *const sends[] = {"commitar", "commite", "commita", "fazer commit", "fazer um commit", "enviar",
        "envie", "envia", NULL};
    static const char *const branches[] = {"branches", "branchs", "ramos", "ramificacoes", NULL};
    static const char *const commits[] = {"commits", NULL};
    static const char *const files[] = {"arquivos", NULL};
    static const char *const recent[] = {"ultimos", NULL};
    static const char *const where[] = {"git", "repositorio"};
    char g[FOLD_MAX];
    char *p;
    size_t i;
    int status, history, branch, diff, changed;

    if (!PRECISE_HAS(t, "git") || !precise_reads(t) ||
        (precise_any(t, sends) && !PRECISE_HAS(t, "antes de commitar", "antes de fazer", "antes de enviar")) ||
        PRECISE_HAS(t, "o que e", "o que sao", "o que significa", "explique", "explicar", "conceito", "stash", "rebase",
                    "tag", "tags", "bisect", "blame", "reflog", "submodulo", "submodulos", "worktree", "cherry-pick", "lfs",
                    "hook", "hooks", "pull request", "github", "gitlab"))
        return NULL;

    /* "listar no git os ramos": where it is does not separate the action from its object. */
    memcpy(g, t, strlen(t) + 1);
    for (i = 0; i < sizeof where / sizeof *where; i++)
        while ((p = (char *)text_find_word(g, g, where[i])) != NULL)
            memmove(p, p + strlen(where[i]), strlen(p + strlen(where[i])) + 1);

    changed = PRECISE_HAS(t, "arquivos modificados", "arquivos alterados", "arquivos mudados", "arquivos mudaram",
                          "arquivos foram modificados", "arquivos foram alterados", "arquivos que mudaram",
                          "arquivos que modifiquei", "arquivos que alterei", "arquivos modifiquei", "arquivos alterei",
                          "arquivos nao rastreados");
    /* The files of a commit are another question (git show). */
    if (changed && (PRECISE_HAS(t, "no commit", "ultimo commit", "um commit", "neste commit", "nesse commit", "cada commit") ||
                    (PRECISE_HAS(t, "do commit") && !PRECISE_HAS(t, "antes do commit"))))
        return NULL;
    status = changed ||
             PRECISE_HAS(t, "estado da arvore de trabalho", "estado do diretorio de trabalho", "estado do repositorio",
                         "estado atual do repositorio", "situacao do repositorio", "status do repositorio",
                         "arvore de trabalho limpa", "diretorio de trabalho limpo") ||
             (PRECISE_HAS(t, "arvore de trabalho", "diretorio de trabalho", "working tree", "repositorio") &&
              PRECISE_HAS(t, "esta limpa", "esta limpo")); /* not "qual comando limpa a arvore" */
    history = (PRECISE_HAS(t, "historico") && !PRECISE_HAS(t, "historico de comandos")) ||
              PRECISE_HAS(t, "commits recentes", "commits mais recentes", "commits anteriores") ||
              precise_near(g, recent, commits) || precise_near(g, PRECISE_SHOW, commits);
    branch = precise_near(g, PRECISE_SHOW, branches) || precise_near(g, PRECISE_ASK, branches);
    diff = (PRECISE_HAS(t, "linha a linha", "linha por linha") &&
            PRECISE_HAS(t, "mudou", "mudaram", "mudanca", "mudancas", "alteracoes", "modificacoes", "diferencas",
                        "arquivos modificados", "arquivos alterados")) ||
           (PRECISE_HAS(t, "diferencas") && !PRECISE_HAS(t, "entre")) ||
           (PRECISE_HAS(t, "diferenca entre", "diferencas entre") &&
            PRECISE_HAS(t, "entre dois commits", "entre duas branches", "entre dois branches", "entre dois ramos",
                        "entre duas ramificacoes", "entre duas versoes")) ||
           (PRECISE_HAS(t, "alteracoes", "mudancas", "modificacoes") &&
            PRECISE_HAS(t, "nao preparadas", "nao foram preparadas", "nao estao preparadas") &&
            !precise_near(g, PRECISE_SHOW, files) && !precise_near(g, PRECISE_ASK, files)); /* which files: not clear */
    if (PRECISE_HAS(t, "quem", "autor", "autoria")) diff = 0; /* git blame */
    if (diff) status = 0; /* what changed in the modified files, not which they are */
    if (status + history + branch + diff != 1) return NULL;
    return status ? "git-status" : history ? "git-log" : branch ? "git-branch" : "git-diff";
}

/* SQL named: a table made or dropped, its rows read, or (PostgreSQL) the plan of a query. */
static const char *precise_sql(const char *t, const char *platform) {
    static const char *const fetch[] = {"selecionar", "selecione", "seleciona", "obter", "obtenha", "buscar", "busque",
        "retornar", "retorne", "retorna", NULL};
    static const char *const rows[] = {"linhas", "linha", "registros", "registro", "primeiras", "primeiros", "ultimas",
        "ultimos", NULL};
    int create = precise_near(t, PRECISE_CREATE, PRECISE_TABLE), drop = precise_near(t, PRECISE_DROP, PRECISE_TABLE);
    if (create || drop) return create == drop ? NULL : create ? "create-table" : "drop-table";
    if (precise_changes(t) || precise_any(t, PRECISE_WRITES)) return NULL;
    if (PRECISE_HAS(t, "plano de execucao", "plano da consulta", "plano de consulta"))
        return !strcmp(platform, "postgres") && PRECISE_HAS(t, "consulta", "query", "select") && precise_reads(t) &&
                       !PRECISE_HAS(t, "cache", "forcar", "force")
                   ? "explain" : NULL;
    if (PRECISE_HAS(t, "tabela", "tabelas") && PRECISE_HAS(t, "linhas", "linha", "registros", "registro") &&
        (precise_near(t, PRECISE_SHOW, rows) || precise_near(t, PRECISE_READ, rows) || precise_near(t, fetch, rows)) &&
        !PRECISE_HAS(t, "quantas", "quantos", "contar", "numero de", "quantidade", "mortas", "mortos", "bloqueadas",
                     "bloqueados", "csv", "arquivo", "tamanho", "estatisticas"))
        return "select";
    return NULL;
}

/* The page for a system, unless another rule already chose a different one. */
static void precise_add(const char **page, int *clash, PreciseSystem sys, const char *on_linux, const char *on_mac,
                        const char *on_windows) {
    const char *name = sys == PRECISE_LINUX ? on_linux : sys == PRECISE_MAC ? on_mac : on_windows;
    if (!name) return;
    if (*page && strcmp(*page, name)) *clash = 1;
    *page = name;
}

static const char *precise_intent(const char *message, BookShell shell, const char *platform) {
    char t[FOLD_MAX];
    const char *page = NULL;
    PreciseSystem sys;
    int clash = 0, changes, sizes, lines, process, tech, first, last, pwsh;

    if (!message || !*message) return NULL;
    text_fold_tail(message, t, sizeof t);
    sys = precise_system(t, shell, platform);

    if (sys == PRECISE_SQL) return precise_sql(t, platform);
    if (sys == PRECISE_NONE) return NULL;
    if ((page = precise_git(t)) != NULL) return page; /* the same on every system */
    if (precise_other_tool(t)) return NULL;
    if (sys == PRECISE_DOS)
        return (precise_near(t, PRECISE_RENAME, PRECISE_NAMED) || precise_near(t, PRECISE_RENAME, PRECISE_DOCUMENT)) &&
                       !precise_other_folder(t) &&
                       !PRECISE_HAS(t, "personagem", "personagens", "ficticio", "ficticia", "protagonista")
                   ? "ren" : NULL;

    changes = precise_changes(t);
    /* Naming PowerShell between the action and its object does not separate them. */
    pwsh = !changes && PRECISE_HAS(t, "powershell", "power shell", "pwsh") && precise_any(t, PRECISE_SHOW);
    process = PRECISE_HAS(t, "processo", "processos", "programa", "programas", "aplicativo", "aplicativos");

    /* RAM: "memoria" alone needs the machine or a quantity beside it. */
    if (!changes && !process && !precise_remembering(t) &&
        (PRECISE_HAS(t, "ram") ||
         (PRECISE_HAS(t, "memoria") && (precise_machine(t) || PRECISE_HAS(t, "quanta", "quanto", "swap")))) &&
        PRECISE_HAS(t, "livre", "disponivel", "sobrando", "sobra", "resta", "restante", "usada", "em uso", "uso",
                    "quanta ram", "quanta memoria", "quanto de ram", "quanto de memoria"))
        precise_add(&page, &clash, sys, "free", "vm_stat", NULL);

    /* A directory's size comes before the disk: "quanto a pasta ocupa no disco". */
    sizes = !changes && precise_folder(t) &&
            PRECISE_HAS(t, "tamanho", "tamanhos", "ocupa", "ocupam", "ocupando", "ocupado", "pesa", "pesam", "maiores pastas",
                        "maiores diretorios", "quanto espaco");
    if (sizes)
        precise_add(&page, &clash, sys, "du", "du", "measure-object");
    else if (!changes && !precise_music(t) &&
             PRECISE_HAS(t, "disco", "discos", "hd", "ssd", "particao", "particoes", "armazenamento",
                         "sistema de arquivos", "sistemas de arquivos") &&
             PRECISE_HAS(t, "espaco", "capacidade", "livre", "disponivel", "cheio", "sobrando", "uso do disco", "uso de disco"))
        precise_add(&page, &clash, sys, "df", "df", "get-psdrive");

    /* The version running here, not the newest one released. */
    if (!changes && !PRECISE_HAS(t, "recente", "ultima versao", "nova versao", "lancada", "lancamento", "melhor")) {
        if (precise_near(t, PRECISE_VERSION, PRECISE_KERNEL))
            precise_add(&page, &clash, sys, "uname", "uname", "get-computerinfo");
        else if (precise_near(t, PRECISE_VERSION, PRECISE_OS) ||
                 (sys != PRECISE_LINUX && /* the system's build number, not building a program */
                  !PRECISE_HAS(t, "fazer", "faco", "gerar", "compilar", "xcode", "app", "aplicativo", "projeto") &&
                  (precise_near(t, PRECISE_BUILD, PRECISE_OS) ||
                   (PRECISE_HAS(t, "build") && PRECISE_HAS(t, "versao", "numero") && precise_machine(t)))))
            precise_add(&page, &clash, sys, "lsb_release", "sw_vers", "get-computerinfo");
    }

    if (PRECISE_HAS(t, "uptime") ||
        (precise_machine(t) && PRECISE_HAS(t, "ligado", "ligada", "no ar", "em funcionamento", "funcionando") &&
         PRECISE_HAS(t, "tempo", "desde quando", "quantos dias", "quantas horas") &&
         !PRECISE_HAS(t, "posso", "pode", "devo", "deve", "deixar", "faz mal", "gasta", "maquina de lavar",
                      "maquina de cafe")))
        precise_add(&page, &clash, sys, "uptime", "uptime", "get-uptime");

    if (!changes && PRECISE_HAS(t, "oculto", "ocultos", "oculta", "ocultas", "escondidos", "escondidas",
                                "invisivel", "invisiveis") &&
        (precise_file(t) || precise_folder(t)) && precise_any(t, PRECISE_SHOW))
        precise_add(&page, &clash, sys, "ls", "ls", "get-childitem");

    /* Lines of a file: counting, its ends, sorting. */
    lines = !changes && precise_file(t);
    if (lines && precise_near(t, PRECISE_COUNT, PRECISE_LINES) &&
        !PRECISE_HAS(t, "contem", "contendo", "com a palavra", "duplicadas", "repetidas", "vazias", "unicas"))
        precise_add(&page, &clash, sys, "wc", "wc", "measure-object");
    first = lines && (precise_near(t, PRECISE_FIRST, PRECISE_LINES) || PRECISE_HAS(t, "linhas iniciais") ||
                      precise_near(t, PRECISE_START, PRECISE_FILE_OR_LOG));
    last = lines && (precise_near(t, PRECISE_LAST, PRECISE_LINES) || PRECISE_HAS(t, "linhas finais") ||
                     precise_near(t, PRECISE_END, PRECISE_FILE_OR_LOG));
    if (first) precise_add(&page, &clash, sys, "head", "head", "get-content");
    if (last) precise_add(&page, &clash, sys, "tail", "tail", "get-content");
    if (lines && (precise_near(t, PRECISE_ORDER, PRECISE_ORDERED) ||
                  (PRECISE_HAS(t, "linhas") && PRECISE_HAS(t, "ordem alfabetica"))))
        precise_add(&page, &clash, sys, "sort", "sort", "sort-object");

    if (PRECISE_HAS(t, "zip", "zipado", "zipados", "zipada") && !PRECISE_HAS(t, "tar", "gz", "tgz", "rar", "7z") &&
        (precise_any(t, PRECISE_EXTRACT) ||
         (precise_near(t, PRECISE_TAKE, PRECISE_PACKED) && /* out of the package, not the package out of a folder */
          (precise_from_zip(t) ||
           PRECISE_HAS(t, "do pacote", "de um pacote", "deste pacote", "desse pacote", "de dentro")))))
        precise_add(&page, &clash, sys, "unzip", "unzip", "expand-archive");
    if (PRECISE_HAS(t, "gz", "gzip") && !PRECISE_HAS(t, "tar", "tgz", "zip", "rar", "7z") && precise_any(t, PRECISE_EXTRACT))
        precise_add(&page, &clash, sys, "gzip", "gzip", NULL);

    /* Into the clipboard or out of it, by the preposition. Linux has no single tool. */
    if (PRECISE_HAS(t, "area de transferencia", "clipboard") &&
        !PRECISE_HAS(t, "historico", "limpar", "limpe", "esvaziar")) {
        /* "copiar o que esta na area de transferencia" reads it; "copiar X na area" writes it. */
        int held = PRECISE_HAS(t, "da area de transferencia", "do clipboard", "esta na area de transferencia",
                               "tem na area de transferencia", "ha na area de transferencia", "esta no clipboard",
                               "tem no clipboard", "ha no clipboard");
        if (!held && (PRECISE_HAS(t, "para a area de transferencia", "pra area de transferencia",
                                  "para area de transferencia", "para o clipboard", "pro clipboard") ||
                      (PRECISE_HAS(t, "na area de transferencia", "no clipboard") &&
                       PRECISE_HAS(t, "copiar", "copie", "copia", "copio"))))
            precise_add(&page, &clash, sys, NULL, "pbcopy", "set-clipboard");
        else if (held || PRECISE_HAS(t, "a area de transferencia para", "colar", "cole"))
            precise_add(&page, &clash, sys, NULL, "pbpaste", "get-clipboard");
        else if (PRECISE_HAS(t, "copiar", "copie", "copia", "copio", "colocar", "coloco", "coloque", "mandar", "mande", "enviar", "jogar"))
            precise_add(&page, &clash, sys, NULL, "pbcopy", "set-clipboard");
    }

    if (precise_near(t, PRECISE_RENAME, PRECISE_NAMED) && !precise_other_folder(t) &&
        (sys == PRECISE_WINDOWS || !PRECISE_HAS(t, "varios", "varias", "todos", "todas", "em lote", "em massa")))
        precise_add(&page, &clash, sys, "mv", "mv", "rename-item");

    /* Processes and services; whoever holds a port is another question. */
    tech = precise_machine(t) || PRECISE_HAS(t, "pid", "cpu", "ram", "memoria", "rodando", "em execucao", "ativos",
                                             "systemd", "daemon", "terminal", "segundo plano", "travado");
    if (!precise_other_process(t) && !PRECISE_HAS(t, "porta", "portas")) {
        if (precise_near(t, PRECISE_KILL, PRECISE_PROCESS)) {
            /* Without a technical word, only the bare request: "matar o processo de luto" is a figure of speech. */
            if (tech || PRECISE_HAS(t, "kill", "sinal", "comando", "pelo nome", "pelo numero") ||
                (PRECISE_HAS(t, "matar", "mate", "mato") && precise_ends(t, PRECISE_PROCESS) &&
                 !PRECISE_HAS(t, "reuniao", "burocracia", "equipe", "empresa", "projeto", "chefe")))
                precise_add(&page, &clash, sys, "kill", "kill", "stop-process");
        } else if (!changes && (precise_near(t, PRECISE_SHOW, PRECISE_PROCESS) ||
                                (tech && PRECISE_HAS(t, "quais processos", "que processos", "qual processo"))))
            precise_add(&page, &clash, sys, "ps", "ps", "get-process");
    }
    if (tech && !PRECISE_HAS(t, "streaming", "militar", "publico", "publicos", "domestico", "prestacao")) {
        if (precise_near(t, PRECISE_RESTART, PRECISE_SERVICE))
            precise_add(&page, &clash, sys, "systemctl", "launchctl", "restart-service");
        else if (precise_near(t, PRECISE_STOP, PRECISE_SERVICE))
            precise_add(&page, &clash, sys, "systemctl", "launchctl", "stop-service");
        else if (precise_near(t, PRECISE_BEGIN, PRECISE_SERVICE))
            precise_add(&page, &clash, sys, "systemctl", "launchctl", "start-service");
        else if (!changes && (precise_near(t, PRECISE_SHOW, PRECISE_SERVICE) ||
                              (pwsh && PRECISE_HAS(t, "servico", "servicos")) ||
                              PRECISE_HAS(t, "quais servicos", "que servicos", "status do servico") ||
                              (sys == PRECISE_WINDOWS && PRECISE_HAS(t, "servico", "servicos") && precise_reads(t) &&
                               PRECISE_HAS(t, "estado", "status", "esta rodando", "esta em execucao", "esta parado"))))
            precise_add(&page, &clash, sys, "systemctl", "launchctl", "get-service");
    }

    if (!page && precise_reads(t) && PRECISE_HAS(t, "caminho") &&
        PRECISE_HAS(t, "pasta atual", "diretorio atual", "pasta corrente", "diretorio corrente", "pasta em que estou",
                    "diretorio em que estou", "pasta onde estou", "diretorio onde estou", "diretorio de trabalho atual") &&
        !PRECISE_HAS(t, "arquivo", "arquivos", "path", "variavel", "script"))
        precise_add(&page, &clash, sys, "pwd", "pwd", "get-location");
    if (!page && precise_reads(t)) {
        static const char *const block[] = {"dispositivos de bloco", "dispositivo de bloco", NULL};
        static const char *const disks[] = {"discos", NULL};
        if (precise_near(t, PRECISE_SHOW, block) || precise_near(t, PRECISE_ASK, block) ||
            (PRECISE_HAS(t, "particoes") && !precise_music(t) &&
             (precise_near(t, PRECISE_SHOW, disks) || precise_near(t, PRECISE_ASK, disks))))
            precise_add(&page, &clash, sys, "lsblk", NULL, NULL);
    }

    /* Plain listing and reading, only when nothing more specific was asked. */
    if (!page && !changes && !precise_other_folder(t) &&
        !PRECISE_HAS(t, "zip", "tar", "gz", "rar", "7z", "duplicados", "repetidos", "abertos", "contem", "contendo",
                     "git", "docker", "permissao", "permissoes", "diferenca", "diferencas", "tamanho")) {
        if (precise_near(t, PRECISE_SHOW, PRECISE_FILES) || precise_near(t, PRECISE_LIST, PRECISE_ONE_FOLDER) ||
            (precise_folder(t) && precise_near(t, PRECISE_SHOW, PRECISE_ITEMS)) ||
            (pwsh && precise_folder(t) && !PRECISE_HAS(t, "linha", "linhas") &&
             PRECISE_HAS(t, "itens", "arquivos", "conteudo da pasta", "conteudo de uma pasta", "conteudo do diretorio",
                         "conteudo de um diretorio"))) {
            if (sys == PRECISE_WINDOWS || !PRECISE_HAS(t, "maiores", "modificados", "alterados", "extensao", "mais de"))
                precise_add(&page, &clash, sys, "ls", "ls", "get-childitem");
        } else if (precise_near(t, PRECISE_READ, PRECISE_ONE_FILE) ||
                   /* "ler no PowerShell o conteudo de um arquivo" */
                   (PRECISE_HAS(t, "powershell", "power shell", "pwsh") && precise_any(t, PRECISE_READ) &&
                    PRECISE_HAS(t, "conteudo do arquivo", "conteudo de um arquivo", "conteudo de arquivo",
                                "conteudo de arquivos", "conteudo dos arquivos")))
            precise_add(&page, &clash, sys, "cat", "cat", "get-content");
    }
    return clash ? NULL : page;
}

/* Whether the message is about a computer task, so a lexical search is worth
 * trying: a word with only a technical sense, or an ordinary object ("pasta",
 * "disco", "tabela") together with something done to it. */
static int precise_task_context(const char *message) {
    char t[FOLD_MAX];
    int object, action;

    if (!message || !*message) return 0;
    text_fold_tail(message, t, sizeof t);

    if (precise_says_linux(t) || precise_says_windows(t) ||
        PRECISE_HAS(t, "macos", "osx", "msdos", "ms-dos", "freebsd", "openbsd", "bash", "zsh", "shell", "prompt de comando",
                    "linha de comando", "kernel", "cpu", "ram", "swap", "ssh", "scp", "rsync", "sudo", "systemd",
                    "systemctl", "daemon", "cron", "crontab", "docker", "container", "kubernetes", "kubectl", "git",
                    "commit", "sql", "postgres", "postgresql", "mysql", "sqlite", "dns", "tcp", "udp", "http", "https",
                    "endereco ip", "localhost", "firewall", "regex", "uptime", "clipboard", "area de transferencia",
                    "variavel de ambiente", "variaveis de ambiente", "npm", "pip", "apt", "brew", "winget", "ffmpeg",
                    "curl", "grep", "awk", "sed", "chmod", "chown", "zip", "tar", "sha256", "md5", "symlink",
                    "link simbolico", "sistema operacional", "sistema de arquivos"))
        return 1;

    object = PRECISE_HAS(t, "arquivo", "arquivos", "ficheiro", "ficheiros", "diretorio", "diretorios", "log", "logs",
                         "script", "scripts", "banco de dados", "particao", "hd", "ssd", "txt", "csv", "json", "xml",
                         "pdf", "mp4", "mp3", "jpg", "png", "pacote", "pacotes", "documento de texto") ||
             precise_folder(t) ||
             (PRECISE_HAS(t, "disco", "discos") && !precise_music(t)) ||
             (PRECISE_HAS(t, "memoria") && precise_machine(t) && !precise_remembering(t)) ||
             (PRECISE_HAS(t, "processo", "processos") && precise_machine(t) && !precise_other_process(t)) ||
             (PRECISE_HAS(t, "servico", "servicos", "porta", "portas", "rede", "usuario", "usuarios", "computador",
                          "servidor", "notebook", "maquina virtual") &&
              precise_machine(t) && !PRECISE_HAS(t, "rede social", "redes sociais")) ||
             (PRECISE_HAS(t, "terminal", "comando", "comandos") &&
              !PRECISE_HAS(t, "rodoviario", "onibus", "aeroporto", "doente", "doenca", "equipe", "no comando"));
    if (!object) return 0;

    action = precise_any(t, PRECISE_CREATE) || precise_any(t, PRECISE_DROP) || precise_any(t, PRECISE_SHOW) ||
             precise_any(t, PRECISE_READ) || precise_any(t, PRECISE_COUNT) || precise_any(t, PRECISE_ORDER) ||
             precise_any(t, PRECISE_EXTRACT) || precise_any(t, PRECISE_RENAME) || precise_any(t, PRECISE_KILL) ||
             precise_any(t, PRECISE_BEGIN) || precise_any(t, PRECISE_RESTART) || precise_changes(t) ||
             PRECISE_HAS(t, "procurar", "procure", "buscar", "busque", "encontrar", "encontre", "achar", "localizar",
                         "comparar", "compare", "compactar", "compacte", "comprimir", "converter", "converta", "juntar",
                         "dividir", "baixar", "baixe", "enviar", "transferir", "sincronizar", "executar", "execute",
                         "rodar", "rode", "agendar", "monitorar", "acompanhar", "verificar", "verifique", "descobrir",
                         "testar", "montar", "desmontar", "desligar", "conectar", "configurar", "permissao",
                         "permissoes", "tamanho", "espaco", "livre", "disponivel", "ocupa", "cheio", "versao", "qual comando",
                         "que comando");
    return action;
}

#undef PRECISE_HAS
#undef PRECISE_GAP
