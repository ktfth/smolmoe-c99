/* A model file's identity, worked out while its bytes stream into the
 * module's memory: the SHA-256 of the SHA-256s of its consecutive 8 MiB
 * blocks, as src/engine.c (engine_checkpoint_id) does. The browser's own
 * SHA-256 (WebCrypto) takes about a second for 560 MB, where the module's
 * takes half a minute; the engine keys the kept system prompt by it. */

/* src/engine.h: ENGINE_ID_BLOCK. */
export const ID_BLOCK = 8 << 20;

export class CheckpointId {
  private readonly block = new Uint8Array(ID_BLOCK);
  private used = 0;
  private readonly digests: Promise<ArrayBuffer>[] = [];

  /* The next bytes of the file, in any piece sizes. */
  add(chunk: Uint8Array): void {
    let at = 0;
    while (at < chunk.length) {
      const n = Math.min(ID_BLOCK - this.used, chunk.length - at);
      this.block.set(chunk.subarray(at, at + n), this.used);
      this.used += n;
      at += n;
      if (this.used === ID_BLOCK) this.flush();
    }
  }

  /* The identity of everything added (32 bytes). */
  async digest(): Promise<Uint8Array> {
    if (this.used) this.flush();
    const parts = await Promise.all(this.digests);
    const all = new Uint8Array(parts.length * 32);
    parts.forEach((d, i) => all.set(new Uint8Array(d), i * 32));
    return new Uint8Array(await crypto.subtle.digest("SHA-256", all));
  }

  private flush(): void {
    this.digests.push(crypto.subtle.digest("SHA-256", this.block.slice(0, this.used)));
    this.used = 0;
  }
}
