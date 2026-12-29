/**
 * --json: the C recognizer (src/json_state.c) against JSON.parse and a fatal
 * UTF-8 decoder, the token mask, and the CLI on synthetic and real checkpoints.
 */
import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";

import { type Fixture, seededRandom, writeFixture } from "./support/fixture";
import { BUILD, EXE_SUFFIX, bundledModel, modelArgs, run, tempDir } from "./support/run";

const DRIVER = join(BUILD, `test-json${EXE_SUFFIX}`);
const MAX_DEPTH = 64;
const enc = new TextEncoder();
/* ignoreBOM: a byte order mark stays in the text, where JSON.parse refuses it. */
const utf8 = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true });

function depth(v: unknown): number {
  if (v === null || typeof v !== "object") return 0;
  return 1 + Object.values(v).reduce<number>((m, x) => Math.max(m, depth(x)), 0);
}

/** The independent verdict. Inputs here never repeat a member name, so depth() sees every container. */
function oracle(bytes: Uint8Array): boolean {
  try {
    return depth(JSON.parse(utf8.decode(bytes))) <= MAX_DEPTH;
  } catch {
    return false;
  }
}

interface Verdict { readonly viable: number; readonly complete: boolean }

function recognize(inputs: readonly Uint8Array[]): Verdict[] {
  const parts: Uint8Array[] = [];
  for (const b of inputs) parts.push(enc.encode(`${b.length}\n`), b);
  const r = Bun.spawnSync([DRIVER], { stdin: Buffer.concat(parts), stdout: "pipe", stderr: "pipe" });
  expect([r.exitCode, r.stderr.toString()]).toEqual([0, ""]);
  const lines = r.stdout.toString().trim().split(/\r?\n/);
  expect(lines.length).toBe(inputs.length);
  return lines.map((l) => {
    const [viable, complete] = l.split(" ").map(Number);
    return { viable: viable!, complete: complete === 1 };
  });
}

const nest = (n: number, inner = "1") => "[".repeat(n) + inner + "]".repeat(n);
const nestObjects = (n: number) => '{"a":'.repeat(n) + "null" + "}".repeat(n);

const VALID = [
  "0", "-0", "10", "-12.5", "1e5", "1E+5", "1.25e-30", "1e999", "true", "false", "null", '""', '"a"',
  '"\\"\\\\\\/\\b\\f\\n\\r\\t\\u00e9"', '"\\ud800"', '"\\udc00\\ud800"', '"é€😀"', '"\u007f\u2028\ufeff"', "[]", "{}",
  "[1,[2,{}],\"x\"]", '{"a":1,"b":[true,null],"":{"c":""}}', " \t\r\n { \"a\" : [ 1 , 2 ] } \n", "7 ",
  nest(MAX_DEPTH), nestObjects(MAX_DEPTH), nest(MAX_DEPTH, '"x"'),
];

/* [text or bytes, length of the longest viable prefix] */
const INVALID: readonly (readonly [string | number[], number])[] = [
  ["01", 1], ["-01", 2], ["+1", 0], [".5", 0], ["1.", 2], ["1.e3", 2], ["1e", 2], ["1e+", 3], ["-", 1], ["--1", 1],
  ["1.5.1", 3], ["1e5.0", 3], ["0x1", 1], ["NaN", 0], ["Infinity", 0], ["tru", 3], ["trux", 3], ["truex", 4],
  ["True", 0], ["nul1", 3], ["[1,]", 3], ["[,1]", 1], ["[1 2]", 3], ['{"a":1,}', 7], ["{a:1}", 1], ["{'a':1}", 1],
  ['{"a" 1}', 5], ['{"a":}', 5], ["{]", 1], ["[}", 1], ["]", 0], ["1,2", 1], ["1 2", 2], ["{} {}", 3], ["", 0],
  [" ", 1], ["[", 1], ['"', 1], ['"\\x"', 2], ['"\\u12G4"', 5], ['"a\tb"', 2], ['"a\nb"', 2], ['"\0"', 1],
  ["\u00a01", 0], ["\f1", 0], ["\ufeff1", 0], ["é", 0], ["// x\n1", 0],
  [nest(MAX_DEPTH + 1), MAX_DEPTH], [nestObjects(MAX_DEPTH + 1), 5 * MAX_DEPTH],
  /* raw UTF-8 inside a string: overlong, surrogate, too high, stray and truncated */
  [[0x22, 0x80, 0x22], 1], [[0x22, 0xc0, 0xaf, 0x22], 1], [[0x22, 0xc1, 0xbf, 0x22], 1],
  [[0x22, 0xe0, 0x9f, 0xbf, 0x22], 2], [[0x22, 0xed, 0xa0, 0x80, 0x22], 2], [[0x22, 0xf0, 0x8f, 0xbf, 0xbf, 0x22], 2],
  [[0x22, 0xf4, 0x90, 0x80, 0x80, 0x22], 2], [[0x22, 0xf5, 0x80, 0x80, 0x80, 0x22], 1], [[0x22, 0xff, 0x22], 1],
  [[0x22, 0xc3, 0x22], 2], [[0x22, 0xe2, 0x82, 0x22], 3], [[0x22, 0x5c, 0xc3, 0xa9, 0x22], 2], [[0xc3, 0xa9], 0],
];

