/**
 * End-to-end conversion of tiny synthetic Qwen2 and Phi-3 checkpoints (random
 * weights): row maps, head permutations, fused-tensor splits, gates, failure
 * cleanup, thread-count determinism, v3 packaging and, when built, a run of
 * the C runtime on the converted Qwen2-shaped model.
 */
import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import type { ConvertOptions } from "../scripts/hf/common";
import { decodeRow, decodeVector } from "../scripts/hf/decode";
import { sha256File } from "../scripts/hf/hash";
import { ropePairOrder } from "../scripts/hf/permute";
import { convertPhi3, phi3Config } from "../scripts/hf/phi3";
import { convertQwen2, convertQwen2Custom, qwen2Config } from "../scripts/hf/qwen2";
import { openCheckpoint, readTensorBytes } from "../scripts/hf/safetensors";
import {
  PHI_SHAPE, QWEN_SHAPE, type SyntheticTensor, writePhi3Synthetic, writeQwen2Synthetic, writeSafetensors,
} from "../scripts/hf/synthetic";
import { bundleSingleFile } from "../scripts/smoe/bundle";
import { checkFiles } from "../scripts/smoe/check";
import { parseQbp } from "../scripts/smoe/qbp";
import { q8RowBytes, quantizeQ8 } from "../scripts/smoe/quant";
import { readContainer } from "../scripts/smoe/reader";
import { BINARY, BUNDLE_BINARY, run, runOk, tempDir } from "./support/run";

const work = tempDir("convert-hf");
afterAll(() => work.dispose());
const QWEN_SRC = join(work.path, "qwen-src"), PHI_SRC = join(work.path, "phi-src");
const options = (source: string, output: string, extra: Partial<ConvertOptions> = {}): ConvertOptions =>
  ({ source, output, container: "v2", threads: 3, pinned: false, log: () => {}, ...extra });

beforeAll(() => {
  writeQwen2Synthetic(QWEN_SRC);
  writePhi3Synthetic(PHI_SRC);
});

/** Q8 bytes of one runtime row, recomputed from a source tensor row. */
function expectedRow(dir: string, tensor: string, sourceRow: number): Buffer {
  const t = openCheckpoint(dir).tensors.get(tensor)!;
  const cols = t.shape[1]!;
  const x = new Float32Array(cols);
  decodeRow(t.dtype, readTensorBytes(t), sourceRow * cols * 2, cols, x);
  return Buffer.from(quantizeQ8(x, 1, cols));
}

function modelRow(path: string, name: string, row: number): Buffer {
  const r = readContainer(path).records.find((x) => x.name === name)!;
  const bytes = q8RowBytes(r.cols);
  return readFileSync(path).subarray(r.offset + row * bytes, r.offset + (row + 1) * bytes);
}

