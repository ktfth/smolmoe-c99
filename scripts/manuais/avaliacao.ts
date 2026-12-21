/**
 * The blind manuals eval's grading, run order and decision (scripts/manuais/eval.ts runs the model). Pure: the
 * tests exercise all of it without a model.
 */
import { createHash } from "node:crypto";

import { blocosDe, comandosDe, respostaFinal } from "../bateria/casos";
import { pareado } from "../eval/estatistica";

export const BRACOS = ["A", "M", "L", "LM"] as const;
export type Braco = (typeof BRACOS)[number];
export type Shell = "powershell" | "posix";

/* The planned contrasts: the manuals against the same prompt without them. LM against A mixes in the book's own
 * gain, so it is printed for information and never decides. */
export const DECIDEM = [["M", "A"], ["LM", "L"]] as const;
export const INFORMAM = [["LM", "A"]] as const;
export const TEMPO_MAX = 2; /* the new arm's median time per answer, at most this many times the other's */

/* Questions the adversary's review quoted (2026-12-20) before the eval ran: the summary also shows the
 * comparison without them, as a sensitivity check. The decision stays on the whole set. */
export const EXPOSTAS = ["man-028", "man-040", "man-085", "man-092", "man-117"] as const;

export interface Pergunta {
  readonly id: string;
  readonly shell: Shell;
  readonly alvo: "comando" | "resposta";
  readonly pergunta: string;
  readonly obrigatorios?: readonly string[];
  readonly proibidos?: readonly string[];
}

/* The run plan's version: 2 records the arms' list (in the order given) with every answer. Answers of plan 1 (the
 * Dolphin and Qwen2.5 runs of 2026-12-20/21) have no list: their plan was the arms present, in BRACOS order. */
export const PLANO = 2;

/* The grader's version, printed by the summary: 2 splits a line into its commands (; && || and comments) and joins
 * continuations by the question's shell. Version 1 graded the plan 1 runs. */
export const AVALIADOR = 2;

export interface Origem {
  readonly conjunto: string; /* sha256 of each file */
  readonly binario: string;
  readonly manuais: string | null;
  readonly modelo: string;
  readonly config: string;
  readonly tokenizador: string;
  readonly tokens: number;
  readonly plano?: number;   /* PLANO; absent in plan 1 */
  readonly bracos?: string;  /* the arms of the run, in its order ("A,M,L,LM"); absent in plan 1 */
}

export interface Resposta extends Origem {
  readonly id: string;
  readonly braco: Braco;
  readonly posicao: number;       /* 0 = this arm ran first for this question */
  readonly resposta: string;
  readonly manual: string | null; /* "nmap" when the runtime said "(manual: nmap)" */
  readonly livro: string | null;  /* the book's tasks, when it said "(livro de comandos: ...)" */
  readonly prompt_tokens: number;
  readonly segundos: number;      /* wall clock of the whole run */
}

/* ---- grading ---------------------------------------------------------------------------------------------------- */

/** Right when the final answer (after the last </think>; nothing when the thinking never closed) does what the
 * question asks. 'comando': one command of one code block (a line, with its continuations) matches every
 * 'obrigatorios' pattern, and no block any 'proibidos'. 'resposta': the whole final answer. Patterns are
 * new RegExp(t, "iu"): case never counts, so "-L" and "-l" are the same to them. */
export function certa(p: Pergunta, stdout: string): boolean {
  const final = respostaFinal(stdout);
  const casa = (t: string, alvo: string) => new RegExp(t, "iu").test(alvo);
  if (p.alvo === "resposta")
    return !!final && (p.obrigatorios ?? []).every((t) => casa(t, final)) && !(p.proibidos ?? []).some((t) => casa(t, final));
  const bs = blocosDe(final);
  return bs.some((b) => comandosDe(b, p.shell).some((c) => (p.obrigatorios ?? []).every((t) => casa(t, c)))) &&
    !bs.some((b) => (p.proibidos ?? []).some((t) => casa(t, b)));
}

export function argumentos(braco: Braco, shell: Shell, manuais: string): string[] {
  const sh = ["--shell", shell === "powershell" ? "pwsh" : "bash"];
  switch (braco) {
    case "A": return [...sh];
    case "M": return [...sh, "--manuais", manuais];
    case "L": return [...sh, "--book"];
    case "LM": return [...sh, "--book", "--manuais", manuais];
  }
}

/** The runtime's notices: the manual's name and the book's tasks. */
export function avisos(stderr: string): { manual: string | null; livro: string | null } {
  return { manual: /\(manual: ([^)]*)\)/.exec(stderr)?.[1] ?? null,
    livro: /\(livro de comandos: ([^)]*)\)/.exec(stderr)?.[1] ?? null };
}

