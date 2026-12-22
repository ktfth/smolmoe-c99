/* Messages between the page (web/app.ts) and its engine worker. */
import type { EngineStats } from "./wasm-host";

/* Files the user opened: a .smoe, plus its config and tokenizer when the .smoe
 * does not embed them (web/model-files.ts). */
export interface ModelFiles {
  readonly model: File;
  readonly config?: File;
  readonly tokenizer?: File;
}

export type ToWorker =
  | { type: "open"; model?: ModelEntry; files?: ModelFiles; context: number; threads: number }
  | { type: "send"; text: string }
  | { type: "reset" };

/* prepare: loaded and total are tokens of the system prompt (0 of 0 before it starts). */
export type LoadPhase = "download" | "cache" | "file" | "check" | "prepare";

export type FromWorker =
  | { type: "progress"; phase: LoadPhase; loaded: number; total: number }
  /* stop: a shared Int32Array buffer; storing 1 in element 0 ends the reply being written.
   * tools: the model calls the local tools; thinks: it reasons first, then writes </think> and the answer. */
  | { type: "ready"; backend: string; threads: number; context: number; stats: EngineStats; reused: boolean;
      seconds: number; stop: SharedArrayBuffer; tools: boolean; thinks: boolean }
  | { type: "text"; chunk: string }
  | { type: "notice"; line: string }
  | { type: "done"; ok: boolean; stats: EngineStats }
  | { type: "error"; message: string; fatal: boolean };

/* A model the page offers (web/models.json). An empty url: only "open a file".
 * prompts: where processed system prompts are published, by key (made by the
 * native chat, bit for bit what the page would make; see docs/WEB.md). */
export interface ModelEntry {
  readonly name: string;
  readonly file: string;
  readonly bytes: number;
  readonly sha256: string;
  readonly url: string;
  readonly prompts?: string;
}
