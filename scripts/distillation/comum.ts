/**
 * The small harness shared by the distillation tools (README.md here): how the
 * CLI is run, which files answered, and strict reading of JSONL. Nothing a
 * model writes is ever executed: the only programs started are the smolmoe
 * binary and, when a CPU is asked for on Linux, taskset, without a shell.
 */
import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync, rmSync, statSync } from "node:fs";
import { cpus, platform, release, totalmem } from "node:os";
import { dirname, join, resolve } from "node:path";

import { sha256File } from "../hf/hash";

export const ROOT = resolve(import.meta.dir, "..", "..");
export const BINARIO = join(ROOT, process.env.SMOLMOE_BUILD ?? "build", `smolmoe${process.platform === "win32" ? ".exe" : ""}`);
export const CONTEXTO = 2048; /* prompt and reply together */
const SEMENTE = 42; /* docs/DISTILLATION.md */
const LOTE = 32;
const TIMEOUT_MS = 30 * 60_000;

/** Every CLI option these tools pass; checked against --help before anything runs. */
export const FLAGS = [
  "--model", "--config", "--tokenizer", "--system", "--chat", "--interactive", "--prompt", "--no-tools", "--no-book",
  "--no-command-check", "--no-shell-escape", "--context", "--tokens", "--temperature", "--seed", "--threads", "--batch",
  "--stats", "--token-ids", "--tokenize-only", "--prefix-cache",
] as const;

export const shaTexto = (s: string | Uint8Array) => createHash("sha256").update(s).digest("hex");

/* ---- inputs --------------------------------------------------------------- */

export interface Modelo {
  readonly alias: string;
  readonly modelo: string;
  readonly config: string;
  readonly tokenizer: string;
}

/** ALIAS=DIR or ALIAS=FILE.smoe (a Q5 beside the Q8); config.ini and tokenizer.qbp are the ones in the same folder. */
export function lerModelo(arg: string): Modelo {
  const m = /^([A-Za-z0-9][A-Za-z0-9._-]*)=(.+)$/.exec(arg);
  if (!m) throw new Error(`--modelo espera ALIAS=PASTA ou ALIAS=ARQUIVO.smoe: ${arg}`);
  const caminho = resolve(m[2]!);
  if (!existsSync(caminho)) throw new Error(`modelo não encontrado: ${caminho}`);
  const modelo = statSync(caminho).isDirectory() ? join(caminho, "model.smoe") : caminho;
  const r = { alias: m[1]!, modelo, config: join(dirname(modelo), "config.ini"), tokenizer: join(dirname(modelo), "tokenizer.qbp") };
  for (const f of [r.modelo, r.config, r.tokenizer]) if (!existsSync(f)) throw new Error(`${r.alias}: falta ${f}`);
  return r;
}

export function lerModelos(args: readonly string[] | undefined): Modelo[] {
  if (!args?.length) throw new Error("passe ao menos um --modelo ALIAS=PASTA");
  const modelos = args.map(lerModelo);
  if (new Set(modelos.map((m) => m.alias)).size !== modelos.length) throw new Error("alias de modelo repetido");
  return modelos;
}

export const hashesDoModelo = (m: Modelo) => ({
  alias: m.alias, bytes: statSync(m.modelo).size,
  modelo_sha256: sha256File(m.modelo), config_sha256: sha256File(m.config), tokenizer_sha256: sha256File(m.tokenizer),
});

/** The system prompt every model gets: the file without its final newline. */
export function lerSistema(path: string | undefined): string {
  if (!path) throw new Error("passe --sistema ARQUIVO, o prompt de sistema comum a todos os modelos");
  const s = readFileSync(resolve(path), "utf8").replace(/\r?\n$/, "");
  if (!s.trim() || s.includes("\0")) throw new Error(`${path}: prompt de sistema vazio ou com NUL`);
  return s;
}

