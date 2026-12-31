import { expect, test } from "bun:test";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { catalogoPortugues } from "../scripts/manuais/portugues";
import { KIMI_FILES, convertKimi } from "../scripts/hf/kimi";
import { parseHexFloat } from "../scripts/compare-traces";
import { formatConfig, parseConfig, tensorSpecs } from "../scripts/smoe/config";
import { KIMI_CONFIG } from "../scripts/smoe/kimi";
import { bundledModel, run, runOk, SCALAR_BINARY, tempDir } from "./support/run";

const prompt = "The FitnessGram Pacer Test";
const local = bundledModel("kimi-k3-0.40b", "tokenizer.qbp");
const slow = Number(process.env.SMOLMOE_SLOW_MS ?? 180000);

test("Kimi accepts only the fixed text profile in both parsers", () => {
  const config = formatConfig(KIMI_CONFIG);
  expect(parseConfig(config)).toEqual(KIMI_CONFIG);
  const specs = tensorSpecs(KIMI_CONFIG);
  expect(new Set(specs.map(t => t.name)).size).toBe(380);
  expect(specs.filter(t => t.name.endsWith(".router")).length).toBe(7);
  expect(specs.filter(t => t.name.endsWith(".qa")).length).toBe(2);
  const work = tempDir("kimi-config");
  try {
    const path = join(work.path, "config.ini");
    for (const text of [config.replace("experts=8", "experts=7"), config.replace("layers=8", "layers=4"),
      config + "router_softmax=1\n"]) {
      expect(() => parseConfig(text)).toThrow(/Kimi/);
      writeFileSync(path, text);
      const r = run(["--config", path, "--tokenize-only", "--prompt", "abc"]);
      expect(r.code).not.toBe(0);
      expect(r.stderr).toContain("unsupported Kimi");
    }
  } finally { work.dispose(); }
});

test("Kimi rejects unpinned source files before creating any output", async () => {
  const work = tempDir("kimi-source");
  try {
    for (const file of KIMI_FILES) writeFileSync(join(work.path, file.name), "invalid");
    const output = join(work.path, "out");
    await expect(convertKimi({ source: work.path, output, container: "v3", pinned: true, threads: 1, log: () => {} }))
      .rejects.toThrow(/wrong pinned Kimi source/);
    expect(existsSync(output)).toBe(false);
  } finally { work.dispose(); }
}, slow);

test.skipIf(!local)("Kimi accepts manual context for plain prompts without enabling chat", () => {
  const work = tempDir("kimi-manual");
  try {
    const file = join(work.path, "pt-br.smman");
    writeFileSync(file, catalogoPortugues());
    const args = ["kimi-k3", "--manuais", file, "--tokenize-only", "--prompt"];
    const r = run([...args, "Quando usar crase?"]);
    expect(r.code).toBe(0);
    expect(r.stderr).toContain("pt-br-crase");
    expect(r.stdout.toString()).toContain("Fui à feira");
    expect(r.stdout.toString().endsWith("\n\nQuando usar crase?")).toBe(true);
    expect(run([...args, prompt]).stdout.toString()).toBe(prompt);
  } finally { work.dispose(); }
}, slow);

test.skipIf(!local)("Kimi BPE matches tiktoken after the runtime id permutation", () => {
  const work = tempDir("kimi-tok");
  try {
    const ids = join(work.path, "ids");
    const text = "Olá, Kimi！汉字ABC1234567 don't I'm.  ação";
    const r = run(["kimi-k3", "--prompt", text, "--tokenize-only", "--token-ids", ids]);
    expect(r.stdout.toString()).toBe(text);
    expect(readFileSync(ids, "utf8").trim().split(/\s+/).map(Number)).toEqual([
      65661, 3189, 44, 24982, 105, 858, 38327, 55337, 6696, 12974, 55, 4538, 6808, 46, 32, 263, 17621,
    ]);
  } finally { work.dispose(); }
}, slow);

/* Independent batched FP32 forward on the original weights (PyTorch SDPA,
 * depthwise conv1d and explicit recurrent delta updates). IDs are remapped.
 * Check all prompt positions, including the first one with an empty state. */
test.skipIf(!local)("Kimi Q8 tracks the FP32 next tokens and logits", () => {
  const work = tempDir("kimi-logits");
  try {
    const trace = join(work.path, "logits");
    runOk(["kimi-k3", "--prompt", prompt, "--trace", trace, "--tokens", 1, "--batch", 3, "--threads", 2]);
    const rows = readFileSync(trace, "utf8").trim().split(/\r?\n/);
    const ids = [52112, 73587, 461, 16824, 5296, 389];
    const logits = [15.3230, 13.5492, 16.7093, 13.2428, 14.9698, 13.8019];
    expect(rows.length).toBe(ids.length);
    rows.forEach((row, i) => {
      const values = row.split(" ").slice(1).map(parseHexFloat);
      expect(values.length).toBe(KIMI_CONFIG.vocab_size);
      const best = values.reduce((a, v, j) => v > values[a]! ? j : a, 0);
      expect(best).toBe(ids[i]!);
      expect(Math.abs(values[best]! - logits[i]!)).toBeLessThan(0.1);
    });
  } finally { work.dispose(); }
}, slow);

test.skipIf(!local)("Kimi Q8 continuation, routing, chunking and scalar parity", () => {
  const args = ["kimi-k3", "--prompt", prompt, "--tokens", 8, "--hash-logits", "--profile"];
  const a = runOk([...args, "--threads", 4, "--batch", 8]);
  const b = runOk([...args, "--threads", 1, "--batch", 1], SCALAR_BINARY);
  expect(a.stdout.toString()).toBe(" is a multistage aerobic capacity test");
  expect(a.stats.logits_hash).toBe(b.stats.logits_hash);
  expect(a.stats.expert_calls).toBe(22 * a.stats.processed_tokens);
  const rows: number[][] = JSON.parse(a.stderr.trim().split("\n").at(-1)!).routed_expert_activations;
  expect(rows.length).toBe(8);
  rows.forEach((row, i) => expect(row.reduce((s, n) => s + n)).toBe(i ? 2 * a.stats.processed_tokens : 0));
  expect(run(["kimi-k3", "--prompt", prompt, "--chat"]).stderr).toContain("continuation");
  expect(run(["kimi-k3", "--prompt", prompt, "--kv-f16"]).stderr).toContain("F32 cache");
}, slow);

test.skipIf(!local || !existsSync("models/kimi-k3-0.40b/model-q5.smoe"))("Kimi Q5 continuation", () => {
  const r = runOk(["kimi-k3-q5", "--prompt", prompt, "--tokens", 8, "--threads", 2]);
  expect(r.stdout.toString()).toBe(" is a multistage aerobic capacity test");
}, slow);
