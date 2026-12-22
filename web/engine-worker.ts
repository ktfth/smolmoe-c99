/* The page's engine worker: owns the WebAssembly engine, so the page never
 * blocks. Streams a model straight into the module's memory (from the
 * browser's cache, a download, or files the user picked), opens it, processes
 * the system prompt once per model (later opens load the copy kept in the
 * browser), keeps a downloaded model in the cache once it opened, then answers
 * messages. Protocol: web/protocol.ts; model sources: web/model-source.ts. */
import { CheckpointId } from "./checkpoint-id";
import { CACHE_NAME, copyModel, forget, hostedPrompt, keepPrompt, keptPrompt, loadCatalogued, type ModelCache,
  PROMPT_CACHE_NAME, remember } from "./model-source";
import type { FromWorker, LoadPhase, ToWorker } from "./protocol";
import { type ModelParts, type PoolWorker, WasmEngine } from "./wasm-host";

let engine: WasmEngine | undefined;

function post(message: FromWorker): void {
  postMessage(message);
}

/* Copies picked files of `size` bytes into the module's memory, reporting progress
 * and adding them to the file's identity. */
async function load(stream: ReadableStream<Uint8Array>, size: number, phase: LoadPhase, id: CheckpointId): Promise<number> {
  const ptr = engine!.allocate(size);
  await copyModel(stream, size, (offset, chunk) => {
    engine!.fill(ptr, offset, chunk);
    id.add(chunk);
  }, (loaded) => post({ type: "progress", phase, loaded, total: size }));
  return ptr;
}

async function bytesOf(file: File | undefined): Promise<Uint8Array | undefined> {
  return file ? new Uint8Array(await file.arrayBuffer()) : undefined;
}

/* A cache, or none when storage is off (private mode, no quota). */
async function openCache(name: string): Promise<ModelCache | undefined> {
  return "caches" in self ? await caches.open(name).catch(() => undefined) : undefined;
}

async function open(message: Extract<ToWorker, { type: "open" }>): Promise<void> {
  const t0 = performance.now();
  const module = await WebAssembly.compileStreaming(fetch(new URL("./smolmoe.wasm", import.meta.url)));
  engine = await WasmEngine.create(module, message.threads,
    () => new Worker(new URL("./pool-worker.js", import.meta.url), { type: "module" }) as unknown as PoolWorker);
  const cache = message.model ? await openCache(CACHE_NAME) : undefined;
  const prompts = await openCache(PROMPT_CACHE_NAME);
  let ptr = 0;
  let size: number;
  let cached = false;
  let parts: ModelParts = {};
  let identity: Uint8Array | undefined;
  const id = new CheckpointId();
  if (message.files) {
    /* Files the user picked: not compared with the manifest (web/model-source.ts, digest policy). */
    size = message.files.model.size;
    ptr = await load(message.files.model.stream(), size, "file", id);
    parts = { config: await bytesOf(message.files.config), tokenizer: await bytesOf(message.files.tokenizer) };
    identity = await id.digest();
  } else {
    /* Hashed while copied; compared with the manifest before open() and remember(). */
    const loaded = await loadCatalogued(message.model!, cache, (url) => fetch(url), (bytes, known) => {
      ptr = engine!.allocate(bytes);
      return (offset, chunk) => {
        engine!.fill(ptr, offset, chunk);
        if (!known) id.add(chunk);
      };
    }, (phase, done, total) => post({ type: "progress", phase, loaded: done, total }));
    ({ size, cached } = loaded);
    identity = loaded.identity ?? await id.digest();
  }
  post({ type: "progress", phase: "check", loaded: 0, total: 0 });
  let key: string;
  let reused: boolean;
  let published: Uint8Array | undefined;
  try {
    engine.load(ptr, size, message.context, parts, identity);
    key = engine.kvKey();
    let kept = await keptPrompt(prompts, key).catch(() => undefined);
    if (!kept) kept = published = await hostedPrompt(message.model, key, (url) => fetch(url)).catch(() => undefined);
    post({ type: "progress", phase: "prepare", loaded: 0, total: 0 });
    reused = engine.start(kept, (done, total) => post({ type: "progress", phase: "prepare", loaded: done, total }));
  } catch (error) {
    if (cached) await forget(message.model!, cache); /* a cached copy the engine refuses is not kept */
    throw error;
  }
  /* What the browser keeps: the published copy the engine took, or the one it just made. */
  const fresh = reused ? published : engine.exportKv();
  const stats = engine.stats();
  const stop = new SharedArrayBuffer(4);
  engine.stopFlag = new Int32Array(stop);
  post({ type: "ready", backend: engine.backend(), threads: stats.threads, context: stats.context, stats, reused,
    seconds: (performance.now() - t0) / 1000, stop, ...engine.traits() });
  /* Out of quota or storage off: the prompt is processed again, the model downloads again. */
  await keepPrompt(prompts, key, fresh).catch(() => undefined);
  if (cache && !cached) {
    await remember(message.model!, cache, (offset, length) => engine!.read(ptr + offset, length), identity)
      .catch(() => undefined);
  }
}

function send(text: string): void {
  if (engine!.stopFlag) Atomics.store(engine!.stopFlag, 0, 0);
  const ok = engine!.send(text, {
    text: (chunk) => post({ type: "text", chunk }),
    notice: (line) => post({ type: "notice", line }),
  });
  post({ type: "done", ok, stats: engine!.stats() });
}

self.onmessage = async (event: MessageEvent<ToWorker>) => {
  const message = event.data;
  try {
    if (message.type === "open") await open(message);
    else if (message.type === "send") send(message.text);
    else if (message.type === "reset") engine?.reset();
  } catch (error) {
    engine?.dispose();
    post({ type: "error", message: error instanceof Error ? error.message : String(error), fatal: true });
  }
};
