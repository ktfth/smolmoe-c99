/**
 * --buscar-manual: the compiled binary prints the manual's examples for one question, without weights, and exits.
 * Manuals: tests/fixtures/manuais/mini.smman. Exit codes: 0 found, 1 bad usage or file, 2 no page.
 */
import { afterAll, describe, expect, test } from "bun:test";
import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { writeFixture } from "./support/fixture";
import { BINARY, BUNDLE_BINARY, EXE_SUFFIX, ROOT, run, runWithInput, tempDir } from "./support/run";

const MINI_FILE = join(ROOT, "tests", "fixtures", "manuais", "mini.smman");
const TAR = "como usar o tar?";
/* One attributed block and nothing else: title with the source, then 1 to 3 examples in a fence. */
const TAR_BLOCK = /^Exemplos do manual de tar \(tldr-pages\): Ferramenta de compressão de arquivos\n```bash\n(# [^\n]+\ntar [^\n]+\n){1,3}```\n$/;

const work = tempDir("buscar-manual");
afterAll(() => work.dispose());

const search = (prompt: string, ...extra: string[]) =>
  run(["--buscar-manual", "--manuais", MINI_FILE, "--prompt", prompt, ...extra]);

describe("smolmoe --buscar-manual (no weights)", () => {
  test("--help lists it", () => {
    expect(run(["--help"]).stdout.toString()).toContain("--buscar-manual");
  });

  test("a named command: only the attributed examples on stdout, nothing on stderr", () => {
    const r = search(TAR, "--shell", "bash");
    expect(r.stderr).toBe("");
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toMatch(TAR_BLOCK);
  });

  test("a task with no command named", () => {
    const r = search("como listar todos os arquivos ocultos?", "--shell", "bash");
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toStartWith("Exemplos do manual de ls (tldr-pages)");
    expect(r.stdout.toString()).toContain("\nls -a\n");
  });

  test("SMOLMOE_MANUAIS gives the file; --manuais wins over it", () => {
    const args = ["--buscar-manual", "--prompt", "como fazer um git commit?"];
    const env = run(args, undefined, { SMOLMOE_MANUAIS: MINI_FILE });
    expect(env.code).toBe(0);
    expect(env.stdout.toString()).toStartWith("Exemplos do manual de git-commit (tldr-pages)");
    const both = run([...args, "--manuais", MINI_FILE], undefined, { SMOLMOE_MANUAIS: join(work.path, "nao-existe.smman") });
    expect(both.code).toBe(0);
  });

  test("--shell picks the platform's page, installed or not", () => {
    const q = "como usar o shutdown?";
    const windows = search(q, "--shell", "pwsh"), posix = search(q, "--shell", "bash");
    expect(windows.code).toBe(0);
    expect(windows.stdout.toString()).toContain("```powershell\n");
    expect(windows.stdout.toString()).toContain("shutdown /s");
    expect(posix.code).toBe(0);
    expect(posix.stdout.toString()).toContain("```bash\n");
    expect(posix.stdout.toString()).toContain("shutdown -h now");
  });

  test("no page: exit code 2, empty stdout, a clear message; the command book does not answer instead", () => {
    for (const q of ["qual a capital da França?", "como ver o espaço livre em disco?"]) {
      const r = search(q, "--shell", "bash");
      expect(r.code).toBe(2);
      expect(r.stdout.length).toBe(0);
      expect(r.stderr).toContain("nenhum trecho dos manuais");
    }
  });

  test("nothing runs, nothing is read from stdin, no file is written", () => {
    const dir = join(work.path, "nada-roda");
    mkdirSync(dir);
    const r = runWithInput(["--buscar-manual", "--manuais", MINI_FILE, "--shell", "bash", "--prompt",
      "como usar o tar? $(touch MARCADOR) `touch MARCADOR`; touch MARCADOR"], "!touch MARCADOR\n/rodar\n", undefined, dir);
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toStartWith("Exemplos do manual de tar");
    expect(readdirSync(dir)).toEqual([]);
  });

  test("an executable with a model inside answers the same, without the model", () => {
    const fx = writeFixture(join(work.path, "fx"));
    const app = join(work.path, `app${EXE_SUFFIX}`);
    const made = run(["--model", fx.model, "--config", fx.config, "--tokenizer", fx.tokenizer, "--exe", BINARY, "--out", app],
      BUNDLE_BINARY);
    if (made.code !== 0) throw new Error(made.stderr);
    const args = ["--buscar-manual", "--manuais", MINI_FILE, "--shell", "bash", "--prompt"];
    const found = run([...args, TAR], app);
    expect(found.stderr).toBe(""); /* a model run prints its statistics here */
    expect(found.code).toBe(0);
    expect(found.stdout.toString()).toMatch(TAR_BLOCK);
    expect(run([...args, "qual a capital da França?"], app).code).toBe(2);
    expect(run(["--buscar-manual", "--prompt", TAR], app).code).toBe(1);
  });
});

