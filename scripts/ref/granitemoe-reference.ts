#!/usr/bin/env bun
/**
 * Independent reference forward pass of GraniteMoe (Granite 3.1 1B A400M), computed straight from the original
 * BF16 safetensors with Hugging Face semantics: float32 weights (BF16 decodes exactly), float64 sums. It shares no
 * code with the C runtime or the converter: original token ids, split-half RoPE, unpermuted Q/K, packed experts,
 * the router in BF16 and the four multipliers where transformers applies them.
 *
 * transformers models/granitemoe/modeling_granitemoe.py:
 *   GraniteMoeModel.forward: h = embed(ids) * embedding_multiplier.
 *   Decoder layer: h = h + attn(input_layernorm(h)) * residual_multiplier;
 *     h = h + moe(post_attention_layernorm(h)) * residual_multiplier.
 *   GraniteMoeAttention: softmax(q k^T * attention_multiplier + causal) v; o_proj. No division by sqrt(head_dim).
 *   Router: logits = layer(h); top_k_logits, idx = logits.topk(k); gates = softmax(top_k_logits).
 *   Expert e: gate, up = (input_linear[e] h).chunk(2); output_linear[e] (silu(gate) * up).
 *   GraniteMoeForCausalLM: logits = lm_head(norm(h)) / logits_scaling, lm_head tied to embed.
 *
 * `forward` also takes the multipliers and a scale per weight, so a test can show that the weights the converter
 * scales, run with no multipliers, give the same logits before anything is quantized (`foldedForm`).
 *
 * usage: bun scripts/ref/granitemoe-reference.ts <model_dir> --ids 49152,2946,... [--out logits.f32] [--top 5]
 *          [--folded]   the converter's form instead: weights scaled in float32, no multipliers
 * --out     logits for every position, little-endian float32, positions x vocab_size, original ids.
 */
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { matmulRows, topK } from "./linear";
import { applyRope, invFreq, kvHeadFor, rmsNorm, ropeTable, silu, softmax } from "./math";
import { WeightStore } from "./safetensors";

export interface GraniteMoeConfig {
  readonly dim: number;
  readonly hidden: number;
  readonly layers: number;
  readonly heads: number;
  readonly kvHeads: number;
  readonly experts: number;
  readonly topK: number;
  readonly vocab: number;
  readonly eps: number;
  readonly theta: number;
  readonly multipliers: Multipliers;
}

export interface Multipliers {
  readonly embedding: number;
  /** what q.k is multiplied by before the softmax */
  readonly attention: number;
  readonly residual: number;
  readonly logits: number;
}

/** Factor applied to a weight, in float32, when it is read. */
export type WeightScale = (name: string) => number;

export interface Form {
  readonly multipliers: Multipliers;
  readonly scale: WeightScale;
}

export function loadConfig(dir: string): GraniteMoeConfig {
  const raw = JSON.parse(readFileSync(join(dir, "config.json"), "utf8")) as Record<string, unknown>;
  const n = (k: string): number => {
    const v = raw[k];
    if (typeof v !== "number") throw new Error(`config.json: ${k} is not a number`);
    return v;
  };
  if (raw.model_type !== "granitemoe" || raw.tie_word_embeddings !== true) throw new Error("config.json: expected granitemoe with a tied head");
  return { dim: n("hidden_size"), hidden: n("intermediate_size"), layers: n("num_hidden_layers"), heads: n("num_attention_heads"),
    kvHeads: n("num_key_value_heads"), experts: n("num_local_experts"), topK: n("num_experts_per_tok"), vocab: n("vocab_size"),
    eps: n("rms_norm_eps"), theta: n("rope_theta"),
    multipliers: { embedding: n("embedding_multiplier"), attention: n("attention_multiplier"), residual: n("residual_multiplier"),
      logits: 1 / n("logits_scaling") } };
}

/** transformers' form: weights as stored, multipliers in the forward pass. */
export const sourceForm = (c: GraniteMoeConfig): Form => ({ multipliers: c.multipliers, scale: () => 1 });

