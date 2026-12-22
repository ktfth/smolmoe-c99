/* Host of the browser build (build/web/smolmoe.wasm, from src/web.c): shared
 * memory, the pool's worker instances, the few WASI calls the module makes,
 * and the engine's text and notices. Runs in the page's engine worker, and
 * under bun in the tests, unchanged. */

/* Memory pages: at least the module's declared minimum, and at most its
 * declared maximum (Makefile: WEB_MAX_MEMORY, 4 GiB - 64 KiB). A browser that
 * cannot reserve that much gets the old 2 GiB. */
export const INITIAL_PAGES = 1024;
export const MAXIMUM_PAGES = 65535;
export const FALLBACK_PAGES = 32767;
/* src/threadpool.c: WASM_WORKERS. */
export const MAX_WORKERS = 15;
/* Room kept for the KV cache, the activations and the tokenizer besides the
 * model (a 1.5B model with 2048 tokens of context uses about 300 MB). */
const ENGINE_BYTES = 512 * 1048576;
/* The largest model a memory of `pages` holds: 3.5 GiB in 4 GiB (a 1.5B model
 * in Q8 is 1.9 GB; Phi-4-mini, 4.3 GB, does not fit), 1.5 GiB in 2 GiB. */
export function maxModelBytes(pages: number): number {
  return pages * 65536 - ENGINE_BYTES;
}
export const MAX_MODEL_BYTES = maxModelBytes(MAXIMUM_PAGES);

const ENOSYS = 52;
const EBADF = 8;
const FILETYPE_CHARACTER_DEVICE = 2;

export interface EngineEvents {
  text(chunk: string): void;
  notice(line: string): void;
}

export interface EngineStats {
  readonly generated: number;
  readonly decodeSeconds: number;
  readonly promptTokens: number;
  readonly prefillSeconds: number;
  readonly threads: number;
  readonly context: number;
}

/* A worker able to run one pool slot (web/pool-worker.ts). */
export interface PoolWorker {
  postMessage(message: unknown): void;
  terminate(): void;
  addEventListener(type: "message" | "error", listener: (event: { data?: unknown; message?: string }) => void): void;
}

/* The config and tokenizer opened next to a .smoe that does not embed them. */
export interface ModelParts {
  readonly config?: Uint8Array;
  readonly tokenizer?: Uint8Array;
}

interface Exports {
  readonly _initialize: () => void;
  readonly sm_alloc: (size: number) => number;
  readonly sm_free: (ptr: number) => void;
  readonly sm_open: (data: number, size: number, config: number, configLen: number, tokenizer: number,
    tokenizerLen: number, identity: number, context: number, threads: number) => number;
  readonly sm_kv_key: () => number;
  readonly sm_start: (kv: number, len: number) => number;
  readonly sm_kv_size: () => number;
  readonly sm_kv_export: (out: number, cap: number) => number;
  readonly sm_message: () => number;
  readonly sm_message_cap: () => number;
  readonly sm_set_os?: (os: number) => void;
  readonly sm_send: (len: number, year: number, month: number, day: number, hour: number, minute: number) => number;
  readonly sm_reset: () => void;
  readonly sm_stats: () => number;
  readonly sm_backend: () => number;
  readonly sm_traits: () => number;
}

/* The module stopped (die() in C): its message, from stderr. */
export class EngineError extends Error {}

class Exit {
  constructor(readonly code: number) {}
}

/* Starts one pool worker on the shared memory and waits until it is in. */
function startWorker(spawn: () => PoolWorker, module: WebAssembly.Module, memory: WebAssembly.Memory,
  slot: number): Promise<PoolWorker> {
  return new Promise((ready, fail) => {
    const worker = spawn();
    worker.addEventListener("message", () => ready(worker));
    worker.addEventListener("error", (event) => fail(new EngineError(`worker ${slot}: ${event.message ?? "erro"}`)));
    worker.postMessage({ module, memory, slot });
  });
}