describe("--buscar-manual by intent", () => {
  const file = join(work.path, "intencao.smman");
  writeFileSync(file, "SMMAN1\tx\t4\t4\t2\t0\t1\t10\t1\n!a\n~b\t5\n~cach\t50\n" +
    "@docker-buildx-prune\tcommon\tn\td\n-cach\tCache\n\tdocker buildx prune\n" +
    "@free\tlinux\t\td\n-b\tMem\n\tfree -h\n" +
    "@unzip\tcommon\tn\td\n-b\tExtrai\n\tunzip a.zip\n" +
    "@zip\tcommon\tn\td\n-b\tCompacta\n\tzip a.zip b\n");
  const ask = (q: string) => run(["--buscar-manual", "--manuais", file, "--shell", "bash", "--prompt", q]);

  test("a page that is not safe to find by name", () => {
    expect(ask("No Linux, quanta memória ram está livre?").stdout.toString()).toContain("\nfree -h\n");
  });

  test("zip in passing is not the zip command; asked about, it is", () => {
    expect(ask("como extrair um arquivo zip?").stdout.toString()).toContain("\nunzip a.zip\n");
    expect(ask("como usar o zip?").stdout.toString()).toContain("\nzip a.zip b\n");
  });

  test("a question that only reads does not get a prune; one that cleans does", () => {
    expect(ask("como ver o cache do docker?").code).toBe(2);
    expect(ask("como limpar o cache do docker?").stdout.toString()).toContain("\ndocker buildx prune\n");
  });

  test("an action the question forbids is not what it asks for", () => {
    for (const q of [
      "No Linux, quero verificar a memória livre sem usar docker buildx prune.",
      "Qual comando mostra a memória livre no Linux sem limpar o cache?",
      "Não execute docker buildx prune; como ver a memória livre no Linux?",
    ]) {
      const out = ask(q).stdout.toString();
      expect(out).toContain("\nfree -h\n");
      expect(out).not.toContain("prune");
    }
    expect(ask("como ver o cache sem usar docker buildx prune?").code).toBe(2);
    expect(ask("como ver a memória livre no Linux sem usar o free?").code).toBe(2);
  });

  test("a command named outside such a clause is still found", () => {
    expect(ask("como usar o docker buildx prune?").stdout.toString()).toContain("\ndocker buildx prune\n");
  });
});

