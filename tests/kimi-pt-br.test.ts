import { expect, test } from "bun:test";
import { existsSync } from "node:fs";
import { join } from "node:path";
import { amostrar, gerar } from "../scripts/kimi-pt-br";
import { relatorioHtml, resumo } from "../scripts/kimi-pt-br-report";
import { BUILD, EXE_SUFFIX, bundledModel } from "./support/run";

const casos = gerar();
const nativo = join(BUILD, "kimi-pt-br" + EXE_SUFFIX);
const pasta = "models/kimi-k3-0.40b/";
const local = existsSync(nativo) && bundledModel("kimi-k3-0.40b", "tokenizer.qbp");

test("pt-BR has 10,000 unique reproducible prompts with reversible, balanced answer pairs", () => {
  expect(casos.length).toBe(10000);
  expect(new Set(casos.map(c => c.id)).size).toBe(10000);
  expect(new Set(casos.map(c => c.entrada)).size).toBe(10000);
  expect(gerar()).toEqual(casos);
  for (let i = 0; i < casos.length; i += 2) {
    const a = casos[i], b = casos[i + 1];
    expect(a.grupo).toBe(b.grupo);
    expect(a.correta).toBe(b.alternativa);
    expect(b.correta).toBe(a.alternativa);
    expect(a.correta).not.toBe(b.correta);
    for (const c of [a, b]) {
      expect(c.entrada).toBe(c.entrada.normalize("NFC").trim());
      expect(c.entrada).not.toMatch(/[\t\r\n@]/);
      expect(c.correta).toMatch(/^\p{L}+$/u);
    }
  }
});

test("pt-BR samples retain both labels in all 20 groups", () => {
  for (const passo of [1, 5, 25]) {
    const amostra = amostrar(casos, passo);
    const grupos = new Set(amostra.map(c => c.grupo));
    expect(grupos.size).toBe(20);
    for (const g of grupos) {
      const itens = amostra.filter(c => c.grupo === g);
      const opcoes = new Set(itens.map(c => c.correta));
      expect(opcoes.size).toBe(2);
      for (const palavra of opcoes) expect(itens.filter(c => c.correta === palavra).length).toBe(250 / passo);
    }
  }
  for (const passo of [0, -1, 2, 2.5, NaN]) expect(() => amostrar(casos, passo)).toThrow();
});

test("pt-BR answer key covers accents, agreement, time, reading and Brazilian contexts", () => {
  const chave = new Map(casos.map(c => [c.entrada, c.correta]));
  for (const [texto, palavra] of [
    ["O ônibus", "é"], ["Os ônibus", "são"], ["As máquinas agora são", "suas"],
    ["Ontem, os pães", "foram"], ["A bicicleta parece", "nova"], ["O cartão foi o", "primeiro"],
    ["João foi ___ feira de domingo. Lacuna:", "à"], ["João viu ___ feira de domingo. Lacuna:", "a"],
    ["Júlia ___ esperando o Pix. Lacuna:", "está"], ["Cauã escolheu ___ opção. Lacuna:", "esta"],
    ["Lívia tentou, ___ não conseguiu. Lacuna:", "mas"], ["Lívia pediu ___ café. Lacuna:", "mais"],
    ["José sairá daqui ___ poucos minutos. Lacuna:", "a"], ["José mora aqui ___ dez anos. Lacuna:", "há"],
    ["João pediu apenas açaí. Pediu açaí? Resposta:", "sim"], ["João pediu apenas açaí. Pediu caju? Resposta:", "não"],
  ]) expect(chave.get(texto)).toBe(palavra);
});

test("pt-BR scoring separates pair preference, ties and unconstrained top token", () => {
  const linha = { ...casos[0], tokens: 3, idCorreta: 10, idAlternativa: 12, previsto: 7, logitCorreta: 2, logitAlternativa: 1 };
  expect(resumo([linha, { ...linha, previsto: 10 }, { ...linha, logitCorreta: 1 }, { ...linha, logitCorreta: -1 }]))
    .toEqual({ casos: 4, preferiuCorreta: 2, empates: 1, gerouCorreta: 1 });
});

test("pt-BR offline report escapes model content and displays incomplete bytes", () => {
  const r = { ...casos[0], tokens: 3, idCorreta: 10, idAlternativa: 12, previsto: 0, logitCorreta: 2, logitAlternativa: 1 };
  const html = relatorioHtml("q5", [r, { ...r, previsto: 1 }], [Buffer.from(" <script>"), Uint8Array.of(0xc3)]);
  expect(html).not.toContain("<script>");
  expect(html).toContain('" &lt;script&gt;"');
  expect(html).toContain("0xc3");
  expect(html).toContain("(2/2)");
  expect(html).toContain("(0/2)");
});

function avaliar(entrada: string, pesos = false) {
  const args = [nativo, pasta + "config.ini", pasta + "tokenizer.qbp"];
  if (pesos) args.push(pasta + "model.smoe");
  return Bun.spawnSync(args, { stdin: Buffer.from(entrada) });
}

test.skipIf(!local)("Kimi round trips every pt-BR case and rejects invalid options", () => {
  const entrada = casos.map(c => [c.entrada, c.correta, c.alternativa].join("\t") + "\n").join("");
  const proc = avaliar(entrada);
  expect(proc.success).toBe(true);
  expect(proc.stdout.toString().trim().split(/\r?\n/).length).toBe(10000);
  for (const ruim of ["O livro\té\té\n", "A casa\tnova casa\tnovo\n", "O livro\té\n"])
    expect(avaliar(ruim).success).toBe(false);
}, 30000);

test.skipIf(!local)("Kimi starts each pt-BR prompt with empty recurrent state", () => {
  const linha = "O ônibus\té\tsão\n";
  const proc = avaliar(linha + "Cauã pediu um\tano\tanos\n" + linha, true);
  expect(proc.success).toBe(true);
  const linhas = proc.stdout.toString().trim().split(/\r?\n/);
  expect(linhas.length).toBe(3);
  expect(linhas[0]).toBe(linhas[2]);
  expect(linhas[0]).not.toBe(linhas[1]);
}, 30000);
