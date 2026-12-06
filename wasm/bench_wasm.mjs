import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { performance } from "node:perf_hooks";
import { gzipSync } from "node:zlib";
import { decodeContainer as jsDecodeContainer } from "../js/lz0dec.mjs";
import { LZ0, containerUncompressedSize } from "./lz0.mjs";

const wasmBytes = readFileSync(new URL("./lz0.wasm", import.meta.url));
const wasmGz = gzipSync(wasmBytes, { level: 9 });
console.log(`lz0.wasm: ${wasmBytes.length} B (${(wasmBytes.length / 1024).toFixed(1)} KiB) | gzip -9: ${wasmGz.length} B (${(wasmGz.length / 1024).toFixed(1)} KiB)`);

const codec = await LZ0.create();
const tmpDir = mkdtempSync(join(tmpdir(), "lz0-wasm-"));

try {
  // 1. Edge cases: empty, 1-byte, pure period
  const emptyPkg = codec.encode(new Uint8Array(0), { level: 6, container: true });
  assert.equal(emptyPkg.length, 8);
  assert.equal(containerUncompressedSize(emptyPkg), 0);
  assert.deepEqual(codec.decode(emptyPkg), new Uint8Array(0));
  assert.throws(() => codec.encode(new Uint8Array(0), { container: false }));

  const one = new Uint8Array([0x42]);
  const onePkg = codec.encode(one, { level: 9 });
  assert.deepEqual(codec.decode(onePkg), one);
  const oneJs = new Uint8Array(1);
  assert.equal(jsDecodeContainer(onePkg, oneJs), 1);
  assert.deepEqual(oneJs, one);

  const rep = new Uint8Array(32768);
  for (let i = 0; i < rep.length; i++) rep[i] = [97, 98, 99, 100][i & 3];
  const repPkg = codec.encode(rep, { level: 9 });
  assert.ok(repPkg.length < 32);
  assert.deepEqual(codec.decode(repPkg), rep);

  // 2. Bit-exact parity against native C CLI across levels 1, 6, 9
  const cliFiles = [
    "bench/corpus/fields.c",
    "bench/corpus/cp.html",
    "bench/corpus/sum",
    "bench/corpus/alice29.txt",
    "bench/corpus/star.png",
  ];
  for (const path of cliFiles) {
    const raw = new Uint8Array(readFileSync(path));
    for (const level of [1, 6, 9]) {
      const wasmPkg = codec.encode(raw, { level, container: true });
      const cliOut = join(tmpDir, "cli.lz0");
      execFileSync("./bin/lz0", ["c", "-f", `-${level}`, path, cliOut], { stdio: "ignore" });
      const nativePkg = new Uint8Array(readFileSync(cliOut));
      assert.deepEqual(wasmPkg, nativePkg, `WASM != native C CLI on ${path} L${level}`);

      const decodedWasm = codec.decode(wasmPkg);
      assert.deepEqual(decodedWasm, raw, `WASM decode mismatch on ${path} L${level}`);

      const decodedJs = new Uint8Array(raw.length);
      const jsN = jsDecodeContainer(wasmPkg, decodedJs);
      assert.equal(jsN, raw.length);
      assert.deepEqual(decodedJs, raw, `JS decode mismatch on ${path} L${level}`);
    }
  }
  console.log("Parity: WASM encode & decode 100% bit-exact vs native C CLI and js/lz0dec.mjs (L1/L6/L9).");

  // 3. Repeated encode leak / memory growth check
  const alice = new Uint8Array(readFileSync("bench/corpus/alice29.txt"));
  codec.encode(alice, { level: 6 });
  const memAfterWarm = codec.memoryBytes;
  for (let i = 0; i < 40; i++) {
    const c = codec.encode(alice, { level: 6 });
    const d = codec.decode(c);
    assert.equal(d.length, alice.length);
  }
  const memAfterLoop = codec.memoryBytes;
  assert.equal(memAfterLoop, memAfterWarm, "WASM linear memory grew during repeated fixed-size encodes!");
  console.log(`Allocator check: linear memory steady at ${(memAfterLoop / (1024 * 1024)).toFixed(2)} MiB across 40 repeated L6 cycles.`);

  // 4. Throughput benchmarks (WASM encode L1/L6/L9 vs WASM decode vs js/lz0dec.mjs)
  const benchFiles = [
    "bench/corpus/fields.c",
    "bench/corpus/cp.html",
    "bench/corpus/sum",
    "bench/corpus/alice29.txt",
    "bench/corpus/kennedy.xls",
    "bench/corpus/bash_x86_64.bin",
    "bench/corpus/star.png",
  ];
  console.log("\nFile               |     Raw B | L1 WASM MB/s | L6 WASM MB/s | L9 WASM MB/s | Dec WASM MB/s | Dec JS MB/s");
  console.log("-------------------+-----------+--------------+--------------+--------------+---------------+------------");

  for (const path of benchFiles) {
    const raw = new Uint8Array(readFileSync(path));
    const name = path.split("/").pop();
    const mb = raw.length / (1024 * 1024);

    const encSpeed = (lvl) => {
      const reps = raw.length > 500000 ? 1 : (lvl === 9 ? 2 : (lvl === 6 ? 3 : 10));
      let best = Infinity;
      let out = null;
      for (let r = 0; r < reps; r++) {
        const t0 = performance.now();
        out = codec.encode(raw, { level: lvl, container: true });
        const dt = performance.now() - t0;
        if (dt < best) best = dt;
      }
      return { mbs: mb / (best / 1e3), pkg: out };
    };

    const e1 = encSpeed(1);
    const e6 = encSpeed(6);
    const e9 = encSpeed(9);

    const outWasm = new Uint8Array(raw.length);
    const outJs = new Uint8Array(raw.length);
    const dReps = raw.length > 500000 ? 8 : 30;
    let bestDw = Infinity;
    for (let r = 0; r < dReps; r++) {
      const t0 = performance.now();
      codec.decode(e6.pkg, outWasm);
      const dt = performance.now() - t0;
      if (dt < bestDw) bestDw = dt;
    }
    let bestDj = Infinity;
    for (let r = 0; r < dReps; r++) {
      const t0 = performance.now();
      jsDecodeContainer(e6.pkg, outJs);
      const dt = performance.now() - t0;
      if (dt < bestDj) bestDj = dt;
    }

    console.log(
      `${name.padEnd(18)} | ${String(raw.length).padStart(9)} | ${e1.mbs.toFixed(2).padStart(12)} | ${e6.mbs.toFixed(2).padStart(12)} | ${e9.mbs.toFixed(2).padStart(12)} | ${(mb / (bestDw / 1e3)).toFixed(1).padStart(13)} | ${(mb / (bestDj / 1e3)).toFixed(1).padStart(10)}`
    );
  }
} finally {
  codec.destroy();
  rmSync(tmpDir, { recursive: true, force: true });
}

