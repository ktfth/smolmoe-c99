#!/usr/bin/env bun
/**
 * Do the manuals (--manuais) make the model's commands right more often? Paired, on a set written by someone who
 * had not read the manuals file, its search or this script (tests/evals/manuais/perguntas.json, the format of
 * tests/evals/livro-2: id, shell, alvo, pergunta, obrigatorios, proibidos):
 *   A   the question alone (no command book, no manuals);
 *   M   the question with --manuais: the binary puts the manual it finds before it (src/manual.c);
 *   L   the question with the command book only (--book), the arm the book was measured with;
 *   LM  both, as the chat would run with the manuals on.
 *
 * Grading, run order and the decision are in scripts/manuais/avaliacao.ts. The arms of one question run one after
 * another, in balanced orders dealt by the hash of the question's id; the time is the wall clock of each run. Every
 * answer records the hashes of the set, the binary, the manuals, the model, its config and tokenizer; gerar refuses
 * to add to answers of another origin, and resumo refuses arms that are incomplete, mixed or from another set.
 *
 * The rule to turn the manuals on by default, both at once: M against A, or LM against L, fixes more than it breaks
 * with p < 0.05 (one-sided paired sign test), and the median time per answer is at most twice the other arm's.
 * LM against A is shown for information only: it would count the book's gain as the manuals'.
 *
 *   bun scripts/manuais/eval.ts gerar --bracos A,M,L,LM --modelo models/dolphin3.0-llama3.2-1b   # heavy
 *   bun scripts/manuais/eval.ts resumo --modelo models/dolphin3.0-llama3.2-1b
 * gerar appends and skips what is already done, so a stopped run goes on where it was.
 */
