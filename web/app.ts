/* The page: model choice and loading, then the chat. The engine runs in a
 * worker (web/engine-worker.ts); this file only touches the DOM. Model text
 * is always inserted as text, never as HTML. */
import { isRecipeNotice, readableNotice } from "./format";
import { renderMarkdown } from "./markdown";
import { modelFiles } from "./model-files";
import { canDownload } from "./model-source";
import type { FromWorker, LoadPhase, ModelEntry, ToWorker } from "./protocol";
import { splitThinking, thinkingLabel } from "./thinking";
import type { EngineStats } from "./wasm-host";

const DEFAULT_CONTEXT = 2048;
const MB = 1_000_000; /* as the release page and the docs count */

const $ = <T extends HTMLElement>(id: string): T => document.getElementById(id) as T;
const number = new Intl.NumberFormat("pt-BR", { maximumFractionDigits: 1 });

const ui = {
  setup: $("setup"),
  modelName: $("model-name"),
  modelSelect: $<HTMLSelectElement>("model-select"),
  modelHelp: $("model-help"),
  download: $<HTMLButtonElement>("download"),
  file: $<HTMLInputElement>("file"),
  folder: $<HTMLInputElement>("folder"),
  progress: $<HTMLProgressElement>("progress"),
  status: $("status"),
  chat: $("chat"),
  log: $("log"),
  form: $<HTMLFormElement>("form"),
  input: $<HTMLTextAreaElement>("input"),
  send: $<HTMLButtonElement>("send"),
  stop: $<HTMLButtonElement>("stop"),
  stats: $("stats"),
  reset: $<HTMLButtonElement>("reset"),
};

const params = new URLSearchParams(location.search);
const worker = new Worker(new URL("./engine-worker.js", import.meta.url), { type: "module" });
let reply: Entry | undefined;
let busy = false;
let backend = "";
let thinks = false; /* the open model reasons before it answers */
let recipe = false; /* the text coming next is a recipe's ready command, not the model's */
let stopFlag: Int32Array | undefined;

function copyText(value: string, button: HTMLButtonElement): void {
  const prev = button.textContent ?? "Copiar";
  const done = () => {
    button.textContent = "Copiado!";
    button.classList.add("copied");
    window.setTimeout(() => {
      button.textContent = prev;
      button.classList.remove("copied");
    }, 1500);
  };
  if (navigator.clipboard?.writeText) {
    navigator.clipboard.writeText(value).then(done).catch(() => fallbackCopy(value, done));
  } else {
    fallbackCopy(value, done);
  }
}

function fallbackCopy(value: string, onDone: () => void): void {
  const ta = document.createElement("textarea");
  ta.value = value;
  ta.style.position = "fixed";
  ta.style.opacity = "0";
  document.body.appendChild(ta);
  ta.select();
  try {
    document.execCommand("copy");
    onDone();
  } finally {
    ta.remove();
  }
}

function post(message: ToWorker): void {
  worker.postMessage(message);
}

/* Threads: half the logical cores (the other half are usually hyperthreads
 * or efficiency cores), between 1 and 8; ?threads=N overrides. */
function threads(): number {
  const asked = Number(params.get("threads"));
  if (asked >= 1) return Math.min(Math.floor(asked), 16);
  return Math.max(1, Math.min(8, Math.floor((navigator.hardwareConcurrency || 4) / 2)));
}

function setStatus(text: string, error = false): void {
  ui.status.textContent = text;
  ui.status.classList.toggle("error", error);
}

/* The page needs shared memory (cross-origin isolation) and SIMD128. */
function unsupported(): string | undefined {
  if (!self.crossOriginIsolated) return "Esta página precisa de isolamento de origem (cabeçalhos COOP e COEP) para usar threads.";
  /* A module whose one function returns a v128.const. */
  const simd = new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 22, 1, 20, 0, 253, 12,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 11]);
  if (!WebAssembly.validate(simd)) return "Este navegador não tem WebAssembly SIMD; use uma versão recente do Chrome, Edge, Firefox ou Safari.";
  return undefined;
}

const PHASES: Record<LoadPhase, string> = {
  download: "Baixando",
  cache: "Lendo do cache do navegador",
  file: "Lendo o arquivo",
  check: "Conferindo o modelo",
  prepare: "Preparando o modelo",
};

