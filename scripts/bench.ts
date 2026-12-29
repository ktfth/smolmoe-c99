#!/usr/bin/env bun
/**
 * Performance pipeline: runs fixed scenarios several times with --profile,
 * reports medians (throughput, latency, memory, time per forward phase), saves
 * the report and compares it with a baseline. Exits 1 when a key metric
 * regresses beyond the threshold.
 *
 * On a laptop, heat shifts the numbers between sessions; to judge a change,
 * use --ab with the previous build: both binaries run alternately in the same
 * session and the old one is the base.
 *
 * usage: bun scripts/bench.ts [--model-dir DIR] [--binary PATH] [--runs N] [--threads N] [--batch N]
 *                             [--context N] [--tokens N] [--seed N] [--scenario NAME] [--no-profile]
 *                             [--json] [--csv FILE] [--save FILE] [--compare FILE | --ab OLD_BINARY]
 */
import { existsSync, mkdtempSync, readFileSync, readdirSync, rmSync, statSync, writeFileSync } from "node:fs";
import { arch, cpus, platform, release, tmpdir, totalmem } from "node:os";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

const ROOT = resolve(import.meta.dir, "..");
const EXE = process.platform === "win32" ? ".exe" : "";
const CHAT_PROMPT =
  "Explique em um parágrafo como funciona a fotossíntese, citando a luz, a água, o gás carbônico e a glicose, " +
  "e por que ela é importante para a vida na Terra.";
const CHAT_NOW = "2026-11-06T10:30"; /* a fixed clock, so the tools' date does not change the text */
const LONG_PROMPT_BYTES = 1400; /* about 390 Qwen tokens of tests/goldens/eval-pt.txt */

export interface RunStats {
  readonly backend: string;
  readonly threads: number;
  readonly batch: number;
  readonly prompt_tokens: number;
  readonly generated_tokens: number;
  readonly ttft_seconds: number;
  readonly prefill_tokens_per_second: number;
  readonly decode_tokens_per_second: number;
  readonly rss_peak_bytes: number;
  readonly output_hash: string; /* of the generated text, added by the runner */
  readonly profile?: Readonly<Record<string, number>>;
  /* The parts of the time (builds before the bench's phase 2 lack them; the chat ones only in -i). */
  readonly load_seconds?: number;
  readonly open_seconds?: number;
  readonly verify_seconds?: number;
  readonly init_seconds?: number;
  readonly key_seconds?: number;
  readonly system_seconds?: number;
  readonly replay_seconds?: number;
  readonly first_visible_seconds?: number;
  readonly decode_seconds?: number;
  readonly prefill_seconds?: number;
  readonly processed_tokens?: number;
  readonly tracked_peak_bytes?: number;
  readonly mapped_bytes?: number;
  readonly mapped_file_bytes?: number;
  readonly memory_budget_bytes?: number;
  readonly kv_bytes?: number;
  readonly io_read_bytes?: number | null;
  readonly minor_faults?: number | null;
  readonly major_faults?: number | null;
  readonly page_faults?: number | null;
  readonly layer_seconds?: readonly number[];
  readonly token_intervals_seconds?: readonly number[];
  readonly system_kv?: "off" | "hit" | "miss";
  readonly wall_seconds?: number;
}

/* What the owner feels, in seconds, in the order it happens: opening the file, checking it, setting up the model,
 * the system prompt's cache key, the system prompt (prefilled or loaded), the history replayed after a full
 * context, the first byte on screen after the question, and writing the answer. */
const PARTS = ["open", "verify", "init", "key", "system", "replay", "first_visible", "decode"] as const;
type Part = (typeof PARTS)[number];
const PART_NAMES: Readonly<Record<Part, string>> = {
  open: "abertura", verify: "verificação", init: "preparo", key: "chave do cache", system: "prompt de sistema",
  replay: "replay", first_visible: "1º byte visível", decode: "escrita",
};
/* The parts compared with the base: all are times, so lower is better. */
const KEY_PARTS: readonly Part[] = ["open", "verify", "key", "system", "first_visible"];

