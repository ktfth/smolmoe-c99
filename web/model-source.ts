/* Where a model's bytes come from: the browser's cache, or a download. A model
 * enters the cache only after it opened, copied back out of the module's
 * memory, so a bad download or a file the engine refuses is never kept. The
 * cache key carries the model's SHA-256, so a new version is a new entry.
 * Cache and fetch are passed in, so the tests can fake them.
 *
 * Digest policy for the models of web/models.json:
 *  - an entry with a url must carry its SHA-256 (64 hex digits); without one
 *    it is not downloaded nor read from the cache, only opened as a file;
 *  - downloaded and cached bytes are hashed while they are copied into the
 *    module's memory (copyModel) and compared with the manifest before the
 *    engine opens them and before they are cached; a cached copy that does
 *    not match is deleted;
 *  - a file the user picks is not compared with the manifest (any .smoe may
 *    be opened that way); the engine's own checks still apply. */
import type { ModelEntry } from "./protocol";
import { Sha256 } from "./sha256";

export const CACHE_NAME = "smolmoe-modelos-v1";
const CHUNK = 8 << 20;

/* The part of the Cache API used here. */
export interface ModelCache {
  match(key: string): Promise<Response | undefined>;
  put(key: string, response: Response): Promise<void>;
  delete(key: string): Promise<boolean>;
}

export type Fetch = (url: string) => Promise<Response>;

export interface Source {
  readonly stream: ReadableStream<Uint8Array>;
  readonly size: number;
  readonly cached: boolean;
  /* The file's identity (web/checkpoint-id.ts) kept with a cached copy, so it is not worked out again. */
  readonly identity?: Uint8Array;
}

/* The response header that carries a cached model's identity, in hex. */
const IDENTITY_HEADER = "x-smolmoe-id";

const toHex = (bytes: Uint8Array): string => [...bytes].map((b) => b.toString(16).padStart(2, "0")).join("");

function fromHex(text: string | null): Uint8Array | undefined {
  if (!text || !/^[0-9a-f]{64}$/.test(text)) return undefined;
  return Uint8Array.from(text.match(/../g)!, (h) => parseInt(h, 16));
}

export class SourceError extends Error {}

/* The bytes read do not have the manifest's SHA-256. */
export class DigestError extends SourceError {}

const DIGEST = /^[0-9a-f]{64}$/;

/* Whether the page may download (and cache) this model: a url and a valid SHA-256. */
export function canDownload(model: ModelEntry): boolean {
  return model.url !== "" && DIGEST.test(model.sha256);
}

/* The digest a catalogued model must have; refuses an entry without one. */
export function expectedDigest(model: ModelEntry): string {
  if (!DIGEST.test(model.sha256)) {
    throw new SourceError(`o catálogo não traz o SHA-256 de ${model.file}: sem ele o modelo não é baixado nem lido do cache; abra o arquivo`);
  }
  return model.sha256;
}

/* Copies a stream of `size` bytes with fill(offset, chunk), hashing each chunk
 * as it goes when `digest` is given (no second copy of the bytes is kept), and
 * reports progress. Throws before returning when the size or the digest is not
 * the expected one, so the caller never opens or caches those bytes. */
export async function copyModel(stream: ReadableStream<Uint8Array>, size: number,
  fill: (offset: number, chunk: Uint8Array) => void, progress: (loaded: number) => void, digest?: string): Promise<void> {
  const reader = stream.getReader();
  const hash = digest === undefined ? undefined : new Sha256();
  let offset = 0;
  let last = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    if (offset + value.length > size) {
      await reader.cancel();
      throw new SourceError("o arquivo é maior que o esperado");
    }
    fill(offset, value);
    hash?.update(value);
    offset += value.length;
    if (offset - last >= CHUNK || offset === size) {
      last = offset;
      progress(offset);
    }
  }
  if (offset !== size) throw new SourceError("o arquivo veio incompleto");
  if (hash && digest !== undefined) {
    const got = hash.hex();
    if (got !== digest) throw new DigestError(`SHA-256 diferente do catálogo (esperado ${digest.slice(0, 12)}…, veio ${got.slice(0, 12)}…)`);
  }
}

export function cacheKey(model: ModelEntry): string {
  return `${model.url}${model.url.includes("?") ? "&" : "?"}sha256=${model.sha256}`;
}

/* The model's bytes and their count, from the cache when a complete copy is
 * there; a cached copy of the wrong size is dropped. The caller checks the
 * digest while copying (copyModel with expectedDigest). */