function progress(phase: LoadPhase, loaded: number, total: number): void {
  ui.progress.hidden = false;
  if (phase === "check" || (phase === "prepare" && !total)) {
    ui.progress.removeAttribute("value");
    setStatus(`${PHASES[phase]}…`);
    return;
  }
  ui.progress.value = total ? loaded / total : 0;
  if (phase === "prepare") {
    setStatus(`${PHASES.prepare}: ${loaded} de ${total} tokens do prompt do sistema. Só a primeira abertura demora; ` +
      "depois ele fica guardado no navegador.");
    return;
  }
  setStatus(`${PHASES[phase]}: ${number.format(loaded / MB)} de ${number.format(total / MB)} MB`);
}

function rate(tokens: number, seconds: number): string {
  return seconds > 0 ? `${number.format(tokens / seconds)} tokens/s` : "";
}

function showStats(s: EngineStats): void {
  const parts = [backend, `${s.threads} thread${s.threads === 1 ? "" : "s"}`, `contexto ${s.context}`];
  const speed = rate(s.generated, s.decodeSeconds);
  if (speed) parts.push(`escrita ${speed}`);
  ui.stats.textContent = parts.join(" · ");
}

/* One bubble. thinking: the text is a reasoning model's own reply, which starts
 * inside <think> (a recipe's ready command is not); finished: the reply is over. */
interface Entry {
  readonly box: HTMLElement;
  readonly body: HTMLElement;
  raw: string;
  readonly thinking: boolean;
  finished: boolean;
  pieces: number; /* text pieces received, about one per token */
}

/* A reply as the page shows it: a reasoning model's thoughts in a block of
 * their own (open until it answers), then the answer. */
function renderReply(e: Entry): Node {
  if (!e.thinking) return renderMarkdown(e.raw, copyText);
  const r = splitThinking(e.raw);
  const out = document.createDocumentFragment();
  const details = document.createElement("details");
  details.className = "thinking";
  details.open = !r.done;
  const summary = document.createElement("summary");
  summary.textContent = thinkingLabel(r, e.finished, e.pieces);
  const thought = document.createElement("div");
  thought.className = "thought";
  thought.textContent = r.thought;
  details.append(summary, thought);
  out.append(details);
  if (r.answer) out.append(renderMarkdown(r.answer, copyText));
  return out;
}

/* What the copy button copies: a reasoning model's answer, without the thoughts. */
const copyable = (e: Entry): string => (e.thinking ? splitThinking(e.raw).answer || e.raw : e.raw);

function addMessage(kind: "user" | "bot" | "notice", text: string, thinking = false): Entry {
  const div = document.createElement("div");
  div.className = `msg ${kind}`;
  const body = document.createElement("div");
  body.className = kind === "bot" ? "msg-body md" : "msg-body";
  const entry: Entry = { box: div, body, raw: text, thinking, finished: false, pieces: 0 };
  if (kind === "bot") {
    body.replaceChildren(renderReply(entry));
  } else {
    body.textContent = text;
  }
  div.appendChild(body);
  if (kind === "bot" || kind === "user") {
    const bar = document.createElement("div");
    bar.className = "msg-actions";
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "copy-btn";
    btn.textContent = "Copiar";
    btn.onclick = () => copyText(kind === "bot" ? copyable(entry) : entry.raw, btn);
    bar.appendChild(btn);
    div.appendChild(bar);
  }
  ui.log.append(div);
  ui.log.scrollTop = ui.log.scrollHeight;
  return entry;
}

function setBusy(on: boolean): void {
  busy = on;
  ui.send.disabled = on;
  ui.reset.disabled = on;
  ui.stop.hidden = !on || !stopFlag;
  ui.stop.disabled = false;
}

function start(message: ToWorker): void {
  ui.download.disabled = true;
  ui.file.disabled = true;
  ui.folder.disabled = true;
  setStatus("Iniciando…");
  post(message);
}

