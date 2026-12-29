/**
 * --schema: the strict JSON Schema subset (src/json_schema.c) against an
 * independent check built on JSON.parse, the token mask, and the CLI on
 * synthetic and real checkpoints.
 */
import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { existsSync, linkSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { type Fixture, seededRandom, writeFixture } from "./support/fixture";
import { BUILD, EXE_SUFFIX, bundledModel, modelArgs, run, tempDir } from "./support/run";

const DRIVER = join(BUILD, `test-json${EXE_SUFFIX}`);
const enc = new TextEncoder();
const utf8 = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true });
const work = tempDir("schema");
let fixture: Fixture;
beforeAll(() => { fixture = writeFixture(join(work.path, "small")); });
afterAll(() => work.dispose());

type Type = "string" | "integer" | "number" | "boolean" | "null";
interface Property { type?: Type; enum?: string[] }
interface Schema {
  type: "object";
  properties: Record<string, Property>;
  required?: string[];
  additionalProperties: false;
}

let files = 0;
function schemaFile(content: string | Uint8Array | Schema): string {
  const path = join(work.path, `schema-${files++}.json`);
  writeFileSync(path, typeof content === "string" || content instanceof Uint8Array ? content : JSON.stringify(content));
  return path;
}

/** The independent verdict: JSON.parse, then the subset's rules on the parsed value and on its spelling. */
function oracle(schema: Schema, bytes: Uint8Array): boolean {
  let text: string;
  let value: unknown;
  try {
    text = utf8.decode(bytes);
    value = JSON.parse(text);
  } catch {
    return false;
  }
  if (value === null || typeof value !== "object" || Array.isArray(value)) return false;
  /* The text is valid JSON, so this splits it into its tokens. */
  const tokens = text.match(/"(?:[^"\\]|\\.)*"|[{}[\]:,]|[^\s{}[\]:,"]+/g)!;
  const seen = new Set<string>();
  for (let i = 1; i < tokens.length - 1; ) {
    const name = tokens[i]!.slice(1, -1), raw = tokens[i + 2]!;
    /* A name spelled with escapes is not among the literal ones. */
    if (!Object.hasOwn(schema.properties, name) || seen.has(name)) return false;
    seen.add(name);
    const p = schema.properties[name]!;
    if (raw === "{" || raw === "[") return false;
    if (p.enum) {
      if (!raw.startsWith('"') || !p.enum.includes(raw.slice(1, -1))) return false;
    } else if (p.type === "string") {
      if (!raw.startsWith('"')) return false;
    } else if (p.type === "integer") {
      if (!/^-?(0|[1-9]\d*)$/.test(raw)) return false;
    } else if (p.type === "number") {
      if (!/^[-\d]/.test(raw)) return false;
    } else if (p.type === "boolean") {
      if (raw !== "true" && raw !== "false") return false;
    } else if (raw !== "null") return false;
    i += 4; /* name ':' value ',' */
  }
  return (schema.required ?? []).every((k) => seen.has(k));
}

interface Verdict { readonly viable: number; readonly complete: boolean }

function recognize(schema: string, inputs: readonly Uint8Array[]): Verdict[] {
  const parts: Uint8Array[] = [];
  for (const b of inputs) parts.push(enc.encode(`${b.length}\n`), b);
  const r = Bun.spawnSync([DRIVER, "--schema", schema], { stdin: Buffer.concat(parts), stdout: "pipe", stderr: "pipe" });
  expect([r.exitCode, r.stderr.toString()]).toEqual([0, ""]);
  const lines = r.stdout.toString().trim().split(/\r?\n/);
  expect(lines.length).toBe(inputs.length);
  return lines.map((l) => {
    const [viable, complete] = l.split(" ").map(Number);
    return { viable: viable!, complete: complete === 1 };
  });
}

/** tests/json_main.c's mask documents are written for this one. */
const MASK_SCHEMA: Schema = {
  type: "object",
  properties: {
    c: { type: "string", enum: ["red", "rose", "r", "é"] },
    n: { type: "integer" },
    x: { type: "number" },
    s: { type: "string" },
    b: { type: "boolean" },
    z: { type: "null" },
  },
  required: ["c"],
  additionalProperties: false,
};

const EDGE: Schema = {
  type: "object",
  properties: { a: { type: "integer" }, ab: { enum: ["x", "xy", "", "é€😀"] }, "": { type: "null" }, "n m": { type: "number" } },
  required: ["a", "ab"],
  additionalProperties: false,
};

