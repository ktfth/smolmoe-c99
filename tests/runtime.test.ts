/**
 * Runtime contract on synthetic MoE checkpoints: determinism across threads,
 * batch sizes and kernels, routing accounting, sampling and stats.
 */
import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { copyFileSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { type Fixture, type ModelConfig, configText, writeFixture } from "./support/fixture";
import { BINARY, SCALAR_BINARY, runFails, runOk, tempDir, withEnv } from "./support/run";

/** Minimal SMQBP1 ChatML vocabulary: byte tokens plus the two template markers. */
function chatTokenizer(): Buffer {
  const pieces: Buffer[] = [];
  for (let i = 0; i < 256; i++) pieces.push(Buffer.from([i]));
  pieces.push(Buffer.from("<|im_start|>"), Buffer.from("<|im_end|>"), Buffer.from("X"), Buffer.from("Y"));
  const header = Buffer.alloc(24);
  header.write("SMQBP1\0", 0, "ascii");
  header[7] = 1;
  header.writeUInt32LE(pieces.length, 8);
  header.writeUInt32LE(0, 12);
  header.writeUInt32LE(Buffer.concat(pieces).length, 16);
  header.writeUInt32LE(256, 20);
  const body: Buffer[] = [header];
  for (let i = 0; i < pieces.length; i++) {
    const rec = Buffer.alloc(8);
    rec.writeUInt32LE(pieces[i].length, 0);
    rec.writeUInt32LE(i === 256 || i === 257 ? 1 : 0, 4);
    body.push(rec, pieces[i]);
  }
  return Buffer.concat(body);
}

interface ChatStats {
  readonly system_kv: string;
  readonly generated_tokens: number;
  readonly load_seconds: number;
  readonly key_seconds: number;
  readonly system_seconds: number;
  readonly first_visible_seconds: number;
  readonly ttft_seconds: number;
}

/** An undefined value in env removes the variable. */
function chatRun(args: readonly string[], input: string, env: Record<string, string | undefined> = {}) {
  const proc = Bun.spawnSync([BINARY, ...args], {
    stdin: new TextEncoder().encode(input),
    stdout: "pipe",
    stderr: "pipe",
    env: withEnv(env),
  });
  if (proc.exitCode !== 0) throw new Error(`chat failed (${proc.exitCode}): ${proc.stderr.toString()}`);
  return chatResult(Buffer.from(proc.stdout).toString(), proc.stderr.toString());
}

function chatResult(stdout: string, stderr: string) {
  /* The stats follow the last prompt on its line; the prompt carries the machine's role ("[dev] > "). */
  const line = stderr.split("\n").map((l) => l.slice(Math.max(0, l.indexOf('{"version"')))).filter((l) => l.startsWith('{"version"')).at(-1) ?? "";
  return { stdout, stderr, stats: JSON.parse(line) as ChatStats };
}

const work = tempDir("runtime");
let small: Fixture;
let medium: Fixture;

beforeAll(() => {
  small = writeFixture(join(work.path, "small"));
  medium = writeFixture(join(work.path, "medium"), { config: { dim: 64, hidden_dim: 96, experts: 64 }, seed: 7 });
});
afterAll(() => work.dispose());

function args(f: Fixture, extra: readonly (string | number)[] = []): (string | number)[] {
  return ["--model", f.model, "--config", f.config, "--tokenizer", f.tokenizer,
    "--prompt", "Hi! routing test", "--tokens", 24, "--context", 128, "--memory-mib", 8, ...extra];
}

describe("determinism", () => {
  test("logits, tokens and text are bit-identical across threads, batch sizes and kernels", () => {
    const configs: [string, (string | number)[]][] = [
      [BINARY, ["--threads", 1, "--batch", 1]],
      [BINARY, ["--threads", 2, "--batch", 3]],
      [BINARY, ["--threads", 4, "--batch", 32]],
      [BINARY, ["--threads", 3, "--batch", 5, "--scalar"]],
      [SCALAR_BINARY, ["--threads", 2, "--batch", 7]],
    ];
    let expected: string | null = null;
    configs.forEach(([binary, extra], i) => {
      const trace = join(work.path, `trace-${i}`);
      const ids = join(work.path, `ids-${i}`);
      const r = runOk(args(medium, [...extra, "--trace", trace, "--token-ids", ids]), binary);
      const observed = [r.stdout.toString("hex"), readFileSync(trace, "utf8"), readFileSync(ids, "utf8")].join("|");
      expected ??= observed;
      expect(observed).toBe(expected);
    });
  });

  test("logit hash is reproducible and covers every processed token", () => {
    const a = runOk(args(small, ["--hash-logits"])).stats;
    const b = runOk(args(small, ["--hash-logits", "--threads", 1, "--batch", 2])).stats;
    expect(a.logits_hash).toMatch(/^[0-9a-f]{16}$/);
    expect(a.logits_hash).not.toBe("0000000000000000");
    expect(b.logits_hash).toBe(a.logits_hash);
  });
});

describe("partial RoPE (rotary_dim, rope_attention_factor)", () => {
  /* medium: dim 64, 4 heads -> head_dim 16 */
  const withRope = (name: string, extra: Partial<ModelConfig>, run: readonly (string | number)[] = []) => {
    const config = join(work.path, `${name}.ini`);
    writeFileSync(config, configText({ ...medium.settings, ...extra }));
    return runOk([...args({ ...medium, config }, run), "--hash-logits"]).stats.logits_hash;
  };

  test("explicit defaults (all dims, factor 1) are bit-identical to omitting the keys", () => {
    expect(withRope("rope-default", { rotary_dim: 16, rope_attention_factor: 1 })).toBe(withRope("rope-none", {}));
  });

  test("rotating part of each head, or scaling cos/sin, changes the logits", () => {
    const base = withRope("rope-base", {});
    expect(withRope("rope-half", { rotary_dim: 8 })).not.toBe(base);
    expect(withRope("rope-factor", { rope_attention_factor: 1.1902380714238083 })).not.toBe(base);
  });

  test("partial RoPE stays bit-identical across threads, batch sizes and kernels", () => {
    const partial = { rotary_dim: 12, rope_attention_factor: 1.19 };
    const a = withRope("rope-a", partial, ["--threads", 1, "--batch", 1]);
    expect(withRope("rope-b", partial, ["--threads", 3, "--batch", 5])).toBe(a);
    expect(withRope("rope-c", partial, ["--threads", 2, "--batch", 32, "--scalar"])).toBe(a);
  });
});

describe("routing", () => {
  test("expert calls equal processed tokens x (top_k + shared) x layers", () => {
    const { stats } = runOk(args(medium));
    const c = medium.settings;
    expect(stats.expert_calls).toBe(stats.processed_tokens * (c.top_k + c.shared_experts) * c.layers);
  });

  test("profile counts the same routed expert activations across batch sizes and threads", () => {
    const c = medium.settings;
    const a = runOk(args(medium, ["--profile", "--threads", 1, "--batch", 1, "--hash-logits"])).stats;
    const b = runOk(args(medium, ["--profile", "--threads", 2, "--batch", 8, "--hash-logits"])).stats;
    expect(a.logits_hash).toBe(b.logits_hash);
    expect(a.routed_expert_activations).toEqual(b.routed_expert_activations);
    expect(a.routed_expert_activations).toHaveLength(c.layers);
    for (const layer of a.routed_expert_activations as number[][]) {
      expect(layer).toHaveLength(c.experts);
      expect(layer.reduce((sum, count) => sum + count, 0)).toBe(a.processed_tokens * c.top_k);
    }
  });

  test("router_softmax: absent and 0 are the sigmoid rule, bit for bit; 1 is another rule; anything else is refused", () => {
    const config = join(work.path, "router.ini");
    const withKey = (value: string | null) => {
      writeFileSync(config, configText(medium.settings) + (value === null ? "" : `router_softmax=${value}\n`));
      return args({ ...medium, config }, ["--hash-logits"]);
    };
    const hash = (value: string | null) => runOk(withKey(value)).stats.logits_hash;
    expect(hash("0")).toBe(hash(null));
    expect(hash("1")).not.toBe(hash(null));
    expect(runFails(withKey("2"))).toContain("router_softmax");
  });

  test("dense configuration (one expert, no shared) runs", () => {
    const dir = join(work.path, "dense");
    const dense = writeFixture(dir, { config: { experts: 1, top_k: 1, shared_experts: 0 } });
    const { stats } = runOk(args(dense));
    expect(stats.expert_calls).toBe(stats.processed_tokens * dense.settings.layers);
  });
});

describe("sampling", () => {
  test("a fixed seed reproduces the same sample; different seeds diverge", () => {
    const sample = (seed: number, threads: number) =>
      runOk(args(medium, ["--temperature", 1.5, "--top-k", 0, "--seed", seed, "--threads", threads, "--tokens", 40])).stdout.toString("hex");
    expect(sample(42, 1)).toBe(sample(42, 4));
    const outputs = new Set([42, 7, 1234, 99].map((seed) => sample(seed, 2)));
    expect(outputs.size).toBeGreaterThan(1);
  });

  test("top-k 1 sampling equals greedy decoding", () => {
    const greedy = runOk(args(medium)).stdout;
    const topk1 = runOk(args(medium, ["--temperature", 0.9, "--top-k", 1])).stdout;
    expect(topk1.equals(greedy)).toBe(true);
  });

  test("top-p and top-k combinations run deterministically", () => {
    const run = () => runOk(args(medium, ["--temperature", 0.8, "--top-k", 10, "--top-p", 0.5, "--seed", 3])).stdout;
    expect(run().equals(run())).toBe(true);
  });
});

describe("statistics", () => {
  test("stats report heap within budget and mapped weights separately", () => {
    const statsFile = join(work.path, "stats.json");
    const r = runOk(args(small, ["--stats", statsFile]));
    const fromFile = JSON.parse(readFileSync(statsFile, "utf8"));
    expect(fromFile.logits_hash).toBe(r.stats.logits_hash);
    expect(r.stats.tracked_peak_bytes).toBeLessThanOrEqual(r.stats.budget_bytes);
    expect(r.stats.mapped_bytes).toBeGreaterThan(0);
    expect(r.stats.prompt_tokens).toBeGreaterThan(1);
    /* The last emitted token is fed back only if generation stopped at EOS. */
    const fed = r.stats.processed_tokens - r.stats.prompt_tokens;
    expect([r.stats.generated_tokens - 1, r.stats.generated_tokens]).toContain(fed);
    expect(r.stats.version).toMatch(/^\d+\.\d+\.\d+$/);
  });

  test("--profile splits forward time into phases without changing the logits", () => {
    const plain = runOk(args(medium, ["--hash-logits"])).stats;
    const { stats } = runOk(args(medium, ["--hash-logits", "--profile"]));
    expect(stats.logits_hash).toBe(plain.logits_hash);
    expect(plain.profile).toBeUndefined();
    expect(plain.layer_seconds).toBeUndefined();
    expect(plain.token_intervals_seconds).toBeUndefined();
    expect(stats.layer_seconds).toHaveLength(2);
    expect(stats.token_intervals_seconds).toHaveLength(Math.max(0, stats.generated_tokens - 1));
    for (const interval of stats.token_intervals_seconds) expect(interval).toBeGreaterThanOrEqual(0);
    expect(Object.keys(stats.profile)).toEqual(["embed", "norm", "qkv", "rope", "attention", "attn_out", "ffn_up",
      "activation", "attn_quant", "ffn_down", "routing", "residual", "logits"]);
    const seconds = Object.values(stats.profile) as number[];
    seconds.forEach((s) => expect(s).toBeGreaterThanOrEqual(0));
    const total = seconds.reduce((a, b) => a + b, 0);
    expect(total).toBeGreaterThan(0);
    expect(total).toBeLessThanOrEqual(stats.prefill_seconds + stats.decode_seconds + 0.05);
  });

  test("without --memory-mib the heap budget is 512 MiB plus the KV cache; with it, exactly what was asked", () => {
    const base = ["--model", small.model, "--config", small.config, "--tokenizer", small.tokenizer, "--prompt", "Hi!",
      "--tokens", 2, "--context", 256];
    const auto = runOk(base).stats;
    expect(auto.budget_bytes).toBe(512 * 1048576 + auto.kv_bytes);
    expect(runOk([...base, "--memory-mib", 8]).stats.budget_bytes).toBe(8 * 1048576);
  });

  test("the combined memory budget covers the mapping and never raises the heap limit", () => {
    const base = args(small);
    const limited = runOk([...base, "--memory-budget", "8M"]).stats;
    expect(limited.memory_budget_bytes).toBe(8 * 1048576);
    expect(limited.budget_bytes + limited.mapped_file_bytes).toBe(limited.memory_budget_bytes);
    expect(limited.tracked_peak_bytes + limited.mapped_file_bytes).toBeLessThanOrEqual(limited.memory_budget_bytes);
    expect(runOk([...base, "--memory-budget", "16M", "--memory-mib", 8]).stats.budget_bytes).toBe(8 * 1048576);
    expect(runFails([...base, "--memory-budget", "512"])).toContain("--memory-budget is too small");
    expect(runFails([...base, "--memory-budget", "18446744073709551615G"])).toContain("outside the addressable range");
  });

  test("the default budget covers the KV cache only up to 2048 positions; a huge --context still fails cleanly", () => {
    /* medium: 2 layers x kv_dim 32 x 8 bytes = 512 B per position, so 2^20 positions need 512 MiB of KV alone */
    const config = join(work.path, "huge-context.ini");
    writeFileSync(config, configText({ ...medium.settings, max_context: 1048576 }));
    const stderr = runFails(["--model", medium.model, "--config", config, "--tokenizer", medium.tokenizer,
      "--prompt", "Hi!", "--tokens", 2, "--context", 1048576]);
    expect(stderr).toMatch(/memory budget too small/);
  });

  test("token-id file holds BOS, prompt and generated IDs", () => {
    const ids = join(work.path, "ids.txt");
    runOk(["--model", small.model, "--config", small.config, "--tokenizer", small.tokenizer,
      "--prompt", "Hi!", "--tokens", 3, "--token-ids", ids]);
    const list = readFileSync(ids, "utf8").trim().split("\n").map(Number);
    expect(list.slice(0, 2)).toEqual([256, 259]);
    expect(list.length).toBeGreaterThanOrEqual(3);
  });
});

describe("perplexity", () => {
  test("scores every next token, generates nothing and is batch-invariant", () => {
    const score = (batch: number) => {
      const r = runOk(["--model", medium.model, "--config", medium.config, "--tokenizer", medium.tokenizer,
        "--prompt", "Hi! the quick brown fox jumps over the lazy dog", "--context", 128, "--perplexity",
        "--batch", batch]);
      return { stdout: r.stdout, stats: JSON.parse(r.stderr.trim().split("\n").at(-1)!) };
    };
    const a = score(32), b = score(3);
    expect(a.stdout.length).toBe(0);
    expect(a.stats.generated_tokens).toBe(0);
    expect(a.stats.perplexity_tokens).toBe(a.stats.prompt_tokens - 1);
    expect(a.stats.perplexity).toBeGreaterThan(1);
    expect(Math.abs(Math.exp(a.stats.nll) / a.stats.perplexity - 1)).toBeLessThan(1e-5);
    expect(b.stats.nll).toBe(a.stats.nll);
  });
});

describe("context window and KV cache", () => {
  const tok = join(work.path, "chat.qbp");
  beforeAll(() => writeFileSync(tok, chatTokenizer()));

  const chatArgs = (extra: string[]) => ["--model", small.model, "--config", small.config, "--tokenizer", tok,
    "--system", "ok", "--no-tools", "--memory-mib", "64", ...extra];

  test("drops the oldest turns and keeps the system prompt", () => {
    const r = chatRun(chatArgs(["--tokens", "8", "--context", "96"]), "aa\nbb\ncc\ndd\n/sair\n");
    expect(r.stderr).toContain("(contexto cheio: mensagens antigas saíram da conversa)");
    expect(r.stderr).not.toContain("conversa reiniciada");
    expect(r.stdout.length).toBeGreaterThan(0);
  });

  test("refuses a message that cannot fit beside the system prompt", () => {
    const r = chatRun(chatArgs(["--tokens", "20", "--context", "48"]), "aa\n/sair\n");
    expect(r.stderr).toContain("(mensagem longa demais para o contexto; aumente --context)");
    expect(r.stdout.trim()).toBe("");
  });

  test("reuses the system-prompt KV and ignores a corrupt file", () => {
    const cache = join(work.path, "kv");
    mkdirSync(cache, { recursive: true });
    const args = chatArgs(["--tokens", "4", "--context", "128"]);
    const env = { SMOLMOE_KV_CACHE: cache };
    const first = chatRun(args, "aa\n/sair\n", env);
    const second = chatRun(args, "aa\n/sair\n", env);
    expect(first.stats.system_kv).toBe("miss");
    expect(second.stats.system_kv).toBe("hit");
    expect(second.stdout).toBe(first.stdout);
    const files = readdirSync(cache).filter((name) => !name.endsWith(".tmp") && !name.startsWith("id-"));
    expect(files.length).toBe(1);
    const path = join(cache, files[0]!);
    const bytes = readFileSync(path);
    bytes[bytes.length - 1] ^= 0xff;
    writeFileSync(path, bytes);
    const third = chatRun(args, "aa\n/sair\n", env);
    expect(third.stats.system_kv).toBe("miss");
    expect(third.stdout).toBe(first.stdout);
  });

  /* Without SMOLMOE_KV_CACHE the terminal only reads the user cache directory:
   * what an earlier version, the window or an explicit SMOLMOE_KV_CACHE left
   * valid there is used; anything else is a clean prefill, with no whole-file
   * hash and nothing created or rewritten. system_kv is "off" when the model
   * file's identity is not kept there, so no key was worked out, and "miss"
   * when it is and the record is not valid. */
  const userCache = (name: string, model = small.model) => {
    const home = join(work.path, name);
    const dir = join(home, "smolmoe");
    mkdirSync(home, { recursive: true });
    const user = { HOME: home, XDG_CACHE_HOME: home, LOCALAPPDATA: home, USERPROFILE: home };
    const args = [...chatArgs(["--tokens", "4", "--context", "128"]), "--model", model];
    const start = (value: string | undefined) => chatRun(args, "aa\n/sair\n", { ...user, SMOLMOE_KV_CACHE: value });
    /* Every file with its content, inode and time: a rewrite with the same bytes shows too. */
    const files = () => readdirSync(home, { recursive: true, withFileTypes: true }).filter((e) => e.isFile()).map((e) => {
      const path = join(e.parentPath, e.name), st = statSync(path, { bigint: true });
      return [path, st.ino, st.mtimeNs, readFileSync(path).toString("hex")].join(" ");
    }).sort();
    const kept = () => {
      const names = readdirSync(dir).sort();
      expect(names.length).toBe(2);
      const id = names.find((n) => n.startsWith("id-"))!;
      return { memo: join(dir, id), record: join(dir, names.find((n) => n !== id)!) };
    };
    return { home, dir, start, files, kept };
  };

  test("by default creates nothing in the user cache directory", () => {
    const c = userCache("ro-cold");
    const off = c.start("0");
    for (const unset of [undefined, ""]) {
      const r = c.start(unset);
      expect(r.stats.system_kv).toBe("off");
      expect(r.stdout).toBe(off.stdout);
      expect(readdirSync(c.home)).toEqual([]);
    }
  });

  test("by default uses a valid record of the user cache directory; SMOLMOE_KV_CACHE=0 ignores it", () => {
    const c = userCache("ro-warm");
    const written = c.start(c.dir);
    expect(written.stats.system_kv).toBe("miss");
    c.kept();
    const before = c.files();
    for (const unset of [undefined, ""]) {
      const r = c.start(unset);
      expect(r.stats.system_kv).toBe("hit");
      expect(r.stdout).toBe(written.stdout);
    }
    const off = c.start("0");
    expect(off.stats.system_kv).toBe("off");
    expect(off.stats.key_seconds).toBe(0);
    expect(off.stdout).toBe(written.stdout);
    expect(c.start(c.dir).stats.system_kv).toBe("hit");
    expect(c.files()).toEqual(before);
  });

  test("by default a missing or damaged identity or record is a clean prefill, left as it is", () => {
    const c = userCache("ro-bad");
    const good = c.start(c.dir);
    const { memo, record } = c.kept();
    const flipped = (bytes: Buffer, at: number) => {
      const out = Buffer.from(bytes);
      out[at] ^= 0xff;
      return out;
    };
    const id = readFileSync(memo), kv = readFileSync(record);
    const cases: [string, string, Buffer | null, "off" | "miss"][] = [
      ["no identity", memo, null, "off"],
      ["empty identity", memo, Buffer.alloc(0), "off"],
      ["short identity", memo, id.subarray(0, id.length - 1), "off"],
      ["long identity", memo, Buffer.concat([id, Buffer.from([0])]), "off"],
      ["identity's magic", memo, flipped(id, 0), "off"],
      ["identity of another file", memo, flipped(id, 8), "off"],
      ["wrong identity", memo, flipped(id, id.length - 1), "miss"],
      ["no record", record, null, "miss"],
      ["short record", record, kv.subarray(0, kv.length >> 1), "miss"],
      ["record's key", record, flipped(kv, 8), "miss"],
      ["record's values", record, flipped(kv, 100), "miss"],
      ["record's digest", record, flipped(kv, kv.length - 1), "miss"],
    ];
    for (const [what, path, bytes, state] of cases) {
      if (bytes) writeFileSync(path, bytes);
      else rmSync(path);
      const before = c.files();
      const r = c.start(undefined);
      expect([what, r.stats.system_kv]).toEqual([what, state]);
      expect([what, r.stdout]).toEqual([what, good.stdout]);
      expect(c.files()).toEqual(before);
      writeFileSync(memo, id);
      writeFileSync(record, kv);
    }
    expect(c.start(undefined).stats.system_kv).toBe("hit");
    /* A named directory is still repaired. */
    writeFileSync(record, flipped(kv, 100));
    expect(c.start(c.dir).stats.system_kv).toBe("miss");
    expect(readFileSync(record).equals(kv)).toBe(true);
  });

  test("by default a changed model file does not use the old file's record", () => {
    const model = join(work.path, "ro-model.smoe");
    copyFileSync(small.model, model);
    const c = userCache("ro-changed", model);
    c.start(c.dir);
    expect(c.start(undefined).stats.system_kv).toBe("hit");
    const before = c.files();
    /* Same size and shapes, other weights, at the same path. */
    const other = writeFixture(join(work.path, "ro-other"), { seed: 99 });
    expect(statSync(other.model).size).toBe(statSync(model).size);
    copyFileSync(other.model, model);
    const changed = c.start(undefined);
    expect(changed.stats.system_kv).toBe("off");
    expect(changed.stdout).toBe(c.start("0").stdout);
    expect(c.files()).toEqual(before);
  });

  /* ttft_seconds is what the user waits for: the open, the system prompt (its
   * key included) and the first message up to its first token, which comes no
   * later than the first visible byte. The time the user takes to type is not
   * in it: counted, it would break the upper bound by the whole pause. */
  test("the chat's time to first token has the system prompt in it, not the user's typing", async () => {
    const cache = join(work.path, "kv-ttft");
    mkdirSync(cache, { recursive: true });
    const args = [...chatArgs(["--tokens", "4", "--context", "512"]), "--system", "ok ".repeat(120)];
    const rounding = 4e-6; /* each value is printed with 6 decimals */
    for (const [env, kv] of [["0", "off"], [cache, "miss"], [cache, "hit"]] as const) {
      const proc = Bun.spawn([BINARY, ...args], { stdin: "pipe", stdout: "pipe", stderr: "pipe", env: withEnv({ SMOLMOE_KV_CACHE: env }) });
      await Bun.sleep(300);
      proc.stdin.write("aa\n/sair\n");
      await proc.stdin.end();
      const [stdout, stderr] = await Promise.all([new Response(proc.stdout).text(), new Response(proc.stderr).text()]);
      expect(await proc.exited).toBe(0);
      const { stats } = chatResult(stdout, stderr);
      expect(stats.system_kv).toBe(kv);
      expect(stats.generated_tokens).toBeGreaterThan(0);
      expect(stats.system_seconds).toBeGreaterThanOrEqual(stats.key_seconds);
      const before = stats.load_seconds + stats.system_seconds;
      expect(stats.ttft_seconds).toBeGreaterThan(before - rounding);
      expect(stats.ttft_seconds).toBeLessThan(before + stats.first_visible_seconds + rounding);
    }
    /* Nothing answered: no first token. */
    expect(chatRun(args, "/sair\n").stats.ttft_seconds).toBe(0);
  });

  /* The model file's identity is hashed once and kept beside the records,
   * under the file's stamp: the next start reads it instead of the whole
   * file. A kept identity that is not this file's only costs the hit. */
  test("keeps the model file's identity, and a wrong one only misses", () => {
    const cache = join(work.path, "kv-id");
    mkdirSync(cache, { recursive: true });
    const args = chatArgs(["--tokens", "4", "--context", "128"]);
    const env = { SMOLMOE_KV_CACHE: cache };
    const first = chatRun(args, "aa\n/sair\n", env);
    const ids = readdirSync(cache).filter((name) => name.startsWith("id-") && !name.endsWith(".tmp"));
    expect(ids.length).toBe(1);
    const memo = join(cache, ids[0]!);
    const kept = readFileSync(memo);
    expect(kept.length).toBe(72);
    const second = chatRun(args, "aa\n/sair\n", env);
    expect(second.stats.system_kv).toBe("hit");
    expect(readFileSync(memo).equals(kept)).toBe(true);
    const wrong = Buffer.from(kept);
    wrong[wrong.length - 1] ^= 0xff;
    writeFileSync(memo, wrong);
    const third = chatRun(args, "aa\n/sair\n", env);
    expect(third.stats.system_kv).toBe("miss");
    expect(third.stdout).toBe(first.stdout);
  });

  /* A record carries the key it was made for: another prompt's record, filed
   * under this prompt's key (a copy, a rename), is not this prompt's KV. Before
   * the key went into the record, same-sized records were accepted. */
  test("refuses another prompt's system-prompt record filed under this prompt's key", () => {
    const cache = join(work.path, "kv-swap");
    mkdirSync(cache, { recursive: true });
    const env = { SMOLMOE_KV_CACHE: cache };
    const ok = chatArgs(["--tokens", "4", "--context", "128"]);
    const ko = [...ok, "--system", "ko"];
    const listed = () => readdirSync(cache).filter((name) => !name.endsWith(".tmp") && !name.startsWith("id-"));
    chatRun(ok, "aa\n/sair\n", env);
    const okFile = listed()[0]!;
    const fresh = chatRun(ko, "aa\n/sair\n", env);
    const koFile = listed().find((name) => name !== okFile)!;
    const okBytes = readFileSync(join(cache, okFile)), koBytes = readFileSync(join(cache, koFile));
    expect(okBytes.length).toBe(koBytes.length); /* same token count: the dimensions alone cannot tell them apart */
    writeFileSync(join(cache, koFile), okBytes);
    const swapped = chatRun(ko, "aa\n/sair\n", env);
    expect(swapped.stats.system_kv).toBe("miss");
    expect(swapped.stdout).toBe(fresh.stdout);
  });
});

describe("float16 KV cache", () => {
  test("uses half the memory and matches across threads, batches and kernels", () => {
    const f32 = runOk(args(small, ["--hash-logits"]));
    const wide = runOk(args(small, ["--hash-logits", "--kv-f16", "--threads", "4", "--batch", "16"]));
    const narrow = runOk(args(small, ["--hash-logits", "--kv-f16", "--threads", "1", "--batch", "1", "--scalar"]));
    const scalar = runOk(args(small, ["--hash-logits", "--kv-f16", "--threads", "2", "--batch", "7"]), SCALAR_BINARY);
    expect(wide.stats.kv_bytes * 2).toBe(f32.stats.kv_bytes);
    expect(wide.stats.logits_hash).not.toBe(f32.stats.logits_hash);
    expect(narrow.stats.logits_hash).toBe(wide.stats.logits_hash);
    expect(scalar.stats.logits_hash).toBe(wide.stats.logits_hash);
    expect(narrow.stdout.equals(wide.stdout)).toBe(true);
    expect(scalar.stdout.equals(wide.stdout)).toBe(true);
  });
});