worker.onmessage = (event: MessageEvent<FromWorker>) => {
  const m = event.data;
  switch (m.type) {
    case "progress":
      progress(m.phase, m.loaded, m.total);
      break;
    case "ready":
      backend = m.backend;
      thinks = m.thinks;
      stopFlag = new Int32Array(m.stop);
      ui.setup.hidden = true;
      ui.chat.hidden = false;
      showStats(m.stats);
      addMessage("notice", `Modelo pronto em ${number.format(m.seconds)} s` +
        (m.reused ? " (prompt do sistema já processado)" : "") + "." +
        (m.tools ? " Ferramentas: data_atual, dias_ate, calcular, converter, contar." : "") +
        (m.thinks ? " Este modelo pensa antes de responder; o raciocínio fica recolhido acima da resposta." : ""));
      ui.input.focus();
      break;
    case "text":
      reply ??= addMessage("bot", "", thinks && !recipe);
      reply.raw += m.chunk;
      reply.pieces += 1;
      reply.body.replaceChildren(renderReply(reply));
      ui.log.scrollTop = ui.log.scrollHeight;
      break;
    case "notice":
      reply = undefined; /* the answer after a tool call is a new bubble */
      recipe = isRecipeNotice(m.line);
      addMessage("notice", readableNotice(m.line));
      break;
    case "done":
      if (reply) {
        reply.raw = reply.raw.trimEnd();
        reply.finished = true;
        reply.body.replaceChildren(renderReply(reply));
      }
      reply = undefined;
      recipe = false;
      if (stopFlag && Atomics.load(stopFlag, 0)) addMessage("notice", "Resposta interrompida.");
      setBusy(false);
      showStats(m.stats);
      ui.input.focus();
      break;
    case "error":
      setBusy(false);
      if (!ui.chat.hidden) addMessage("notice", `Erro: ${m.message}. Recarregue a página.`);
      else setStatus(`Erro: ${m.message}. Recarregue a página para tentar de novo.`, true);
      break;
  }
};

async function init(): Promise<void> {
  const problem = unsupported();
  let models: ModelEntry[] = [];
  try {
    models = (await (await fetch("./models.json")).json()) as ModelEntry[];
  } catch {
    models = [];
  }
  let selected: ModelEntry | undefined = models[0];
  const renderModel = (model: ModelEntry | undefined) => {
    selected = model;
    if (!model) return;
    ui.modelName.textContent = model.name;
    /* A url without a SHA-256 in the manifest is not downloaded: only a file (web/model-source.ts). */
    ui.modelHelp.textContent = canDownload(model)
      ? `${number.format(model.bytes / MB)} MB, conferidos pelo SHA-256 do catálogo e guardados no navegador. Ou abra um modelo do seu computador.`
      : `Abra o ${model.file} (${number.format(model.bytes / MB)} MB) baixado do Release, ou a pasta de um modelo ` +
        "convertido (model.smoe, config.ini e tokenizer.qbp).";
    ui.download.hidden = !canDownload(model);
  };
  if (models.length > 1) {
    ui.modelSelect.hidden = false;
    models.forEach((m, idx) => {
      const opt = document.createElement("option");
      opt.value = String(idx);
      opt.textContent = canDownload(m) ? `${m.name} (disponível)` : m.name;
      ui.modelSelect.append(opt);
    });
    ui.modelSelect.onchange = () => renderModel(models[Number(ui.modelSelect.value)]);
  }
  renderModel(selected);
  if (problem) {
    setStatus(problem, true);
    ui.download.disabled = true;
    ui.file.disabled = true;
    ui.folder.disabled = true;
    return;
  }
  ui.download.onclick = () => start({ type: "open", model: selected, context: DEFAULT_CONTEXT, threads: threads() });
  const openPicked = (input: HTMLInputElement) => {
    const picked = modelFiles([...(input.files ?? [])]);
    input.value = "";
    if (typeof picked === "string") setStatus(picked, true);
    else start({ type: "open", files: picked, context: DEFAULT_CONTEXT, threads: threads() });
  };
  ui.file.onchange = () => openPicked(ui.file);
  ui.folder.onchange = () => openPicked(ui.folder);
}

ui.form.onsubmit = (event) => {
  event.preventDefault();
  const text = ui.input.value.trim();
  if (!text || busy) return;
  ui.input.value = "";
  addMessage("user", text);
  setBusy(true);
  post({ type: "send", text });
};

ui.input.onkeydown = (event) => {
  if (event.key === "Enter" && !event.shiftKey && !event.isComposing) {
    event.preventDefault();
    ui.form.requestSubmit();
  }
};

/* The worker is busy writing; the flag it shares with the page ends the reply at the next token. */
ui.stop.onclick = () => {
  if (!stopFlag) return;
  Atomics.store(stopFlag, 0, 1);
  ui.stop.disabled = true;
};

ui.reset.onclick = () => {
  ui.log.replaceChildren();
  post({ type: "reset" });
  addMessage("notice", "Conversa reiniciada.");
};

void init();
