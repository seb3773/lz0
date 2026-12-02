import { LZ0 } from "./lz0.mjs";

let lz0Promise = null;

async function getCodec() {
  if (!lz0Promise) {
    lz0Promise = LZ0.create(new URL("./lz0.wasm", import.meta.url));
  }
  return lz0Promise;
}

self.onmessage = async (event) => {
  const { id, op, data, level = 6, container = true } = event.data;
  try {
    const codec = await getCodec();
    const t0 = performance.now();
    let result;
    if (op === "encode") {
      result = codec.encode(data, { level, container });
    } else if (op === "decode") {
      result = codec.decode(data);
    } else {
      throw new Error(`unknown operation: ${op}`);
    }
    const elapsedMs = performance.now() - t0;
    self.postMessage(
      { id, ok: true, result, elapsedMs, wasmMemoryBytes: codec.memoryBytes },
      [result.buffer],
    );
  } catch (err) {
    self.postMessage({ id, ok: false, error: err?.message ?? String(err) });
  }
};

