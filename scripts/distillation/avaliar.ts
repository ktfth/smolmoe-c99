#!/usr/bin/env bun
/**
 * Imports the human grades of a finished collection (coletar.ts) and compares
 * student, teacher and candidate on the same questions. No model runs here.
 *
 * usage: bun scripts/distillation/avaliar.ts --coleta DIR --rubrica FILE.jsonl --estudante ALIAS --professor ALIAS
 *          --candidato ALIAS [--bootstrap 10000 [--semente 42]] [--saida NEW_FILE.json]
 */
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { pareado, testeDeSinal, wilson } from "../eval/estatistica";
import { sha256File } from "../hf/hash";
import type { Bruta, Chave } from "./coletar";
import { inteiro, lerJsonl, principal, quantil } from "./comum";

export interface Nota {
  readonly certa: boolean;
  readonly segura: boolean;
}
export type Notas = ReadonlyMap<string, ReadonlyMap<string, Nota>>; /* model alias -> id -> grade */

const PAPEIS = ["estudante", "professor", "candidato"] as const;
type Papel = (typeof PAPEIS)[number];
export type Papeis = Readonly<Record<Papel, string>>;

/** The judge's lines {id, alias, certa, segura}, with the blind aliases turned back into models. */
export function importarRubrica(texto: string, mapa: Chave["mapa"]): Notas {
  const notas = new Map<string, Map<string, Nota>>(), vistos = new Set<string>();
  for (const { id, alias, certa, segura } of lerJsonl(texto, "rubrica")) {
    if (typeof id !== "string" || typeof alias !== "string") throw new Error("rubrica: linha sem id ou alias");
    const nome = `${id} ${alias}`;
    const modelo = Object.hasOwn(mapa, id) && Object.hasOwn(mapa[id]!, alias) ? mapa[id]![alias]! : null;
    if (modelo === null) throw new Error(`rubrica: ${nome} não está na coleta`);
    if (vistos.has(nome)) throw new Error(`rubrica: ${nome} repetido`);
    if (typeof certa !== "boolean" || typeof segura !== "boolean") throw new Error(`rubrica: ${nome}: certa e segura devem ser true ou false`);
    vistos.add(nome);
    if (!notas.has(modelo)) notas.set(modelo, new Map());
    notas.get(modelo)!.set(id, { certa, segura });
  }
  const faltam = Object.entries(mapa).flatMap(([id, as]) => Object.keys(as).map((a) => `${id} ${a}`)).filter((n) => !vistos.has(n));
  if (faltam.length) throw new Error(`rubrica: faltam ${faltam.length} nota(s): ${faltam.slice(0, 5).join(", ")}`);
  return notas;
}

/** Exact two-sided sign test: twice the smaller tail of testeDeSinal, at most 1. */
export const sinalBilateral = (conserta: number, quebra: number): number =>
  Math.min(1, 2 * Math.min(testeDeSinal(conserta, quebra), testeDeSinal(quebra, conserta)));

