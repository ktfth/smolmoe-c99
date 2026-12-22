/**
 * The command book (scripts/cmdcheck/livro.json) and its search
 * (scripts/cmdcheck/livro.ts): the book's shape, what the search finds for
 * everyday phrasing and for questions with nothing to do with maintenance,
 * and that the command check finds nothing invented in the book's examples.
 * Each catalog is checked on its own system: PowerShell on Windows, the GNU
 * list on Linux (and in Git Bash), the macOS list on macOS. Elsewhere the
 * local manual would judge the wrong tools, so that check is skipped, not
 * relaxed. Needs no weights.
 */
import { afterAll, describe, expect, test } from "bun:test";
import { writeFileSync } from "node:fs";
import { join } from "node:path";

import { buscar, type Catalogo, catalogo, carregar, palavras, prefixo, stem } from "../scripts/cmdcheck/livro";
import { run, tempDir } from "./support/run";

const livro = carregar();
const WINDOWS = process.platform === "win32";
const MACOS = process.platform === "darwin";
const SLOW = 120_000;

const work = tempDir("livro");
afterAll(() => work.dispose());

describe("livro de comandos", () => {
  test("every task is well formed and ids are unique", () => {
    expect(new Set(livro.tarefas.map((t) => t.id)).size).toBe(livro.tarefas.length);
    expect(livro.tarefas.length).toBeGreaterThanOrEqual(50);
    for (const t of livro.tarefas) {
      expect(t.frases.length).toBeGreaterThanOrEqual(3);
      expect(Object.keys(t).sort()).toEqual(["frases", "id", "linux", "macos", "powershell"]);
      expect(t.powershell.length + t.linux.length + t.macos.length).toBeGreaterThan(0);
      /* Every example says what it does, after "  # ". */
      for (const line of [...t.powershell, ...t.linux, ...t.macos]) expect(line).toMatch(/\S {2}# \S/);
    }
  });

  test("the stem joins the forms of a word and keeps different words apart", () => {
    expect(stem("reiniciar")).toBe(stem("reinicie"));
    expect(stem("ocupam")).toBe(stem("ocupa"));
    expect(stem("subir")).toBe(stem("subo"));
    expect(stem("servicos")).toBe(stem("servico"));
    expect(stem("servico")).not.toBe(stem("servidor"));
    expect(palavras("Como vejo, no PowerShell, o espaço do disco?")).toEqual([stem("espaco"), stem("disco")]);
  });

  const casos: readonly [string, Catalogo, string][] = [
    ["meu HD tá lotado, como descubro o que ocupa espaço?", "linux", "pasta-grande"],
    ["meu HD tá lotado, como descubro o que ocupa espaço?", "macos", "pasta-grande"],
    ["o nginx caiu, como subo ele de novo?", "linux", "servico-reiniciar"],
    ["tem como saber qual app tá prendendo a porta 3000?", "powershell", "porta-em-uso"],
    ["esqueci a senha do usuário joao, como redefino?", "linux", "senha-usuario"],
    ["quero que o script rode toda segunda às 8h", "linux", "tarefas-agendadas"],
    ["quero que o script rode toda segunda às 8h", "macos", "tarefas-agendadas"],
    ["quanto de memória está em uso?", "macos", "memoria"],
    ["quais processos estão usando mais cpu?", "macos", "cpu-processos"],
    ["o pc tá muito lento", "powershell", "cpu-processos"],
    ["como removo o pacote apache2 e as configurações?", "linux", "remover-programa"],
    ["preciso criar um zip da pasta Documentos", "powershell", "compactar"],
    ["como sei se o firewall está ligado?", "powershell", "firewall"],
  ];
  for (const [pergunta, shell, id] of casos) {
    test(`acha ${id}: ${pergunta}`, () => {
      expect(buscar(livro, pergunta, shell).map((a) => a.tarefa.id)).toContain(id);
    });
  }

  for (const pergunta of ["Qual a capital da França?", "Me conta uma piada", "Como faço um bolo de cenoura?",
    "Escreva um poema sobre o mar", "Quanto é 2 mais 2?", "Oi, tudo bem?"]) {
    test(`não acha nada: ${pergunta}`, () => {
      for (const c of ["linux", "macos", "powershell"] as const) expect(buscar(livro, pergunta, c)).toEqual([]);
      expect(prefixo([], "linux")).toBe("");
    });
  }

  test("at most two tasks, and only the shell's commands go in the prompt", () => {
    const achados = buscar(livro, "Como vejo o espaço livre de cada disco?", "linux");
    expect(achados.length).toBeGreaterThan(0);
    expect(achados.length).toBeLessThanOrEqual(2);
    const p = prefixo(achados, "linux");
    expect(p).toContain("```bash\ndf -h");
    expect(p).not.toContain("Get-Volume");
  });

  test("a POSIX shell gets the macOS list on macOS and the GNU list elsewhere, Git Bash included", () => {
    expect(catalogo("posix", "darwin")).toBe("macos");
    expect(catalogo("posix", "linux")).toBe("linux");
    expect(catalogo("posix", "win32")).toBe("linux");
    expect(catalogo("powershell", "darwin")).toBe("powershell");
  });

  /* Runs everywhere, so a Linux CI also catches a GNU-only line in the macOS list. */
  test("the macOS list has none of the GNU or Linux-host tools macOS lacks", () => {
    const GNU = [/--max-depth/, /\bps\b[^|#]*--sort/, /\bfree\b/, /\bsystemctl\b/, /\bjournalctl\b/, /\bapt(-get|-cache|-mark)?\b/,
      /\bdpkg\b/, /\bip (addr|route|link)\b/, /\bss -/, /\blsblk\b/, /\bresolvectl\b/, /\bsha256sum\b/, /\buptime -[ps]\b/,
      /\bpgrep -a\b/, /\bhostnamectl\b/, /\btimedatectl\b/, /\bufw\b/, /\bdmesg -T\b/, /\bfindmnt\b/, /\/proc\//, /\/sys\//];
    for (const t of livro.tarefas) for (const line of t.macos) for (const re of GNU)
      expect({ id: t.id, line, gnu: re.test(line.split("  # ")[0]!) }).toEqual({ id: t.id, line, gnu: false });
  });

  test("macOS: GNU options are replaced, and tasks with no checked example are not offered", () => {
    const pasta = buscar(livro, "quais pastas ocupam mais espaço?", "macos");
    expect(pasta[0]?.tarefa.id).toBe("pasta-grande");
    const p = prefixo(pasta.slice(0, 1), "macos");
    expect(p).toStartWith("Comandos reais que costumam resolver isso (bash no macOS):\n```bash\n");
    expect(p).toContain("du -xh -d 1 /");
    expect(p).not.toContain("--max-depth");
    expect(prefixo(pasta.slice(0, 1), "linux")).toContain("--max-depth=1");
    const mem = prefixo(buscar(livro, "quanto de memória está em uso?", "macos"), "macos");
    expect(mem).toContain("ps aux -m");
    expect(mem).not.toMatch(/--sort|free -h/);
    /* Linux-only tasks (systemd units, apt) have no macOS list: never offered there. */
    for (const id of ["servico-reiniciar", "servico-boot", "pacote-quebrado", "segurar-pacote", "repositorio", "wsl"]) {
      expect(livro.tarefas.find((t) => t.id === id)!.macos).toEqual([]);
    }
    for (const q of ["o nginx caiu, como subo ele de novo?", "como seguro a versão de um pacote no apt?", "como entro no wsl?"])
      expect(buscar(livro, q, "macos").map((a) => a.tarefa.id)).not.toContainAnyValues(["servico-reiniciar", "segurar-pacote", "wsl"]);
  });

  /* The book's own examples through the command check, a few tasks at a time
   * (one PowerShell answer holds a reply, not the whole book). */
  const grupos = (shell: Catalogo): string[][] => {
    const out: string[][] = [];
    const tarefas = livro.tarefas.filter((t) => t[shell].length);
    for (let i = 0; i < tarefas.length; i += 8) out.push(tarefas.slice(i, i + 8).flatMap((t) => t[shell]));
    return out;
  };
  const conferir = (shell: Catalogo, lines: readonly string[], i: number, flag: string): string => {
    const file = join(work.path, `${shell}-${i}.md`);
    writeFileSync(file, `\`\`\`${shell === "powershell" ? "powershell" : "bash"}\n${lines.join("\n")}\n\`\`\`\n`);
    /* On a loaded machine the shell may take too long to start; the chat then tries again too. */
    for (let tries = 1; ; ++tries) {
      const r = run(["--check-commands", file, "--shell", flag]);
      expect(r.code).toBe(0);
      const out = r.stdout.toString();
      if (tries === 3 || !out.includes("não respondeu")) return out;
    }
  };

  const ps = Bun.which("pwsh") ? "pwsh" : Bun.which("powershell") ? "powershell" : null;
  /* The cmdlets are Windows's (Get-NetAdapter, Get-Volume): elsewhere they are missing for real. */
  test.skipIf(!WINDOWS || ps === null)("nothing invented in the PowerShell examples", () => {
    grupos("powershell").forEach((lines, i) => {
      const out = conferir("powershell", lines, i, ps!);
      expect(out).not.toMatch(/não consegui conferir/);
      /* The programs (winget, rstrui) are those of a desktop Windows, and the CI is a Server; the cmdlets and
       * parameters must exist on both. */
      expect(out).not.toMatch(Bun.which("winget") ? /não achei aqui|não tem o parâmetro/ : /pode ser de um módulo|não tem o parâmetro/);
    });
  }, SLOW);

  const sh = WINDOWS ? (Bun.which("bash") && Bun.which("sh") ? "bash" : null) : Bun.which("sh") ? "sh" : null;
  /* The GNU list against Linux's manuals (or Git Bash's, which has part of the GNU tools but not systemd or apt).
   * A program that is not installed here may be missing; an option or subcommand never is invented. */
  test.skipIf(sh === null || MACOS)("nothing invented in the Linux (GNU) examples", () => {
    grupos("linux").forEach((lines, i) => {
      const out = conferir("linux", lines, i, sh!);
      expect(out).not.toMatch(/não consegui conferir/);
      expect(out).not.toMatch(/não cita (a opção|o subcomando)/);
    });
  }, SLOW);

  /* The macOS list ships with macOS: every program must be here and documented, but third-party tools. */
  const TERCEIROS = new Set(["docker"]);
  test.skipIf(!MACOS || sh === null)("nothing invented or missing in the macOS examples", () => {
    grupos("macos").forEach((lines, i) => {
      const out = conferir("macos", lines, i, sh!);
      expect(out).not.toMatch(/não consegui conferir|sem manual nesta máquina/);
      expect(out).not.toMatch(/não cita (a opção|o subcomando)/);
      const ausentes = [...out.matchAll(/- (\S+): não está no PATH/g)].map((m) => m[1]!).filter((p) => !TERCEIROS.has(p));
      expect(ausentes).toEqual([]);
    });
  }, SLOW);

  test.skipIf(!MACOS || sh === null)("on macOS the GNU list is refused by the local tools (why it is separate)", () => {
    const out = conferir("linux", livro.tarefas.find((t) => t.id === "pasta-grande")!.linux, 99, sh!);
    expect(out).toMatch(/du: o manual desta máquina não cita a opção --max-depth/);
  });
});
