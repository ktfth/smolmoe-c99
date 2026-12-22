/**
 * Granite 3.1 1B A400M Instruct (GraniteMoeForCausalLM) -> smolmoe_v1 with router_softmax: 32 experts, 8 per
 * token, about 400M of 1.3B weights active, Apache 2.0.
 *
 * The block is Llama's (RMSNorm, GQA, SwiGLU, rotate_half RoPE) plus four multipliers. The runtime has none of
 * them, so they go into the weights (transformers models/granitemoe/modeling_granitemoe.py):
 *
 *   attention  softmax(q.k * attention_multiplier); the runtime divides by sqrt(head_dim)
 *              -> q_proj * attention_multiplier * sqrt(head_dim)
 *   residual   x + block(x) * residual_multiplier     -> o_proj and every expert's output * residual_multiplier
 *   embedding  embed(ids) * embedding_multiplier      -> embed * embedding_multiplier
 *   logits     lm_head(norm(x)) / logits_scaling      -> final_norm / logits_scaling, and also / embedding_multiplier,
 *              because the head is the (now scaled) embedding
 *
 * Experts come packed: input_linear [E, 2H, D] is each expert's gate (rows 0..H-1) over its up, output_linear
 * [E, D, H] its down. The router's weights are a softmax of the top_k logits only.
 *
 * Tokenizer: GPT-2 byte-level BPE with GPT-2's own regex and no BOS. <|end_of_text|> is the source's BOS, EOS and
 * padding; here it is EOS (257), and 256, which the runtime never samples, is <|start_of_role|>, the marker that
 * opens every message. The vocabulary has no token for 14 bytes: 13 are in no UTF-8 text, and F1 only starts
 * characters of empty planes, which Hugging Face drops. The ids of 14 control tokens of StarCoder's, useless in a
 * chat, take those places and are flagged, so they are never produced.
 */
import { mkdirSync } from "node:fs";
import { join } from "node:path";

import { type ModelConfig, formatConfig, parseConfig } from "../smoe/config";
import { encodeQbp, GRANITE_EOS, GRANITE_ROLE_END, GRANITE_ROLE_START, NORMALIZER, parseQbp, PRETOKENIZER, TEMPLATE } from "../smoe/qbp";
import { buildTokenizer, byteAlphabet, readHfBpe } from "./bpe-tokenizer";
import { type ConvertOptions, type ConvertReport, type Json, asObject, canonicalJson, intField, numField, readJsonFile, report,
  writeAtomic } from "./common";
import type { PinnedFile } from "./fetch";
import { sha256Files } from "./hash";
import { qkRows, rangeRows } from "./permute";
import { type ModelPlan, type TensorSource, checkPlan, writeModel } from "./pipeline";
import { type Checkpoint, type HfTensor, openCheckpoint } from "./safetensors";

export const GRANITE_1B_A400M = {
  repo: "ibm-granite/granite-3.1-1b-a400m-instruct",
  revision: "0da7a48b0276d500ce5922fd2b33944091fc6c09",
  sha256: {
    "config.json": "f1b64813debfabeb9cc20f1a13ed8248da6774fe54e532d19912d4b3f2ab335d",
    "tokenizer.json": "ed944c0b3d71e2d651a5ba0f8e7b350faff30031c8e3353de70b12b9c1bf5654",
    "model.safetensors": "ac02591061f1344027a7e7b11dbb4143f75f166c47dc09b742f5de3ab1dde1d1",
  } as Readonly<Record<string, string>>,
} as const;

export const GRANITE_FILES: readonly PinnedFile[] = ["config.json", "tokenizer.json", "model.safetensors"]
  .map((name) => ({ name, revision: GRANITE_1B_A400M.revision, sha256: GRANITE_1B_A400M.sha256[name] }));

const PRE_TOKENIZER = { type: "ByteLevel", add_prefix_space: false, trim_offsets: true, use_regex: true };
const MODEL_FLAGS = { type: "BPE", dropout: null, unk_token: null, continuing_subword_prefix: "", end_of_word_suffix: "",
  fuse_unk: false, byte_fallback: false, ignore_merges: false };

const UNUSED_CONTROLS = ["<fim_prefix>", "<fim_middle>", "<fim_suffix>", "<fim_pad>", "<filename>", "<gh_stars>", "<issue_start>",
  "<issue_comment>", "<issue_closed>", "<jupyter_start>", "<jupyter_text>", "<jupyter_code>", "<jupyter_output>", "<empty_output>"];

/** What each kind of tensor is multiplied by so that a forward pass without multipliers gives the same logits. */
export interface GraniteScales {
  readonly embed: number;
  readonly q: number;
  readonly residual: number;
  readonly finalNorm: number;
}

export interface GraniteConfig {
  readonly config: ModelConfig;
  readonly scales: GraniteScales;
}

const falsy = (v: unknown) => v === undefined || v === null || v === false;

