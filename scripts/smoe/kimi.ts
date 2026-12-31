/** Fixed text profile of inference-optimization/Kimi-K3-0.40B. */
import type { ModelConfig, TensorSpec } from "./config";
import { compareNames } from "./format";

export const KIMI_CONFIG = {
  architecture: "smolmoe_kimi_k3_040b", dim: 1024, hidden_dim: 2048, layers: 8, heads: 8, kv_heads: 8,
  experts: 8, top_k: 2, vocab_size: 163840, max_context: 4096, shared_experts: 1, bos_id: 256, eos_id: 257,
  rms_eps: 1e-5, rope_theta: 10000,
} as const satisfies ModelConfig;

interface KimiTensor extends TensorSpec {
  readonly source: string;
  readonly shape: number[];
}

/** Convolutions and one-row residual projections stay in F32, flattened. */
export function kimiTensors(): KimiTensor[] {
  const tensors: KimiTensor[] = [];
  let prefix = "", hf = "language_model.";
  function add(name: string, source: string, ...shape: number[]) {
    const matrix = shape.length === 2 && shape[0] !== 1;
    tensors.push({ name: prefix + name, source: hf + source, shape, kind: matrix ? "matrix" : "vector",
      rows: matrix ? shape[0]! : 1, cols: matrix ? shape[1]! : shape.reduce((a, b) => a * b) });
  }
  const d = KIMI_CONFIG.dim;
  add("embed", "model.embed_tokens.weight", KIMI_CONFIG.vocab_size, d);
  add("lm_head", "lm_head.weight", KIMI_CONFIG.vocab_size, d);
  add("final_norm", "model.norm.weight", d);
  add("res_norm", "model.output_attn_res_norm.weight", d);
  add("res_proj", "model.output_attn_res_proj.weight", 1, d);
  for (let i = 0; i < KIMI_CONFIG.layers; i++) {
    prefix = "l." + i + ".";
    hf = "language_model.model.layers." + i + ".";
    add("attn_norm", "input_layernorm.weight", d);
    add("ffn_norm", "post_attention_layernorm.weight", d);
    for (const [name, source] of [["attn", "self_attention"], ["ffn", "mlp"]] as const) {
      add(name + "_res_norm", source + "_res_norm.weight", d);
      add(name + "_res_proj", source + "_res_proj.weight", 1, d);
    }
    const mla = i % 4 === 3, a = "self_attn.";
    add("g", a + "g_proj.weight", mla ? 512 : 256, d);
    add("o", a + "o_proj.weight", d, mla ? 512 : 256);
    if (mla) {
      add("qa", a + "q_a_proj.weight", 256, d);
      add("qa_norm", a + "q_a_layernorm.weight", 256);
      add("qb", a + "q_b_proj.weight", 768, 256);
      add("kva", a + "kv_a_proj_with_mqa.weight", 160, d);
      add("kva_norm", a + "kv_a_layernorm.weight", 128);
      add("kvb", a + "kv_b_proj.weight", 1024, 128);
    } else {
      for (const p of ["q", "k", "v"]) {
        add(p, a + p + "_proj.weight", 256, d);
        add(p + "_conv", a + p + "_conv1d.weight", 256, 1, 4);
      }
      add("fa", a + "f_a_proj.weight", 32, d);
      add("fb", a + "f_b_proj.weight", 256, 32);
      add("beta", a + "b_proj.weight", 8, d);
      add("a_log", a + "A_log", 8);
      add("dt", a + "dt_bias", 256);
      add("o_norm", a + "o_norm.weight", 32);
    }
    const moe = "block_sparse_moe.", shared = i ? moe + "shared_experts." : "mlp.", h = i ? 256 : 2048;
    add("s.0.gate", shared + "gate_proj.weight", h, d);
    add("s.0.up", shared + "up_proj.weight", h, d);
    add("s.0.down", shared + "down_proj.weight", d, h);
    if (!i) continue;
    add("router", moe + "gate.weight", 8, d);
    add("bias", moe + "gate.e_score_correction_bias", 8);
    add("latent_down", moe + "routed_expert_down_proj.weight", 512, d);
    add("latent_up", moe + "routed_expert_up_proj.weight", d, 512);
    add("latent_norm", moe + "routed_expert_norm.weight", 512);
    for (let e = 0; e < 8; ++e) {
      const expert = moe + "experts." + e + ".", p = "e." + e + ".";
      add(p + "gate", expert + "w1.weight", h, 512);
      add(p + "up", expert + "w3.weight", h, 512);
      add(p + "down", expert + "w2.weight", 512, h);
    }
  }
  return tensors.sort((a, b) => compareNames(a.name, b.name));
}
