import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import { decodeContainer as jsDecodeContainer } from "../js/lz0dec.mjs";
import { LZ0, containerUncompressedSize } from "./lz0.mjs";

const codec = await LZ0.create();

test("LZ0 WASM round-trip containers and raw streams across levels 1, 6, 9", () => {
  const sample = new Uint8Array(readFileSync("bench/corpus/alice29.txt"));
  for (const level of [1, 6, 9]) {
    const pkg = codec.encode(sample, { level, container: true });
    assert.equal(containerUncompressedSize(pkg), sample.length);
    assert.deepEqual(codec.decode(pkg), sample);

    const jsOut = new Uint8Array(sample.length);
    assert.equal(jsDecodeContainer(pkg, jsOut), sample.length);
    assert.deepEqual(jsOut, sample);

    const raw = codec.encode(sample, { level, container: false });
    const rawOut = new Uint8Array(sample.length);
    assert.equal(codec.decodeRaw(raw, rawOut), sample.length);
    assert.deepEqual(rawOut, sample);
  }
});

test("LZ0 WASM handles empty container, 1-byte, overlap-periodic, and invalid input", () => {
  const empty = codec.encode(new Uint8Array(0));
  assert.equal(empty.length, 8);
  assert.deepEqual(codec.decode(empty), new Uint8Array(0));
  assert.throws(() => codec.encode(new Uint8Array(0), { container: false }));

  const rep = new Uint8Array(4096).fill(0x5a);
  const repPkg = codec.encode(rep, { level: 9 });
  assert.ok(repPkg.length <= 20);
  assert.deepEqual(codec.decode(repPkg), rep);

  assert.throws(() => codec.decode(new Uint8Array([0, 1, 2, 3])));
  assert.throws(() => codec.decode(repPkg, new Uint8Array(8)));
});

test("LZ0 WASM coalescing allocator does not leak memory across repeated runs", () => {
  const cp = new Uint8Array(readFileSync("bench/corpus/cp.html"));
  codec.encode(cp, { level: 9 });
  const baseline = codec.memoryBytes;
  for (let i = 0; i < 25; i++) {
    const out = codec.encode(cp, { level: 9 });
    assert.equal(codec.decode(out).length, cp.length);
  }
  assert.equal(codec.memoryBytes, baseline);
});