export interface ScenarioReport {
  readonly prompt_tokens: number;
  readonly generated_tokens: number;
  readonly prefill_tokens_per_second: number | null;
  readonly decode_tokens_per_second: number;
  readonly ttft_seconds: number;
  readonly rss_mib: number;
  /* Median seconds per forward phase over the whole run (prefill + decode). */
  readonly phases: Readonly<Record<string, number>>;
  /* Median seconds of each part of the time (PARTS) the runs report. */
  readonly parts?: Readonly<Partial<Record<Part, number>>>;
  readonly distribution?: Readonly<Record<string, Distribution>>;
  readonly cache_hits?: number;
  readonly cache_attempts?: number;
  readonly output_hash?: string;
}

interface Distribution {
  readonly n: number;
  readonly p50: number;
  readonly p95: number;
  readonly mad: number;
  readonly median_ci95?: readonly [number, number];
}

export interface BenchReport {
  readonly date: string;
  readonly commit: string;
  readonly machine: { readonly cpu: string; readonly logical_cores: number; readonly os: string;
    readonly arch?: string; readonly ram_bytes?: number };
  readonly backend: string;
  readonly threads: number;
  readonly batch: number;
  readonly runs: number;
  readonly setup?: { readonly context: number; readonly seed: number; readonly reply_tokens: number;
    readonly binary_bytes: number; readonly weights_bytes: number; readonly compiler?: string;
    readonly build_flags?: string; readonly profiler: boolean; readonly os_page_cache: "unknown" };
  readonly samples?: Readonly<Record<string, readonly RunStats[]>>;
  readonly scenarios: Readonly<Record<string, ScenarioReport>>;
}

export type Verdict = "melhor" | "pior" | "igual";

export interface Delta {
  readonly scenario: string;
  readonly metric: string;
  readonly base: number;
  readonly now: number;
  readonly percent: number; /* positive = better */
  readonly verdict: Verdict;
}

/* Key metrics and whether a higher value is better. */
const KEY_METRICS: readonly (readonly [keyof ScenarioReport, boolean])[] = [
  ["prefill_tokens_per_second", true],
  ["decode_tokens_per_second", true],
  ["ttft_seconds", false],
  ["rss_mib", false],
];

export function median(xs: readonly number[]): number {
  if (!xs.length) throw new Error("median of an empty list");
  const s = [...xs].sort((a, b) => a - b);
  const mid = Math.floor(s.length / 2);
  return s.length % 2 ? s[mid] : (s[mid - 1] + s[mid]) / 2;
}

function distribution(xs: readonly number[], independentRuns = true): Distribution {
  const sorted = [...xs].sort((a, b) => a - b);
  const p50 = median(sorted);
  // Two-sided exact binomial interval for the median under independent draws.
  let edge = 0, mass = 2 ** -sorted.length, tail = mass;
  while (independentRuns && tail <= 0.025 && edge + 1 < sorted.length / 2) {
    ++edge;
    mass *= (sorted.length - edge + 1) / edge;
    tail += mass;
  }
  const bounds = edge ? { median_ci95: [sorted[edge - 1]!, sorted[sorted.length - edge]!] as const } : {};
  return { n: sorted.length, p50, p95: sorted[Math.ceil(sorted.length * 0.95) - 1]!,
    mad: median(sorted.map((x) => Math.abs(x - p50))), ...bounds };
}

const MEASURED = ["wall_seconds", "ttft_seconds", "first_visible_seconds", "load_seconds", "open_seconds",
  "verify_seconds", "init_seconds", "prefill_seconds", "prefill_tokens_per_second", "decode_seconds",
  "decode_tokens_per_second", "rss_peak_bytes", "tracked_peak_bytes", "mapped_bytes", "mapped_file_bytes", "memory_budget_bytes", "kv_bytes",
  "io_read_bytes", "minor_faults", "major_faults", "page_faults"] as const;