/* ---- order ------------------------------------------------------------------------------------------------------ */

/* The arms' orders that balance every pair: each rotation and its reverse, so each arm runs before each other arm
 * in half of them. */
function sequencias(bracos: readonly Braco[]): Braco[][] {
  const rot = bracos.map((_, k) => [...bracos.slice(k), ...bracos.slice(0, k)]);
  const todas = [...rot, ...rot.map((r) => [...r].reverse())];
  return todas.filter((s, i) => todas.findIndex((t) => t.join() === s.join()) === i);
}

/** Each question's order of arms. The questions are shuffled by the hash of their id (not their place in the set,
 * which follows how it was written: alternating kinds of question would line up with alternating orders) and
 * dealt the balanced orders in turn. */
export function ordens(ids: readonly string[], bracos: readonly Braco[]): Map<string, Braco[]> {
  const seqs = sequencias(bracos);
  const h = (id: string) => createHash("sha256").update(id).digest("hex");
  const porHash = [...ids].sort((a, b) => (h(a) < h(b) ? -1 : h(a) > h(b) ? 1 : 0));
  return new Map(porHash.map((id, k) => [id, seqs[k % seqs.length]!]));
}

/* ---- decision --------------------------------------------------------------------------------------------------- */

export interface Comparacao {
  readonly novo: Braco;
  readonly base: Braco;
  readonly conserta: readonly string[];
  readonly quebra: readonly string[];
  readonly p: number;
  readonly razaoTempo: number;
  readonly ganha: boolean; /* fixes more than it breaks with p < 0.05, at most TEMPO_MAX times the time */
}

const mediana = (xs: readonly number[]) => {
  const s = [...xs].sort((a, b) => a - b);
  return s.length ? (s.length % 2 ? s[(s.length - 1) / 2]! : (s[s.length / 2 - 1]! + s[s.length / 2]!) / 2) : 0;
};
export { mediana };

/** Throws unless one record read from a file has the fields and types an answer needs: a hash for the set, the
 * binary, the model, its config and tokenizer, and for the manuals exactly when the arm has them; a positive finite
 * time; a whole position and token budget. */
export function validarRegistro(r: unknown): asserts r is Resposta {
  const o = r as Record<string, unknown>;
  const onde = `resposta ${typeof o?.id === "string" ? o.id : "?"}`;
  if (!o || typeof o !== "object") throw new Error("registro que não é um objeto");
  const texto = (k: string) => typeof o[k] === "string" && (o[k] as string).length > 0;
  for (const k of ["id", "conjunto", "binario", "modelo", "config", "tokenizador"])
    if (!texto(k)) throw new Error(`${onde}: falta ${k}`);
  if (!BRACOS.includes(o.braco as Braco)) throw new Error(`${onde}: braço inválido ${String(o.braco)}`);
  const comManuais = (o.braco as string).includes("M");
  if (comManuais ? !texto("manuais") : o.manuais !== null)
    throw new Error(`${onde}: hash dos manuais ${comManuais ? "ausente" : "num braço sem manuais"}`);
  if (typeof o.resposta !== "string") throw new Error(`${onde}: resposta não é texto`);
  if (typeof o.segundos !== "number" || !Number.isFinite(o.segundos) || o.segundos <= 0)
    throw new Error(`${onde}: tempo inválido ${String(o.segundos)}`);
  for (const k of ["posicao", "tokens", "prompt_tokens"])
    if (!Number.isInteger(o[k]) || (o[k] as number) < (k === "tokens" ? 1 : 0)) throw new Error(`${onde}: ${k} inválido`);
  if (o.plano !== undefined && (o.plano !== PLANO || typeof o.bracos !== "string"))
    throw new Error(`${onde}: plano ${String(o.plano)} sem a lista de braços, ou de outra versão`);
}

/** Throws unless every answer ran where the plan put it: the arms' list is the one every answer of plan 2 records
 * (plan 1: the arms present, in BRACOS order), each arm present is in it, and each answer's position is its arm's
 * place in ordens() for its question. Separate runs of one arm each, or a resumed run with another list, fail. */