/** A plain Llama-like forward pass (q.k / sqrt(head_dim), nothing else) over scaled weights. */
export function foldedForm(c: GraniteMoeConfig, s: { embed: number; q: number; residual: number; finalNorm: number }): Form {
  return {
    multipliers: { embedding: 1, attention: 1 / Math.sqrt(c.dim / c.heads), residual: 1, logits: 1 },
    scale: (name) => name === "model.embed_tokens.weight" ? s.embed : name === "model.norm.weight" ? s.finalNorm
      : name.endsWith("q_proj.weight") ? s.q
      : name.endsWith("o_proj.weight") || name.endsWith("output_linear.weight") ? s.residual : 1,
  };
}

function scaled(w: Float32Array, k: number): Float32Array {
  if (k !== 1) for (let i = 0; i < w.length; i++) w[i] = w[i]! * k; /* stored back in float32 */
  return w;
}

const row = (m: Float64Array, t: number, width: number): Float64Array => m.subarray(t * width, (t + 1) * width);

class Pass {
  constructor(private readonly store: WeightStore, private readonly c: GraniteMoeConfig, private readonly form: Form,
    private readonly T: number) {}

  private vector(name: string): Float32Array {
    return scaled(this.store.readVector(name), this.form.scale(name));
  }

  linear(name: string, x: Float64Array): Float64Array {
    const [rows, cols] = this.store.shape(name) as [number, number];
    return matmulRows(scaled(this.store.readRows(name, 0, rows), this.form.scale(name)), rows, cols, x, x.length / cols);
  }

  norm(name: string, x: Float64Array): Float64Array {
    const w = this.vector(name), out = new Float64Array(x.length);
    for (let t = 0; t < this.T; t++) out.set(rmsNorm(row(x, t, this.c.dim), w, this.c.eps), t * this.c.dim);
    return out;
  }

  attention(l: number, h: Float64Array): Float64Array {
    const { c, T } = this, D = c.dim / c.heads, p = `model.layers.${l}.self_attn.`;
    const q = this.linear(`${p}q_proj.weight`, h), k = this.linear(`${p}k_proj.weight`, h), v = this.linear(`${p}v_proj.weight`, h);
    const rope = ropeTable(Array.from({ length: T }, (_, i) => i), invFreq(c.theta, D, new Array(D / 2).fill(1)), 1);
    const head = (m: Float64Array, t: number, i: number, count: number): Float64Array => {
      const cos = rope.cos.subarray(t * rope.half, (t + 1) * rope.half), sin = rope.sin.subarray(t * rope.half, (t + 1) * rope.half);
      return applyRope(m.slice((t * count + i) * D, (t * count + i + 1) * D), cos, sin);
    };
    const keys = Array.from({ length: T }, (_, t) => Array.from({ length: c.kvHeads }, (_, g) => head(k, t, g, c.kvHeads)));
    const out = new Float64Array(T * c.dim);
    for (let t = 0; t < T; t++) {
      for (let i = 0; i < c.heads; i++) {
        const g = kvHeadFor(i, c.heads, c.kvHeads), qh = head(q, t, i, c.heads), scores = new Float64Array(t + 1);
        for (let j = 0; j <= t; j++) {
          const kh = keys[j]![g]!;
          let s = 0;
          for (let d = 0; d < D; d++) s += qh[d]! * kh[d]!;
          scores[j] = s * this.form.multipliers.attention;
        }
        const w = softmax(scores), base = (t * c.heads + i) * D;
        for (let j = 0; j <= t; j++)
          for (let d = 0; d < D; d++) out[base + d] = out[base + d]! + w[j]! * v[(j * c.kvHeads + g) * D + d]!;
      }
    }
    return this.linear(`${p}o_proj.weight`, out);
  }

