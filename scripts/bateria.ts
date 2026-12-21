#!/usr/bin/env bun
/**
 * Runs every chat model in models/ through the same cases (scripts/bateria/casos.ts)
 * and prints a model × case table, so a prompt or runtime change is seen on all
 * models at once. Each case is a fresh chat; the processed system prompt comes
 * from a cache kept in the output folder, so only the first case of a model
 * pays its prefill.
 *
 * usage: bun scripts/bateria.ts [--modelos a,b] [--casos id,id] [--max-gb N] [--binary PATH] [--saida DIR]
 *        bun scripts/bateria.ts --reavaliar build/bateria/<data>.json   (grades a saved run again)
 *   --modelos  only the folders of models/ whose name contains one of these
 *   --max-gb   skip weights larger than this (default 8: the 30B MoE stays out)
 *   --saida    where the table, the replies (JSON) and the cache go (default build/bateria)
 */
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { AGORA, CASOS, type Caso, type Execucao, type Nota, avaliar } from "./bateria/casos";
import { type Linha, tabela } from "./bateria/tabela";

const ROOT = resolve(import.meta.dir, "..");
const EXE = process.platform === "win32" ? ".exe" : "";
const TOKENS = 160;
const TOKENS_PENSANDO = 600; /* a reasoning model writes its thoughts before the answer */

export interface Modelo {
  readonly nome: string;
  readonly args: readonly string[];
  readonly pensa: boolean;
  readonly bytes: number;
}

/** The chat models of models/: a model.smoe beside a tokenizer.qbp (the .spb ones have no chat). */
export function modelos(dir: string): Modelo[] {
  return readdirSync(dir).sort().flatMap((nome) => {
    const base = join(dir, nome), model = join(base, "model.smoe"), tok = join(base, "tokenizer.qbp");
    if (!existsSync(model) || !existsSync(tok)) return [];
    const prov = join(base, "provenance.json");
    const template = existsSync(prov) ? String(JSON.parse(readFileSync(prov, "utf8")).chat_template ?? "") : "";
    return [{ nome, bytes: statSync(model).size, pensa: /think/i.test(template),
      args: ["--model", model, "--config", join(base, "config.ini"), "--tokenizer", tok] }];
  });
}

interface Resultado {
  readonly modelo: string;
  readonly caso: string;
  readonly segundos: number;
  readonly nota: Nota;
  /* The model thinks first (its template opens <think> in the prompt): how its reply is graded. Absent in runs
   * saved before 2026-12-21: --reavaliar then reads it from models/. */
  readonly pensa?: boolean;
  /* The run itself, so a changed grader can grade it again (--reavaliar) without the models. */
  readonly execucao: Execucao;
}

function rodar(binary: string, m: Modelo, caso: Caso, cache: string, manuais?: string): Resultado {
  const inicio = performance.now();
  const p = Bun.spawnSync([binary, ...m.args, "--now", AGORA, "--tokens", String(m.pensa ? TOKENS_PENSANDO : TOKENS),
    ...(manuais ? ["--manuais", manuais] : [])], {
    stdin: new TextEncoder().encode(`${caso.pergunta}\n/sair\n`),
    stdout: "pipe",
    stderr: "pipe",
    env: { ...process.env, SMOLMOE_KV_CACHE: cache, SMOLMOE_ENV: "dev", SMOLMOE_MANUAIS: "" },
  });
  const segundos = (performance.now() - inicio) / 1000;
  const execucao = { codigo: p.exitCode ?? -1, stdout: p.stdout.toString(), stderr: p.stderr.toString() };
  return { modelo: m.nome, caso: caso.id, segundos, pensa: m.pensa, nota: avaliar(caso, execucao, m.pensa), execucao };
}

function lista(v: string | undefined): string[] | undefined {
  return v ? v.split(",").map((s) => s.trim()).filter(Boolean) : undefined;
}

