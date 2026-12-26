/* Part of src/tldr.c: topics over the manuals' catalog, for the search by task in the precise mode. Data only.
 *
 * A message is about a topic when it has one of `context`, or one of `actions` whose direct object is one of `objects`
 * (precise_near()), and none of `unless`: words of another subject, for which no topic is assumed. The search then sees
 * only the pages of the message's topics; with no topic it sees them all.
 *
 * Words are folded (lowercase, no accents). Pages are names, in any order; a final "*" makes one a prefix. A page in no
 * topic is still found by its name and by the messages without a topic. Every list ends in NULL. */

typedef struct Topic {
    const char *const *actions, *const *objects, *const *context, *const *unless, *const *pages;
} Topic;

/* ---- files and text ---- */
static const char *const FILES_ACTIONS[] = {"listar", "liste", "lista", "mostrar", "mostre", "mostra", "exibir", "exiba",
    "ver", "veja", "ler", "leia", "le", "procurar", "procure", "buscar", "busque", "encontrar", "encontre", "achar", "ache",
    "localizar", "localize", "copiar", "copie", "mover", "mova", "renomear", "renomeie", "apagar", "apague", "excluir",
    "exclua", "remover", "remova", "deletar", "delete", "comparar", "compare", "criar", "crie", "contar", "conte",
    "ordenar", "ordene", "dividir", "divida", "juntar", "junte", "concatenar", NULL};
static const char *const FILES_OBJECTS[] = {"arquivo", "arquivos", "ficheiro", "ficheiros", "pasta", "pastas", "diretorio",
    "diretorios", "subpastas", "subdiretorios", "linhas", "dois arquivos", "duas pastas", "dois diretorios",
    "conteudo do arquivo", "conteudo de um arquivo", "conteudo da pasta", "conteudo de uma pasta", NULL};
static const char *const FILES_CONTEXT[] = {"texto em arquivos", "texto nos arquivos", "texto em um arquivo",
    "texto dentro de arquivos", "palavra em arquivos", "palavra nos arquivos", "palavra em um arquivo", NULL};
static const char *const FILES_UNLESS[] = {
    /* packed, stored or hosted somewhere with its own tools */
    "zip", "tar", "gz", "tgz", "rar", "7z", "compactado", "compactados", "comprimido", "comprimidos", "git", "commit",
    "repositorio", "branch", "docker", "container", "kubernetes", "imagem", "servidor", "remoto", "remota", "ssh", "ftp",
    "sftp", "rede", "nuvem", "bucket", "s3", "aws", "azure", "gcloud", "drive", "celular", "url", "internet", "site",
    "compartilhada", "banco", "tabela", "sql", "mysql", "sqlite", "registro", "swap", "pacote", "pacotes",
    /* a format or a language with its own tools */
    "pdf", "video", "videos", "audio", "musica", "musicas", "mp3", "mp4", "foto", "fotos", "imagens", "jpg", "png", "iso",
    "torrent", "json", "xml", "yaml", "csv", "excel", "planilha", "python", "node", "javascript", "java", "binario",
    "hash", "criptografado", "criptografados", "metadados", "legenda", "backup", "permissao", "permissoes", NULL};
static const char *const FILES_PAGES[] = {"ls", "dir", "tree", "eza", "exa", "lsd", "vdir", "cat", "bat", "tac", "nl", "less",
    "more", "head", "tail", "type", "find", "fd", "fdfind", "locate", "plocate", "mlocate", "mdfind", "where", "forfiles",
    "grep", "egrep", "fgrep", "rg", "ag", "ack", "findstr", "select-string", "cp", "copy", "xcopy", "robocopy", "rsync",
    "install", "mv", "move", "rename", "ren", "rm", "del", "erase", "rmdir", "rd", "unlink", "shred", "srm", "trash*",
    "gio-trash", "mkdir", "md", "touch", "truncate", "fallocate", "fsutil-file", "diff", "colordiff", "sdiff", "delta",
    "cmp", "comm", "fc", "comp", "compare-object", "wc", "sort", "uniq", "cut", "paste", "join", "split", "csplit", "sed",
    "awk", "gawk", "tr", "file", "stat", "du", "lsof", "fdupes", "jdupes", "rdfind", "rmlint", "pushd", "cd",
    "get-childitem", "get-item", "get-content", "set-content", "add-content", "clear-content", "out-file", "copy-item",
    "move-item", "rename-item", "remove-item", "new-item", "sort-object", "measure-object", "test-path", NULL};

/* ---- disks, partitions, filesystems ---- */
static const char *const STORAGE_ACTIONS[] = {"listar", "liste", "lista", "mostrar", "mostre", "ver", "veja", "formatar",
    "formate", "montar", "monte", "desmontar", "desmonte", "particionar", "verificar", "verifique", "checar", "reparar",
    "repare", "clonar", "clone", "criar", "crie", "apagar", "apague", "redimensionar", NULL};
static const char *const STORAGE_OBJECTS[] = {"disco", "discos", "particao", "particoes", "hd", "ssd", "pendrive",
    "sistema de arquivos", "sistemas de arquivos", NULL};
