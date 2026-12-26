#!/usr/bin/env bun
/**
 * Every manual in one file, manuais/todos.smman (make manuais-todos):
 *   bun scripts/manuais/todos.ts TLDR_DIR FONTES_DIR OUT [--sem-baixar]
 * tldr-pages comes first: on a system of its own, another source only adds a command that it lacks. SQL Server and
 * PostgreSQL have platforms of their own. The format is SMMAN2 (gen.ts), with each page's source.
 */
import { readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { fold } from "../cmdcheck/livro";
import { chaveDe, lerCheat, lerMicrosoft, lerPostgres, textoPlano } from "./extrair";
import { baixarTodas, FONTES } from "./fontes";
import { commitDe, type Entrada, gerar, lerTldr, ordenarEntradas, palavrasDoPortugues, PLATAFORMAS, PALAVRAS, PONTOS, TODAS_PLATAFORMAS } from "./gen";
import { GLOSSARIO_SQL } from "./glossario-sql";
import { lerPagina, type Pagina } from "./tldr";

export const CREDITO = { microsoft: "Microsoft Learn", postgres: "documentação do PostgreSQL", cheat: "cheat/cheatsheets", proprio: "smolmoe" } as const;

const CHAVE = /^[a-z0-9][a-z0-9._+-]{1,62}$/;
/* A Windows command that is also an everyday word of the tldr's descriptions ("list", "add", "format": most are
 * subcommands of diskpart and diskshadow) would be found in questions that do not ask for it. */
export const COMUM = 20;

const ler = (...p: string[]) => readFileSync(join(...p), "utf8");
const arquivos = (dir: string, fim: string) => readdirSync(dir).filter((x) => x.endsWith(fim)).sort();

function entrada(chave: string, plataforma: Entrada["plataforma"], pagina: Pagina, fonte: string): Entrada[] {
  return CHAVE.test(chave) ? [{ chave, plataforma, pagina: { ...pagina, nome: chave }, traduzida: false, fonte }] : [];
}

export function palavrasInglesas(entradas: readonly Entrada[]): Map<string, number> {
  const n = new Map<string, number>();
  for (const e of entradas) for (const x of e.pagina.exemplos)
    for (const w of fold(x.descricao).split(/[^a-z0-9]+/)) if (w) n.set(w, (n.get(w) ?? 0) + 1);
  return n;
}

/* The subcommands that only show something go first: they are what a question that names none gets. */
const soLe = (e: Entrada) => /-(?:list|query|status|enum|show|get)\b/.test(e.chave);

/** A command with subcommand pages but no example of its own ("vssadmin") shows the first example of each. */
export function comPais(paginas: readonly Entrada[]): Entrada[] {
  const chaves = new Set(paginas.map((e) => e.chave));
  const filhos = new Map<string, Entrada[]>();
  for (const e of paginas) {
    const primeira = e.pagina.exemplos[0]!.comando.toLowerCase().split(/\s+/)[0]!; /* "manage-bde" of manage-bde-status */
    if (!chaves.has(primeira) && e.chave.startsWith(`${primeira}-`)) filhos.set(primeira, [...(filhos.get(primeira) ?? []), e]);
  }
  return [...paginas, ...[...filhos].map(([chave, fs]): Entrada => ({ ...fs[0]!, chave,
    pagina: { nome: chave, descricao: "", exemplos: [...fs.filter(soLe), ...fs.filter((f) => !soLe(f))].map((f) => f.pagina.exemplos[0]!) } }))];
}

/* Examples that are wrong in the source (a task name with a space and no quotes). */
const DEFEITUOSOS = new Set(["schtasks /change /tn Virus Check /tr C:\\VirusCheck2.exe"]);

function semDefeitos(p: Pagina): Pagina | null {
  const exemplos = p.exemplos.filter((x) => !DEFEITUOSOS.has(x.comando));
  return exemplos.length ? { ...p, exemplos } : null;
}

function lerWindows(raiz: string): Entrada[] {
  const dir = join(raiz, FONTES.windows.pasta, "WindowsServerDocs", "administration", "windows-commands");
  return comPais(arquivos(dir, ".md").flatMap((x) => {
    const lida = lerMicrosoft(ler(dir, x), "windows"), p = lida && semDefeitos(lida);
    return p ? entrada(x.slice(0, -3).toLowerCase(), "windows", p, CREDITO.microsoft) : [];
  }));
}

function lerPowerShell(raiz: string): Entrada[] {
  const dir = join(raiz, FONTES.powershell.pasta, "reference", "7.5");
  return readdirSync(dir).sort().flatMap((m) => arquivos(join(dir, m), ".md").flatMap((x) => {
    const p = /^[A-Z]\w+-\w+\.md$/.test(x) ? lerMicrosoft(ler(dir, m, x), "powershell") : null;
    return p ? entrada(x.slice(0, -3).toLowerCase(), "windows", p, CREDITO.microsoft) : [];
  }));
}

function lerSqlServer(raiz: string): Entrada[] {
  const docs = join(raiz, FONTES.sqlserver.pasta, "docs");
  const includes = new Map(arquivos(join(docs, "includes"), ".md")
    .map((x) => [x.toLowerCase(), textoPlano(ler(docs, "includes", x).replace(/^\uFEFF?---[\s\S]*?\n---/, ""))]));
  const pastas = [...["statements", "functions", "queries", "language-elements", "database-console-commands", "data-types", "xml"]
    .map((x) => join(docs, "t-sql", x)), ...["objects", "procedures"].map((x) =>
    join(docs, "relational-databases", x === "objects" ? "system-dynamic-management-objects" : "system-stored-procedures"))];
  const lidas = pastas.flatMap((dir) => arquivos(dir, ".md").flatMap((x) => {
    /* The thousand system procedures: only the ones with a real example. */
    const p = lerMicrosoft(ler(dir, x), "tsql", includes, dir.includes("t-sql"));
    if (!p) return [];
    return [{ p, pelo: chaveDe(p.nome), arquivo: x.slice(0, -3).replace(/-transact-sql/, "").replace(/^(sp|xp)-/, "$1_") }];
  }));
  /* "ALTER INDEX (Selective XML Indexes)" is not the page of ALTER INDEX: of the files with one title, the plainest
   * name keeps it and the others go by their file's. */
  const dono = new Map<string, string>();
  for (const x of lidas) if (!dono.has(x.pelo) || x.arquivo.length < dono.get(x.pelo)!.length) dono.set(x.pelo, x.arquivo);
  return lidas.flatMap((x) => entrada(CHAVE.test(x.pelo) && dono.get(x.pelo) === x.arquivo ? x.pelo : x.arquivo, "sqlserver", x.p, CREDITO.microsoft));
}

function lerPg(raiz: string): Entrada[] {
  const dir = join(raiz, FONTES.postgres.pasta, "doc", "src", "sgml", "ref");
  return arquivos(dir, ".sgml").flatMap((x) => {
    const p = lerPostgres(ler(dir, x));
    return p ? entrada(chaveDe(p.nome), "postgres", p, CREDITO.postgres) : [];
  });
}

function lerCheats(raiz: string): Entrada[] {
  const dir = join(raiz, FONTES.cheat.pasta);
  return readdirSync(dir, { withFileTypes: true }).filter((x) => x.isFile()).flatMap((x) => {
    const p = lerCheat(x.name, ler(dir, x.name));
    return p ? entrada(x.name.toLowerCase(), "common", p, CREDITO.cheat) : [];
  });
}

/** Pages written here, in Portuguese and tldr's format, for commands that no free source covers. */
function lerProprios(): Entrada[] {
  return (["linux", "windows", "sqlserver", "postgres", "common"] as const).flatMap((plataforma) => {
    const dir = join(import.meta.dir, "proprios", plataforma);
    return arquivos(dir, ".md").flatMap((x) => {
      const p = lerPagina(ler(dir, x));
      if (!p) throw new Error(`${x}: página sem exemplos`);
      return entrada(x.slice(0, -3), plataforma, p, CREDITO.proprio).map((e) => ({ ...e, traduzida: true }));
    });
  });
}

/** Later lists only add what the earlier ones lack; a common/ or linux/ addition gives way to any page of the name. */
export function somar(...listas: readonly (readonly Entrada[])[]): Entrada[] {
  const out: Entrada[] = [], tem = new Set<string>(), nomes = new Set<string>();
  for (const lista of listas) {
    const novas = lista.filter((e) => {
      const id = `${e.plataforma}/${e.chave}`;
      if (tem.has(id) || (out.length && (e.plataforma === "common" || e.plataforma === "linux") && nomes.has(e.chave))) return false;
      tem.add(id);
      return true;
    });
    for (const e of novas) if ((PLATAFORMAS as readonly string[]).includes(e.plataforma)) nomes.add(e.chave);
    out.push(...novas);
  }
  return ordenarEntradas(out);
}

export function lerTodos(tldr: string, raiz: string): Entrada[] {
  const base = lerTldr(tldr, TODAS_PLATAFORMAS), ingles = palavrasInglesas(base);
  const rara = (e: Entrada) => (ingles.get(e.chave) ?? 0) < COMUM;
  return somar(base, lerProprios(), lerPowerShell(raiz), lerWindows(raiz).filter(rara),
    lerCheats(raiz).filter(rara), lerSqlServer(raiz), lerPg(raiz));
}

async function main(): Promise<void> {
  const args = process.argv.slice(2), [tldr, raiz, saida] = args.filter((x) => !x.startsWith("--"));
  if (!tldr || !raiz || !saida) throw new Error("uso: bun scripts/manuais/todos.ts TLDR_DIR FONTES_DIR SAIDA [--sem-baixar]");
  if (!args.includes("--sem-baixar")) await baixarTodas(raiz);
  const entradas = lerTodos(tldr, raiz);
  writeFileSync(saida, gerar(entradas, commitDe(tldr), palavrasDoPortugues(tldr), PONTOS, PALAVRAS, { glossario: GLOSSARIO_SQL }));
  const conta = new Map<string, number>();
  for (const e of entradas) {
    const k = `${e.fonte ?? "tldr-pages"} / ${e.plataforma}`;
    conta.set(k, (conta.get(k) ?? 0) + 1);
  }
  console.error(`${entradas.length} páginas, ${entradas.reduce((n, e) => n + e.pagina.exemplos.length, 0)} exemplos`);
  for (const [k, n] of [...conta].sort((a, b) => b[1] - a[1])) console.error(`  ${n}\t${k}`);
}

if (import.meta.main) await main();