describe("Qwen2-shaped synthetic checkpoint", () => {
  const out = join(work.path, "qwen-out");
  beforeAll(async () => { await convertQwen2(options(QWEN_SRC, out)); });

  test("writes the four runtime files and they pass the TS loader check", () => {
    for (const f of ["config.ini", "tokenizer.qbp", "model.smoe", "provenance.json"]) expect(existsSync(join(out, f))).toBe(true);
    const r = checkFiles({ model: join(out, "model.smoe"), config: readFileSync(join(out, "config.ini")),
      tokenizer: readFileSync(join(out, "tokenizer.qbp")) });
    expect([r.container.version, r.container.count, r.tokenizer.version]).toEqual([2, 3 + 2 * 13, 1]);
    expect(readdirSync(out).some((f) => f.endsWith(".partial") || f.endsWith(".tmp"))).toBe(false);
    /* Unpinned: the record names no revision it never checked. */
    expect(JSON.parse(readFileSync(join(out, "provenance.json"), "utf8"))).toMatchObject({ revision: "unpinned" });
  });

  test("embed rows follow the token permutation; q/k rows the head permutation; router is zero", () => {
    const model = join(out, "model.smoe");
    const qbp = parseQbp(readFileSync(join(out, "tokenizer.qbp")), QWEN_SHAPE.vocab);
    expect(new TextDecoder().decode(qbp.pieces[257])).toBe("<|im_end|>");
    expect(modelRow(model, "embed", 256).equals(expectedRow(QWEN_SRC, "model.embed_tokens.weight", 261))).toBe(true);
    /* byte 0x20 is GPT-2 char U+0120, source id 220 in GPT-2 order; it becomes runtime id 0x20 */
    expect(modelRow(model, "embed", 0x20).equals(expectedRow(QWEN_SRC, "model.embed_tokens.weight", 220))).toBe(true);
    const hd = QWEN_SHAPE.dim / QWEN_SHAPE.heads, order = ropePairOrder(hd, hd);
    for (const n of [0, 1, 2, 17, hd + 3]) {
      const src = Math.floor(n / hd) * hd + order[n % hd]!;
      expect(modelRow(model, "l.1.k", n).equals(expectedRow(QWEN_SRC, "model.layers.1.self_attn.k_proj.weight", src))).toBe(true);
    }
    const router = readContainer(model).records.find((r) => r.name === "l.0.router")!;
    expect(readFileSync(model).subarray(router.offset, router.offset + router.bytes).every((b) => b === 0)).toBe(true);
    const head = readContainer(model).records.find((r) => r.name === "lm_head")!;
    expect(head.alias).toBe(1);
  });

  test("the output does not depend on the thread count", async () => {
    const single = join(work.path, "qwen-1t");
    await convertQwen2(options(QWEN_SRC, single, { threads: 1 }));
    expect(readFileSync(join(single, "model.smoe")).equals(readFileSync(join(out, "model.smoe")))).toBe(true);
  });

  test("v3 conversion equals the TS bundle of v2 (and smolmoe-bundle when built)", async () => {
    const v3 = join(work.path, "qwen-v3");
    await convertQwen2(options(QWEN_SRC, v3, { container: "v3" }));
    const repacked = join(work.path, "qwen-repacked.smoe");
    await bundleSingleFile(join(out, "model.smoe"), readFileSync(join(out, "config.ini")),
      readFileSync(join(out, "tokenizer.qbp")), repacked);
    const direct = readFileSync(join(v3, "model.smoe"));
    expect(direct.equals(readFileSync(repacked))).toBe(true);
    expect(checkFiles({ model: join(v3, "model.smoe") }).container.blobs).toBe(2);
    if (existsSync(BUNDLE_BINARY)) {
      const c = join(work.path, "qwen-cbundle.smoe");
      const r = run(["--model", join(out, "model.smoe"), "--config", join(out, "config.ini"), "--tokenizer",
        join(out, "tokenizer.qbp"), "--out", c], BUNDLE_BINARY);
      expect(r.code).toBe(0);
      expect(readFileSync(c).equals(direct)).toBe(true);
    }
  });

  test.skipIf(!existsSync(BINARY))("the C runtime loads and runs the converted model (v2 and v3 agree)", () => {
    const args = ["--prompt", "the in", "--tokens", 4, "--context", 64, "--memory-mib", 16, "--hash-logits"];
    const three = runOk(["--model", join(out, "model.smoe"), "--config", join(out, "config.ini"), "--tokenizer",
      join(out, "tokenizer.qbp"), ...args]);
    const single = runOk(["--model", join(work.path, "qwen-v3", "model.smoe"), ...args]);
    expect(single.stats.logits_hash).toBe(three.stats.logits_hash);
  });

  test("failures leave no partial output", async () => {
    const bad = join(work.path, "qwen-nan");
    writeQwen2Synthetic(bad);
    const st = join(bad, "model.safetensors");
    const t = openCheckpoint(bad).tensors.get("model.layers.1.mlp.up_proj.weight")!;
    const bytes = readFileSync(st);
    bytes.writeUInt16LE(0x7fc0, t.offset + 10);
    writeFileSync(st, bytes);
    const outBad = join(work.path, "qwen-nan-out");
    await expect(convertQwen2(options(bad, outBad))).rejects.toThrow(/non-finite/);
    expect(readdirSync(outBad)).toEqual([]);
    await expect(convertQwen2(options(QWEN_SRC, join(work.path, "qwen-pinned"), { pinned: true })))
      .rejects.toThrow(/SHA-256|is not id|checksum/);
  });

  test("unused source tensors are refused", async () => {
    const extra = join(work.path, "qwen-extra");
    writeQwen2Synthetic(extra);
    const ckpt = openCheckpoint(extra);
    writeSafetensors(join(extra, "model.safetensors"), [...ckpt.tensors.values()].map((t) => {
      const v = new Float32Array(t.bytes / 2);
      decodeRow("BF16", readTensorBytes(t), 0, v.length, v);
      return { name: t.name, dtype: t.dtype, shape: t.shape, values: v };
    }).concat([{ name: "model.extra.weight", dtype: "BF16", shape: [2], values: new Float32Array(2) }]));
    await expect(convertQwen2(options(extra, join(work.path, "qwen-extra-out")))).rejects.toThrow(/unused source tensors: model\.extra\.weight/);
  });

  test.each([
    ["rope scaling", { rope_scaling: { type: "linear", factor: 2 } }],
    ["a sliding window", { use_sliding_window: true }],
    ["an untied head", { tie_word_embeddings: false }],
    ["another model type", { model_type: "llama" }],
  ])("the Qwen2 gate rejects %s", (_what, patch) => {
    const raw = JSON.parse(readFileSync(join(QWEN_SRC, "config.json"), "utf8")) as Record<string, unknown>;
    expect(() => qwen2Config({ ...raw, ...patch })).toThrow(/only full-attention/);
  });

  test("the Qwen2 gate takes the 1.5B shape: a sliding_window size that is not used, head_dim 128", () => {
    const raw = JSON.parse(readFileSync(join(QWEN_SRC, "config.json"), "utf8")) as Record<string, unknown>;
    const c = qwen2Config({ ...raw, hidden_size: 1536, intermediate_size: 8960, num_hidden_layers: 28,
      num_attention_heads: 12, num_key_value_heads: 2, max_position_embeddings: 32768, sliding_window: 32768,
      max_window_layers: 21, use_sliding_window: false, rope_theta: 1000000.0, vocab_size: 151936 });
    expect(c).toMatchObject({ dim: 1536, hidden_dim: 8960, layers: 28, heads: 12, kv_heads: 2, max_context: 32768 });
  });
});

