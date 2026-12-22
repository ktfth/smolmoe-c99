#!/usr/bin/env bun
/**
 * Turns tldr-pages into the manuals file the chat reads (--manuais, src/tldr.c):
 *   bun scripts/manuais/gen.ts TLDR_DIR OUT
 * TLDR_DIR is a clone of https://github.com/tldr-pages/tldr (make manuais pins
 * the commit). The pages of common/, linux/ and windows/ go in, with the
 * Portuguese descriptions of pages.pt_BR/ where they line up (tldr.ts).
 *
 * The file is text, one record per line, everything the C side needs already
 * worked out (stems and weights come from here, the command book's stemmer):
 *   SMMAN1 <tab> commit <tab> pages <tab> examples <tab> stems <tab> glossary <tab> stopwords <tab> task points
 *          <tab> task words     (the search by task's thresholds: points in thousandths, different words)
 *   !stopword                      sorted (strcmp)
 *   ~stem <tab> weight             sorted; weight in thousandths: 1000 * ln(1 + examples / examples with it)
 *   =pt-stem <tab> en-stem ...     sorted: the glossary (glossario.ts), stemmed
 *   @name <tab> platform <tab> flags <tab> description
 *                                  sorted by name, then common, linux, windows; flags: n (found by its
 *                                  name in a question), t (Portuguese descriptions)
 *   -stem stem ... <tab> description    an example of the page above
 *   <tab>command                        its command line
 * SMMAN2 (todos.ts: several sources in one file) has one more field in the page record, the source, before the
 * description; and pages of PLATAFORMAS_CITADAS.
 */
import { existsSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { fold, STOP, stem } from "../cmdcheck/livro";
import { EN_STOP, GLOSSARIO } from "./glossario";
import { KALI } from "./kali";
import { type Pagina, lerPagina, traduzir } from "./tldr";

export const PLATAFORMAS = ["common", "linux", "windows"] as const;
/* Found only when the question names them ("no android", "no postgres"): src/tldr.c, asked_platform(). */
export const PLATAFORMAS_CITADAS = ["android", "osx", "freebsd", "openbsd", "netbsd", "sunos", "dos", "cisco-ios",
  "sqlserver", "postgres"] as const;
export const TODAS_PLATAFORMAS = [...PLATAFORMAS, ...PLATAFORMAS_CITADAS] as const;
export type Plataforma = (typeof TODAS_PLATAFORMAS)[number];

/* Page names that are also everyday Portuguese words: a question that says them does not ask for the command
 * ("o tempo", "a data", "como" is not `como`). They are still found by the words of their examples. */
const PT_COMUNS = new Set(("para como mais casa sobre tudo hora dia data ano vez bem bom site rede porta senha nome " +
  "lista arquivo pasta disco memoria sistema processo usuario programa linha texto tela imagem video som jogo mapa " +
  "foto tempo hoje agora ola oi sim nao ver fazer ter ser ir dar pode quer deve fica mesmo outro novo grande alto " +
  "baixo certo livre cheio aberto rapido lento base cor caso ponto forma modo tipo parte lado meio fim teste erro " +
  "valor conta banco loja mesa papel cola copia corte volume menu fala pode bom dica ajuda help top time date free " +
  "who what when where which why how you yes no all " +
  /* English words a Portuguese question uses as nouns ("o hash", "o host"), not to name the command */
  "host hash file http https mail link test install service login " +
  /* Portuguese words that are also page names and that the frequency rule below misses, because English uses them
   * too ("cache local"). Added after the adversary's review of 2026-12-20 (docs/DECISIONS.md, iteration 15). */
  "local").split(" "));

/** Page names that the tldr's own Portuguese descriptions use as ordinary words, outside code: at least 5 times and,
 * per word written, over 4 times as often as the English descriptions of the same pages ("nova", "todo", "do"). */
function git(dir: string, args: readonly string[]): string {
  const p = Bun.spawnSync(["git", "-C", dir, ...args]);
  if (p.exitCode !== 0) throw new Error(`git ${args.join(" ")} em ${dir} falhou (código ${p.exitCode})`);
  return p.stdout.toString();
}

/** The page files of a tldr folder: in a clone, only the ones git tracks (an untracked or ignored file is not the
 * pinned commit's); outside a clone (the tests' fixture), every .md. Paths like "pages/common/tar.md". */
export function paginasDe(dir: string, plataformas: readonly Plataforma[] = PLATAFORMAS): ReadonlySet<string> {
  if (existsSync(join(dir, ".git")))
    return new Set(git(dir, ["ls-files", "-z", "--", "pages", "pages.pt_BR"]).split("\0").filter((x) => x.endsWith(".md")));
  const out = new Set<string>();
  for (const sub of ["pages", "pages.pt_BR"])
    for (const p of plataformas) {
      const pasta = join(dir, sub, p);
      if (existsSync(pasta)) for (const x of readdirSync(pasta)) if (x.endsWith(".md")) out.add(`${sub}/${p}/${x}`);
    }
  return out;
}

/** The files of one folder of paginasDe, sorted. */
function arquivosEm(paginas: ReadonlySet<string>, sub: string, plataforma: string): string[] {
  const pre = `${sub}/${plataforma}/`;
  return [...paginas].filter((x) => x.startsWith(pre) && !x.slice(pre.length).includes("/")).map((x) => x.slice(pre.length)).sort();
}

export const PT_VEZES = 5;  /* palavrasDoPortugues: at least this many times in the Portuguese descriptions */
export const PT_RAZAO = 4;  /* and this many times as often, per word written, as in the English ones */

export function palavrasDoPortugues(dir: string, vezes = PT_VEZES, razao = PT_RAZAO): Set<string> {
  const paginas = paginasDe(dir);
  const contar = (sub: string, so?: ReadonlySet<string>) => {
    const n = new Map<string, number>();
    let total = 0;
    for (const p of PLATAFORMAS)
      for (const x of arquivosEm(paginas, sub, p)) {
        if (so && !so.has(`${p}/${x}`)) continue;
        for (const l of readFileSync(join(dir, sub, p, x), "utf8").split(/\r?\n/)) {
          if (!l.startsWith("- ") && !l.startsWith("> ")) continue;
          for (const w of fold(l.replace(/`[^`]*`/g, " ").replace(/<[^>]*>/g, " ")).split(/[^a-z0-9]+/)) {
            if (!w) continue;
            n.set(w, (n.get(w) ?? 0) + 1);
            ++total;
          }
        }
      }
    return { n, total };
  };
  const traduzidas = new Set(PLATAFORMAS.flatMap((p) => arquivosEm(paginas, "pages.pt_BR", p).map((x) => `${p}/${x}`)));
  const pt = contar("pages.pt_BR"), en = contar("pages", traduzidas);
  const out = new Set<string>();
  for (const [w, k] of pt.n)
    if (k >= vezes && k / pt.total > (razao * ((en.n.get(w) ?? 0) + 1)) / Math.max(1, en.total)) out.add(w);
  return out;
}
const NOME = /^[a-z0-9][a-z0-9._+-]*$/;

export interface Entrada {
  readonly chave: string; /* the file name: "git-commit", "nmap" */
  readonly plataforma: Plataforma;
  readonly pagina: Pagina;
  readonly traduzida: boolean;
  readonly fonte?: string; /* who the examples are credited to; tldr-pages when absent */
}

export function radicais(texto: string): string[] {
  const vistos = new Set<string>();
  for (const w of fold(texto).split(/[^a-z0-9]+/)) {
    if (w.length < 2 || STOP.has(w) || EN_STOP.has(w)) continue;
    vistos.add(stem(w));
  }
  return [...vistos];
}

export function buscavelPeloNome(chave: string, portugues: ReadonlySet<string> = new Set()): boolean {
  return chave.length >= 2 && NOME.test(chave) && !STOP.has(chave) && !PT_COMUNS.has(chave) && !portugues.has(chave);
}

/* The page an alias page points to: "netexec" is only "`tldr nxc`" (View documentation for the original command).
 * Its last word is the target; null when some example is a real command. */
export function alvoDoApelido(p: Pagina): string | null {
  if (!p.exemplos.length || !p.exemplos.every((x) => /^tldr\s/.test(x.comando))) return null;
  return p.exemplos[0]!.comando.trim().split(/\s+/).pop() ?? null;
}

/* An alias page takes its target's description and examples (the same platform's page, else common/, else
 * linux/); one whose target is missing, or is an alias too, is left out. */
export function resolverApelidos(entradas: readonly Entrada[]): Entrada[] {
  const por = new Map(entradas.map((e) => [`${e.plataforma}/${e.chave}`, e]));
  const out: Entrada[] = [];
  for (const e of entradas) {
    const alvo = alvoDoApelido(e.pagina);
    if (alvo === null) {
      out.push(e);
      continue;
    }
    const destino = [e.plataforma, "common", "linux"].map((p) => por.get(`${p}/${alvo}`))
      .find((d) => d && alvoDoApelido(d.pagina) === null);
    if (destino) out.push({ ...e, pagina: { ...destino.pagina, nome: e.chave }, traduzida: destino.traduzida });
  }
  return out;
}

export function ordenarEntradas(entradas: readonly Entrada[]): Entrada[] {
  const ordem = (p: Plataforma) => TODAS_PLATAFORMAS.indexOf(p);
  return [...entradas].sort((a, b) => (a.chave < b.chave ? -1 : a.chave > b.chave ? 1 : ordem(a.plataforma) - ordem(b.plataforma)));
}

export function lerTldr(dir: string, plataformas: readonly Plataforma[] = PLATAFORMAS): Entrada[] {
  const entradas: Entrada[] = [];
  const paginas = paginasDe(dir, plataformas);
  for (const plataforma of plataformas) {
    for (const arquivo of arquivosEm(paginas, "pages", plataforma)) {
      const en = lerPagina(readFileSync(join(dir, "pages", plataforma, arquivo), "utf8"));
      if (!en) continue;
      const ptArquivo = `pages.pt_BR/${plataforma}/${arquivo}`;
      const pt = paginas.has(ptArquivo) ? lerPagina(readFileSync(join(dir, ptArquivo), "utf8")) : null;
      const { pagina, traduzida } = traduzir(en, pt);
      entradas.push({ chave: arquivo.slice(0, -3), plataforma, pagina, traduzida });
    }
  }
  return ordenarEntradas(resolverApelidos(entradas));
}

/* Tabs and newlines would break the records. */
const linha = (s: string) => s.replace(/[\t\r\n]+/g, " ").trim();
const ordenar = (xs: Iterable<string>) => [...xs].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));

/* The search by task: a match worth less than this, or from one word of the question, is a chance hit. Set on the
 * full tldr by probing everyday and maintenance questions (docs/MANUAIS.md); a small file (the tests') needs
 * its own. */
export const PONTOS = 12000;
export const PALAVRAS = 2;

export function gerar(entradas: readonly Entrada[], commit: string, portugues: ReadonlySet<string> = new Set(),
  pontos = PONTOS, palavras = PALAVRAS, extra?: { readonly glossario: Readonly<Record<string, readonly string[]>> }): string {
  const porPagina = entradas.map((e) => e.pagina.exemplos.map((x) => radicais(x.descricao)));
  const exemplos = porPagina.flat();
  const df = new Map<string, number>();
  for (const r of exemplos) for (const s of r) df.set(s, (df.get(s) ?? 0) + 1);
  const glossario = new Map<string, Set<string>>();
  for (const [pt, ens] of [...Object.entries(GLOSSARIO), ...Object.entries(extra?.glossario ?? {})]) {
    const chave = stem(fold(pt));
    const alvo = glossario.get(chave) ?? new Set<string>();
    for (const en of ens) for (const s of radicais(en)) if (s !== chave) alvo.add(s);
    if (alvo.size) glossario.set(chave, alvo);
  }
  const radicaisOrdenados = ordenar(df.keys());
  const stop = ordenar(STOP);
  const out: string[] = [
    [extra ? "SMMAN2" : "SMMAN1", commit, entradas.length, exemplos.length, radicaisOrdenados.length, glossario.size, stop.length, pontos,
      palavras].join("\t"),
    ...stop.map((w) => `!${w}`),
    ...radicaisOrdenados.map((s) => `~${s}\t${Math.round(1000 * Math.log(1 + exemplos.length / df.get(s)!))}`),
    ...ordenar(glossario.keys()).map((k) => `=${k}\t${ordenar(glossario.get(k)!).join(" ")}`),
  ];
  entradas.forEach((e, p) => {
    const flags = (buscavelPeloNome(e.chave, portugues) ? "n" : "") + (e.traduzida ? "t" : "");
    out.push(`@${e.chave}\t${e.plataforma}\t${flags}\t${extra ? `${linha(e.fonte ?? "tldr-pages")}\t` : ""}${linha(e.pagina.descricao)}`);
    e.pagina.exemplos.forEach((x, i) => {
      out.push(`-${porPagina[p]![i]!.join(" ")}\t${linha(x.descricao)}`);
      out.push(`\t${linha(x.comando)}`);
    });
  });
  return out.join("\n") + "\n";
}

export function commitDe(dir: string): string {
  if (!existsSync(join(dir, ".git"))) return "desconhecido"; /* not a clone: git would answer for a parent repo */
  /* A changed tree is not that commit's pages: the header says so instead of naming the commit alone. Untracked
   * files are not read (paginasDe), so only tracked changes count. */
  const sujo = git(dir, ["status", "--porcelain", "--untracked-files=no"]).trim();
  return git(dir, ["rev-parse", "HEAD"]).trim() + (sujo ? "+modificado" : "");
}

function main(): void {
  const [dir, saida, pontos] = process.argv.slice(2);
  if (!dir || !saida) throw new Error("uso: bun scripts/manuais/gen.ts TLDR_DIR SAIDA [PONTOS]");
  const entradas = lerTldr(dir);
  writeFileSync(saida, gerar(entradas, commitDe(dir), palavrasDoPortugues(dir), pontos ? Number(pontos) : PONTOS));
  const nomes = new Set(entradas.map((e) => e.chave));
  const faltam = KALI.filter((k) => !nomes.has(k));
  const exemplos = entradas.reduce((n, e) => n + e.pagina.exemplos.length, 0);
  console.error(`${entradas.length} páginas, ${exemplos} exemplos, ${entradas.filter((e) => e.traduzida).length} com ` +
    `descrições em português; Kali: ${KALI.length - faltam.length} de ${KALI.length}` +
    (faltam.length ? ` (sem página: ${faltam.join(", ")})` : ""));
}

if (import.meta.main) main();
