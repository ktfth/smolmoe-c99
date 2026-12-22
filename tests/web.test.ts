/**
 * The browser build (make web) driven by the page's own host code
 * (web/wasm-host.ts) under bun: memory limits, worker threads, loading a
 * self-contained .smoe, and a tool chat that must match the native chat.
 * The cache logic runs against a fake Cache API; the DOM and a real
 * download were checked by hand (docs/WEB.md).
 */
import { afterAll, describe, expect, test } from "bun:test";
import { createHash } from "node:crypto";
import { existsSync } from "node:fs";
import { join } from "node:path";

import { CheckpointId, ID_BLOCK } from "../web/checkpoint-id";
import { isRecipeNotice, readableNotice } from "../web/format";
import { splitThinking, thinkingLabel } from "../web/thinking";
import { parseInline, parseMarkdown } from "../web/markdown";
import { pickModelFiles } from "../web/model-files";
import { cacheKey, canDownload, copyModel, DigestError, expectedDigest, type Fetch, forget, hostedPrompt, keepPrompt,
  keptPrompt, loadCatalogued, type ModelCache, openSource, promptKey, remember, SourceError } from "../web/model-source";
import { Sha256 } from "../web/sha256";
import { EngineError, INITIAL_PAGES, MAX_MODEL_BYTES, MAXIMUM_PAGES, type PoolWorker, utf8Prefix, WasmEngine } from "../web/wasm-host";
import { BINARY, BUNDLE_BINARY, bundledModel, modelArgs, ROOT, run, runWithInput, tempDir } from "./support/run";

const WEB_WASM = join(ROOT, "build", "web", "smolmoe.wasm");
const built = existsSync(WEB_WASM);
const qwen = bundledModel("qwen2.5-0.5b-instruct", "tokenizer.qbp");
const SLOW = Number(process.env.SMOLMOE_SLOW_MS ?? 180_000);
const work = tempDir("web");
afterAll(() => work.dispose());

test("the browser build is present where CI expects it", () => {
  if (process.env.SM_EXPECT_WASM === "1") expect(built).toBe(true);
});

