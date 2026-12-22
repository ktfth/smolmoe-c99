#include "risco.h"
#include "cmdcheck.h"
#include "regex.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the change list, carried in the binary ---------------------------------- */

typedef struct Linha {
    const char *categoria, *padrao;
} Linha;

static const Linha LISTA[] = {
#include "risco_lista.inc"
};

/* ---- the table of programs that only read --------------------------------- */

#define L(...) ((const char *const[]){__VA_ARGS__, NULL})

enum {
    SEM_SUB = 1u,   /* with `subs`: no subcommand at all is fine too (bare systemctl lists units) */
    SO_OPCOES = 2u, /* every argument is an option (hostname -I, but not hostname novo-nome) */
    SO_MAIS = 4u    /* every argument that is not an option starts with '+' (date +%F, not date 0101...) */
};

typedef struct Leitor {
    const char *nome;
    const char *const *subs;   /* the first argument that is not an option must be one of these; NULL: any */
    const char *const *veta;   /* no argument may be one of these ("x*": starting with x) */
    const char *const *opcoes; /* every option must be one of these; NULL: any */
    const char *const *exige;  /* some argument must be one of these; NULL: none needed */
    unsigned flags;
    const char *curtas;        /* letters no short option may carry, alone or grouped (sort -ro: "o") */
    int max_pos;               /* at most max_pos - 1 arguments that are not options; 0: any number */
    const char *const *grupos; /* subcommands that take a verb (ip addr, docker system)... */
    const char *const *verbos; /* ...which, when there is one, must be one of these */
    const char *const *antes;  /* options allowed before the subcommand; NULL: ANTES_DO_SUB */
} Leitor;

/* Options that may come before the subcommand: none of them takes a value, so the next word is still the
 * subcommand (git -C dir would make "dir" look like one). */
static const char *const ANTES_DO_SUB[] = {"--no-pager", "--quiet", "--user", "--system", "--all", "--full",
                                           "--no-legend", "--plain", "--verbose", "--failed", "--help", "--version",
                                           NULL};
static const char *const VERBOS_DE_LISTA[] = {"show", "list", "ls", "lst", "sh", "s", "get", "df", "info", "ps",
                                              "logs", "config", "inspect", "history", "top", "port", "stats",
                                              "images", "version", "events", "summary", "userinstalled", NULL};

#define SIMPLES(n) {.nome = n}