describe("--buscar-manual by topic", () => {
  /* aws-x has the most words of every question: without topics it would win them all. */
  const file = join(work.path, "topicos.smman");
  writeFileSync(file, "SMMAN1\tx\t7\t7\t6\t0\t1\t10\t1\n!a\n~arquiv\t20\n~compar\t20\n~disc\t20\n~divid\t20\n" +
    "~format\t20\n~sincro\t20\n" +
    "@ar\tcommon\tn\td\n-arquiv\tCria\n\tar rcs lib.a b.o\n" +
    "@aws-x\tcommon\tn\td\n-arquiv compar disc divid format sincro\tNuvem\n\taws x\n" +
    "@diff\tcommon\tn\td\n-compar\tCompara\n\tdiff a b\n" +
    "@expand-archive\twindows\tn\td\n-arquiv\tExtrai\n\tExpand-Archive a.zip\n" +
    "@get-content\twindows\tn\td\n-arquiv\tMostra\n\tGet-Content a.txt\n" +
    "@unzip\tcommon\tn\td\n-arquiv\tExtrai\n\tunzip a.zip\n" +
    "@zip\tcommon\tn\td\n-arquiv\tCompacta\n\tzip a.zip b\n");
  const ask = (q: string, shell = "bash", ...extra: string[]) =>
    run(["--buscar-manual", "--manuais", file, "--shell", shell, "--prompt", q, ...extra]);

  test("a clear topic keeps the pages of other topics out", () => {
    expect(ask("como comparar dois arquivos?").stdout.toString()).toContain("\ndiff a b\n");
  });

  test("a clear topic with no page of its own finds nothing", () => {
    expect(ask("como formatar o disco?").code).toBe(2);
  });

  test("without a clear topic, or with another subject named, every page is searched", () => {
    expect(ask("como sincronizar arquivos?").stdout.toString()).toContain("\naws x\n");
    expect(ask("como dividir arquivos do bucket?").stdout.toString()).toContain("\naws x\n");
  });

  test("a command named wins over the topic", () => {
    expect(ask("como formatar o disco com o diff?").stdout.toString()).toContain("\ndiff a b\n");
  });

  test("ar is a command only when meant as one", () => {
    for (const q of ["Como o ar quente faz o balão subir?", "como usar o ar condicionado?", "o ar está seco hoje"])
      expect(ask(q).code).toBe(2);
    for (const q of ["ar", "como usar o ar?", "o que faz o comando ar?", "como criar uma biblioteca estática com o ar?"])
      expect(ask(q).stdout.toString()).toContain("\nar rcs lib.a b.o\n");
  });

  test("lê, in PowerShell, is Get-Content", () => {
    for (const q of ["qual comando do PowerShell lê o conteúdo de um arquivo?", "o que lê um arquivo no PowerShell?",
      "como ler no PowerShell o conteúdo de um arquivo?"])
      expect(ask(q, "pwsh").stdout.toString()).toContain("\nGet-Content a.txt\n");
  });

  test("taking files out of a .zip is unzip; taking the .zip out of a folder is not", () => {
    for (const q of ["como extrair arquivos de .zip?", "como tirar arquivos de .zip?", "como tirar os arquivos de um fotos.zip?"])
      expect(ask(q).stdout.toString()).toContain("\nunzip a.zip\n");
    expect(ask("como tirar o arquivo .zip da pasta?").stdout.toString()).not.toContain("\nunzip a.zip\n");
  });
});