function decodeMsPerStep(r: RunStats): number | undefined {
  if (r.processed_tokens === undefined || r.decode_seconds === undefined) return undefined;
  const steps = r.processed_tokens - r.prompt_tokens;
  return steps > 0 ? r.decode_seconds * 1000 / steps : undefined;
}

export function summarize(runs: readonly RunStats[]): ScenarioReport {
  if (!runs.length) throw new Error("no runs to summarize");
  const hashes = new Set(runs.map((r) => r.output_hash));
  if (hashes.size > 1) throw new Error("runs of the same scenario produced different text");
  const cacheHits = runs.filter((r) => r.system_kv === "hit").length;
  const names = Object.keys(runs[0].profile ?? {});
  const measurements = new Map<string, Distribution>();
  for (const metric of [...MEASURED, "decode_ms_per_step"] as const) {
    const xs = runs.map((r) => {
      if (metric === "decode_ms_per_step") return decodeMsPerStep(r);
      if (metric === "prefill_tokens_per_second" && r.system_kv === "hit") return undefined;
      return r[metric];
    })
      .filter((x): x is number => typeof x === "number" && Number.isFinite(x));
    if (xs.length) measurements.set(metric, distribution(xs));
  }
  for (const phase of names) {
    const xs = runs.flatMap((r) => r.profile?.[phase] === undefined ? [] : [r.profile[phase]]);
    if (xs.length) measurements.set(`phase.${phase}`, distribution(xs));
  }
  for (let layer = 0; layer < (runs[0].layer_seconds?.length ?? 0); ++layer) {
    const xs = runs.flatMap((r) => r.layer_seconds?.[layer] === undefined ? [] : [r.layer_seconds[layer]!]);
    if (xs.length) measurements.set(`layer.${layer}`, distribution(xs));
  }
  const intervals = runs.flatMap((r) => r.token_intervals_seconds?.map((seconds) => seconds * 1000) ?? []);
  if (intervals.length) measurements.set("token_interval_ms", distribution(intervals, false));
  return {
    prompt_tokens: runs[0].prompt_tokens,
    generated_tokens: median(runs.map((r) => r.generated_tokens)),
    prefill_tokens_per_second: measurements.get("prefill_tokens_per_second")?.p50 ?? null,
    decode_tokens_per_second: median(runs.map((r) => r.decode_tokens_per_second)),
    ttft_seconds: median(runs.map((r) => r.ttft_seconds)),
    rss_mib: Math.max(...runs.map((r) => r.rss_peak_bytes)) / 1048576,
    phases: Object.fromEntries(names.map((n) => [n, median(runs.map((r) => r.profile?.[n] ?? 0))])),
    parts: partsOf(runs),
    distribution: Object.fromEntries(measurements),
    cache_hits: cacheHits,
    cache_attempts: runs.filter((r) => r.system_kv === "hit" || r.system_kv === "miss").length,
    output_hash: runs[0].output_hash,
  };
}

function partsOf(runs: readonly RunStats[]): Partial<Record<Part, number>> {
  const parts: Partial<Record<Part, number>> = {};
  for (const p of PARTS) {
    const xs = runs.map((r) => r[`${p}_seconds` as keyof RunStats]).filter((x): x is number => typeof x === "number");
    if (xs.length === runs.length && xs.some((x) => x > 0)) parts[p] = median(xs);
  }
  return parts;
}

/* Percent change where positive means better; within ±threshold is "igual".
 * A metric the base has but the new report lacks (a missing scenario, or a
 * value that dropped to 0) is "pior". */
/** Parts that differ by less than this are equal: opening a file in 10 or 17 ms is the machine's noise. */
export const PART_NOISE_SECONDS = 0.02;

