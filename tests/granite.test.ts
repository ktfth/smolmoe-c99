/**
 * Granite 3.1 1B A400M (GraniteMoe): 32 experts, 8 per token, packed in the source, and four multipliers the
 * converter folds into the weights.
 *
 *  - on a tiny synthetic checkpoint (random weights): the folded weights give the logits of transformers' forward
 *    pass in float32, before any quantization; the packed experts are split where they should; the runtime follows
 *    the independent reference (scripts/ref/granitemoe-reference.ts) position by position;
 *  - on the real weights, skipped when they are not in models/ (make granite-weights): the tokenizer and the chat
 *    template against Hugging Face's own ids, logits across threads, batches and kernels, an answer in Portuguese.
 */
import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { parseHexFloat } from "../scripts/compare-traces";
import { decodeRow } from "../scripts/hf/decode";
import { convertGranite, graniteConfig, graniteTokenizer } from "../scripts/hf/granitemoe";
import { ropePairOrder } from "../scripts/hf/permute";
import { openCheckpoint, readTensorBytes } from "../scripts/hf/safetensors";
import { GRANITE_SHAPE, writeGraniteSynthetic } from "../scripts/hf/synthetic";
import { foldedForm, forward, loadConfig } from "../scripts/ref/granitemoe-reference";
import { WeightStore } from "../scripts/ref/safetensors";
import { checkFiles } from "../scripts/smoe/check";
import { q8RowBytes, quantizeQ8 } from "../scripts/smoe/quant";
import { readContainer } from "../scripts/smoe/reader";
import golden from "./goldens/granite-tokenizer.json";
import { bundledModel, modelArgs, run, runOk, runWithInput, tempDir } from "./support/run";

const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const work = tempDir("granite");
afterAll(() => work.dispose());
const SRC = join(work.path, "src"), OUT = join(work.path, "out");
const KL_BOUND = 0.002;
const S = GRANITE_SHAPE, HD = S.dim / S.heads;
const TEXT = "the quick brown fox jumps over the lazy dog, again and again";
const json = (name: string) => JSON.parse(readFileSync(join(SRC, name), "utf8"));
const files = (dir: string) => ["--model", join(dir, "model.smoe"), "--config", join(dir, "config.ini"), "--tokenizer",
  join(dir, "tokenizer.qbp")];

beforeAll(async () => {
  writeGraniteSynthetic(SRC);
  await convertGranite({ source: SRC, output: OUT, container: "v2", threads: 2, pinned: false, log: () => {} });
});

function logSoftmax(row: ArrayLike<number>): Float64Array {
  let high = -Infinity, sum = 0;
  for (let i = 0; i < row.length; i++) high = Math.max(high, row[i]!);
  for (let i = 0; i < row.length; i++) sum += Math.exp(row[i]! - high);
  return Float64Array.from({ length: row.length }, (_, i) => row[i]! - high - Math.log(sum));
}

/** Q8 bytes of one source row (rows counted over the packed axes) after scaling in float32. */
function expected(name: string, sourceRow: number, scale: number): Buffer {
  const t = openCheckpoint(SRC).tensors.get(name)!, cols = t.shape.at(-1)!, x = new Float32Array(cols);
  decodeRow(t.dtype, readTensorBytes(t), sourceRow * cols * 2, cols, x);
  return Buffer.from(quantizeQ8(scale === 1 ? x : x.map((v) => v * scale), 1, cols));
}

function stored(name: string, row: number): Buffer {
  const path = join(OUT, "model.smoe"), r = readContainer(path).records.find((x) => x.name === name)!, bytes = q8RowBytes(r.cols);
  return readFileSync(path).subarray(r.offset + row * bytes, r.offset + (row + 1) * bytes);
}

