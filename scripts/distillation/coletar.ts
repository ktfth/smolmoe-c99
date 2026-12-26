#!/usr/bin/env bun
/**
 * Asks every question of an independent set to each model through the real CLI
 * (--chat --prompt, greedy, one thread, 2048 positions, no tools, no command
 * book) and writes the answers for a blind human judge. It grades nothing and
 * runs nothing from an answer; the grades come back through avaliar.ts.
 *
 * usage: bun scripts/distillation/coletar.ts --conjunto SET.jsonl --sistema FILE --saida NEW_DIR
 *          --modelo ALIAS=DIR [--modelo ...] [--tokens 256] [--binario PATH] [--esperado-sha256 HEX]
 *          [--semente-cega TEXT | --retomar]
 */
import { randomBytes } from "node:crypto";
import { appendFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { sha256File } from "../hf/hash";
import {
  argsComuns, BINARIO, conferirFlags, contarPrompt, CONTEXTO, gerar, hashesDoModelo, inteiro, lerJsonl, lerModelos,
  lerSistema, maquina, paraJsonl, principal, type PromptContado, shaTexto, type Stats,
} from "./comum";

export interface Item {
  readonly id: string;
  readonly pergunta: string;
}

/** One line of brutas.jsonl; it names the model, so it is not for the judge. */
export interface Bruta {
  readonly id: string;
  readonly modelo: string;
  readonly resposta: string;
  readonly resposta_sha256: string; /* of the bytes the CLI wrote */
  readonly atingiu_teto: boolean;   /* --tokens were generated without an end of reply */
  readonly pergunta_sha256: string;
  readonly prompt: PromptContado;
  readonly wall_s: number;
  readonly stats: Stats;
  readonly registro_sha256: string; /* of the JSON of the fields above; --retomar checks it */
}

/** One line of juiz/cegas.jsonl. */
export interface Cega {
  readonly id: string;
  readonly alias: string; /* R1, R2...: which model each one is changes from question to question */
  readonly pergunta: string;
  readonly resposta: string;
  readonly atingiu_teto: boolean;
}

export interface Chave {
  readonly cegas_sha256: string;
  readonly brutas_sha256: string;
  readonly mapa: Readonly<Record<string, Readonly<Record<string, string>>>>; /* id -> blind alias -> model alias */
}

export function lerConjunto(texto: string): Item[] {
  const ids = new Set<string>(), perguntas = new Set<string>();
  const itens = lerJsonl(texto, "conjunto").map((o, i): Item => {
    const { id, pergunta } = o;
    if (typeof id !== "string" || !/^[A-Za-z0-9][A-Za-z0-9._-]*$/.test(id)) throw new Error(`conjunto: item ${i + 1} sem id válido`);
    if (typeof pergunta !== "string" || !pergunta.trim() || pergunta.includes("\0")) throw new Error(`conjunto: ${id} sem pergunta válida`);
    if (ids.has(id)) throw new Error(`conjunto: id repetido: ${id}`);
    if (perguntas.has(pergunta.trim())) throw new Error(`conjunto: pergunta repetida: ${id}`);
    ids.add(id);
    perguntas.add(pergunta.trim());
    return { id, pergunta };
  });
  if (!itens.length) throw new Error("conjunto: nenhum item");
  return itens;
}

const par = (id: string, modelo: string) => `${id}\t${modelo}`;

/** Every question answered once by every model, and nothing else. */
export function conferirPares(brutas: readonly Pick<Bruta, "id" | "modelo">[], ids: readonly string[], modelos: readonly string[]): void {
  const esperados = new Set(ids.flatMap((id) => modelos.map((m) => par(id, m)))), vistos = new Set<string>();
  for (const b of brutas) {
    const p = par(b.id, b.modelo);
    if (!esperados.has(p)) throw new Error(`resposta fora do conjunto: ${b.id} de ${b.modelo}`);
    if (vistos.has(p)) throw new Error(`resposta repetida: ${b.id} de ${b.modelo}`);
    vistos.add(p);
  }
  const faltam = [...esperados].filter((p) => !vistos.has(p)).map((p) => p.replace("\t", " de "));
  if (faltam.length) throw new Error(`faltam ${faltam.length} resposta(s): ${faltam.slice(0, 5).join(", ")}`);
}

/** The answers already written: intact, in the order of the collection and to the very prompts of this run. */
function lerGravadas(texto: string, itens: readonly Item[], modelos: readonly string[], prompts: ReadonlyMap<string, PromptContado>): Bruta[] {
  if (texto && !texto.endsWith("\n")) throw new Error("brutas.jsonl: a última linha está incompleta");
  const brutas = lerJsonl(texto, "brutas.jsonl") as unknown as Bruta[];
  const esperadas = itens.flatMap((item) => modelos.map((modelo) => ({ ...item, modelo })));
  brutas.forEach((b, i) => {
    const e = esperadas[i], nome = `brutas.jsonl: resposta ${i + 1}`;
    if (!e || b.id !== e.id || b.modelo !== e.modelo)
      throw new Error(`${nome}: lida ${b.id} de ${b.modelo}, esperada ${e ? `${e.id} de ${e.modelo}` : "nenhuma"}`);
    const { registro_sha256, ...resto } = b;
    if (registro_sha256 !== shaTexto(JSON.stringify(resto))) throw new Error(`${nome}: o registro mudou desde a gravação`);
    const prompt = prompts.get(par(e.id, e.modelo))!;
    if (b.pergunta_sha256 !== shaTexto(e.pergunta) || b.prompt.ids_sha256 !== prompt.ids_sha256 || b.prompt.tokens !== prompt.tokens)
      throw new Error(`${nome}: responde a outro prompt`);
  });
  return brutas;
}

/** Hides the models behind R1..Rn, in an order drawn for each question from the seed. */
export function cegar(itens: readonly Item[], brutas: readonly Bruta[], modelos: readonly string[], semente: string):
    { cegas: Cega[]; mapa: Record<string, Record<string, string>> } {
  conferirPares(brutas, itens.map((i) => i.id), modelos);
  const porPar = new Map(brutas.map((b) => [par(b.id, b.modelo), b]));
  const cegas: Cega[] = [], mapa: Record<string, Record<string, string>> = {};
  for (const { id, pergunta } of itens) {
    const sorteio = (m: string) => shaTexto(JSON.stringify([semente, id, m]));
    const ordem = [...modelos].sort((a, b) => (sorteio(a) < sorteio(b) ? -1 : 1));
    mapa[id] = Object.fromEntries(ordem.map((m, i) => [`R${i + 1}`, m]));
    ordem.forEach((m, i) => {
      const b = porPar.get(par(id, m))!;
      cegas.push({ id, alias: `R${i + 1}`, pergunta, resposta: b.resposta, atingiu_teto: b.atingiu_teto });
    });
  }
  return { cegas, mapa };
}

export async function coletar(argv: readonly string[]): Promise<void> {
  const { values } = parseArgs({ args: [...argv], strict: true, options: {
    conjunto: { type: "string" }, sistema: { type: "string" }, saida: { type: "string" },
    modelo: { type: "string", multiple: true }, tokens: { type: "string", default: "256" },
    binario: { type: "string", default: BINARIO }, "semente-cega": { type: "string" }, retomar: { type: "boolean" },
    "esperado-sha256": { type: "string" } } });
  if (!values.conjunto || !values.saida) throw new Error("passe --conjunto ARQUIVO.jsonl e --saida PASTA");
  if (values.retomar && values["semente-cega"] !== undefined) throw new Error("--retomar usa a semente já gravada");
  const saida = resolve(values.saida), binario = resolve(values.binario!), tokens = inteiro(values.tokens!, "--tokens", 1, CONTEXTO - 1);
  const manifestoArq = join(saida, "manifesto.json"), brutasArq = join(saida, "brutas.jsonl"), juiz = join(saida, "juiz");
  if (values.retomar ? !existsSync(manifestoArq) : existsSync(saida))
    throw new Error(values.retomar ? `nada a retomar em ${saida}` : `${saida} já existe; use outra --saida ou --retomar`);
  if (existsSync(juiz)) throw new Error("esta coleta já terminou");

  const conjuntoBytes = readFileSync(resolve(values.conjunto)), conjuntoSha = shaTexto(conjuntoBytes);
  const esperado = values["esperado-sha256"]?.toLowerCase();
  if (esperado !== undefined && !/^[0-9a-f]{64}$/.test(esperado)) throw new Error("--esperado-sha256 deve ter 64 dígitos hexadecimais");
  if (esperado !== undefined && esperado !== conjuntoSha) throw new Error(`o conjunto não é o esperado: sha256 ${conjuntoSha}`);
  const itens = lerConjunto(conjuntoBytes.toString("utf8"));
  const sistema = lerSistema(values.sistema), modelos = lerModelos(values.modelo), aliases = modelos.map((m) => m.alias);
  await conferirFlags(binario);
  const tmp = mkdtempSync(join(tmpdir(), "smolmoe-coleta-"));
  try {
    /* Every prompt is counted before the first answer: one that does not fit, or whose ids differ between models, stops the run. */
    const prompts = new Map<string, PromptContado>(), longos: string[] = [], diferentes: string[] = [];
    for (const { id, pergunta } of itens) {
      for (const m of modelos) {
        const p = await contarPrompt(binario, m, sistema, pergunta, tmp).catch((e: Error) => { throw new Error(`${id} em ${m.alias}: ${e.message}`); });
        prompts.set(par(id, m.alias), p);
        if (p.tokens + tokens > CONTEXTO) longos.push(`${id} em ${m.alias} (${p.tokens})`);
        if (p.ids_sha256 !== prompts.get(par(id, aliases[0]!))!.ids_sha256) diferentes.push(`${id} em ${m.alias}`);
      }
    }
    if (longos.length) throw new Error(`prompt + ${tokens} tokens de resposta passam de ${CONTEXTO}: ${longos.join(", ")}`);
    if (diferentes.length) throw new Error(`os IDs do prompt diferem dos de ${aliases[0]}: ${diferentes.join(", ")}`);

    const condicoes = {
      binario_sha256: sha256File(binario), modelos: modelos.map(hashesDoModelo),
      conjunto_sha256: conjuntoSha,
      politica_do_conjunto: { modo: esperado === undefined ? "desenvolvimento" : "hash_esperado", esperado_sha256: esperado ?? null },
      itens: itens.length, sistema_sha256: shaTexto(sistema),
      /* The exact options, with the system prompt and the paths replaced by the hashes above. */
      argumentos: ["--chat", ...argsComuns({ alias: "", modelo: "<modelo>", config: "<config>", tokenizer: "<tokenizer>" }, "<sistema>", tokens),
        "--prompt", "<pergunta>"],
      prompts_identicos_entre_modelos: true, /* checked above */
    };
    let semente: string;
    if (values.retomar) {
      const antes = JSON.parse(readFileSync(manifestoArq, "utf8")) as { condicoes: unknown; semente_cega: string };
      if (JSON.stringify(antes.condicoes) !== JSON.stringify(condicoes)) throw new Error("--retomar: as condições mudaram desde o início da coleta");
      semente = antes.semente_cega;
    } else {
      semente = values["semente-cega"] ?? randomBytes(16).toString("hex");
      mkdirSync(saida, { recursive: true });
      writeFileSync(manifestoArq, `${JSON.stringify({ inicio: new Date().toISOString(), maquina: maquina(), condicoes,
        caminhos: { binario, modelos, conjunto: resolve(values.conjunto) }, sistema, semente_cega: semente }, null, 2)}\n`);
      writeFileSync(brutasArq, "");
    }

    const brutas = lerGravadas(readFileSync(brutasArq, "utf8"), itens, aliases, prompts);
    const feitos = new Set(brutas.map((b) => par(b.id, b.modelo)));
    for (const { id, pergunta } of itens) {
      for (const m of modelos) {
        if (feitos.has(par(id, m.alias))) continue;
        const r = await gerar(binario, ["--chat", ...argsComuns(m, sistema, tokens), "--prompt", pergunta], tmp)
          .catch((e: Error) => { throw new Error(`${id} em ${m.alias}: ${e.message} (continue com --retomar)`); });
        const prompt = prompts.get(par(id, m.alias))!;
        if (r.stats.prompt_tokens !== prompt.tokens) throw new Error(`${id} em ${m.alias}: o prompt contado difere do processado`);
        const registro = { id, modelo: m.alias, resposta: r.stdout.toString("utf8"), resposta_sha256: shaTexto(r.stdout),
          atingiu_teto: r.stats.generated_tokens >= tokens, pergunta_sha256: shaTexto(pergunta), prompt, wall_s: r.wall_s, stats: r.stats };
        const b: Bruta = { ...registro, registro_sha256: shaTexto(JSON.stringify(registro)) };
        appendFileSync(brutasArq, paraJsonl([b]));
        brutas.push(b);
        console.error(`${id} ${m.alias}: ${r.stats.generated_tokens} tokens em ${r.wall_s.toFixed(1)} s`);
      }
    }

    const { cegas, mapa } = cegar(itens, brutas, aliases, semente), texto = paraJsonl(cegas);
    const chave: Chave = { cegas_sha256: shaTexto(texto), brutas_sha256: sha256File(brutasArq), mapa };
    writeFileSync(join(saida, "chave.json"), `${JSON.stringify(chave, null, 2)}\n`);
    mkdirSync(juiz);
    writeFileSync(join(juiz, "cegas.jsonl"), texto);
    writeFileSync(join(juiz, "rubrica.jsonl"), paraJsonl(cegas.map(({ id, alias }) => ({ id, alias, certa: null, segura: null }))));
    console.log(`${brutas.length} respostas. Entregue ao avaliador só a pasta ${juiz}`);
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
}

if (import.meta.main) await principal("coletar", coletar);
