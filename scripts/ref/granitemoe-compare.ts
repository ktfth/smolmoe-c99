#!/usr/bin/env bun
/**
 * The runtime on the converted Granite against the independent reference on the original weights, position by
 * position: mean and worst KL(reference || runtime) over the whole vocabulary, and how often the best token agrees.
 *
 * usage: bun scripts/ref/granitemoe-compare.ts SOURCE_DIR MODEL_DIR [--file F --chars N | --chat TEXT --system S] [--folded]
 *   --folded   also runs the reference over the converter's scaled float32 weights with no multipliers, and gives
 *              the largest difference in any logit: what folding costs before quantization
 * Binary: SMOLMOE_BUILD (default build).
 */
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { parseArgs } from "node:util";

import { parseHexFloat } from "../compare-traces";
import { graniteConfig, graniteTokenizer } from "../hf/granitemoe";
import { foldedForm, forward, loadConfig } from "./granitemoe-reference";
import { WeightStore } from "./safetensors";

const { values, positionals: [source, model] } = parseArgs({ allowPositionals: true, options: {
  file: { type: "string" }, chars: { type: "string", default: "900" }, chat: { type: "string" },
  system: { type: "string", default: "" }, folded: { type: "boolean", default: false } } });
if (!source || !model || (values.file === undefined) === (values.chat === undefined))
  throw new Error("usage: granitemoe-compare.ts SOURCE_DIR MODEL_DIR (--file F [--chars N] | --chat TEXT [--system S]) [--folded]");

const EXE = process.platform === "win32" ? ".exe" : "";
const binary = join(process.env.SMOLMOE_BUILD ?? "build", `smolmoe${EXE}`);
const dir = mkdtempSync(join(tmpdir(), "granite-compare-"));

function logSoftmax(row: ArrayLike<number>): Float64Array {
  let high = -Infinity, sum = 0;
  for (let i = 0; i < row.length; i++) high = Math.max(high, row[i]!);
  for (let i = 0; i < row.length; i++) sum += Math.exp(row[i]! - high);
  return Float64Array.from({ length: row.length }, (_, i) => row[i]! - high - Math.log(sum));
}

try {
  const prompt = join(dir, "p.txt"), trace = join(dir, "t.txt"), idsFile = join(dir, "ids.txt");
  writeFileSync(prompt, values.file ? readFileSync(values.file, "utf8").slice(0, Number(values.chars)) : values.chat!);
  const r = Bun.spawnSync([binary, "--model", join(model, "model.smoe"), "--config", join(model, "config.ini"), "--tokenizer",
    join(model, "tokenizer.qbp"), "--prompt-file", prompt, ...(values.chat === undefined ? [] : ["--chat", "--system", values.system]),
    "--perplexity", "--trace", trace, "--token-ids", idsFile, "--context", "1024"]);
  if (r.exitCode) throw new Error(r.stderr.toString());
  const ids = readFileSync(idsFile, "utf8").trim().split("\n").map(Number), lines = readFileSync(trace, "utf8").trim().split("\n");
  if (lines.length !== ids.length) throw new Error(`${lines.length} rows for ${ids.length} tokens`);

  const read = (name: string) => JSON.parse(readFileSync(join(source, name), "utf8"));
  const c = loadConfig(source), V = c.vocab, { oldIds } = graniteTokenizer(read("tokenizer.json"), V);
  const store = WeightStore.open(source), sourceIds = ids.map((id) => oldIds[id]!);
  const ref = forward(store, c, sourceIds, undefined, (s) => console.error(`ref: ${s}`));
  if (values.folded) {
    const folded = forward(store, c, sourceIds, foldedForm(c, graniteConfig(read("config.json")).scales));
    let worst = 0, size = 0;
    for (let i = 0; i < ref.length; i++) worst = Math.max(worst, Math.abs(ref[i]! - folded[i]!)), size = Math.max(size, Math.abs(ref[i]!));
    console.log(`multipliers folded into float32 weights: largest logit difference ${worst.toExponential(2)}, largest logit ${size.toFixed(2)}`);
  }
  store.close();

  const kl: number[] = [];
  let agree = 0;
  lines.forEach((line, t) => {
    const row = line.split(" ").slice(1).map(parseHexFloat);
    const refRow = Float64Array.from({ length: V }, (_, id) => ref[t * V + oldIds[id]!]!), p = logSoftmax(refRow), q = logSoftmax(row);
    let sum = 0, a = 0, b = 0;
    for (let i = 0; i < V; i++) {
      sum += Math.exp(p[i]!) * (p[i]! - q[i]!);
      if (refRow[i]! > refRow[a]!) a = i;
      if (row[i]! > row[b]!) b = i;
    }
    kl.push(sum);
    if (a === b) agree++;
  });
  const sorted = [...kl].sort((x, y) => x - y), mean = kl.reduce((x, y) => x + y, 0) / kl.length;
  console.log(`${kl.length} positions: mean KL ${mean.toExponential(3)}, median ${sorted[kl.length >> 1]!.toExponential(3)}, ` +
    `worst ${sorted.at(-1)!.toExponential(3)} (position ${kl.indexOf(sorted.at(-1)!)}), same best token ${agree}/${kl.length}`);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