describe("GraniteMoe synthetic checkpoint", () => {
  test("config: smolmoe_v1 routed by a softmax, and the folded factors", () => {
    expect(readFileSync(join(OUT, "config.ini"), "utf8")).toEndWith("router_softmax=1\n");
    const { config, scales } = graniteConfig(json("config.json"));
    expect(config).toMatchObject({ architecture: "smolmoe_v1", experts: S.experts, top_k: S.topK, router_softmax: 1 });
    expect(scales.embed).toBe(12);
    expect(scales.q).toBeCloseTo(0.05 * Math.sqrt(HD), 12);
    expect(scales.residual).toBe(0.22);
    expect(scales.finalNorm).toBeCloseTo(1 / 72, 12);
    checkFiles({ model: join(OUT, "model.smoe"), config: readFileSync(join(OUT, "config.ini")),
      tokenizer: readFileSync(join(OUT, "tokenizer.qbp")) });
  });

  test.each([
    ["an untied head", { tie_word_embeddings: false }], ["a bias", { attention_bias: true }],
    ["RoPE scaling", { rope_scaling: { type: "linear", factor: 2 } }], ["another architecture", { model_type: "granite" }],
    ["a zero multiplier", { residual_multiplier: 0 }], ["a missing multiplier", { logits_scaling: undefined }],
  ])("refuses %s", (_what, patch) => {
    expect(() => graniteConfig({ ...json("config.json"), ...patch })).toThrow(/config\.json/);
  });

  test("packed experts: gate is the first half, up the second, for the first and the last expert", () => {
    const moe = "model.layers.1.block_sparse_moe.", H = S.hidden;
    for (const e of [0, S.experts - 1]) {
      for (const r of [0, H - 1]) {
        expect(stored(`l.1.e.${e}.gate`, r)).toEqual(expected(`${moe}input_linear.weight`, e * 2 * H + r, 1));
        expect(stored(`l.1.e.${e}.up`, r)).toEqual(expected(`${moe}input_linear.weight`, e * 2 * H + H + r, 1));
      }
      for (const r of [0, S.dim - 1])
        expect(stored(`l.1.e.${e}.down`, r)).toEqual(expected(`${moe}output_linear.weight`, e * S.dim + r, 0.22));
    }
  });

  test("Q and K rows are permuted for RoPE; only Q, O and the embedding are scaled", () => {
    const p = "model.layers.0.self_attn.", order = ropePairOrder(HD, HD), { scales } = graniteConfig(json("config.json"));
    for (const n of [0, 1, HD - 1]) { /* second head */
      expect(stored("l.0.q", HD + n)).toEqual(expected(`${p}q_proj.weight`, HD + order[n]!, scales.q));
      expect(stored("l.0.k", HD + n)).toEqual(expected(`${p}k_proj.weight`, HD + order[n]!, 1));
      expect(stored("l.0.v", HD + n)).toEqual(expected(`${p}v_proj.weight`, HD + n, 1));
    }
    expect(stored("l.0.o", 3)).toEqual(expected(`${p}o_proj.weight`, 3, 0.22));
    const { oldIds } = graniteTokenizer(json("tokenizer.json"), S.vocab);
    expect(stored("embed", 257)).toEqual(expected("model.embed_tokens.weight", oldIds[257]!, 12));
  });

  /* Before any quantization: transformers' forward pass, and a plain one over the scaled float32 weights. */
  test("folding the multipliers does not change the logits in float32", () => {
    const store = WeightStore.open(SRC), c = loadConfig(SRC), ids = [5, 70, 200, 31, 31, 256, 9, 111];
    const { scales } = graniteConfig(json("config.json"));
    const a = forward(store, c, ids), b = forward(store, c, ids, foldedForm(c, scales));
    const wrong = forward(store, c, ids, foldedForm(c, { ...scales, q: scales.q * 1.01 }));
    store.close();
    const worst = (x: Float64Array) => x.reduce((m, v, i) => Math.max(m, Math.abs(v - a[i]!)), 0);
    const size = a.reduce((m, v) => Math.max(m, Math.abs(v)), 0);
    if (process.env.SMOLMOE_SHOW) console.error(`folded: worst difference ${worst(b)} of ${size}; 1% error in q: ${worst(wrong)}`);
    expect(worst(b)).toBeLessThan(1e-5 * size);
    expect(worst(wrong)).toBeGreaterThan(1e-4 * size); /* the bound sees a real mistake */
  });

  test("the runtime's logits follow the reference at every position", () => {
    const trace = join(work.path, "c.trace"), idsFile = join(work.path, "ids.txt");
    const r = run([...files(OUT), "--prompt", TEXT, "--perplexity", "--trace", trace, "--token-ids", idsFile, "--threads", 2]);
    expect(r.stderr).not.toContain("error");
    expect(r.code).toBe(0);
    const ids = readFileSync(idsFile, "utf8").trim().split("\n").map(Number);
    const rows = readFileSync(trace, "utf8").trim().split("\n").map((line) => line.split(" ").slice(1).map(parseHexFloat));
    expect(rows.length).toBe(ids.length);
    const { oldIds } = graniteTokenizer(json("tokenizer.json"), S.vocab);
    const store = WeightStore.open(SRC);
    const ref = forward(store, loadConfig(SRC), ids.map((id) => oldIds[id]!));
    store.close();
    let agree = 0, klSum = 0;
    rows.forEach((c, t) => {
      const refRow = Float64Array.from({ length: S.vocab }, (_, id) => ref[t * S.vocab + oldIds[id]!]!);
      const p = logSoftmax(refRow), q = logSoftmax(c);
      let refBest = 0, cBest = 0;
      for (let i = 0; i < S.vocab; i++) {
        klSum += Math.exp(p[i]!) * (p[i]! - q[i]!);
        if (refRow[i]! > refRow[refBest]!) refBest = i;
        if (c[i]! > c[cBest]!) cBest = i;
      }
      if (refBest === cBest) agree++;
    });
    const meanKl = klSum / rows.length;
    if (process.env.SMOLMOE_SHOW) console.error(`granite: ${rows.length} positions, top-1 ${agree}/${rows.length}, mean KL ${meanKl}`);
    /* Bounds from a measurement and from the sigmoid mutant below. */
    expect(meanKl).toBeLessThan(KL_BOUND);
    expect(agree / rows.length).toBeGreaterThanOrEqual(0.8);

    /* The same weights routed by sigmoids are another model: the bound must tell them apart. */
    const sigmoid = join(work.path, "sigmoid.ini"), other = join(work.path, "sigmoid.trace");
    writeFileSync(sigmoid, readFileSync(join(OUT, "config.ini"), "utf8").replace("router_softmax=1", "router_softmax=0"));
    const args = files(OUT);
    args[3] = sigmoid;
    expect(run([...args, "--prompt", TEXT, "--perplexity", "--trace", other]).code).toBe(0);
    let klSigmoid = 0;
    readFileSync(other, "utf8").trim().split("\n").forEach((line, t) => {
      const q = logSoftmax(line.split(" ").slice(1).map(parseHexFloat));
      const p = logSoftmax(Float64Array.from({ length: S.vocab }, (_, id) => ref[t * S.vocab + oldIds[id]!]!));
      for (let i = 0; i < S.vocab; i++) klSigmoid += Math.exp(p[i]!) * (p[i]! - q[i]!);
    });
    if (process.env.SMOLMOE_SHOW) console.error(`granite: mean KL with sigmoids ${klSigmoid / rows.length}`);
    expect(klSigmoid / rows.length).toBeGreaterThan(KL_BOUND);
  }, 120_000);

  test("logits are identical across threads, batch sizes and the scalar kernels", () => {
    const base = [...files(OUT), "--prompt", TEXT, "--tokens", 8, "--hash-logits"];
    const a = runOk([...base, "--threads", 1, "--batch", 1]).stats.logits_hash;
    expect(runOk([...base, "--threads", 3, "--batch", 7]).stats.logits_hash).toBe(a);
    expect(runOk([...base, "--threads", 2, "--scalar"]).stats.logits_hash).toBe(a);
  });
});