/* [text, length of the longest viable prefix] under EDGE */
const REFUSED: readonly (readonly [string, number])[] = [
  ["[]", 0], ["1", 0], ['"a"', 0], ["{}", 1], ['{"a":1}', 6], ['{"ab":"x"}', 9], ['{"b":1}', 2], ['{"abc":1}', 4],
  ['{"a":1,"a":2}', 9], ['{"a":1.0,"ab":"x"}', 6], ['{"a":1e2}', 6], ['{"a":1E2}', 6], ['{"a":01}', 6],
  ['{"a":-}', 6], ['{"a":"1"}', 5], ['{"a":null}', 5], ['{"a":{}}', 5], ['{"a":[1]}', 5], ['{"ab":"y"}', 7],
  ['{"ab":"xyz"}', 9], ['{"ab":1}', 6], ['{"ab":"\\u0078"}', 7], ['{"\\u0061":1}', 2], ['{"":0}', 4],
  ['{"n m":true}', 7], ['{"a":1,}', 7], ['{,"a":1}', 1], ['{"a" 1}', 5], ['{"a":1 2}', 7], ['{"a":1,"ab":"x"}{', 16],
  ['{"a":1,"ab":"x"} x', 17], ['{"a":1,"ab":"x","":null,"n m":1,', 31],
];

const ACCEPTED = [
  '{"a":0,"ab":"x"}', '{"ab":"xy","a":-0}', '{"ab":"","a":12345678901234567890}', ' { "a" : 7 , "ab" : "é€😀" } \r\n\t',
  '{"":null,"n m":-1.5E-30,"ab":"x","a":1}', '{"n m":0 ,"a":1\n,"ab":"x"}',
];

