/**
 * The command manuals (scripts/manuais, src/manual.c): the tldr-pages reader,
 * the generator (the C tests' file is what it makes from the mini tldr in
 * tests/fixtures/manuais), and the binary putting a manual's examples before a
 * --chat prompt (--manuais, SMOLMOE_MANUAIS). The prompt checks need only the
 * Dolphin tokenizer and are skipped without it.
 */
import { describe, expect, test } from "bun:test";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

import { argumentos, avisos, type Braco, certa, comparar, decidir, ordens, type Pergunta, type Resposta } from "../scripts/manuais/eval";
import { auditarOrdem, decidirJanela } from "../scripts/manuais/avaliacao";
import { alvoDoApelido, buscavelPeloNome, gerar, lerTldr, palavrasDoPortugues, radicais, resolverApelidos } from "../scripts/manuais/gen";
import { comandoLimpo, lerPagina, traduzir } from "../scripts/manuais/tldr";
import { bundledModel, modelArgs, ROOT, run, tempDir } from "./support/run";

const MINI = join(ROOT, "tests", "fixtures", "manuais");
const MINI_FILE = join(MINI, "mini.smman");
const dolphin = bundledModel("dolphin3.0-llama3.2-1b", "tokenizer.qbp");

const PAGINA = `# nmap

> Network exploration tool and security / port scanner.
> More information: <https://nmap.org/book/man.html>.

- Scan the top 1000 ports of a remote host with various [v]erbosity levels:

\`nmap {{[-v|--verbose]}} {{ip_or_hostname}}\`

- Run a ping sweep over an entire subnet or individual hosts very aggressively:

\`nmap {{-T5}} {{[-sn|--ping-scan]}} {{192.168.0.0/24}}\`
`;

