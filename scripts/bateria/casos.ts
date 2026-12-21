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
];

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

/** The reply graded: after a reasoning model's </think>, else all of it. */
export function respostaFinal(stdout: string): string {
  const fim = stdout.lastIndexOf(PENSAMENTO_FIM);
  return (fim < 0 ? stdout : stdout.slice(fim + PENSAMENTO_FIM.length)).trim();
}

/** The tools that ran, from the chat's "[ferramenta] name: ..." notices. */
export function ferramentasUsadas(stderr: string): string[] {
  return [...stderr.matchAll(/\[ferramenta\] (\w+)/g)].map((m) => m[1]!);
}

export function avaliar(caso: Caso, e: Execucao): Nota {
  const resposta = respostaFinal(e.stdout);
  const usadas = ferramentasUsadas(e.stderr);
  const motivos: string[] = [];
  if (e.codigo !== 0) motivos.push(`saiu com código ${e.codigo}`);
  if (!resposta) motivos.push("resposta vazia");
  for (const p of caso.deve ?? []) if (!p.test(resposta)) motivos.push(`faltou ${p.source}`);
  for (const p of caso.naoDeve ?? []) if (p.test(resposta)) motivos.push(`tem ${p.source}`);
  if (caso.ferramenta && !usadas.includes(caso.ferramenta)) motivos.push(`não usou ${caso.ferramenta}`);
  if (caso.semFerramenta && usadas.length) motivos.push(`usou ${usadas.join(", ")}`);
  if (caso.portugues && resposta && emOutraLingua(resposta)) motivos.push("em outra língua");
  return { passou: motivos.length === 0, motivos, resposta };
}
