/* The page's engine worker: owns the WebAssembly engine, so the page never
 * blocks. Streams a model straight into the module's memory (from the
 * browser's cache, a download, or a file the user picked), opens it, keeps a
 * downloaded model in the cache once it opened, then answers messages.
 * Protocol: web/protocol.ts; model sources: web/model-source.ts. */
import { CACHE_NAME, copyModel, forget, loadCatalogued, type ModelCache, remember } from "./model-source";
import type { FromWorker, LoadPhase, ToWorker } from "./protocol";
import { type PoolWorker, WasmEngine } from "./wasm-host";

let engine: WasmEngine | undefined;

function post(message: FromWorker): void {
  postMessage(message);
}

/* Copies a picked file of `size` bytes into the module's memory, reporting progress. */
async function load(stream: ReadableStream<Uint8Array>, size: number, phase: LoadPhase): Promise<number> {
  const ptr = engine!.allocate(size);
  await copyModel(stream, size, (offset, chunk) => engine!.fill(ptr, offset, chunk),
    (loaded) => post({ type: "progress", phase, loaded, total: size }));
  return ptr;
}

async function open(message: Extract<ToWorker, { type: "open" }>): Promise<void> {
  const module = await WebAssembly.compileStreaming(fetch(new URL("./smolmoe.wasm", import.meta.url)));
  engine = await WasmEngine.create(module, message.threads,
    () => new Worker(new URL("./pool-worker.js", import.meta.url), { type: "module" }) as unknown as PoolWorker);
  const cache: ModelCache | undefined = message.model && "caches" in self ? await caches.open(CACHE_NAME) : undefined;
  let ptr = 0;
  let size: number;
  let cached = false;
  if (message.file) {
    /* A file the user picked: not compared with the manifest (web/model-source.ts, digest policy). */
    size = message.file.size;
    ptr = await load(message.file.stream(), size, "file");
  } else {
    /* Hashed while copied; compared with the manifest before open() and remember(). */
    ({ size, cached } = await loadCatalogued(message.model!, cache, (url) => fetch(url), (bytes) => {
      ptr = engine!.allocate(bytes);
      return (offset, chunk) => engine!.fill(ptr, offset, chunk);
    }, (phase, loaded, total) => post({ type: "progress", phase, loaded, total })));
  }
  post({ type: "progress", phase: "prepare", loaded: size, total: size });
  try {
    engine.open(ptr, size, message.context);
  } catch (error) {
    if (cached) await forget(message.model!, cache); /* a cached copy the engine refuses is not kept */
    throw error;
  }
  const stats = engine.stats();
  post({ type: "ready", backend: engine.backend(), threads: stats.threads, context: stats.context, stats });
  if (cache && !cached) {
    /* Out of quota or storage off: the model just downloads again next time. */
    await remember(message.model!, cache, (offset, length) => engine!.read(ptr + offset, length)).catch(() => undefined);
  }
}

function send(text: string): void {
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