/* Shared memory of up to 4 GiB, or 2 GiB where the browser cannot reserve that. */
function sharedMemory(): { memory: WebAssembly.Memory; pages: number } {
  try {
    return { memory: new WebAssembly.Memory({ initial: INITIAL_PAGES, maximum: MAXIMUM_PAGES, shared: true }), pages: MAXIMUM_PAGES };
  } catch (error) {
    if (!(error instanceof RangeError)) throw error;
    return { memory: new WebAssembly.Memory({ initial: INITIAL_PAGES, maximum: FALLBACK_PAGES, shared: true }), pages: FALLBACK_PAGES };
  }
}

/* Addresses come back from the module as signed 32-bit numbers; above 2 GiB
 * they read as negative. */
const u32 = (value: number): number => value >>> 0;

export class WasmEngine {
  private readonly decoder = new TextDecoder();
  private readonly streamDecoder = new TextDecoder(); /* reply bytes can split a character */
  private stderr = "";
  private events: EngineEvents | undefined;
  private onProgress: ((done: number, total: number) => void) | undefined;
  /* Element 0 nonzero: stop the reply being written (set from another thread, Atomics). */
  stopFlag: Int32Array | undefined;
  /* The largest model this engine's memory holds. */
  readonly maxModelBytes: number;

  private constructor(
    private readonly memory: WebAssembly.Memory,
    private readonly exports: Exports,
    private readonly workers: readonly PoolWorker[],
    pages: number,
  ) {
    this.maxModelBytes = maxModelBytes(pages);
  }

  /* Instantiates the module with `threads - 1` pool workers (capped). */
  static async create(module: WebAssembly.Module, threads: number, spawn: () => PoolWorker): Promise<WasmEngine> {
    const { memory, pages } = sharedMemory();
    const count = Math.max(0, Math.min(threads - 1, MAX_WORKERS));
    const workers = await Promise.all(Array.from({ length: count }, (_, slot) => startWorker(spawn, module, memory, slot)));
    let engine: WasmEngine | undefined;
    const instance = new WebAssembly.Instance(module, {
      env: { memory },
      wasi_snapshot_preview1: new Proxy(
        {
          fd_write: (fd: number, iovs: number, count: number, written: number) => engine!.fdWrite(fd, iovs, count, written),
          fd_fdstat_get: (fd: number, out: number) => engine!.fdstat(fd, out),
          clock_time_get: (id: number, _precision: bigint, out: number) => engine!.clock(id, out),
          proc_exit: (code: number) => {
            throw new Exit(code);
          },
          fd_read: () => EBADF,
          fd_seek: () => EBADF,
          fd_close: () => EBADF,
          /* No preopened directories: wasi-libc's startup asks fd 3, 4, ... until EBADF
           * and aborts _initialize (exit 71) on any other answer, ENOSYS included. */
          fd_prestat_get: () => EBADF,
          fd_prestat_dir_name: () => EBADF,
          environ_sizes_get: (countPtr: number, bufPtr: number) => {
            const view = new DataView(memory.buffer);
            view.setUint32(countPtr, 0, true);
            view.setUint32(bufPtr, 0, true);
            return 0;
          },
          environ_get: () => 0,
        } as Record<string, (...args: never[]) => number>,
        { get: (target, name: string) => target[name] ?? (() => ENOSYS) },
      ),
      smolmoe: {
        workers: () => workers.length,
        text: (ptr: number, len: number) => engine!.text(u32(ptr), len),
        reply_end: () => engine!.replyEnd(),
        notice: (ptr: number) => engine!.notice(u32(ptr)),
        progress: (done: number, total: number) => engine!.onProgress?.(u32(done), u32(total)),
        stop: () => (engine!.stopFlag ? Atomics.load(engine!.stopFlag, 0) : 0),
      },
    });
    engine = new WasmEngine(memory, instance.exports as unknown as Exports, workers, pages);
    engine.call(() => engine!.exports._initialize());
    if (engine.exports.sm_set_os) {
      const ua = typeof navigator !== "undefined" ? navigator.userAgent : "";
      const os = /Windows/i.test(ua) ? 0 : /Mac OS|Macintosh/i.test(ua) ? 1 : /Linux/i.test(ua) ? 2 : 0;
      engine.exports.sm_set_os(os);
    }
    return engine;
  }