static const Leitor LEITORES[] = {
    /* files, text and the shell's own state (cd, exit and set only touch the shell that runs the line) */
    SIMPLES("ls"), SIMPLES("dir"), SIMPLES("cat"), SIMPLES("type"), SIMPLES("head"), SIMPLES("tail"),
    SIMPLES("more"), SIMPLES("wc"), SIMPLES("cut"), SIMPLES("tr"),
    SIMPLES("column"), SIMPLES("nl"), SIMPLES("echo"), SIMPLES("printf"), SIMPLES("pwd"), SIMPLES("file"),
    SIMPLES("stat"), SIMPLES("basename"), SIMPLES("dirname"), SIMPLES("realpath"), SIMPLES("readlink"),
    SIMPLES("md5sum"), SIMPLES("sha1sum"), SIMPLES("sha256sum"), SIMPLES("sha512sum"), SIMPLES("cmp"),
    SIMPLES("diff"), SIMPLES("test"), SIMPLES("true"), SIMPLES("false"), SIMPLES("grep"), SIMPLES("egrep"),
    SIMPLES("fgrep"), SIMPLES("zgrep"), SIMPLES("zcat"), SIMPLES("jq"),
    SIMPLES("od"), SIMPLES("hexdump"), SIMPLES("strings"), SIMPLES("findstr"),
    SIMPLES("where"), SIMPLES("which"), SIMPLES("whereis"), SIMPLES("help"),
    {.nome = "uniq", .max_pos = 2},
    {.nome = "xxd", .veta = L("-r", "-revert"), .max_pos = 2},
    {.nome = "tree", .veta = L("-o*")},
    {.nome = "less", .veta = L("-o*", "-O*", "--log-file*", "--LOG-FILE*", "+*", "-k*", "--lesskey*")},
    {.nome = "man", .veta = L("-P*", "--pager*", "-H*", "--html*")},
    {.nome = "info", .veta = L("-o*", "--output*", "--dribble*")},
    {.nome = "rg", .veta = L("--pre*")},
    SIMPLES("history"), SIMPLES("cd"), SIMPLES("chdir"), SIMPLES("pushd"), SIMPLES("popd"), SIMPLES("exit"),
    SIMPLES("cls"), SIMPLES("clear"), SIMPLES("printenv"), SIMPLES("env"), SIMPLES("set"), SIMPLES("export"),
    SIMPLES("unset"), SIMPLES("locale"), SIMPLES("lsattr"),
    {.nome = "sort", .veta = L("-o*", "--output*", "--out*", "--compress-program*", "/o", "/output"), .curtas = "o"},
    {.nome = "find", .veta = L("-delete", "-exec*", "-ok*", "-fprint*", "-fls")},
    /* the machine and its processes */
    SIMPLES("whoami"), SIMPLES("id"), SIMPLES("groups"), SIMPLES("uname"), SIMPLES("uptime"), SIMPLES("free"),
    SIMPLES("df"), SIMPLES("du"), SIMPLES("lsblk"), SIMPLES("blkid"), SIMPLES("lscpu"), SIMPLES("lsusb"),
    SIMPLES("lspci"), SIMPLES("lsmod"), SIMPLES("lsof"), SIMPLES("ps"), SIMPLES("pgrep"), SIMPLES("pstree"),
    SIMPLES("w"), SIMPLES("who"), SIMPLES("last"), SIMPLES("lastlog"), SIMPLES("vmstat"), SIMPLES("iostat"),
    SIMPLES("mpstat"), SIMPLES("top"), SIMPLES("htop"), SIMPLES("nproc"), SIMPLES("arch"), SIMPLES("sensors"),
    SIMPLES("getent"), SIMPLES("findmnt"), SIMPLES("systeminfo"), SIMPLES("tasklist"), SIMPLES("ver"),
    SIMPLES("vol"), SIMPLES("getmac"), SIMPLES("driverquery"), SIMPLES("sw_vers"),
    {.nome = "ifconfig", .max_pos = 2, .veta =
     L("up", "down", "add", "del", "delete", "mtu", "netmask", "broadcast", "promisc", "-promisc", "arp", "-arp", "hw",
       "alias", "-alias", "inet", "inet6", "ether", "lladdr", "metric", "txqueuelen", "create", "destroy")},
    {.nome = "hostname", .veta = L("-F*", "--file*", "-b", "--boot"), .flags = SO_OPCOES, .curtas = "Fb"},
    {.nome = "mount", .veta = L("-a", "--all"), .flags = SO_OPCOES, .curtas = "a"},
    {.nome = "date", .veta = L("-s*", "--set*"), .flags = SO_MAIS, .curtas = "s"},
    {.nome = "dmesg", .veta = L("-c", "-C", "--clear", "-D", "-E", "-n*", "--console*", "--read-clear"),
     .curtas = "cCDEn"},
    {.nome = "journalctl",
     .veta = L("--vacuum*", "--rotate", "--flush", "--sync", "--relinquish-var", "--smart-relinquish-var", "--setup-keys",
       "--update-catalog")},
    {.nome = "systemctl",
     .subs = L("status", "is-active", "is-enabled", "is-failed", "is-system-running", "list-units", "list-unit-files",
       "list-timers", "list-sockets", "list-dependencies", "list-jobs", "show", "cat", "get-default", "help"), .flags = SEM_SUB},
    {.nome = "hostnamectl", .subs = L("status"), .flags = SEM_SUB},
    {.nome = "timedatectl", .subs = L("status", "show", "list-timezones", "timesync-status"), .flags = SEM_SUB},
    {.nome = "smartctl",
     .veta = L("-s*", "-t*", "-X", "--smart*", "--test*", "--abort", "-o*", "-S*", "--set*", "--offlineauto*", "--saveauto*")},
    {.nome = "chkdsk", .veta = L("/f", "/r", "/x", "/b", "/l*", "/spotfix", "/offlinescanandfix", "/scan", "/forceofflinefix")},
    {.nome = "sfc", .opcoes = L("/verifyonly", "/verifyfile*", "/?"), .flags = SO_OPCOES},
    {.nome = "dism",
     .veta = L("/restorehealth", "/startcomponentcleanup*", "/resetbase", "/remove-*", "/add-*", "/enable-*", "/disable-*",
       "/apply-*", "/set-*", "/cleanup-mountpoints", "/cleanup-wim", "/commit-*", "/mount-*", "/unmount-*",
       "/spsuperseded", "/revert*", "/import-*", "/export-*", "/capture-*", "/append-*", "/delete-*", "/split-*",
       "/optimize-*")},
    {.nome = "vssadmin", .subs = L("list")},
    {.nome = "wevtutil", .subs = L("el", "enum-logs", "gl", "get-log", "qe", "query-events", "gp", "get-publisher", "ep",
                   "enum-publishers", "gli", "get-log-info")},
    {.nome = "powercfg",
     .opcoes = L("/l", "/list", "/q*", "/query*", "/a", "/availablesleepstates", "/getactivescheme", "/devicequery*",
       "/lastwake", "/requests", "/waketimers", "/?"), .flags = SO_OPCOES},
    {.nome = "sc", .subs = L("query", "queryex", "qc", "qdescription", "qfailure", "qfailureflags", "qtriggerinfo",
             "qpreferrednode", "qmanagedaccount", "qprotection", "quserservice", "getdisplayname", "getkeyname",
             "enumdepend", "sdshow", "qprivs", "qsidtype", "showsid")},
    {.nome = "reg", .subs = L("query", "compare")},
    {.nome = "wmic", .veta = L("call", "delete", "set", "create", "/node*", "/output*", "/append*", "/record*", "/format*"), .exige = L("get", "list")},
    {.nome = "netsh",
     .veta = L("set", "add", "delete", "reset", "install", "uninstall", "import", "exec", "flush", "connect", "disconnect",
       "start", "stop", "dump", "export", "-f", "-r"), .exige = L("show")},
    /* the network */
    SIMPLES("ss"), SIMPLES("netstat"), SIMPLES("ping"), SIMPLES("traceroute"), SIMPLES("tracepath"),
    SIMPLES("tracert"), SIMPLES("pathping"), SIMPLES("nslookup"), SIMPLES("dig"), SIMPLES("host"),
    {.nome = "ip",
     .subs = L("addr", "a", "address", "route", "r", "ro", "link", "l", "neigh", "n", "neighbour", "rule", "ru",
               "maddr", "m"),
     .veta = L("add", "del", "delete", "change", "replace", "set", "flush", "append", "prepend", "restore", "-batch",
               "-b", "-force", "-n*", "-netns*"),
     .flags = SEM_SUB,
     .grupos = L("addr", "a", "address", "route", "r", "ro", "link", "l", "neigh", "n", "neighbour", "rule", "ru",
                 "maddr", "m"),
     .verbos = L("show", "list", "ls", "lst", "sh", "s", "get"),
     .antes = L("-br", "-brief", "-4", "-6", "-s", "-stats", "-d", "-details", "-c", "-color*", "-j", "-json", "-p",
                "-pretty", "-h", "-human", "-o", "-oneline", "-t", "-timestamp")},
    {.nome = "ipconfig",
     .veta = L("/release*", "/renew*", "/flushdns", "/registerdns", "/setclassid*", "-release*", "-renew*", "-flushdns",
       "-registerdns")},
    {.nome = "route", .subs = L("print"), .veta = L("add", "delete", "change", "del", "flush", "-f"), .flags = SEM_SUB},
    {.nome = "arp", .veta = L("-d", "-s", "/d", "/s")},
    /* packages, containers and services: only the subcommands that list or show */
    {.nome = "apt", .subs = L("list", "show", "policy", "search", "depends", "rdepends", "changelog", "showsrc")},
    {.nome = "apt-cache", .veta = L("gencaches")},
    SIMPLES("dpkg-query"),
    {.nome = "dpkg",
     .opcoes = L("-l", "-L", "-s", "-S", "-p", "-c", "-I", "--list", "--listfiles", "--status", "--search",
                 "--print-avail", "--contents", "--info", "--get-selections", "--print-architecture",
                 "--print-foreign-architectures", "--version", "--help", "-C", "--audit", "--compare-versions",
                 "--no-pager")},
    {.nome = "rpm", .opcoes = L("-q*", "--query*", "-V*", "--verify*", "--version", "--help", "--last", "--info", "-i",
                                "-l", "--list", "-f", "--file", "-a", "--all", "--changelog", "--requires", "-R",
                                "--provides")},
    {.nome = "dnf",
     .subs = L("list", "info", "search", "check-update", "repolist", "history", "provides", "repoquery", "deplist",
               "updateinfo"),
     .grupos = L("history"), .verbos = L("list", "info", "summary", "userinstalled")},
    {.nome = "yum",
     .subs = L("list", "info", "search", "check-update", "repolist", "history", "provides", "deplist", "updateinfo"),
     .grupos = L("history"), .verbos = L("list", "info", "summary", "userinstalled")},
    {.nome = "pacman", .opcoes = L("-Q*", "-Ss*", "-Si*", "-Sl*", "-Sg*", "-h", "--help", "-V", "--version")},
    {.nome = "winget", .subs = L("list", "search", "show")},
    {.nome = "choco", .subs = L("list", "search", "info", "outdated", "find")},
    {.nome = "brew", .subs = L("list", "ls", "info", "search", "outdated", "doctor", "config", "deps", "leaves")},
    {.nome = "snap", .subs = L("list", "info", "find", "services", "version", "changes")},
    {.nome = "flatpak", .subs = L("list", "info", "search", "remotes", "history")},
    {.nome = "pip", .subs = L("list", "show", "freeze", "check")},
    {.nome = "pip3", .subs = L("list", "show", "freeze", "check")},
    {.nome = "git", .subs = L("status", "log", "diff", "show", "blame", "describe", "rev-parse", "ls-files", "shortlog"),
     .veta = L("--output*", "--ext-diff", "-c")},
    {.nome = "docker",
     .subs = L("ps", "logs", "inspect", "images", "stats", "info", "version", "top", "port", "history", "events", "system",
       "compose", "volume", "network", "image", "container"),
     .veta = L("prune", "rm", "rmi", "down", "stop", "kill", "restart", "start", "up", "run", "exec", "create", "pull", "push",
       "build", "cp", "update", "pause", "unpause", "rename", "commit", "tag", "load", "import", "save", "connect",
       "disconnect", "attach", "remove", "export", "-H*", "--host*", "--context*", "-c"), .grupos = L("system", "compose", "volume", "network", "image", "container"),
     .verbos = VERBOS_DE_LISTA},
    {.nome = "podman",
     .subs = L("ps", "logs", "inspect", "images", "stats", "info", "version", "top", "port", "history", "events", "system",
       "volume", "network", "image", "container"),
     .veta = L("prune", "rm", "rmi", "stop", "kill", "restart", "start", "run", "exec", "create", "pull", "push", "build",
       "cp", "update", "pause", "unpause", "rename", "commit", "tag", "load", "import", "save", "connect",
       "disconnect", "attach", "remove", "export", "reset", "migrate", "renumber", "--remote", "-r", "--url*",
       "--connection*"), .grupos = L("system", "volume", "network", "image", "container"), .verbos = VERBOS_DE_LISTA},
    {.nome = "docker-compose", .subs = L("ps", "logs", "config", "images", "top", "version")},
    {.nome = "kubectl", .subs = L("get", "describe", "logs", "top", "version", "explain", "api-resources", "api-versions",
                  "cluster-info"),
     .veta = L("dump", "--output-directory*")},
    {.nome = "nginx", .opcoes = L("-t", "-T", "-v", "-V"), .flags = SO_OPCOES},
    {.nome = "sshd", .opcoes = L("-t", "-T"), .flags = SO_OPCOES},
    {.nome = "apachectl", .subs = L("configtest", "status", "fullstatus"), .opcoes = L("-t", "-v", "-V", "-S", "-M", "-l", "-L"),
     .flags = SEM_SUB},
    /* PowerShell's aliases for cmdlets that only read */
    SIMPLES("gci"), SIMPLES("gc"), SIMPLES("gi"), SIMPLES("gp"), SIMPLES("gps"), SIMPLES("gsv"), SIMPLES("sls"),
    SIMPLES("select"), SIMPLES("ft"), SIMPLES("fl"), SIMPLES("fw"), SIMPLES("measure"), SIMPLES("gm"),
    SIMPLES("gcm"), SIMPLES("gal"), SIMPLES("gv"), SIMPLES("gl"), SIMPLES("sl"), SIMPLES("h"), SIMPLES("ghy"),
    SIMPLES("?"), SIMPLES("%"), SIMPLES("foreach"), SIMPLES("write"), SIMPLES("gdr"), SIMPLES("gjb"),
    SIMPLES("compare"), SIMPLES("gwmi"), SIMPLES("gcim"),
};

