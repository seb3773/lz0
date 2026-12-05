# LZ0
A lightweight, asymmetric LZ compressor designed around an extremely simple, memory-free decoder.

LZ0 is an experimental lossless compression format and C implementation designed around a single guiding principle:

Move complexity from the decoder to the encoder.

Instead of balancing computational cost equally between compression and decompression, LZ0 deliberately spends more effort during encoding to generate a compact, structured stream that can be decompressed by an ultra-minimal routine. The decoder requires no dynamic memory allocation (malloc), maintains minimal state, and processes explicit LZ tokens at hundreds of megabytes per second.

The encoder searches the whole buffer. The decoder allocates nothing, keeps a few words of state, and copies each match one byte at a time, so a match may overlap the bytes it has just written. A run of the same byte is a match at offset 1.

The public bitstream is MSB-first, with an 8-bit offset remainder and 3-bit codes for short match lengths. That encoding is v0.1, specified in [docs/LZ0_FORMAT.md](docs/LZ0_FORMAT.md). `lz0/lz0dec_ref.c` implements the same document. (A ZX0 decoder cannot read this stream)

---> It is aimed at blobs of a few kilobytes to a few megabytes whose decompressor has to stay small: a firmware image, a packer, a boot path. On the machine in [docs/BENCHMARKS.md](docs/BENCHMARKS.md) (Core i3-9100), level 6 is a few seconds for a 2 MiB blob. Decompression of text and binaries with the x86-64 fast decoder lands around 400–1400 MB/s there. The ratio is ahead of LZ4 and LZ4HC, close to ZX0, and behind UPKR where an adaptive entropy coder pays for its tables. Already-compressed inputs stay near their original size.

## Build

Requires `gcc` or `clang`, and `make`.

```bash
make lz0        # bin/lz0 and bin/lz0dec
make test       # smoke, bounds, vectors, boundary, malformed, guard, simd, sa_probe, short bench
make enc_tiers  # bit-exactness across SIMD tiers (AVX2 / SSE2 / NEON / RVV / scalar)
make fuzz
make sanitize   # ASan + UBSan
make valgrind
```

With a cross compiler and QEMU:

```bash
make test_arm64
make test_riscv64
make test_riscv32   # RV32IC (ESP32-C3/C6, CH32V, RP2350 Hazard3) under QEMU
make test_armv6m    # ARMv6-M / Cortex-M0+ (Thumb-1) under QEMU
make test_z80       # Z80 8-bit decoders via z80asm + built-in Z80 interpreter
make bench_dec
make bench_dec_arm64
make bench_dec_riscv64
make bench_all
```

For the `#![no_std]` Rust decoder crate (requires `rustc` / `cargo`):

```bash
make test_rust       # Rust crate tests + C/Rust PROT_NONE guard-page parity
make bench_dec_rust  # x86-64 throughput comparison: C vs Rust Safe/Fast vs ASM
```

For the zero-dependency, zero-allocation pure-Go decoder (`CGO_ENABLED=0`):

```bash
make test_go         # Go unit, zero-alloc, and C/Go L1/L6/L9 parity tests
```

For the zero-dependency Python reference decoder & stream inspector:

```bash
make test_python     # Python reference decoder tests & C/Python L1/L6/L9 parity
```

For the zero-dependency, zero-allocation JavaScript decoder (`Uint8Array`):

```bash
make test_js         # Node --test suite & C/JS L1/L6/L9 parity
make bench_dec_js    # V8 / Node decompression throughput benchmark
```

## Command line

`lz0` wraps the raw stream in an 8-byte container: the bytes `LZ01`, then the uncompressed size as a little-endian `uint32`, then the payload. An empty file is that header with size 0 and no payload. The raw decoder rejects an empty buffer. The CLI rejects inputs of 4 GiB or larger, because the size field is 32 bits.