  /* Room for the model; fill it before load(). */
  allocate(size: number): number {
    if (!Number.isInteger(size) || size <= 0 || size > this.maxModelBytes)
      throw new EngineError(`um modelo de ${Math.round(size / 1e6)} MB não cabe no navegador (máximo: ${Math.round(this.maxModelBytes / 1e6)} MB)`);
    const ptr = u32(this.call(() => this.exports.sm_alloc(size)));
    if (!ptr) throw new EngineError(`sem memória para ${Math.round(size / 1048576)} MB`);
    return ptr;
  }

  /* Copies a piece of the model to ptr + offset (memory.buffer changes as memory grows). */
  fill(ptr: number, offset: number, chunk: Uint8Array): void {
    new Uint8Array(this.memory.buffer).set(chunk, ptr + offset);
  }

  /* Opens the model written at data[0..size), with the config and tokenizer
   * given apart when it does not embed them, and the file's identity when it
   * was worked out while reading it (web/checkpoint-id.ts). The system prompt
   * waits for start(). */
  load(data: number, size: number, context: number, parts: ModelParts = {}, identity?: Uint8Array): void {
    const config = this.place(parts.config);
    const tokenizer = this.place(parts.tokenizer);
    const id = identity?.length === 32 ? this.place(identity) : 0;
    const opened = this.call(() => this.exports.sm_open(data, size, config, parts.config?.length ?? 0, tokenizer,
      parts.tokenizer?.length ?? 0, id, context, this.workers.length + 1));
    if (id) this.exports.sm_free(id); /* sm_open keeps a copy */
    if (!opened) throw new EngineError("um modelo já está aberto");
  }

  /* The key of the processed system prompt for this model, prompt and build
   * (64 hex digits), or "" when there is none. Without the identity, reads
   * the whole model once. */
  kvKey(): string {
    return this.cString(u32(this.call(() => this.exports.sm_kv_key())));
  }

  /* Processes the system prompt, reporting done/total tokens, or loads `kept`
   * (from exportKv, filed under kvKey) when it matches. Returns true when the
   * kept copy was used. */
  start(kept?: Uint8Array, progress?: (done: number, total: number) => void): boolean {
    const kv = this.place(kept);
    this.onProgress = progress;
    try {
      return this.call(() => this.exports.sm_start(kv, kept?.length ?? 0)) !== 0;
    } finally {
      this.onProgress = undefined;
    }
  }

  /* load() and start() in one go, with no kept copy. */
  open(data: number, size: number, context: number, parts: ModelParts = {}): void {
    this.load(data, size, context, parts);
    this.start();
  }

  /* A copy of the processed system prompt, for start() next time. */
  exportKv(): Uint8Array | undefined {
    const size = u32(this.exports.sm_kv_size());
    if (!size) return undefined;
    const ptr = u32(this.call(() => this.exports.sm_alloc(size)));
    if (!ptr) return undefined;
    try {
      return this.call(() => this.exports.sm_kv_export(ptr, size)) ? this.copy(ptr, size) : undefined;
    } finally {
      this.exports.sm_free(ptr);
    }
  }

  /* A copy of bytes the module holds (the model, to keep it in the cache). */
  read(ptr: number, len: number): Uint8Array {
    return this.copy(ptr, len);
  }

  /* Answers one message; returns false when it did not fit in the context. */
  send(text: string, events: EngineEvents, now: Date = new Date()): boolean {
    const bytes = new TextEncoder().encode(text);
    const cap = u32(this.exports.sm_message_cap());
    const len = utf8Prefix(bytes, cap);
    new Uint8Array(this.memory.buffer).set(bytes.subarray(0, len), u32(this.exports.sm_message()));
    this.events = events;
    try {
      return this.call(() => this.exports.sm_send(len, now.getFullYear(), now.getMonth() + 1, now.getDate(),
        now.getHours(), now.getMinutes())) !== 0;
    } finally {
      this.events = undefined;
    }
  }

