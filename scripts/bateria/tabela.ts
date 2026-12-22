/** The battery's table: one row per model, one column per case, then the total and the median time. */

export interface Linha {
  readonly modelo: string;
  /* Case id -> passed; a case missing from the row was not run. */
  readonly casos: Readonly<Record<string, boolean>>;
  readonly segundos: readonly number[];
}

export function mediana(xs: readonly number[]): number {
  if (!xs.length) return 0;
  const s = [...xs].sort((a, b) => a - b);
  const meio = Math.floor(s.length / 2);
  return s.length % 2 ? s[meio]! : (s[meio - 1]! + s[meio]!) / 2;
}

const celula = (v: boolean | undefined): string => (v === undefined ? "–" : v ? "✔" : "✘");

export function tabela(casos: readonly string[], linhas: readonly Linha[]): string {
  const cabeca = `| modelo | ${casos.join(" | ")} | total | s/resposta |`;
  const regua = `|---|${casos.map(() => "---").join("|")}|---|---|`;
  const corpo = linhas.map((l) => {
    const feitos = casos.filter((c) => l.casos[c] !== undefined);
    const ok = feitos.filter((c) => l.casos[c]).length;
    const tempo = mediana(l.segundos).toFixed(1).replace(".", ",");
    return `| ${l.modelo} | ${casos.map((c) => celula(l.casos[c])).join(" | ")} | ${ok}/${feitos.length} | ${tempo} |`;
  });
  return [cabeca, regua, ...corpo].join("\n") + "\n";
}