```bash
./bin/lz0 c input.bin output.lz0       # level 6
./bin/lz0 c -9 input.bin output.lz0
./bin/lz0 d output.lz0 restored.bin

./bin/lz0dec output.lz0 restored.bin
./bin/lz0dec -e min output.lz0 restored.bin   # also: fast, compact, tiny, ultra_tiny
```

`lz0dec` defaults to the fast assembly decoder on x86-64 (Linux, macOS, Windows), AArch64 (Linux, macOS), and RV64 (Linux). `ultra_tiny` (`lz0dec_ultra_tiny(in, out)`) is an unchecked trusted-stream 2-argument decoder for controlled payloads/boot paths; `tiny` (`288–376 B`) and `ultra_tiny` (`143–224 B`) are also implemented in pure **RISC-V 32 (`RV32IC`)** (`298 B` / `168 B`, zero stack, zero unaligned accesses) for MCUs such as ESP32-C3/C6, CH32V, GD32V, and RP2350 Hazard3. Use `tiny`, `compact`, `fast`, or `min` for untrusted inputs; on unsupported targets, `fast`, `compact`, and `tiny` fall back to `lz0dec_min`.

The nine compression levels map to five distinct search presets tuned for speed, memory footprint, and compression density:

| Levels | Search |
|---|---|
| `1` | Streaming low-RAM greedy (`compress_fast_greedy`), 2-slot hash buckets, 4 candidates, no suffix array (`sa_win=0`) — fast low-RAM mode (`1.01–3.95 B/byte` peak heap) |
| `2` | SDP (`K=2`), hash chain 4, 8 candidates, no suffix array (`sa_win=0`) |
| `3` | SDP (`K=2`), hash chain 4, 8 candidates, suffix-array window 4 (`sa_adapt=1`) |
| `4–6` | SDP (`K=2`), depth-8 BT finder feeding `sa_thresh=10`, 16 candidates, suffix-array window 4 (`sa_adapt=6`). Level 6 is the default. |
| `7–8` | SDP (`K=6`), depth-10 BT finder feeding `sa_thresh=12`, 32 candidates, suffix-array window 8 (`sa_adapt=8`) |
| `9` | Ultra tiered-SoA parser (`K=48`, `ultra_margin=8`, depth-16 BT finder feeding `sa_thresh=12`, suffix-array window 16 with `sa_adapt=8`) |

## Library

```c
#include "lz0.h"

lz0_config cfg;
lz0_config_level(&cfg, 6);

unsigned char *compressed = NULL;
size_t comp_size = 0;
if (lz0_compress(in, in_size, &compressed, &comp_size, &cfg, NULL) != 0) {
    /* failed */
}
/* caller frees compressed */

int n = lz0_decompress_to(raw, (int)raw_size, out, (int)out_cap);
/* n is the number of bytes written, or -1 */
```

`lz0_compress` allocates the output and rejects a zero-length input. `lz0_decompress_to` writes only into the buffer you pass. On failure it returns `-1`; bytes already written are undefined. A bad offset, a truncated stream, or a write past `out_cap` all use that same code.

`lz0_config_level` initializes all parser and bitstream settings inside the caller's `lz0_config` struct (`len_code = 3`, `offset_lsb_bits = 8`). Concurrent `lz0_compress` calls using separate `lz0_config` structs are re-entrant and thread-safe (`make threadsafe`). Legacy globals `lz0_len_code` and `lz0_offset_lsb_bits` remain fixed at 3 and 8 for compatibility with encoding v0.1.

### C / C++ Packaging & Single-Header Integration

- **System install + `pkg-config`**:
  ```bash
  make install PREFIX=/usr/local   # installs lz0/lz0dec CLIs, liblz0.a, liblz0dec.a, headers, and lz0.pc
  cc app.c $(pkg-config --cflags --libs lz0) -o app
  ```
