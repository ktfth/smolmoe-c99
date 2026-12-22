/* A reasoning model's reply (DeepSeek-R1): its thoughts, then </think>, then
 * the answer. The prompt already opened the <think> block, so the reply
 * starts inside it. */

export interface ThinkingReply {
  readonly thought: string;
  /* Empty until </think>. */
  readonly answer: string;
  /* </think> was written. */
  readonly done: boolean;
}

const CLOSE = "</think>";

export function splitThinking(raw: string): ThinkingReply {
  const end = raw.indexOf(CLOSE);
  if (end < 0) return { thought: raw.trim(), answer: "", done: false };
  return { thought: raw.slice(0, end).trim(), answer: raw.slice(end + CLOSE.length).trim(), done: true };
}

/* The title of the thoughts block. finished: the reply is over (the token
 * limit, or Parar, can end it before </think>). pieces: text pieces received
 * so far, about one per token, so a slow model is seen to be moving. */
export function thinkingLabel(r: ThinkingReply, finished: boolean, pieces = 0): string {
  if (r.done) return "Raciocínio";
  if (finished) return "Raciocínio sem resposta: o modelo parou antes de responder (limite de tokens ou Parar)";
  return pieces ? `Pensando… (${pieces} tokens)` : "Pensando…";
}