export function compare(base: BenchReport, now: BenchReport, thresholdPercent: number): Delta[] {
  if (!Number.isFinite(thresholdPercent) || thresholdPercent < 0) throw new Error("threshold must be a percentage >= 0");
  const deltas: Delta[] = [];
  for (const [scenario, b] of Object.entries(base.scenarios)) {
    const n = now.scenarios[scenario];
    for (const [metric, higherIsBetter] of KEY_METRICS) {
      if (metric === "prefill_tokens_per_second" && (b.cache_hits || n?.cache_hits)) continue;
      const bv = b[metric] as number, nv = (n?.[metric] as number | undefined) ?? 0;
      if (!(bv > 0)) continue; /* e.g. no decode in a prefill-only scenario */
      if (!(nv > 0)) {
        deltas.push({ scenario, metric, base: bv, now: nv, percent: -100, verdict: "pior" });
        continue;
      }
      const raw = ((nv - bv) / bv) * 100;
      const percent = higherIsBetter ? raw : -raw;
      const verdict: Verdict = percent > thresholdPercent ? "melhor" : percent < -thresholdPercent ? "pior" : "igual";
      deltas.push({ scenario, metric, base: bv, now: nv, percent, verdict });
    }
    for (const part of KEY_PARTS) {
      const bv = b.parts?.[part] ?? 0, nv = n?.parts?.[part] ?? 0;
      if (!(bv > 0)) continue;
      if (!(nv > 0)) {
        deltas.push({ scenario, metric: part, base: bv, now: nv, percent: -100, verdict: "pior" });
        continue;
      }
      const percent = -((nv - bv) / bv) * 100;
      const verdict: Verdict = Math.abs(nv - bv) < PART_NOISE_SECONDS ? "igual" : percent > thresholdPercent ? "melhor" : percent < -thresholdPercent ? "pior" : "igual";
      deltas.push({ scenario, metric: part, base: bv, now: nv, percent, verdict });
    }
  }
  return deltas;
}

function tokenizerIn(dir: string): string {
  const name = readdirSync(dir).find((f) => /^tokenizer\.(qbp|spb|bpe)$/.test(f));
  if (!name) throw new Error(`no tokenizer in ${dir}`);
  return join(dir, name);
}

/* A scenario: the arguments, and for the chat the typed lines and the system prompt cache's state. */
export interface Scenario {
  readonly args: readonly string[];
  readonly input?: string;
  /* "fria": an empty cache directory each run (the key and the prefill are paid); "quente": one directory the
   * warm-up fills, so the system prompt is loaded. */
  readonly cache?: "fria" | "quente";
}

function runOnce(binary: string, s: Scenario, extra: readonly string[], warm: string): RunStats {
  const cold = s.cache === "fria" ? mkdtempSync(join(tmpdir(), "smolmoe-bench-")) : undefined;
  const env: Record<string, string> = { ...(process.env as Record<string, string>), SMOLMOE_ENV: "dev", SMOLMOE_MANUAIS: "",
    SMOLMOE_KV_CACHE: cold ?? (s.cache === "quente" ? warm : "0") };
  try {
    return runWith(binary, [...s.args, ...extra], s.input, env);
  } finally {
    if (cold) rmSync(cold, { recursive: true, force: true });
  }
}

function runWith(binary: string, args: readonly string[], input: string | undefined, env: Record<string, string>): RunStats {
  const start = performance.now();
  const proc = Bun.spawnSync([binary, ...args], { stdout: "pipe", stderr: "pipe", env,
    stdin: input === undefined ? "ignore" : new TextEncoder().encode(input) });
  const wall_seconds = (performance.now() - start) / 1000;
  const stderr = proc.stderr.toString();
  if (proc.exitCode !== 0) throw new Error(`benchmark run failed: ${stderr}`);
  /* The statistics are the last thing on stderr; in the chat, the "[dev] > " prompt shares their line. */
  const at = stderr.lastIndexOf('{"version"');
  if (at < 0) throw new Error(`no statistics in the run's output: ${stderr.slice(-400)}`);
  const stats = JSON.parse(stderr.slice(at).trim()) as Omit<RunStats, "output_hash">;
  return { ...stats, wall_seconds, output_hash: Bun.hash(proc.stdout).toString(16) };
}

/* Runs every scenario `runs` times per binary, alternating binaries (and their
 * order on each round) so slow drifts such as heat hit all of them alike. */