- **CMake (`FetchContent` / `add_subdirectory` / `find_package(lz0 CONFIG)`)**: links targets `lz0::lz0` (encoder + library decoder) and `lz0::lz0dec` (standalone decoders). See [examples/minimal_embed.c](examples/minimal_embed.c).
- **Single-header decoder**: drop [lz0/lz0dec_min.h](lz0/lz0dec_min.h) directly into your project with `#define LZ0DEC_IMPLEMENTATION` in one C translation unit (zero dependencies, zero heap).
- **Homebrew formula template**: see [packaging/homebrew/lz0.rb](packaging/homebrew/lz0.rb) (`seb3773/homebrew-tap`).

## Stream

The decoder consumes four operations.

| Operation | Arguments | Effect |
|---|---|---|
| Literal run | `L >= 1`, then L raw bytes | Copy from the input |
| Match at last offset | `L >= 1` | Copy from `out_pos - last_offset` |
| Match at new offset | offset `>= 1`, `L >= 2` | Set `last_offset`, then copy |
| End | | Stop |

`last_offset` starts at 1. The first operation is always a literal run, and the decision bit that would have selected it is omitted. After that:

- after a literal, `0` repeats `last_offset`, and `1` enters the new-offset loop
- after a repeated offset, `0` starts a literal run, and `1` enters that loop
- in the loop, `0` ends the stream, and `1` is a new offset
- after a new offset, `0` starts a literal run, and `1` stays in the loop

A new offset stores `((offset - 1) >> 8) + 1` as inverted Elias gamma, then the byte `255 - ((offset - 1) & 255)`. The decoder rebuilds `msb * 256 - byte`. The offset has to land inside the bytes already produced.

Literal bytes and that remainder byte sit in the byte stream as whole bytes. They leave the current control byte alone: bits still waiting in it are used next. Leftover low bits of the final control byte are ignored.

The copy is a byte loop. A length greater than the offset repeats bytes just written.

Gamma coding, the length code, and the worked examples are in [docs/LZ0_FORMAT.md](docs/LZ0_FORMAT.md). The decoder procedure is in [docs/LZ0_DECODER_SPEC.md](docs/LZ0_DECODER_SPEC.md).

## Encoder

Matches come from a 3-byte hash chain (`2^17` buckets) and a suffix array built with SA-IS (enabled from level 3 upward). A prefix-doubling builder (`lz0_sa_algo = 0`) exists to check that both builders emit the same `sa[]` and `rank[]`. Every 16 KiB window is independently classified for high entropy, multi-byte raster/audio strides (`bpp`), and local table periodicity, allowing early incompressible bailout (`~480–510 MB/s`, `1.01 B/byte` peak heap on incompressible streams like `star.png`). Level 1 uses a streaming low-RAM greedy fast path (`compress_fast_greedy` in `lz0/lz0_compress.c`) with 2-slot hash buckets (`~78 ms` total across the 19-file corpus). Level 6 keeps two live SDP states per position with selective fine match emission, Pareto candidate pruning, and literal headroom tie-breaking. Level 9 uses `lz0/lz0_ultra.c`: a tiered-SoA sparse DP parser with active-row slab pooling (`8 / 32 / 64..256` slots), open-addressed hash lookup, `8x16` block-max eviction, and a reference-counted DAG backtrack arena (`K = 48`, `ultra_margin = 8`, depth-24 bounded binary tree + SA window `16` with `sa_adapt = 8` by default). From 16 MiB upward, `lz0_parse_ultra` falls back cleanly to `lz0_parse_sdp` (`K = 32`).

The scalar C kernels and the x86-64 (SSE2 / AVX2), AArch64 (NEON), and RISC-V (RVV 1.0) vector kernels are checked against each other by `make test` (`simd`, `sa_probe`) and `make enc_tiers`. Any encoder that emits v0.1 is valid. H2C8 does not have to be reimplemented in order to decode LZ0. Notes on the search: [docs/LZ0_ENCODER.md](docs/LZ0_ENCODER.md).

## Decoders