export function graniteConfig(json: unknown): GraniteConfig {
  const what = "config.json", raw = asObject(json, what);
  if (raw.model_type !== "granitemoe" || raw.hidden_act !== "silu" || !falsy(raw.attention_bias) || !falsy(raw.rope_scaling) ||
    raw.tie_word_embeddings !== true)
    throw new Error(`${what}: only GraniteMoe with SiLU, no bias, plain RoPE and a tied head`);
  const dim = intField(raw, "hidden_size", what), heads = intField(raw, "num_attention_heads", what);
  const config: ModelConfig = {
    architecture: "smolmoe_v1", dim, hidden_dim: intField(raw, "intermediate_size", what),
    layers: intField(raw, "num_hidden_layers", what), heads, kv_heads: intField(raw, "num_key_value_heads", what, heads),
    experts: intField(raw, "num_local_experts", what), top_k: intField(raw, "num_experts_per_tok", what),
    vocab_size: intField(raw, "vocab_size", what), max_context: intField(raw, "max_position_embeddings", what),
    shared_experts: 0, bos_id: 256, eos_id: 257, rms_eps: numField(raw, "rms_norm_eps", what),
    rope_theta: numField(raw, "rope_theta", what), router_softmax: 1,
  };
  const [embedding, attention, residual, logits] = ["embedding_multiplier", "attention_multiplier", "residual_multiplier",
    "logits_scaling"].map((k) => {
    const v = numField(raw, k, what);
    if (!(v > 0)) throw new Error(`${what}: ${k} must be positive`);
    return v;
  }) as [number, number, number, number];
  return {
    config: parseConfig(formatConfig(config)),
    scales: { embed: embedding, q: attention * Math.sqrt(dim / heads), residual, finalNorm: 1 / (logits * embedding) },
  };
}

function gateTokenizer(t: Json): void {
  const fail = (what: string) => new Error(`tokenizer.json: ${what}`);
  if (t.normalizer !== null && t.normalizer !== undefined) throw fail("normalizer must be null");
  if (canonicalJson(t.pre_tokenizer) !== canonicalJson(PRE_TOKENIZER)) throw fail("pre_tokenizer must be GPT-2's ByteLevel with its regex");
  if (asObject(t.decoder, "tokenizer.json decoder").type !== "ByteLevel") throw fail("decoder must be ByteLevel");
  const { vocab: _vocab, merges: _merges, ...flags } = asObject(t.model, "tokenizer.json model");
  if (canonicalJson(flags) !== canonicalJson(MODEL_FLAGS)) throw fail("model must be plain BPE (no dropout, unk, prefixes, byte fallback)");
}

export interface GraniteTokenizer {
  readonly bytes: Uint8Array;
  /** runtime id -> source id */
  readonly oldIds: Uint32Array;
  /** source id -> runtime id */
  readonly toNew: Uint32Array;
}

export function graniteTokenizer(json: unknown, vocab: number): GraniteTokenizer {
  const t = asObject(json, "tokenizer.json");
  gateTokenizer(t);
  const hf = readHfBpe(t), whole = byteAlphabet().every((ch) => hf.vocab.has(ch));
  const built = buildTokenizer(hf, { vocabSize: vocab, bos: GRANITE_ROLE_START, eos: GRANITE_EOS, flagUnreachable: false,
    ...(whole ? {} : { byteFillers: UNUSED_CONTROLS }) });
  const bytes = encodeQbp({
    header: { version: 2, normalizer: NORMALIZER.none, pretokenizer: PRETOKENIZER.gpt2, template: TEMPLATE.granite },
    pieces: built.pieces, special: built.special, merges: built.merges,
  });
  parseQbp(bytes, vocab); /* also checks the template's markers, GRANITE_ROLE_END included */
  return { bytes, oldIds: built.oldIds, toNew: built.toNew };
}

