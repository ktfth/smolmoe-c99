import { mkdirSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { pecasKimi, relatorioHtml, resumo } from "./kimi-pt-br-report";

const build = process.env.SMOLMOE_BUILD ?? "build";

export type Caso = {
  id: string;
  grupo: string;
  entrada: string;
  correta: string;
  alternativa: string;
};

const nomes = ("João Júlia Cauã Lívia André Luísa José Laís Cícero Tainá Pedro Vitória " +
  "Davi Ana Caio Íris Vinícius Camila Antônio Jéssica Mateus Cecília Henrique Thaís " +
  "Bruno Heloísa Lucas Raíssa Luís Débora Otávio Natália Léo Marta Fábio Bárbara " +
  "Miguel Noêmia Tiago Isabela Gabriel Yara Daniel Marina Marcos Letícia Rafael Sofia " +
  "Sérgio Conceição").split(" ");

const masculinos = [
  "livro livros", "caderno cadernos", "carro carros", "relógio relógios", "pão pães",
  "celular celulares", "computador computadores", "violão violões", "portão portões", "ônibus ônibus",
  "chapéu chapéus", "sapato sapatos", "boné bonés", "lápis lápis", "anel anéis",
  "cartão cartões", "rádio rádios", "sofá sofás", "prato pratos", "tênis tênis",
  "colchão colchões", "brinquedo brinquedos", "quadro quadros", "fogão fogões", "armário armários",
];
const femininos = [
  "bolsa bolsas", "mochila mochilas", "camisa camisas", "cadeira cadeiras", "mesa mesas",
  "bicicleta bicicletas", "caneta canetas", "panela panelas", "xícara xícaras", "câmera câmeras",
  "máquina máquinas", "estante estantes", "geladeira geladeiras", "chave chaves", "lâmpada lâmpadas",
  "caixa caixas", "bola bolas", "garrafa garrafas", "televisão televisões", "régua réguas",
  "toalha toalhas", "sandália sandálias", "rede redes", "blusa blusas", "mala malas",
];

export function gerar(): Caso[] {
  const casos: Caso[] = [];
  const entradas = new Set<string>();
  const contagens = new Map<string, number>();
  function incluir(grupo: string, entrada: string, correta: string, alternativa: string) {
    if (entradas.has(entrada) || entrada !== entrada.normalize() || entrada.trim() !== entrada ||
        /[\t\n\r@]/.test(entrada) || correta === alternativa) throw Error(entrada);
    entradas.add(entrada);
    const n = (contagens.get(grupo) ?? 0) + 1;
    contagens.set(grupo, n);
    casos.push({ id: grupo + "-" + String(n).padStart(3, "0"), grupo, entrada, correta, alternativa });
  }
  function par(grupo: string, x: string, y: string, a: string, b: string) {
    incluir(grupo, x, a, b);
    incluir(grupo, y, b, a);
  }

  // Keep the two directions adjacent, including nouns with invariant plurals.
  for (const sufixo of ["", " da loja", " que você viu", " do anúncio", " que mostrei na foto"]) {
    for (const [i, item] of [...masculinos, ...femininos].entries()) {
      const [sg, pl] = item.split(" ");
      const s = (i < masculinos.length ? "O " : "A ") + sg + sufixo;
      const p = (i < masculinos.length ? "Os " : "As ") + pl + sufixo;
      par("ser-presente", s, p, "é", "são");
      par("ser-passado", "Ontem, " + s.toLowerCase(), "Ontem, " + p.toLowerCase(), "foi", "foram");
      par("adjetivo-numero", s + " é muito", p + " são muito", "grande", "grandes");
    }
    for (let i = 0; i < masculinos.length; ++i) {
      const [m, mp] = masculinos[i].split(" ");
      const [f, fp] = femininos[i].split(" ");
      const x = "O " + m + sufixo, y = "A " + f + sufixo;
      const xs = "Os " + mp + sufixo, ys = "As " + fp + sufixo;
      for (const verbo of ["parece", "é bem"]) {
        par("adjetivo-genero", x + " " + verbo, y + " " + verbo, "novo", "nova");
      }
      for (const verbo of ["foi", "será"]) {
        par("ordinal", x + " " + verbo + " o", y + " " + verbo + " a", "primeiro", "primeira");
      }
      for (const tempo of ["agora", "também"]) {
        par("possessivo-singular", x + " " + tempo + " é", y + " " + tempo + " é", "seu", "sua");
        par("possessivo-plural", xs + " " + tempo + " são", ys + " " + tempo + " são", "seus", "suas");
      }
    }
  }

  function lacunas(grupo: string, a: string, b: string, x: string[], y: string[]) {
    const pergunta = (s: string, nome: string) => {
      if (s.split("___").length !== 2 || s.split("@").length !== 2) throw Error(s);
      return s.replace("@", nome) + " Lacuna:";
    };
    for (let i = 0; i < 5; ++i) {
      for (const nome of nomes) par(grupo, pergunta(x[i], nome), pergunta(y[i], nome), a, b);
    }
  }

  lacunas("crase", "à", "a", [
    "@ foi ___ feira de domingo.", "@ chegou ___ estação da Luz.", "@ voltou ___ escola do bairro.",
    "@ entregou o recibo ___ diretora.", "@ saiu ___ noite.",
  ], [
    "@ viu ___ feira de domingo.", "@ visitou ___ estação da Luz.", "@ pintou ___ escola do bairro.",
    "@ encontrou ___ diretora.", "@ aprendeu ___ nadar.",
  ]);
  lacunas("tempo", "há", "a", [
    "@ está aqui ___ duas horas.", "@ mora aqui ___ dez anos.", "@ saiu ___ poucos minutos.",
    "@ comprou o carro ___ um mês.", "@ nasceu ___ trinta anos.",
  ], [
    "@ chegará daqui ___ duas horas.", "@ vai se mudar daqui ___ dez anos.", "@ sairá daqui ___ poucos minutos.",
    "@ vai viajar daqui ___ um mês.", "@ voltará daqui ___ três dias.",
  ]);
  lacunas("mas-mais", "mas", "mais", [
    "@ tentou, ___ não conseguiu.", "@ estudou, ___ faltou à prova.", "@ ligou, ___ ninguém atendeu.",
    "@ correu, ___ perdeu o ônibus.", "@ queria sair, ___ choveu.",
  ], [
    "@ comprou ___ dois pães.", "@ pediu ___ café.", "@ é ___ jovem que eu.",
    "@ precisa de ___ tempo.", "@ quer aprender ___ sobre o Brasil.",
  ]);
  lacunas("esta-acentuacao", "está", "esta", [
    "@ ___ na fila do SUS.", "@ ___ com fome.", "@ ___ no ponto de ônibus.",
    "@ ___ esperando o Pix.", "@ ___ de férias.",
  ], [
    "@ comprou ___ camisa aqui.", "@ escolheu ___ opção.", "@ conhece ___ rua?",
    "@ escreveu ___ mensagem.", "@ prefere ___ cor aqui.",
  ]);
  lacunas("e-acentuacao", "é", "e", [
    "@ ___ de Recife.", "@ ___ quem fez o almoço.", "@ ___ uma pessoa gentil.",
    "@ ___ fã de samba.", "@ ___ da turma da manhã.",
  ], [
    "@ comprou arroz ___ feijão.", "@ foi ___ voltou.", "@ gosta de pão ___ manteiga.",
    "@ levou lápis ___ papel.", "@ canta ___ dança.",
  ]);
  lacunas("regencia", "por", "para", [
    "@ passou ___ Manaus.", "@ optou ___ pagar no débito.", "@ torce ___ você.",
    "@ se interessou ___ um curso.", "@ se apaixonou ___ Belém.",
  ], [
    "@ juntou dinheiro ___ viajar.", "@ treinou muito ___ chegar à final.", "@ estuda ___ passar no concurso.",
    "@ parou ___ descansar.", "@ economizou ___ comprar uma casa.",
  ]);
  lacunas("sob-sobre", "sob", "sobre", [
    "@ deixou tudo ___ controle.", "@ trabalha ___ forte pressão.", "@ ficou ___ os cuidados da avó.",
    "@ está ___ a proteção da polícia.", "@ ficou ___ a supervisão da chefia.",
  ], [
    "@ escreveu ___ o Pantanal.", "@ conversou ___ futebol.", "@ perguntou ___ o horário do ônibus.",
    "@ publicou um livro ___ o Cerrado.", "@ leu uma reportagem ___ o carnaval.",
  ]);
  lacunas("pessoa", "sou", "é", [
    "@, eu ___ do Pará.", "@, eu ___ fã de forró.", "@, eu ___ da Bahia.",
    "@, eu ___ de Minas Gerais.", "@, eu ___ de São Luís.",
  ], [
    "@, você ___ do Pará.", "@, você ___ fã de forró.", "@, você ___ da Bahia.",
    "@, você ___ de Minas Gerais.", "@, você ___ de São Luís.",
  ]);
  lacunas("quantificador", "todos", "todas", [
    "@ visitou ___ os estados.", "@ chamou ___ os vizinhos.", "@ lavou ___ os pratos.",
    "@ leu ___ os jornais.", "@ pagou ___ os boletos.",
  ], [
    "@ visitou ___ as capitais.", "@ chamou ___ as vizinhas.", "@ lavou ___ as panelas.",
    "@ leu ___ as revistas.", "@ pagou ___ as contas.",
  ]);
  lacunas("contracao", "do", "da", [
    "@ voltou ___ Rio de Janeiro.", "@ veio ___ Ceará.", "@ gosta ___ café daqui.",
    "@ saiu ___ metrô.", "@ cuida ___ jardim.",
  ], [
    "@ voltou ___ Bahia.", "@ veio ___ Paraíba.", "@ gosta ___ comida daqui.",
    "@ saiu ___ padaria.", "@ cuida ___ horta.",
  ]);

  for (const [grupo, unidade, frases] of [
    ["duracao-dias", "dia", ["@ viajou por", "@ ficou aqui por", "@ esperou por", "@ pediu um prazo de", "@ descansou por"]],
    ["duracao-anos", "ano", ["@ morou em Belém por", "@ trabalhou lá por", "@ estudou em Natal por", "@ voltou depois de", "@ saiu de casa há"]],
  ] as const) {
    for (const [i, frase] of frases.entries()) {
      for (const [j, nome] of nomes.entries()) {
        const base = frase.replace("@", nome);
        const numero = ["dois", "três", "quatro", "cinco", "dez"][(i + j) % 5];
        par(grupo, base + " um", base + " " + numero, unidade, unidade + "s");
      }
    }
  }
  for (const [objeto, outro] of [["caju", "açaí"], ["pão", "bolo"], ["arroz", "feijão"], ["café", "chá"], ["suco", "leite"]]) {
    for (const [i, nome] of nomes.entries()) {
      const [a, b] = i % 2 ? [objeto, outro] : [outro, objeto];
      const pedido = nome + " pediu apenas " + a + ". Pediu ";
      par("compreensao", pedido + a + "? Resposta:", pedido + b + "? Resposta:", "sim", "não");
    }
  }
  if (contagens.size !== 20 || [...contagens.values()].some(n => n !== 500)) throw Error("Invalid group sizes");
  return casos;
}

export type Resultado = Caso & {
  tokens: number;
  idCorreta: number;
  idAlternativa: number;
  previsto: number;
  logitCorreta: number;
  logitAlternativa: number;
};

// Sample whole pairs at regular intervals within every group.
export function amostrar<T extends Caso>(casos: T[], passo: number) {
  if (![1, 5, 25].includes(passo)) throw Error("Use passo 1, 5 ou 25");
  // Rotate the selection to vary nouns and names across templates.
  const pares = new Map<string, number>();
  return casos.filter((caso, i) => {
    const n = pares.get(caso.grupo) ?? 0;
    if (i % 2) pares.set(caso.grupo, n + 1);
    return n % passo === (Math.floor(n / passo) * 7) % passo;
  });
}

function avaliar(modo: string, casos: Caso[], destino: string) {
  const raiz = "models/kimi-k3-0.40b/";
  const bin = resolve(build, "kimi-pt-br" + (process.platform === "win32" ? ".exe" : ""));
  const args = [bin, raiz + "config.ini", raiz + "tokenizer.qbp"];
  if (modo !== "validar") args.push(raiz + (modo === "q5" ? "model-q5.smoe" : "model.smoe"));
  const entrada = casos.map(c => [c.entrada, c.correta, c.alternativa].join("\t") + "\n").join("");
  const proc = Bun.spawnSync(args, { stdin: Buffer.from(entrada), stderr: "inherit" });
  if (!proc.success) throw Error("Falha no avaliador nativo");
  const saida = proc.stdout.toString().trimEnd().split(/\r?\n/);
  if (saida.length !== casos.length) throw Error("Avaliação incompleta");
  const resultados = saida.map((linha, i) => {
    const valores = linha.split("\t").map(Number);
    if (valores.length !== (modo === "validar" ? 3 : 6) || !valores.every(Number.isFinite))
      throw Error("Resultado inválido em " + casos[i].id);
    const [tokens, idCorreta, idAlternativa, previsto, logitCorreta, logitAlternativa] = valores;
    return { ...casos[i], tokens, idCorreta, idAlternativa, previsto, logitCorreta, logitAlternativa };
  });
  const totalTokens = resultados.reduce((s, r) => s + r.tokens, 0);
  console.log(casos.length + " entradas e seus gabaritos preservados, " + totalTokens + " tokens de entrada.");
  if (modo === "validar") return;
  salvar(modo, resultados, destino);
}

export function salvar(modo: string, resultados: Resultado[], destino: string) {
  const grupos = [...new Set(resultados.map(c => c.grupo))];
  const total = resumo(resultados);
  const relatorio = {
    modo, total, grupos: Object.fromEntries(grupos.map(g => [g, resumo(resultados.filter(r => r.grupo === g))])),
  };
  const nome = destino + "/resultado-" + modo + (resultados.length === 10000 ? "" : "-" + resultados.length);
  writeFileSync(nome + ".jsonl", resultados.map(r => JSON.stringify(r) + "\n").join(""));
  writeFileSync(nome + ".json", JSON.stringify(relatorio, null, 2) + "\n");
  writeFileSync(nome + ".html", relatorioHtml(modo, resultados, pecasKimi()));
  console.log(nome + ".html", total);
}

if (import.meta.main) {
  const [modo = "gerar", passo = "1"] = Bun.argv.slice(2);
  if (!["gerar", "validar", "q5", "q8"].includes(modo)) throw Error("Use gerar, validar, q5 ou q8");
  const casos = gerar();
  const destino = join(build, "avaliacao-pt-br");
  mkdirSync(destino, { recursive: true });
  writeFileSync(destino + "/casos.jsonl", casos.map(c => JSON.stringify(c) + "\n").join(""));
  if (modo !== "gerar") avaliar(modo, amostrar(casos, Number(passo)), destino);
}