/** One JSON object per line; blank lines are skipped, anything else is an error with its line number. */
export function lerJsonl(texto: string, nome: string): Record<string, unknown>[] {
  const objetos: Record<string, unknown>[] = [];
  texto.split(/\r?\n/).forEach((linha, i) => {
    if (!linha.trim()) return;
    let v: unknown;
    try {
      v = JSON.parse(linha);
    } catch {
      throw new Error(`${nome}:${i + 1}: JSON inválido`);
    }
    if (typeof v !== "object" || v === null || Array.isArray(v)) throw new Error(`${nome}:${i + 1}: esperado um objeto`);
    objetos.push(v as Record<string, unknown>);
  });
  return objetos;
}

export const paraJsonl = (xs: readonly unknown[]) => xs.map((x) => `${JSON.stringify(x)}\n`).join("");

export function inteiro(valor: string, nome: string, min: number, max: number): number {
  const n = /^\d+$/.test(valor) ? Number(valor) : Number.NaN;
  if (!(n >= min && n <= max)) throw new Error(`${nome} deve ser um inteiro de ${min} a ${max}`);
  return n;
}

export const maquina = () => ({
  cpu: cpus()[0]?.model.trim() ?? "unknown", cpus_logicas: cpus().length, memoria_bytes: totalmem(),
  so: `${platform()} ${release()}`, arquitetura: process.arch, bun: Bun.version,
});

/** Quantile p of xs with linear interpolation (0.5 is the median). */
export function quantil(xs: readonly number[], p: number): number {
  if (!xs.length) throw new Error("quantil de uma lista vazia");
  const s = [...xs].sort((a, b) => a - b), at = (s.length - 1) * p, i = Math.floor(at);
  return s[i]! + (s[Math.min(i + 1, s.length - 1)]! - s[i]!) * (at - i);
}

/* ---- running the CLI ------------------------------------------------------ */

/** What the CLI writes with --stats (src/main.c, print_stats); only the fields used here are named. */
export interface Stats {
  readonly version: string;
  readonly backend: string;
  readonly threads: number;
  readonly prompt_tokens: number;
  readonly generated_tokens: number;
  readonly rss_peak_bytes: number;
  readonly prefill_seconds: number;
  readonly decode_seconds: number;
  readonly ttft_seconds: number;
  readonly prefill_tokens_per_second: number;
  readonly decode_tokens_per_second: number;
  readonly system_kv?: string;
  readonly prefix_cache?: string;
}

export interface Opcoes {
  readonly entrada?: string;
  readonly cpu?: number;
}

export interface Execucao {
  readonly stdout: Buffer;
  readonly wall_s: number;
  readonly primeiro_byte_s: number | null; /* from the start of the process to the first byte of the reply */
  readonly cpus_permitidas: readonly string[] | null; /* one per thread, read while the reply is written; null: not read */
}

/** Cpus_allowed_list of every thread of a live Linux process; null when it cannot be read. */
function cpusPermitidas(pid: number): string[] | null {
  try {
    return readdirSync(`/proc/${pid}/task`).map((t) =>
      /^Cpus_allowed_list:\s*(\S+)$/m.exec(readFileSync(`/proc/${pid}/task/${t}/status`, "utf8"))?.[1] ?? "?");
  } catch {
    return null;
  }
}

/** True only when every thread was seen restricted to exactly the CPU asked for. */
export const afinidadeVerificada = (permitidas: readonly string[] | null, cpu: number | undefined): boolean =>
  cpu !== undefined && !!permitidas?.length && permitidas.every((c) => c === String(cpu));

