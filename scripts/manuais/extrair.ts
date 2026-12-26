/**
 * Readers of the manuals that are not tldr-pages: Microsoft's Markdown (Windows commands, PowerShell, Transact-SQL),
 * PostgreSQL's SGML and the cheat/cheatsheets files. Each gives pages in tldr's shape: a name, a
 * description, and examples of one description and ONE command line, since the .smman and the prompt have one line per
 * command. A block that cannot become one line without changing what it does is left out, never cut.
 */
import type { Exemplo, Pagina } from "./tldr";

export const COMANDO_MAX = 400;    /* longer examples crowd the prompt of a small model */
export const DESCRICAO_MAX = 160;

const semControle = (s: string) => s.replace(/[\u0000-\u001f\u007f\s]+/g, " ").trim();

function exemplo(descricao: string, comando: string): Exemplo | null {
  const d = resumir(descricao), c = semControle(comando);
  if (!d || !c || c.length > COMANDO_MAX || c.includes("```") || d.includes("```")) return null;
  return { descricao: d, comando: c, forma: c };
}

/** The first sentence, without the "type:" that introduces a block, at most DESCRICAO_MAX characters. */
export function resumir(texto: string): string {
  const t = semControle(texto).replace(/[,;]?\s*(?:you (?:can|could) )?(?:type|enter|use|run)(?: the following(?: command)?)?\s*:\s*$/i, "")
    .replace(/^(?:The following|This) (?:code )?example (?:shows how to |demonstrates how to )?/i, "").replace(/^To (?=[a-z])/, "");
  const frase = /^(.+?[.:])(?=\s+[A-Z(]|$)/.exec(t)?.[1] ?? t;
  const s = frase.replace(/[.:]\s*$/, "").trim();
  if (/^\S*[._]\S/.test(s) && s.length <= DESCRICAO_MAX) return s; /* a name, like sys.dm_exec_requests */
  if (s.length <= DESCRICAO_MAX) return s && s[0]!.toUpperCase() + s.slice(1);
  const corte = s.slice(0, DESCRICAO_MAX);
  return corte[0]!.toUpperCase() + corte.slice(1, Math.max(1, corte.lastIndexOf(" "))) + "...";
}

/* ---- SQL -------------------------------------------------------------------------------------------------------- */

/** Removes -- and nested block comments; quotes ('...', "...", [...], $tag$...$tag$) are kept as they are. Line breaks
 * inside a quoted text are part of the value: null, since joining the lines would change it. */
export function semComentarios(sql: string): string | null {
  let out = "";
  for (let i = 0; i < sql.length;) {
    const c = sql[i]!;
    if (sql.startsWith("--", i)) {
      while (i < sql.length && sql[i] !== "\n") ++i;
      continue;
    }
    if (sql.startsWith("/*", i)) {
      let nivel = 0;
      do {
        if (sql.startsWith("/*", i)) { ++nivel; i += 2; }
        else if (sql.startsWith("*/", i)) { --nivel; i += 2; }
        else ++i;
      } while (nivel && i < sql.length);
      if (nivel) return null;
      out += " ";
      continue;
    }
    const dolar = c === "$" ? /^\$(?:[A-Za-z_]\w*)?\$/.exec(sql.slice(i))?.[0] : undefined;
    const fecha = dolar ?? (c === "'" || c === '"' ? c : c === "[" ? "]" : undefined);
    if (fecha) {
      const fim = sql.indexOf(fecha, i + (dolar ? dolar.length : 1));
      if (fim < 0) return null;
      const trecho = sql.slice(i, fim + fecha.length);
      /* a function body in $$ is code: its own comments and lines are not looked into */
      if (trecho.includes("\n")) return null;
      out += trecho;
      i = fim + fecha.length;
      continue;
    }
    out += c;
    ++i;
  }
  return out;
}

const PRIMEIRO_DO_LOTE = /^(?:CREATE|ALTER|CREATE\s+OR\s+ALTER)\s+(?:PROC|PROCEDURE|VIEW|FUNCTION|TRIGGER|SCHEMA|DEFAULT|RULE)\b/i;

/** SQL in one line. GO (sqlcmd's batch separator) needs a line of its own, so batches are joined with ";" and a
 * leading USE goes away; null when a statement that must open its batch would stop being the first. */
export function sqlEmUmaLinha(bloco: string): string | null {
  const limpo = semComentarios(bloco.replace(/\r/g, ""));
  if (limpo === null || /^\s*GO\s+\d+\s*$/im.test(limpo) || /^\s*(?::|\\)\w/m.test(limpo)) return null;
  const lotes = limpo.split(/^\s*GO\s*;?\s*$/im).map(semControle).filter((x) => x && !/^USE\s+\S+\s*;?$/i.test(x))
    .map((x) => x.replace(/^USE\s+[\w[\]]+\s*;\s*/i, ""));
  if (!lotes.length || lotes.slice(1).some((x) => PRIMEIRO_DO_LOTE.test(x))) return null;
  if (lotes.length > 1 && lotes.some((x) => PRIMEIRO_DO_LOTE.test(x) || /^DECLARE\b/i.test(x))) return null;
  return lotes.map((x) => (x.endsWith(";") ? x : `${x};`)).join(" ");
}

/* ---- Microsoft's Markdown ----------------------------------------------------------------------------------------- */

export type Dialeto = "windows" | "powershell" | "tsql";

/** Markdown inline -> plain text. An [!INCLUDE] is the text of its file (includes), or its label. */
export function textoPlano(md: string, includes: ReadonlyMap<string, string> = new Map()): string {
  return semControle(md
    .replace(/\[!INCLUDE\s*\[([^\]]*)\]\(([^)]*)\)\]/gi, (_, rotulo: string, alvo: string) =>
      includes.get(alvo.split("/").pop()!.toLowerCase()) ?? rotulo.replace(/-md$/, ""))
    .replace(/!?\[([^\]]*)\]\([^)]*\)/g, "$1").replace(/<a [^>]*>|<\/a>|<br\s*\/?>/gi, " ")
    .replace(/(\*\*|__)(.+?)\1/g, "$2").replace(/(^|\W)\*([^*\s][^*]*)\*(?=\W|$)/g, "$1$2").replace(/`([^`]*)`/g, "$1")
    .replace(/\\([_*<>[\]#])/g, "$1"));
}

/** One PowerShell or cmd command, or null when the block has more than one (or a splat, a script or only output). */
export function comandoUnico(bloco: string, dialeto: "windows" | "powershell"): string | null {
  let linhas = bloco.replace(/\r/g, "").split("\n").map((l) => l.trimEnd()).filter((l) => l.trim());
  const PROMPT = /^\s*(?:PS\s*(?:[A-Z]:\\[^>]*|[^>\s]*)?>|[A-Z]:\\[^>]*>)\s*/i;
  if (linhas.some((l) => PROMPT.test(l))) { /* what has no prompt is the command's output, or its continuation */
    const i = linhas.findIndex((l) => PROMPT.test(l));
    if (linhas.filter((l) => PROMPT.test(l)).length > 1 || i > 0) return null;
    let fim = 1;
    while (fim < linhas.length && /(?:[|,`{(]|>>)\s*$/.test(linhas[fim - 1]!)) ++fim;
    linhas = [linhas[0]!.replace(PROMPT, ""), ...linhas.slice(1, fim).map((l) => l.replace(/^\s*>>\s*/, ""))];
  }
  linhas = linhas.filter((l) => !/^\s*(?:#|rem\b|::)/i.test(l));
  if (!linhas.length) return null;
  const continua = dialeto === "powershell" ? /(?:\||,|`)\s*$/ : /\^\s*$/;
  for (const l of linhas.slice(0, -1)) if (!continua.test(l)) return null;
  const c = linhas.map((l, i) => (i < linhas.length - 1 ? l.replace(/[`^]\s*$/, "") : l).trim()).join(" ");
  /* A comment at the end would be harmless; one in the middle would swallow the joined rest. */
  return linhas.length > 1 && dialeto === "powershell" && / #/.test(c) ? null : c;
}