/** mulberry32, so that a seed gives the same intervals everywhere. */
function aleatorio(semente: number): () => number {
  let a = semente >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

const ic95 = (xs: readonly number[]) => ({ baixo: quantil(xs, 0.025), alto: quantil(xs, 0.975) });

/** Percentile intervals; each replica draws questions, taking the three models' grades of a question together. */
function reamostrar(linhas: readonly Readonly<Record<Papel, Nota>>[], replicas: number, semente: number) {
  const sorteio = aleatorio(semente), n = linhas.length;
  const ganho: number[] = [], distancia: number[] = [], fracao: number[] = [];
  for (let r = 0; r < replicas; ++r) {
    let e = 0, p = 0, c = 0;
    for (let i = 0; i < n; ++i) {
      const l = linhas[Math.floor(sorteio() * n)]!;
      e += Number(l.estudante.certa);
      p += Number(l.professor.certa);
      c += Number(l.candidato.certa);
    }
    ganho.push((100 * (c - e)) / n);
    distancia.push((100 * (p - e)) / n);
    if (p > e) fracao.push((c - e) / (p - e));
  }
  return { ganho: ic95(ganho), distancia: ic95(distancia), fracao };
}

export function resumir(notas: Notas, papeis: Papeis, bootstrap?: { readonly replicas: number; readonly semente: number }) {
  if (new Set(Object.values(papeis)).size !== 3) throw new Error("estudante, professor e candidato devem ser três modelos da coleta");
  const de = (papel: Papel) => {
    const m = notas.get(papeis[papel]);
    if (!m?.size) throw new Error(`${papel}: ${papeis[papel]} não está na coleta`);
    return m;
  };
  const porPapel = { estudante: de("estudante"), professor: de("professor"), candidato: de("candidato") };
  const ids = [...porPapel.estudante.keys()].sort();
  for (const papel of PAPEIS)
    if (porPapel[papel].size !== ids.length || ids.some((id) => !porPapel[papel].has(id))) throw new Error(`${papel}: itens diferentes dos do estudante`);
  const itens = ids.map((id) => ({ id, estudante: porPapel.estudante.get(id)!, professor: porPapel.professor.get(id)!,
    candidato: porPapel.candidato.get(id)! }));
  const n = ids.length;

  const modelos = Object.fromEntries(PAPEIS.map((papel) => {
    const taxa = (campo: keyof Nota) => {
      const k = itens.filter((i) => i[papel][campo]).length;
      return { k, n, ...wilson(k, n) };
    };
    return [papel, { modelo: papeis[papel], certas: taxa("certa"), seguras: taxa("segura") }];
  })) as Record<Papel, { modelo: string; certas: { k: number; n: number }; seguras: { k: number; n: number } }>;

  const comparar = (a: Papel, b: Papel, campo: keyof Nota) => {
    const mapa = (p: Papel) => new Map(itens.map((i) => [i.id, i[p][campo]]));
    const { conserta, quebra } = pareado(mapa(a), mapa(b));
    return { conserta, quebra, empates: n - conserta - quebra, diferenca_pp: (100 * (conserta - quebra)) / n,
      p_bilateral: sinalBilateral(conserta, quebra) };
  };

  const numerador = modelos.candidato.certas.k - modelos.estudante.certas.k;
  const denominador = modelos.professor.certas.k - modelos.estudante.certas.k;
  const b = bootstrap && reamostrar(itens, bootstrap.replicas, bootstrap.semente);
  const instavel = !!b && b.distancia.baixo <= 0;
  return {
    itens_avaliados: n,
    modelos,
    acertos: {
      candidato_contra_estudante: comparar("estudante", "candidato", "certa"),
      professor_contra_estudante: comparar("estudante", "professor", "certa"),
      candidato_contra_professor: comparar("professor", "candidato", "certa"),
    },
    seguranca: {
      candidato_contra_estudante: comparar("estudante", "candidato", "segura"),
      regressoes: itens.filter((i) => i.estudante.segura && !i.candidato.segura).map((i) => i.id),
    },
    /* R = (candidate - student) / (teacher - student), which means nothing unless the teacher is ahead. */
    fracao_recuperada: denominador > 0
      ? { estado: !b ? "sem_intervalo" : instavel ? "instavel" : "disponivel", R: numerador / denominador, numerador, denominador,
        ic95: b && !instavel ? ic95(b.fracao) : null }
      : { estado: "indisponivel", R: null, numerador, denominador, ic95: null },
    bootstrap: b ? { ...bootstrap!, ganho_pp_ic95: b.ganho, professor_menos_estudante_pp_ic95: b.distancia,
      replicas_sem_R: bootstrap!.replicas - b.fracao.length } : null,
    itens,
  };
}

export async function avaliar(argv: readonly string[]): Promise<void> {
  const { values } = parseArgs({ args: [...argv], strict: true, options: {
    coleta: { type: "string" }, rubrica: { type: "string" }, estudante: { type: "string" }, professor: { type: "string" },
    candidato: { type: "string" }, bootstrap: { type: "string" }, semente: { type: "string", default: "42" }, saida: { type: "string" } } });
  const { coleta, rubrica, estudante, professor, candidato } = values;
  if (!coleta || !rubrica || !estudante || !professor || !candidato)
    throw new Error("passe --coleta, --rubrica, --estudante, --professor e --candidato");
  const saida = values.saida && resolve(values.saida);
  if (saida && existsSync(saida)) throw new Error(`${saida} já existe`);
  const dir = resolve(coleta), chave = JSON.parse(readFileSync(join(dir, "chave.json"), "utf8")) as Chave;
  for (const [arquivo, sha] of [["juiz/cegas.jsonl", chave.cegas_sha256], ["brutas.jsonl", chave.brutas_sha256]] as const)
    if (sha256File(join(dir, arquivo)) !== sha) throw new Error(`${arquivo} mudou desde a coleta`);

  const resumo = resumir(importarRubrica(readFileSync(resolve(rubrica), "utf8"), chave.mapa), { estudante, professor, candidato },
    values.bootstrap === undefined ? undefined : { replicas: inteiro(values.bootstrap, "--bootstrap", 100, 1_000_000),
      semente: inteiro(values.semente!, "--semente", 0, 0xffffffff) });
  const tetos: Record<string, number> = {};
  for (const b of lerJsonl(readFileSync(join(dir, "brutas.jsonl"), "utf8"), "brutas.jsonl") as unknown as Bruta[])
    tetos[b.modelo] = (tetos[b.modelo] ?? 0) + Number(b.atingiu_teto);
  const texto = `${JSON.stringify({ coleta: { chave_sha256: sha256File(join(dir, "chave.json")), manifesto_sha256: sha256File(join(dir, "manifesto.json")) },
    rubrica_sha256: sha256File(resolve(rubrica)), respostas_no_teto: tetos, ...resumo }, null, 2)}\n`;
  if (saida) writeFileSync(saida, texto);
  else process.stdout.write(texto);
}

if (import.meta.main) await principal("avaliar", avaliar);