/** Every UTF-8 boundary value, which must be accepted. */
const BOUNDARIES = [0x80, 0x7ff, 0x800, 0xfff, 0x1000, 0xcfff, 0xd000, 0xd7ff, 0xe000, 0xffff, 0x10000, 0x3ffff,
  0x40000, 0xfffff, 0x100000, 0x10ffff].map((c) => `"${String.fromCodePoint(c)}"`);

function generator(seed: number) {
  const random = seededRandom(seed);
  const int = (n: number) => Math.floor(random() * n);
  const pick = <T>(xs: readonly T[]) => xs[int(xs.length)]!;
  const many = <T>(n: number, f: (i: number) => T) => Array.from({ length: n }, (_, i) => f(i));
  const space = () => (int(4) ? "" : many(1 + int(3), () => pick([" ", "\t", "\n", "\r"])).join(""));
  const digits = () => many(1 + int(4), () => int(10)).join("");
  const number = () => pick(["", "-"]) + pick(["0", `${1 + int(9)}`, `${1 + int(9)}${digits()}`]) +
    (int(3) ? "" : `.${digits()}`) + (int(3) ? "" : pick(["e", "E"]) + pick(["", "+", "-"]) + digits());
  const hex = () => many(4, () => pick([..."0123456789abcdefABCDEF"])).join("");
  const string = () => `"${many(int(6), () => pick([
    "a", "Z", " ", "0", "{", "]", ",", ":", "é", "ç", "€", "漢", "😀", "\u007f", "\u2029",
    "\\n", "\\\"", "\\\\", "\\/", `\\u${hex()}`,
  ])).join("")}"`;
  const value = (level: number): string => {
    const k = int(level < 4 ? 7 : 4);
    if (k === 0) return number();
    if (k === 1) return string();
    if (k === 2) return pick(["true", "false", "null"]);
    if (k === 3) return number();
    const item = () => space() + value(level + 1) + space();
    if (k < 6) return `[${many(int(4), item).join(",") || space()}]`;
    /* The index keeps member names unique. */
    return `{${many(int(4), (i) => `${space()}"${i}${string().slice(1)}${space()}:${item()}`).join(",") || space()}}`;
  };
  return { int, pick, document: () => space() + value(0) + space() };
}

describe.skipIf(!existsSync(DRIVER))("the recognizer", () => {
  test("hand-picked valid texts, with every byte split", () => {
    const inputs = [...VALID, ...BOUNDARIES].map((s) => enc.encode(s));
    recognize(inputs).forEach((v, i) => {
      expect([i, oracle(inputs[i]!)]).toEqual([i, true]);
      expect([i, v]).toEqual([i, { viable: inputs[i]!.length, complete: true }]);
    });
  });

  test("hand-picked invalid and unfinished texts stop at the expected byte", () => {
    const inputs = INVALID.map(([s]) => (typeof s === "string" ? enc.encode(s) : Uint8Array.from(s)));
    recognize(inputs).forEach((v, i) => {
      expect([INVALID[i], oracle(inputs[i]!)]).toEqual([INVALID[i]!, false]);
      expect([INVALID[i], v]).toEqual([INVALID[i]!, { viable: INVALID[i]![1], complete: false }]);
    });
  });

  test("agrees with JSON.parse on generated, truncated and mutated texts", () => {
    const g = generator(20261229);
    const inputs: Uint8Array[] = [], sources: number[] = []; /* sources: indices of the unmodified documents */
    /* Bytes that matter to the grammar, and every byte now and then. */
    const byte = () => (g.int(3) ? g.pick([...enc.encode('{}[]",:\\.+-eE019 \ntfnu')]) : g.int(256));
    for (let d = 0; d < 2500; d++) {
      const doc = enc.encode(g.document());
      sources.push(inputs.length);
      inputs.push(doc);
      inputs.push(doc.slice(0, g.int(doc.length)));
      for (let m = 0; m < 3; m++) {
        const b = [...doc], at = g.int(b.length + 1), kind = g.int(3);
        b.splice(at, kind === 0 ? 0 : 1, ...(kind === 1 ? [] : [byte()]));
        inputs.push(Uint8Array.from(b));
      }
    }
    expect(inputs.length).toBeGreaterThanOrEqual(10_000);
    const verdicts = recognize(inputs);
    let valid = 0, invalid = 0;
    const wrong: unknown[] = [];
    inputs.forEach((b, i) => {
      const truth = oracle(b);
      if (truth) ++valid; else ++invalid;
      if (verdicts[i]!.complete !== truth) wrong.push([Buffer.from(b).toString("hex"), truth]);
    });
    expect(wrong).toEqual([]);
    expect(valid).toBeGreaterThan(2500);
    expect(invalid).toBeGreaterThan(2500);
    /* Every prefix of a valid text is viable: the document whole, and its truncation. */
    for (const i of sources) {
      expect(verdicts[i]!.viable).toBe(inputs[i]!.length);
      expect(verdicts[i + 1]!.viable).toBe(inputs[i + 1]!.length);
    }
  }, 120_000);
});