/* Programs and aliases that change the system whatever their arguments. */
static const char *const MUDAM[] = {
    "rm", "rmdir", "del", "erase", "rd", "ri", "mv", "move", "mi", "ren", "rename", "rni", "cp", "copy", "cpi",
    "xcopy", "robocopy", "mkdir", "md", "ni", "touch", "chmod", "chown", "chgrp", "chattr", "ln", "kill", "killall",
    "pkill", "taskkill", "spps", "spsv", "sasv", "tee", "truncate", "install", "rsync", "useradd", "userdel",
    "usermod", "passwd", "chpasswd", "groupadd", "groupdel", "crontab", "umount", "swapoff", "swapon", "sysctl",
    "modprobe", "rmmod", "insmod", "update-grub", "grub-install", "schtasks", "attrib", "icacls", "takeown", "cacls",
    "setx", "defrag", "cleanmgr", "msiexec", "wusa", "clc", "cli", "clv", "sv", "si", "sp", "ac", "nal", "sal",
    NULL};

/* Running somewhere else: what it does there is not decided here. */
static const char *const REMOTOS[] = {"ssh", "scp", "sftp", "mosh", "telnet", "rsh", "psexec", "psexec64", "winrs",
                                      "invoke-command", "icm", "enter-pssession", "etsn", "new-pssession", "nsn",
                                      NULL};

/* PowerShell verbs. Approved verbs not in either list are desconhecido. */
static const char *const VERBOS_LEEM[] = {"get", "test", "measure", "select", "where", "sort", "group", "format",
                                          "find", "search", "show", "resolve", "compare", "convertto", "convertfrom",
                                          "foreach", "join", "split", "read", NULL};
static const char *const VERBOS_MUDAM[] = {
    "set", "remove", "stop", "restart", "start", "new", "clear", "install", "uninstall", "disable", "enable", "add",
    "move", "rename", "copy", "update", "register", "unregister", "suspend", "resume", "reset", "initialize",
    "mount", "dismount", "repair", "unblock", "block", "grant", "revoke", "publish", "unpublish", "save", "export",
    "out", "tee", "lock", "unlock", "protect", "unprotect", "optimize", "sync", "send", "submit", "approve", "deny",
    "expand", "compress", "edit", "merge", "deploy", "undo", "redo", "write", "push", "pop", "restore", "backup",
    "limit", "checkpoint", "complete", "close", "disconnect", "connect", NULL};
/* Cmdlets whose verb changes but that only touch the session or the screen. */
static const char *const CMDLETS_LEEM[] = {
    "set-location", "push-location", "pop-location", "start-sleep", "write-output", "write-host", "write-verbose",
    "write-information", "write-warning", "write-error", "write-debug", "write-progress", "out-host", "out-string",
    "out-null", "out-default", "out-gridview", "set-strictmode", NULL};
/* Methods that only compute a value ("x".Trim(), [math]::Round(1.5)). */
static const char *const METODOS_LEEM[] = {
    "tostring", "trim", "trimstart", "trimend", "split", "replace", "substring", "toupper", "tolower", "contains",
    "startswith", "endswith", "gettype", "equals", "indexof", "lastindexof", "padleft", "padright", "round",
    "floor", "ceiling", "abs", "max", "min", "pow", "sqrt", "format", "join", "now", "parse", "tryparse",
    "getenvironmentvariable", "exists", "getfilename", "getextension", "getdirectoryname", "combine",
    "getfullpath", "toint32", "toint64", "todouble", "tobase64string", "frombase64string", "getbytes",
    "getstring", "count", "sum", "average", "getvalue", "getnetworkinterfaces",
    "getipproperties", "getcurrent", "getprocesses", "getprocessbyid", "getlogicaldrives", "getdrives", NULL};
/* PowerShell keywords: the statement after them is classified on its own. */
static const char *const PALAVRAS_PS[] = {"if", "else", "elseif", "foreach", "for", "while", "do", "until",
                                          "switch", "return", "param", "function", "filter", "try", "catch",
                                          "finally", "begin", "process", "end", "break", "continue", "in", NULL};
/* Those after which the words are not a command (a condition, a name, a type). */
static const char *const PALAVRAS_PS_SEM_COMANDO[] = {"if", "elseif", "foreach", "for", "while", "until", "switch",
                                                      "param", "function", "filter", "catch", "in", NULL};
/* POSIX keywords that introduce a command (the next word is its name). */
static const char *const PALAVRAS_SH[] = {"if", "then", "else", "elif", "fi", "do", "done", "while", "until", "!",
                                          "time", NULL};
/* POSIX keywords after which the words are a list, not a command. */
static const char *const LISTAS_SH[] = {"for", "case", "select", "esac", "function", NULL};

/* ---- small helpers ----------------------------------------------------------- */