function measure(binaries: readonly string[], scenarios: Readonly<Record<string, Scenario>>, runs: number, profile: boolean):
    Record<string, RunStats[]>[] {
  const extra = binaries.map((b) => (profile && supportsProfile(b) ? ["--profile"] : []));
  const results = binaries.map(() => Object.fromEntries(Object.keys(scenarios).map((s) => [s, [] as RunStats[]])));
  /* One warm cache directory per binary: a build that changes the key must not load the other's copy. */
  const warm = binaries.map(() => mkdtempSync(join(tmpdir(), "smolmoe-bench-quente-")));
  try {
    binaries.forEach((b, i) => { /* warm the page cache, and the warm system prompt cache */
      for (const s of Object.values(scenarios)) if (s.cache !== "fria") runOnce(b, s, extra[i], warm[i]);
    });
    for (let round = 0; round < runs; ++round)
      for (const [name, s] of Object.entries(scenarios))
        for (let k = 0; k < binaries.length; ++k) {
          const b = round % 2 ? binaries.length - 1 - k : k;
          results[b][name].push(runOnce(binaries[b], s, extra[b], warm[b]));
        }
  } finally {
    for (const w of warm) rmSync(w, { recursive: true, force: true });
  }
  return results;
}

function csvValue(value: string | number | null | undefined): string {
  if (value === null || value === undefined) return "";
  const text = String(value);
  return /[,"\r\n]/.test(text) ? `"${text.replaceAll('"', '""')}"` : text;
}

export function benchCsv(reports: readonly BenchReport[]): string {
  const samples = reports.flatMap((r) => Object.values(r.samples ?? {}).flat());
  const phaseNames = [...new Set(samples.flatMap((r) => Object.keys(r.profile ?? {})))].sort();
  const layerCount = samples.reduce((count, r) => Math.max(count, r.layer_seconds?.length ?? 0), 0);
  const layers = Array.from({ length: layerCount }, (_, i) => i);
  const fields = ["scenario", "binary", "run", "backend", "output_hash", "system_kv", "prompt_tokens", "generated_tokens",
    ...MEASURED, "decode_ms_per_step", ...phaseNames.map((name) => `phase.${name}`), ...layers.map((i) => `layer.${i}`)];
  const lines = [fields.join(",")];
  for (const report of reports) {
    for (const [name, samples] of Object.entries(report.samples ?? {})) {
      samples.forEach((r, i) => lines.push([
        name, report.commit, i + 1, r.backend, r.output_hash, r.system_kv, r.prompt_tokens, r.generated_tokens,
        ...MEASURED.map((metric) => metric === "prefill_tokens_per_second" && r.system_kv === "hit" ? null : r[metric]),
        decodeMsPerStep(r),
        ...phaseNames.map((phase) => r.profile?.[phase]), ...layers.map((layer) => r.layer_seconds?.[layer]),
      ].map(csvValue).join(",")));
    }
  }
  return lines.join("\n") + "\n";
}

/* The first LONG_PROMPT_BYTES of the Portuguese eval text, cut at a line end. */
function longPrompt(): string {
  const text = readFileSync(join(ROOT, "tests", "goldens", "eval-pt.txt"), "utf8");
  const cut = text.lastIndexOf("\n", LONG_PROMPT_BYTES);
  return text.slice(0, cut > 0 ? cut : LONG_PROMPT_BYTES);
}

function gitCommit(): string {
  try {
    const p = Bun.spawnSync(["git", "rev-parse", "--short", "HEAD"], { cwd: ROOT, stdout: "pipe", stderr: "ignore" });
    const dirty = Bun.spawnSync(["git", "status", "--porcelain", "--untracked-files=no"], { cwd: ROOT, stdout: "pipe" });
    const sha = p.exitCode === 0 ? p.stdout.toString().trim() : "unknown";
    return dirty.stdout.toString().trim() ? `${sha}+dirty` : sha;
  } catch {
    return "unknown"; /* git not installed */
  }
}

/* Builds older than the profiler reject --profile; they are measured without it. */
function supportsProfile(binary: string): boolean {
  const help = Bun.spawnSync([binary, "--help"], { stdout: "pipe", stderr: "ignore" });
  return help.stdout.toString().includes("--profile");
}

function printReport(r: BenchReport): void {
  console.log(`${r.machine.cpu} · ${r.backend} · ${r.threads} threads · lote ${r.batch} · ${r.runs} rodadas · ${r.commit}`);
  for (const [name, s] of Object.entries(r.scenarios)) {
    const total = Object.values(s.phases).reduce((a, b) => a + b, 0);
    console.log(`\n${name}: ${s.prompt_tokens} tokens de entrada, ${s.generated_tokens} gerados`);
    const prefill = s.prefill_tokens_per_second === null ? "— (cache)" : `${s.prefill_tokens_per_second.toFixed(1)} tok/s`;
    console.log(`  leitura ${prefill} · escrita ${s.decode_tokens_per_second.toFixed(1)} tok/s` +
      ` · 1º token ${s.ttft_seconds.toFixed(2)} s · RSS ${s.rss_mib.toFixed(0)} MiB`);
    const parts = Object.entries(s.parts ?? {});
    if (parts.length)
      console.log("  tempos: " + parts.map(([p, sec]) => `${PART_NAMES[p as Part]} ${sec.toFixed(2)} s`).join(" · "));
    for (const [phase, sec] of Object.entries(s.phases).sort((a, b) => b[1] - a[1]))
      if (total > 0 && sec / total >= 0.005)
        console.log(`  ${phase.padEnd(11)} ${(sec * 1000).toFixed(0).padStart(6)} ms ${((100 * sec) / total).toFixed(1).padStart(5)}%`);
  }
}

function printDeltas(deltas: readonly Delta[]): void {
  console.log("\ncomparação com a base (positivo = melhor):");
  for (const d of deltas)
    console.log(`  ${d.scenario.padEnd(7)} ${d.metric.padEnd(26)} ${d.base.toFixed(2).padStart(9)} → ${d.now.toFixed(2).padStart(9)}` +
      `  ${(d.percent >= 0 ? "+" : "") + d.percent.toFixed(1)}%  ${d.verdict}`);
}

function main(): void {
  const { values } = parseArgs({
    args: Bun.argv.slice(2),
    options: {
      "model-dir": { type: "string", default: join(ROOT, "models", "qwen2.5-0.5b-instruct") },
      binary: { type: "string", default: join(ROOT, "build", `smolmoe${EXE}`) },
      runs: { type: "string", default: "5" },
      threads: { type: "string" },
      batch: { type: "string" },
      context: { type: "string", default: "1024" },
      tokens: { type: "string", default: "64" },
      seed: { type: "string", default: "1" },
      scenario: { type: "string", multiple: true },
      "no-profile": { type: "boolean" },
      json: { type: "boolean" },
      csv: { type: "string" },
      compiler: { type: "string" },
      "build-flags": { type: "string" },
      save: { type: "string" },
      compare: { type: "string" },
      ab: { type: "string" },
      threshold: { type: "string", default: "5" },
    },
  });
  const dir = resolve(values["model-dir"]!);
  if (!existsSync(join(dir, "model.smoe"))) {
    console.error(`model not found in ${dir} (bun scripts/fetch-models.ts; see docs/MODELS.md)`);
    process.exit(2);
  }
  const runs = positiveInt(values.runs!, "runs", 1000);
  const context = positiveInt(values.context!, "context");
  const reply_tokens = positiveInt(values.tokens!, "tokens");
  const seed = positiveInt(values.seed!, "seed", 0xFFFFFFFF);
  const profile = !values["no-profile"];
  const tokenizer = tokenizerIn(dir);
  const chat = tokenizer.endsWith(".qbp");
  const weights = join(dir, "model.smoe");
  const common = ["--model", weights, "--config", join(dir, "config.ini"), "--tokenizer", tokenizer,
    "--context", String(context), "--seed", String(seed),
    ...(values.threads ? ["--threads", values.threads] : []), ...(values.batch ? ["--batch", values.batch] : [])];
  const scenarios: Record<string, Scenario> = {
    /* Reading a long prompt: what the chat pays at startup and for tool results. */
    leitura: { args: [...common, "--prompt", longPrompt(), "--tokens", "1"] },
    /* A short chat question and a 64-token answer: time to first token and writing speed. */
    chat: { args: [...common, "--prompt", chat ? CHAT_PROMPT : "Once upon a time, there was a little robot",
      "--tokens", String(reply_tokens), ...(chat ? ["--chat"] : [])] },
  };
  if (chat) {
    /* The chat as the owner uses it (-i, tools on): with the system prompt's cache missing, then hitting. */
    const conversa = [...common, "-i", "--now", CHAT_NOW, "--tokens", String(reply_tokens), "--no-book"];
    scenarios["conversa-fria"] = { args: conversa, input: `${CHAT_PROMPT}\n/sair\n`, cache: "fria" };
    scenarios.conversa = { args: conversa, input: `${CHAT_PROMPT}\n/sair\n`, cache: "quente" };
  }
  const selected = values.scenario ? Object.fromEntries(values.scenario.map((name) => {
    if (!Object.hasOwn(scenarios, name)) throw new Error(`unknown scenario: ${name}`);
    return [name, scenarios[name]!];
  })) : scenarios;
  if (values.compare && values.ab) throw new Error("use either --compare or --ab");
  const threshold = Number(values.threshold);
  if (!Number.isFinite(threshold) || threshold < 0) throw new Error("--threshold must be a percentage >= 0");
  const binaries = [resolve(values.binary!), ...(values.ab ? [resolve(values.ab)] : [])];
  const machine = { cpu: cpus()[0]?.model.trim() ?? "unknown", logical_cores: cpus().length,
    os: `${platform()} ${release()}`, arch: arch(), ram_bytes: totalmem() };
  const reports = measure(binaries, selected, runs, profile).map((results, i): BenchReport => {
    const first = Object.values(results)[0]![0]!;
    return {
      date: new Date().toISOString(),
      commit: i === 0 ? gitCommit() : `base: ${binaries[i]}`,
      machine,
      backend: first.backend,
      threads: first.threads,
      batch: first.batch,
      runs,
      setup: { context, seed, reply_tokens, binary_bytes: statSync(binaries[i]!).size,
        weights_bytes: statSync(weights).size, profiler: first.profile !== undefined, os_page_cache: "unknown",
        compiler: i === 0 ? values.compiler : undefined, build_flags: i === 0 ? values["build-flags"] : undefined },
      samples: results,
      scenarios: Object.fromEntries(Object.entries(results).map(([name, rs]) => [name, summarize(rs)])),
    };
  });
  const report = reports[0];
  if (values.save) writeFileSync(values.save, JSON.stringify(report, null, 2) + "\n");
  if (values.csv) writeFileSync(values.csv, benchCsv(reports));
  let base: BenchReport | undefined = reports[1];
  if (values.compare) {
    base = JSON.parse(readFileSync(values.compare, "utf8")) as BenchReport;
    if (base.machine.cpu !== report.machine.cpu)
      console.warn(`\naviso: a base foi medida em outra máquina (${base.machine.cpu})`);
  }
  const deltas = base ? compare(base, report, threshold) : undefined;
  if (values.json) console.log(JSON.stringify(base ? { current: report, base, deltas } : report, null, 2));
  else {
    printReport(report);
    if (deltas) printDeltas(deltas);
  }
  if (deltas?.some((d) => d.verdict === "pior")) process.exit(1);
}

function positiveInt(value: string, flag: string, max = 0xFFFFFFFF): number {
  const n = Number(value);
  if (!/^\d+$/.test(value) || !Number.isSafeInteger(n) || n < 1 || n > max)
    throw new Error(`--${flag} must be an integer between 1 and ${max}`);
  return n;
}

if (import.meta.main) main();
