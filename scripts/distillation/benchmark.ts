#!/usr/bin/env bun
/**
 * Speed and memory of each model at one thread and 2048 positions, with a
 * short message and with one that fills the context, without and with the
 * system prompt's cache (--prefix-cache). Models alternate inside every round,
 * so heat and other slow drifts reach all of them alike. Quality is measured
 * elsewhere (coletar.ts).
 *
 * usage: bun scripts/distillation/benchmark.ts --modelo ALIAS=DIR [--modelo ...] --sistema FILE --saida NEW_DIR
 *          [--rapido] [--rodadas N] [--tokens 64] [--cpu N (Linux)] [--texto FILE] [--binario PATH]
 *
 * The default is the precise profile: 20 rounds of both scenarios. --rapido is
 * for triage only: 4 rounds of the short one, with the same CLI options.
 */
import { appendFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { sha256File } from "../hf/hash";
import {
  afinidadeVerificada, argsComuns, BINARIO, conferirFlags, contarPrompt, CONTEXTO, gerar, hashesDoModelo, inteiro,
  lerModelos, lerSistema, maquina, type Modelo, paraJsonl, principal, quantil, ROOT, shaTexto, type Stats,
} from "./comum";

const RESERVA = 4; /* CLOSE_RESERVE of src/engine.c: the chat keeps room to close the reply */
const PALAVRAS_CURTO = 24;
const INSTRUCAO = "Continue este texto:";

export type CachePrefixo = "frio" | "quente";
export type Cenario = "curto" | "longo";

export interface Amostra {
  readonly ordem: number;
  readonly rodada: number;
  readonly modelo: string;
  readonly cenario: Cenario;
  readonly cache_prefixo: CachePrefixo | "preparo"; /* preparo: the run that writes the cache, outside the summary */
  readonly cache_paginas: "unknown";                /* the OS page cache is neither dropped nor checked */
  readonly wall_s: number;
  readonly ttft_s: number;                          /* process start to the first byte of the reply */
  readonly prefill_s: number;
  readonly prefill_tok_s: number | null;            /* null with the cache: most of the prompt was not computed */
  readonly decode_s: number;
  readonly decode_tok_s: number | null;
  readonly rss_pico_bytes: number;
  readonly prompt_tokens: number;
  readonly tokens_gerados: number;
  readonly resposta_sha256: string;
  readonly cpus_permitidas: readonly string[] | null;
  readonly afinidade_verificada: boolean;
  readonly stats: Stats;
}

/** What is measured; an explicit --rodadas replaces the profile's own number. */
export function escolherPerfil(rapido: boolean, rodadas: string | undefined) {
  const cenarios: readonly Cenario[] = rapido ? ["curto"] : ["curto", "longo"];
  return { perfil: rapido ? "rapido" : "preciso", rodadas: inteiro(rodadas ?? (rapido ? "4" : "20"), "--rodadas", 1, 10_000),
    rodadas_explicitas: rodadas !== undefined, cenarios };
}

/** The models' order in a round: reversed on odd rounds, and rotated every two (A B, B A, B A, A B...). */
export function ordemDosModelos<T>(modelos: readonly T[], rodada: number): T[] {
  const giro = Math.floor(rodada / 2) % modelos.length;
  const ordem = [...modelos.slice(giro), ...modelos.slice(0, giro)];
  return rodada % 2 ? ordem.reverse() : ordem;
}

/** The longest run of the first words whose size, by `contar`, is at most `limite`. */
export async function ajustar(palavras: readonly string[], limite: number, contar: (texto: string) => Promise<number>):
    Promise<{ texto: string; tokens: number }> {
  let melhor = { texto: "", tokens: 0 }, baixo = 1, alto = palavras.length;
  while (baixo <= alto) {
    const meio = Math.floor((baixo + alto) / 2), texto = palavras.slice(0, meio).join(" "), tokens = await contar(texto);
    if (tokens <= limite) {
      melhor = { texto, tokens };
      baixo = meio + 1;
    } else alto = meio - 1;
  }
  if (!melhor.texto) throw new Error("nem uma palavra cabe no contexto com este prompt de sistema");
  return melhor;
}

const METRICAS = ["wall_s", "ttft_s", "prefill_s", "prefill_tok_s", "decode_s", "decode_tok_s", "rss_pico_bytes", "tokens_gerados"] as const;

export function resumir(amostras: readonly Amostra[]) {
  const grupos = new Map<string, Amostra[]>();
  for (const a of amostras) {
    if (a.cache_prefixo === "preparo") continue;
    const k = JSON.stringify([a.modelo, a.cenario, a.cache_prefixo]);
    grupos.set(k, [...(grupos.get(k) ?? []), a]);
  }
  return [...grupos.values()].map((g) => ({
    modelo: g[0]!.modelo, cenario: g[0]!.cenario, cache_prefixo: g[0]!.cache_prefixo, cache_paginas: "unknown", n: g.length,
    prompt_tokens: g[0]!.prompt_tokens,
    respostas_iguais: new Set(g.map((a) => a.resposta_sha256)).size === 1, /* greedy: false means something is wrong */
    metricas: Object.fromEntries(METRICAS.map((m) => {
      const xs = g.map((a) => a[m]).filter((x): x is number => x !== null);
      return [m, xs.length ? { p50: quantil(xs, 0.5), p95: quantil(xs, 0.95), n: xs.length } : null];
    })),
  }));
}

/** The one-CPU requirement is met only on Linux, when the pin was asked for and seen on every sample. */
export function resumirAfinidade(amostras: readonly Pick<Amostra, "afinidade_verificada">[], cpu: number | undefined,
    plataforma: string = process.platform) {
  const linux = plataforma === "linux", verificadas = linux ? amostras.filter((a) => a.afinidade_verificada).length : 0;
  const atendido = cpu !== undefined && amostras.length > 0 && verificadas === amostras.length;
  return { cpu: cpu ?? null, amostras: amostras.length, verificadas, requisito: atendido ? "atendido" : "nao_atendido",
    motivo: atendido ? null : !linux ? `1 thread sem afinidade: não há como validá-la em ${plataforma}` : cpu === undefined ? "1 thread sem afinidade: --cpu não foi pedida" : "a afinidade não foi verificada em todas as amostras" };
}

export async function benchmark(argv: readonly string[]): Promise<void> {
  const { values } = parseArgs({ args: [...argv], strict: true, options: {
    modelo: { type: "string", multiple: true }, sistema: { type: "string" }, saida: { type: "string" },
    rapido: { type: "boolean", default: false }, rodadas: { type: "string" }, tokens: { type: "string", default: "64" }, cpu: { type: "string" },
    texto: { type: "string", default: join(ROOT, "tests", "goldens", "eval-pt.txt") }, binario: { type: "string", default: BINARIO } } });
  if (!values.saida) throw new Error("passe --saida PASTA");
  const saida = resolve(values.saida), binario = resolve(values.binario!);
  if (existsSync(saida)) throw new Error(`${saida} já existe; use outra --saida`);
  const { cenarios, ...perfil } = escolherPerfil(values.rapido!, values.rodadas), { rodadas } = perfil;
  const tokens =inteiro(values.tokens!, "--tokens", 2, CONTEXTO / 2);
  const cpu = values.cpu === undefined ? undefined : inteiro(values.cpu, "--cpu", 0, 65_535);
  if (cpu !== undefined && process.platform !== "linux") throw new Error("--cpu usa o taskset e só existe no Linux");
  const modelos = lerModelos(values.modelo), sistema = lerSistema(values.sistema);
  const fonte = readFileSync(resolve(values.texto!), "utf8").split(/\s+/).filter(Boolean);
  if (!fonte.length) throw new Error("--texto vazio");
  await conferirFlags(binario);

  const tmp = mkdtempSync(join(tmpdir(), "smolmoe-benchmark-"));
  try {
    /* The same text for every model: the size that counts is the largest one. A prompt the CLI refuses is too long. */
    const contar = async (texto: string) => {
      let maior = 0;
      for (const m of modelos)
        maior = Math.max(maior, await contarPrompt(binario, m, sistema, texto, tmp).then((p) => p.tokens, (e: Error) => {
          if (/exceeds --context|prompt too long/.test(e.message)) return Number.POSITIVE_INFINITY;
          throw e;
        }));
      return maior;
    };
    const palavras = [INSTRUCAO];
    for (let i = 0, bytes = 0; bytes < 4 * CONTEXTO; ++i) {
      const p = fonte[i % fonte.length]!;
      palavras.push(p);
      bytes += Buffer.byteLength(p) + 1;
    }
    const limite = CONTEXTO - tokens - RESERVA;
    const textos: Partial<Record<Cenario, { texto: string; tokens: number }>> = {};
    for (const c of cenarios) textos[c] = await ajustar(c === "curto" ? palavras.slice(0, PALAVRAS_CURTO + 1) : palavras, limite, contar);
    if (textos.longo && textos.longo.tokens < 0.95 * limite) throw new Error(`o cenário longo só chegou a ${textos.longo.tokens} de ${limite} tokens; use outro --texto`);

    mkdirSync(saida, { recursive: true });
    const amostrasArq = join(saida, "amostras.jsonl"), amostras: Amostra[] = [];
    const cabecalho = {
      inicio: new Date().toISOString(), maquina: maquina(), binario, binario_sha256: sha256File(binario),
      modelos: modelos.map((m) => ({ ...m, ...hashesDoModelo(m) })), sistema_sha256: shaTexto(sistema),
      ...perfil, contexto: CONTEXTO, threads: 1, tokens_de_resposta: tokens,
      cenarios: Object.fromEntries(cenarios.map((c) => [c, { tokens_no_maior_prompt: textos[c]!.tokens, texto_sha256: shaTexto(textos[c]!.texto) }])),
    };

    const medir = async (rodada: number, m: Modelo, cenario: Cenario, cache_prefixo: Amostra["cache_prefixo"]) => {
      /* The interactive chat, because --prefix-cache exists only there; one message through a pipe, then /sair. */
      const cache = cache_prefixo === "frio" ? [] : ["--prefix-cache", join(tmp, `${m.alias}.kv`)];
      const { stdout, stats, wall_s, primeiro_byte_s, cpus_permitidas } = await gerar(binario,
        ["--interactive", ...argsComuns(m, sistema, tokens), ...cache], tmp,
        { entrada: `${textos[cenario]!.texto}\n/sair\n`, cpu });
      const nome = `${m.alias} ${cenario} ${cache_prefixo}`;
      const esperado = { frio: undefined, preparo: "gravado", quente: "carregado" }[cache_prefixo];
      if (stats.prefix_cache !== esperado || stats.system_kv !== "off")
        throw new Error(`${nome}: cache de prefixo ${stats.prefix_cache ?? "desligado"}, system_kv ${stats.system_kv}`);
      if (!stats.generated_tokens || primeiro_byte_s === null) throw new Error(`${nome}: nenhuma resposta`);
      const a: Amostra = {
        ordem: amostras.length, rodada, modelo: m.alias, cenario, cache_prefixo, cache_paginas: "unknown",
        wall_s, ttft_s: primeiro_byte_s, prefill_s: stats.prefill_seconds,
        prefill_tok_s: cache_prefixo === "frio" ? stats.prefill_tokens_per_second : null,
        decode_s: stats.decode_seconds, decode_tok_s: stats.decode_tokens_per_second || null,
        rss_pico_bytes: stats.rss_peak_bytes, prompt_tokens: stats.prompt_tokens, tokens_gerados: stats.generated_tokens,
        resposta_sha256: shaTexto(stdout), cpus_permitidas, afinidade_verificada: afinidadeVerificada(cpus_permitidas, cpu), stats,
      };
      amostras.push(a);
      appendFileSync(amostrasArq, paraJsonl([a]));
      console.error(`${rodada} ${nome}: ${wall_s.toFixed(2)} s`);
    };

    for (const m of modelos) await medir(-1, m, "curto", "preparo");
    for (let rodada = 0; rodada < rodadas; ++rodada)
      for (const cenario of cenarios)
        for (const cache of rodada % 2 ? (["quente", "frio"] as const) : (["frio", "quente"] as const))
          for (const m of ordemDosModelos(modelos, rodada)) await medir(rodada, m, cenario, cache);

    const afinidade = resumirAfinidade(amostras.filter((a) => a.cache_prefixo !== "preparo"), cpu);
    writeFileSync(join(saida, "resumo.json"), `${JSON.stringify({ ...cabecalho, afinidade, resumo: resumir(amostras) }, null, 2)}\n`);
    console.log(`${amostras.length} execuções em ${saida}; requisito de afinidade: ${afinidade.requisito}`);
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
}

if (import.meta.main) await principal("benchmark", benchmark);