const work = tempDir("json");
let fixture: Fixture;
beforeAll(() => { fixture = writeFixture(join(work.path, "small")); });
afterAll(() => work.dispose());

function lastStats(stderr: string): { json_complete?: boolean; stop_reason?: string; generated_tokens: number; prompt_tokens: number } {
  return JSON.parse(stderr.trim().split("\n").at(-1)!);
}

function fixtureArgs(extra: readonly (string | number)[] = []): (string | number)[] {
  return ["--model", fixture.model, "--config", fixture.config, "--tokenizer", fixture.tokenizer,
    "--prompt", "Hi!", "--context", 128, "--memory-mib", 8, ...extra];
}

describe.skipIf(!existsSync(DRIVER))("--json on a synthetic checkpoint", () => {
  test("the mask allows exactly the tokens the recognizer accepts", () => {
    const r = Bun.spawnSync([DRIVER, fixture.tokenizer], { stdout: "pipe", stderr: "pipe" });
    expect([r.exitCode, r.stderr.toString()]).toEqual([0, ""]);
  });

  test("random weights still write only JSON prefixes, and the status matches the output", () => {
    const outputs: Uint8Array[] = [], claims: boolean[] = [];
    for (let seed = 1; seed <= 24; seed++) {
      const ids = join(work.path, `ids-${seed}`);
      const r = run(fixtureArgs(["--json", "--tokens", 40, "--temperature", 1.5, "--top-k", 0, "--top-p", 1,
        "--seed", seed, "--token-ids", ids]));
      const stats = lastStats(r.stderr);
      expect(["eos", "token_limit"]).toContain(stats.stop_reason!);
      expect(r.code).toBe(stats.json_complete ? 0 : 2);
      if (stats.stop_reason === "eos") expect(stats.json_complete).toBe(true);
      expect(readFileSync(ids, "utf8").split("\n").slice(stats.prompt_tokens)).not.toContain("256");
      expect(() => utf8.decode(r.stdout)).not.toThrow();
      outputs.push(r.stdout);
      claims.push(stats.json_complete!);
    }
    recognize(outputs).forEach((v, i) => {
      expect(v.viable).toBe(outputs[i]!.length);
      expect(v.complete).toBe(claims[i]!);
      expect(oracle(outputs[i]!)).toBe(claims[i]!);
    });
  }, 60_000);

  test("no tokens: incomplete, reported in the stats and the exit code", () => {
    const r = run(fixtureArgs(["--json", "--tokens", 0]));
    expect(r.code).toBe(2);
    expect(r.stdout.length).toBe(0);
    expect(lastStats(r.stderr)).toMatchObject({ json_complete: false, stop_reason: "token_limit" });
  });

  test("without the flag the stats carry no JSON fields", () => {
    const r = run(fixtureArgs(["--tokens", 4]));
    expect(r.code).toBe(0);
    expect(lastStats(r.stderr)).not.toHaveProperty("json_complete");
    expect(lastStats(r.stderr)).not.toHaveProperty("stop_reason");
  });

  test("refused outside one-shot generation", () => {
    const model = ["--model", fixture.model, "--config", fixture.config, "--tokenizer", fixture.tokenizer];
    for (const args of [
      model, [...model, "--interactive"], fixtureArgs(["-i"]), fixtureArgs(["--tokenize-only"]),
      fixtureArgs(["--perplexity"]), ["--manual", "--prompt", "kernel"], ["--check-commands", fixture.config],
      ["--buscar-manual", "--prompt", "ls"],
    ]) {
      const r = run([...args, "--json"]);
      expect([args, r.code]).toEqual([args, 1]);
      expect(r.stderr).toContain("--json");
      expect(r.stdout.length).toBe(0);
    }
  });
});

const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");

describe.skipIf(!qwen)("--json on Qwen2.5-0.5B", () => {
  const ask = (tokens: number) => run([...modelArgs(qwen!), "--chat", "--json", "--tokens", tokens, "--context", 512,
    "--prompt", "Responda com um objeto JSON com as chaves \"nome\" e \"idade\" para Ana, de 30 anos."]);

  test("writes a complete object and stops at EOS", () => {
    const r = ask(96);
    expect(r.code).toBe(0);
    expect(typeof JSON.parse(utf8.decode(r.stdout))).toBe("object");
    expect(lastStats(r.stderr)).toMatchObject({ json_complete: true, stop_reason: "eos" });
  }, 120_000);

  test("a token limit mid-document exits 2", () => {
    const r = ask(2);
    expect(r.code).toBe(2);
    expect(oracle(r.stdout)).toBe(false);
    expect(lastStats(r.stderr)).toMatchObject({ json_complete: false, stop_reason: "token_limit", generated_tokens: 2 });
    expect(r.stderr).toContain("token limit");
  }, 120_000);
});
