/**
 * Writes tests/goldens/granite-tokenizer.json: Hugging Face token ids of Granite 3.1 1B A400M Instruct for texts
 * and for conversations rendered by its own chat template. Not part of the test run; it needs two packages the
 * repository does not depend on, Hugging Face's Rust tokenizers (Node binding) and its Jinja engine:
 *
 *   bun add tokenizers@1.0.0 @huggingface/jinja            (in any scratch directory DIR)
 *   bun tests/support/gen-granite-goldens.ts --hf DIR --source downloads/granite-3.1-1b-a400m-instruct [--fuzz N]
 *
 * --source also needs tokenizer_config.json, which holds the template. Ids are given in the source's numbering and
 * in the runtime's (scripts/hf/granitemoe.ts). --fuzz compares N random texts with the built runtime instead and
 * writes nothing.
 */
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { parseArgs } from "node:util";

import { GRANITE_1B_A400M, graniteTokenizer } from "../../scripts/hf/granitemoe";
import { BINARY, ROOT } from "./run";

interface Encoder { encode(text: string, options?: { addSpecialTokens?: boolean }): { ids: Uint32Array } }
interface Message { readonly role: "system" | "user" | "assistant"; readonly content: string }

const TEXTS = [
  "Olá, você sabe programar?", "ação, coração, português e memória.", "Não é possível; tente às 10h30.",
  "Qual é a capital do Brasil?", "R$ 1.234,56 (15% de 230 = 34,5)", "1234567890 12 345 6", "x=1;y=22;z=333",
  "  dois espaços  no meio  e no fim  ", "a\nb\n\nc\r\n\r\n  d\t\te", "\n", " ", "   ", "\n\n\n", " \n \n x", "fim\n",
  "it's we're I'll I'd they've I'm don't", "IT'S WE'RE I'LL", "d'água 'aspas' 's 'S ''s", "Get-ChildItem C:\\Users -Recurse | Sort-Object Length",
  "sudo systemctl restart nginx && journalctl -u nginx --since \"1 hour ago\"", "```bash\ndf -h\n```", "e-mail: ana@exemplo.com.br",
  "日本語のテキスト", "Привет, мир", "مرحبا بالعالم", "emoji 😀👩‍💻 e ½ ² Ⅷ", "a\u00a0b\u2003c\u0085d\ufeffe", "é (composto) e\u0301 (decomposto)",
  "<|end_of_text|> <|start_of_role|>user<|end_of_role|>", "supercalifragilisticexpialidocious", "ſ's ſ'ſ", "a\u{40000}b \u{100000}",
];

const CHATS: readonly (readonly Message[])[] = [
  [{ role: "system", content: "Você é um assistente útil. Responda em português." }, { role: "user", content: "Qual é a capital do Brasil?" }],
  [{ role: "system", content: "" }, { role: "user", content: "  oi\n" }],
  [{ role: "system", content: "Seja breve." }, { role: "user", content: "Quanto é 2+2?" }, { role: "assistant", content: "2 + 2 = 4." },
    { role: "user", content: "E o dobro disso?" }],
];

const { values } = parseArgs({ options: { hf: { type: "string" }, source: { type: "string" }, fuzz: { type: "string" } } });
if (!values.hf || !values.source) throw new Error("usage: gen-granite-goldens.ts --hf DIR --source DIR [--fuzz N]");
const need = createRequire(join(resolve(values.hf), "package.json"));
const { Tokenizer } = need("tokenizers") as { Tokenizer: { fromFile(path: string): Encoder } };
const { Template } = need("@huggingface/jinja") as { Template: new (text: string) => { render(ctx: object): string } };

const read = (name: string) => JSON.parse(readFileSync(join(values.source!, name), "utf8"));
const hf = Tokenizer.fromFile(join(values.source, "tokenizer.json"));
const vocab = read("config.json").vocab_size as number;
const { toNew, bytes } = graniteTokenizer(read("tokenizer.json"), vocab);
const added = (read("tokenizer.json").added_tokens as { content: string }[]).map((a) => a.content);

