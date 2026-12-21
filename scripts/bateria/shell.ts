/**
 * Just enough of a command line to grade a reply's command: the commands of a line (split at ; && || and cut at a
 * comment, quotes respected, pipelines kept whole), their words with the quotes taken off, and what a tar command
 * does with which archive.
 */

export type Shell = "powershell" | "posix";

/** The commands of one logical line: split at ;, && and || outside quotes, a comment (# at the start of a word,
 * outside quotes) dropped. A pipeline (a | b) stays one command: it is one thing the line does. */
export function invocacoes(linha: string): string[] {
  const out: string[] = [];
  let atual = "", aspa: string | null = null;
  for (let k = 0; k < linha.length; ++k) {
    const c = linha[k]!;
    if (aspa) {
      if (c === aspa) aspa = null;
      atual += c;
    } else if (c === '"' || c === "'") {
      aspa = c;
      atual += c;
    } else if (c === "#" && (k === 0 || /\s/.test(linha[k - 1]!))) {
      break;
    } else if (c === ";") {
      out.push(atual);
      atual = "";
    } else if ((c === "&" || c === "|") && linha[k + 1] === c) {
      out.push(atual);
      atual = "";
      ++k;
    } else {
      atual += c;
    }
  }
  out.push(atual);
  return out.map((s) => s.trim()).filter(Boolean);
}

/** The words of one command, quotes ("..." and '...') removed, as sh splits them. A command it cannot split (an
 * unclosed quote) gives null. */
export function palavras(linha: string): string[] | null {
  const out: string[] = [];
  let atual = "", tem = false, aspa: string | null = null;
  for (const c of linha) {
    if (aspa) {
      if (c === aspa) aspa = null;
      else atual += c;
    } else if (c === '"' || c === "'") {
      aspa = c;
      tem = true;
    } else if (/\s/.test(c)) {
      if (tem) out.push(atual);
      atual = "";
      tem = false;
    } else {
      atual += c;
      tem = true;
    }
  }
  if (aspa) return null;
  if (tem) out.push(atual);
  return out;
}

export interface Tar {
  /* tar extracts and does nothing else: x (or --extract, --get) is its one operation, no help or version asked,
   * every option that takes a value has it. */
  readonly extrai: boolean;
  readonly arquivo: string | null; /* the archive that -f / --file names */
}

/* tar's operations: exactly one per command. */
const OPERACOES = new Set(["A", "c", "d", "r", "t", "u", "x"]);
const OPERACOES_LONGAS = new Map([["--extract", "x"], ["--get", "x"], ["--create", "c"], ["--list", "t"],
  ["--append", "r"], ["--update", "u"], ["--diff", "d"], ["--compare", "d"], ["--concatenate", "A"],
  ["--catenate", "A"], ["--delete", "D"], ["--test-label", "L"]]);
/* Asking for help or the version: tar prints and does nothing. */
const AJUDA = new Set(["--help", "--usage", "--version", "-?", "--show-defaults"]);
/* tar's options that take the next word as their value, besides f. */
const COM_VALOR = new Set(["C", "T", "X", "b", "H", "K", "N", "V", "g"]);
const LONGAS_COM_VALOR = new Set(["--directory", "--files-from", "--exclude-from", "--blocking-factor", "--format",
  "--starting-file", "--newer", "--label", "--listed-incremental", "--exclude", "--strip-components", "--transform"]);

/** What a tar command does: whether it only extracts, and from which archive. Not tar (or sudo tar): null. Reads
 * the first word as old-style options ("xvf a.tar"), clusters ("-xzf a.tar", "-xfa.tar") and long options
 * ("--extract --file=a.tar"); after "--" every word is a file, never an option. Give it one command
 * (invocacoes): a ; or a comment in it is read as words. */
export function tar(comando: string): Tar | null {
  const ws = palavras(comando.trim());
  if (!ws) return null;
  let i = ws[0] === "sudo" ? 1 : 0;
  if (ws[i] !== "tar") return null;
  ++i;
  const operacoes = new Set<string>();
  let arquivo: string | null = null, ajuda = false, fimDasOpcoes = false;
  const pendentes: string[] = []; /* options whose value is the next free word, in order */
  /* Old style ("xvf"): every option with a value takes the next free word. A cluster ("-xzf"): the first such
   * option takes the rest of the cluster ("-fa.tar"), or the next word when it is the last letter. */
  const cluster = (letras: string, antigo: boolean): void => {
    for (let k = 0; k < letras.length; ++k) {
      const l = letras[k]!;
      if (OPERACOES.has(l)) operacoes.add(l);
      if (l === "?") ajuda = true;
      if (l !== "f" && !COM_VALOR.has(l)) continue;
      if (antigo) {
        pendentes.push(l);
        continue;
      }
      const resto = letras.slice(k + 1);
      if (!resto) pendentes.push(l);
      else if (l === "f") arquivo = resto;
      return;
    }
  };
  if (ws[i] && !ws[i]!.startsWith("-")) cluster(ws[i++]!, true); /* old style: tar xvf a.tar */
  for (; i < ws.length; ++i) {
    const w = ws[i]!;
    if (pendentes.length && (fimDasOpcoes || !w.startsWith("-"))) {
      if (pendentes.shift() === "f") arquivo = w;
      continue;
    }
    if (fimDasOpcoes) continue;
    if (w === "--") fimDasOpcoes = true;
    else if (AJUDA.has(w)) ajuda = true;
    else if (OPERACOES_LONGAS.has(w)) operacoes.add(OPERACOES_LONGAS.get(w)!);
    else if (w.startsWith("--file=")) arquivo = w.slice("--file=".length);
    else if (w === "--file") pendentes.push("f");
    else if (LONGAS_COM_VALOR.has(w)) pendentes.push("?");
    else if (/^-[A-Za-z?]/.test(w)) cluster(w.slice(1), false);
  }
  const extrai = operacoes.size === 1 && operacoes.has("x") && !ajuda && !pendentes.length;
  return { extrai, arquivo };
}
