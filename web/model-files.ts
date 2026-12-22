/* Which of the files the user opened (several, or a whole model folder) make
 * a model: one .smoe, plus config.ini and tokenizer.qbp when it does not embed
 * them (the converter's default folder: model.smoe, config.ini, tokenizer.qbp,
 * a license...). The engine says when a .smoe needs the other two. */
import type { ModelFiles } from "./protocol";

/* The parts of File used here, so the tests can pass plain objects. */
export interface NamedFile {
  readonly name: string;
}

/* The one file ending in `ext`, preferring `preferred` when there are several. */
function pick<T extends NamedFile>(files: readonly T[], ext: string, preferred: string): T | undefined | "many" {
  const found = files.filter((f) => f.name.toLowerCase().endsWith(ext));
  if (found.length <= 1) return found[0];
  return found.find((f) => f.name.toLowerCase() === preferred) ?? "many";
}

/* The model in `files`, or a message saying what is missing. */
export function pickModelFiles<T extends NamedFile>(files: readonly T[]): { model: T; config?: T; tokenizer?: T } | string {
  const model = pick(files, ".smoe", "model.smoe");
  if (!model) return "Escolha um arquivo .smoe, ou a pasta do modelo.";
  if (model === "many") return "Há mais de um .smoe: escolha só um, junto com o config.ini e o tokenizer.qbp.";
  const config = pick(files, ".ini", "config.ini");
  const tokenizer = pick(files, ".qbp", "tokenizer.qbp");
  if (config === "many") return "Há mais de um .ini: escolha só o config.ini do modelo.";
  if (tokenizer === "many") return "Há mais de um .qbp: escolha só o tokenizer.qbp do modelo.";
  return { model, config, tokenizer };
}

/* The same, typed for the page's File objects. */
export function modelFiles(files: readonly File[]): ModelFiles | string {
  return pickModelFiles(files);
}