describe.skipIf(!existsSync(DRIVER))("the schema recognizer", () => {
  test("hand-picked conforming objects, with every byte split", () => {
    const inputs = ACCEPTED.map((s) => enc.encode(s));
    recognize(schemaFile(EDGE), inputs).forEach((v, i) => {
      expect([ACCEPTED[i], oracle(EDGE, inputs[i]!)]).toEqual([ACCEPTED[i]!, true]);
      expect([ACCEPTED[i], v]).toEqual([ACCEPTED[i]!, { viable: inputs[i]!.length, complete: true }]);
    });
  });

  test("hand-picked refusals stop at the expected byte", () => {
    const inputs = REFUSED.map(([s]) => enc.encode(s));
    const verdicts = recognize(schemaFile(EDGE), inputs);
    REFUSED.forEach(([text, viable], i) => {
      expect([text, oracle(EDGE, inputs[i]!)]).toEqual([text, false]);
      expect([text, verdicts[i]!.viable]).toEqual([text, viable]);
      /* A closed object followed by junk is refused as a whole, never complete. */
      expect([text, verdicts[i]!.complete]).toEqual([text, false]);
    });
  });

  test("a free string holds any JSON string; the empty schema only {}", () => {
    const free: Schema = { type: "object", properties: { s: { type: "string" } }, additionalProperties: false };
    const inputs = ['{"s":"\\"\\\\\\/\\b\\f\\n\\r\\t\\u00e9\\ud800{},:é€😀"}', "{}"].map((s) => enc.encode(s));
    const bad = [[0xc0, 0xaf], [0xed, 0xa0, 0x80], [0x0a], [0x5c, 0x78]]
      .map((b) => Uint8Array.from([...enc.encode('{"s":"'), ...b, ...enc.encode('"}')]));
    const verdicts = recognize(schemaFile(free), [...inputs, ...bad]);
    expect(verdicts.slice(0, 2).map((v) => v.complete)).toEqual([true, true]);
    expect(verdicts.slice(2).map((v) => v.complete)).toEqual([false, false, false, false]);

    const none: Schema = { type: "object", properties: {}, additionalProperties: false };
    expect(recognize(schemaFile(none), ["{}", " { } ", '{"', "{,"].map((s) => enc.encode(s))))
      .toEqual([{ viable: 2, complete: true }, { viable: 5, complete: true }, { viable: 1, complete: false },
        { viable: 1, complete: false }]);
  });

  test("agrees with the independent check on a generated corpus", () => {
    const random = seededRandom(20261229);
    const int = (n: number) => Math.floor(random() * n);
    const pick = <T>(xs: readonly T[]) => xs[int(xs.length)]!;
    const space = () => (int(5) ? "" : pick([" ", "\n", "\t", "\r", "  "]));
    const NAMES = ["a", "ab", "abc", "b", "id", "ação", "x y", ""];
    const WORDS = ["", "r", "re", "red", "é", "no go", "{", ":"];
    const TYPES: Type[] = ["string", "integer", "number", "boolean", "null"];
    const VALUES = ['"r"', '"red"', '"re"', '""', '"é"', '"q\\n"', "0", "-0", "17", "-3", "1.5", "2e3", "true",
      "false", "null", "{}", "[]", "01", "+1", "tru"];
    const subset = <T>(xs: readonly T[]) => xs.filter(() => int(2));
    const shuffle = <T>(xs: T[]) => {
      for (let i = xs.length - 1; i > 0; i--) { const j = int(i + 1); [xs[i], xs[j]] = [xs[j]!, xs[i]!]; }
      return xs;
    };
    let valid = 0, invalid = 0;
    for (let s = 0; s < 40; s++) {
      const names = shuffle([...NAMES]).slice(0, 1 + int(5));
      const properties: Record<string, Property> = {};
      for (const n of names) {
        const words = subset(WORDS);
        properties[n] = int(3) === 0 && words.length ? { enum: words } : { type: pick(TYPES) };
      }
      const schema: Schema = { type: "object", properties, required: subset(names), additionalProperties: false };
      const good = (p: Property) => p.enum ? `"${pick(p.enum)}"`
        : p.type === "string" ? pick(['""', '"red"', '"a\\"b\\u0041"', '"é😀"'])
        : p.type === "integer" ? pick(["0", "-0", "7", "-120"])
        : p.type === "number" ? pick(["0", "-1.25", "6e+2", "3E-1", "42"])
        : p.type === "boolean" ? pick(["true", "false"]) : "null";
      const inputs: Uint8Array[] = [], sources: number[] = [];
      for (let d = 0; d < 64; d++) {
        const members = shuffle(names.filter((n) => schema.required!.includes(n) || int(2)))
          .map((n) => [n, good(properties[n]!)]);
        const spell = () => space() + "{" + members.map(([n, v]) => `${space()}"${n}"${space()}:${space()}${v}${space()}`)
          .join(",") + space() + "}" + space();
        const doc = enc.encode(spell());
        sources.push(inputs.length);
        inputs.push(doc, doc.slice(0, int(doc.length)));
        /* Wrong values, unknown, repeated and dropped members. */
        const kind = int(4);
        if (kind === 0 && members.length) members[int(members.length)]![1] = pick(VALUES);
        else if (kind === 1) members.push([pick([...NAMES, "zz"]), pick(VALUES)]);
        else if (kind === 2 && members.length) members.splice(int(members.length), 1);
        else members.push([pick(names), pick(VALUES)]);
        inputs.push(enc.encode(spell()));
        const b = [...doc];
        b.splice(int(b.length), int(2), ...(int(3) ? [pick([...enc.encode('{}":,.e1 a\\')])] : []));
        inputs.push(Uint8Array.from(b));
      }
      const verdicts = recognize(schemaFile(schema), inputs);
      inputs.forEach((b, i) => {
        const truth = oracle(schema, b);
        if (truth) ++valid; else ++invalid;
        expect([schema, Buffer.from(b).toString(), verdicts[i]!.complete])
          .toEqual([schema, Buffer.from(b).toString(), truth]);
      });
      /* Every prefix of a conforming object is viable. */
      for (const i of sources) {
        expect(oracle(schema, inputs[i]!)).toBe(true);
        expect(verdicts[i]!.viable).toBe(inputs[i]!.length);
        expect(verdicts[i + 1]!.viable).toBe(inputs[i + 1]!.length);
      }
    }
    expect(valid).toBeGreaterThan(2000);
    expect(invalid).toBeGreaterThan(2000);
    expect(valid + invalid).toBe(10_240);
  }, 120_000);
});

const wrap = (properties: string, more = "") =>
  `{"type":"object","properties":${properties},"additionalProperties":false${more}}`;
const entries = (n: number) => `{${Array.from({ length: n }, (_, i) => `"p${i}":{"type":"null"}`).join(",")}}`;
const words = (n: number) => JSON.stringify(Array.from({ length: n }, (_, i) => `w${i}`));