const granite = bundledModel("granite-3.1-1b-a400m-instruct", "tokenizer.qbp");

interface GoldenCase {
  readonly text?: string;
  readonly messages?: readonly { readonly role: string; readonly content: string }[];
  readonly runtime_ids: readonly number[];
}

describe.skipIf(!granite)("Granite 3.1 1B A400M Instruct", () => {
  const encode = (text: string, extra: readonly string[] = []): number[] => {
    const input = join(work.path, "prompt.txt"), ids = join(work.path, "golden-ids.txt");
    writeFileSync(input, text);
    const r = run([...modelArgs(granite!).slice(2), "--prompt-file", input, "--context", 1024, "--tokenize-only", "--token-ids", ids, ...extra]);
    expect(r.code).toBe(0);
    return readFileSync(ids, "utf8").trim().split("\n").map(Number);
  };
  const cases = (golden as unknown as { cases: GoldenCase[] }).cases;

  test("tokenizer matches Hugging Face's ids (remapped) on every text", () => {
    const texts = cases.filter((c) => c.text !== undefined);
    expect(texts.length).toBeGreaterThan(20);
    for (const c of texts) expect({ text: c.text, ids: encode(c.text!) }).toEqual({ text: c.text, ids: [...c.runtime_ids] });
  }, SLOW);

  test("a system and a user message match the model's own chat template", () => {
    const chats = cases.filter((c) => c.messages?.length === 2);
    expect(chats.length).toBeGreaterThan(1);
    for (const c of chats)
      expect(encode(c.messages![1]!.content, ["--chat", "--system", c.messages![0]!.content])).toEqual([...c.runtime_ids]);
  }, SLOW);

  /* Later turns are appended message by message (tokenizer_chat_close, tokenizer_chat_turn). The template puts the
   * same tokens around every message, so a long conversation is its messages one after the other. */
  test("a conversation of several turns is the template's, message after message", () => {
    const long = cases.find((c) => c.messages !== undefined && c.messages.length > 2)!;
    const [start, end, eos] = [256, encode("oi", ["--chat", "--system", ""])[2]!, 257], newline = encode("\n");
    const message = (role: string, text: string) => [start, ...encode(role), end, ...(text ? encode(text) : []), eos, ...newline];
    const ids = [...long.messages!.flatMap((m) => message(m.role, m.content)), start, ...encode("assistant"), end];
    expect(ids).toEqual([...long.runtime_ids]);
  }, SLOW);

  test("logits are identical across threads, batch sizes and the scalar kernels", () => {
    const base = [...modelArgs(granite!), "--prompt", "Qual é a capital do Brasil?", "--chat", "--tokens", 6, "--context", 256,
      "--hash-logits"];
    const a = runOk([...base, "--threads", 1, "--batch", 1]).stats.logits_hash;
    expect(runOk([...base, "--threads", 3, "--batch", 7]).stats.logits_hash).toBe(a);
    expect(runOk([...base, "--threads", 2, "--scalar"]).stats.logits_hash).toBe(a);
  }, SLOW);

  test("answers in Portuguese, keeps the conversation and offers no tools", () => {
    const chat = runWithInput([...modelArgs(granite!), "--tokens", 60, "--context", 1024, "--no-book"],
      "Qual é a capital do Brasil?\nE a da França?\n");
    expect(chat.code).toBe(0);
    expect(chat.stderr).not.toContain("Ferramentas: data_atual");
    expect(chat.stdout.toString()).toContain("Brasília");
    expect(chat.stdout.toString()).toContain("Paris");
  }, SLOW);
});