| File | Role | Code Size (`.text`) |
|---|---|---|
| `lz0/lz0_decompress.c` | Library decoder, `lz0_decompress_to` | — |
| `lz0/lz0dec_ref.c` | Reference, read beside the format document | — |
| `lz0/lz0dec_min.c` | One C function, no heap, written to compile small | 1,086 B (x64) / 1,004 B (ARM64) / 782 B (RV64) at `-Os` |
| `lz0/lz0dec_ultra_tiny_x86_16.S` | 16-bit 8086 real-mode bootsector/COM decoder (`DS:SI` -> `ES:DI`), unchecked trusted stream | 117 B (raw `.bin`) |
| `lz0/lz0dec_ultra_tiny_z80.S` | Z80 8-bit decoder (`HL` -> `DE`), zero table, 2-byte frame (10 B peak), unchecked trusted stream | 200 B (raw `.bin`) |
| `lz0/lz0dec_tiny_z80.S` | Z80 8-bit decoder, zero table, 6-byte frame (14 B peak), full safety contract | 338 B (raw `.bin`) |
| `lz0/lz0dec_ultra_tiny_armv6m.S` | ARMv6-M / Cortex-M0+ Thumb-1 (`(in, out)`), zero table, `ldrb`/`strb` only, unchecked trusted stream | 160 B |
| `lz0/lz0dec_tiny_armv6m.S` | ARMv6-M / Cortex-M0+ Thumb-1, zero table, `ldrb`/`strb` only, full safety contract | 248 B |
| `lz0/lz0dec_ultra_tiny_riscv32.S`, `lz0dec_tiny_riscv32.S` | RISC-V 32 (`RV32IC`), zero stack, zero unaligned access (`ultra_tiny` / `tiny`) | 168 B / 298 B |
| `lz0/lz0dec_ultra_tiny_x86_64.S`, `lz0dec_ultra_tiny_arm64.S`, `lz0dec_ultra_tiny_riscv64.S` | Ultra-tiny 2-arg assembly (`(in, out)`), zero heap, unchecked trusted stream | 143 B (x64) / 224 B (ARM64) / 188 B (RV64) |
| `lz0/lz0dec_tiny_x86_64.S`, `lz0dec_tiny_arm64.S`, `lz0dec_tiny_riscv64.S` | Tiny assembly, zero heap, full safety contract | 288 B (x64) / 376 B (ARM64) / 300 B (RV64) |
| `lz0/lz0dec_x86_64.S`, `lz0dec_arm64.S`, `lz0dec_riscv64.S` | Compact assembly, zero heap | 1,151 B (x64) / 1,296 B (ARM64) / 1,056 B (RV64) |
| `lz0/lz0dec_fast_x86_64.S`, `lz0dec_fast_arm64.S`, `lz0dec_fast_riscv64.S` | Larger assembly, aimed at throughput | 2,898 B (x64) / 2,852 B (ARM64) / 3,280 B (RV64) |

