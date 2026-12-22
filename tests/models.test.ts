/**
 * End-to-end checks with the trained models in models/ (skipped when the
 * weights are not present: they are distributed separately from the source).
 */
import { afterAll, describe, expect, test } from "bun:test";
import { writeFileSync } from "node:fs";
import { join } from "node:path";

import golden from "./goldens/qwen-tokenizer.json";
import { bundledModel, modelArgs, run, runOk, runWithInput, SCALAR_BINARY, tempDir } from "./support/run";

const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const stories = bundledModel("tinystories-15m", "tokenizer.spb");
const work = tempDir("models");
afterAll(() => work.dispose());

interface GoldenCase {
  readonly text?: string;
  readonly chatml_prompt?: string;
  readonly system?: string;
  readonly runtime_ids: readonly number[];
}

/* make sanitize raises it: under ASan the determinism test takes ~5x longer (160 s on CI). */
const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);

describe.skipIf(!qwen)("Qwen2.5-0.5B-Instruct", () => {
  const tokenize = (bytes: Uint8Array, extra: readonly string[] = []) => {
    const input = join(work.path, "prompt.txt");
    const ids = join(work.path, "ids.txt");
    writeFileSync(input, bytes);
    const r = run([...modelArgs(qwen!).slice(2), "--prompt-file", input, "--context", 1024, "--tokenize-only",
      "--token-ids", ids, ...extra]);
    const list = r.code === 0 ? Bun.file(ids).text() : Promise.resolve("");
    return { ...r, ids: list };
  };

  test("tokenizer matches Hugging Face reference IDs (remapped) on every golden case", async () => {
    for (const c of (golden as { cases: GoldenCase[] }).cases) {
      const chat = c.chatml_prompt !== undefined;
      const text = c.text ?? c.chatml_prompt ?? "";
      const extra = chat ? ["--chat", ...(c.system !== undefined ? ["--system", c.system] : [])] : [];
      const r = tokenize(new TextEncoder().encode(text), extra);
      expect(r.code).toBe(0);
      expect((await r.ids).trim().split("\n").map(Number)).toEqual([...c.runtime_ids]);
      if (!chat) expect(r.stdout.toString()).toBe(text.normalize("NFC"));
    }
  });

  test("NFC normalization round-trips decomposed and multilingual text", () => {
    const cases = ["ac\u0327a\u0303o e cafe\u0301", "\u1100\u1161\u11a8", "a\u0315\u0300", "\u212b\u0344",
      "\u1e0a\u0323", "\x00Olá\x00", "🌳\u200d🌱", "中文 123\n\n ", "'S 'RE 'VE 'LL\t\u00a0"];
    for (const text of cases) {
      const r = tokenize(new TextEncoder().encode(text));
      expect(r.code).toBe(0);
      expect(r.stdout.toString()).toBe(text.normalize("NFC"));
    }
  });

  test("tool-call markers are tokens in the system prompt but stay plain text from the user", async () => {
    const TOOL_OPEN = 151657, TOOL_CLOSE = 151658;
    const r = tokenize(new TextEncoder().encode("<tool_call>{\"name\": \"x\"}</tool_call>"),
      ["--chat", "--system", "Use <tool_call> and </tool_call>."]);
    expect(r.code).toBe(0);
    const ids = (await r.ids).trim().split("\n").map(Number);
    expect(ids.filter((id) => id === TOOL_OPEN)).toHaveLength(1);
    expect(ids.filter((id) => id === TOOL_CLOSE)).toHaveLength(1);
    expect(ids.lastIndexOf(TOOL_CLOSE)).toBeLessThan(ids.indexOf(257)); /* both inside the system message */
  });

  test("invalid UTF-8 is rejected", () => {
    for (const bytes of [[0xc0, 0x80], [0xed, 0xa0, 0x80], [0xf4, 0x90, 0x80, 0x80], [0xe2, 0x82], [0x80]]) {
      expect(tokenize(Uint8Array.from(bytes)).code).not.toBe(0);
    }
  });

  test("answers arithmetic in Portuguese and stops at <|im_end|>", () => {
    const r = runOk([...modelArgs(qwen!), "--chat", "--prompt", "Quanto é 7 mais 5? Responda apenas com o número.",
      "--tokens", 32, "--context", 256]);
    expect(r.stdout.toString().trim()).toBe("12");
    expect(r.stats.generated_tokens).toBeLessThan(32);
    expect(r.stats.tracked_peak_bytes).toBeLessThan(64 * 1048576);
  }, SLOW);

  test("raw logits are identical across threads, batch sizes and kernels", () => {
    const base = [...modelArgs(qwen!), "--chat", "--prompt", "Diga olá.", "--tokens", 4, "--context", 128, "--hash-logits"];
    const hashes = [
      runOk([...base, "--threads", 1, "--batch", 1]),
      runOk([...base, "--threads", 4, "--batch", 16]),
      runOk([...base, "--threads", 2, "--batch", 7, "--scalar"]),
      runOk([...base, "--threads", 3, "--batch", 32], SCALAR_BINARY),
    ].map((r) => r.stats.logits_hash);
    expect(new Set(hashes).size).toBe(1);
  }, SLOW);
});

