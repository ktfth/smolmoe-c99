/**
 * Qwen2 (Qwen2.5-0.5B-Instruct, Qwen2.5-1.5B-Instruct) -> smolmoe, a TypeScript
 * port of tools/import_qwen2.py + tools/q8pack.c that reproduces the shipped
 * 0.5B files byte for byte: config.ini, tokenizer.qbp (v1), model.smoe (v2,
 * compact), provenance.json and LICENSE-Qwen.txt.
 */
import { existsSync, lstatSync, mkdirSync, mkdtempSync, renameSync, rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";

import { type ModelConfig, formatConfig, parseConfig, tensorSpecs } from "../smoe/config";
import { encodeQbp, parseQbp } from "../smoe/qbp";
import { buildTokenizer, readHfBpe } from "./bpe-tokenizer";
import {
  type ConvertOptions, type ConvertReport, type Json, asObject, canonicalJson, copyLicense, intField, numField,
  readJsonFile, report, writeAtomic,
} from "./common";
import type { PinnedFile } from "./fetch";
import { sha256File, sha256Files } from "./hash";
import { qkRows, rangeRows } from "./permute";
import { type ModelPlan, type TensorSource, checkPlan, writeModel } from "./pipeline";
import { type Checkpoint, type HfTensor, openCheckpoint, readTensorBytes } from "./safetensors";

export interface Qwen2Pin {
  readonly repo: string;
  readonly revision: string;
  readonly modelSha256: string;
  readonly tokenizerSha256: string;
  readonly configSha256: string;
}

/** The pinned checkpoints, by size. Both share the tokenizer (same SHA-256) and the tied-head shape. */
export const QWEN2_PINS = {
  "0.5b": {
    repo: "Qwen/Qwen2.5-0.5B-Instruct",
    revision: "eaa56b503cc0a8a4d15de1dd8bd2a7e95a716be2",
    modelSha256: "fdf756fa7fcbe7404d5c60e26bff1a0c8b8aa1f72ced49e7dd0210fe288fb7fe",
    tokenizerSha256: "c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539",
    configSha256: "18e18afcaccafade98daf13a54092927904649e1dd4eba8299ab717d5d94ff45",
  },
  "1.5b": {
    repo: "Qwen/Qwen2.5-1.5B-Instruct",
    revision: "989aa7980e4cf806f80c7fef2b1adb7bc71aa306",
    modelSha256: "dd924a11b4c220f385b51ffa522daea7c9f3d850e31b162bb5661df483c6d3ee",
    tokenizerSha256: "c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539",
    configSha256: "98d2ff8cc47488d08a2b0b3acf4eb99ef210779b42bd48605f6b8e36acdbf670",
  },
} as const satisfies Record<string, Qwen2Pin>;

export type Qwen2Size = keyof typeof QWEN2_PINS;

/** The shipped model. */
export const QWEN2: Qwen2Pin = QWEN2_PINS["0.5b"];

/** What an unpinned conversion records: not a revision it never checked. */
const UNPINNED: Qwen2Pin = { repo: "unpinned qwen2 checkpoint", revision: "unpinned", modelSha256: "",
  tokenizerSha256: "", configSha256: "" };

const QWEN2_SPECIAL_IDS = { "<|endoftext|>": 151643, "<|im_start|>": 151644, "<|im_end|>": 151645 } as const;

export function isQwen2Size(s: string): s is Qwen2Size {
  return Object.hasOwn(QWEN2_PINS, s);
}

/**
 * The files tools/import_qwen2.py fetch() downloads. LICENSE comes from main, like the Python, and is not
 * hash-pinned (it is only copied next to the model).
 */
export function qwen2Files(pin: Qwen2Pin): readonly PinnedFile[] {
  return [
    { name: "config.json", revision: pin.revision, sha256: pin.configSha256 },
    { name: "tokenizer.json", revision: pin.revision, sha256: pin.tokenizerSha256 },
    { name: "LICENSE", revision: "main" },
    { name: "model.safetensors", revision: pin.revision, sha256: pin.modelSha256 },
  ];
}

export const QWEN2_FILES: readonly PinnedFile[] = qwen2Files(QWEN2);

/** The pinned checkpoint a config.json belongs to, told apart by its SHA-256. */
function pinOf(configPath: string): Qwen2Pin {
  const digest = sha256File(configPath);
  const pin = Object.values(QWEN2_PINS).find((p) => p.configSha256 === digest);
  if (!pin) throw new Error(`${configPath}: SHA-256 matches no pinned revision (${Object.keys(QWEN2_PINS).join(", ")})`);
  return pin;
}

const QWEN2_REGEX = "(?i:'s|'t|'re|'ve|'m|'ll|'d)|[^\\r\\n\\p{L}\\p{N}]?\\p{L}+|\\p{N}| ?[^\\s\\p{L}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+";

/** The import_qwen2.py gate (plus head_dim), mapped to a dense one-expert config. tied: the output head is the
 * embedding (Qwen2.5), or its own lm_head.weight (the DeepSeek-R1 distills). */
export function qwen2Config(json: unknown, tied = true): ModelConfig {
  const raw = asObject(json, "config.json");
  if (raw.model_type !== "qwen2" || raw.use_sliding_window || raw.rope_scaling || raw.hidden_act !== "silu" ||
    Boolean(raw.tie_word_embeddings) !== tied)
    throw new Error(`config.json: only full-attention, ${tied ? "tied" : "untied"}-head Qwen2 SiLU supported`);
  const dim = intField(raw, "hidden_size", "config.json"), heads = intField(raw, "num_attention_heads", "config.json");
  if (raw.head_dim !== undefined && raw.head_dim !== dim / heads) throw new Error("config.json: head_dim must be hidden_size / heads");
  const config: ModelConfig = {
    architecture: "smolmoe_qwen2", dim, hidden_dim: intField(raw, "intermediate_size", "config.json"),
    layers: intField(raw, "num_hidden_layers", "config.json"), heads,
    kv_heads: intField(raw, "num_key_value_heads", "config.json"), experts: 1, top_k: 1,
    vocab_size: intField(raw, "vocab_size", "config.json"), max_context: intField(raw, "max_position_embeddings", "config.json"),
    shared_experts: 0, bos_id: 256, eos_id: 257, rms_eps: numField(raw, "rms_norm_eps", "config.json"),
    rope_theta: numField(raw, "rope_theta", "config.json"),
  };
  return parseConfig(formatConfig(config)); /* written, then re-read through the validator */
}

export function gateTokenizer(t: Json): void {
  if (canonicalJson(t.normalizer) !== canonicalJson({ type: "NFC" })) throw new Error("tokenizer.json: normalizer must be NFC");
  const pre = asObject(t.pre_tokenizer, "tokenizer.json pre_tokenizer");
  const steps = Array.isArray(pre.pretokenizers) ? pre.pretokenizers as unknown[] : [];
  const split = asObject(steps[0] ?? {}, "pre_tokenizer step"), bytes = asObject(steps[1] ?? {}, "pre_tokenizer step");
  if (pre.type !== "Sequence" || steps.length !== 2 || split.type !== "Split" ||
    canonicalJson(split.pattern) !== canonicalJson({ Regex: QWEN2_REGEX }) || bytes.type !== "ByteLevel" || bytes.use_regex !== false)
    throw new Error("tokenizer.json: pre_tokenizer must be Qwen2's Split regex + ByteLevel");
}

export interface QwenTokenizer {
  readonly bytes: Uint8Array;
  readonly oldIds: Uint32Array;
}

export function qwen2Tokenizer(json: unknown, vocab: number, pinned: boolean): QwenTokenizer {
  const t = asObject(json, "tokenizer.json");
  gateTokenizer(t);
  const hf = readHfBpe(t);
  if (pinned) {
    for (const [content, id] of Object.entries(QWEN2_SPECIAL_IDS))
      if (!hf.added.some((a) => a.id === id && a.content === content)) throw new Error(`tokenizer.json: ${content} is not id ${id}`);
  }
  const built = buildTokenizer(hf, { vocabSize: vocab, bos: "<|endoftext|>", eos: "<|im_end|>", flagUnreachable: false });
  const imStarts = hf.added.filter((a) => a.content === "<|im_start|>");
  if (imStarts.length !== 1) throw new Error("tokenizer.json: exactly one <|im_start|> added token is required");
  const imStart = imStarts[0]!;
  const bytes = encodeQbp({ header: { version: 1, imStart: built.toNew[imStart.id]! }, pieces: built.pieces,
    special: built.special, merges: built.merges });
  parseQbp(bytes, vocab);
  return { bytes, oldIds: built.oldIds };
}

export function qwen2Plan(c: ModelConfig, ckpt: Checkpoint, oldIds: Uint32Array, tied = true): ModelPlan {
  const get = (name: string): HfTensor => {
    const t = ckpt.tensors.get(name);
    if (!t) throw new Error(`missing source tensor ${name}`);
    if (t.dtype !== "BF16") throw new Error(`unexpected tensor: ${name} is ${t.dtype}, expected BF16`);
    return t;
  };
  const hd = c.dim / c.heads;
  const rows = (name: string, map?: Uint32Array): TensorSource => {
    const tensor = get(name);
    return { kind: "rows", tensor, rows: map ?? rangeRows(0, tensor.shape[0] ?? 0) };
  };
  const vector = (name: string, count?: number): TensorSource =>
    ({ kind: "vector", tensor: get(name), ...(count ? { heads: { count, headDim: hd, rotaryDim: hd } } : {}) });
  const s = new Map<string, TensorSource>([
    ["embed", rows("model.embed_tokens.weight", oldIds)], ["final_norm", vector("model.norm.weight")],
    ["lm_head", tied ? { kind: "alias" } : rows("lm_head.weight", oldIds)],
  ]);
  for (let l = 0; l < c.layers; l++) {
    const p = `model.layers.${l}.`, n = `l.${l}.`;
    s.set(`${n}attn_norm`, vector(`${p}input_layernorm.weight`));
    s.set(`${n}ffn_norm`, vector(`${p}post_attention_layernorm.weight`));
    s.set(`${n}q`, rows(`${p}self_attn.q_proj.weight`, qkRows(0, c.heads, hd, hd)));
    s.set(`${n}k`, rows(`${p}self_attn.k_proj.weight`, qkRows(0, c.kv_heads, hd, hd)));
    s.set(`${n}v`, rows(`${p}self_attn.v_proj.weight`));
    s.set(`${n}o`, rows(`${p}self_attn.o_proj.weight`));
    s.set(`${n}q_bias`, vector(`${p}self_attn.q_proj.bias`, c.heads));
    s.set(`${n}k_bias`, vector(`${p}self_attn.k_proj.bias`, c.kv_heads));
    s.set(`${n}v_bias`, vector(`${p}self_attn.v_proj.bias`));
    s.set(`${n}router`, { kind: "zeros" });
    for (const m of ["gate", "up", "down"]) s.set(`${n}e.0.${m}`, rows(`${p}mlp.${m}_proj.weight`));
  }
  /* checkPlan only bounds the row maps, so a q/k/embed source with surplus rows would pass it. */
  for (const spec of tensorSpecs(c)) {
    const source = s.get(spec.name);
    if (!source || !("tensor" in source)) continue;
    const { name, shape } = source.tensor, want = spec.kind === "vector" ? [spec.cols] : [spec.rows, spec.cols];
    if (canonicalJson(shape) !== canonicalJson(want))
      throw new Error(`source ${name} has shape [${shape.join(", ")}], expected [${want.join(", ")}]`);
  }
  const plan = { config: c, sources: s };
  checkPlan(plan, ckpt);
  return plan;
}

const provenanceRecord = (modelSha256: string, tokenizerSha256: string, pin: Qwen2Pin) => ({
  model: pin.repo, revision: pin.revision, source_sha256: modelSha256, tokenizer_sha256: tokenizerSha256,
  quantization: "lossy Q8 block32", qk_permutation: "split-half rotary to adjacent-pair, including bias",
  tied_lm_head: true, full_kimi_compatible: false,
});

/** The exact record import_qwen2.py writes (json.dumps(indent=2) + newline). */
export function qwen2Provenance(modelSha256: string, tokenizerSha256: string, pin: Qwen2Pin = QWEN2): string {
  return `${JSON.stringify(provenanceRecord(modelSha256, tokenizerSha256, pin), null, 2)}\n`;
}

export async function convertQwen2(o: ConvertOptions): Promise<ConvertReport> {
  const started = performance.now();
  const configPath = join(o.source, "config.json"), tokenizerPath = join(o.source, "tokenizer.json");
  const pin = o.pinned ? pinOf(configPath) : UNPINNED;
  if (o.pinned && sha256File(tokenizerPath) !== pin.tokenizerSha256)
    throw new Error(`${tokenizerPath}: SHA-256 does not match revision ${pin.revision}`);
  const config = qwen2Config(readJsonFile(configPath));
  const tokenizer = qwen2Tokenizer(readJsonFile(tokenizerPath), config.vocab_size, o.pinned);
  const ckpt = openCheckpoint(o.source);
  const modelPath = join(o.source, "model.safetensors");
  if (ckpt.files.length !== 1 || ckpt.files[0] !== modelPath) throw new Error("Qwen2 conversion expects a single model.safetensors");
  const plan = qwen2Plan(config, ckpt, tokenizer.oldIds);
  mkdirSync(o.output, { recursive: true });
  const hashes = sha256Files([modelPath, tokenizerPath]);
  hashes.catch(() => undefined); /* observed before the rename below */
  const files = [join(o.output, "config.ini"), join(o.output, "tokenizer.qbp"), join(o.output, "model.smoe"),
    join(o.output, "provenance.json")];
  /* Side files are written only once the sources are verified, and before the model lands. */
  const beforeRename = async () => {
    const h = await hashes;
    if (o.pinned && h.get(modelPath) !== pin.modelSha256) throw new Error("official model checksum mismatch");
    writeAtomic(files[0]!, formatConfig(config));
    writeAtomic(files[1]!, tokenizer.bytes);
    writeAtomic(files[3]!, qwen2Provenance(h.get(modelPath)!, h.get(tokenizerPath)!, pin));
  };
  o.log(`converting ${config.layers} layers with ${o.threads} thread(s)`);
  await writeModel(plan, { output: files[2]!, container: o.container, threads: o.threads, tokenizer: tokenizer.bytes,
    log: o.log, beforeRename });
  return report([...files, copyLicense(o.source, o.output, "LICENSE-Qwen.txt")], started);
}

/* ---- qwen2-custom: a local, unpinned Qwen2 checkpoint (e.g. a fine-tuned or distilled one) ---- */

const LOCAL: Qwen2Pin = { ...UNPINNED, repo: "local qwen2 checkpoint", revision: "local" };
const HEAD = "lm_head.weight", EMBED = "model.embed_tokens.weight";
const HOW_TO_EXPORT = "Export with the head tied: set model.config.tie_word_embeddings = True, call model.tie_weights(), then " +
  "model.to(torch.bfloat16).save_pretrained(DIR, safe_serialization=True). Tying discards a head trained separately, " +
  "so such a model must be trained with the head tied";

/** Beyond qwen2Config: settings it would ignore or report without saying how to fix the export. */
function gateCustomConfig(json: unknown): void {
  const raw = asObject(json, "config.json");
  if (raw.tie_word_embeddings !== true) throw new Error(`config.json: tie_word_embeddings must be true. ${HOW_TO_EXPORT}`);
  if (raw.rope_parameters)
    throw new Error("config.json: rope_parameters is not supported; export plain RoPE as a top-level rope_theta");
}

/** The official post_processor and decoder. */
const NEUTRAL_BYTE_LEVEL = { type: "ByteLevel", add_prefix_space: false, trim_offsets: false, use_regex: false };

/** Beyond gateTokenizer: options that the pinned SHA-256 settles for the official files. */
function gateCustomTokenizer(json: unknown): void {
  const t = asObject(json, "tokenizer.json");
  gateTokenizer(t);
  const [split, bytes] = (t.pre_tokenizer as { pretokenizers: [Json, Json] }).pretokenizers;
  if (split.behavior !== "Isolated" || split.invert || bytes.add_prefix_space)
    throw new Error("tokenizer.json: pre_tokenizer must split as Isolated, not inverted, without add_prefix_space");
  const model = asObject(t.model, "tokenizer.json model");
  for (const key of ["dropout", "unk_token", "continuing_subword_prefix", "end_of_word_suffix", "byte_fallback", "ignore_merges"])
    if (model[key]) throw new Error(`tokenizer.json: model.${key} is not supported; Qwen2 uses plain BPE`);
  /* buildTokenizer reads none of the following, yet each can change the ids or text HF produces. */
  for (const key of ["padding", "truncation"])
    if (t[key] !== undefined && t[key] !== null) throw new Error(`tokenizer.json: embedded ${key} is not supported; save it as null`);
  for (const key of ["post_processor", "decoder"])
    if (t[key] !== undefined && t[key] !== null && canonicalJson(t[key]) !== canonicalJson(NEUTRAL_BYTE_LEVEL))
      throw new Error(`tokenizer.json: ${key} must be null or Qwen2's ByteLevel with every option false`);
  if (!Array.isArray(t.added_tokens)) throw new Error("tokenizer.json: added_tokens must be an array");
  (t.added_tokens as unknown[]).forEach((x, i) => {
    const a = asObject(x, `tokenizer.json added_tokens[${i}]`);
    for (const key of ["single_word", "lstrip", "rstrip", "normalized"])
      if (a[key]) throw new Error(`tokenizer.json: added token ${String(a.content)} has ${key} set, which is not supported`);
    if (Object.hasOwn(QWEN2_SPECIAL_IDS, String(a.content)) && a.special !== undefined && a.special !== true)
      throw new Error(`tokenizer.json: ${String(a.content)} must be a special token`);
  });
}

/** bos/eos in config.json, when set, must name the source ids that became runtime ids 256/257. */
function gateCustomTokenIds(json: unknown, config: ModelConfig, oldIds: Uint32Array): void {
  const raw = asObject(json, "config.json");
  for (const [key, content, id] of [["bos_token_id", "<|endoftext|>", oldIds[config.bos_id]],
    ["eos_token_id", "<|im_end|>", oldIds[config.eos_id]]] as const) {
    const value = raw[key];
    if (value !== undefined && value !== null && value !== id)
      throw new Error(`config.json: ${key} is ${JSON.stringify(value)}, but ${content} is id ${id} in tokenizer.json`);
  }
}

function sameBytes(a: HfTensor, b: HfTensor): boolean {
  const block = 4 << 20;
  for (let at = 0; at < a.bytes; at += block) {
    const part = (t: HfTensor) => readTensorBytes({ ...t, offset: t.offset + at, bytes: Math.min(block, a.bytes - at) });
    if (Buffer.compare(part(a), part(b))) return false;
  }
  return true;
}

/** Drops an explicit lm_head only when it is bit-identical to the embedding the runtime will use instead. */
function dropTiedHead(ckpt: Checkpoint): Checkpoint {
  const head = ckpt.tensors.get(HEAD), embed = ckpt.tensors.get(EMBED);
  if (!head || !embed) return ckpt; /* a missing embedding is reported by the plan */
  if (head.dtype !== embed.dtype || canonicalJson(head.shape) !== canonicalJson(embed.shape) || !sameBytes(head, embed))
    throw new Error(`${HEAD} differs from ${EMBED}. ${HOW_TO_EXPORT}`);
  return { ...ckpt, tensors: new Map([...ckpt.tensors].filter(([name]) => name !== HEAD)) };
}

function refuseExisting(output: string): void {
  if (lstatSync(output, { throwIfNoEntry: false })) throw new Error(`${output} already exists; choose a new output directory`);
}

/**
 * Same mapping and bytes as convertQwen2, without the pins. Everything is written inside an exclusive sibling
 * directory and renamed to `output` only once the model is checked and the sources still hash as they did before
 * being read.
 */
export async function convertQwen2Custom(o: ConvertOptions): Promise<ConvertReport> {
  const started = performance.now();
  const output = resolve(o.output);
  refuseExisting(output);
  const configPath = join(o.source, "config.json"), tokenizerPath = join(o.source, "tokenizer.json");
  const modelPath = join(o.source, "model.safetensors");
  if (!existsSync(modelPath))
    throw new Error(`${modelPath} not found: qwen2-custom expects a single file; raise max_shard_size in save_pretrained`);
  const sources = [modelPath, tokenizerPath, configPath];
  const before = await sha256Files(sources);
  const configJson = readJsonFile(configPath), tokenizerJson = readJsonFile(tokenizerPath);
  gateCustomConfig(configJson);
  gateCustomTokenizer(tokenizerJson);
  const config = qwen2Config(configJson);
  const tokenizer = qwen2Tokenizer(tokenizerJson, config.vocab_size, false);
  gateCustomTokenIds(configJson, config, tokenizer.oldIds);
  const plan = qwen2Plan(config, dropTiedHead(openCheckpoint(o.source)), tokenizer.oldIds);

  mkdirSync(dirname(output), { recursive: true });
  const holder = mkdtempSync(`${output}.partial-`); /* a sibling, so the rename stays on one filesystem */
  try {
    const staging = join(holder, "out"); /* mkdtemp makes 0700; the published directory keeps the usual umask mode */
    mkdirSync(staging);
    const names = ["config.ini", "tokenizer.qbp", "model.smoe"], staged = names.map((name) => join(staging, name));
    writeAtomic(staged[0]!, formatConfig(config));
    writeAtomic(staged[1]!, tokenizer.bytes);
    o.log(`converting ${config.layers} layers with ${o.threads} thread(s)`);
    await writeModel(plan, { output: staged[2]!, container: o.container, threads: o.threads, tokenizer: tokenizer.bytes, log: o.log });
    const after = await sha256Files([...sources, ...staged]);
    for (const path of sources)
      if (after.get(path) !== before.get(path)) throw new Error(`${path}: changed during the conversion`);
    const provenance = { ...provenanceRecord(before.get(modelPath)!, before.get(tokenizerPath)!, LOCAL),
      config_sha256: before.get(configPath)!, container: o.container,
      output_sha256: Object.fromEntries(names.map((name, i) => [name, after.get(staged[i]!)!])) };
    writeAtomic(join(staging, "provenance.json"), `${JSON.stringify(provenance, null, 2)}\n`);
    const license = copyLicense(o.source, staging, "LICENSE-Qwen.txt");
    refuseExisting(output); /* it may have appeared meanwhile */
    renameSync(staging, output);
    return report([...names, "provenance.json", ...(license ? ["LICENSE-Qwen.txt"] : [])].map((name) => join(output, name)), started);
  } finally {
    try {
      rmSync(holder, { recursive: true, force: true });
    } catch (cleanup) {
      o.log(`could not remove ${holder}: ${cleanup instanceof Error ? cleanup.message : String(cleanup)}`);
    }
  }
}
