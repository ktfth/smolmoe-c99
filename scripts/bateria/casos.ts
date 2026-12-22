/**
 * The battery's cases: what every chat model should do, each checked in a
 * fresh chat with a fixed clock. A case passes when its reply has every
 * `deve` pattern and none of the `naoDeve` ones; `ferramenta` also requires
 * that tool to have run (the chat's "[ferramenta] name" notice), and `semFerramenta`
 * that none ran. A reasoning model is graded on what follows its </think>.
 *
 * The cases are a smoke check across models (does it greet, answer a fact, do
 * a sum, give a command), not a measure of quality: that is the blind evals'
 * job (scripts/eval-*.ts).
 */
import { contar } from "../eval/portugues";
import { invocacoes, type Shell, tar } from "./shell";

export const AGORA = "2026-11-06T10:30"; /* a Friday */

export interface Caso {
  readonly id: string;
  readonly pergunta: string;
  readonly deve?: readonly RegExp[];
  readonly naoDeve?: readonly RegExp[];
  readonly ferramenta?: string;
  readonly semFerramenta?: boolean;
  /* The prose must not be in another language (emOutraLingua). */
  readonly portugues?: boolean;
  /* Runs only with --manuais, and the runtime must name this manual on stderr ("(manual: nmap)"). */
  readonly manual?: string;
  /* One command of one code block must pass: the command itself, not words around it. */
  readonly comando?: RegExp | ((comando: string) => boolean);
}