describe.skipIf(!stories)("TinyStories 15M", () => {
  test("continues a story with the known greedy output", () => {
    const r = runOk([...modelArgs(stories!), "--prompt", "Once upon a time, there was a little robot", "--tokens", 24,
      "--context", 256]);
    expect(r.stdout.toString()).toStartWith(". The robot was very sad because it was all alone.");
  }, SLOW);

  test("prompt round-trips through the score-BPE tokenizer", () => {
    const r = run([...modelArgs(stories!).slice(2), "--prompt", "Lily saw a café, ünïcödé.", "--tokenize-only"]);
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toBe("Lily saw a café, ünïcödé.");
  });
});

describe.skipIf(!qwen)("interactive chat", () => {
  test("keeps conversation history across turns and forgets it after /limpar", () => {
    /* The first message must not sit on a near-tie: "Meu nome é Ana e eu moro em Recife." had a 0.02 logit
     * margin, and a 1-ulp change in exp flipped the reply (docs/DECISIONS.md, iteration 5). */
    const input = "Meu nome é Ana.\nQual é o meu nome?\n/limpar\nQual é o meu nome?\n/sair\n";
    const r = runWithInput([...modelArgs(qwen!), "--tokens", 48, "--context", 512], input);
    expect(r.code).toBe(0);
    const replies = r.stdout.toString().trim().split("\n");
    expect(replies.length).toBe(3);
    expect(replies[1]).toContain("Ana");
    expect(replies[2]).not.toContain("Ana");
    expect(r.stderr).toContain("(conversa reiniciada)");
  }, SLOW);
});

describe.skipIf(!qwen)("the 0.5B chat with the command book", () => {
  /* With the tool declarations and the book's examples together, the 0.5B answered the uptime question with the
   * tool descriptions, repeated (docs/DECISIONS.md, iteration 14): with the book on, it chats without tools. */
  const UPTIME = "Como verificar com o PowerShell quanto tempo o computador esta ligado?\n/sair\n";

  test("turns the tools off, finds the task and does not recite the tools", () => {
    const r = runWithInput([...modelArgs(qwen!), "--tokens", 120], UPTIME);
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("(ferramentas desligadas neste modelo pequeno");
    expect(r.stderr).not.toContain("Ferramentas:");
    expect(r.stderr).toContain("(livro de comandos: uptime)");
    expect(r.stdout.toString()).toContain("```");
    expect(r.stdout.toString()).not.toContain("Data de hoje");
  }, SLOW);

  /* Whether this small model then copies the right example depends on the system prompt's wording: with the default
   * one it answers Get-Date here (120 questions show no difference overall; docs/DECISIONS.md, iteration 17). The
   * prompt this question was first checked with keeps showing that the examples reach the answer. */
  test("the book's example reaches the answer", () => {
    const r = runWithInput([...modelArgs(qwen!), "--tokens", 120, "--system",
      "Responda somente em português do Brasil. Não misture outros idiomas. Seja breve e direto."], UPTIME);
    expect(r.code).toBe(0);
    expect(r.stdout.toString()).toContain("LastBootUpTime");
  }, SLOW);

  test("--tools keeps the tools asked for, with the book on", () => {
    const r = runWithInput([...modelArgs(qwen!), "--tokens", 8, "--tools", "calcular"], "/sair\n");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("Ferramentas: calcular.");
    expect(r.stderr).not.toContain("ferramentas desligadas");
  }, SLOW);
});