  moe(l: number, h: Float64Array): Float64Array {
    const { c, T } = this, p = `model.layers.${l}.block_sparse_moe.`, H = c.hidden;
    const logits = this.linear(`${p}router.layer.weight`, h);
    const chosen = new Map<number, { t: number; w: number }[]>();
    for (let t = 0; t < T; t++) {
      const best = topK(logits, t * c.experts, c.experts, c.topK);
      const gates = softmax(Float64Array.from(best, (b) => b.logit)); /* over the chosen logits only */
      best.forEach((b, i) => chosen.set(b.id, [...(chosen.get(b.id) ?? []), { t, w: gates[i]! }]));
    }
    const out = new Float64Array(T * c.dim), input = `${p}input_linear.weight`, output = `${p}output_linear.weight`;
    for (const [e, users] of chosen) {
      const x = new Float64Array(users.length * c.dim), n = users.length;
      users.forEach((u, i) => x.set(row(h, u.t, c.dim), i * c.dim));
      /* the first axis is the expert: one "row" of the file is its whole matrix */
      const both = matmulRows(scaled(this.store.readRows(input, e, 1), this.form.scale(input)), 2 * H, c.dim, x, n);
      const mid = new Float64Array(n * H);
      for (let i = 0; i < n; i++) for (let j = 0; j < H; j++) mid[i * H + j] = silu(both[i * 2 * H + j]!) * both[i * 2 * H + H + j]!;
      const y = matmulRows(scaled(this.store.readRows(output, e, 1), this.form.scale(output)), c.dim, H, mid, n);
      users.forEach((u, i) => {
        for (let d = 0; d < c.dim; d++) out[u.t * c.dim + d] = out[u.t * c.dim + d]! + u.w * y[i * c.dim + d]!;
      });
    }
    return out;
  }
}

/** Logits of every position, T x vocab. */
export function forward(store: WeightStore, c: GraniteMoeConfig, ids: readonly number[], form: Form = sourceForm(c),
  log: (s: string) => void = () => undefined): Float64Array {
  const T = ids.length, pass = new Pass(store, c, form, T), m = form.multipliers, embed = "model.embed_tokens.weight";
  const x = new Float64Array(T * c.dim);
  ids.forEach((id, t) => x.set(scaled(store.readRows(embed, id, 1), form.scale(embed)), t * c.dim));
  for (let i = 0; i < x.length; i++) x[i] = x[i]! * m.embedding;
  const add = (y: Float64Array) => { for (let i = 0; i < x.length; i++) x[i] = x[i]! + y[i]! * m.residual; };
  for (let l = 0; l < c.layers; l++) {
    const started = performance.now(), p = `model.layers.${l}.`;
    add(pass.attention(l, pass.norm(`${p}input_layernorm.weight`, x)));
    add(pass.moe(l, pass.norm(`${p}post_attention_layernorm.weight`, x)));
    log(`layer ${l} in ${((performance.now() - started) / 1000).toFixed(1)} s`);
  }
  const logits = pass.linear(embed, pass.norm("model.norm.weight", x));
  for (let i = 0; i < logits.length; i++) logits[i] = logits[i]! * m.logits;
  return logits;
}

async function main(argv: readonly string[]): Promise<void> {
  const dir = argv[0];
  const flag = (name: string): string | undefined => {
    const i = argv.indexOf(name);
    return i > 0 ? argv[i + 1] : undefined;
  };
  const idsText = flag("--ids");
  if (!dir || !idsText) throw new Error("usage: granitemoe-reference.ts <model_dir> --ids a,b,... [--out F] [--top K] [--folded]");
  const ids = idsText.split(",").map((s) => Number(s.trim())), c = loadConfig(dir);
  if (ids.some((id) => !Number.isSafeInteger(id) || id < 0 || id >= c.vocab)) throw new Error("--ids out of range");
  let form = sourceForm(c);
  if (argv.includes("--folded")) {
    /* the converter's own factors: the only thing taken from it, and what this form is meant to check */
    const { graniteConfig } = await import("../hf/granitemoe");
    form = foldedForm(c, graniteConfig(JSON.parse(readFileSync(join(dir, "config.json"), "utf8"))).scales);
  }
  const store = WeightStore.open(dir);
  try {
    const logits = forward(store, c, ids, form, (s) => console.error(`ref: ${s}`));
    const out = flag("--out");
    if (out) writeFileSync(out, new Uint8Array(Float32Array.from(logits).buffer));
    for (let t = 0; t < ids.length; t++) {
      const best = topK(logits, t * c.vocab, c.vocab, Number(flag("--top") ?? 5)).map((b) => `${b.id}:${b.logit.toFixed(3)}`);
      process.stdout.write(`${t} ${ids[t]} -> ${best.join(" ")}\n`);
    }
  } finally {
    store.close();
  }
}

if (import.meta.main) await main(Bun.argv.slice(2));