/* [schema, a fragment of the diagnostic] */
const BAD_SCHEMAS: readonly (readonly [string | Uint8Array, string])[] = [
  ["", "JSON"], ["{", "too early"], [wrap("{}") + " x", "JSON"], [wrap("{}") + "{}", "JSON"], ["[]", "must be an object"],
  [Uint8Array.from([...enc.encode('{"'), 0xff, ...enc.encode('":1}')]), "UTF-8"],
  ["\ufeff" + wrap("{}"), "UTF-8"], [wrap('{"a\\n":{"type":"null"}}'), "escape"], [wrap('{"a":{"enum":["\\u0041"]}}'), "escape"],
  ['{"properties":{},"additionalProperties":false}', '"type": "object"'],
  [wrap("{}").replace('"object"', '"array"'), '"type": "object"'],
  [wrap("{}").replace('"object"', '["object"]'), '"type": "object"'],
  ['{"type":"object","properties":{}}', "additionalProperties"],
  [wrap("{}").replace("false", "true"), "additionalProperties"],
  [wrap("{}").replace("false", "{}"), "additionalProperties"],
  ['{"type":"object","additionalProperties":false}', '"properties"'], [wrap("[]"), "must be an object"],
  [wrap("{}", ',"title":"t"'), 'unsupported keyword "title"'], [wrap("{}", ',"type":"object"'), "duplicate keyword"],
  [wrap('{"a":{"type":"null"},"a":{"type":"null"}}'), "duplicate property"],
  [wrap('{"a":true}'), "must be an object"], [wrap('{"a":{}}'), "needs"],
  [wrap('{"a":{"type":"array"}}'), "unsupported type"], [wrap('{"a":{"type":"object"}}'), "unsupported type"],
  [wrap('{"a":{"type":["string","null"]}}'), "one string"],
  [wrap('{"a":{"type":"string","maxLength":3}}'), 'unsupported keyword "maxLength"'],
  [wrap('{"a":{"type":"string","type":"string"}}'), 'duplicate "type"'],
  [wrap('{"a":{"enum":["x"],"enum":["y"]}}'), 'duplicate "enum"'],
  [wrap('{"a":{"type":"integer","enum":["x"]}}'), "only for strings"],
  [wrap('{"a":{"enum":[]}}'), "empty"], [wrap('{"a":{"enum":"x"}}'), "array of strings"],
  [wrap('{"a":{"enum":[1]}}'), "only strings"], [wrap('{"a":{"enum":["x","x"]}}'), "duplicate enum"],
  [wrap("{}", ',"required":"a"'), "array of property names"], [wrap("{}", ',"required":[1]'), "array of property names"],
  [wrap("{}", ',"required":["a"]'), "unknown property"],
  [wrap('{"a":{"type":"null"}}', ',"required":["a","a"]'), 'duplicate "required"'],
  [wrap(entries(17)), "more than 16 properties"], [wrap(`{"${"n".repeat(65)}":{"type":"null"}}`), "longer than 64"],
  [wrap(`{"a":{"enum":${words(33)}}}`), "more than 32"], [wrap(`{"a":{"enum":["${"v".repeat(129)}"]}}`), "longer than 128"],
  [wrap("{}") + " ".repeat(16385), "larger than 16384"],
];

const baseArgs = (): (string | number)[] => ["--model", fixture.model, "--config", fixture.config, "--tokenizer",
  fixture.tokenizer, "--context", 256, "--memory-mib", 8];
const fixtureArgs = (extra: readonly (string | number)[]) => [...baseArgs(), "--prompt", "Hi!", ...extra];
const lastStats = (stderr: string) => JSON.parse(stderr.trim().split("\n").at(-1)!);