describe.skipIf(!qwen)("chat tools", () => {
  const NOW = ["--now", "2026-11-06T10:30"]; /* a Friday, 49 days before Christmas */
  /* No book: with it, the 0.5B chats without tools (above). */
  const chat = (input: string, extra: readonly (string | number)[] = []) =>
    runWithInput([...modelArgs(qwen!), ...NOW, "--tokens", 96, "--no-book", ...extra], `${input}\n/sair\n`);

  test("counts the days to Christmas with dias_ate and answers with the exact number", () => {
    const r = chat("Quanto tempo falta para o natal?");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("[ferramenta] dias_ate");
    expect(r.stdout.toString()).toContain("49");
    expect(r.stdout.toString()).not.toMatch(/tool_call|"name"|tool_response/);
  }, SLOW);

  test("tells today's date from data_atual", () => {
    const r = chat("Que dia é hoje?");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("[ferramenta] data_atual");
    expect(r.stdout.toString()).toContain("6 de novembro");
  }, SLOW);

  test("does the arithmetic in calcular and answers in the Brazilian format", () => {
    const r = chat("Quanto é 15% de 230?");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("[ferramenta] calcular");
    expect(r.stdout.toString()).toContain("34,5");
  }, SLOW);

  test("redoes a wrong-tool call as calcular when the message is only a calculation", () => {
    const r = chat("Um produto de 80 reais com 25% de desconto sai por quanto?");
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("[ferramenta] calcular");
    expect(r.stdout.toString()).toContain("60");
  }, SLOW);

  test("--no-tools keeps the plain chat", () => {
    const r = chat("Quanto tempo falta para o natal?", ["--no-tools"]);
    expect(r.code).toBe(0);
    expect(r.stderr).not.toContain("[ferramenta]");
  }, SLOW);

  test("a context too small for the tool declarations turns them off instead of failing", () => {
    const r = chat("Oi", ["--context", 256, "--tokens", 8]);
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("ferramentas desativadas");
  }, SLOW);

  test("--now must be a valid local date and time", () => {
    for (const bad of ["2026-02-30T10:00", "amanhã", "2026-11-06"]) {
      const r = run([...modelArgs(qwen!), "--now", bad]);
      expect(r.code).toBe(1);
      expect(r.stderr).toContain("--now must be a local date and time as YYYY-MM-DDTHH:MM");
    }
  });
});

describe.skipIf(!qwen)("interactive chat input limits", () => {
  test("an overlong line is cut at a character boundary and stays one message", () => {
    const long = "ação ".repeat(120); /* ~840 bytes, the cap at --context 64 is 256 */
    const r = runWithInput([...modelArgs(qwen!), "--tokens", 8, "--context", 64, "--system", "Seja breve."],
      `${long}\n/sair\n`);
    expect(r.code).toBe(0);
    /* Exactly two prompts: the long line and /sair. Before the fix its tail became extra turns. */
    /* Each prompt is the machine's role mark and "> " ("[conservador] > " with SMOLMOE_ENV unset). */
    expect(r.stderr.match(/\n\[[^\]\n]+\] > /g)?.length ?? 0).toBe(2);
    expect((r.stderr.match(/mensagem cortada em \d+ bytes/g) ?? []).length).toBe(1);
  }, SLOW);
});