The ultra-tiny, tiny, and compact AArch64 and RV64 decoders are leaf functions with zero stack frame (`lz0dec_tiny_x86_64` uses only `push rbp; mov rbp, rsp`; `lz0dec_ultra_tiny_x86_64` saves only `rbx` and `out_start`). The x86-64 compact decoder saves only `rbx`/`rbp` plus at most one return address (`<= 32` bytes stack frame total). The ARMv6-M Cortex-M0+ decoders use strictly 16-bit Thumb-1 instructions (except intra-file `bl`), zero literal pools, and `ldrb`/`strb` only (`248 B` tiny with a 24-byte frame / `160 B` ultra_tiny with a 20-byte frame, compared to `988 B` for `lz0dec_min` at `-Os`, tested via `make test_armv6m` with `PROT_NONE` guard pages under `qemu-arm-static`). The fast decoders keep a small constant table, copy wider in the middle of the buffer, and take a checked path for the tail. `tests/test_guard.c` maps a `PROT_NONE` page immediately after the input and the output (`lz0dec_ultra_tiny` is checked on valid roundtrips). `make ultra16` assembles `lz0/lz0dec_ultra_tiny_x86_16.S` to a 117 B raw 8086 binary and executes its machine bytes in segmented real-mode test cases (`DS != ES` and `DS == ES`). `make test_z80` assembles the two Z80 decoders with `z80asm` and executes their machine bytes in a Z80 interpreter that maps exactly the input and output ranges (the 8-bit equivalent of the `PROT_NONE` guard pages), comparing every result against `lz0dec_min`; the Z80 port has no C ABI, its register interface is documented in the `.S` headers. The Z80 decoders are 338 B and 200 B against 298 B and 168 B for RV32IC: on an 8-bit ALU every bound costs a 16-bit compare or borrow test against a frame slot, and each 16-bit Elias or offset value needs a register pair and a carry chain, so the checked decoder cannot reach the 32-bit number without giving up the contract. The checked Z80 decoder keeps its bounds in a three-word IX frame that is filled from the argument registers before the first push, so its prologue contains no `(ix+d)` operand at all and the `EXX` shadow set stays untouched (the harness requires the shadow registers to survive); the bit reader is one shared four-byte `tbit` routine called from ten sites instead of the eleven inline refill tests the frame-first version carried. The 132 bytes cost 16 T-states per bit read: `make test_z80` measures 176-247 T per decoded byte against 156-218 T for the frame-first decoder on the same corpus at level 6.

### Rust `#![no_std]` Decoder (`rust/lz0-dec`)

A standalone zero-dependency, zero-allocation `#![no_std]` crate is provided under `rust/lz0-dec`:

- **Safe by default (`default = []`, `#![forbid(unsafe_code)]`)**: exposes `decode(input: &[u8], output: &mut [u8]) -> Result<usize, DecodeError>`, `container_uncompressed_size`, and `decode_container`.
- **Opt-in `fast` feature (`unsafe`)**: exposes `lz0_dec::fast::decode` using a segment-window `u64` bitreader, SWAR branch-free Elias decoding, `u128` wide match copies, and a safe validated tail.
- **Verification**: tested on `x86_64` and checked for bare-metal targets (`thumbv7em-none-eabihf`, `aarch64-unknown-none`, `riscv64gc-unknown-none-elf`, `x86_64-unknown-none`), with C-FFI (`rust/lz0-dec-ffi`) `PROT_NONE` guard-page parity via `make test_rust` and benchmarking via `make bench_dec_rust`.

```bash
cargo test --manifest-path rust/Cargo.toml -p lz0-dec --no-default-features
cargo test --manifest-path rust/Cargo.toml -p lz0-dec --all-features
make test_rust
```

### Go Zero-Allocation Decoder (`go/`)

A standalone zero-dependency, zero-allocation pure-Go decoder (`CGO_ENABLED=0`, `package lz0dec`) is provided under `go/`:

- `Decode(dst, src []byte) (int, error)`: raw LZ0 v0.1 decompression into caller slice (`0` allocations).
- `ContainerUncompressedSize(src []byte) (int, error)`, `DecodeContainer(dst, src []byte) (int, error)`, and `Decompress(src []byte) ([]byte, error)` for `LZ01` containers.

```bash
go get github.com/seb3773/lz0/go
make test_go
```

### Python Reference Decoder & Inspector (`python/lz0.py`)

A standalone zero-dependency Python reference decoder and stream inspector (`python/lz0.py`, packaged via [python/pyproject.toml](python/pyproject.toml) as `lz0-dec`) mirrors [docs/LZ0_FORMAT.md](docs/LZ0_FORMAT.md) directly (`BitReader`, Elias gamma, `LiteralRun` / `MatchLast` / `MatchNew` / `EOF`, `last_offset`, and localized bit-level error reporting):

```bash
pip install ./python                            # installs lz0 module + lz0-py CLI
python3 python/lz0.py inspect sample.lz0          # token-by-token dump (--bits, --limit N, --summary)
python3 python/lz0.py decode sample.lz0 out.bin    # auto-detects LZ01 container (or --raw)
make test_python
```