  reset(): void {
    this.call(() => this.exports.sm_reset());
  }

  stats(): EngineStats {
    const at = u32(this.exports.sm_stats());
    const v = new Float64Array(this.memory.buffer.slice(at, at + 48));
    return { generated: v[0]!, decodeSeconds: v[1]!, promptTokens: v[2]!, prefillSeconds: v[3]!, threads: v[4]!, context: v[5]! };
  }

  backend(): string {
    return this.cString(u32(this.exports.sm_backend()));
  }

  /* What the open model does (src/web.c: sm_traits). */
  traits(): { tools: boolean; thinks: boolean } {
    const t = this.exports.sm_traits();
    return { tools: (t & 1) !== 0, thinks: (t & 2) !== 0 };
  }

  /* Ends the pool workers (they wait inside the module). A pool worker that
   * traps after it started leaves the engine waiting for it: reload. */
  dispose(): void {
    for (const worker of this.workers) worker.terminate();
  }

  /* Runs a call into the module; die() there becomes an EngineError with
   * what it wrote to stderr during this call. */
  private call<T>(fn: () => T): T {
    this.stderr = "";
    try {
      return fn();
    } catch (error) {
      if (error instanceof Exit) throw new EngineError(this.stderr.trim().replace(/^smolmoe: /, "") || `saída ${error.code}`);
      throw error;
    }
  }

  private view(): DataView {
    return new DataView(this.memory.buffer);
  }

  private copy(ptr: number, len: number): Uint8Array {
    return new Uint8Array(this.memory.buffer).slice(ptr, ptr + len);
  }

  /* bytes copied into the module's memory (0 for none). */
  private place(bytes: Uint8Array | undefined): number {
    if (!bytes?.length) return 0;
    const ptr = u32(this.call(() => this.exports.sm_alloc(bytes.length)));
    if (!ptr) throw new EngineError(`sem memória para ${Math.round(bytes.length / 1048576)} MB`);
    this.fill(ptr, 0, bytes);
    return ptr;
  }

  private cString(ptr: number): string {
    const bytes = new Uint8Array(this.memory.buffer);
    let end = ptr;
    while (end < bytes.length && bytes[end] !== 0) ++end;
    return this.decoder.decode(bytes.slice(ptr, end));
  }

  fdWrite(fd: number, iovs: number, count: number, written: number): number {
    const v = this.view();
    let total = 0;
    for (let i = 0; i < count; ++i) {
      const ptr = v.getUint32(iovs + 8 * i, true);
      const len = v.getUint32(iovs + 8 * i + 4, true);
      if (fd === 2) this.stderr += this.decoder.decode(this.copy(ptr, len));
      total += len;
    }
    v.setUint32(written, total, true);
    return 0;
  }

  fdstat(fd: number, out: number): number {
    if (fd > 2) return EBADF;
    const v = this.view();
    for (let i = 0; i < 24; i += 8) v.setBigUint64(out + i, 0n, true);
    v.setUint8(out, FILETYPE_CHARACTER_DEVICE);
    return 0;
  }

  clock(id: number, out: number): number {
    const ns = id === 0 ? BigInt(Date.now()) * 1_000_000n : BigInt(Math.round(performance.now() * 1e6));
    this.view().setBigUint64(out, ns, true);
    return 0;
  }

  text(ptr: number, len: number): void {
    const chunk = this.streamDecoder.decode(this.copy(ptr, len), { stream: true });
    if (chunk) this.events?.text(chunk);
  }

  replyEnd(): void {
    const rest = this.streamDecoder.decode();
    if (rest) this.events?.text(rest);
  }

  notice(ptr: number): void {
    this.events?.notice(this.cString(ptr));
  }
}

/* The longest prefix of bytes, at most cap long, that ends on a character. */
export function utf8Prefix(bytes: Uint8Array, cap: number): number {
  if (bytes.length <= cap) return bytes.length;
  let n = cap;
  while (n > 0 && (bytes[n]! & 0xc0) === 0x80) --n;
  return n;
}
