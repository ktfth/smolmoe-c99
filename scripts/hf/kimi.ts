/** Text only. Never import or execute the checkpoint's Python code. */
import { mkdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { formatConfig } from "../smoe/config";
import { KIMI_CONFIG, kimiTensors } from "../smoe/kimi";
import { encodeQbp, NORMALIZER, PRETOKENIZER, TEMPLATE } from "../smoe/qbp";
import { type ConvertOptions, type ConvertReport, report, writeAtomic } from "./common";
import { sha256Files } from "./hash";
import { rangeRows } from "./permute";
import { type TensorSource, checkPlan, writeModel } from "./pipeline";
import { type HfTensor, openCheckpoint } from "./safetensors";

export const KIMI_REPO = "inference-optimization/Kimi-K3-0.40B";
const revision = "d853649387ffe8f48ce0198a29ac1a44205031f7";
const hashes = {
  "config.json": "503bd5d1589ea8fd21b82528eb2ab130a593b171e1b61bbb75a90014581599d2",
  "tiktoken.model": "b6c497a7469b33ced9c38afb1ad6e47f03f5e5dc05f15930799210ec050c5103",
  "tokenizer_config.json": "7cc6cb0733ca35285ef13700dc5a2066eb0441ef0142f318b288d201dc68190e",
  "model.safetensors": "a39b7ed2769ee2f9891a19cef6f1ca7986a3f295c09759b5b3135285e5d7a678",
};
export const KIMI_FILES = Object.entries(hashes).map(([name, sha256]) => ({ name, sha256, revision }));

/** tiktoken ranks concatenated bytes. Emit every valid split in output rank order. */
function tokenizer(dir: string) {
  const vocab = KIMI_CONFIG.vocab_size, base = vocab - 256;
  const pieces: Buffer[] = [], special = new Uint8Array(vocab), oldIds = new Uint32Array(vocab);
  const byBytes = new Map<string, number>(), triples: number[] = [];
  const lines = readFileSync(join(dir, "tiktoken.model"), "utf8").trim().split(/\r?\n/);
  if (lines.length !== base) throw new Error("unexpected Kimi vocabulary size");
  for (let rank = 0; rank < base; ++rank) {
    const [b64, index] = lines[rank]!.split(" ");
    const piece = Buffer.from(b64!, "base64");
    if (Number(index) !== rank || (piece.length === 1) !== (rank < 256)) throw new Error("invalid Kimi rank");
    const id = rank < 256 ? piece[0]! : rank + 2;
    byBytes.set(piece.toString("latin1"), id);
    pieces[id] = piece;
    oldIds[id] = rank;
  }
  for (const [bytes, id] of byBytes) {
    for (let i = 1; i < bytes.length; ++i) {
      const a = byBytes.get(bytes.slice(0, i)), b = byBytes.get(bytes.slice(i));
      if (a !== undefined && b !== undefined) triples.push(a, b, id);
    }
  }
  const { added_tokens_decoder: added } = JSON.parse(readFileSync(join(dir, "tokenizer_config.json"), "utf8"));
  for (let rank = base; rank < vocab; ++rank) {
    const id = rank < base + 2 ? rank - base + 256 : rank;
    pieces[id] = Buffer.from(added[rank]?.content ?? "<|reserved_token_" + rank + "|>");
    special[id] = 1;
    oldIds[id] = rank;
  }
  const bytes = encodeQbp({ header: { version: 2, normalizer: NORMALIZER.none, pretokenizer: PRETOKENIZER.kimi,
    template: TEMPLATE.none }, pieces, special, merges: Uint32Array.from(triples) });
  return { bytes, oldIds };
}

export async function convertKimi(o: ConvertOptions): Promise<ConvertReport> {
  const started = performance.now(), config = KIMI_CONFIG;
  const actual = await sha256Files(KIMI_FILES.map(f => join(o.source, f.name)));
  for (const f of KIMI_FILES)
    if (actual.get(join(o.source, f.name)) !== f.sha256) throw new Error("wrong pinned Kimi source: " + f.name);
  const ckpt = openCheckpoint(o.source);
  if (ckpt.files.length !== 1 || ckpt.files[0] !== join(o.source, "model.safetensors"))
    throw new Error("expected a single Kimi model.safetensors");
  const { bytes, oldIds } = tokenizer(o.source);
  const tensors = new Map<string, HfTensor>(), sources = new Map<string, TensorSource>();
  for (const [name, tensor] of ckpt.tensors) if (name.startsWith("language_model.")) tensors.set(name, tensor);
  for (const spec of kimiTensors()) {
    const t = tensors.get(spec.source);
    if (t?.dtype !== "F32" || t.shape.join() !== spec.shape.join()) throw new Error("invalid Kimi tensor: " + spec.source);
    if (spec.kind === "vector") {
      const flat = { ...t, shape: [spec.cols] };
      tensors.set(t.name, flat);
      sources.set(spec.name, { kind: "vector", tensor: flat });
    } else {
      const rows = spec.name === "embed" || spec.name === "lm_head" ? oldIds : rangeRows(0, spec.rows);
      sources.set(spec.name, { kind: "rows", tensor: t, rows });
    }
  }
  const plan = { config, sources };
  checkPlan(plan, { ...ckpt, tensors });
  mkdirSync(o.output, { recursive: true });
  const files = ["config.ini", "tokenizer.qbp", "model.smoe", "provenance.json"].map(name => join(o.output, name));
  await writeModel(plan, { output: files[2]!, container: o.container, threads: o.threads, tokenizer: bytes, log: o.log,
    beforeRename: async () => {
      writeAtomic(files[0]!, formatConfig(config));
      writeAtomic(files[1]!, bytes);
      writeAtomic(files[3]!, JSON.stringify({ model: KIMI_REPO, revision, source_sha256: hashes,
        quantization: "Q8 block32", scope: "toy text continuation only, no vision or chat",
        token_remapping: "bytes 0..255, [BOS]/[EOS] 256/257, other ordinary ranks +2" }, null, 2) + "\n");
    } });
  return report(files, started);
}
