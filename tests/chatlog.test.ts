/**
 * "/ler ARQUIVO [pergunta]" and "/analisar COMANDO" in the chat: what reaches the model, what is refused, and that
 * /analisar follows the rules of "!comando" (opt-in, confirmation in production). The decoding and the choice of
 * lines are in tests/test_logtext.c. Runs the real chat, so it needs the Qwen weights (skipped without them).
 */
import { afterAll, describe, expect, test } from "bun:test";
import { existsSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

import { BINARY, bundledModel, modelArgs, runWithInput, tempDir } from "./support/run";

const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const work = tempDir("chatlog");
afterAll(() => work.dispose());

const WINDOWS = process.platform === "win32";
const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const SHELL = WINDOWS ? "cmd" : "sh";

const chat = (lines: readonly string[], extra: readonly string[] = [], role = "dev", cwd = work.path) => {
  const args = [...modelArgs(qwen!), "--no-tools", "--context", "1024", "--tokens", "8", ...extra];
  const r = runWithInput(args, [...lines, "/sair", ""].join("\n"), BINARY, cwd, { SMOLMOE_ENV: role });
  expect(r.code).toBe(0);
  const stats = JSON.parse(r.stderr.slice(r.stderr.lastIndexOf("{"))) as { prompt_tokens: number; generated_tokens: number };
  return { out: r.stdout.toString(), err: r.stderr, ...stats };
};
const EXEC = ["--shell-escape", "--shell", SHELL];

describe.skipIf(!qwen)("/ler", () => {
  test("a short file goes whole, and the reply comes from the model", () => {
    writeFileSync(join(work.path, "meu log.txt"), "disco cheio\nerro ao gravar\n");
    const semNada = chat([]);
    const r = chat(["/ler \"meu log.txt\" o que houve?"]);
    expect(r.err).toContain("(2 linhas, inteiro)");
    expect(r.generated_tokens).toBeGreaterThan(0);
    expect(r.prompt_tokens).toBeGreaterThan(semNada.prompt_tokens + 15);
  }, SLOW);

  test("a long file is cut to what the context holds, and the chat goes on", () => {
    const linhas = Array.from({ length: 5000 }, (_, i) =>
      i === 100 ? "erro: sem espaço no disco" : `pedido ${"abcdefghijklmnopqrstuvwxyz"[i % 26]}${"klmnopqrst"[i % 10]} atendido em ${i} ms`);
    writeFileSync(join(work.path, "longo.log"), linhas.join("\n"));
    const r = chat(["/ler longo.log", "oi"]);
    expect(r.err).toMatch(/\(5000 linhas; vão para o modelo \d+:/);
    expect(r.err).not.toContain("longa demais");
    expect(r.prompt_tokens).toBeLessThan(1024);
    expect(r.generated_tokens).toBeGreaterThan(1);
  }, SLOW);

  test("what is not a log is refused with a reason, and nothing is generated", () => {
    writeFileSync(join(work.path, "x.bin"), new Uint8Array([1, 0, 2, 0, 0]));
    writeFileSync(join(work.path, "x.evtx"), "ElfFile\0\0");
    writeFileSync(join(work.path, "vazio.log"), "");
    const r = chat(["/ler nao-existe.log", "/ler x.bin", "/ler x.evtx", "/ler vazio.log", "/ler .", "/ler"]);
    expect(r.err).toContain("(não consegui ler nao-existe.log: ");
    expect(r.err).toContain("é um arquivo binário");
    expect(r.err).toContain("wevtutil qe System");
    expect(r.err).toContain("não há texto nele");
    expect(r.err).toContain("(não consegui ler .: ");
    expect(r.err).toContain("(use: /ler ARQUIVO pergunta");
    expect(r.generated_tokens).toBe(0);
  }, SLOW);

  test("a context too small says how to get a larger one", () => {
    const r = chat(["/ler \"meu log.txt\""], ["--context", "256"]);
    expect(r.err).toContain("--context 4096");
    expect(r.generated_tokens).toBe(0);
  }, SLOW);

  test("a sum in the log forces no tool; one in the question does", () => {
    writeFileSync(join(work.path, "conta.log"), "2026-12-22T10:00:00+03:00 lote 15 + 27 pronto\n");
    const args = [...modelArgs(qwen!), "--tools", "calcular", "--context", "1024", "--tokens", "32"];
    const run = (linha: string) => runWithInput(args, `${linha}\n/sair\n`, BINARY, work.path, { SMOLMOE_ENV: "dev" }).stderr;
    expect(run("/ler conta.log")).not.toContain("[ferramenta] calcular");
    expect(run("/ler conta.log quanto é 15% de 230?")).toContain("[ferramenta] calcular");
  }, SLOW);
});

describe.skipIf(!qwen)("/analisar", () => {
  test("runs the command, shows its output and sends it to the model at once; ! waits for a question", () => {
    const so = chat(["!echo erro-no-disco"], EXEC);
    expect(so.out).toContain("erro-no-disco");
    expect(so.generated_tokens).toBe(0);
    const r = chat(["/analisar echo erro-no-disco"], EXEC);
    expect(r.out).toContain("erro-no-disco");
    expect(r.err).toContain("(código de saída 0)");
    expect(r.err).toContain("(1 linha, inteiro)");
    expect(r.generated_tokens).toBeGreaterThan(0);
  }, SLOW);

  test("stderr and a failing exit code count too; no output, nothing to send", () => {
    const r = chat(["/analisar echo falhou 1>&2 && exit 3"], EXEC);
    expect(r.err).toContain("(código de saída 3)");
    expect(r.err).toContain("(1 linha, inteiro)");
    const nada = chat(["/analisar exit 0", "/analisar"], EXEC);
    expect(nada.err).toContain("não escreveu nada");
    expect(nada.err).toContain("(use: /analisar COMANDO");
    expect(nada.generated_tokens).toBe(0);
  }, SLOW);

  test("a program left in the background does not hold the chat", () => {
    const comando = WINDOWS ? "start /b ping -n 20 127.0.0.1 >nul & echo pronto" : "sleep 20 & echo pronto";
    const t0 = performance.now();
    const r = chat([`/analisar ${comando}`], EXEC, "dev", tmpdir()); /* it stays in its folder for a while */
    expect(r.out).toContain("pronto");
    expect(r.generated_tokens).toBeGreaterThan(0);
    expect(performance.now() - t0).toBeLessThan(19_000);
  }, SLOW);

  test("one that keeps writing in the background does not hold it either", () => {
    const comando = WINDOWS ? "start /b ping -n 8 127.0.0.1 & echo pronto" : "(for i in 1 2 3 4 5 6 7 8; do echo x; sleep 1; done) & echo pronto";
    const t0 = performance.now();
    expect(chat([`!${comando}`], EXEC, "dev", tmpdir()).out).toContain("pronto");
    expect(performance.now() - t0).toBeLessThan(6_000);
  }, SLOW);

  test("nothing runs without --shell-escape, nor in production what changes the system", () => {
    const alvo = join(work.path, "marca.txt");
    const linha = "/analisar echo x> marca.txt";
    expect(chat([linha]).err).toContain("(/analisar desligado");
    expect(chat([linha], EXEC, "prod").err).toContain("não executado");
    expect(existsSync(alvo)).toBe(false);
  }, SLOW);
});

describe.skipIf(!qwen)("!comando: the model sees the output and corrects failures", () => {
  const FALHA = WINDOWS ? "type nao-existe.txt" : "cat nao-existe.txt";

  test("the output of a command that worked goes with the next question, once", () => {
    const r = chat(["!echo codigo-742", "o que apareceu?", "e agora?"], EXEC);
    expect(r.err.split("(a saída do último comando vai junto da pergunta)").length).toBe(2);
    expect(r.generated_tokens).toBeGreaterThan(0);
  }, SLOW);

  test("!! runs without the model seeing it", () => {
    const r = chat(["!!echo segredo-742", "oi", `!!${FALHA}`], EXEC);
    expect(r.out).toContain("segredo-742");
    expect(r.err).not.toContain("vai junto da pergunta");
    expect(r.err).not.toContain("para corrigir");
  }, SLOW);

  test("a failure is read by the model; at most three corrections, and /detalhes lists them", () => {
    const r = chat([`!${FALHA}`, "/detalhes"], [...EXEC, "--tokens", "48"]);
    expect(r.err).toContain("(falhou; o modelo está lendo o erro para corrigir)");
    expect(r.generated_tokens).toBeGreaterThan(0);
    expect(r.err).toContain(`--- comando: ${FALHA} (código de saída 1)`);
    expect(r.err.split("(corrigindo, tentativa ").length - 1).toBeLessThanOrEqual(3);
    expect(r.err.split("--- correção: ").length).toBe(r.err.split("(corrigindo, tentativa ").length);
  }, SLOW);

  test("failing without output asks the model nothing", () => {
    const r = chat(["!exit 3"], EXEC);
    expect(r.err).toContain("(código de saída 3)");
    expect(r.generated_tokens).toBe(0);
  }, SLOW);

  test("in production no correction runs without a typed answer", () => {
    const r = chat([`!${FALHA}`], [...EXEC, "--tokens", "48"], "prod");
    expect(r.err).not.toContain("(corrigindo, tentativa ");
  }, SLOW);
});