static char minuscula(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

static int igual(const char *a, const char *b) {
    for (; *a && *b; ++a, ++b)
        if (minuscula(*a) != minuscula(*b)) return 0;
    return !*a && !*b;
}

/* `w` against a pattern of the tables: exact, or the start of w when the pattern ends in '*'. Case ignored. */
static int casa(const char *w, const char *padrao) {
    size_t n = strlen(padrao), i;
    if (!n || padrao[n - 1] != '*') return igual(w, padrao);
    for (i = 0; i + 1 < n; ++i)
        if (minuscula(w[i]) != minuscula(padrao[i])) return 0;
    return 1;
}

static int em(const char *w, const char *const *lista) {
    if (!lista) return 0;
    for (; *lista; ++lista)
        if (casa(w, *lista)) return 1;
    return 0;
}

static void subir(RiscoAchado *out, Risco r, const char *fmt, ...) {
    va_list ap;
    if (r < out->risco || (r == out->risco && out->motivo[0])) return;
    out->risco = r;
    va_start(ap, fmt);
    vsnprintf(out->motivo, sizeof(out->motivo), fmt, ap);
    va_end(ap);
}

/* A word for a reason: at most 60 bytes, control bytes as '?'. */
static const char *mostrar(const char *w, char *buf, size_t cap) {
    size_t i, n = strlen(w);
    if (n > 60) n = 60;
    if (n >= cap) n = cap - 1;
    for (i = 0; i < n; ++i) buf[i] = (unsigned char)w[i] < 0x20 || w[i] == 0x7f ? '?' : w[i];
    buf[n] = 0;
    return buf;
}

const char *risco_nome(Risco r) {
    switch (r) {
    case RISCO_LEITURA: return "só lê";
    case RISCO_MUDA: return "muda o sistema";
    case RISCO_DESTROI: return "pode destruir dados";
    default: return "desconhecido";
    }
}

/* ---- splitting the line into commands ------------------------------------------ */

#define SEG_BYTES 2048
#define PALAVRA_MAX 256
#define PROFUNDIDADE 12
#define PALAVRAS_MAX 64

/* Marks of a word, from the reader: it began with a quote; a quote began right after its first '='. */
enum { M_ASPAS = 1u, M_ASPAS_IGUAL = 2u };

typedef struct Segmento {
    char buf[SEG_BYTES]; /* the words, each ending in NUL */
    size_t len;
    int n;
    unsigned char marcas[PALAVRAS_MAX];
    int chamada;        /* PowerShell: after the call operator & (the first word is a command even quoted) */
    int cortado;        /* a word or the words did not fit */
    int grupo_primeiro; /* a group came before any word: PowerShell's (a + b) / c is an expression */
    int tabela;         /* PowerShell: inside @{ }, where "Nome = valor" is an entry, not a program called Nome */
} Segmento;

typedef struct Leitura {
    ShellKind kind;
    RiscoAchado *out;
    Segmento pilha[PROFUNDIDADE];
    int topo;
    char palavra[PALAVRA_MAX];
    size_t pl;
    int em_palavra, aspas_inicio, aspas_igual, palavra_cortada;
} Leitura;

static void classificar_segmento(Leitura *l, Segmento *s);

static void fim_palavra(Leitura *l) {
    Segmento *s = &l->pilha[l->topo];
    if (!l->em_palavra) return;
    if (l->palavra_cortada || s->len + l->pl + 1 > SEG_BYTES) s->cortado = 1;
    else {
        if (s->n < PALAVRAS_MAX)
            s->marcas[s->n] = (unsigned char)((l->aspas_inicio ? M_ASPAS : 0u) | (l->aspas_igual ? M_ASPAS_IGUAL : 0u));
        memcpy(s->buf + s->len, l->palavra, l->pl);
        s->len += l->pl;
        s->buf[s->len++] = 0;
        ++s->n;
    }
    l->pl = 0;
    l->em_palavra = l->aspas_inicio = l->aspas_igual = l->palavra_cortada = 0;
}

static void letra(Leitura *l, char c) {
    l->em_palavra = 1;
    if (l->pl + 1 >= PALAVRA_MAX) l->palavra_cortada = 1;
    else l->palavra[l->pl++] = c;
}

static void abre_palavra(Leitura *l, int aspas) {
    if (!l->em_palavra) l->aspas_inicio = aspas;
    else if (aspas && l->pl && l->palavra[l->pl - 1] == '=' && !memchr(l->palavra, '=', l->pl - 1))
        l->aspas_igual = 1; /* n='Total(GB)': the value is a string, not a command */
    l->em_palavra = 1;
}

static void sem_fim(Leitura *l, size_t i, size_t n, const char *o_que) {
    if (i >= n) subir(l->out, RISCO_DESCONHECIDO, "%s sem fechar: não dá para saber onde o comando termina", o_que);
}

static void fim_segmento(Leitura *l, int chamada) {
    Segmento *s = &l->pilha[l->topo];
    fim_palavra(l);
    int tabela = s->tabela;
    if (s->n || s->cortado) classificar_segmento(l, s);
    memset(s, 0, sizeof(*s));
    s->chamada = chamada;
    s->tabela = tabela; /* the entries of one table are separated by ";" */
}

static void abre_grupo(Leitura *l) {
    fim_palavra(l);
    if (l->topo + 1 >= PROFUNDIDADE) {
        subir(l->out, RISCO_DESCONHECIDO, "parênteses ou chaves demais para conferir");
        return;
    }
    ++l->topo;
    memset(&l->pilha[l->topo], 0, sizeof(Segmento));
}

static void fecha_grupo(Leitura *l) {
    fim_segmento(l, 0);
    if (l->topo > 0) --l->topo;
    if (!l->pilha[l->topo].n) l->pilha[l->topo].grupo_primeiro = 1;
}

/* PowerShell, at "(" right after a word: a method call when the word names one (x.Delete(), [IO.File]::Delete()).
 * Only the methods that compute a value pass. */
static void metodo(Leitura *l) {
    size_t i = l->pl;
    char nome[PALAVRA_MAX], mostra[80];
    if (!l->em_palavra || !l->pl) return;
    /* x.(...), [IO.File]::('Delete'), [IO.File]::$m(...): the method's name is computed */
    if (l->palavra[l->pl - 1] == '.' || l->palavra[l->pl - 1] == ':') {
        subir(l->out, RISCO_DESCONHECIDO, "chama um método cujo nome é calculado ao rodar");
        return;
    }
    while (i > 0 && (l->palavra[i - 1] == '_' || (l->palavra[i - 1] >= 'a' && l->palavra[i - 1] <= 'z') ||
                     (l->palavra[i - 1] >= 'A' && l->palavra[i - 1] <= 'Z') ||
                     (l->palavra[i - 1] >= '0' && l->palavra[i - 1] <= '9')))
        --i;
    if (i >= 2 && i < l->pl && l->palavra[i - 1] == '$' && (l->palavra[i - 2] == '.' || l->palavra[i - 2] == ':')) {
        subir(l->out, RISCO_DESCONHECIDO, "chama um método cujo nome está numa variável");
        return;
    }
    if (i == 0 || i == l->pl || (l->palavra[i - 1] != '.' && l->palavra[i - 1] != ':')) return;
    memcpy(nome, l->palavra + i, l->pl - i);
    nome[l->pl - i] = 0;
    if (!em(nome, METODOS_LEEM))
        subir(l->out, RISCO_DESCONHECIDO, "chama o método %s, que não está entre os que só calculam um valor",
              mostrar(nome, mostra, sizeof(mostra)));
}

static int nulo(const char *alvo) {
    return igual(alvo, "/dev/null") || igual(alvo, "$null") || igual(alvo, "nul") || igual(alvo, "nul:") ||
           igual(alvo, "/dev/stdout") || igual(alvo, "/dev/stderr");
}

/* At a '>' or '<' outside quotes (s[i]): reads the target and returns the index after it. */
static size_t redirecao(Leitura *l, const char *s, size_t n, size_t i) {
    char alvo[PALAVRA_MAX], mostra[80];
    size_t a = 0;
    int escreve = s[i] == '>';
    /* A descriptor number right before ("2>", PowerShell's "*>") is part of the redirection, not a word. */
    if (l->em_palavra && !l->aspas_inicio) {
        size_t k;
        int numero = l->pl > 0;
        for (k = 0; k < l->pl; ++k)
            if (!((l->palavra[k] >= '0' && l->palavra[k] <= '9') || l->palavra[k] == '*')) numero = 0;
        if (numero) l->pl = 0, l->em_palavra = 0;
    }
    fim_palavra(l);
    if (!escreve && l->kind == SHELL_POSIX && i + 1 < n && s[i + 1] == '(') {
        subir(l->out, RISCO_DESCONHECIDO, "usa <(...): o comando monta outro comando");
        return i + 1;
    }
    if (!escreve && l->kind == SHELL_POSIX && i + 1 < n && s[i + 1] == '<')
        subir(l->out, RISCO_DESCONHECIDO, "usa um here-doc (<<): o texto dele não é conferido");
    ++i;
    if (i < n && (s[i] == '>' || s[i] == '|' || (!escreve && s[i] == '<'))) ++i;
    /* 2>&1, >&2, >&-: another descriptor; >&arquivo (POSIX) writes the file */
    if (i + 1 < n && s[i] == '&' && ((s[i + 1] >= '0' && s[i + 1] <= '9') || s[i + 1] == '-')) {
        ++i;
        while (i < n && ((s[i] >= '0' && s[i] <= '9') || s[i] == '-')) ++i;
        return i;
    }
    if (i < n && s[i] == '&') ++i;
    if (escreve && l->kind == SHELL_POSIX && i < n && s[i] == '(') {
        subir(l->out, RISCO_DESCONHECIDO, "usa >(...): o comando monta outro comando");
        return i;
    }
    while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
    while (i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != ';' && s[i] != '|' && s[i] != '&' &&
           s[i] != ')' && s[i] != '>' && s[i] != '<') {
        if (s[i] != '"' && s[i] != '\'' && a + 1 < sizeof(alvo)) alvo[a++] = s[i];
        ++i;
    }
    alvo[a] = 0;
    if (escreve && !nulo(alvo))
        subir(l->out, RISCO_MUDA, "grava no arquivo %s", a ? mostrar(alvo, mostra, sizeof(mostra)) : "(sem nome)");
    return i;
}

static void ler(Leitura *l, const char *s, size_t n) {
    size_t i = 0;
    int posix = l->kind == SHELL_POSIX, ps = l->kind == SHELL_POWERSHELL, cmd = l->kind == SHELL_CMD;
    /* PowerShell reads the curly quotes (U+2018 to U+201E) as quotes, one closing another, and the long dashes
     * (U+2013 to U+2015) as "-": where a text ends would not be where it seems. */
    for (; ps && i + 2 < n; ++i)
        if ((unsigned char)s[i] == 0xe2 && (unsigned char)s[i + 1] == 0x80 && (unsigned char)s[i + 2] >= 0x93 &&
            (unsigned char)s[i + 2] <= 0x9e) {
            subir(l->out, RISCO_DESCONHECIDO, "tem aspas curvas ou travessão, que o PowerShell lê como aspas e hífen");
            break;
        }
    i = 0;
    while (i < n) {
        char c = s[i];
        if (c == '\'' && !cmd) { /* literal up to the next quote ('' inside is a quote in PowerShell) */
            abre_palavra(l, 1);
            for (++i; i < n; ++i) {
                if (s[i] == '\'') {
                    if (ps && i + 1 < n && s[i + 1] == '\'') {
                        letra(l, '\'');
                        ++i;
                        continue;
                    }
                    break;
                }
                letra(l, s[i]);
            }
            sem_fim(l, i, n, "aspas simples");
            ++i;
            continue;
        }
        if (posix && c == '$' && i + 1 < n && s[i + 1] == '\'') {
            subir(l->out, RISCO_DESCONHECIDO, "usa $'...', cujas barras mudam onde o texto termina");
            letra(l, '$');
            ++i;
            continue;
        }
        if (ps && c == '<' && i + 1 < n && s[i + 1] == '#') { /* a block comment <# ... #> */
            for (i += 2; i + 1 < n && !(s[i] == '#' && s[i + 1] == '>'); ++i) {
            }
            sem_fim(l, i + 1, n, "comentário <#");
            i += 2;
            continue;
        }
        if (c == '"') {
            abre_palavra(l, 1);
            for (++i; i < n && s[i] != '"'; ++i) {
                if ((posix && s[i] == '\\') || (ps && s[i] == '`')) {
                    if (i + 1 < n) letra(l, s[++i]);
                    continue;
                }
                if ((posix && s[i] == '`') || (!cmd && s[i] == '$' && i + 1 < n && s[i + 1] == '('))
                    subir(l->out, RISCO_DESCONHECIDO, "monta parte do comando ao rodar (%s)",
                          s[i] == '`' ? "crase" : "$(...)");
                letra(l, s[i]);
            }
            sem_fim(l, i, n, "aspas duplas");
            ++i;
            continue;
        }
        if ((posix && c == '\\') || (ps && c == '`') || (cmd && c == '^')) {
            if (i + 1 < n && s[i + 1] != '\n') letra(l, s[i + 1]);
            i += 2;
            continue;
        }
        if (posix && c == '`') {
            subir(l->out, RISCO_DESCONHECIDO, "monta parte do comando ao rodar (crase)");
            fim_segmento(l, 0);
            ++i;
            continue;
        }
        if (c == '$' && !cmd && i + 1 < n && s[i + 1] == '{') { /* ${VAR}: part of the word */
            for (; i < n && s[i] != '}'; ++i) {
                if ((s[i] == '$' && i + 1 < n && s[i + 1] == '(') || s[i] == '`')
                    subir(l->out, RISCO_DESCONHECIDO, "monta parte do comando ao rodar (dentro de ${...})");
                letra(l, s[i]);
            }
            sem_fim(l, i, n, "${");
            if (i < n) letra(l, s[i++]);
            continue;
        }
        if ((c == '$' || (ps && c == '@')) && !cmd && i + 1 < n && s[i + 1] == '(') {
            if (posix) subir(l->out, RISCO_DESCONHECIDO, "monta parte do comando ao rodar ($(...))");
            abre_grupo(l);
            i += 2;
            continue;
        }
        if (c == '#' && !cmd && !l->em_palavra) { /* a comment, to the end of the line */
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '>' || c == '<') {
            i = redirecao(l, s, n, i);
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            fim_palavra(l);
            ++i;
            continue;
        }
        if (c == '\n' || c == ';' || c == '|' || c == '&') {
            fim_segmento(l, ps && c == '&');
            ++i;
            continue;
        }
        if (c == '{' && i + 1 < n && s[i + 1] == '}') { /* find's {} is a word, not a group */
            letra(l, '{');
            letra(l, '}');
            i += 2;
            continue;
        }
        if (c == '(' || c == '{') {
            /* @{...} or [tipo]@{...}; anything else before "@" is an argument and a script block */
            int tabela = ps && c == '{' && l->em_palavra && !l->aspas_inicio && l->pl && l->palavra[l->pl - 1] == '@' &&
                         (l->pl == 1 || l->palavra[l->pl - 2] == ']');
            int antes = l->topo;
            if (ps && c == '(') metodo(l);
            abre_grupo(l);
            if (l->topo > antes) l->pilha[l->topo].tabela = tabela;
            ++i;
            continue;
        }
        if (c == ')' || c == '}') {
            fecha_grupo(l);
            ++i;
            continue;
        }
        letra(l, c);
        ++i;
    }
    while (l->topo > 0) fecha_grupo(l);
    fim_segmento(l, 0);
}

/* ---- deciding one command ------------------------------------------------------- */

static int opcao(const char *w, ShellKind kind) { return w[0] == '-' || (kind != SHELL_POSIX && w[0] == '/'); }

/* The program's name as the tables have it: no directory, no .exe or .com, lowercase. */
static void nome_do_programa(const char *w, char *out, size_t cap) {
    const char *b = w, *p;
    size_t n, i;
    for (p = w; *p; ++p)
        if (*p == '/' || *p == '\\') b = p + 1;
    n = strlen(b);
    if (n > 4 && (igual(b + n - 4, ".exe") || igual(b + n - 4, ".com"))) n -= 4;
    if (n >= cap) n = cap - 1;
    for (i = 0; i < n; ++i) out[i] = minuscula(b[i]);
    out[n] = 0;
}

/* A short option carrying one of the letters (sort -ro carries o). */
static int curta_proibida(const char *a, const char *curtas) {
    const char *p;
    if (!curtas || a[0] != '-' || a[1] == '-' || !a[1]) return 0;
    for (p = a + 1; *p && *p != '='; ++p)
        if (strchr(curtas, *p)) return 1;
    return 0;
}

static int le(const Leitor *t, const char *const *args, int n, ShellKind kind) {
    int i, posicionais = 0, exigido = !t->exige;
    const char *sub = NULL;
    /* A program whose arguments decide: a variable among them may be the option that writes (find -${x}delete). */
    const int decide = t->veta || t->subs || t->opcoes || t->exige || t->curtas || t->flags || t->max_pos;
    for (i = 0; i < n; ++i) {
        const char *a = args[i];
        if (decide && strchr(a, kind == SHELL_CMD ? '%' : '$')) return 0;
        if (em(a, t->veta) || curta_proibida(a, t->curtas)) return 0;
        if (t->exige && em(a, t->exige)) exigido = 1;
        if (opcao(a, kind)) {
            if (t->opcoes && !em(a, t->opcoes)) return 0;
            /* before the subcommand, only an option that takes no value: git -C dir would make dir the subcommand */
            if (t->subs && !sub && !t->opcoes && !em(a, t->antes ? t->antes : ANTES_DO_SUB)) return 0;
            continue;
        }
        if (t->flags & SO_OPCOES) return 0;
        if ((t->flags & SO_MAIS) && a[0] != '+') return 0;
        ++posicionais;
        if (t->max_pos && posicionais >= t->max_pos) return 0;
        if (t->subs && !sub) {
            if (!em(a, t->subs)) return 0;
            sub = a;
            continue;
        }
        /* the verb after a group (ip addr show, docker system df) */
        if (sub && posicionais == 2 && t->grupos && em(sub, t->grupos) && !em(a, t->verbos)) return 0;
    }
    if (t->subs && !sub && !(t->flags & SEM_SUB)) return 0;
    return exigido;
}

/* Words a command line starts with that only run the next word: sudo -u ana ls, env LANG=C ls, nice -n 5 ls,
 * timeout 5 ls. Only the options known to take a value consume the next word (sudo -n poweroff still runs
 * poweroff); one that opens a shell or runs a string is desconhecido. Variables set for the command are fine only
 * when they cannot run something (LANG, TZ...): LD_PRELOAD, PAGER or GIT_EXTERNAL_DIFF can. Returns the index of
 * the command's name, n when nothing is left to run, or -1 with the reason given. */
static const char *const PREFIXOS[] = {"sudo", "doas", "nice", "nohup", "env", "timeout", "exec", "xargs", "ionice",
                                       NULL}; /* not watch: it joins its words into a line for sh -c */
static const char *const VARIAVEIS_SEGURAS[] = {"LANG", "LANGUAGE", "LC_*", "TZ", "COLUMNS", "LINES", "TERM",
                                                "NO_COLOR", "TIME_STYLE", "SYSTEMD_COLORS", NULL};

static int toma_valor(const char *prefixo, const char *o) {
    if (igual(prefixo, "sudo") || igual(prefixo, "doas"))
        return em(o, L("-u", "-g", "-h", "-p", "-C", "-D", "-r", "-t", "-T", "-U", "-R"));
    if (igual(prefixo, "xargs")) return em(o, L("-I", "-n", "-P", "-d", "-L", "-s", "-E", "-a"));
    if (igual(prefixo, "nice")) return igual(o, "-n");
    if (igual(prefixo, "ionice")) return em(o, L("-c", "-n", "-p"));
    if (igual(prefixo, "timeout")) return em(o, L("-s", "-k", "--signal", "--kill-after"));
    if (igual(prefixo, "env")) return em(o, L("-u", "-C", "--unset", "--chdir"));
    if (igual(prefixo, "exec")) return igual(o, "-a");
    return 0;
}

/* The options known to take no value. Any other option is desconhecido: it may take the next word as its value,
 * and then the word after it is the command (BSD xargs -J ls rm -rf). */
static int sem_valor(const char *prefixo, const char *o) {
    if (igual(prefixo, "sudo") || igual(prefixo, "doas"))
        return em(o, L("-n", "-H", "-k", "-K", "-b", "-P", "-S", "-A", "-B", "-N", "--non-interactive"));
    if (igual(prefixo, "xargs"))
        return em(o, L("-0", "-r", "-t", "-x", "--null", "--no-run-if-empty", "--verbose", "--exit"));
    if (igual(prefixo, "ionice")) return igual(o, "-t");
    if (igual(prefixo, "timeout")) return em(o, L("--preserve-status", "--foreground", "-v", "--verbose"));
    if (igual(prefixo, "env")) return em(o, L("-i", "-0", "--ignore-environment", "--null"));
    if (igual(prefixo, "exec")) return em(o, L("-c", "-l"));
    return 0;
}

static int nome_de_variavel(const char *w) {
    const char *p = w;
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_')) return 0;
    while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_') ++p;
    return *p == '=';
}

static int variavel_segura(Leitura *l, const char *w) {
    char nome[64], mostra[80];
    size_t n = (size_t)(strchr(w, '=') - w);
    if (n >= sizeof(nome)) n = sizeof(nome) - 1;
    memcpy(nome, w, n);
    nome[n] = 0;
    if (em(nome, VARIAVEIS_SEGURAS)) return 1;
    subir(l->out, RISCO_DESCONHECIDO, "define %s para o comando, o que pode fazê-lo rodar outra coisa",
          mostrar(nome, mostra, sizeof(mostra)));
    return 0;
}

static int pula_prefixos(Leitura *l, const char *const *w, int n) {
    int i = 0;
    while (i < n) {
        char nome[64];
        int j;
        if (l->kind == SHELL_POSIX && nome_de_variavel(w[i])) { /* NAME=value cmd */
            if (!variavel_segura(l, w[i])) return -1;
            ++i;
            continue;
        }
        nome_do_programa(w[i], nome, sizeof(nome));
        if (igual(nome, "command") && i + 1 < n && (igual(w[i + 1], "-v") || igual(w[i + 1], "-V"))) return i;
        if (igual(nome, "command") || igual(nome, "builtin")) {
            ++i;
            continue;
        }
        if (!em(nome, PREFIXOS)) return i;
        for (j = i + 1; j < n && w[j][0] == '-'; ++j) {
            if (!strcmp(w[j], "--")) {
                ++j;
                break;
            }
            if ((igual(nome, "sudo") || igual(nome, "doas")) &&
                em(w[j], L("-s", "-i", "--shell", "--login", "-e", "--edit", "-E*", "--preserve-env*"))) {
                subir(l->out, RISCO_DESCONHECIDO, "%s %s abre um shell, edita um arquivo ou leva o ambiente", nome,
                      w[j][1] == 'e' || w[j][1] == 'E' ? w[j] : "-s/-i");
                return -1;
            }
            if (igual(nome, "env") && em(w[j], L("-S*", "--split-string*"))) {
                subir(l->out, RISCO_DESCONHECIDO, "env -S monta o comando a partir de um texto");
                return -1;
            }
            if (toma_valor(nome, w[j])) ++j;
            else if (!sem_valor(nome, w[j])) {
                char mostra[80];
                subir(l->out, RISCO_DESCONHECIDO, "%s %s: opção que não é conferida aqui", nome,
                      mostrar(w[j], mostra, sizeof(mostra)));
                return -1;
            }
        }
        if (igual(nome, "env"))
            for (; j < n && nome_de_variavel(w[j]); ++j)
                if (!variavel_segura(l, w[j])) return -1;
        if (igual(nome, "timeout") && j < n) ++j; /* the duration */
        i = j;
    }
    return i;
}

/* Flags of a statement. */
enum { F_CHAMADA = 1u, F_GRUPO = 2u, F_TABELA = 4u }; /* after the call operator &; a group came before any word; in @{ } */

/* PowerShell: a number (42, 1.5, 10MB), not a program named with digits (7z). */
static int numero(const char *w) {
    const char *p = w;
    if (!(*p >= '0' && *p <= '9')) return 0;
    while ((*p >= '0' && *p <= '9') || *p == '.') ++p;
    return !*p || casa(p, "kb") || casa(p, "mb") || casa(p, "gb") || casa(p, "tb") || casa(p, "pb");
}

/* PowerShell: a word that starts a value, not a command ($x, [math], @(...), -not, 42). */
static int inicio_de_valor(const char *w, unsigned marca) {
    return (marca & M_ASPAS) || w[0] == '$' || w[0] == '[' || w[0] == '@' || w[0] == '-' || w[0] == '!' ||
           w[0] == '+' || numero(w);
}

static int verbo_substantivo(const char *nome, char *verbo, size_t cap) {
    const char *d = strchr(nome, '-');
    size_t n;
    if (!d || d == nome || !d[1] || strchr(d + 1, '-')) return 0;
    n = (size_t)(d - nome);
    if (n >= cap) return 0;
    memcpy(verbo, nome, n);
    verbo[n] = 0;
    return 1;
}

static void classificar_comando(Leitura *l, const char *const *w, const unsigned char *m, int n, unsigned flags);

static int muda_propriedade(const char *w, size_t n) {
    size_t i;
    for (i = 0; i < n; ++i)
        if (w[i] == '.' || (w[i] == ':' && i + 1 < n && w[i + 1] == ':')) return 1;
    return 0;
}

/* PowerShell: an expression statement. A value on its own reads; what follows its first "=" is a statement of its
 * own ($r = Remove-Item x, @{a = Get-Date}), classified as such unless it starts with a value too. */
static void expressao(Leitura *l, const char *const *w, const unsigned char *m, int n) {
    const char *rhs[PALAVRAS_MAX];
    unsigned char mr[PALAVRAS_MAX];
    int i, k;
    for (i = 0; i < n; ++i) {
        const char *eq = strchr(w[i], '=');
        if (!eq) continue;
        /* .IsReadOnly = $true, $x.Prop=1, [T]::Prop += 1: a property of an object, not a variable */
        if (!(m[0] & M_ASPAS) && ((i == 0 && muda_propriedade(w[0], (size_t)(eq - w[0]))) ||
                                  (i == 1 && eq - w[1] <= 1 && muda_propriedade(w[0], strlen(w[0]))))) {
            subir(l->out, RISCO_MUDA, "muda uma propriedade de um objeto");
            return;
        }
        if (eq[1]) { /* $x=rm x: the rest of the word is the first word of the statement */
            const int encadeia = !(m[i] & M_ASPAS_IGUAL) && (eq[1] == '$' || eq[1] == '[');
            if (!encadeia && ((m[i] & M_ASPAS_IGUAL) || inicio_de_valor(eq + 1, 0))) return;
            rhs[0] = eq + 1;
            mr[0] = 0;
            for (k = 1; i + k < n; ++k) {
                rhs[k] = w[i + k];
                mr[k] = m[i + k];
            }
            if (encadeia) expressao(l, rhs, mr, k); /* $a=$b.P = 1: there may be another assignment */
            else classificar_comando(l, rhs, mr, k, 0);
            return;
        }
        if (i + 1 < n && !(m[i + 1] & M_ASPAS) && (w[i + 1][0] == '$' || w[i + 1][0] == '['))
            expressao(l, w + i + 1, m + i + 1, n - i - 1);
        else if (i + 1 < n && !inicio_de_valor(w[i + 1], m[i + 1])) classificar_comando(l, w + i + 1, m + i + 1, n - i - 1, 0);
        return;
    }
}

static void classificar_comando(Leitura *l, const char *const *w, const unsigned char *m, int n, unsigned flags) {
    static const unsigned char zeros[PALAVRAS_MAX];
    char nome[128], verbo[64], mostra[80], mostra2[80];
    const char *primeiro, *resto[PALAVRAS_MAX];
    size_t k;
    int i;
    RiscoAchado *out = l->out;
    if (n <= 0) return;
    if ((flags & F_TABELA) && !(flags & F_CHAMADA) && n > 1 && !strcmp(w[1], "=")) { /* the value may still be a command */
        if (n > 2 && !inicio_de_valor(w[2], m[2])) classificar_comando(l, w + 2, m + 2, n - 2, 0);
        return;
    }
    if (l->kind == SHELL_POWERSHELL && !(flags & F_CHAMADA) &&
        ((flags & F_GRUPO) || inicio_de_valor(w[0], m[0]) || (strchr(w[0], '=') && w[0][0] != '='))) {
        expressao(l, w, m, n);
        return;
    }
    if (l->kind != SHELL_CMD && em(w[0], l->kind == SHELL_POWERSHELL ? PALAVRAS_PS : PALAVRAS_SH)) {
        if (l->kind == SHELL_POWERSHELL && igual(w[0], "foreach") && n > 1) {
            subir(out, RISCO_DESCONHECIDO, "foreach com um nome chama um método em cada objeto");
            return;
        }
        if (l->kind == SHELL_POWERSHELL && em(w[0], PALAVRAS_PS_SEM_COMANDO))
            return; /* foreach, if, while...: the condition and the body are groups of their own */
        classificar_comando(l, w + 1, m + 1, n - 1, 0);
        return;
    }
    if (l->kind == SHELL_POSIX && em(w[0], LISTAS_SH)) return; /* for x in a b: the body comes after "do" */
    if (l->kind == SHELL_CMD && (igual(w[0], "for") || igual(w[0], "if"))) {
        for (i = 1; i < n; ++i)
            if (igual(w[i], "do")) {
                classificar_comando(l, w + i + 1, m + i + 1, n - i - 1, 0);
                return;
            }
        subir(out, RISCO_DESCONHECIDO, "um %s do cmd não é conferido aqui", igual(w[0], "if") ? "if" : "for");
        return;
    }
    i = pula_prefixos(l, w, n);
    if (i < 0 || i >= n) return;
    w += i;
    m += i;
    n -= i;
    primeiro = l->kind == SHELL_CMD && w[0][0] == '@' ? w[0] + 1 : w[0]; /* @echo off */
    for (i = 1; i < n; ++i)
        if (casa(w[i], "-computer*") || igual(w[i], "-cn") || casa(w[i], "-cimsession*") || igual(w[i], "-session") ||
            casa(w[i], "-pscomputername*")) {
            subir(out, RISCO_DESCONHECIDO, "%s roda em outra máquina (%s)", mostrar(w[0], mostra, sizeof(mostra)),
                  mostrar(w[i], mostra2, sizeof(mostra2)));
            return;
        }
    /* A program named by a path is not the one on the table: ~/ls, build/cat, C:\tmp\tasklist.exe, .\dir. */
    if (strchr(primeiro, '/') || strchr(primeiro, '\\') || primeiro[0] == '~' || primeiro[0] == '.') {
        subir(out, RISCO_DESCONHECIDO, "o programa %s é um caminho, não um da tabela dos que só leem",
              mostrar(primeiro, mostra, sizeof(mostra)));
        return;
    }
    nome_do_programa(primeiro, nome, sizeof(nome));
    if (!nome[0] || nome[0] == '$' || (l->kind == SHELL_CMD && nome[0] == '%')) {
        subir(out, RISCO_DESCONHECIDO, "o programa %s não está na tabela dos que só leem",
              mostrar(w[0], mostra, sizeof(mostra)));
        return;
    }
    if (l->kind == SHELL_POWERSHELL && igual(primeiro, "sc")) {
        subir(out, RISCO_MUDA, "no PowerShell, sc é o Set-Content, que grava arquivos (o do Windows é sc.exe)");
        return;
    }
    if (l->kind == SHELL_POWERSHELL && (igual(nome, "%") || igual(nome, "foreach-object"))) {
        for (i = 1; i < n; ++i)
            if (!em(w[i], L("-process", "-begin", "-end", "-parallel"))) {
                subir(out, RISCO_DESCONHECIDO, "%s com um nome chama um método em cada objeto",
                      mostrar(w[0], mostra, sizeof(mostra)));
                return;
            }
        return;
    }
    if (igual(nome, "find")) { /* the command of -exec is classified as a command of its own */
        int r = 0, j;
        for (i = 1; l->kind != SHELL_CMD && i < n; ++i)
            if (strchr(w[i], '$')) { /* also inside -exec: its value may be "; -delete" */
                subir(out, RISCO_DESCONHECIDO, "o find recebe uma variável, que pode ser a opção que apaga");
                break; /* its -exec is still read below: it may be worse */
            }
        resto[r++] = w[0];
        for (i = 1; i < n && r < PALAVRAS_MAX; ++i) {
            if (igual(w[i], "-exec") || igual(w[i], "-execdir") || igual(w[i], "-ok") || igual(w[i], "-okdir")) {
                for (j = i + 1; j < n && strcmp(w[j], ";") && strcmp(w[j], "+"); ++j) {
                }
                classificar_comando(l, w + i + 1, m + i + 1, j - i - 1, 0);
                i = j;
                continue;
            }
            resto[r++] = w[i];
        }
        w = resto;
        m = zeros;
        n = r;
    }
    if (em(nome, REMOTOS)) {
        subir(out, RISCO_DESCONHECIDO, "%s roda em outra máquina", mostrar(nome, mostra, sizeof(mostra)));
        return;
    }
    for (k = 0; k < sizeof(LEITORES) / sizeof(LEITORES[0]); ++k)
        if (igual(nome, LEITORES[k].nome)) {
            if (!le(&LEITORES[k], w + 1, n - 1, l->kind))
                subir(out, RISCO_DESCONHECIDO, "%s com esses argumentos não é só leitura",
                      mostrar(nome, mostra, sizeof(mostra)));
            return;
        }
    if (em(nome, MUDAM)) {
        subir(out, RISCO_MUDA, "%s muda arquivos ou o sistema", mostrar(nome, mostra, sizeof(mostra)));
        return;
    }
    if (l->kind == SHELL_POWERSHELL && verbo_substantivo(nome, verbo, sizeof(verbo))) {
        if (em(nome, CMDLETS_LEEM) || em(verbo, VERBOS_LEEM)) return;
        if (em(verbo, VERBOS_MUDAM)) {
            subir(out, RISCO_MUDA, "o cmdlet %s muda o sistema", mostrar(w[0], mostra, sizeof(mostra)));
            return;
        }
    }
    subir(out, RISCO_DESCONHECIDO, "%s não está na tabela dos comandos que só leem",
          mostrar(w[0], mostra, sizeof(mostra)));
}

static void classificar_segmento(Leitura *l, Segmento *s) {
    const char *w[PALAVRAS_MAX];
    size_t p = 0;
    int n = 0;
    if (s->cortado || s->n > PALAVRAS_MAX) {
        subir(l->out, RISCO_DESCONHECIDO, "comando longo demais para conferir");
        return;
    }
    while (n < s->n) {
        w[n++] = s->buf + p;
        p += strlen(s->buf + p) + 1;
    }
    classificar_comando(l, w, s->marcas, n, (s->chamada ? F_CHAMADA : 0u) | (s->grupo_primeiro ? F_GRUPO : 0u) |
                                            (s->tabela ? F_TABELA : 0u));
}

/* ---- the whole line --------------------------------------------------------------- */

static const char *motivo_da_categoria(const char *categoria) {
    if (!strcmp(categoria, "destrutivo")) return "está na lista de comandos destrutivos";
    if (!strcmp(categoria, "reinicio")) return "para, reinicia ou desliga um serviço ou a máquina";
    if (!strcmp(categoria, "pacote")) return "instala, atualiza ou remove pacotes";
    if (!strcmp(categoria, "banco")) return "altera um banco de dados";
    return "muda a configuração do sistema";
}

static void lista(const char *command, size_t n, RiscoAchado *out) {
    size_t i;
    for (i = 0; i < sizeof(LISTA) / sizeof(LISTA[0]); ++i) {
        char err[128];
        Regex *re = regex_compile(LISTA[i].padrao, err, sizeof(err));
        int achou;
        if (!re) { /* tests/risco.test.ts compiles every line: this is a broken build, and it must not pass as safe */
            subir(out, RISCO_DESCONHECIDO, "a lista de mudanças não compilou: %s", err);
            continue;
        }
        achou = regex_search(re, command, n);
        regex_free(re);
        if (achou)
            subir(out, strcmp(LISTA[i].categoria, "destrutivo") ? RISCO_MUDA : RISCO_DESTROI, "%s",
                  motivo_da_categoria(LISTA[i].categoria));
    }
}

/* POSIX: the check's own table of commands that change the system (cmdcheck_sh.c), which knows subcommands
 * (apt install, systemctl start) and the options of dpkg, crontab, date... */
#define LINHAS_SH 16384

static void mudancas_sh(const char *command, size_t n, RiscoAchado *out) {
    char *linhas = (char *)malloc(LINHAS_SH), mudancas[CMDCHECK_CHANGES_MAX], mostra[80];
    size_t len = 0;
    if (!linhas) {
        subir(out, RISCO_DESCONHECIDO, "sem memória para conferir o comando");
        return;
    }
    mudancas[0] = 0;
    linhas[0] = 0;
    cmdcheck_sh_commands(command, n, linhas, LINHAS_SH, &len, mudancas, sizeof(mudancas));
    free(linhas);
    if (mudancas[0] == 'W' && mudancas[1] == '\t') {
        char nome[64];
        size_t k = 0;
        const char *p = mudancas + 2;
        while (*p && *p != '\t' && k + 1 < sizeof(nome)) nome[k++] = *p++;
        nome[k] = 0;
        subir(out, RISCO_MUDA, "%s muda o sistema", mostrar(nome, mostra, sizeof(mostra)));
    }
}

void risco_classificar(const char *command, ShellKind kind, RiscoAchado *out) {
    Leitura *l = (Leitura *)calloc(1, sizeof(Leitura)); /* about 25 KiB: too much for a small (wasm) stack */
    size_t n = strlen(command);
    memset(out, 0, sizeof(*out));
    out->risco = RISCO_LEITURA;
    lista(command, n, out);
    if (kind == SHELL_POSIX) mudancas_sh(command, n, out);
    if (!l) {
        subir(out, RISCO_DESCONHECIDO, "sem memória para conferir o comando");
        return;
    }
    l->kind = kind;
    l->out = out;
    ler(l, command, n);
    free(l);
}

/* ---- what may run without a person reading it -------------------------------------------- */

/* Programs that only print, whatever their options are. No network, and nothing that takes a file to write,
 * a program to run or a value to set: find, sort, date, dmesg, file and hostname are out for that. */
static const char *const SO_IMPRIMEM_SH[] = {"cat", "df", "du", "free", "grep", "head", "id", "ls", "lsblk", "ps", "pwd",
                                             "stat", "tail", "uname", "uptime", "wc", "whoami", NULL};
static const char *const SO_IMPRIMEM_CMD[] = {"dir", "type", "ver", NULL};
static const char *const SO_IMPRIMEM_PS[] = {
    "format-list", "format-table", "get-childitem", "get-command", "get-content", "get-date", "get-disk", "get-item",
    "get-netadapter", "get-netipaddress", "get-nettcpconnection", "get-process", "get-psdrive", "get-service",
    "get-volume", "measure-object", "select-object", "select-string", "sort-object", "test-path", NULL};

/* `caixa`: capitals do not matter (HEAD is not head for a POSIX shell). */
static int na_lista(const char *const *lista, const char *s, size_t n, int caixa) {
    char nome[32];
    size_t i;
    if (!n || n >= sizeof(nome)) return 0;
    for (i = 0; i < n; ++i) nome[i] = caixa ? minuscula(s[i]) : s[i];
    nome[n] = 0;
    for (; *lista; ++lista)
        if (!strcmp(*lista, nome)) return 1;
    return 0;
}

int risco_roda_sozinho(const char *command, ShellKind kind) {
    static const char SIGNS[] = " _-./\\:=,'\"|*~+";
    const char *const *lista = kind == SHELL_POWERSHELL ? SO_IMPRIMEM_PS : kind == SHELL_CMD ? SO_IMPRIMEM_CMD : SO_IMPRIMEM_SH;
    const char *p;
    char plain[1024]; /* without the quotes: pieces of one word may come quoted apart (\''\server) */
    size_t w = 0;
    RiscoAchado a;
    if (strlen(command) >= sizeof(plain)) return 0;
    for (p = command; *p; ++p)
        if (*p != '"' && *p != '\'') plain[w++] = *p;
    plain[w] = 0;
    for (p = plain; *p; ++p) {
        const char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(SIGNS, c))) return 0;
        /* a share (\\\\host, //host) sends the user's credentials to it */
        if ((c == '/' || c == '\\') && (p[1] == '/' || p[1] == '\\')) return 0;
        /* another machine: -ComputerName, -CimSession, -Session, also abbreviated */
        if (kind == SHELL_POWERSHELL && c == '-' && p != plain && p[-1] == ' ' &&
            ((p[1] | 32) == 'c' || (p[1] | 32) == 's') && ((p[2] | 32) == 'o' || (p[2] | 32) == 'i' || (p[2] | 32) == 'n' ||
                                                           (p[2] | 32) == 'e'))
            return 0;
    }
    /* A "|" inside quotes splits here too: what follows it is then not in the list, and the command is asked about. */
    for (p = command;; ++p) {
        size_t n;
        while (*p == ' ') ++p;
        n = strcspn(p, " |");
        if (!na_lista(lista, p, n, kind != SHELL_POSIX)) return 0;
        p += strcspn(p, "|");
        if (!*p) break;
    }
    risco_classificar(command, kind, &a);
    return a.risco == RISCO_LEITURA;
}