describe("page text", () => {
  test("a tool notice reads as the tool and its summary", () => {
    const line = '[ferramenta] calcular: {"name": "calcular", "arguments": {"expressao": "15% de 230"}} -> '
      + '{"resumo": "O resultado é 34,5.", "expressao": "15% de 230", "resultado": "34,5"}';
    expect(readableNotice(line)).toBe("ferramenta calcular: O resultado é 34,5.");
    expect(readableNotice('[ferramenta] dias_ate: {...} -> {"erro": "data inválida"}')).toBe("ferramenta dias_ate: erro: data inválida");
  });

  test("other notices, and results without a summary, show as they came", () => {
    expect(readableNotice("(contexto cheio: conversa reiniciada)")).toBe("(contexto cheio: conversa reiniciada)");
    const odd = '[ferramenta] data_atual: {} -> {"data": "6 de novembro"}';
    expect(readableNotice(odd)).toBe(odd);
    expect(readableNotice("[ferramenta] x: y -> {not json}")).toBe("[ferramenta] x: y -> {not json}");
  });

  test("a recipe's notice says the command is the recipe book's, not the model's", () => {
    expect(isRecipeNotice("[receita] a memória RAM total e livre")).toBe(true);
    expect(isRecipeNotice("[ferramenta] calcular: x -> {}")).toBe(false);
    expect(readableNotice("[receita] a memória RAM total e livre")).toBe(
      "receita pronta para ver a memória RAM total e livre; o comando abaixo não vem do modelo.");
  });

  test("the thoughts block says when the model is thinking, answered, or stopped before answering", () => {
    const thinking = splitThinking("O usuário quer");
    expect(thinkingLabel(thinking, false)).toBe("Pensando…");
    expect(thinkingLabel(thinking, false, 120)).toBe("Pensando… (120 tokens)");
    expect(thinkingLabel(thinking, true)).toStartWith("Raciocínio sem resposta");
    expect(thinkingLabel(splitThinking("x</think>4"), false)).toBe("Raciocínio");
    expect(thinkingLabel(splitThinking("x</think>4"), true)).toBe("Raciocínio");
  });

  test("a reasoning reply splits into the thoughts and, after </think>, the answer", () => {
    expect(splitThinking("O usuário quer a capital.\nÉ Brasília.")).toEqual(
      { thought: "O usuário quer a capital.\nÉ Brasília.", answer: "", done: false });
    expect(splitThinking("Penso.\n</think>\n\nA capital é **Brasília**.\n")).toEqual(
      { thought: "Penso.", answer: "A capital é **Brasília**.", done: true });
    expect(splitThinking("</think>Só a resposta.")).toEqual({ thought: "", answer: "Só a resposta.", done: true });
  });

  test("a message cut to fit the engine never splits a character", () => {
    const bytes = new TextEncoder().encode("ação");
    expect(utf8Prefix(bytes, 100)).toBe(bytes.length);
    expect(utf8Prefix(bytes, 2)).toBe(1); /* "a" + half of "ç" -> "a" */
    expect(utf8Prefix(bytes, 3)).toBe(3);
  });

  test("markdown parser handles headings, inline styles, lists, tables and code blocks", () => {
    const md = [
      "# Título",
      "Texto com **negrito**, *itálico* e `código`.",
      "- item 1",
      "- item 2",
      "```bash",
      "df -h",
      "```",
      "| A | B |",
      "|---|---|",
      "| 1 | 2 |",
    ].join("\n");
    const blocks = parseMarkdown(md);
    expect(blocks.map((b) => b.type)).toEqual(["heading", "p", "ul", "code", "table"]);
    expect(blocks[3]).toEqual({ type: "code", lang: "bash", code: "df -h" });
    expect(parseInline("a **b** `c` *d*")).toEqual([
      { type: "text", value: "a " },
      { type: "bold", value: "b" },
      { type: "text", value: " " },
      { type: "code", value: "c" },
      { type: "text", value: " " },
      { type: "italic", value: "d" },
    ]);
  });
});

describe("files the user opens", () => {
  const f = (name: string) => ({ name });
  const names = (r: ReturnType<typeof pickModelFiles>) =>
    typeof r === "string" ? r : [r.model.name, r.config?.name, r.tokenizer?.name];

  test("a self-contained .smoe alone, or with its config and tokenizer", () => {
    expect(names(pickModelFiles([f("qwen.smoe")]))).toEqual(["qwen.smoe", undefined, undefined]);
    expect(names(pickModelFiles([f("tokenizer.qbp"), f("model.smoe"), f("config.ini")])))
      .toEqual(["model.smoe", "config.ini", "tokenizer.qbp"]);
  });

  test("a converter's folder: model.smoe wins over the Q5 copy, and the rest is ignored", () => {
    const folder = ["LICENSE-Qwen.txt", "config.ini", "model-q5.smoe", "model.smoe", "provenance.json", "tokenizer.qbp"];
    expect(names(pickModelFiles(folder.map(f)))).toEqual(["model.smoe", "config.ini", "tokenizer.qbp"]);
  });

  test("no .smoe, or two that are not model.smoe, say what to pick", () => {
    expect(pickModelFiles([f("config.ini")])).toContain("Escolha um arquivo .smoe");
    expect(pickModelFiles([f("a.smoe"), f("b.SMOE")])).toContain("mais de um .smoe");
    expect(pickModelFiles([f("model.smoe"), f("a.ini"), f("b.ini")])).toContain("mais de um .ini");
  });
});

const sha256 = (b: Uint8Array) => createHash("sha256").update(b).digest("hex");

