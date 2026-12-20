/* Text shown on the page, kept apart from the DOM code so the tests can import it. */

/* A reply from the recipe book (src/web.c): a ready command, not the model's. */
export const isRecipeNotice = (line: string): boolean => line.startsWith("[receita] ");

/* "[ferramenta] name: call -> {json}" reads as "name: summary" when the
 * result has one, "[receita] topic" says where the command came from; any
 * other notice is shown as it came. */
export function readableNotice(line: string): string {
  if (isRecipeNotice(line)) return `receita pronta para ver ${line.slice(10)}; o comando abaixo não vem do modelo.`;
  const tool = /^\[ferramenta\] ([a-z_]+): .* -> (\{.*\})$/.exec(line);
  if (!tool) return line;
  try {
    const result = JSON.parse(tool[2]!) as { resumo?: unknown; erro?: unknown };
    const text = typeof result.resumo === "string" ? result.resumo : typeof result.erro === "string" ? `erro: ${result.erro}` : "";
    return text ? `ferramenta ${tool[1]}: ${text}` : line;
  } catch {
    return line;
  }
}