describe("tldr-pages", () => {
  test("a page: name, description without the links, examples without mnemonics and placeholders", () => {
    const p = lerPagina(PAGINA)!;
    expect(p.nome).toBe("nmap");
    expect(p.descricao).toBe("Network exploration tool and security / port scanner");
    expect(p.exemplos).toEqual([
      { descricao: "Scan the top 1000 ports of a remote host with various verbosity levels", comando: "nmap -v <ip_or_hostname>",
        forma: "nmap -v {}" },
      { descricao: "Run a ping sweep over an entire subnet or individual hosts very aggressively",
        comando: "nmap -T5 -sn 192.168.0.0/24", forma: "nmap -T5 -sn {}" },
    ]);
  });

  test("placeholders", () => {
    expect(comandoLimpo("tar {{[-x|--extract]}} {{[-f|--file]}} {{path/to/file.tar}}")).toBe("tar -x -f <path/to/file.tar>");
    expect(comandoLimpo("kill {{1|2|9}} {{pid}}")).toBe("kill 1 pid");
    expect(comandoLimpo("ssh {{username}}@{{remote_host}}")).toBe("ssh username@<remote_host>");
  });

  test("Portuguese descriptions on a page that lines up", () => {
    const en = lerPagina(PAGINA)!;
    const pt = lerPagina(PAGINA.replace("Scan the top", "Escaneia as").replace("Run a ping", "Executa um ping"))!;
    const t = traduzir(en, pt);
    expect(t.traduzida).toBe(true);
    expect(t.pagina.exemplos[0]!.descricao).toStartWith("Escaneia as");
    expect(t.pagina.exemplos[0]!.comando).toBe(en.exemplos[0]!.comando);
    expect(traduzir(en, null).pagina).toEqual(en);
  });

  const APT_EN = ["# apt", "", "> Package manager.", "", "- Search for a package:", "", "`apt search {{package}}`", "",
    "- Install a package:", "", "`sudo apt install {{package}}`", "", "- Remove a package:", "",
    "`sudo apt remove {{package}}`", "", "- Upgrade all packages:", "", "`sudo apt upgrade`", ""].join("\n");
  /* The translation lags: one example fewer and the rest in another order, like tldr's apt page. */
  const APT_PT = ["# apt", "", "> Gerenciador de pacotes.", "", "- Remove um pacote:", "", "`sudo apt remove {{pacote}}`", "",
    "- Atualiza todos os pacotes:", "", "`sudo apt upgrade`", "", "- Instala um pacote:", "",
    "`sudo apt install {{pacote}}`", ""].join("\n");
  const porComando = (en: string, pt: string) =>
    Object.fromEntries(traduzir(lerPagina(en)!, lerPagina(pt)).pagina.exemplos.map((x) => [x.comando, x.descricao]));

  test("each description goes with the example of the same shape, never by position", () => {
    const por = porComando(APT_EN, APT_PT);
    expect(por["sudo apt install package"]).toBe("Instala um pacote");
    expect(por["sudo apt remove package"]).toBe("Remove um pacote");
    expect(por["sudo apt upgrade"]).toBe("Atualiza todos os pacotes");
    expect(por["apt search package"]).toBe("Search for a package"); /* no Portuguese one: English stays */
    const t = traduzir(lerPagina(APT_EN)!, lerPagina(APT_PT));
    expect(t.traduzida).toBe(false);
    expect(t.pagina.exemplos.map((x) => x.comando)).toEqual(lerPagina(APT_EN)!.exemplos.map((x) => x.comando));
  });

  test("another subcommand, or a shape twice on the page, keeps the English description", () => {
    expect(porComando(APT_EN, APT_PT.replace("sudo apt remove", "sudo apt purge"))["sudo apt remove package"])
      .toBe("Remove a package");
    const dupla = APT_PT + "\n- Outra instalação:\n\n`sudo apt install {{pacote}}`\n";
    expect(porComando(APT_EN, dupla)["sudo apt install package"]).toBe("Install a package");
  });

  test("Windows options and literal choices are part of the shape", () => {
    const pagina = (desc: string, cmd: string) => `# powercfg\n\n> x.\n\n- ${desc}:\n\n\`${cmd}\`\n`;
    const en = pagina("List power schemes", "powercfg {{[/L|/list]}}");
    expect(porComando(en, pagina("Estados de suspensão", "powercfg {{[/A|/availablesleepstates]}}"))["powercfg /L"])
      .toBe("List power schemes");
    expect(porComando(en, pagina("Lista os esquemas", "powercfg {{[/L|/list]}}"))["powercfg /L"]).toBe("Lista os esquemas");
    const kill = (desc: string, sinal: string) => `# kill\n\n> x.\n\n- ${desc}:\n\n\`kill -{{${sinal}}} {{pid}}\`\n`;
    expect(porComando(kill("Kill hard", "9|KILL"), kill("Encerra com calma", "15|TERM"))["kill -9 pid"]).toBe("Kill hard");
    /* Every choice counts, not only the one shown; and a number is part of what the example does. */
    expect(porComando(kill("Signals", "1|2|9"), kill("Sinais", "1|3|5"))["kill -1 pid"]).toBe("Signals");
    const head = (desc: string, n: string) => `# head\n\n> x.\n\n- ${desc}:\n\n\`head -n {{${n}}} {{file}}\`\n`;
    expect(porComando(head("First ten", "10"), head("Primeiras cinco linhas", "5"))["head -n 10 file"]).toBe("First ten");
    expect(porComando(head("First ten", "10"), head("Primeiras dez linhas", "10"))["head -n 10 file"])
      .toBe("Primeiras dez linhas");
  });

  test("names a question can say without asking for the command are not found by name", () => {
    expect(buscavelPeloNome("nmap")).toBe(true);
    expect(buscavelPeloNome("git-commit")).toBe(true);
    for (const n of ["date", "time", "host", "hash", "para", "x"]) expect({ n, ok: buscavelPeloNome(n) }).toEqual({ n, ok: false });
  });

  test("an alias page takes its target's examples; one without a target is left out", () => {
    const nxc = lerPagina(PAGINA.replace("# nmap", "# nxc"))!;
    const apelido = lerPagina("# netexec\n\n> This command is an alias of `nxc`.\n\n" +
      "- View documentation for the original command:\n\n`tldr nxc`\n")!;
    expect(alvoDoApelido(apelido)).toBe("nxc");
    expect(alvoDoApelido(nxc)).toBeNull();
    const e = (chave: string, pagina: typeof nxc) => ({ chave, plataforma: "common" as const, pagina, traduzida: false });
    const r = resolverApelidos([e("netexec", apelido), e("nxc", nxc)]);
    expect(r.map((x) => x.chave)).toEqual(["netexec", "nxc"]);
    expect(r[0]!.pagina.exemplos).toEqual(nxc.exemplos);
    expect(r[0]!.pagina.nome).toBe("netexec");
    expect(resolverApelidos([e("netexec", apelido)])).toEqual([]);
  });

  test("stems drop the stopwords of both languages", () => {
    expect(radicais("Escaneia as portas de um host")).toEqual(["escane", "port", "host"]);
    expect(radicais("List all the files")).toEqual(["list", "fil"]);
  });
});