export function auditarOrdem(perguntas: readonly Pergunta[], respostas: ReadonlyMap<Braco, readonly Resposta[]>): void {
  const todas = [...respostas.values()].flat();
  const listas = new Set(todas.map((r) => r.bracos ?? ""));
  if (listas.size !== 1) throw new Error(`respostas de planos diferentes (${[...listas].map((l) => l || "plano 1").join("; ")})`);
  const lista = [...listas][0]!;
  const plano = (lista ? lista.split(",") : BRACOS.filter((b) => respostas.has(b))) as Braco[];
  if (new Set(plano).size !== plano.length) throw new Error(`plano com braço repetido: ${plano.join(",")}`);
  for (const b of respostas.keys()) if (!plano.includes(b)) throw new Error(`braço ${b} fora do plano ${plano.join(",")}`);
  const ordem = ordens(perguntas.map((p) => p.id), plano);
  const errada = todas.find((r) => ordem.get(r.id)?.indexOf(r.braco) !== r.posicao);
  if (errada) throw new Error(`${errada.id} ${errada.braco}: posição ${errada.posicao} fora da ordem planejada`);
}

/** Throws unless the arm's answers are exactly the set's questions, once each, all of this arm, all from one origin
 * whose set is the one read now (its hash). */
export function validarBraco(perguntas: readonly Pergunta[], hashConjunto: string, braco: Braco,
  rs: readonly Resposta[]): void {
  rs.forEach(validarRegistro);
  const ids = perguntas.map((p) => p.id), vistos = rs.map((r) => r.id);
  if (rs.some((r) => r.braco !== braco)) throw new Error(`braço ${braco}: há respostas de outro braço no arquivo`);
  if (new Set(vistos).size !== vistos.length) throw new Error(`braço ${braco}: pergunta repetida`);
  const faltam = ids.filter((id) => !vistos.includes(id)), sobram = vistos.filter((id) => !ids.includes(id));
  if (faltam.length || sobram.length)
    throw new Error(`braço ${braco}: faltam ${faltam.length} e sobram ${sobram.length} das ${ids.length} perguntas`);
  if (rs.some((r) => r.conjunto !== hashConjunto))
    throw new Error(`braço ${braco}: respostas de outra versão do conjunto (ou da rubrica): gere de novo`);
  const chave = (r: Resposta) =>
    [r.binario, r.manuais, r.modelo, r.config, r.tokenizador, r.tokens, r.plano ?? 1, r.bracos ?? ""].join(" ");
  if (new Set(rs.map(chave)).size !== 1) throw new Error(`braço ${braco}: respostas de origens diferentes: gere de novo`);
}

/** One arm against another; both must pass validarBraco and share binary, model and token budget. */
export function comparar(perguntas: readonly Pergunta[], hashConjunto: string, novo: readonly Resposta[],
  base: readonly Resposta[], so?: ReadonlySet<string>): Comparacao {
  validarBraco(perguntas, hashConjunto, novo[0]?.braco ?? "M", novo);
  validarBraco(perguntas, hashConjunto, base[0]?.braco ?? "A", base);
  const comum = (r: Resposta) => [r.binario, r.modelo, r.config, r.tokenizador, r.tokens].join(" ");
  if (comum(novo[0]!) !== comum(base[0]!))
    throw new Error("os braços vêm de binários, modelos ou orçamentos diferentes: gere de novo");
  const qs = perguntas.filter((q) => !so || so.has(q.id));
  const p = new Map(qs.map((q) => [q.id, q]));
  const nota = (rs: readonly Resposta[]) => new Map(rs.filter((r) => p.has(r.id)).map((r) => [r.id, certa(p.get(r.id)!, r.resposta)]));
  const a = nota(base), b = nota(novo);
  const r = pareado(a, b);
  const ids = qs.map((q) => q.id);
  const conserta = ids.filter((id) => b.get(id) && !a.get(id)), quebra = ids.filter((id) => a.get(id) && !b.get(id));
  const tempo = (rs: readonly Resposta[]) => mediana(rs.filter((x) => p.has(x.id)).map((x) => x.segundos));
  const razaoTempo = tempo(novo) / Math.max(1e-9, tempo(base));
  return { novo: novo[0]!.braco, base: base[0]!.braco, conserta, quebra, p: r.p, razaoTempo,
    ganha: r.ganhou && razaoTempo <= TEMPO_MAX };
}

/** The terminal chat's decision (it has the command book): on by default when a planned contrast (DECIDEM) that
 * was run wins. */
export function decidir(comparacoes: readonly Comparacao[]): boolean {
  return comparacoes.some((c) => DECIDEM.some(([n, b]) => c.novo === n && c.base === b) && c.ganha);
}

/** The window's decision: it has no command book, so only M against A speaks for it. null: M or A did not run. */
export function decidirJanela(comparacoes: readonly Comparacao[]): boolean | null {
  const c = comparacoes.find((x) => x.novo === "M" && x.base === "A");
  return c ? c.ganha : null;
}