const titulo = (s: string) => s.replace(/^#+\s*/, "").replace(/^(?:Example\s+\d+\s*[:.-]?|[A-Z]{1,2}\.|\d+\.)\s*/i, "").trim();

function frontmatter(md: string): { meta: Map<string, string>; corpo: string } {
  const m = /^\uFEFF?---\r?\n([\s\S]*?)\r?\n---\r?\n/.exec(md);
  const meta = new Map<string, string>();
  for (const l of (m?.[1] ?? "").split(/\r?\n/)) {
    const kv = /^(\w[\w .-]*):\s*(.*)$/.exec(l);
    if (kv) meta.set(kv[1]!, kv[2]!.replace(/^(["'])(.*)\1$/, "$2").trim());
  }
  return { meta, corpo: m ? md.slice(m[0].length) : md };
}

/** A page of Microsoft Learn. The examples are the code blocks under a heading with "Example"; a Windows command
 * or statement without one gives its syntax, when short (sintaxeServe). */
export function lerMicrosoft(md: string, dialeto: Dialeto, includes: ReadonlyMap<string, string> = new Map(),
  sintaxeServe = true): Pagina | null {
  const { meta, corpo } = frontmatter(md);
  const linhas = corpo.split(/\r?\n/);
  const nome = textoPlano(meta.get("title") ?? linhas.find((l) => /^# /.test(l))?.slice(2) ?? "", includes);
  if (!nome) return null;
  const exemplos: Exemplo[] = [];
  const vistos = new Set<string>();
  let secao = 0, cabecalho = "", paragrafo: string[] = [], anterior = "", sintaxe: string[] = [], naSintaxe = false;
  let primeiro = "", sinopse = false;
  for (let i = 0; i < linhas.length; ++i) {
    const l = linhas[i]!;
    const cerca = /^\s*```+\s*([\w-]*)/.exec(l);
    if (cerca) {
      const bloco: string[] = [];
      while (++i < linhas.length && !/^\s*```/.test(linhas[i]!)) bloco.push(linhas[i]!);
      const texto = bloco.join("\n"), lingua = cerca[1]!.toLowerCase();
      if (naSintaxe) sintaxe.push(texto);
      if (secao && !/^(?:output|syntaxsql|xml|json|console-output|csharp|vb|yaml|text)$/.test(lingua)) {
        const cmd = dialeto === "tsql" ? sqlEmUmaLinha(texto) : comandoUnico(texto, dialeto);
        const frase = paragrafo.length ? paragrafo.join(" ") : anterior;
        const x = cmd && exemplo(textoPlano(cabecalho || frase, includes) || primeiro, cmd);
        if (x && !vistos.has(x.comando)) {
          vistos.add(x.comando);
          exemplos.push(x);
          cabecalho = ""; /* a second block under the same heading is described by its own paragraph */
        }
      }
      paragrafo = [];
      continue;
    }
    const h = /^\s*(#{1,6})\s+(.*)$/.exec(l);
    if (h) {
      const nivel = h[1]!.length;
      if (/\bexamples?\b/i.test(h[2]!) && !(secao && nivel > secao)) secao = nivel;
      else if (secao && nivel <= secao) secao = 0;
      cabecalho = secao && nivel > secao ? titulo(l.trim()) : "";
      naSintaxe = /^syntax$/i.test(h[2]!.trim());
      sinopse = /^synopsis$/i.test(h[2]!.trim());
      paragrafo = [];
      anterior = "";
      continue;
    }
    if (!l.trim()) {
      if (paragrafo.length) anterior = paragrafo.join(" ");
      paragrafo = [];
    } else if (!/^\s*(?:>|\||<a |:::|\[!)/.test(l)) {
      paragrafo.push(l.replace(/^\s*[-*]\s+/, ""));
      if (!primeiro || sinopse) { primeiro = primeiro && !sinopse ? primeiro : l.trim(); sinopse = false; }
    }
  }
  const descricao = resumir(textoPlano(dialeto === "powershell" ? primeiro : meta.get("description") || primeiro, includes)
    .replace(/^(?:Reference article|A description)(?: for| of) .*?,? (?:which|that) (?:lets you )?/i, ""));
  if (!exemplos.length && sintaxeServe && dialeto !== "powershell") {
    const uma = sintaxe.length !== 1 ? null : dialeto === "tsql" ? sintaxe[0]!.replace(/^\s*--.*$/gm, "")
      : /\S.*\n\s*\S/.test(sintaxe[0]!.trim()) ? null : sintaxe[0]!;
    const x = uma && exemplo(descricao || nome, uma);
    if (x) exemplos.push(x);
  }
  return exemplos.length ? { nome, descricao, exemplos } : null;
}

/** "ALTER INDEX (Transact-SQL)" -> "alter-index", "sys.dm_exec_requests (Transact-SQL)" -> "sys.dm_exec_requests". */
export function chaveDe(nome: string): string {
  return nome.replace(/\s*\([^)]*\)/g, "").replace(/\s+(?:statement|command)s?$/i, "").replace(/^sys\.(?=sp_|xp_)/i, "").trim().toLowerCase()
    .replace(/\s+/g, "-");
}

/* ---- PostgreSQL's SGML ------------------------------------------------------------------------------------------ */

const ENTIDADES: Readonly<Record<string, string>> = { lt: "<", gt: ">", amp: "&", quot: '"', apos: "'", nbsp: " ", mdash: "-", ndash: "-" };

function sgml(s: string): string {
  return s.replace(/<!--[\s\S]*?-->/g, "").replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, (_, t: string) => t.replace(/&/g, "&amp;").replace(/</g, "&lt;"))
    .replace(/<xref\s+linkend="(?:sql-)?([^"]*)"[^>]*>/g, (_, x: string) => x.replace(/-/g, " ").toUpperCase())
    .replace(/<[^>]*>/g, "").replace(/&(\w+);/g, (t, e: string) => ENTIDADES[e] ?? t);
}

/** Removes the psql table that ends a block: a header with "|" exactly where the ---+--- line below has "+", right after
 * a finished statement. If anything but its rows follows (more SQL, for one), the block stays as it is. */
function semTabelaPsql(bloco: string): string {
  const linhas = bloco.split(/\r?\n/);
  for (let i = 1; i < linhas.length; ++i) {
    const regua = linhas[i]!.trimEnd(), cabecalho = linhas[i - 1]!;
    if (!/^-+(?:\+-+)+$/.test(regua) || !/^\s/.test(cabecalho)) continue;
    const colunas = [...regua].flatMap((c, k) => (c === "+" ? [k] : []));
    const alinhada = (l: string) => colunas.every((k) => l[k] === "|");
    const antes = linhas.slice(0, i - 1).join("\n");
    if (alinhada(cabecalho) && /;\s*$/.test(antes) &&
      linhas.slice(i + 1).every((l) => alinhada(l) || /^\s*(?:\.{3}|\(\d+ rows?\))?\s*$/.test(l))) return antes;
  }
  return bloco;
}

/** A page of doc/src/sgml/ref: only the SQL statements (the programs, like pg_dump, are in tldr-pages). */
export function lerPostgres(fonte: string): Pagina | null {
  if (!/<refmiscinfo>SQL - Language Statements<\/refmiscinfo>/.test(fonte)) return null;
  const nome = sgml(/<refname>([\s\S]*?)<\/refname>/.exec(fonte)?.[1] ?? "").trim();
  const descricao = resumir(sgml(/<refpurpose>([\s\S]*?)<\/refpurpose>/.exec(fonte)?.[1] ?? ""));
  const exemplos: Exemplo[] = [];
  for (const s of fonte.matchAll(/<refsect1[^>]*>\s*<title>(?:Examples?|Usage)<\/title>([\s\S]*?)<\/refsect1>/g)) {
    let frase = "";
    for (const p of s[1]!.matchAll(/([\s\S]*?)<(programlisting|screen)>([\s\S]*?)<\/\2>/g)) {
      const t = semControle(sgml(p[1]!.split(/<para>/).pop()!));
      if (/\w{2}/.test(t)) frase = t;
      const cmd = p[2] === "programlisting" ? sqlEmUmaLinha(semTabelaPsql(sgml(p[3]!))) : null;
      const x = cmd && exemplo(frase || descricao, cmd);
      if (x) exemplos.push(x);
    }
  }
  if (!exemplos.length) { /* the statement's syntax, when it is short */
    const x = exemplo(descricao, sgml(/<synopsis>([\s\S]*?)<\/synopsis>/.exec(fonte)?.[1] ?? ""));
    if (x) exemplos.push(x);
  }
  return nome && exemplos.length ? { nome, descricao, exemplos } : null;
}

/* ---- cheat/cheatsheets -------------------------------------------------------------------------------------------- */

/** "# description" lines, then one command; blocks are apart by blank lines. */
export function lerCheat(nome: string, texto: string): Pagina | null {
  const corpo = texto.replace(/\r/g, "").replace(/^---\n[\s\S]*?\n---\n/, "");
  const exemplos: Exemplo[] = [];
  for (const bloco of corpo.split(/\n\s*\n/)) {
    const linhas = bloco.split("\n").filter((l) => l.trim());
    const n = linhas.findIndex((l) => !/^\s*#/.test(l));
    if (n < 1 || n !== linhas.length - 1) continue;
    const d = linhas[0]!.replace(/^\s*#+\s*/, "").replace(/\s*-?\s*Parameters:?\s*$/i, "");
    const x = exemplo(d, linhas[n]!);
    if (x) exemplos.push(x);
  }
  return exemplos.length ? { nome, descricao: "", exemplos } : null;
}