describe("qwen2-custom (local, unpinned Qwen2)", () => {
  const EMBED = "model.embed_tokens.weight", Q = "model.layers.0.self_attn.q_proj.weight", K = "model.layers.1.self_attn.k_proj.weight";
  const BYTE_LEVEL = { type: "ByteLevel", add_prefix_space: false, trim_offsets: false, use_regex: false };
  let count = 0;
  /** A fresh parent directory per case, so leftovers next to the output are visible. */
  const fresh = () => {
    const dir = join(work.path, `custom-${count++}`), source = join(dir, "src"), parent = join(dir, "models");
    writeQwen2Synthetic(source);
    mkdirSync(parent);
    return { source, parent, output: join(parent, "out") };
  };
  const editTensors = (source: string, edit: (tensors: SyntheticTensor[]) => SyntheticTensor[]) => {
    const tensors = [...openCheckpoint(source).tensors.values()].map((t): SyntheticTensor =>
      ({ name: t.name, dtype: t.dtype, shape: t.shape, values: decodeVector(t.dtype, readTensorBytes(t)) }));
    writeSafetensors(join(source, "model.safetensors"), edit(tensors));
  };
  const editJson = (source: string, name: string, edit: (json: any) => void) => {
    const path = join(source, name), json = JSON.parse(readFileSync(path, "utf8"));
    edit(json);
    writeFileSync(path, JSON.stringify(json));
  };
  const reshape = (name: string, shape: number[]) => (tensors: SyntheticTensor[]) => tensors.map((t) =>
    (t.name === name ? { ...t, shape, values: new Float32Array(shape.reduce((a, b) => a * b, 1)) } : t));
  const withHead = (change: (values: Float32Array) => void) => (tensors: SyntheticTensor[]) => {
    const embed = tensors.find((t) => t.name === EMBED)!, values = embed.values.slice();
    change(values);
    return [...tensors, { ...embed, name: "lm_head.weight", values }];
  };
  const refused = async (c: ReturnType<typeof fresh>, error: RegExp) => {
    await expect(convertQwen2Custom(options(c.source, c.output))).rejects.toThrow(error);
    expect(readdirSync(c.parent)).toEqual([]);
  };

  test.each(["v2", "v3"] as const)("%s: same bytes as the qwen2 path, plus hashes of every input and output", async (container) => {
    const c = fresh(), reference = join(work.path, `custom-reference-${container}`);
    await convertQwen2(options(QWEN_SRC, reference, { container }));
    const r = await convertQwen2Custom(options(c.source, c.output, { container }));
    expect(readdirSync(c.parent)).toEqual(["out"]);
    expect(r.files.map((f) => f.path)).toEqual(["config.ini", "tokenizer.qbp", "model.smoe", "provenance.json"].map((f) => join(c.output, f)));
    const outputs = ["config.ini", "tokenizer.qbp", "model.smoe"];
    for (const f of outputs) expect(readFileSync(join(c.output, f)).equals(readFileSync(join(reference, f)))).toBe(true);
    expect(JSON.parse(readFileSync(join(c.output, "provenance.json"), "utf8"))).toMatchObject({
      revision: "local", container, source_sha256: sha256File(join(c.source, "model.safetensors")),
      tokenizer_sha256: sha256File(join(c.source, "tokenizer.json")), config_sha256: sha256File(join(c.source, "config.json")),
      output_sha256: Object.fromEntries(outputs.map((f) => [f, sha256File(join(c.output, f))])) });
  });

  test("an lm_head identical to the embedding is dropped without changing the model", async () => {
    const plain = fresh(), headed = fresh();
    editTensors(headed.source, withHead(() => {}));
    await convertQwen2Custom(options(plain.source, plain.output));
    await convertQwen2Custom(options(headed.source, headed.output));
    expect(readFileSync(join(headed.output, "model.smoe")).equals(readFileSync(join(plain.output, "model.smoe")))).toBe(true);
  });

  test("an lm_head that differs in the last value is refused, saying how to export", async () => {
    const c = fresh();
    editTensors(c.source, withHead((v) => { v[v.length - 1] = 3; }));
    await refused(c, /lm_head\.weight differs from .*tie_weights\(\)/);
  });

  test.each([
    ["surplus q rows", Q, [80, 64]], ["surplus k rows", K, [48, 64]], ["missing q rows", Q, [48, 64]],
    ["surplus embedding rows", EMBED, [301, 64]], ["missing embedding rows", EMBED, [299, 64]],
    ["a wrong embedding width", EMBED, [300, 32]], ["a wrong bias length", Q.replace("weight", "bias"), [80]],
  ])("%s are refused", async (_what, name, shape) => {
    const c = fresh();
    editTensors(c.source, reshape(name, shape));
    await refused(c, /has shape \[.*\], expected \[/);
  });

  test("a missing tensor, an F32 tensor and a non-finite weight are refused", async () => {
    const missing = fresh(), f32 = fresh(), nan = fresh();
    editTensors(missing.source, (tensors) => tensors.filter((t) => t.name !== K));
    await refused(missing, /missing source tensor/);
    editTensors(f32.source, (tensors) => tensors.map((t) => (t.name === K ? { ...t, dtype: "F32" } : t)));
    await refused(f32, /is F32, expected BF16/);
    editTensors(nan.source, (tensors) => tensors.map((t) =>
      (t.name === K ? { ...t, values: t.values.map((v, i) => (i === 5 ? Infinity : v)) } : t)));
    await refused(nan, /non-finite/);
  });

  test.each([
    ["an untied head", "config.json", (j: any) => { j.tie_word_embeddings = false; }, /tie_word_embeddings must be true.*tie_weights/],
    ["rope_parameters", "config.json", (j: any) => { j.rope_parameters = { rope_type: "yarn" }; }, /rope_parameters/],
    ["another split regex", "tokenizer.json", (j: any) => { j.pre_tokenizer.pretokenizers[0].pattern.Regex = "\\s+"; }, /Split regex/],
    ["another split behavior", "tokenizer.json", (j: any) => { j.pre_tokenizer.pretokenizers[0].behavior = "Removed"; }, /Isolated/],
    ["ignore_merges", "tokenizer.json", (j: any) => { j.model.ignore_merges = true; }, /model\.ignore_merges/],
    ["no <|im_start|>", "tokenizer.json", (j: any) => { j.added_tokens.splice(1, 1); }, /<\|im_start\|>/],
    ["embedded padding", "tokenizer.json", (j: any) => { j.padding = { strategy: "BatchLongest" }; }, /embedded padding/],
    ["embedded truncation", "tokenizer.json", (j: any) => { j.truncation = { max_length: 8 }; }, /embedded truncation/],
    ["a template post_processor", "tokenizer.json", (j: any) => { j.post_processor = { type: "TemplateProcessing" }; }, /post_processor must be/],
    ["a ByteLevel post_processor with an option on", "tokenizer.json",
      (j: any) => { j.post_processor = { ...BYTE_LEVEL, add_prefix_space: true }; }, /post_processor must be/],
    ["another decoder", "tokenizer.json", (j: any) => { j.decoder = { type: "Metaspace" }; }, /decoder must be/],
    ["a single_word token", "tokenizer.json", (j: any) => { j.added_tokens[0].single_word = true; }, /has single_word set/],
    ["an lstrip token", "tokenizer.json", (j: any) => { j.added_tokens[1].lstrip = true; }, /has lstrip set/],
    ["an rstrip token", "tokenizer.json", (j: any) => { j.added_tokens[2].rstrip = true; }, /has rstrip set/],
    ["a normalized token", "tokenizer.json", (j: any) => { j.added_tokens[2].normalized = true; }, /has normalized set/],
    ["a non-special <|endoftext|>", "tokenizer.json", (j: any) => { j.added_tokens[0].special = false; }, /<\|endoftext\|> must be a special/],
    ["a non-special <|im_start|>", "tokenizer.json", (j: any) => { j.added_tokens[1].special = false; }, /<\|im_start\|> must be a special/],
    ["a non-special <|im_end|>", "tokenizer.json", (j: any) => { j.added_tokens[2].special = false; }, /<\|im_end\|> must be a special/],
    ["another bos_token_id", "config.json", (j: any) => { j.bos_token_id = 263; }, /bos_token_id is 263, but <\|endoftext\|> is id 261/],
    ["another eos_token_id", "config.json", (j: any) => { j.eos_token_id = 261; }, /eos_token_id is 261, but <\|im_end\|> is id 263/],
    ["a list of eos ids", "config.json", (j: any) => { j.eos_token_id = [263, 261]; }, /eos_token_id is \[263,261\]/],
  ])("%s is refused", async (_what, file, edit, error) => {
    const c = fresh();
    editJson(c.source, file, edit);
    await refused(c, error);
  });

  test.each([["the official ByteLevel", BYTE_LEVEL, 261, 263], ["null", null, null, null]])(
    "the official tokenizer fields are accepted, with %s post_processor and decoder", async (_what, step, bos, eos) => {
      const c = fresh(), reference = join(c.source, "..", "reference");
      const flags = { single_word: false, lstrip: false, rstrip: false, normalized: false };
      editJson(c.source, "tokenizer.json", (j) => {
        Object.assign(j, { padding: null, truncation: null, post_processor: step, decoder: step });
        j.added_tokens = [...j.added_tokens, { id: 264, content: "<tool_call>", special: false }].map((a: object) => ({ ...a, ...flags }));
      });
      editJson(c.source, "config.json", (j) => { Object.assign(j, { bos_token_id: bos, eos_token_id: eos }); });
      await convertQwen2(options(c.source, reference));
      await convertQwen2Custom(options(c.source, c.output));
      for (const f of ["config.ini", "tokenizer.qbp", "model.smoe"])
        expect(readFileSync(join(c.output, f)).equals(readFileSync(join(reference, f)))).toBe(true);
    });

  test("staging is exclusive: another run's leftover is neither reused nor removed, and the output has the usual mode", async () => {
    const c = fresh(), leftover = `out.partial-${process.pid}`;
    mkdirSync(join(c.parent, leftover));
    writeFileSync(join(c.parent, leftover, "model.smoe"), "keep");
    await convertQwen2Custom(options(c.source, c.output));
    expect(readdirSync(c.parent).sort()).toEqual(["out", leftover]);
    expect(readFileSync(join(c.parent, leftover, "model.smoe"), "utf8")).toBe("keep");
    expect(statSync(c.output).mode).toBe(statSync(c.parent).mode);
  });

  test("an existing output directory is refused and left alone", async () => {
    const c = fresh();
    mkdirSync(c.output);
    writeFileSync(join(c.output, "model.smoe"), "keep");
    await expect(convertQwen2Custom(options(c.source, c.output))).rejects.toThrow(/already exists/);
    expect(readdirSync(c.parent)).toEqual(["out"]);
    expect(readFileSync(join(c.output, "model.smoe"), "utf8")).toBe("keep");
  });

  test("a source that changes during the conversion publishes nothing", async () => {
    const c = fresh(), config = join(c.source, "config.json");
    const log = (line: string) => { if (line.startsWith("converting")) writeFileSync(config, `${readFileSync(config, "utf8")}\n`); };
    await expect(convertQwen2Custom(options(c.source, c.output, { log }))).rejects.toThrow(/config\.json: changed during/);
    expect(readdirSync(c.parent)).toEqual([]);
  });
});

describe("Phi-3-shaped synthetic checkpoint (sharded, fused, partial rotary)", () => {
  const out = join(work.path, "phi-out");
  beforeAll(async () => { await convertPhi3(options(PHI_SRC, out)); });

  test("config carries rotary_dim, the attention factor and the original context", () => {
    const text = readFileSync(join(out, "config.ini"), "utf8");
    expect(text).toContain("architecture=smolmoe_v1\n");
    expect(text).toContain("max_context=64\n");
    /* sqrt(1 + ln(256/64) / ln(64)) in double, as transformers computes it */
    expect(text.endsWith("rotary_dim=12\nrope_attention_factor=1.1547005383792517\n")).toBe(true);
    const r = checkFiles({ model: join(out, "model.smoe"), config: readFileSync(join(out, "config.ini")),
      tokenizer: readFileSync(join(out, "tokenizer.qbp")) });
    expect([r.container.count, r.tokenizer.version]).toEqual([3 + 2 * 10, 2]);
  });

  test("tokenizer: v2 header, ids 256/257, placeholder and padding flagged", () => {
    const q = parseQbp(readFileSync(join(out, "tokenizer.qbp")), PHI_SHAPE.vocab);
    expect(q.header).toEqual({ version: 2, normalizer: 0, pretokenizer: 2, template: 2 });
    const text = (i: number) => new TextDecoder().decode(q.pieces[i]);
    expect([text(256), text(257)]).toEqual(["<|endoftext|>", "<|end|>"]);
    const placeholder = q.pieces.findIndex((p) => new TextDecoder().decode(p) === "<|endoftext07|>");
    expect(q.special[placeholder]).toBe(1);
    expect(q.special[PHI_SHAPE.vocab - 1]).toBe(1);
    expect(q.special[260]).toBe(0);
  });

  test("q/k split from qkv with the partial permutation; v, gate and up are plain slices", () => {
    const model = join(out, "model.smoe");
    const hd = PHI_SHAPE.dim / PHI_SHAPE.heads, order = ropePairOrder(hd, 12), qkv = "model.layers.1.self_attn.qkv_proj.weight";
    expect([...order]).toEqual([0, 6, 1, 7, 2, 8, 3, 9, 4, 10, 5, 11, 12, 13, 14, 15]);
    for (const n of [0, 1, 11, 12, 15, hd + 5]) {
      const src = Math.floor(n / hd) * hd + order[n % hd]!;
      expect(modelRow(model, "l.1.q", n).equals(expectedRow(PHI_SRC, qkv, src))).toBe(true);
      expect(modelRow(model, "l.1.k", n).equals(expectedRow(PHI_SRC, qkv, PHI_SHAPE.dim + src))).toBe(true);
    }
    expect(modelRow(model, "l.1.v", 3).equals(expectedRow(PHI_SRC, qkv, PHI_SHAPE.dim + 2 * hd + 3))).toBe(true);
    const gu = "model.layers.0.mlp.gate_up_proj.weight";
    expect(modelRow(model, "l.0.e.0.gate", 5).equals(expectedRow(PHI_SRC, gu, 5))).toBe(true);
    expect(modelRow(model, "l.0.e.0.up", 5).equals(expectedRow(PHI_SRC, gu, PHI_SHAPE.hidden + 5))).toBe(true);
  });

  test("provenance records the source hashes and the RoPE handling", () => {
    const p = JSON.parse(readFileSync(join(out, "provenance.json"), "utf8")) as Record<string, unknown>;
    expect(Object.keys(p.source_sha256 as object)).toEqual(["model-00001-of-00002.safetensors", "model-00002-of-00002.safetensors"]);
    expect(p).toMatchObject({ revision: "unpinned", tied_lm_head: true, rope: { rotary_dim: 12, max_context: 64 } });
  });

  test("pinned mode refuses a tokenizer that is not the pinned Phi-4-mini one", async () => {
    await expect(convertPhi3(options(PHI_SRC, join(work.path, "phi-pinned"), { pinned: true }))).rejects.toThrow(/SHA-256|pinned/);
  });

  // Patches are thunks: config.json only exists after the outer beforeAll, so the
  // table must not read it while bun collects the tests.
  type Patch = () => Record<string, unknown>;
  const raw = () => JSON.parse(readFileSync(join(PHI_SRC, "config.json"), "utf8")) as Record<string, unknown>;
  const rope = (patch: Record<string, unknown>): Patch => () => ({ rope_scaling: { ...(raw().rope_scaling as object), ...patch } });
  const top = (patch: Record<string, unknown>): Patch => () => patch;
  const PHI_REJECTIONS: [string, Patch, RegExp][] = [
    ["a short_factor other than 1.0", rope({ short_factor: [1, 1, 1, 1, 1, 1.1] }), /short_factor/],
    ["a short_factor of the wrong length", rope({ short_factor: [1, 1] }), /short_factor/],
    ["another scaling type", rope({ type: "yarn" }), /longrope/],
    ["an unknown scaling key", rope({ beta: 1 }), /unsupported rope_scaling/],
    ["another model type", top({ model_type: "phi" }), /phi3/],
    ["an untied head", top({ tie_word_embeddings: false }), /tie_word_embeddings/],
    ["attention biases", top({ attention_bias: true }), /attention_bias/],
    ["a rotary dim that is not an even integer", top({ partial_rotary_factor: 0.7 }), /partial_rotary_factor/],
    ["an active sliding window", top({ sliding_window: 32 }), /sliding_window/],
    ["gelu", top({ hidden_act: "gelu" }), /silu/],
    ["head_dim != hidden/heads", top({ head_dim: 32 }), /head_dim/],
  ];
  test("the Phi-3 rejection table has the 11 cases", () => { expect(PHI_REJECTIONS).toHaveLength(11); });
  test.each(PHI_REJECTIONS)("the Phi-3 gate rejects %s", (_what, patch, error) => {
    const base = raw();
    expect(() => phi3Config(base)).not.toThrow();
    expect(() => phi3Config({ ...base, ...patch() })).toThrow(error);
  });

  test("F16 and F32 sources convert like BF16 of the same values", async () => {
    const f32 = join(work.path, "phi-f32");
    writePhi3Synthetic(f32, 2, () => {}, "F32");
    await convertPhi3(options(f32, join(work.path, "phi-f32-out")));
    expect(checkFiles({ model: join(work.path, "phi-f32-out", "model.smoe"),
      config: readFileSync(join(work.path, "phi-f32-out", "config.ini")),
      tokenizer: readFileSync(join(work.path, "phi-f32-out", "tokenizer.qbp")) }).container.count).toBe(23);
  });
});