import { createHash } from "node:crypto";
import { appendFileSync, closeSync, existsSync, mkdirSync, openSync, readFileSync, readSync } from "node:fs";
import { basename, join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { wilson } from "../eval/estatistica";
import {
  argumentos, auditarOrdem, AVALIADOR, avisos, type Braco, BRACOS, certa, type Comparacao, comparar, decidir,
  decidirJanela, DECIDEM, EXPOSTAS, INFORMAM, mediana, type Origem, ordens, type Pergunta, PLANO, type Resposta,
  validarBraco,
} from "./avaliacao";

export { argumentos, avisos, certa, comparar, decidir, ordens };
export type { Braco, Pergunta, Resposta };

const ROOT = resolve(import.meta.dir, "..", "..");
const EXE = process.platform === "win32" ? ".exe" : "";

const parse = () => parseArgs({
  args: process.argv.slice(2),
  allowPositionals: true,
  options: {
    bracos: { type: "string", default: "A,M" },
    modelo: { type: "string" },
    conjunto: { type: "string", default: join(ROOT, "tests", "evals", "manuais", "perguntas.json") },
    manuais: { type: "string", default: join(ROOT, "manuais", "tldr.smman") },
    binario: { type: "string", default: join(ROOT, "build", `smolmoe${EXE}`) },
    tokens: { type: "string", default: "200" },
    saida: { type: "string", default: join(ROOT, "build", "manuais-eval") },
  },
});
let values: ReturnType<typeof parse>["values"]; /* main() parses, so the tests can import without a command line */

/* sha256 of a file read in blocks: a model's weights (4 GB for Phi-4-mini) never sit in memory at once. */
const BLOCO_HASH = 8 << 20;
function hash(file: string): string {
  const h = createHash("sha256"), buf = Buffer.alloc(BLOCO_HASH), fd = openSync(file, "r");
  try {
    for (let n; (n = readSync(fd, buf, 0, BLOCO_HASH, null)) > 0;) h.update(buf.subarray(0, n));
  } finally {
    closeSync(fd);
  }
  return h.digest("hex");
}

function carregarConjunto(): { perguntas: Pergunta[]; hash: string } {
  if (!existsSync(values.conjunto!))
    throw new Error(`falta o conjunto cego ${values.conjunto}: quem escreve é o usuário ou o adversário, sem ler os manuais`);
  return { perguntas: (JSON.parse(readFileSync(values.conjunto!, "utf8")) as { perguntas: Pergunta[] }).perguntas,
    hash: hash(values.conjunto!) };
}

const arquivo = (braco: Braco) => join(values.saida!, `${basename(resolve(values.modelo!))}-${braco}.jsonl`);

function ler(braco: Braco): Resposta[] {
  const f = arquivo(braco);
  return existsSync(f) ? readFileSync(f, "utf8").trim().split("\n").filter(Boolean).map((l) => JSON.parse(l) as Resposta) : [];
}

function perguntar(p: Pergunta, braco: Braco, posicao: number, origem: Origem): Resposta {
  const m = values.modelo!;
  const inicio = performance.now();
  const proc = Bun.spawnSync([values.binario!, "--model", join(m, "model.smoe"), "--config", join(m, "config.ini"),
    "--tokenizer", join(m, "tokenizer.qbp"), "--chat", "--no-tools", "--tokens", values.tokens!,
    ...argumentos(braco, p.shell, values.manuais!), "--prompt", p.pergunta],
  { stdout: "pipe", stderr: "pipe", env: { ...process.env, SMOLMOE_KV_CACHE: "0", SMOLMOE_MANUAIS: "" } });
  const segundos = (performance.now() - inicio) / 1000;
  const err = proc.stderr.toString();
  if (proc.exitCode !== 0) throw new Error(`${p.id} ${braco}: o modelo falhou (${proc.exitCode}): ${err.slice(-400)}`);
  const stats = JSON.parse(err.trim().split("\n").pop()!) as { prompt_tokens: number };
  return { ...origem, id: p.id, braco, posicao, resposta: proc.stdout.toString(), ...avisos(err),
    prompt_tokens: stats.prompt_tokens, segundos };
}

function gerar(): void {
  const bracos = values.bracos!.split(",").map((b) => b.trim()) as Braco[];
  if (!bracos.length || bracos.some((b) => !BRACOS.includes(b))) throw new Error(`--bracos com ${BRACOS.join(", ")}`);
  if (new Set(bracos).size !== bracos.length) throw new Error(`--bracos com um braço repetido: ${bracos.join(",")}`);
  if (!values.modelo) throw new Error("--modelo DIR");
  const comManuais = bracos.some((b) => b.includes("M"));
  if (comManuais && !existsSync(values.manuais!)) throw new Error(`falta ${values.manuais}: rode make manuais`);
  mkdirSync(values.saida!, { recursive: true });
  const { perguntas, hash: hashConjunto } = carregarConjunto();
  const m = values.modelo;
  const base: Origem = { conjunto: hashConjunto, binario: hash(values.binario!), manuais: null,
    modelo: hash(join(m, "model.smoe")), config: hash(join(m, "config.ini")), tokenizador: hash(join(m, "tokenizer.qbp")),
    tokens: Number(values.tokens), plano: PLANO, bracos: bracos.join(",") };
  const manuais = comManuais ? hash(values.manuais!) : null;
  const origemDe = (b: Braco): Origem => ({ ...base, manuais: b.includes("M") ? manuais : null });
  /* Answers already there are kept only when they come from exactly this origin. */
  const feitos = new Map(bracos.map((b) => {
    const rs = ler(b), o = JSON.stringify(origemDe(b));
    const outra = rs.find((r) => r.braco !== b || JSON.stringify({ conjunto: r.conjunto, binario: r.binario,
      manuais: r.manuais, modelo: r.modelo, config: r.config, tokenizador: r.tokenizador, tokens: r.tokens,
      plano: r.plano, bracos: r.bracos }) !== o);
    if (outra) throw new Error(`${arquivo(b)} tem respostas de outra origem (${outra.id}): apague o arquivo para gerar de novo`);
    return [b, new Set(rs.map((r) => r.id))] as const;
  }));
  const ordem = ordens(perguntas.map((p) => p.id), bracos);
  for (const p of perguntas) {
    ordem.get(p.id)!.forEach((b, posicao) => {
      if (feitos.get(b)!.has(p.id)) return;
      const r = perguntar(p, b, posicao, origemDe(b));
      appendFileSync(arquivo(b), JSON.stringify(r) + "\n");
      console.error(`${p.id} ${b.padEnd(2)} ${r.manual ?? "-"} ${r.segundos.toFixed(1)} s`);
    });
  }
}

function linha(c: Comparacao, nota: string): string {
  return `${c.novo} contra ${c.base}${nota}: conserta ${c.conserta.length}, quebra ${c.quebra.length}, ` +
    `p = ${c.p.toFixed(4)}, tempo ${c.razaoTempo.toFixed(2)}x${c.ganha ? ", ganha" : ""}`;
}

function resumo(): void {
  if (!values.modelo) throw new Error("--modelo DIR");
  const { perguntas, hash: hashConjunto } = carregarConjunto();
  const p = new Map(perguntas.map((q) => [q.id, q]));
  const respostas = new Map(BRACOS.map((b) => [b, ler(b)] as const).filter(([, rs]) => rs.length));
  for (const [b, rs] of respostas) validarBraco(perguntas, hashConjunto, b, rs);
  auditarOrdem(perguntas, respostas);
  console.log(`avaliador ${AVALIADOR}, plano ${[...respostas.values()][0]?.[0]?.plano ?? 1}`);
  for (const [b, rs] of respostas) {
    const k = rs.filter((r) => certa(p.get(r.id)!, r.resposta)).length, w = wilson(k, rs.length);
    console.log(`${b.padEnd(2)}  ${k}/${rs.length} certas (${(100 * w.taxa).toFixed(0)}%, IC95 ` +
      `${(100 * w.baixo).toFixed(0)}-${(100 * w.alto).toFixed(0)}%)  mediana ${mediana(rs.map((r) => r.segundos)).toFixed(1)} s` +
      `  manual em ${rs.filter((r) => r.manual).length}, livro em ${rs.filter((r) => r.livro).length}`);
  }
  const semExpostas = new Set(perguntas.map((q) => q.id).filter((id) => !(EXPOSTAS as readonly string[]).includes(id)));
  const feitas: Comparacao[] = [];
  for (const [[novo, base], decide] of [...DECIDEM.map((x) => [x, true] as const), ...INFORMAM.map((x) => [x, false] as const)]) {
    const n = respostas.get(novo), a = respostas.get(base);
    if (!n || !a) continue;
    const c = comparar(perguntas, hashConjunto, n, a);
    if (decide) feitas.push(c);
    console.log(`\n${linha(c, decide ? "" : " (só informação: mistura o ganho do livro)")}`);
    console.log(`  conserta: ${c.conserta.join(" ") || "-"}`);
    console.log(`  quebra:   ${c.quebra.join(" ") || "-"}`);
    console.log(`  ${linha(comparar(perguntas, hashConjunto, n, a, semExpostas), ` sem as ${EXPOSTAS.length} expostas`)}`);
  }
  if (feitas.length)
    console.log(`\nDecisão no chat do terminal (com o livro): ${decidir(feitas) ? "ligar os manuais por padrão" : "manter os manuais desligados"}`);
  const janela = decidirJanela(feitas);
  if (janela !== null)
    console.log(`Decisão na janela (sem o livro, só M contra A): ${janela ? "sugerir os manuais" : "não sugerir os manuais"}`);
}

if (import.meta.main) {
  const parsed = parse();
  values = parsed.values;
  const cmd = parsed.positionals[0];
  if (cmd === "gerar") gerar();
  else if (cmd === "resumo") resumo();
  else throw new Error("uso: bun scripts/manuais/eval.ts gerar|resumo --modelo DIR [--bracos A,M,L,LM]");
}