describe("--schema on a synthetic checkpoint", () => {
  test("the limits themselves are accepted", () => {
    for (const text of [wrap(entries(16)), wrap(`{"${"n".repeat(64)}":{"enum":["${"v".repeat(128)}"]}}`),
      wrap(`{"a":{"enum":${words(32)}}}`), wrap("{}") + " ".repeat(16384 - wrap("{}").length)]) {
      const r = run(fixtureArgs(["--schema", schemaFile(text), "--tokens", 0]));
      expect([r.code, r.stdout.length]).toEqual([2, 0]);
      expect(lastStats(r.stderr)).toMatchObject({ json_complete: false, stop_reason: "token_limit" });
    }
  });

  test("unsupported and malformed schemas exit 1 with a diagnosis, before the model is read", () => {
    for (const [text, message] of BAD_SCHEMAS) {
      const file = schemaFile(text);
      /* No model exists at this path: the schema is refused first. */
      const r = run(["--model", join(work.path, "absent.smoe"), "--prompt", "Hi!", "--schema", file]);
      expect([message, r.code, r.stdout.length]).toEqual([message, 1, 0]);
      expect(r.stderr).toContain("--schema");
      expect(r.stderr).toContain(message);
    }
    for (const file of [join(work.path, "absent.json"), work.path]) {
      const r = run(fixtureArgs(["--schema", file]));
      expect([r.code, r.stdout.length]).toEqual([1, 0]);
      expect(r.stderr).toContain("--schema");
    }
  });

  test("refused outside one-shot generation", () => {
    const file = schemaFile(MASK_SCHEMA);
    const model = ["--model", fixture.model, "--config", fixture.config, "--tokenizer", fixture.tokenizer];
    for (const args of [
      model, [...model, "--interactive"], fixtureArgs(["-i"]), fixtureArgs(["--tokenize-only"]),
      fixtureArgs(["--perplexity"]), ["--manual", "--prompt", "kernel"], ["--check-commands", fixture.config],
      ["--buscar-manual", "--prompt", "ls"],
    ]) {
      const r = run([...args, "--schema", file]);
      expect([args, r.code, r.stdout.length]).toEqual([args, 1, 0]);
      expect(r.stderr).toContain("--schema");
    }
    expect(run(fixtureArgs(["--schema"])).code).toBe(1);
  });

  test("no output may alias the schema", () => {
    const file = schemaFile(MASK_SCHEMA);
    const link = join(work.path, "linked.json");
    linkSync(file, link);
    for (const flag of ["--stats", "--trace", "--token-ids"]) {
      for (const out of [file, link]) {
        const r = run(fixtureArgs(["--schema", file, flag, out]));
        expect([flag, r.code, r.stdout.length]).toEqual([flag, 1, 0]);
        expect(r.stderr).toContain("alias");
      }
    }
    expect(JSON.parse(readFileSync(file, "utf8"))).toEqual(MASK_SCHEMA);
  });

  test.skipIf(!existsSync(DRIVER))("the mask allows exactly the tokens the recognizer accepts", () => {
    const r = Bun.spawnSync([DRIVER, "--schema", schemaFile(MASK_SCHEMA), fixture.tokenizer],
      { stdout: "pipe", stderr: "pipe" });
    expect([r.exitCode, r.stderr.toString()]).toEqual([0, ""]);
  });

  test.skipIf(!existsSync(DRIVER))("random weights write only prefixes of conforming objects", () => {
    const schema: Schema = {
      type: "object",
      properties: { c: { enum: ["red", "green"] }, n: { type: "integer" }, s: { type: "string" } },
      required: ["c"],
      additionalProperties: false,
    };
    const file = schemaFile(schema);
    const outputs: Uint8Array[] = [], claims: boolean[] = [];
    for (let seed = 1; seed <= 24; seed++) {
      const r = run(fixtureArgs(["--schema", file, "--tokens", 120, "--temperature", 1.5, "--top-k", 0, "--top-p", 1,
        "--seed", seed]));
      const stats = lastStats(r.stderr);
      expect(["eos", "token_limit"]).toContain(stats.stop_reason);
      expect(r.code).toBe(stats.json_complete ? 0 : 2);
      if (stats.stop_reason === "eos") expect(stats.json_complete).toBe(true);
      outputs.push(r.stdout);
      claims.push(stats.json_complete);
    }
    recognize(file, outputs).forEach((v, i) => {
      expect(v.viable).toBe(outputs[i]!.length);
      expect(v.complete).toBe(claims[i]!);
      expect(oracle(schema, outputs[i]!)).toBe(claims[i]!);
    });
  }, 60_000);
});

const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");

describe.skipIf(!qwen)("--schema on Qwen2.5-0.5B", () => {
  const schema: Schema = {
    type: "object",
    properties: { cor: { type: "string", enum: ["vermelho", "verde", "azul"] } },
    required: ["cor"],
    additionalProperties: false,
  };
  const ask = (tokens: number) => run([...modelArgs(qwen!), "--chat", "--schema", schemaFile(schema), "--tokens", tokens,
    "--context", 512, "--prompt", "De que cor é o céu sem nuvens? Responda em JSON com a chave \"cor\"."]);

  test("writes an object with the required enum and stops at EOS", () => {
    const r = ask(64);
    expect(r.code).toBe(0);
    expect(oracle(schema, r.stdout)).toBe(true);
    expect(lastStats(r.stderr)).toMatchObject({ json_complete: true, stop_reason: "eos" });
  }, 120_000);

  test("a token limit mid-object exits 2", () => {
    const r = ask(2);
    expect(r.code).toBe(2);
    expect(oracle(schema, r.stdout)).toBe(false);
    expect(lastStats(r.stderr)).toMatchObject({ json_complete: false, stop_reason: "token_limit", generated_tokens: 2 });
    expect(r.stderr).toContain("token limit");
  }, 120_000);
});