export async function openSource(model: ModelEntry, cache: ModelCache | undefined, fetchUrl: Fetch): Promise<Source> {
  expectedDigest(model);
  const key = cacheKey(model);
  const hit = await cache?.match(key);
  if (hit?.body) {
    const size = Number(hit.headers.get("content-length") ?? 0);
    if (size === model.bytes) return { stream: hit.body, size, cached: true, identity: fromHex(hit.headers.get(IDENTITY_HEADER)) };
    await hit.body.cancel();
    await cache!.delete(key);
  }
  const response = await fetchUrl(model.url);
  if (!response.ok || !response.body) throw new SourceError(`download falhou: HTTP ${response.status}`);
  const announced = Number(response.headers.get("content-length") ?? 0);
  if (announced && announced !== model.bytes) {
    await response.body.cancel();
    throw new SourceError(`o servidor anunciou ${announced} bytes, e o modelo tem ${model.bytes}`);
  }
  return { stream: response.body, size: model.bytes, cached: false };
}

/* A catalogued model into memory: from the cache or a download, through
 * copyModel with the manifest's digest. fill(size, identity) gives where the
 * bytes go (the module's memory); identity is the one kept with a cached copy. A cached copy that is short, long or altered is
 * deleted, and the error is thrown before the caller can open or cache it. */
export async function loadCatalogued(model: ModelEntry, cache: ModelCache | undefined, fetchUrl: Fetch,
  fill: (size: number, identity?: Uint8Array) => (offset: number, chunk: Uint8Array) => void,
  progress: (phase: "cache" | "download", loaded: number, total: number) => void):
  Promise<{ size: number; cached: boolean; identity?: Uint8Array }> {
  const digest = expectedDigest(model);
  const source = await openSource(model, cache, fetchUrl);
  const phase = source.cached ? "cache" : "download";
  try {
    await copyModel(source.stream, source.size, fill(source.size, source.identity), (loaded) => progress(phase, loaded, source.size), digest);
  } catch (error) {
    if (source.cached) await forget(model, cache);
    throw error;
  }
  return { size: source.size, cached: source.cached, identity: source.identity };
}

/* Keeps an opened model in the cache, read back in pieces from the module's
 * memory (read(offset, length)), so no second full copy sits in JS memory,
 * with its identity when known. */
export async function remember(model: ModelEntry, cache: ModelCache, read: (offset: number, length: number) => Uint8Array,
  identity?: Uint8Array): Promise<void> {
  let offset = 0;
  const stream = new ReadableStream<Uint8Array>({
    pull(controller) {
      if (offset >= model.bytes) {
        controller.close();
        return;
      }
      const length = Math.min(CHUNK, model.bytes - offset);
      controller.enqueue(read(offset, length));
      offset += length;
    },
  });
  const headers = new Headers({ "content-length": String(model.bytes), "content-type": "application/octet-stream" });
  if (identity?.length === 32) headers.set(IDENTITY_HEADER, toHex(identity));
  await cache.put(cacheKey(model), new Response(stream, { headers }));
}

/* Drops a cached copy the engine refused. */
export async function forget(model: ModelEntry, cache: ModelCache | undefined): Promise<void> {
  await cache?.delete(cacheKey(model));
}

/* The processed system prompt (WasmEngine.exportKv), kept under the engine's
 * key for the model, the prompt and the build (WasmEngine.kvKey): the next
 * open skips the minutes the prefill takes. The engine checks a kept copy
 * before using it; one it refuses is replaced by the fresh one. */
export const PROMPT_CACHE_NAME = "smolmoe-prompt-v1";

export function promptKey(key: string): string {
  return `prompt/${key}`;
}

export async function keptPrompt(cache: ModelCache | undefined, key: string): Promise<Uint8Array | undefined> {
  if (!cache || !key) return undefined;
  const hit = await cache.match(promptKey(key));
  return hit ? new Uint8Array(await hit.arrayBuffer()) : undefined;
}

/* A processed system prompt published next to the model (ModelEntry.prompts), or
 * undefined when there is none for this key (another build or prompt). */
export async function hostedPrompt(model: ModelEntry | undefined, key: string, fetchUrl: Fetch): Promise<Uint8Array | undefined> {
  if (!model?.prompts || !key) return undefined;
  const response = await fetchUrl(`${model.prompts}${key}`);
  if (!response.ok) {
    await response.body?.cancel();
    return undefined;
  }
  return new Uint8Array(await response.arrayBuffer());
}

export async function keepPrompt(cache: ModelCache | undefined, key: string, bytes: Uint8Array | undefined): Promise<void> {
  if (!cache || !key || !bytes) return;
  const headers = new Headers({ "content-length": String(bytes.length), "content-type": "application/octet-stream" });
  await cache.put(promptKey(key), new Response(bytes, { headers }));
}
