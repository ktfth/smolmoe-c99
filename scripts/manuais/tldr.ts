/**
 * Reads tldr-pages (https://github.com/tldr-pages/tldr, CC BY 4.0): each page is
 * a command, a one-line description and 5 to 8 examples, each a description and
 * one command line. Placeholders become plain text a reader recognizes:
 * {{[-v|--verbose]}} and {{1|2|3}} keep their first choice, {{path/to/file}}
 * becomes <path/to/file>, and {{8080}} becomes 8080.
 */

export interface Exemplo {
  readonly descricao: string;
  readonly comando: string;
  /* The command's shape: literal text and options as written, every value to fill in as {}. A translation keeps the
   * shape and translates the values ({{package}} is {{pacote}}), so the shape pairs a Portuguese example with its
   * English one. */
  readonly forma: string;
}

export interface Pagina {
  readonly nome: string;
  readonly descricao: string;
  readonly exemplos: readonly Exemplo[];
}

/* Lines of the description that point elsewhere instead of describing. */
const NAO_DESCREVE = /^(More information|See also|Mais informações|Veja também|Ver também|Note:|Nota:)/i;

function placeholder(conteudo: string): string {
  const semColchetes = conteudo.replace(/^\[(.*)\]$/, "$1");
  if (semColchetes.includes("|")) return semColchetes.split("|")[0]!;
  /* A value to type as is ("192.168.0.0/24", "8080") stays bare; a description of one gets <...>. */
  const descreve = /\p{L}/u.test(semColchetes) && (/[_/]/.test(semColchetes) || /\s/.test(semColchetes));
  return descreve ? `<${semColchetes}>` : semColchetes;
}

export function forma(bruto: string): string {
  /* Literal text stays: options of either shell ({{[-v|--verbose]}}, {{[/L|/list]}}: one option and its alias),
   * choices between literal words, all of them ({{1|2|9}} is not {{1|3|5}}), and numbers ({{10}} is not {{5}} in
   * `head -n`). Only a value to fill in ({{package}}) becomes {}, since the translation renames it. */
  return bruto.replace(/\{\{(.*?)\}\}/g, (_, c: string) => {
    const opcao = c.replace(/^\[(.*)\]$/, "$1");
    if (/^[-/]/.test(opcao)) return opcao.split("|")[0]!;
    if (opcao.includes("|") || /^[0-9][0-9.:,]*$/.test(opcao)) return `{${opcao}}`;
    return "{}";
  }).trim().replace(/\s+/g, " ");
}

export function comandoLimpo(bruto: string): string {
  return bruto.replace(/\{\{(.*?)\}\}/g, (_, c: string) => placeholder(c)).trim();
}

/* "- Scan the top 1000 ports of a remote host with various [v]erbosity levels:" -> without the
 * mnemonic brackets and the final colon. */
function descricaoLimpa(linha: string): string {
  return linha.replace(/^-\s*/, "").replace(/\[(\w+)\]/g, "$1").replace(/:\s*$/, "").trim();
}

export function lerPagina(md: string): Pagina | null {
  const linhas = md.split(/\r?\n/);
  const titulo = linhas.find((l) => l.startsWith("# "));
  if (!titulo) return null;
  const descricao = linhas.filter((l) => l.startsWith("> ")).map((l) => l.slice(2).trim())
    .find((l) => !NAO_DESCREVE.test(l)) ?? "";
  const exemplos: Exemplo[] = [];
  let pendente: string | null = null;
  for (const l of linhas) {
    if (l.startsWith("- ")) pendente = descricaoLimpa(l);
    else if (pendente !== null && /^`.*`$/.test(l.trim())) {
      const bruto = l.trim().slice(1, -1);
      exemplos.push({ descricao: pendente, comando: comandoLimpo(bruto), forma: forma(bruto) });
      pendente = null;
    }
  }
  return exemplos.length ? { nome: titulo.slice(2).trim(), descricao: descricao.replace(/\.$/, ""), exemplos } : null;
}

/** The Portuguese page's descriptions over the English page's commands, each paired by its command's shape (forma):
 * tldr's translations lag behind and reorder the English pages, and a pairing by position put "Remove um pacote" over
 * `apt install`. An English example with no Portuguese one of the same shape keeps its English description;
 * traduzida says every example found one. */
export function traduzir(en: Pagina, pt: Pagina | null): { pagina: Pagina; traduzida: boolean } {
  if (!pt) return { pagina: en, traduzida: false };
  const livres = new Map<string, string[]>();
  for (const x of pt.exemplos) livres.set(x.forma, [...(livres.get(x.forma) ?? []), x.descricao]);
  /* A shape that appears twice on either page cannot say which description is whose. */
  const contagem = new Map<string, number>();
  for (const x of en.exemplos) contagem.set(x.forma, (contagem.get(x.forma) ?? 0) + 1);
  let pares = 0;
  const exemplos = en.exemplos.map((e) => {
    const candidatos = livres.get(e.forma);
    if (!candidatos || candidatos.length !== 1 || contagem.get(e.forma) !== 1) return e;
    ++pares;
    return { ...e, descricao: candidatos[0]! };
  });
  if (!pares) return { pagina: en, traduzida: false };
  return { pagina: { nome: en.nome, descricao: pt.descricao || en.descricao, exemplos },
    traduzida: pares === en.exemplos.length };
}