static const char *const STORAGE_CONTEXT[] = {"espaco em disco", "espaco no disco", "espaco do disco",
    "espaco livre em disco", "espaco livre no disco", "uso de disco", "uso do disco", "tabela de particoes", NULL};
static const char *const STORAGE_UNLESS[] = {"docker", "container", "kubernetes", "virtual", "vm", "qemu", "aws", "azure",
    "gcloud", "nuvem", "vinil", "musica", "banco de dados", "bitlocker", "luks", "criptografado", "criptografar", "rede",
    NULL};
static const char *const STORAGE_PAGES[] = {"df", "du", "ncdu", "duf", "dust", "gdu", "dua", "lsblk", "blkid", "fdisk",
    "sfdisk", "cfdisk", "gdisk", "sgdisk", "parted", "partprobe", "growpart", "mkfs*", "fsck*", "mke2fs", "e2fsck",
    "e2label", "resize2fs", "tune2fs", "dumpe2fs", "xfs_*", "btrfs*", "zfs*", "zpool*", "mount", "umount", "mountpoint",
    "findmnt", "udisksctl", "dd", "ddrescue", "wipefs", "badblocks", "hdparm", "smartctl", "nvme*", "iostat", "iotop",
    "pvs", "pvcreate", "pvdisplay", "vgs", "vgcreate", "vgdisplay", "lvs", "lvcreate", "lvdisplay", "lvextend", "lvresize",
    "diskutil", "diskpart", "chkdsk", "chkntfs", "defrag", "format", "convert", "mountvol", "fsutil*", "cleanmgr",
    "list-disk", "list-volume", "list-partition", "detail-disk", "detail-volume", "detail-partition", "create-partition*",
    "delete-partition", "get-psdrive", "get-volume", "get-disk", "get-partition", "get-physicaldisk", "set-volume",
    "repair-volume", "format-volume", "initialize-disk", "new-partition", "resize-partition", "clear-disk", NULL};

/* ---- packing ---- */
static const char *const PACKING_ACTIONS[] = {"compactar", "compacte", "compacta", "compacto", "comprimir", "comprima",
    "comprime", "zipar", "zipe", "empacotar", "empacote", "extrair", "extraia", "extrai", "descompactar", "descompacte",
    "descompacta", "descomprimir", "descomprima", "descomprime", "deszipar", "deszipe", NULL};
static const char *const PACKING_OBJECTS[] = {"arquivo", "arquivos", "ficheiro", "ficheiros", "pasta", "pastas", "diretorio",
    "diretorios", "documentos", "conteudo do arquivo", "conteudo de um arquivo", "zip", "tar", "gz", "tgz", "rar", "7z",
    NULL};
static const char *const PACKING_CONTEXT[] = {"arquivo zip", "arquivos zip", "arquivo tar", "arquivo tar.gz", "arquivo rar",
    "arquivo 7z", "arquivo compactado", "arquivos compactados", "tar.gz", "tar.xz", "tar.bz2", NULL};
static const char *const PACKING_UNLESS[] = {"pdf", "video", "videos", "audio", "imagem", "imagens", "foto", "fotos", "jpg",
    "png", "mp3", "mp4", "javascript", "css", "html", "docker", "container", "git", "sql", "banco", "senha", "servidor",
    "ssh", "scp", "ftp", "baixar", "baixe", "download", "url", "deb", "rpm", "apk", "iso", "exe", "msi", "cab", "python",
    "java", "node", NULL};
static const char *const PACKING_PAGES[] = {"zip", "zipinfo", "zipcloak", "zipnote", "zipsplit", "unzip", "funzip", "zcat",
    "zless", "zmore", "zgrep", "tar", "bsdtar", "gzip", "gunzip", "pigz", "unpigz", "bzip2", "bunzip2", "bzcat", "pbzip2",
    "xz", "unxz", "xzcat", "lzma", "unlzma", "lzip", "lzop", "lz4", "unlz4", "zstd", "unzstd", "zstdcat", "brotli", "7z",
    "7za", "7zr", "7zz", "rar", "unrar", "unar", "lsar", "ouch", "atool", "aunpack", "apack", "als", "acat", "dtrx", "patool",
    "cpio", "compress", "uncompress", "ditto", "compact", "expand", "compress-archive", "expand-archive", NULL};

/* ---- processes, services, the machine's load ---- */
static const char *const SYSTEM_ACTIONS[] = {"listar", "liste", "lista", "mostrar", "mostre", "ver", "veja", "matar", "mate",
    "encerrar", "encerre", "finalizar", "finalize", "terminar", "parar", "pare", "pausar", "suspender", "iniciar", "inicie",
    "reiniciar", "reinicie", "monitorar", "monitore", "acompanhar", "encontrar", "localizar", "procurar", NULL};
static const char *const SYSTEM_OBJECTS[] = {"processo", "processos", "servico", "servicos", NULL};
static const char *const SYSTEM_CONTEXT[] = {"processos em execucao", "processos rodando", "processos ativos", "uso de cpu",
    "uso da cpu", "uso de memoria", "uso da memoria", "consumo de memoria", "consumo de cpu", "memoria ram", NULL};
