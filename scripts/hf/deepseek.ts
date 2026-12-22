/**
 * DeepSeek-R1-Distill-Qwen-1.5B -> smolmoe. The network is Qwen2 (scripts/hf/qwen2.ts) with its own output head
 * (lm_head.weight, not tied to the embedding) and rope_theta 10000. The vocabulary is Qwen's, with DeepSeek's
 * added tokens: tokenizer.qbp v2 with the DeepSeek chat template (src/tokenizer_qwen.c), BOS
 * <｜begin▁of▁sentence｜>, EOS <｜end▁of▁sentence｜>, and <think> / </think> left as plain tokens, because the
 * model writes them.
 */
import { mkdirSync } from "node:fs";
import { join } from "node:path";

import { formatConfig } from "../smoe/config";
import { DEEPSEEK_BOS, DEEPSEEK_EOS, NORMALIZER, PRETOKENIZER, TEMPLATE, encodeQbp, parseQbp } from "../smoe/qbp";
import { buildTokenizer, readHfBpe } from "./bpe-tokenizer";
import { type ConvertOptions, type ConvertReport, asObject, copyLicense, readJsonFile, report, writeAtomic } from "./common";
import type { PinnedFile } from "./fetch";
import { sha256File, sha256Files } from "./hash";
import { type Qwen2Pin, type QwenTokenizer, gateTokenizer, qwen2Config, qwen2Plan } from "./qwen2";
import { writeModel } from "./pipeline";
import { openCheckpoint } from "./safetensors";

export const DEEPSEEK_R1_QWEN_1_5B: Qwen2Pin = {
  repo: "deepseek-ai/DeepSeek-R1-Distill-Qwen-1.5B",
  revision: "ad9f0ae0864d7fbcd1cd905e3c6c5b069cc8b562",
  modelSha256: "58858233513d76b8703e72eed6ce16807b523328188e13329257fb9594462945",
  tokenizerSha256: "88145e3c3249adc2546ede277e9819d6e405e19072456e4b521cbc724bd60773",
  configSha256: "37bd455e9679d2959536270fed49d25cc7c290a64f6e52abb97c71345a9cee41",
};

const LICENSE_SHA256 = "1c8f573e830ca9b3ebfeb7ace1823146e22b66f99ee223840e7637c9e745e1c7"; /* MIT */

export const DEEPSEEK_FILES: readonly PinnedFile[] = [
  { name: "config.json", revision: DEEPSEEK_R1_QWEN_1_5B.revision, sha256: DEEPSEEK_R1_QWEN_1_5B.configSha256 },
  { name: "tokenizer.json", revision: DEEPSEEK_R1_QWEN_1_5B.revision, sha256: DEEPSEEK_R1_QWEN_1_5B.tokenizerSha256 },
  { name: "LICENSE", revision: DEEPSEEK_R1_QWEN_1_5B.revision, sha256: LICENSE_SHA256 },
  { name: "model.safetensors", revision: DEEPSEEK_R1_QWEN_1_5B.revision, sha256: DEEPSEEK_R1_QWEN_1_5B.modelSha256 },
];

/** Tokens the model writes, kept out of the special (never sampled, never printed) set. */
const PLAIN_ADDED = ["<think>", "</think>"];

export function deepseekTokenizer(json: unknown, vocab: number): QwenTokenizer {
  const t = asObject(json, "tokenizer.json");
  gateTokenizer(t);
  const hf = readHfBpe(t);
  const built = buildTokenizer(hf, { vocabSize: vocab, bos: DEEPSEEK_BOS, eos: DEEPSEEK_EOS, flagUnreachable: false });
  const special = built.special.slice();
  for (const content of PLAIN_ADDED) {
    const added = hf.added.filter((a) => a.content === content);
    if (added.length !== 1) throw new Error(`tokenizer.json: exactly one ${content} added token is required`);
    special[built.toNew[added[0]!.id]!] = 0;
  }
  const bytes = encodeQbp({
    header: { version: 2, normalizer: NORMALIZER.nfc, pretokenizer: PRETOKENIZER.qwen2, template: TEMPLATE.deepseek },
    pieces: built.pieces, special, merges: built.merges,
  });
  parseQbp(bytes, vocab);
  return { bytes, oldIds: built.oldIds };
}

export function deepseekProvenance(modelSha256: string, tokenizerSha256: string): string {
  return `${JSON.stringify({
    model: DEEPSEEK_R1_QWEN_1_5B.repo, revision: DEEPSEEK_R1_QWEN_1_5B.revision, source_sha256: modelSha256,
    tokenizer_sha256: tokenizerSha256, quantization: "lossy Q8 block32",
    qk_permutation: "split-half rotary to adjacent-pair, including bias", tied_lm_head: false,
    chat_template: "DeepSeek-R1 (reply opened with <think>)", license: "MIT",
  }, null, 2)}\n`;
}

export async function convertDeepSeek(o: ConvertOptions): Promise<ConvertReport> {
  const started = performance.now();
  const pin = DEEPSEEK_R1_QWEN_1_5B;
  const configPath = join(o.source, "config.json"), tokenizerPath = join(o.source, "tokenizer.json");
  if (o.pinned && sha256File(configPath) !== pin.configSha256)
    throw new Error(`${configPath}: SHA-256 does not match revision ${pin.revision}`);
  if (o.pinned && sha256File(tokenizerPath) !== pin.tokenizerSha256)
    throw new Error(`${tokenizerPath}: SHA-256 does not match revision ${pin.revision}`);
  const config = qwen2Config(readJsonFile(configPath), false);
  const tokenizer = deepseekTokenizer(readJsonFile(tokenizerPath), config.vocab_size);
  const ckpt = openCheckpoint(o.source);
  const modelPath = join(o.source, "model.safetensors");
  if (ckpt.files.length !== 1 || ckpt.files[0] !== modelPath) throw new Error("DeepSeek conversion expects a single model.safetensors");
  const plan = qwen2Plan(config, ckpt, tokenizer.oldIds, false);
  mkdirSync(o.output, { recursive: true });
  const hashes = sha256Files([modelPath, tokenizerPath]);
  hashes.catch(() => undefined); /* observed before the rename below */
  const files = [join(o.output, "config.ini"), join(o.output, "tokenizer.qbp"), join(o.output, "model.smoe"),
    join(o.output, "provenance.json")];
  const beforeRename = async () => {
    const h = await hashes;
    if (o.pinned && h.get(modelPath) !== pin.modelSha256) throw new Error("official model checksum mismatch");
    writeAtomic(files[0]!, formatConfig(config));
    writeAtomic(files[1]!, tokenizer.bytes);
    writeAtomic(files[3]!, deepseekProvenance(h.get(modelPath)!, h.get(tokenizerPath)!));
  };
  o.log(`converting ${config.layers} layers with ${o.threads} thread(s)`);
  await writeModel(plan, { output: files[2]!, container: o.container, threads: o.threads, tokenizer: tokenizer.bytes,
    log: o.log, beforeRename });
  return report([...files, copyLicense(o.source, o.output, "LICENSE-DeepSeek.txt")], started);
}