describe("--buscar-manual by action and object: git, SQL and the system", () => {
  const file = join(work.path, "acao-objeto.smman");
  const pages = [
    ["drop-table", "postgres", "DROP TABLE t;"], ["explain", "postgres", "EXPLAIN SELECT 1;"],
    ["get-service", "windows", "Get-Service a"], ["git", "common", "git --version"], ["git-branch", "common", "git branch"],
    ["git-commit", "common", "git commit"], ["git-diff", "common", "git diff"], ["git-log", "common", "git log"],
    ["git-status", "common", "git status"], ["gzip", "common", "gzip -d a.gz"], ["lsblk", "linux", "lsblk"],
    ["pwd", "common", "pwd"], ["select", "postgres", "SELECT * FROM t;"],
  ];
  /* SMMAN2, with a source in each page record: version 1 refuses the postgres pages. */
  writeFileSync(file, `SMMAN2\tx\t${pages.length}\t${pages.length}\t1\t0\t1\t10\t1\n!a\n~b\t5\n` +
    pages.map(([name, platform, cmd]) => `@${name}\t${platform}\tn\ttldr-pages\td\n-b\tExemplo\n\t${cmd}\n`).join(""));
  const page = (q: string) => {
    const r = run(["--buscar-manual", "--manuais", file, "--shell", "bash", "--prompt", q]);
    return r.code === 0 ? /^Exemplos do manual de (\S+)/.exec(r.stdout.toString())?.[1] : r.code;
  };
  const cases = (name: string, list: [string, string | number][]) =>
    test(name, () => {
      for (const [q, expected] of list) expect([q, page(q)]).toEqual([q, expected]);
    });

  cases("git as the place: the page of what is looked at", [
    ["No Git, como saber se a árvore de trabalho está limpa?", "git-status"],
    ["Como listar no git os arquivos modificados?", "git-status"],
    ["Com o git, como ver o histórico do projeto?", "git-log"],
    ["No git, mostre os últimos 5 commits", "git-log"],
    ["Como listar no git as ramificações locais?", "git-branch"],
    ["No Git, como ver as mudanças linha a linha?", "git-diff"],
    ["No git, como ver as alterações não preparadas?", "git-diff"],
  ]);

  cases("git itself, a full command, or a change: not a reading page", [
    ["como usar o git?", "git"],
    ["como usar o git commit para ver o histórico?", "git-commit"],
    ["No git, qual comando limpa a árvore de trabalho?", "git"],
    ["No git, como excluir ramificações locais?", "git"],
    ["No git, como descartar as alterações não preparadas?", "git"],
    ["quais as diferenças entre git e svn?", "git"],
  ]);

  cases("without git named, nothing is assumed", [["como ver o histórico de commits recentes?", 2]]);

  cases("SQL: rows, plan and table", [
    ["No PostgreSQL, como ler as linhas de uma tabela?", "select"],
    ["No PostgreSQL, como ver o plano de execução de uma consulta?", "explain"],
    ["No PostgreSQL, qual comando remove uma tabela?", "drop-table"],
    ["No PostgreSQL, como excluir as linhas de uma tabela?", 2],
    ["No SQL Server, como ver o plano de execução de uma consulta?", 2],
  ]);

  cases("the system", [
    ["No Linux, como mostrar o caminho da pasta atual?", "pwd"],
    ["No Linux, como listar os dispositivos de bloco?", "lsblk"],
    ["No Linux, como listar os discos com suas partições?", "lsblk"],
    ["No Windows, qual o estado de um serviço?", "get-service"],
    ["como descompactar um arquivo .gz?", "gzip"],
  ]);
});

describe("--buscar-manual --modo-manuais", () => {
  const HIDDEN = "como listar todos os arquivos ocultos?";
  const mode = (prompt: string, name: string) => search(prompt, "--shell", "bash", "--modo-manuais", name);

  test("the default is preciso", () => {
    for (const q of [TAR, HIDDEN]) {
      const plain = search(q, "--shell", "bash");
      expect(plain.code).toBe(0);
      expect(mode(q, "preciso")).toEqual(plain);
    }
  });

  test("rapido: one example of the command named", () => {
    const r = mode(TAR, "rapido");
    expect(r.stderr).toBe("");
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toMatch(TAR_BLOCK);
    expect(r.stdout.toString().match(/^tar /gm)).toHaveLength(1);
  });

  test("rapido: the page's example closest to the question; the first without evidence, and the first of equals", () => {
    for (const [q, command] of [
      ["como listar arquivos ocultos com o ls?", "ls -a"], /* the page's second */
      ["como usar o ls?", "ls -1"],                        /* "usando" in a later example is not evidence */
      ["ls", "ls -1"],
      ["como usar o ls com tamanho?", "ls -la"],           /* three examples tie */
    ] as const) {
      const r = mode(q, "rapido");
      expect(r.code).toBe(0);
      expect(r.stdout.toString()).toStartWith("Exemplos do manual de ls (tldr-pages)");
      expect(r.stdout.toString().match(/^ls .*$/gm)).toEqual([command]);
    }
  });

  test("rapido does not search by task; preciso does", () => {
    const fast = mode(HIDDEN, "rapido");
    expect(fast.code).toBe(2);
    expect(fast.stdout.length).toBe(0);
    expect(mode(HIDDEN, "preciso").stdout.toString()).toContain("\nls -a\n");
  });
});