describe("the manuals file", () => {
  test("tests/fixtures/manuais/mini.smman is what gen.ts makes of the mini tldr", () => {
    const made = gerar(lerTldr(join(MINI, "tldr-mini")), "desconhecido", palavrasDoPortugues(join(MINI, "tldr-mini")), 3000);
    expect(readFileSync(MINI_FILE, "utf8")).toBe(made);
  });

  test("a page name the Portuguese descriptions use as a word loses its search by name, and only by that rule", () => {
    const dir = mkdtempSync(join(tmpdir(), "tldr-pt-"));
    try {
      const pagina = (nome: string, desc: string, exemplos: string[]) =>
        `# ${nome}\n\n> ${desc}.\n\n` + exemplos.map((e, i) => `- ${e}:\n\n\`${nome} ${i}\`\n`).join("\n");
      const escrever = (sub: string, nome: string, md: string) => {
        mkdirSync(join(dir, sub, "common"), { recursive: true });
        writeFileSync(join(dir, sub, "common", `${nome}.md`), md);
      };
      /* "nova" is a tool's name and, in Portuguese, the word "new": five times in the translations, never in English. */
      escrever("pages", "nova", pagina("nova", "Cloud client", ["Create a server", "List servers"]));
      escrever("pages", "tar", pagina("tar", "Archiver", ["Create a new archive", "Make a new copy", "Add a new file",
        "Start a new list", "Write a new log"]));
      escrever("pages.pt_BR", "nova", pagina("nova", "Cliente de nuvem", ["Cria um servidor", "Lista servidores"]));
      escrever("pages.pt_BR", "tar", pagina("tar", "Arquivador", ["Cria um arquivo nova", "Faz uma cópia nova",
        "Adiciona uma nova entrada", "Inicia uma lista nova", "Escreve um registro nova"]));
      expect([...palavrasDoPortugues(dir)]).toContain("nova");
      const flag = (smman: string) => smman.split("\n").find((l) => l.startsWith("@nova\t"))!.split("\t")[2];
      const entradas = lerTldr(dir);
      expect(flag(gerar(entradas, "x", new Set(), 1))).toContain("n");
      expect(flag(gerar(entradas, "x", palavrasDoPortugues(dir), 1))).not.toContain("n");
      /* Below either threshold, the rule leaves it alone. */
      expect([...palavrasDoPortugues(dir, 6)]).not.toContain("nova");
      expect([...palavrasDoPortugues(dir, 5, 1e6)]).not.toContain("nova");
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test("records: one header, sorted tables, every example followed by its command", () => {
    const linhas = readFileSync(MINI_FILE, "utf8").trimEnd().split("\n");
    const [tag, , paginas, exemplos] = linhas[0]!.split("\t");
    expect(tag).toBe("SMMAN1");
    expect(linhas.filter((l) => l.startsWith("@")).length).toBe(Number(paginas));
    expect(linhas.filter((l) => l.startsWith("-")).length).toBe(Number(exemplos));
    linhas.forEach((l, i) => { if (l.startsWith("-")) expect(linhas[i + 1]!.startsWith("\t")).toBe(true); });
    for (const p of ["!", "~", "="]) {
      const chaves = linhas.filter((l) => l.startsWith(p)).map((l) => l.slice(1).split("\t")[0]!);
      expect(chaves).toEqual([...chaves].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0)));
    }
  });
});

describe("the blind eval's grading (scripts/manuais/avaliacao.ts)", () => {
  const p: Pergunta = { id: "x", shell: "posix", alvo: "comando", pergunta: "?", obrigatorios: ["\\bnmap\\b", "-p"],
    proibidos: ["masscan"] };
  const bloco = (s: string) => "```bash\n" + s + "\n```\n";

  test("every required and no forbidden pattern, in the code blocks", () => {
    expect(certa(p, bloco("nmap -p 22 host"))).toBe(true);
    expect(certa(p, "Use nmap -p 22 host")).toBe(false); /* no code block */
    expect(certa(p, bloco("nmap -p 22 host\nmasscan host"))).toBe(false);
    expect(certa({ ...p, alvo: "resposta" }, "Use nmap -p 22 host")).toBe(true);
  });

  test("only the final answer counts, and one command must hold every requirement", () => {
    expect(certa(p, "<think>" + bloco("nmap -p 22 host") + "</think>Não sei.")).toBe(false);
    expect(certa(p, "<think>rascunho</think>" + bloco("nmap -p 22 host"))).toBe(true);
    expect(certa(p, "<think>" + bloco("nmap -p 22 host"))).toBe(false); /* the thinking never closed */
    expect(certa({ ...p, alvo: "resposta" }, "<think>nmap -p 22")).toBe(false);
    expect(certa(p, bloco("nmap host") + bloco("ls -p"))).toBe(false); /* split over two blocks */
    expect(certa(p, bloco("nmap host\nls -p"))).toBe(false);           /* two commands of one block */
    expect(certa(p, bloco("nmap \\\n  -p 22 host"))).toBe(true);       /* one command, continued */
    expect(certa(p, bloco("nmap -p 22 host") + bloco("masscan host"))).toBe(false);
    /* one command, not one line: ; && || and a comment split it */
    expect(certa(p, bloco("nmap host; ls -p"))).toBe(false);
    expect(certa(p, bloco("nmap host && ls -p"))).toBe(false);
    expect(certa(p, bloco("nmap host # -p"))).toBe(false);
    expect(certa(p, bloco("sudo true && nmap -p 22 host"))).toBe(true);
    expect(certa(p, bloco("nmap -p 22 host | grep open"))).toBe(true); /* a pipeline stays whole */
    expect(certa(p, bloco('nmap -p 22 "a;b"'))).toBe(true);           /* ; inside quotes */
    /* continuations by shell: a backtick does not continue a POSIX line */
    expect(certa(p, bloco("nmap `\n-p 22 host"))).toBe(false);
    expect(certa({ ...p, shell: "powershell" }, bloco("nmap `\n-p 22 host"))).toBe(true);
  });

  test("each arm's options", () => {
    expect(argumentos("A", "posix", "m.smman")).toEqual(["--shell", "bash"]);
    expect(argumentos("M", "powershell", "m.smman")).toEqual(["--shell", "pwsh", "--manuais", "m.smman"]);
    expect(argumentos("LM", "posix", "m.smman")).toEqual(["--shell", "bash", "--book", "--manuais", "m.smman"]);
  });

  test("the orders balance every pair of arms and do not follow the question's place", () => {
    const ids = Array.from({ length: 120 }, (_, i) => `man-${String(i + 1).padStart(3, "0")}`);
    for (const bracos of [["A", "M"], ["A", "M", "L", "LM"]] as Braco[][]) {
      const o = ordens(ids, bracos);
      for (const x of bracos) for (const y of bracos) {
        if (x === y) continue;
        const antes = ids.filter((id) => o.get(id)!.indexOf(x) < o.get(id)!.indexOf(y)).length;
        expect({ x, y, antes }).toEqual({ x, y, antes: 60 });
      }
      /* Odd and even places (two kinds of question written alternately) get both orders. */
      const pares = ids.filter((_, i) => i % 2 === 0), primeiroA = pares.filter((id) => o.get(id)![0] === "A").length;
      expect(primeiroA).toBeGreaterThan(5);
      expect(primeiroA).toBeLessThan(pares.length - 5);
    }
  });

  test("the runtime's notices, without their parentheses", () => {
    expect(avisos("(manual: tar)\n{}")).toEqual({ manual: "tar", livro: null });
    expect(avisos("(livro de comandos: ip, dns)\n")).toEqual({ manual: null, livro: "ip, dns" });
    expect(avisos("nada")).toEqual({ manual: null, livro: null });
  });

  const perguntas: Pergunta[] = Array.from({ length: 120 }, (_, i) => ({ ...p, id: `q${i}` }));
  const H = "conjunto";
  const origem = { conjunto: H, binario: "b", manuais: null, modelo: "m", config: "c", tokenizador: "t", tokens: 200 };
  const resp = (id: string, braco: Braco, certaR: boolean, segundos = 10): Resposta => ({ ...origem,
    manuais: braco.includes("M") ? "h" : null, id, braco, posicao: 0,
    resposta: certaR ? bloco("nmap -p 1 h") : "não sei", manual: null, livro: null, prompt_tokens: 1, segundos });
  const braco = (b: Braco, f: (i: number) => boolean) => perguntas.map((q, i) => resp(q.id, b, f(i)));

  test("a comparison needs every question once, of its arm, from one origin and the set read now", () => {
    const a = braco("A", () => false);
    expect(() => comparar(perguntas, H, perguntas.slice(0, 5).map((q) => resp(q.id, "M", true)), a)).toThrow(/faltam 115/);
    expect(() => comparar(perguntas, H, [...braco("M", () => true), resp("q0", "M", true)], a)).toThrow(/repetida/);
    expect(() => comparar(perguntas, H, braco("M", () => true).map((r) => ({ ...r, binario: "outro" })), a))
      .toThrow(/diferentes/);
    expect(() => comparar(perguntas, H, [resp("q0", "LM", true), ...braco("M", () => true).slice(1)], a))
      .toThrow(/outro braço/);
    /* The same ids and answers, but the rubric (the set) changed since: refused. */
    expect(() => comparar(perguntas, "outro conjunto", braco("M", () => true), a)).toThrow(/outra versão/);
  });

  test("it names what was fixed and broken, and wins only with p < 0.05 and at most twice the time", () => {
    const a = braco("A", (i) => i < 50);
    const m = braco("M", (i) => i < 70 && i !== 3);
    const c = comparar(perguntas, H, m, a);
    expect(c.conserta.length).toBe(20);
    expect(c.quebra).toEqual(["q3"]);
    expect(c.p).toBeLessThan(0.05);
    expect(c.ganha).toBe(true);
    expect(decidir([c])).toBe(true);
    const lento = comparar(perguntas, H, m.map((r) => ({ ...r, segundos: 25 })), a);
    expect(lento.razaoTempo).toBeCloseTo(2.5);
    expect(lento.ganha).toBe(false);
    expect(decidir([lento])).toBe(false);
  });

  test("a record with a missing or impossible field is refused before any comparison", () => {
    const a = braco("A", () => false), m = braco("M", (i) => i < 5);
    const estraga = (campo: Partial<Record<keyof Resposta, unknown>>) => m.map((r) => ({ ...r, ...campo }) as Resposta);
    expect(() => comparar(perguntas, H, estraga({ segundos: null }), a)).toThrow(/tempo inválido/);
    expect(() => comparar(perguntas, H, estraga({ segundos: 0 }), a)).toThrow(/tempo inválido/);
    expect(() => comparar(perguntas, H, estraga({ manuais: null }), a)).toThrow(/manuais ausente/);
    expect(() => comparar(perguntas, H, estraga({ modelo: undefined }), a)).toThrow(/falta modelo/);
    expect(() => comparar(perguntas, H, estraga({ posicao: 1.5 }), a)).toThrow(/posicao inválido/);
    expect(() => comparar(perguntas, H, estraga({ plano: 2 }), a)).toThrow(/plano/);
  });

  test("the run order is audited: every answer at its arm's place in the planned order", () => {
    const plano = ["A", "M"] as Braco[];
    const o = ordens(perguntas.map((q) => q.id), plano);
    const naOrdem = (b: Braco) => perguntas.map((q) => ({ ...resp(q.id, b, false), posicao: o.get(q.id)!.indexOf(b) }));
    expect(() => auditarOrdem(perguntas, new Map([["A", naOrdem("A")], ["M", naOrdem("M")]]))).not.toThrow();
    /* one run of A alone, then one of M alone: every position 0 */
    expect(() => auditarOrdem(perguntas, new Map([["A", braco("A", () => false)], ["M", braco("M", () => false)]])))
      .toThrow(/fora da ordem planejada/);
    /* plan 2 records its list; a resumed run with another list mixes plans */
    const com = (b: Braco, l: string) => naOrdem(b).map((r) => ({ ...r, plano: 2, bracos: l }));
    expect(() => auditarOrdem(perguntas, new Map([["A", com("A", "A,M")], ["M", com("M", "A,M,L")]])))
      .toThrow(/planos diferentes/);
    expect(() => auditarOrdem(perguntas, new Map([["A", com("A", "A,M,M")], ["M", com("M", "A,M,M")]])))
      .toThrow(/repetido/);
  });

  test("the window's decision is M against A alone: the book's contrast never speaks for it", () => {
    const a = braco("A", () => false), m = braco("M", () => false);
    const l = braco("L", () => false), lm = braco("LM", (i) => i < 10);
    const cs = [comparar(perguntas, H, m, a), comparar(perguntas, H, lm, l)];
    expect(decidir(cs)).toBe(true);        /* the terminal chat, with the book: LM against L won */
    expect(decidirJanela(cs)).toBe(false); /* the window has no book */
    expect(decidirJanela([cs[1]!])).toBe(null);
  });

  test("the book's gain never turns the manuals on: LM against A does not decide", () => {
    const a = braco("A", () => false), m = braco("M", () => false);
    const l = braco("L", (i) => i < 5), lm = braco("LM", (i) => i < 5);
    const lmA = comparar(perguntas, H, lm, a);
    expect(lmA.ganha).toBe(true); /* 5 fixed, none broken: p = 1/32 */
    expect(decidir([comparar(perguntas, H, m, a), comparar(perguntas, H, lm, l), lmA])).toBe(false);
  });
});

describe.skipIf(!dolphin)("--manuais in the binary (Dolphin tokenizer)", () => {
  const tok = () => [...modelArgs(dolphin!).slice(2), "--context", 1024, "--tokenize-only", "--chat"];

  test("a named command's examples go before a --chat prompt and stderr names the manual", () => {
    const q = "como usar o nmap para escanear as portas?";
    const got = run([...tok(), "--manuais", MINI_FILE, "--prompt", q]);
    expect(got.code).toBe(0);
    expect(got.stderr).toContain("(manual: nmap)");
    const out = got.stdout.toString();
    expect(out).toContain("Exemplos do manual de nmap (tldr-pages)");
    expect(out.indexOf("Exemplos do manual")).toBeLessThan(out.indexOf(q));
  });

  test("SMOLMOE_MANUAIS does the same; without either the prompt goes as written", () => {
    const q = "como usar o nmap?";
    const env = run([...tok(), "--prompt", q], undefined, { SMOLMOE_MANUAIS: MINI_FILE });
    expect(env.stdout.toString()).toContain("Exemplos do manual de nmap");
    const plain = run([...tok(), "--prompt", q]);
    expect(plain.stdout.toString()).not.toContain("Exemplos do manual");
  });

  test("a file that is not a manuals file stops with a clear error", () => {
    const dir = tempDir("manuais");
    try {
      const bad = join(dir.path, "ruim.smman");
      writeFileSync(bad, "isto não é um manual\n");
      const got = run([...tok(), "--manuais", bad, "--prompt", "oi"]);
      expect(got.code).not.toBe(0);
      expect(got.stderr).toContain("not a manuals file");
    } finally {
      dir.dispose();
    }
  });
});