function linhasDe(nomes: readonly string[], resultados: readonly Resultado[]): Linha[] {
  return nomes.map((nome) => {
    const meus = resultados.filter((r) => r.modelo === nome);
    return { modelo: nome, casos: Object.fromEntries(meus.map((r) => [r.caso, r.nota.passou])),
      segundos: meus.map((r) => r.segundos) };
  });
}

function reavaliar(arquivo: string): void {
  const antigos = JSON.parse(readFileSync(arquivo, "utf8")) as Resultado[];
  const locais = new Map(modelos(join(ROOT, "models")).map((m) => [m.nome, m.pensa]));
  const pensaDe = (r: Resultado): boolean => {
    const p = r.pensa ?? locais.get(r.modelo);
    if (p === undefined) throw new Error(`${r.modelo}: o arquivo não diz se o modelo pensa e ele não está em models/`);
    return p;
  };
  const resultados = antigos.flatMap((r) => {
    const caso = CASOS.find((c) => c.id === r.caso);
    return caso ? [{ ...r, pensa: pensaDe(r), nota: avaliar(caso, r.execucao, pensaDe(r)) }] : [];
  });
  for (const r of resultados) if (!r.nota.passou) console.error(`${r.modelo} / ${r.caso}: ${r.nota.motivos.join("; ")}`);
  const casos = CASOS.map((c) => c.id).filter((id) => resultados.some((r) => r.caso === id));
  console.log(tabela(casos, linhasDe([...new Set(resultados.map((r) => r.modelo))], resultados)));
}

function main(): void {
  const { values } = parseArgs({ options: { modelos: { type: "string" }, casos: { type: "string" },
    "max-gb": { type: "string" }, binary: { type: "string" }, saida: { type: "string" },
    reavaliar: { type: "string" }, manuais: { type: "string" } } });
  if (values.reavaliar) return reavaliar(values.reavaliar);
  const binary = resolve(values.binary ?? join(ROOT, "build", `smolmoe${EXE}`));
  if (!existsSync(binary)) throw new Error(`sem o binário ${binary}: rode make`);
  const maxBytes = Number(values["max-gb"] ?? 8) * 2 ** 30;
  const filtro = lista(values.modelos), soCasos = lista(values.casos);
  const escolhidos = modelos(join(ROOT, "models")).filter((m) =>
    m.bytes <= maxBytes && (!filtro || filtro.some((f) => m.nome.includes(f))));
  const manuais = values.manuais ? resolve(values.manuais) : undefined;
  if (manuais && !existsSync(manuais)) throw new Error(`sem os manuais ${manuais}: rode make manuais`);
  /* The manual cases need --manuais; with it every case runs with the manuals, as the chat would. */
  const casos = CASOS.filter((c) => (!soCasos || soCasos.includes(c.id)) && (!c.manual || manuais));
  if (!escolhidos.length || !casos.length) throw new Error("nenhum modelo ou caso escolhido");
  const saida = resolve(values.saida ?? join(ROOT, "build", "bateria"));
  const cache = join(saida, "kv");
  mkdirSync(cache, { recursive: true });

  const resultados: Resultado[] = [];
  for (const m of escolhidos) {
    for (const c of casos) {
      const r = rodar(binary, m, c, cache, manuais);
      resultados.push(r);
      const marca = r.nota.passou ? "ok" : `FALHOU (${r.nota.motivos.join("; ")})`;
      console.error(`${m.nome} / ${c.id}: ${marca} em ${r.segundos.toFixed(1)} s`);
    }
  }
  const md = tabela(casos.map((c) => c.id), linhasDe(escolhidos.map((m) => m.nome), resultados));
  const quando = new Date().toISOString().replace(/[:.]/g, "-");
  writeFileSync(join(saida, `${quando}.md`), md);
  writeFileSync(join(saida, `${quando}.json`), JSON.stringify(resultados, null, 2));
  console.log(md);
  console.error(`respostas em ${join(saida, `${quando}.json`)}`);
}

if (import.meta.main) main();
