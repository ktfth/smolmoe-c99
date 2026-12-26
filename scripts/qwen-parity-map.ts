#!/usr/bin/env bun
/**
 * Runtime -> HF id map and expected tokenizer.qbp of a local Qwen2 checkpoint,
 * for research/distillation/parity.py. Writes map.json and tokenizer.qbp to OUTDIR.
 *
 * usage: bun scripts/qwen-parity-map.ts SOURCE OUTDIR [--synthetic]
 *   --synthetic  skips the official Qwen2.5 special-token ids (test fixtures)
 */
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { parseArgs } from "node:util";

import { readJsonFile } from "./hf/common";
import { qwen2Config, qwen2Tokenizer } from "./hf/qwen2";
import { message } from "./smoe/format";
import { parseQbp } from "./smoe/qbp";

function main(argv: string[]): void {
  const { values, positionals } = parseArgs({ args: argv, allowPositionals: true,
    options: { synthetic: { type: "boolean", default: false } } });
  const [source, output] = positionals;
  if (!source || !output || positionals.length !== 2)
    throw new Error("usage: bun scripts/qwen-parity-map.ts SOURCE OUTDIR [--synthetic]");
  const vocab = qwen2Config(readJsonFile(join(source, "config.json"))).vocab_size;
  const { bytes, oldIds } = qwen2Tokenizer(readJsonFile(join(source, "tokenizer.json")), vocab, !values.synthetic);
  const { special } = parseQbp(bytes, vocab);
  mkdirSync(output, { recursive: true });
  writeFileSync(join(output, "tokenizer.qbp"), bytes);
  writeFileSync(join(output, "map.json"),
    JSON.stringify({ vocab_size: vocab, runtime_to_hf: [...oldIds], special: [...special] }));
}

if (import.meta.main) {
  try {
    main(Bun.argv.slice(2));
  } catch (e) {
    console.error(`error: ${message(e)}`);
    process.exit(1);
  }
}