### JavaScript Zero-Allocation Decoder (`js/lz0dec.mjs`)

A standalone zero-dependency ES module (`11.8 KiB` source, `2.8 KiB` gzipped) for browsers, Node, Deno, and Bun writes directly into a caller-supplied `Uint8Array` with zero internal buffer allocations (`decode(input, output) -> decodedSize`), strict overlap/bounds/Elias-overflow validation (`Lz0Error` with `ERROR_CODES`), and optional `LZ01` container helpers (`containerUncompressedSize`, `decodeContainer`). Packaged together with the WASM codec via [package.json](package.json) (`@seb3773/lz0`):

```javascript
import { decode, decodeContainer, containerUncompressedSize } from "./js/lz0dec.mjs";

const out = new Uint8Array(containerUncompressedSize(lz0Bytes));
const size = decodeContainer(lz0Bytes, out);
```

### WebAssembly Full Codec & Live Demo (`wasm/`)

**Live Browser Playground**: [Try LZ0 in your browser](https://seb3773.github.io/lz0/) (`wasm/index.html`, runs client-side in a Web Worker with zero uploads).

The freestanding WASM32 build ([wasm/lz0.wasm](wasm/lz0.wasm), `154.9 KiB` raw / `49.2 KiB` gzipped — built directly from the unmodified C encoder and decoder via `clang --target=wasm32 -nostdlib` without Emscripten) pairs with an ESM wrapper ([wasm/lz0.mjs](wasm/lz0.mjs)) providing full encoding (`-1..-9`) and decoding in browsers, Node, Deno, and Bun:

```javascript
import { LZ0 } from "./wasm/lz0.mjs";

const lz0 = await LZ0.create();
const compressed = lz0.encode(rawBytes, { level: 6 }); // LZ01 container (or container: false)
const restored = lz0.decode(compressed);
```

```bash
make wasm         # optional: rebuild wasm/lz0.wasm (requires clang + wasm-ld / rust-lld)
make test_wasm    # parity & allocator leak tests (Node)
make bench_wasm   # encode/decode WASM throughput vs native CLI & js/lz0dec.mjs
```

## Results

Per-file numbers, the corpus, and the machine are in [docs/BENCHMARKS.md](docs/BENCHMARKS.md). Compressed size over original size, from the totals there:

| Set | Raw | LZ4 | LZ4HC -9 | LZ0 -1 | LZ0 -6 | LZ0 -9 |
|---|---:|---:|---:|---:|---:|---:|
| 19 files | 5,861,382 B | 64.43% | 53.46% | 53.47% | 44.56% | 43.46% |
| 8 concatenated blobs | 16,252,928 B | 80.85% | 75.82% | — | 67.46% | 67.06% |

The blob set is heavy with PNG, which is why those ratios sit higher. UPKR is smaller on text, executables, and `kennedy.xls` (6.30% against 19.05% for LZ0 -9). LZ0 -9 is smaller than UPKR on the already-compressed samples in that set (`avatar.jpg`, `star.png`, `break.mp3`), and early incompressible bailout keeps `star.png` at `100.00%` (`+5 B`) across all levels `-1..-9`. ZX0 is slightly smaller than LZ0 -9 on `fields.c` and `sum`. It was not run on the larger files.

LZ4 stores the match distance in 16 bits, so neither LZ4 nor LZ4HC can see a match farther than 65,535 bytes. That shows up on `blob_png_5m` and on the raw textures. LZ4 still decompresses several times faster. The 400–1400 MB/s band is the fast x86-64 decoder on the megabyte text and binaries. The multi-GB/s cells are short files or inputs that stay mostly literal. AArch64 and RISC-V figures in that document were taken under QEMU; use them to compare decoders on that emulator.

## License

MIT. Copyright (c) 2026 seb3773. See [LICENSE](LICENSE).

The stream layout is LZ0's. The choice of a trivial decoder, and Elias gamma for the integers, follows ZX0 by Einar Saukas.