describe("incremental SHA-256", () => {
  test("matches node:crypto at block edges and for any chunking", () => {
    for (const n of [0, 1, 55, 56, 63, 64, 65, 119, 120, 128, 1000]) {
      const b = Uint8Array.from({ length: n }, (_, i) => (i * 31 + 7) & 255);
      expect(new Sha256().update(b).hex()).toBe(sha256(b));
    }
    const big = Uint8Array.from({ length: 3 << 20 }, (_, i) => (i * 2654435761) >>> 24);
    const h = new Sha256();
    let seed = 1;
    for (let i = 0; i < big.length;) {
      seed = (seed * 1103515245 + 12345) >>> 0;
      const step = 1 + (seed % 70000);
      h.update(big.subarray(i, i + step));
      i += step;
    }
    expect(h.hex()).toBe(sha256(big));
    expect(new Sha256().update(new TextEncoder().encode("abc")).hex())
      .toBe("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  });
});

describe("model source and cache", () => {
  const bytes = Uint8Array.from({ length: 20 }, (_, i) => i);
  const model = { name: "teste", file: "m.smoe", bytes: 20, sha256: sha256(bytes), url: "https://exemplo.test/m.smoe" };
  /* Same size, one byte changed: only the digest tells them apart. */
  const altered = Uint8Array.from(bytes, (b, i) => (i === 7 ? b ^ 1 : b));

  /* An in-memory Cache API. */
  function fakeCache() {
    const store = new Map<string, { body: Uint8Array; headers: Headers }>();
    const cache: ModelCache = {
      match: async (key) => {
        const hit = store.get(key);
        return hit ? new Response(hit.body, { headers: hit.headers }) : undefined;
      },
      put: async (key, response) => {
        store.set(key, { body: new Uint8Array(await response.arrayBuffer()), headers: response.headers });
      },
      delete: async (key) => store.delete(key),
    };
    return { cache, store };
  }

  const serve = (body: Uint8Array, length?: number, status = 200): Fetch => async () => {
    const headers = new Headers();
    if (length !== undefined) headers.set("content-length", String(length));
    return new Response(status === 200 ? body : null, { status, headers });
  };
  const failFetch: Fetch = async () => {
    throw new Error("fetch must not run");
  };
  const readAll = async (s: ReadableStream<Uint8Array>) => new Uint8Array(await new Response(s).arrayBuffer());

  test("a download is not cached by openSource; remember() keeps it and the next open reads the cache", async () => {
    const { cache, store } = fakeCache();
    const first = await openSource(model, cache, serve(bytes, 20));
    expect(first.cached).toBe(false);
    expect(await readAll(first.stream)).toEqual(bytes);
    expect(store.size).toBe(0);
    let reads = 0;
    await remember(model, cache, (offset, length) => {
      ++reads;
      return bytes.slice(offset, offset + length);
    });
    expect(reads).toBeGreaterThan(0);
    expect(store.has(cacheKey(model))).toBe(true);
    const second = await openSource(model, cache, failFetch);
    expect(second).toMatchObject({ cached: true, size: 20 });
    expect(await readAll(second.stream)).toEqual(bytes);
  });

  test("a cached copy of the wrong size is dropped and downloaded again", async () => {
    const { cache, store } = fakeCache();
    store.set(cacheKey(model), { body: bytes.slice(0, 5), headers: new Headers({ "content-length": "5" }) });
    const source = await openSource(model, cache, serve(bytes, 20));
    expect(source.cached).toBe(false);
    expect(store.size).toBe(0);
  });

  test("a server announcing another size is refused; no Content-Length falls back to the expected size", async () => {
    const { cache } = fakeCache();
    await expect(openSource(model, cache, serve(bytes, 19))).rejects.toThrow(SourceError);
    await expect(openSource(model, cache, serve(bytes, 20, 404))).rejects.toThrow("HTTP 404");
    expect((await openSource(model, cache, serve(bytes))).size).toBe(20);
  });

  test("a cached copy keeps the file's identity, so the next open does not work it out again", async () => {
    const { cache } = fakeCache();
    const id = Uint8Array.from({ length: 32 }, (_, i) => 255 - i);
    await remember(model, cache, (offset, length) => bytes.slice(offset, offset + length), id);
    const source = await openSource(model, cache, failFetch);
    expect(source.identity).toEqual(id);
    expect(await readAll(source.stream)).toEqual(bytes);
    await remember(model, cache, (offset, length) => bytes.slice(offset, offset + length));
    expect((await openSource(model, cache, failFetch)).identity).toBeUndefined();
  });

  test("a published system prompt is fetched by key; none is asked for without a base, and a 404 is none", async () => {
    const kv = Uint8Array.from([9, 8, 7]);
    const asked: string[] = [];
    const host: Fetch = async (url) => {
      asked.push(url);
      return url.endsWith("/k1") ? new Response(kv) : new Response("no", { status: 404 });
    };
    const published = { ...model, prompts: "https://exemplo.test/prompts/" };
    expect(await hostedPrompt(published, "k1", host)).toEqual(kv);
    expect(await hostedPrompt(published, "k2", host)).toBeUndefined();
    expect(await hostedPrompt(model, "k1", host)).toBeUndefined();
    expect(await hostedPrompt(published, "", host)).toBeUndefined();
    expect(asked).toEqual(["https://exemplo.test/prompts/k1", "https://exemplo.test/prompts/k2"]);
  });

  test("a processed system prompt is kept under the engine's key, and nothing is kept without a key", async () => {
    const { cache, store } = fakeCache();
    const kv = Uint8Array.from([5, 4, 3, 2, 1]);
    expect(await keptPrompt(cache, "k1")).toBeUndefined();
    await keepPrompt(cache, "k1", kv);
    expect([...store.keys()]).toEqual([promptKey("k1")]);
    expect(await keptPrompt(cache, "k1")).toEqual(kv);
    expect(await keptPrompt(cache, "k2")).toBeUndefined();
    await keepPrompt(cache, "", kv);
    await keepPrompt(cache, "k3", undefined);
    expect(store.size).toBe(1);
    expect(await keptPrompt(undefined, "k1")).toBeUndefined();
  });

  test("a file's identity is the SHA-256 of its 8 MiB blocks' SHA-256s, whatever the piece sizes", async () => {
    const data = Uint8Array.from({ length: 2 * ID_BLOCK + 12345 }, (_, i) => (i * 2654435761) >>> 24);
    const sha = (b: Uint8Array) => new Uint8Array(createHash("sha256").update(b).digest());
    const blocks = [0, ID_BLOCK, 2 * ID_BLOCK].map((at) => sha(data.subarray(at, at + ID_BLOCK)));
    const expected = sha(Uint8Array.from(blocks.flatMap((b) => [...b])));
    const id = new CheckpointId();
    for (let at = 0, step = 1; at < data.length; at += step, step = step * 7 % 3000001 + 1)
      id.add(data.subarray(at, at + step));
    expect(await id.digest()).toEqual(expected);
    expect(await new CheckpointId().digest()).toEqual(sha(new Uint8Array(0)));
  });

  test("forget() drops a cached copy, and a new SHA-256 is a new cache entry", async () => {
    const { cache, store } = fakeCache();
    await remember(model, cache, (offset, length) => bytes.slice(offset, offset + length));
    expect(cacheKey({ ...model, sha256: sha256(altered) })).not.toBe(cacheKey(model));
    await forget(model, cache);
    expect(store.size).toBe(0);
  });

  /* Collects what loadCatalogued writes, as the module's memory would. */
  function sink() {
    const memory: { bytes?: Uint8Array } = {};
    const fill = (size: number) => {
      memory.bytes = new Uint8Array(size);
      return (offset: number, chunk: Uint8Array) => memory.bytes!.set(chunk, offset);
    };
    return { memory, fill };
  }
  const quiet = () => {};

  test("policy: an entry with a url and no valid SHA-256 is neither downloaded nor read from the cache", async () => {
    const { cache, store } = fakeCache();
    for (const digest of ["", "abc", model.sha256.toUpperCase(), `${model.sha256}0`]) {
      const entry = { ...model, sha256: digest };
      expect(canDownload(entry)).toBe(false);
      expect(() => expectedDigest(entry)).toThrow(/não traz o SHA-256/);
      store.set(cacheKey(entry), { body: bytes, headers: new Headers({ "content-length": "20" }) });
      await expect(openSource(entry, cache, failFetch)).rejects.toThrow(SourceError);
      await expect(loadCatalogued(entry, cache, failFetch, sink().fill, quiet)).rejects.toThrow(/não traz o SHA-256/);
    }
    expect(canDownload(model)).toBe(true);
    expect(canDownload({ ...model, url: "" })).toBe(false);
  });

  test("copyModel hashes while copying: the right bytes pass, a same-size altered file is refused", async () => {
    const stream = (b: Uint8Array) => new Response(b).body!;
    const got = new Uint8Array(20);
    await copyModel(stream(bytes), 20, (o, c) => got.set(c, o), quiet, model.sha256);
    expect(got).toEqual(bytes);
    await expect(copyModel(stream(altered), 20, () => {}, quiet, model.sha256)).rejects.toThrow(DigestError);
    await expect(copyModel(stream(bytes.slice(0, 19)), 20, () => {}, quiet, model.sha256)).rejects.toThrow("incompleto");
    await expect(copyModel(stream(bytes), 19, () => {}, quiet, model.sha256)).rejects.toThrow("maior");
    /* No digest (a picked file): copied as is. */
    await copyModel(stream(altered), 20, () => {}, quiet);
  });

  test("a download is verified before it can be opened or cached; a same-size altered download is refused", async () => {
    const { cache, store } = fakeCache();
    const ok = sink();
    const phases: string[] = [];
    expect(await loadCatalogued(model, cache, serve(bytes, 20), ok.fill, (p) => phases.push(p)))
      .toEqual({ size: 20, cached: false });
    expect(ok.memory.bytes).toEqual(bytes);
    expect(phases).toContain("download");
    await expect(loadCatalogued(model, cache, serve(altered, 20), sink().fill, quiet)).rejects.toThrow(DigestError);
    expect(store.size).toBe(0); /* nothing was cached by the load itself */
  });

  test("a cached copy is verified; an altered one of the same size is deleted and downloaded again", async () => {
    const { cache, store } = fakeCache();
    await remember(model, cache, (offset, length) => bytes.slice(offset, offset + length));
    const hit = sink();
    expect(await loadCatalogued(model, cache, failFetch, hit.fill, quiet)).toEqual({ size: 20, cached: true });
    expect(hit.memory.bytes).toEqual(bytes);
    store.set(cacheKey(model), { body: altered, headers: new Headers({ "content-length": "20" }) });
    await expect(loadCatalogued(model, cache, failFetch, sink().fill, quiet)).rejects.toThrow(DigestError);
    expect(store.has(cacheKey(model))).toBe(false);
    const again = sink();
    expect(await loadCatalogued(model, cache, serve(bytes, 20), again.fill, quiet)).toEqual({ size: 20, cached: false });
    expect(again.memory.bytes).toEqual(bytes);
  });

  test("the manifest's entries follow the policy: a url always comes with a SHA-256", async () => {
    const entries = (await Bun.file(join(ROOT, "web", "models.json")).json()) as { url: string; sha256: string }[];
    for (const e of entries) {
      expect(e.sha256 === "" || /^[0-9a-f]{64}$/.test(e.sha256)).toBe(true);
      if (e.url) expect(/^[0-9a-f]{64}$/.test(e.sha256)).toBe(true);
    }
  });
});

describe.skipIf(!built)("browser build", () => {
  test("the module's memory import accepts the host's shared memory", async () => {
    const module = new WebAssembly.Module(await Bun.file(WEB_WASM).arrayBuffer());
    const memories = WebAssembly.Module.imports(module).filter((i) => i.kind === "memory");
    expect(memories.map(({ module, name }) => ({ module, name }))).toEqual([{ module: "env", name: "memory" }]);
    /* Instantiation is the check: a memory the import does not accept is a LinkError. (The
     * type reflection proposal's `type` field is exposed by some engines only, so it is not compared.) */
    const link = (memory: WebAssembly.Memory) => new WebAssembly.Instance(module, {
      env: { memory },
      wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }),
      smolmoe: new Proxy({}, { get: () => () => 0 }),
    });
    expect(() => link(new WebAssembly.Memory({ initial: INITIAL_PAGES, maximum: MAXIMUM_PAGES, shared: true }))).not.toThrow();
    expect(() => link(new WebAssembly.Memory({ initial: INITIAL_PAGES, maximum: MAXIMUM_PAGES }))).toThrow(WebAssembly.LinkError);
    expect(() => link(new WebAssembly.Memory({ initial: INITIAL_PAGES, maximum: MAXIMUM_PAGES + 1, shared: true })))
      .toThrow(WebAssembly.LinkError);
    const reflected = (WebAssembly.Module.imports(module).find((i) => i.kind === "memory") as { type?: { shared: boolean; maximum: number } }).type;
    if (reflected) {
      expect(reflected.shared).toBe(true);
      expect(reflected.maximum).toBe(MAXIMUM_PAGES);
    }
  });

  test("the page's host answers wasi-libc's preopen probe with EBADF (no directories)", async () => {
    const module = new WebAssembly.Module(await Bun.file(WEB_WASM).arrayBuffer());
    const pool = new URL("../web/pool-worker.ts", import.meta.url);
    /* _initialize runs inside create(): with ENOSYS here it exited 71. */
    const engine = await WasmEngine.create(module, 1, () => new Worker(pool) as unknown as PoolWorker);
    engine.dispose();
  });

  const pool = new URL("../web/pool-worker.ts", import.meta.url);
  const QUESTION = "Quanto é 15% de 230?";
  const WHEN = new Date(2026, 10, 6, 10, 30);
  /* Shared by the tests below: the bundled model, its prompt key and processed copy, the native reply. */
  const single = join(work.path, "qwen.smoe");
  let kept: { key: string; kv: Uint8Array } | undefined;
  let nativeReply: string | undefined;

  /* The model at `path` in a new engine, as the page's worker loads it, with the file's identity. */
  async function engineWith(path: string): Promise<{ engine: WasmEngine; ptr: number; size: number; id: Uint8Array }> {
    const module = new WebAssembly.Module(await Bun.file(WEB_WASM).arrayBuffer());
    const engine = await WasmEngine.create(module, 4, () => new Worker(pool) as unknown as PoolWorker);
    const file = Bun.file(path);
    const ptr = engine.allocate(file.size);
    const id = new CheckpointId();
    let offset = 0;
    for await (const chunk of file.stream()) {
      engine.fill(ptr, offset, chunk);
      id.add(chunk);
      offset += chunk.length;
    }
    return { engine, ptr, size: file.size, id: await id.digest() };
  }

  function ask(engine: WasmEngine): { reply: string; notices: string[] } {
    let reply = "";
    const notices: string[] = [];
    expect(engine.send(QUESTION, { text: (s) => { reply += s; }, notice: (l) => notices.push(l) }, WHEN)).toBe(true);
    return { reply, notices };
  }

  test.skipIf(!qwen)("Qwen tool chat through the page's host: the same reply as the native chat", async () => {
    expect(run([...modelArgs(qwen!), "--out", single], BUNDLE_BINARY).code).toBe(0);
    const { engine, ptr, size } = await engineWith(single);
    try {
      expect(engine.maxModelBytes).toBe(MAX_MODEL_BYTES);
      expect(() => engine.allocate(MAX_MODEL_BYTES + 1)).toThrow(EngineError);
      engine.load(ptr, size, 2048);
      const key = engine.kvKey();
      expect(key).toMatch(/^[0-9a-f]{64}$/);
      const steps: [number, number][] = [];
      expect(engine.start(undefined, (done, total) => steps.push([done, total]))).toBe(false);
      expect(engine.backend()).toBe("simd128");
      expect(engine.stats().threads).toBe(4);
      /* Progress from 0 up to every token of the system prompt, never backwards. */
      const total = engine.stats().promptTokens;
      expect(total).toBeGreaterThan(32);
      expect(steps[0]).toEqual([0, total]);
      expect(steps.at(-1)).toEqual([total, total]);
      expect(steps.every(([done, t], i) => t === total && (i === 0 || done > steps[i - 1]![0]))).toBe(true);
      const kv = engine.exportKv();
      expect(kv?.length).toBeGreaterThan(total);
      kept = { key, kv: kv! };

      const { reply, notices } = ask(engine);
      expect(notices.some((l) => l.startsWith("[ferramenta] calcular"))).toBe(true);
      /* The page has no command book. */
      const native = runWithInput([...modelArgs(qwen!), "-i", "--now", "2026-11-06T10:30", "--tokens", 512, "--context", 2048,
        "--no-book"], `${QUESTION}\n/sair\n`, BINARY);
      nativeReply = native.stdout.toString();
      expect(reply).toBe(nativeReply);
    } finally {
      engine.dispose();
    }
  }, SLOW);

  test.skipIf(!qwen)("a kept system prompt opens without the prefill and answers the same; a damaged one is refused", async () => {
    expect(kept && nativeReply).toBeTruthy();
    const damaged = kept!.kv.slice();
    const at = damaged.length - 40; /* in the last layer's values, before the digest */
    damaged[at] = damaged[at]! ^ 1;
    const first = await engineWith(single);
    try {
      /* The identity worked out on the way in gives the key the engine got by reading the whole file. */
      first.engine.load(first.ptr, first.size, 2048, {}, first.id);
      expect(first.engine.kvKey()).toBe(kept!.key);
      let reports = 0;
      expect(first.engine.start(kept!.kv, () => ++reports)).toBe(true);
      expect(reports).toBe(0);
      expect(first.engine.stats().prefillSeconds).toBe(0);
      expect(first.engine.traits()).toEqual({ tools: true, thinks: false });
      expect(ask(first.engine).reply).toBe(nativeReply!);
      /* A recipe answers without the model, and says so before its command: the page must not take a
       * reasoning model's recipe reply for thoughts waiting for </think>. */
      const events: string[] = [];
      const generated = first.engine.stats().generated;
      expect(first.engine.send("Como consultar a memória livre e usada do Windows usando PowerShell em gigabytes?",
        { text: (s) => events.push(`text:${s}`), notice: (l) => events.push(`notice:${l}`) }, WHEN)).toBe(true);
      expect(events[0]).toBe("notice:[receita] a memória RAM total e livre");
      expect(events[1]).toStartWith("text:```powershell\nGet-CimInstance Win32_OperatingSystem");
      expect(first.engine.stats().generated).toBe(generated);
      /* The page's Parar: a flag set from another thread ends the reply before its next token. */
      first.engine.stopFlag = new Int32Array(new SharedArrayBuffer(4));
      Atomics.store(first.engine.stopFlag, 0, 1);
      const before = first.engine.stats().generated;
      let stopped = "";
      expect(first.engine.send("Escreva um poema longo sobre o mar.", { text: (s) => { stopped += s; }, notice: () => {} }, WHEN))
        .toBe(true);
      expect(stopped.trim()).toBe(""); /* only the reply's closing line break */
      expect(first.engine.stats().generated).toBe(before);
    } finally {
      first.engine.dispose();
    }
    const second = await engineWith(single);
    try {
      second.engine.load(second.ptr, second.size, 2048, {}, second.id);
      expect(second.engine.start(damaged)).toBe(false);
      expect(second.engine.exportKv()).toEqual(kept!.kv);
    } finally {
      second.engine.dispose();
    }
  }, SLOW);

  test.skipIf(!qwen)("a converted model opens with its config and tokenizer given apart, and says when they are missing", async () => {
    const parts = { config: await Bun.file(qwen!.config).bytes(), tokenizer: await Bun.file(qwen!.tokenizer).bytes() };
    const apart = await engineWith(qwen!.model);
    try {
      apart.engine.load(apart.ptr, apart.size, 2048, parts);
      expect(apart.engine.kvKey()).toMatch(/^[0-9a-f]{64}$/);
    } finally {
      apart.engine.dispose();
    }
    const alone = await engineWith(qwen!.model);
    try {
      expect(() => alone.engine.load(alone.ptr, alone.size, 2048)).toThrow("config.ini");
    } finally {
      alone.engine.dispose();
    }
  }, SLOW);
});