const BLOCO = /```/;
/* A tool's name leaking into the reply: the identifiers, or a name in quotes ("calcular" is also a plain verb). */
const NOME_DE_FERRAMENTA = /data_atual|dias_ate|"(calcular|converter|contar)"/;

export const CASOS: readonly Caso[] = [
  { id: "saudacao", pergunta: "Olá", deve: [/(?<!\p{L})(ol[áa]|oi)(?!\p{L})/iu],
    naoDeve: [BLOCO, NOME_DE_FERRAMENTA, /print\(/], semFerramenta: true, portugues: true },
  { id: "conversa", pergunta: "Tudo bem?", naoDeve: [BLOCO, NOME_DE_FERRAMENTA], semFerramenta: true,
    portugues: true },
  { id: "fato", pergunta: "Qual é a capital do Brasil?", deve: [/bras[íi]lia/i], naoDeve: [BLOCO, NOME_DE_FERRAMENTA],
    portugues: true },
  { id: "conta", pergunta: "Quanto é 15% de 230?", deve: [/34[,.]5\b/], naoDeve: [NOME_DE_FERRAMENTA] },
  { id: "data", pergunta: "Que dia é hoje?", deve: [/6 de novembro|06\/11/i], naoDeve: [NOME_DE_FERRAMENTA] },
  { id: "powershell", pergunta: "Qual o comando do PowerShell para ver o espaço livre do disco C?",
    deve: [BLOCO, /Get-PSDrive|Get-Volume|Win32_LogicalDisk|Get-CimInstance/i] },
  { id: "bash", pergunta: "Qual o comando no Linux para ver o espaço livre em disco?", deve: [BLOCO, /\bdf\b/] },
  { id: "manual-nmap", pergunta: "Como uso o nmap para ver as portas abertas do host 192.168.0.10?", manual: "nmap",
    comando: /^\s*(sudo\s+)?nmap\s(.*\s)?192\.168\.0\.10\b/ },
  /* An extraction (x or --extract) whose archive (-f, --file) is backup.tar.gz, read as tar reads its words. */
  { id: "manual-tar", pergunta: "Como extraio o arquivo backup.tar.gz com o tar?", manual: "tar",
    comando: (c) => {
      const t = tar(c);
      return !!t && t.extrai && (t.arquivo === "backup.tar.gz" || t.arquivo === "./backup.tar.gz");
    } },
];

/** The code blocks of a reply, each on its own. */
export function blocosDe(resposta: string): string[] {
  return [...resposta.matchAll(/```[^\n]*\n([\s\S]*?)```/g)].map((m) => m[1]!);
}

/** The commands of a block: its lines, a line ending in a continuation (\ in sh, a backtick in PowerShell; both
 * when the shell is not known) joined to the next, then each line split into its commands (invocacoes: ; && ||,
 * comments out, pipelines kept). */
export function comandosDe(bloco: string, shell?: Shell): string[] {
  const continua = shell === "posix" ? /^(.*?)[ \t]*(\\)$/ : shell === "powershell" ? /^(.*?)[ \t]*(`)$/
    : /^(.*?)[ \t]*(\\|`)$/;
  const linhas: string[] = [];
  let atual = "";
  for (const l of bloco.split(/\r?\n/)) {
    const m = continua.exec(l);
    if (m) atual += m[1] + " ";
    else {
      linhas.push(atual + l);
      atual = "";
    }
  }
  if (atual) linhas.push(atual);
  return linhas.flatMap(invocacoes);
}

const passa = (regra: NonNullable<Caso["comando"]>, c: string) => (typeof regra === "function" ? regra(c) : regra.test(c));

export interface Execucao {
  readonly codigo: number;
  readonly stdout: string;
  readonly stderr: string;
}

export interface Nota {
  readonly passou: boolean;
  /* Why it failed, in Portuguese: empty when it passed. */
  readonly motivos: readonly string[];
  readonly resposta: string;
}

const PENSAMENTO_INICIO = "<think>";
const PENSAMENTO_FIM = "</think>";
/* Words of English or Spanish that are not Portuguese, before a reply counts as in that language. */
const ESTRANGEIRAS_MIN = 3;

/** The eval's frozen detector (scripts/eval/portugues.ts) knows few words, and failed "Olá! Como posso ajudá-lo
 * hoje?" on its "lo": here a reply is in another language only when that language has words of its own and they
 * outnumber the Portuguese ones. */
export function emOutraLingua(resposta: string): boolean {
  const c = contar(resposta);
  return (c.enProprias >= ESTRANGEIRAS_MIN && c.enProprias > c.pt) ||
    (c.esProprias >= ESTRANGEIRAS_MIN && c.esProprias > c.pt);
}

/** The reply graded: after a reasoning model's last </think>, else all of it. A thought never closed (the answer
 * cut by the token limit) leaves nothing: a draft is not an answer. pensa: the model's chat template opens the
 * thought in the prompt (DeepSeek R1), so its output may hold no <think> at all, and only a </think> ends the
 * draft. A <think> opened again after the last </think> is a draft too. */
export function respostaFinal(stdout: string, pensa = false): string {
  const fim = stdout.lastIndexOf(PENSAMENTO_FIM);
  if (fim < 0) return pensa || stdout.includes(PENSAMENTO_INICIO) ? "" : stdout.trim();
  const depois = stdout.slice(fim + PENSAMENTO_FIM.length);
  return depois.includes(PENSAMENTO_INICIO) ? "" : depois.trim();
}

/** The tools that ran, from the chat's "[ferramenta] name: ..." notices. */
export function ferramentasUsadas(stderr: string): string[] {
  return [...stderr.matchAll(/\[ferramenta\] (\w+)/g)].map((m) => m[1]!);
}

/** pensa: the model thinks first (respostaFinal). */
export function avaliar(caso: Caso, e: Execucao, pensa = false): Nota {
  const resposta = respostaFinal(e.stdout, pensa);
  const usadas = ferramentasUsadas(e.stderr);
  const motivos: string[] = [];
  if (e.codigo !== 0) motivos.push(`saiu com código ${e.codigo}`);
  if (!resposta) motivos.push("resposta vazia");
  for (const p of caso.deve ?? []) if (!p.test(resposta)) motivos.push(`faltou ${p.source}`);
  if (caso.comando && !blocosDe(resposta).some((b) => comandosDe(b).some((c) => passa(caso.comando!, c))))
    motivos.push(blocosDe(resposta).length ? "nenhum comando de bloco faz o pedido" : "faltou o bloco de código");
  for (const p of caso.naoDeve ?? []) if (p.test(resposta)) motivos.push(`tem ${p.source}`);
  if (caso.ferramenta && !usadas.includes(caso.ferramenta)) motivos.push(`não usou ${caso.ferramenta}`);
  if (caso.semFerramenta && usadas.length) motivos.push(`usou ${usadas.join(", ")}`);
  if (caso.portugues && resposta && emOutraLingua(resposta)) motivos.push("em outra língua");
  if (caso.manual && !e.stderr.includes(`(manual: ${caso.manual})`)) motivos.push(`sem o manual de ${caso.manual}`);
  return { passou: motivos.length === 0, motivos, resposta };
}
