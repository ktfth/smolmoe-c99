/**
 * The Manual mode from the terminal (src/manual.c through smolmoe --manual and
 * the chat's /manual): no weights, one fixed read-only command per question,
 * nothing run, and the ordinary chat left as it was. The router's cases are in
 * tests/test_manual.c; the window's in tests/test_gui_session.cpp.
 */
import { afterAll, describe, expect, test } from "bun:test";
import { existsSync, mkdirSync, readdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { bundledModel, modelArgs, run, runWithInput, tempDir } from "./support/run";

const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const WINDOWS = process.platform === "win32";
const HOST = WINDOWS ? "Windows" : process.platform === "darwin" ? "macOS" : "Linux";
const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const work = tempDir("manual");
afterAll(() => work.dispose());

const ask = (q: string) => {
  const r = run(["--manual", "--prompt", q]);
  expect(r.code).toBe(0);
  return r.stdout.toString();
};
const command = (reply: string) => reply.match(/\n\n {4}(.+)\n\n/)?.[1] ?? null;

describe("smolmoe --manual (no weights)", () => {
  test("--help lists it, and it refuses a model", () => {
    expect(run(["--help"]).stdout.toString()).toContain("--manual");
    const r = run(["--manual", "qwen", "--prompt", "qual a versão do kernel?"]);
    expect(r.code).toBe(1);
    expect(r.stderr).toContain("--manual needs no model");
  });

  test("the host's system unless the question names one, with command, explanation, source", () => {
    const here = ask("qual a versão do kernel?");
    expect(here).toStartWith(`Manual, ${HOST} (este computador):`);
    expect(here).toMatch(/\nExplicação: .+\nOnde digitar: .+\nFonte: .+\nO Manual não executa comandos/);
    const linux = ask("No Ubuntu, quais pastas ocupam mais espaço?");
    expect(linux).toStartWith("Manual, Linux (citado na pergunta):");
    expect(command(linux)).toBe("du -h --max-depth=1 . | sort -h");
    expect(command(ask("No macOS, quais pastas ocupam mais espaço?"))).toBe("du -h -d 1 . | sort -h");
    expect(command(ask("No Windows, quais processos usam mais memória?"))).toStartWith("Get-Process | Sort-Object WorkingSet64");
  });

  test("the reported cases: folders are not taken by the disk rule; disk words alone get no df", () => {
    expect(command(ask("No Linux, como vejo o que está ocupando espaço no disco?"))).toBe("du -h --max-depth=1 . | sort -h");
    expect(ask("No Linux, como vejo o que está ocupando espaço no disco?")).toContain("só a pasta atual");
    for (const q of ["meu disco está lento", "qual o modelo do disco?", "quais drivers do kernel estão carregados?"]) {
      const r = ask(q);
      expect(command(r)).toBeNull();
      expect(r).toContain("fora do Manual");
    }
    expect(ask("Quanto tem de espaço livre no disco e qual o tamanho da pasta?")).toContain("Qual quer consultar primeiro?");
    expect(ask("quais processos estão rodando?")).toContain("CPU ou por memória?");
    expect(ask("como mato o processo que usa mais CPU?")).toContain("Só sugiro comandos que leem");
  });

  test("the same question, the same bytes", () => {
    const q = "quais processos usam mais CPU no Linux?";
    expect(ask(q)).toBe(ask(q));
  });

  test("nothing in the question or the answer runs", () => {
    const dir = join(work.path, "nada-roda");
    mkdirSync(dir);
    const marker = join(dir, "MARCADOR");
    const r = runWithInput(["--manual"], `quais pastas ocupam mais espaço? $(touch ${marker})\n` +
      `!touch ${marker}\n/rodar\nqual a versão do kernel?; touch ${marker}\n/sair\n`, undefined, dir);
    expect(r.code).toBe(0);
    expect(existsSync(marker)).toBe(false);
    expect(readdirSync(dir)).toEqual([]);
  });

  test("interactive: one answer per line, /sair ends, EOF ends", () => {
    const r = runWithInput(["--manual"], "qual a versão do sistema no Linux?\n\nqual a capital da França?\n/sair\nnunca lida\n");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("Manual (sem modelo)");
    const out = r.stdout.toString();
    expect(out).toContain("    cat /etc/os-release\n");
    expect(out).toContain("fora do Manual");
    expect(out).not.toContain("nunca lida");
    expect(runWithInput(["--manual"], "qual a versão do kernel?").code).toBe(0);
  });
});

/* The commands for this system, through the command check: no option or subcommand its manual lacks.
 * Each system checks its own (the GNU list needs Linux's manuals, the cmdlets Windows). */
const ps = Bun.which("pwsh") ? "pwsh" : Bun.which("powershell") ? "powershell" : null;
const sh = !WINDOWS && Bun.which("sh") ? "sh" : null;
test.skipIf(WINDOWS ? ps === null : sh === null)(`the ${HOST} commands are real on this machine`, () => {
  const qs = ["qual a versão do kernel?", "qual a versão do sistema?", "quanto espaço livre tem no disco?",
    "quais pastas ocupam mais espaço?", "qual o tamanho desta pasta?", "quais processos usam mais CPU?",
    "quais processos usam mais memória?"].map((q) => `No ${HOST}, ${q}`);
  const lines = qs.map((q) => command(ask(q)));
  expect(lines.every((l) => l !== null)).toBe(true);
  const file = join(work.path, "comandos.md");
  writeFileSync(file, `\`\`\`${WINDOWS ? "powershell" : "bash"}\n${lines.join("\n")}\n\`\`\`\n`);
  const r = run(["--check-commands", file, "--shell", WINDOWS ? ps! : sh!]);
  expect(r.code).toBe(0);
  const notice = r.stdout.toString();
  expect(notice).not.toMatch(/não cita (a opção|o subcomando)|não tem o parâmetro|não está no PATH|não achei aqui|muda o sistema/);
}, SLOW);

test.skipIf(!qwen)("chat: /manual answers without the model, and other messages still reach it", () => {
  const args = [...modelArgs(qwen!), "-i", "--tokens", 16, "--no-book"];
  const only = runWithInput(args, "/manual No Linux, qual a versão do kernel?\n/sair\n");
  expect(only.code).toBe(0);
  expect(only.stdout.toString()).toContain("    uname -r\n");
  expect(only.stderr).toContain("/manual PERGUNTA responde sem o modelo");
  expect(only.stderr).toMatch(/"generated_tokens":0[,}]/);
  const both = runWithInput(args, "/manual qual a capital da França?\nOi\n/sair\n");
  expect(both.code).toBe(0);
  expect(both.stdout.toString()).toContain("fora do Manual");
  expect(both.stderr).not.toMatch(/"generated_tokens":0[,}]/);
}, SLOW);
