/**
 * WebAssembly codec wrapper for LZ0 (encoder levels 1..9 + minimal C decoder).
 * Zero external dependencies; runs in browsers, Node, Deno, and Bun.
 * @module lz0-wasm
 */

const LZ01_MAGIC_0 = 0x4c; // 'L'
const LZ01_MAGIC_1 = 0x5a; // 'Z'
const LZ01_MAGIC_2 = 0x30; // '0'
const LZ01_MAGIC_3 = 0x31; // '1'

function toBytes(input) {
  if (input instanceof Uint8Array) return input;
  if (input instanceof ArrayBuffer) return new Uint8Array(input);
  if (ArrayBuffer.isView(input)) {
    return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
  }
  throw new TypeError("expected Uint8Array or ArrayBuffer");
}

async function loadWasmInstance(source) {
  if (source instanceof WebAssembly.Module) {
    return WebAssembly.instantiate(source, {});
  }
  if (source instanceof Uint8Array || source instanceof ArrayBuffer) {
    const { instance } = await WebAssembly.instantiate(source, {});
    return instance;
  }

  const url = source instanceof URL ? source : new URL(source ?? "./lz0.wasm", import.meta.url);
  if (typeof process !== "undefined" && process.versions?.node && url.protocol === "file:") {
    const { readFile } = await import("node:fs/promises");
    const bytes = await readFile(url);
    const { instance } = await WebAssembly.instantiate(bytes, {});
    return instance;
  }

  const resp = await fetch(url);
  if (!resp.ok) {
    throw new Error(`failed to fetch LZ0 WASM module (${resp.status} ${resp.statusText})`);
  }
  if (typeof WebAssembly.instantiateStreaming === "function") {
    try {
      const { instance } = await WebAssembly.instantiateStreaming(resp.clone(), {});
      return instance;
    } catch {
      /* Fallback for servers serving application/octet-stream instead of application/wasm */
    }
  }
  const bytes = await resp.arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, {});
  return instance;
}

export function containerUncompressedSize(input) {
  const bytes = toBytes(input);
  if (
    bytes.length < 8 ||
    bytes[0] !== LZ01_MAGIC_0 ||
    bytes[1] !== LZ01_MAGIC_1 ||
    bytes[2] !== LZ01_MAGIC_2 ||
    bytes[3] !== LZ01_MAGIC_3
  ) {
    throw new Error("invalid LZ01 container header");
  }
  return (
    (bytes[4] | (bytes[5] << 8) | (bytes[6] << 16) | (bytes[7] << 24)) >>> 0
  );
}

export class LZ0 {
  #exp;
  #mem;
  #outLenPtr;
  #inScratchPtr = 0;
  #inScratchCap = 0;
  #outScratchPtr = 0;
  #outScratchCap = 0;

  constructor(instance) {
    this.#exp = instance.exports;
    this.#mem = this.#exp.memory;
    this.#outLenPtr = this.#exp.lz0_wasm_alloc(4);
    if (!this.#outLenPtr) {
      throw new Error("WASM allocator initialization failed");
    }
  }

  static async create(source) {
    const instance = await loadWasmInstance(source);
    return new LZ0(instance);
  }

  get memoryBytes() {
    return this.#mem.buffer.byteLength;
  }

  #ensureIn(size) {
    const need = size > 0 ? size : 1;
    if (need > this.#inScratchCap) {
      if (this.#inScratchPtr) this.#exp.lz0_wasm_free(this.#inScratchPtr);
      this.#inScratchPtr = this.#exp.lz0_wasm_alloc(need);
      if (!this.#inScratchPtr) {
        this.#inScratchCap = 0;
        throw new Error(`WASM out of memory allocating ${need} input bytes`);
      }
      this.#inScratchCap = need;
    }
    return this.#inScratchPtr;
  }

  #ensureOut(size) {
    const need = size > 0 ? size : 1;
    if (need > this.#outScratchCap) {
      if (this.#outScratchPtr) this.#exp.lz0_wasm_free(this.#outScratchPtr);
      this.#outScratchPtr = this.#exp.lz0_wasm_alloc(need);
      if (!this.#outScratchPtr) {
        this.#outScratchCap = 0;
        throw new Error(`WASM out of memory allocating ${need} output bytes`);
      }
      this.#outScratchCap = need;
    }
    return this.#outScratchPtr;
  }