static const char *const SYSTEM_UNLESS[] = {"docker", "container", "containers", "kubernetes", "pod", "pods", "aws", "azure",
    "gcloud", "nuvem", "pm2", "node", "python", "java", "judicial", "seletivo", "trabalhista", "banco de dados", "mysql",
    "gpu", "placa de video", NULL};
static const char *const SYSTEM_PAGES[] = {"ps", "pstree", "pgrep", "pkill", "pidof", "kill", "killall", "xkill", "skill",
    "top", "htop", "btop", "atop", "glances", "bottom", "btm", "procs", "nice", "renice", "nohup", "pidstat", "pidwait",
    "pmap", "pwdx", "lsof", "fuser", "ss", "netstat", "strace", "free", "vmstat", "vm_stat", "mpstat", "sar", "uptime", "w",
    "tload", "systemctl*", "service", "rc-service", "rc-status", "launchctl", "journalctl", "systemd-cgtop",
    "systemd-analyze", "tasklist", "taskkill", "sc", "sc-*", "net", "net-start", "net-stop", "wmic*", "typeperf",
    "query-process", "get-process", "stop-process", "start-process", "wait-process", "debug-process", "get-service",
    "start-service", "stop-service", "restart-service", "suspend-service", "resume-service", "set-service", "new-service",
    "remove-service", "get-counter", "get-computerinfo", NULL};

/* ---- version control ---- */
static const char *const VCS_CONTEXT[] = {"git", "commit", "commits", "branch", "branches", "repositorio git", "github",
    "gitlab", "pull request", "svn", "subversion", "mercurial", NULL};
static const char *const VCS_UNLESS[] = {"docker", "transacao", "sql", "banco de dados", NULL};
static const char *const VCS_PAGES[] = {"git", "git-*", "gh", "gh-*", "glab", "glab-*", "hub", "hub-*", "svn", "svn-*", "hg",
    "hg-*", "jj", "jj-*", "tig", "lazygit", "gitk", "gitui", "gitleaks", "pre-commit", NULL};

/* ---- databases; the pages of postgres and sqlserver are chosen by platform before this ---- */
static const char *const DATABASE_CONTEXT[] = {"banco de dados", "bancos de dados", "mysql", "mariadb", "sqlite", "mongodb",
    "redis", "postgres", "postgresql", NULL};
static const char *const DATABASE_UNLESS[] = {"docker", "container", "kubernetes", "aws", "azure", "gcloud", "wordpress",
    "django", "rails", "laravel", NULL};
static const char *const DATABASE_PAGES[] = {"mysql*", "mariadb*", "mycli", "sqlite3", "sqlite-utils", "litecli", "psql",
    "pg_*", "pgcli", "pgbench", "createdb", "dropdb", "createuser", "dropuser", "vacuumdb", "reindexdb", "clusterdb",
    "postgres", "mongo*", "redis*", "sqlcmd", "bcp", "invoke-sqlcmd", "usql", "dbmate", NULL};

static const char *const NO_WORDS[] = {NULL};

static const Topic TOPICS[] = {
    {FILES_ACTIONS, FILES_OBJECTS, FILES_CONTEXT, FILES_UNLESS, FILES_PAGES},
    {STORAGE_ACTIONS, STORAGE_OBJECTS, STORAGE_CONTEXT, STORAGE_UNLESS, STORAGE_PAGES},
    {PACKING_ACTIONS, PACKING_OBJECTS, PACKING_CONTEXT, PACKING_UNLESS, PACKING_PAGES},
    {SYSTEM_ACTIONS, SYSTEM_OBJECTS, SYSTEM_CONTEXT, SYSTEM_UNLESS, SYSTEM_PAGES},
    {NO_WORDS, NO_WORDS, VCS_CONTEXT, VCS_UNLESS, VCS_PAGES},
    {NO_WORDS, NO_WORDS, DATABASE_CONTEXT, DATABASE_UNLESS, DATABASE_PAGES},
};
#define NTOPICS ((int)(sizeof(TOPICS) / sizeof(TOPICS[0])))

/* ---- commands whose name is also an everyday word ---- */

/* Found by name only when meant as a command (name_meant() in tldr.c). */
static const char *const EVERYDAY_NAMES[] = {"ar", NULL};
/* Right before the name: "o comando ar". */
static const char *const NAME_NOUNS[] = {"comando", "programa", "utilitario", "ferramenta", "binario", "gnu", "man", NULL};
/* Before the name and its article, closing the message or with NAME_TECHNICAL: "como usar o ar?". */
static const char *const NAME_USES[] = {"usar", "uso", "use", "usa", "usando", "utilizar", "utilizando", NULL};
/* Before the name and its article, only with NAME_TECHNICAL: "criar uma biblioteca estatica com o ar". */
static const char *const NAME_MEANS[] = {"com", "via", "pelo", NULL};
static const char *const NAME_TECHNICAL[] = {"biblioteca estatica", "bibliotecas estaticas", "binutils", "arquivo objeto",
    "arquivos objeto", "linux", "unix", "bash", "shell", "linha de comando", "rcs", NULL};
