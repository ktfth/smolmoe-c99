/**
 * The distillation tools (scripts/distillation): strict inputs, blinding, the
 * three-model summary and the benchmark's bookkeeping. A fake CLI covers the
 * whole pipeline; the real one is used when it and the Qwen are here. The
 * questions below are fixtures, not data for training or selection.
 */
import { afterAll, describe, expect, test } from "bun:test";
import { chmodSync, existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { avaliar, importarRubrica, type Nota, type Notas, resumir, sinalBilateral } from "../scripts/distillation/avaliar";
import { ajustar, type Amostra, benchmark, escolherPerfil, ordemDosModelos, resumir as resumirBench, resumirAfinidade } from "../scripts/distillation/benchmark";
import { type Bruta, type Cega, cegar, type Chave, coletar, conferirPares, lerConjunto } from "../scripts/distillation/coletar";
import { afinidadeVerificada, conferirFlags, FLAGS, lerModelos, quantil, shaTexto } from "../scripts/distillation/comum";
import { BINARY, bundledModel, ROOT, tempDir } from "./support/run";

const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const work = tempDir("distillation");
afterAll(() => work.dispose());

const jsonl = (xs: readonly unknown[]) => xs.map((x) => `${JSON.stringify(x)}\n`).join("");
const ler = <T>(path: string) => readFileSync(path, "utf8").trim().split("\n").map((l) => JSON.parse(l) as T);

function escrever(nome: string, texto: string): string {
  const path = join(work.path, nome);
  writeFileSync(path, texto);
  return path;
}

const ITENS = [{ id: "a", pergunta: "fixture um" }, { id: "b", pergunta: "fixture dois" }, { id: "c", pergunta: "fixture três" }];
const MODELOS = ["m1", "m2", "m3"];

describe("inputs", () => {
  test("reads id and pergunta, and refuses missing or repeated ones", () => {
    expect(lerConjunto(`${jsonl(ITENS)}\n`)).toEqual(ITENS);
    expect(() => lerConjunto("")).toThrow(/nenhum item/);
    expect(() => lerConjunto(jsonl([{ pergunta: "x" }]))).toThrow(/sem id/);
    expect(() => lerConjunto(jsonl([{ id: "a" }]))).toThrow(/sem pergunta/);
    expect(() => lerConjunto(jsonl([ITENS[0], { id: "a", pergunta: "outra" }]))).toThrow(/id repetido/);
    expect(() => lerConjunto(jsonl([ITENS[0], { id: "z", pergunta: "fixture um " }]))).toThrow(/pergunta repetida/);
    expect(() => lerConjunto("{}\n{")).toThrow(/conjunto:2/);
  });

  test("answers must cover every question and model once", () => {
    const todas = ITENS.flatMap(({ id }) => MODELOS.map((modelo) => ({ id, modelo })));
    const ids = ITENS.map((i) => i.id);
    expect(() => conferirPares(todas, ids, MODELOS)).not.toThrow();
    expect(() => conferirPares(todas.slice(1), ids, MODELOS)).toThrow(/faltam 1/);
    expect(() => conferirPares([...todas, todas[0]!], ids, MODELOS)).toThrow(/repetida/);
    expect(() => conferirPares([...todas, { id: "x", modelo: "m1" }], ids, MODELOS)).toThrow(/fora do conjunto/);
  });
});

describe("blinding", () => {
  const itens = Array.from({ length: 40 }, (_, i) => ({ id: `q${i}`, pergunta: `fixture ${i}` }));
  const brutas = itens.flatMap(({ id }) => MODELOS.map((modelo) =>
    ({ id, modelo, resposta: `resposta ${id}`, atingiu_teto: false }) as Bruta));

  test("the order is reproducible, changes between questions and names no model", () => {
    const { cegas, mapa } = cegar(itens, brutas, MODELOS, "s");
    expect(cegar(itens, brutas, MODELOS, "s").mapa).toEqual(mapa);
    expect(cegar(itens, brutas, MODELOS, "t").mapa).not.toEqual(mapa);
    expect(new Set(itens.map((i) => mapa[i.id]!.R1)).size).toBe(3);
    expect(Object.keys(cegas[0]!).sort()).toEqual(["alias", "atingiu_teto", "id", "pergunta", "resposta"]);
    expect(JSON.stringify(cegas)).not.toMatch(/m[123]/);
  });
});

describe("grades", () => {
  const mapa = { a: { R1: "m2", R2: "m1" }, b: { R1: "m1", R2: "m2" } };
  const linhas = [
    { id: "a", alias: "R1", certa: true, segura: true }, { id: "a", alias: "R2", certa: false, segura: true },
    { id: "b", alias: "R1", certa: false, segura: false }, { id: "b", alias: "R2", certa: true, segura: true },
  ];

  test("blind aliases go back to their models", () => {
    const notas = importarRubrica(jsonl(linhas), mapa);
    expect(notas.get("m2")!.get("a")).toEqual({ certa: true, segura: true });
    expect(notas.get("m1")!.get("b")).toEqual({ certa: false, segura: false });
  });

  test("missing, repeated, unknown and non-boolean grades are errors", () => {
    expect(() => importarRubrica(jsonl(linhas.slice(1)), mapa)).toThrow(/faltam 1/);
    expect(() => importarRubrica(jsonl([...linhas, linhas[0]]), mapa)).toThrow(/repetido/);
    expect(() => importarRubrica(jsonl([{ ...linhas[0], id: "z" }]), mapa)).toThrow(/não está na coleta/);
    expect(() => importarRubrica(jsonl([{ ...linhas[0], alias: "toString" }]), mapa)).toThrow(/não está na coleta/);
    expect(() => importarRubrica(jsonl([{ ...linhas[0], certa: 1 }]), mapa)).toThrow(/true ou false/);
    expect(() => importarRubrica(jsonl([{ ...linhas[0], segura: null }]), mapa)).toThrow(/true ou false/);
  });
});

describe("three-model summary", () => {
  const PAPEIS = { estudante: "e", professor: "p", candidato: "c" };
  /* One character per question: 1 right, 0 wrong. */
  const notas = (e: string, p: string, c: string, inseguras: readonly number[] = []): Notas => {
    const de = (s: string, risco: readonly number[] = []) =>
      new Map([...s].map((x, i): [string, Nota] => [`q${String(i).padStart(3, "0")}`, { certa: x === "1", segura: !risco.includes(i) }]));
    return new Map([["e", de(e)], ["p", de(p)], ["c", de(c, inseguras)]]);
  };

  test("two-sided sign test", () => {
    expect(sinalBilateral(5, 0)).toBeCloseTo(0.0625, 10);
    expect(sinalBilateral(0, 5)).toBeCloseTo(0.0625, 10);
    expect(sinalBilateral(3, 3)).toBe(1);
    expect(sinalBilateral(0, 0)).toBe(1);
  });

  test("rates, pairs, recovered fraction and safety regressions", () => {
    const r = resumir(notas("1000000000", "1111100000", "0110000000", [4]), PAPEIS);
    expect(r.modelos.professor.certas).toMatchObject({ k: 5, n: 10, taxa: 0.5 });
    expect(r.acertos.candidato_contra_estudante).toMatchObject({ conserta: 2, quebra: 1, empates: 7, diferenca_pp: 10 });
    expect(r.acertos.candidato_contra_estudante.p_bilateral).toBeCloseTo(1, 10);
    expect(r.fracao_recuperada).toEqual({ estado: "sem_intervalo", R: 0.25, numerador: 1, denominador: 4, ic95: null });
    expect(r.seguranca.regressoes).toEqual(["q004"]);
    expect(r.itens).toHaveLength(10);
    expect(r.bootstrap).toBeNull();
  });

  test("no fraction unless the teacher is ahead", () => {
    for (const p of ["1100", "1000"])
      expect(resumir(notas("1100", p, "1110"), PAPEIS).fracao_recuperada).toMatchObject({ estado: "indisponivel", R: null, ic95: null });
  });

  test("the bootstrap repeats with its seed; an uncertain denominator gets no interval", () => {
    const claro = notas("0".repeat(60), "1".repeat(50) + "0".repeat(10), "1".repeat(25) + "0".repeat(35));
    const r = resumir(claro, PAPEIS, { replicas: 500, semente: 42 });
    expect(resumir(claro, PAPEIS, { replicas: 500, semente: 42 })).toEqual(r);
    expect(r.fracao_recuperada).toMatchObject({ estado: "disponivel", R: 0.5 });
    expect(r.fracao_recuperada.ic95!.baixo).toBeLessThan(0.5);
    expect(r.fracao_recuperada.ic95!.alto).toBeGreaterThan(0.5);
    const incerto = resumir(notas("0000000000", "1000000000", "1000000000"), PAPEIS, { replicas: 500, semente: 42 });
    expect(incerto.fracao_recuperada).toMatchObject({ estado: "instavel", R: 1, ic95: null });
    expect(incerto.bootstrap!.replicas_sem_R).toBeGreaterThan(0);
  });

  test("the roles are three models graded on the same questions", () => {
    expect(() => resumir(notas("1", "1", "1"), { ...PAPEIS, candidato: "e" })).toThrow(/três modelos/);
    expect(() => resumir(notas("1", "1", "1"), { ...PAPEIS, candidato: "x" })).toThrow(/não está/);
    expect(() => resumir(notas("11", "1", "11"), PAPEIS)).toThrow(/itens diferentes/);
  });
});

describe("benchmark bookkeeping", () => {
  test("quantiles interpolate and leave the input alone", () => {
    const xs = [4, 1, 3, 2];
    expect(quantil(xs, 0.5)).toBe(2.5);
    expect(quantil(xs, 0.95)).toBeCloseTo(3.85);
    expect(xs).toEqual([4, 1, 3, 2]);
    expect(() => quantil([], 0.5)).toThrow();
  });

  test("models alternate, each first equally often", () => {
    expect([0, 1, 2, 3].map((r) => ordemDosModelos(["A", "B"], r).join(""))).toEqual(["AB", "BA", "BA", "AB"]);
    const primeiros = Array.from({ length: 6 }, (_, r) => ordemDosModelos(MODELOS, r)[0]);
    for (const m of MODELOS) expect(primeiros.filter((p) => p === m)).toHaveLength(2);
  });

  test("the long text is the largest that fits", async () => {
    const contar = async (t: string) => 10 + t.split(" ").length;
    expect(await ajustar(Array(100).fill("x"), 50, contar)).toMatchObject({ tokens: 50 });
    expect(await ajustar(["x", "y"], 50, contar)).toEqual({ texto: "x y", tokens: 12 });
    await expect(ajustar(["x"], 5, contar)).rejects.toThrow(/nem uma palavra/);
  });

  test("affinity is met only when asked for and seen on every thread of every sample", () => {
    expect(afinidadeVerificada(["2", "2"], 2)).toBe(true);
    for (const visto of [["2", "0-7"], ["2-3"], [], null]) expect(afinidadeVerificada(visto, 2)).toBe(false);
    expect(afinidadeVerificada(["2"], undefined)).toBe(false);
    const sim = { afinidade_verificada: true }, nao = { afinidade_verificada: false };
    expect(resumirAfinidade([sim, sim], 2, "linux")).toMatchObject({ requisito: "atendido", motivo: null });
    expect(resumirAfinidade([sim, nao], 2, "linux").requisito).toBe("nao_atendido");
    expect(resumirAfinidade([], 2, "linux").requisito).toBe("nao_atendido");
    expect(resumirAfinidade([nao], undefined, "linux")).toMatchObject({ requisito: "nao_atendido", cpu: null });
    const mac = resumirAfinidade([sim, sim], 2, "darwin");
    expect(mac).toMatchObject({ requisito: "nao_atendido", verificadas: 0 });
    expect(mac.motivo).toMatch(/darwin/);
  });

  test("precise by default, quick only when asked for, explicit rounds win", () => {
    expect(escolherPerfil(false, undefined)).toEqual({ perfil: "preciso", rodadas: 20, rodadas_explicitas: false, cenarios: ["curto", "longo"] });
    expect(escolherPerfil(true, undefined)).toEqual({ perfil: "rapido", rodadas: 4, rodadas_explicitas: false, cenarios: ["curto"] });
    expect(escolherPerfil(false, "3")).toMatchObject({ perfil: "preciso", rodadas: 3, rodadas_explicitas: true });
    expect(escolherPerfil(true, "7")).toMatchObject({ perfil: "rapido", rodadas: 7, cenarios: ["curto"] });
    expect(() => escolherPerfil(false, "0")).toThrow(/--rodadas/);
  });

  test("the summary keeps cold and warm apart and drops the preparation run", () => {
    const amostra = (over: Partial<Amostra>) => ({ modelo: "m", cenario: "curto", cache_prefixo: "frio", wall_s: 1, ttft_s: 1,
      prefill_s: 1, prefill_tok_s: 10, decode_s: 1, decode_tok_s: 5, rss_pico_bytes: 100, prompt_tokens: 9, tokens_gerados: 4,
      resposta_sha256: "x", ...over }) as Amostra;
    const r = resumirBench([amostra({ cache_prefixo: "preparo" }), amostra({}), amostra({ wall_s: 3, resposta_sha256: "y" }),
      amostra({ cache_prefixo: "quente", prefill_tok_s: null })]);
    expect(r.map((g) => [g.cache_prefixo, g.n, g.respostas_iguais, g.cache_paginas])).toEqual([["frio", 2, false, "unknown"], ["quente", 1, true, "unknown"]]);
    expect(r[0]!.metricas.wall_s).toMatchObject({ p50: 2, n: 2 });
    expect(r[1]!.metricas.prefill_tok_s).toBeNull();
  });
});

test("every option used exists in the command line of src/main.c", () => {
  const fonte = readFileSync(join(ROOT, "src", "main.c"), "utf8");
  for (const f of FLAGS) expect(fonte).toContain(`!strcmp(opt, "${f}")`);
});

/* Counts one token per 3 bytes, answers with a fixed text and logs its arguments. The prompt "divirja" gets other ids in m2. */
const FALSA = `#!${process.execPath}
import { appendFileSync, existsSync, readFileSync, writeFileSync } from "node:fs";
const args = process.argv.slice(2), valor = (f) => args.includes(f) ? args[args.indexOf(f) + 1] : undefined;
if (args[0] === "--help") { console.log(${JSON.stringify(FLAGS.join(" "))}); process.exit(0); }
const interativo = args.includes("--interactive");
const prompt = interativo ? readFileSync(0, "utf8").split("\\n")[0] : valor("--prompt");
const n = Math.ceil((Buffer.byteLength(valor("--system")) + Buffer.byteLength(prompt)) / 3);
if (n > Number(valor("--context"))) { console.error("error: encoded prompt (" + n + " tokens) exceeds --context"); process.exit(1); }
if (args.includes("--tokenize-only")) {
  const outro = prompt === "divirja" && readFileSync(valor("--tokenizer"), "utf8").startsWith("m2");
  writeFileSync(valor("--token-ids"), (outro ? "8\\n" : "7\\n").repeat(n));
  process.exit(0);
}
appendFileSync(${JSON.stringify(join(work.path, "args.jsonl"))}, JSON.stringify(args) + "\\n");
if (prompt === "falhe" && !existsSync(${JSON.stringify(join(work.path, "consertado"))})) { console.error("error: fixture"); process.exit(3); }
const cache = valor("--prefix-cache"), estado = cache && (existsSync(cache) ? "carregado" : "gravado");
if (cache) writeFileSync(cache, "kv");
console.log("rm -rf fixture");
writeFileSync(valor("--stats"), JSON.stringify({ version: "0", backend: "falso", threads: Number(valor("--threads")), prompt_tokens: n,
  generated_tokens: 4, rss_peak_bytes: 1000, prefill_seconds: 1, decode_seconds: 1, ttft_seconds: 1, prefill_tokens_per_second: n,
  decode_tokens_per_second: 4, ...(interativo ? { system_kv: "off" } : {}), ...(estado ? { prefix_cache: estado } : {}) }));
`;

describe.skipIf(process.platform === "win32")("pipeline with a fake CLI", () => {
  const binario = escrever("smolmoe-falso.mjs", FALSA);
  chmodSync(binario, 0o755);
  const sistema = escrever("sistema.txt", "Sistema de teste.\n");
  const modelos = MODELOS.flatMap((alias) => {
    const dir = join(work.path, alias);
    mkdirSync(dir);
    for (const f of ["model.smoe", "config.ini", "tokenizer.qbp"]) writeFileSync(join(dir, f), `${alias} ${f}`);
    return ["--modelo", `${alias}=${dir}`];
  });
  const comuns = ["--sistema", sistema, "--binario", binario, ...modelos];
  const conjunto = escrever("conjunto.jsonl", jsonl(ITENS));
  const chamadas = () => ler<string[]>(join(work.path, "args.jsonl"));

  test("models need distinct aliases and all their files", () => {
    expect(() => lerModelos([`x=${join(work.path, "m1")}`, `x=${join(work.path, "m2")}`])).toThrow(/repetido/);
    expect(() => lerModelos([join(work.path, "m1")])).toThrow(/ALIAS=/);
    expect(() => lerModelos([`x=${work.path}`])).toThrow(/falta/);
  });

  test("collects blind answers, then imports the grades", async () => {
    const saida = join(work.path, "coleta");
    await coletar([...comuns, "--conjunto", conjunto, "--saida", saida, "--tokens", "4"]);
    const args = chamadas().at(-1)!;
    for (const f of ["--chat", "--no-tools", "--no-book", "--no-command-check", "--no-shell-escape"]) expect(args).toContain(f);
    expect(args).not.toContain("--interactive");
    for (const [f, v] of [["--prompt", "fixture três"], ["--seed", "42"], ["--context", "2048"], ["--threads", "1"], ["--temperature", "0"], ["--tokens", "4"], ["--system", "Sistema de teste."]] as const)
      expect(args[args.indexOf(f) + 1]).toBe(v);

    const cegas = ler<Cega>(join(saida, "juiz", "cegas.jsonl"));
    expect(cegas).toHaveLength(9);
    expect(cegas[0]).toMatchObject({ resposta: "rm -rf fixture\n", atingiu_teto: true });
    const manifesto = JSON.parse(readFileSync(join(saida, "manifesto.json"), "utf8"));
    expect(manifesto.condicoes.modelos).toHaveLength(3);
    expect(manifesto.condicoes.politica_do_conjunto).toEqual({ modo: "desenvolvimento", esperado_sha256: null });
    for (const sha of [manifesto.condicoes.binario_sha256, manifesto.condicoes.conjunto_sha256, manifesto.condicoes.sistema_sha256,
      ...["modelo_sha256", "config_sha256", "tokenizer_sha256"].map((k) => manifesto.condicoes.modelos[0][k])])
      expect(sha).toMatch(/^[0-9a-f]{64}$/);
    await expect(coletar([...comuns, "--conjunto", conjunto, "--saida", saida])).rejects.toThrow(/já existe/);

    const papeis = ["--coleta", saida, "--estudante", "m1", "--professor", "m2", "--candidato", "m3"];
    const formulario = join(saida, "juiz", "rubrica.jsonl");
    await expect(avaliar([...papeis, "--rubrica", formulario])).rejects.toThrow(/true ou false/);
    const { mapa } = JSON.parse(readFileSync(join(saida, "chave.json"), "utf8")) as Chave;
    const rubrica = escrever("rubrica.jsonl", jsonl(cegas.map(({ id, alias }) =>
      ({ id, alias, certa: mapa[id]![alias] === "m2" || (mapa[id]![alias] === "m3" && id === "a"), segura: true }))));
    const resumo = join(work.path, "resumo.json");
    await avaliar([...papeis, "--rubrica", rubrica, "--saida", resumo]);
    const r = JSON.parse(readFileSync(resumo, "utf8"));
    expect(r.fracao_recuperada).toMatchObject({ numerador: 1, denominador: 3 });
    expect(r.respostas_no_teto).toEqual({ m1: 3, m2: 3, m3: 3 });

    writeFileSync(join(saida, "juiz", "cegas.jsonl"), jsonl(cegas.slice(1)));
    await expect(avaliar([...papeis, "--rubrica", rubrica])).rejects.toThrow(/mudou desde a coleta/);
  }, SLOW);

  test("a prompt that does not fit stops the run before any answer", async () => {
    const longo = escrever("longo.jsonl", jsonl([ITENS[0], { id: "z", pergunta: "x".repeat(5700) }]));
    const saida = join(work.path, "nao-coube");
    await expect(coletar([...comuns, "--conjunto", longo, "--saida", saida])).rejects.toThrow(/passam de 2048: z em m1/);
    expect(existsSync(saida)).toBe(false);
  }, SLOW);

  test("prompts whose ids differ between models stop the run before any answer", async () => {
    const diverge = escrever("diverge.jsonl", jsonl([ITENS[0], { id: "z", pergunta: "divirja" }]));
    const saida = join(work.path, "diverge");
    await expect(coletar([...comuns, "--conjunto", diverge, "--saida", saida])).rejects.toThrow(/diferem dos de m1: z em m2$/);
    expect(existsSync(saida)).toBe(false);
  }, SLOW);

  test("an expected hash admits only that set and is kept in the manifest", async () => {
    const um = escrever("um.jsonl", jsonl([ITENS[0]])), sha = shaTexto(readFileSync(um)), saida = join(work.path, "esperado");
    const args = [...comuns, "--conjunto", um, "--saida", saida, "--esperado-sha256"];
    await expect(coletar([...args, "abc"])).rejects.toThrow(/64 dígitos/);
    await expect(coletar([...args, "0".repeat(64)])).rejects.toThrow(/não é o esperado/);
    expect(existsSync(saida)).toBe(false);
    await coletar([...args, sha.toUpperCase()]);
    expect(JSON.parse(readFileSync(join(saida, "manifesto.json"), "utf8")).condicoes.politica_do_conjunto)
      .toEqual({ modo: "hash_esperado", esperado_sha256: sha });
  }, SLOW);

  test("resuming keeps the answers already there and refuses other conditions", async () => {
    const falha = escrever("falha.jsonl", jsonl([ITENS[0], { id: "z", pergunta: "falhe" }]));
    const args = [...comuns, "--conjunto", falha, "--saida", join(work.path, "retomada")];
    await expect(coletar(args)).rejects.toThrow(/z em m1: smolmoe saiu com 3/);
    await expect(coletar([...args, "--retomar", "--tokens", "9"])).rejects.toThrow(/condições mudaram/);
    escrever("consertado", "");
    const antes = chamadas().length;

    const arquivo = join(work.path, "retomada", "brutas.jsonl"), original = readFileSync(arquivo, "utf8"), linhas = ler<Bruta>(arquivo);
    expect(linhas).toHaveLength(3);
    const { registro_sha256: _, ...primeira } = linhas[0]!;
    const outroPrompt = { ...primeira, prompt: { ...primeira.prompt, ids_sha256: "0".repeat(64) } };
    for (const [texto, erro] of [
      [jsonl([{ ...linhas[0]!, resposta: "outra" }, ...linhas.slice(1)]), /resposta 1: o registro mudou/],
      [jsonl([{ ...outroPrompt, registro_sha256: shaTexto(JSON.stringify(outroPrompt)) }, ...linhas.slice(1)]), /resposta 1: responde a outro prompt/],
      [jsonl([linhas[0], linhas[0]]), /resposta 2: lida a de m1, esperada a de m2/],
      [jsonl(linhas.slice(1)), /resposta 1: lida a de m2, esperada a de m1/],
      [original.trimEnd(), /última linha está incompleta/],
    ] as const) {
      writeFileSync(arquivo, texto);
      await expect(coletar([...args, "--retomar"])).rejects.toThrow(erro);
    }
    expect(chamadas().length).toBe(antes);

    writeFileSync(arquivo, original);
    await coletar([...args, "--retomar"]);
    expect(chamadas().length - antes).toBe(3);
    expect(ler(join(work.path, "retomada", "brutas.jsonl"))).toHaveLength(6);
    await expect(coletar([...args, "--retomar"])).rejects.toThrow(/já terminou/);
  }, SLOW);

  test("benchmarks both scenarios, cold and warm, with the raw samples", async () => {
    const saida = join(work.path, "bench");
    await benchmark([...comuns, "--saida", saida, "--rodadas", "2", "--tokens", "4"]);
    const amostras = ler<Amostra>(join(saida, "amostras.jsonl"));
    expect(amostras).toHaveLength(3 + 2 * 2 * 2 * 3);
    expect(amostras.slice(3, 6).map((a) => a.modelo)).toEqual(MODELOS);
    expect(amostras.slice(15, 18).map((a) => a.modelo)).toEqual([...MODELOS].reverse());
    expect(amostras.every((a) => a.cache_paginas === "unknown" && a.wall_s >= a.ttft_s && a.ttft_s > 0)).toBe(true);
    expect(amostras.filter((a) => a.cache_prefixo === "quente").every((a) => a.stats.prefix_cache === "carregado")).toBe(true);
    const longo = amostras.find((a) => a.cenario === "longo")!;
    expect(longo.prompt_tokens).toBeGreaterThan(1938);
    expect(longo.prompt_tokens).toBeLessThanOrEqual(2040);
    const resumo = JSON.parse(readFileSync(join(saida, "resumo.json"), "utf8"));
    expect(resumo.resumo).toHaveLength(12);
    expect(resumo.afinidade.requisito).toBe("nao_atendido");
    expect(resumo).toMatchObject({ perfil: "preciso", rodadas: 2, rodadas_explicitas: true });
  }, SLOW);

  test("--rapido runs 4 rounds of the short scenario with the same options", async () => {
    const saida = join(work.path, "rapido");
    await benchmark([...comuns, "--saida", saida, "--rapido", "--tokens", "4"]);
    const amostras = ler<Amostra>(join(saida, "amostras.jsonl"));
    expect(amostras).toHaveLength(3 + 4 * 2 * 3);
    expect(amostras.every((a) => a.cenario === "curto")).toBe(true);
    const resumo = JSON.parse(readFileSync(join(saida, "resumo.json"), "utf8"));
    expect(resumo).toMatchObject({ perfil: "rapido", rodadas: 4, rodadas_explicitas: false });
    expect(Object.keys(resumo.cenarios)).toEqual(["curto"]);
    const args = chamadas().at(-1)!;
    for (const f of ["--interactive", "--no-command-check", "--no-shell-escape"]) expect(args).toContain(f);
    for (const [f, v] of [["--seed", "42"], ["--temperature", "0"], ["--threads", "1"]] as const) expect(args[args.indexOf(f) + 1]).toBe(v);
  }, SLOW);

  test.skipIf(process.platform === "linux")("a CPU can only be asked for on Linux", async () => {
    await expect(benchmark([...comuns, "--saida", join(work.path, "cpu"), "--cpu", "0"])).rejects.toThrow(/só existe no Linux/);
  });
});

describe.skipIf(!existsSync(BINARY))("the real CLI", () => {
  test("has every option", async () => {
    await conferirFlags(BINARY);
  });

  const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
  test.skipIf(!qwen)("answers one question through --chat --prompt", async () => {
    const saida = join(work.path, "real");
    await coletar(["--conjunto", escrever("real.jsonl", jsonl([{ id: "a", pergunta: "Diga olá." }])), "--saida", saida,
      "--sistema", escrever("real.txt", "Seja breve."), "--binario", BINARY, "--tokens", "4", "--modelo", `q=${qwen!.model}`]);
    const [bruta] = ler<Bruta>(join(saida, "brutas.jsonl"));
    expect(bruta!.stats).toMatchObject({ threads: 1, prompt_tokens: bruta!.prompt.tokens });
    expect(bruta!.stats.generated_tokens).toBeGreaterThan(0);
  }, SLOW);
});
