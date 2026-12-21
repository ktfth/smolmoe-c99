/** The battery's grading and table, without running a model (scripts/bateria.ts runs them). */
import { describe, expect, test } from "bun:test";

import { CASOS, type Caso, avaliar, ferramentasUsadas, respostaFinal } from "../scripts/bateria/casos";
import { mediana, tabela } from "../scripts/bateria/tabela";

const caso = (id: string): Caso => CASOS.find((c) => c.id === id)!;
const ok = (stdout: string, stderr = "") => ({ codigo: 0, stdout, stderr });

describe("grading", () => {
  test("a greeting in Portuguese passes; the Phi's tool name and print() did not", () => {
    expect(avaliar(caso("saudacao"), ok("Olá! Como posso ajudar você hoje?\n")).passou).toBe(true);
    const nome = avaliar(caso("saudacao"), ok('"data_atual"\n'));
    expect(nome.passou).toBe(false);
    expect(nome.motivos.join(" ")).toContain("data_atual");
    expect(avaliar(caso("saudacao"), ok('```python\nprint("Olá")\n```\n')).passou).toBe(false);
  });

  test("a tool that ran where none should is a failure", () => {
    const r = avaliar(caso("conversa"), ok("Tudo ótimo, e você?\n", "[ferramenta] data_atual: {} -> {}\n"));
    expect(r.motivos).toContain("usou data_atual");
  });

  test("a command needs its code block and the command itself", () => {
    expect(avaliar(caso("bash"), ok("```bash\ndf -h\n```\n")).passou).toBe(true);
    expect(avaliar(caso("bash"), ok("Use o comando df -h.\n")).passou).toBe(false);
    expect(avaliar(caso("powershell"), ok("```powershell\nGet-PSDrive C\n```\n")).passou).toBe(true);
  });

  test("a manual case needs the runtime to have used that manual, and the real command", () => {
    const usou = "(manual: tar)\n";
    expect(avaliar(caso("manual-tar"), ok("```bash\ntar -xzf backup.tar.gz\n```\n", usou)).passou).toBe(true);
    expect(avaliar(caso("manual-tar"), ok("```bash\ntar -xzf backup.tar.gz\n```\n")).motivos)
      .toContain("sem o manual de tar");
    expect(avaliar(caso("manual-tar"), ok("```bash\nunzip backup.tar.gz\n```\n", usou)).passou).toBe(false);
    /* An x in a file name is not the extraction, and the command must be inside the block. */
    expect(avaliar(caso("manual-tar"), ok("```bash\ntar -cf extra.tar backup.tar.gz\n```\n", usou)).passou).toBe(false);
    expect(avaliar(caso("manual-tar"), ok("```\nls\n```\ntar -xzf backup.tar.gz\n", usou)).passou).toBe(false);
    const casosTar: [string, boolean][] = [
      ["tar xvf backup.tar.gz", true], ["sudo tar -xzvf backup.tar.gz", true], ["tar --extract -f backup.tar.gz", true],
      ["tar -zxf backup.tar.gz -C /tmp", true], ["tar --extract --file=backup.tar.gz", true],
      ['tar -xf "backup.tar.gz"', true], ["tar -xfbackup.tar.gz", true], ["tar -C /tmp -xf backup.tar.gz", true],
      ["tar \\\n  -xzf backup.tar.gz", true],
      ["tar -cf extra.tar backup.tar.gz", false], ["tar -xf outro.tar backup.tar.gz", false],
      ["tar -xf backup.tar.gz.bak", false], ["tar -tf backup.tar.gz", false], ["gzip -d backup.tar.gz", false],
      /* the adversary's round 3: two operations, x in a comment, help, x after --, an option missing its value */
      ["tar -cxf backup.tar.gz", false], ["tar -tf backup.tar.gz # -x", false], ["tar -xf backup.tar.gz --help", false],
      ["tar -f backup.tar.gz -- -x", false], ["tar -xf backup.tar.gz -C", false],
      ["cd /tmp && tar -xzf backup.tar.gz", true], ["tar -tf backup.tar.gz; ls -x", false],
    ];
    for (const [linha, esperado] of casosTar)
      expect({ linha, ok: avaliar(caso("manual-tar"), ok(`\`\`\`bash\n${linha}\n\`\`\`\n`, usou)).passou })
        .toEqual({ linha, ok: esperado });
  });

  test("an answer whose thinking never closed is empty", () => {
    expect(respostaFinal("<think>o comando é ls")).toBe("");
    expect(respostaFinal("<think>a</think> ls")).toBe("ls");
    expect(respostaFinal("sem pensamento")).toBe("sem pensamento");
    /* DeepSeek's template opens the thought in the prompt: without </think> the whole output is a draft. */
    expect(respostaFinal("rascunho\n```bash\nls -l\n```", true)).toBe("");
    expect(respostaFinal("rascunho</think>\n```bash\nls -l\n```", true)).toBe("```bash\nls -l\n```");
    expect(respostaFinal("<think>a</think> ok <think>de novo")).toBe("");
    expect(avaliar(caso("manual-nmap"), ok("```bash\nnmap -p- 192.168.0.10\n```\n", "(manual: nmap)\n")).passou)
      .toBe(true);
  });

  test("a reasoning model is graded after its </think>", () => {
    expect(respostaFinal("pensando em Brasília...\n</think>\n\nÉ Rio.")).toBe("É Rio.");
    expect(avaliar(caso("fato"), ok("Brasília? não sei\n</think>\nA capital é o Rio.\n")).passou).toBe(false);
    expect(avaliar(caso("fato"), ok("hmm\n</think>\nA capital do Brasil é Brasília.\n")).passou).toBe(true);
  });

  /* Both were failures of the first run's grader, not of the models. */
  test("a short greeting is Portuguese, and 'calcular' as a verb is not the tool's name", () => {
    expect(avaliar(caso("saudacao"), ok("Olá! Como posso ajudá-lo hoje?\n")).passou).toBe(true);
    expect(avaliar(caso("conta"), ok("Para calcular 15% de 230, faça (15/100) * 230. A resposta é 34,5.\n")).passou)
      .toBe(true);
    expect(avaliar(caso("conta"), ok('"calcular"\n')).passou).toBe(false);
    expect(avaliar(caso("conversa"), ok("I am fine, thank you for asking. How are you?\n")).motivos)
      .toContain("em outra língua");
  });

  test("an empty reply or a crash fails", () => {
    expect(avaliar(caso("conta"), ok("")).motivos).toContain("resposta vazia");
    expect(avaliar(caso("conta"), { codigo: 1, stdout: "34,5", stderr: "" }).motivos).toContain("saiu com código 1");
  });

  test("reads the tools from the chat's notices", () => {
    expect(ferramentasUsadas("[ferramenta] calcular: x\n[ferramenta] dias_ate: y\n")).toEqual(["calcular", "dias_ate"]);
  });
});

describe("table", () => {
  test("one row per model, a dash for a case not run, total and median time", () => {
    const md = tabela(["a", "b"], [
      { modelo: "m1", casos: { a: true, b: false }, segundos: [1, 3, 2] },
      { modelo: "m2", casos: { a: true }, segundos: [4] },
    ]);
    expect(md).toContain("| m1 | ✔ | ✘ | 1/2 | 2,0 |");
    expect(md).toContain("| m2 | ✔ | – | 1/1 | 4,0 |");
    expect(mediana([])).toBe(0);
    expect(mediana([1, 2, 3, 4])).toBe(2.5);
  });
});