describe("--buscar-manual refusals (exit code 1, empty stdout)", () => {
  const refused = (args: readonly string[], message: string) => {
    const r = run(args);
    expect(r.code).toBe(1);
    expect(r.stdout.length).toBe(0);
    expect(r.stderr).toContain(message);
  };

  test("no question, or a blank one", () => {
    refused(["--buscar-manual", "--manuais", MINI_FILE], "needs a question");
    for (const blank of ["", "  \t\n"]) refused(["--buscar-manual", "--manuais", MINI_FILE, "--prompt", blank], "needs a question");
  });

  test("no manuals file given", () => {
    refused(["--buscar-manual", "--prompt", TAR], "needs a manuals file");
  });

  test("an unknown --shell", () => {
    refused(["--buscar-manual", "--manuais", MINI_FILE, "--prompt", TAR, "--shell", "nada"], "shell desconhecido");
  });

  test("an unknown --modo-manuais", () => {
    refused(["--buscar-manual", "--manuais", MINI_FILE, "--prompt", TAR, "--modo-manuais", "nada"], "must be preciso or rapido");
  });

  test("rapido still checks the file: truncated, or with text that would close the block", () => {
    const text = readFileSync(MINI_FILE, "utf8");
    const broken = (name: string, content: string, message: string) => {
      const path = join(work.path, name);
      expect(content).not.toBe(text);
      writeFileSync(path, content);
      refused(["--buscar-manual", "--modo-manuais", "rapido", "--manuais", path, "--prompt", TAR], message);
    };
    broken("truncado.smman", text.slice(0, text.lastIndexOf("\n\t") + 1), "do not match its header");
    broken("malformado.smman", text.replace("\n\ttar tvf ", "\n\ttar ``` "), "malformed manuals record");
  });

  const out = join(work.path, "saida");
  for (const extra of [
    ["--manual"], ["--check-commands", MINI_FILE], ["--chat"], ["--interactive"], ["-i"], ["--tokenize-only"], ["--perplexity"],
    ["qwen"], ["--model", "qwen"], ["--config", "c.ini"], ["--tokenizer", "t.qbp"], ["--prompt-file", MINI_FILE],
    ["--stats", out], ["--trace", out], ["--token-ids", out], ["--prefix-cache", out],
    ["--shell-escape"], ["--book"], ["--tokens", "5"],
  ]) {
    test(`with ${extra.join(" ").replace(work.path, "TMP").replace(ROOT, "ROOT")}, before or after it`, () => {
      const base = ["--buscar-manual", "--manuais", MINI_FILE, "--prompt", TAR];
      refused([...base, ...extra], `not ${extra[0]}`);
      refused([...extra, ...base], `not ${extra[0]}`);
      expect(existsSync(out)).toBe(false);
    });
  }

  test("a file that is missing or is not a manuals file", () => {
    const bad = join(work.path, "ruim.smman");
    writeFileSync(bad, "isto não é um manual\n");
    refused(["--buscar-manual", "--manuais", bad, "--prompt", TAR], "not a manuals file");
    const missing = join(work.path, "nao-existe.smman");
    refused(["--buscar-manual", "--manuais", missing, "--prompt", TAR], "nao-existe.smman");
    const env = run(["--buscar-manual", "--prompt", TAR], undefined, { SMOLMOE_MANUAIS: bad });
    expect(env.code).toBe(1);
    expect(env.stderr).toContain("not a manuals file");
  });
});