export function granitePlan({ config: c, scales: k }: GraniteConfig, ckpt: Checkpoint, oldIds: Uint32Array): ModelPlan {
  const hd = c.dim / c.heads, kd = c.kv_heads * hd, H = c.hidden_dim, D = c.dim;
  const get = (name: string, shape: readonly number[]): HfTensor => {
    const t = ckpt.tensors.get(name);
    if (!t) throw new Error(`missing source tensor ${name}`);
    if (t.dtype !== "BF16") throw new Error(`${name} is ${t.dtype}, expected BF16`);
    if (t.shape.join(",") !== shape.join(",")) throw new Error(`${name}: shape [${t.shape.join(", ")}], expected [${shape.join(", ")}]`);
    return t;
  };
  const rows = (tensor: HfTensor, map: Uint32Array, scale?: number): TensorSource =>
    ({ kind: "rows", tensor, rows: map, ...(scale === undefined ? {} : { scale }) });
  if (ckpt.tensors.has("lm_head.weight")) throw new Error("tie_word_embeddings is true, but the checkpoint has lm_head.weight");
  const s = new Map<string, TensorSource>([
    ["embed", rows(get("model.embed_tokens.weight", [c.vocab_size, D]), oldIds, k.embed)],
    ["final_norm", { kind: "vector", tensor: get("model.norm.weight", [D]), scale: k.finalNorm }],
    ["lm_head", { kind: "alias" }],
  ]);
  for (let l = 0; l < c.layers; l++) {
    const p = `model.layers.${l}.`, n = `l.${l}.`;
    s.set(`${n}attn_norm`, { kind: "vector", tensor: get(`${p}input_layernorm.weight`, [D]) });
    s.set(`${n}ffn_norm`, { kind: "vector", tensor: get(`${p}post_attention_layernorm.weight`, [D]) });
    s.set(`${n}q`, rows(get(`${p}self_attn.q_proj.weight`, [D, D]), qkRows(0, c.heads, hd, hd), k.q));
    s.set(`${n}k`, rows(get(`${p}self_attn.k_proj.weight`, [kd, D]), qkRows(0, c.kv_heads, hd, hd)));
    s.set(`${n}v`, rows(get(`${p}self_attn.v_proj.weight`, [kd, D]), rangeRows(0, kd)));
    s.set(`${n}o`, rows(get(`${p}self_attn.o_proj.weight`, [D, D]), rangeRows(0, D), k.residual));
    const moe = `${p}block_sparse_moe.`;
    s.set(`${n}router`, rows(get(`${moe}router.layer.weight`, [c.experts, D]), rangeRows(0, c.experts)));
    const input = get(`${moe}input_linear.weight`, [c.experts, 2 * H, D]);
    const output = get(`${moe}output_linear.weight`, [c.experts, D, H]);
    for (let e = 0; e < c.experts; e++) { /* rows counted over the packed experts */
      s.set(`${n}e.${e}.gate`, rows(input, rangeRows(e * 2 * H, H)));
      s.set(`${n}e.${e}.up`, rows(input, rangeRows(e * 2 * H + H, H)));
      s.set(`${n}e.${e}.down`, rows(output, rangeRows(e * D, D), k.residual));
    }
  }
  const plan = { config: c, sources: s };
  checkPlan(plan, ckpt);
  return plan;
}

function provenance(pinned: boolean, scales: GraniteScales, byName: Readonly<Record<string, string>>): string {
  return `${JSON.stringify({
    model: pinned ? GRANITE_1B_A400M.repo : "unpinned granitemoe checkpoint",
    revision: pinned ? GRANITE_1B_A400M.revision : "unpinned",
    source_sha256: byName, quantization: "lossy Q8 block32, router included",
    qk_permutation: "split-half rotary to adjacent-pair per head; V and O unchanged",
    folded_multipliers: scales, routing: "softmax over the top_k router logits", tied_lm_head: true,
    token_remapping: `runtime ids: bytes 0..255, ${GRANITE_ROLE_START} -> 256, ${GRANITE_EOS} -> 257, unused control tokens at 14 bytes that no text has, all other ids ascending`,
    chat_template: `Granite 3.1 (${GRANITE_ROLE_START}role${GRANITE_ROLE_END}), without tools`, license: "Apache-2.0",
  }, null, 2)}\n`;
}

export async function convertGranite(o: ConvertOptions): Promise<ConvertReport> {
  const started = performance.now();
  const names = ["config.json", "tokenizer.json", "model.safetensors"];
  const paths = names.map((n) => join(o.source, n));
  const granite = graniteConfig(readJsonFile(paths[0]!));
  const { config, scales } = granite;
  const tokenizer = graniteTokenizer(readJsonFile(paths[1]!), config.vocab_size);
  const ckpt = openCheckpoint(o.source);
  if (ckpt.files.length !== 1 || ckpt.files[0] !== paths[2]) throw new Error("Granite conversion expects a single model.safetensors");
  const plan = granitePlan(granite, ckpt, tokenizer.oldIds);
  mkdirSync(o.output, { recursive: true });
  const hashes = sha256Files(paths);
  hashes.catch(() => undefined); /* observed before the rename below */
  const files = [join(o.output, "config.ini"), join(o.output, "tokenizer.qbp"), join(o.output, "model.smoe"),
    join(o.output, "provenance.json")];
  const beforeRename = async () => {
    const h = await hashes;
    const byName = Object.fromEntries(names.map((n, i) => [n, h.get(paths[i]!)!]));
    if (o.pinned && !names.every((n) => byName[n] === GRANITE_1B_A400M.sha256[n]))
      throw new Error(`source files do not match the pinned ${GRANITE_1B_A400M.repo} revision`);
    writeAtomic(files[0]!, formatConfig(config));
    writeAtomic(files[1]!, tokenizer.bytes);
    writeAtomic(files[3]!, provenance(o.pinned, scales, byName));
  };
  o.log(`converting ${config.layers} layers x ${config.experts} experts with ${o.threads} thread(s)`);
  await writeModel(plan, { output: files[2]!, container: o.container, threads: o.threads, tokenizer: tokenizer.bytes,
    log: o.log, beforeRename });
  return report(files, started);
}