  /**
   * Compress raw bytes into a new Uint8Array.
   * @param {Uint8Array|ArrayBuffer|ArrayBufferView} input
   * @param {{ level?: number, container?: boolean }} [options]
   * @returns {Uint8Array}
   */
  encode(input, options = {}) {
    const src = toBytes(input);
    const level = options.level ?? 6;
    const container = options.container !== false ? 1 : 0;

    if (src.length === 0 && !container) {
      throw new Error("LZ0 raw streams do not support zero-length input (use container: true)");
    }

    const inPtr = src.length > 0 ? this.#ensureIn(src.length) : 0;
    if (src.length > 0) {
      new Uint8Array(this.#mem.buffer, inPtr, src.length).set(src);
    }

    const outPtr = this.#exp.lz0_wasm_compress(inPtr, src.length, level | 0, container, this.#outLenPtr);
    if (!outPtr) {
      throw new Error("LZ0 WASM compression failed (allocation failure or invalid input)");
    }
    try {
      const view = new DataView(this.#mem.buffer);
      const outLen = view.getUint32(this.#outLenPtr, true);
      const copy = new Uint8Array(outLen);
      copy.set(new Uint8Array(this.#mem.buffer, outPtr, outLen));
      return copy;
    } finally {
      this.#exp.lz0_wasm_free(outPtr);
    }
  }

  /**
   * Decompress a raw LZ0 stream into a caller-supplied Uint8Array (returns byte count)
   * or allocate and return a sliced Uint8Array when given a max capacity integer.
   * @param {Uint8Array|ArrayBuffer|ArrayBufferView} input
   * @param {Uint8Array|number} outputOrCap
   * @returns {number|Uint8Array}
   */
  decodeRaw(input, outputOrCap) {
    const src = toBytes(input);
    const callerBuf = outputOrCap instanceof Uint8Array ? outputOrCap : null;
    const outCap = callerBuf ? callerBuf.length : (outputOrCap >>> 0);
    if (src.length === 0 || outCap === 0) {
      throw new Error("empty input or output buffer");
    }

    const inPtr = this.#ensureIn(src.length);
    const outPtr = this.#ensureOut(outCap);
    new Uint8Array(this.#mem.buffer, inPtr, src.length).set(src);

    const n = this.#exp.lz0_wasm_decompress_raw(inPtr, src.length, outPtr, outCap);
    if (n < 0) {
      throw new Error("corrupt LZ0 stream or output buffer too small");
    }

    const decoded = new Uint8Array(this.#mem.buffer, outPtr, n);
    if (callerBuf) {
      callerBuf.set(decoded);
      return n;
    }
    const copy = new Uint8Array(n);
    copy.set(decoded);
    return copy;
  }

  /**
   * Decompress an LZ01 container stream into a new Uint8Array (or caller buffer).
   * @param {Uint8Array|ArrayBuffer|ArrayBufferView} input
   * @param {Uint8Array} [output]
   * @returns {Uint8Array|number}
   */
  decode(input, output) {
    const src = toBytes(input);
    const origSize = containerUncompressedSize(src);
    if (origSize === 0) {
      if (src.length !== 8) throw new Error("trailing bytes in empty LZ01 container");
      return output ? 0 : new Uint8Array(0);
    }
    if (output) {
      if (output.length < origSize) {
        throw new Error(`output buffer too small (need ${origSize}, got ${output.length})`);
      }
      return this.decodeRaw(src.subarray(8), output);
    }
    return this.decodeRaw(src.subarray(8), origSize);
  }

  destroy() {
    if (this.#inScratchPtr) {
      this.#exp.lz0_wasm_free(this.#inScratchPtr);
      this.#inScratchPtr = 0;
      this.#inScratchCap = 0;
    }
    if (this.#outScratchPtr) {
      this.#exp.lz0_wasm_free(this.#outScratchPtr);
      this.#outScratchPtr = 0;
      this.#outScratchCap = 0;
    }
    if (this.#outLenPtr) {
      this.#exp.lz0_wasm_free(this.#outLenPtr);
      this.#outLenPtr = 0;
    }
  }
}