async function rodar(binario: string, args: readonly string[], o: Opcoes = {}): Promise<Execucao> {
  /* The caches and role of the user's own chat stay out of the measurements. */
  const env: Record<string, string | undefined> = { ...process.env, SMOLMOE_KV_CACHE: "0" };
  delete env.SMOLMOE_ENV;
  const argv = [...(o.cpu === undefined ? [] : ["taskset", "-c", String(o.cpu)]), binario, ...args];
  const t0 = performance.now();
  const p = Bun.spawn(argv, {
    stdin: o.entrada === undefined ? "ignore" : new TextEncoder().encode(o.entrada),
    stdout: "pipe", stderr: "pipe", env, timeout: TIMEOUT_MS,
  });
  const stderr = new Response(p.stderr).text();
  const partes: Uint8Array[] = [];
  let primeiro: number | null = null, permitidas: string[] | null = null;
  for await (const parte of p.stdout) {
    if (primeiro === null) {
      primeiro = (performance.now() - t0) / 1000;
      /* taskset has already become smolmoe here (same pid): the reply is coming out. */
      if (o.cpu !== undefined) permitidas = cpusPermitidas(p.pid);
    }
    partes.push(parte);
  }
  const codigo = await p.exited, wall_s = (performance.now() - t0) / 1000;
  if (codigo !== 0) throw new Error(`smolmoe saiu com ${codigo}: ${(await stderr).trim().slice(-400)}`);
  return { stdout: Buffer.concat(partes), wall_s, primeiro_byte_s: primeiro, cpus_permitidas: permitidas };
}

/** Refuses a binary whose --help lacks an option used here. */
export async function conferirFlags(binario: string): Promise<void> {
  if (!existsSync(binario)) throw new Error(`binário não encontrado: ${binario} (make)`);
  const ajuda = new Set((await rodar(binario, ["--help"])).stdout.toString().match(/--[a-z][a-z0-9-]*/g) ?? []);
  const faltam = FLAGS.filter((f) => !ajuda.has(f));
  if (faltam.length) throw new Error(`${binario} não tem ${faltam.join(", ")}`);
}

/** No tools, no command book, no shell and no lookup of commands: passed with --chat and --interactive alike. */
const DESLIGADOS = ["--no-tools", "--no-book", "--no-command-check", "--no-shell-escape"] as const;

/** Generation settings common to every model: greedy, one thread, the protocol's seed. */
export const argsComuns = (m: Modelo, sistema: string, tokens: number): string[] => [
  "--model", m.modelo, "--config", m.config, "--tokenizer", m.tokenizer, "--system", sistema, ...DESLIGADOS,
  "--context", String(CONTEXTO), "--tokens", String(tokens), "--temperature", "0", "--seed", String(SEMENTE), "--threads", "1",
  "--batch", String(LOTE),
];

/** Runs one generation and returns it with the CLI's own statistics. `tmp` is a directory of the caller. */
export async function gerar(binario: string, args: readonly string[], tmp: string, o: Opcoes = {}):
    Promise<Execucao & { readonly stats: Stats }> {
  const arquivo = join(tmp, "stats.json");
  rmSync(arquivo, { force: true });
  const r = await rodar(binario, [...args, "--stats", arquivo], o);
  const stats = JSON.parse(readFileSync(arquivo, "utf8")) as Stats;
  if (stats.threads !== 1) throw new Error(`o binário usou ${stats.threads} threads, não 1`);
  return { ...r, stats };
}

export interface PromptContado {
  readonly tokens: number;
  readonly ids_sha256: string; /* of the token ids of the whole rendered prompt, system included */
}

/** The rendered chat prompt, counted by the CLI's tokenizer; needs no weights. */
export async function contarPrompt(binario: string, m: Modelo, sistema: string, texto: string, tmp: string): Promise<PromptContado> {
  const arquivo = join(tmp, "ids.txt");
  rmSync(arquivo, { force: true });
  await rodar(binario, ["--tokenize-only", "--chat", ...DESLIGADOS, "--config", m.config, "--tokenizer", m.tokenizer,
    "--context", String(CONTEXTO), "--system", sistema, "--prompt", texto, "--token-ids", arquivo]);
  const ids = readFileSync(arquivo, "utf8");
  return { tokens: ids.split("\n").filter(Boolean).length, ids_sha256: shaTexto(ids) };
}

/** Runs a command-line main, with errors on one line and exit code 1. */
export async function principal(nome: string, main: (argv: readonly string[]) => Promise<void>): Promise<void> {
  try {
    await main(Bun.argv.slice(2));
  } catch (e) {
    console.error(`${nome}: ${e instanceof Error ? e.message : String(e)}`);
    process.exit(1);
  }
}