/** Hugging Face would read a marker typed by the user as control; the runtime never does (docs/FORMAT.md), so such a
 * text is encoded in pieces that no longer spell one: what the reference gives for the same characters as text. */
const isPlain = (text: string) => !added.some((a) => text.includes(a));

function plain(text: string): number[] {
  if (!isPlain(text)) throw new Error(`the reference would read control tokens in ${JSON.stringify(text)}`);
  return [...hf.encode(text, { addSpecialTokens: false }).ids];
}

/** Random texts over the characters that decide where a pre-token ends. */
function fuzz(count: number): void {
  const dir = mkdtempSync(join(tmpdir(), "granite-fuzz-"));
  const pools = [" ", "  ", "\n", "\r\n", "\t", "a", "ção", "É", "Ab", "'s", "'S", "'re", "'", "12", "7", "½", "²", ".", ",", "...", "-", "$", "日本", "é",
    "e\u0301", "😀", "\u00a0", "\u2003", "\u0085", "\ufeff", "_", "ß", "ǅ", "ʰ", "٣", "Ⅷ", "\u200d", "\0x".slice(1), "Brasil", " de", "função", "http://"];
  let seed = 12345;
  const next = (n: number) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
  let bad = 0;
  try {
    writeFileSync(join(dir, "tokenizer.qbp"), bytes);
    const config = join(ROOT, "models/granite-3.1-1b-a400m-instruct/config.ini");
    for (let i = 0; i < count; i++) {
      const text = Array.from({ length: 1 + next(1200) }, () => pools[next(pools.length)]!).join("");
      if (!isPlain(text)) continue;
      writeFileSync(join(dir, "p.txt"), text);
      const r = Bun.spawnSync([BINARY, "--config", config, "--tokenizer", join(dir, "tokenizer.qbp"), "--prompt-file", join(dir, "p.txt"),
        "--context", "16384", "--tokenize-only", "--token-ids", join(dir, "ids.txt")]);
      if (r.exitCode) throw new Error(r.stderr.toString());
      const got = readFileSync(join(dir, "ids.txt"), "utf8").trim().split("\n").map(Number), want = plain(text).map((id) => toNew[id]!);
      if (got.length !== want.length || got.some((x, j) => x !== want[j])) {
        const j = got.findIndex((x, k) => x !== want[k]);
        if (bad++ < 5) console.log(`differs at token ${j}: ${got.slice(j, j + 5)} / ${want.slice(j, j + 5)}\n${JSON.stringify(text.slice(0, 300))}`);
      }
    }
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
  console.log(`${count} random texts, ${bad} differ`);
  process.exit(bad ? 1 : 0);
}

if (values.fuzz) fuzz(Number(values.fuzz));

const template = new Template(read("tokenizer_config.json").chat_template as string);
const runtime = (ids: readonly number[]) => ids.map((id) => toNew[id]!);
const cases = [
  ...TEXTS.filter(isPlain).map((text) => ({ text, reference_ids: plain(text) })),
  ...CHATS.map((messages) => {
    const rendered = template.render({ messages, add_generation_prompt: true });
    return { messages, rendered, reference_ids: [...hf.encode(rendered, { addSpecialTokens: false }).ids] };
  }),
].map((c) => ({ ...c, runtime_ids: runtime(c.reference_ids) }));
const out = join(ROOT, "tests/goldens/granite-tokenizer.json");
writeFileSync(out, `${JSON.stringify({
  reference: `Hugging Face tokenizers 1.0.0 (Node binding) and @huggingface/jinja on ${GRANITE_1B_A400M.repo} (revision ` +
    `${GRANITE_1B_A400M.revision.slice(0, 8)}), development validation only`,
  cases,
}, null, 1)}\n`);
console.log(`${cases.length} cases -> ${out}`);
