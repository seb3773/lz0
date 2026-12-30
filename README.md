# LZ0

A lightweight, asymmetric lossless compressor designed around tiny, zero-allocation decoders.

**Core idea:** spend encoding time finding compact matches so decompression stays trivial (no `malloc`, minimal state, byte-overlap `offset = 1` runs, ~`117 B–3.3 KiB` assembly decoders or portable C/Rust/Go/Python/Pascal/JS).

- **Live Browser Playground**: [Try LZ0 in your browser](https://seb3773.github.io/lz0/) (`wasm/index.html`, client-side Web Worker, zero uploads).
- **Bitstream**: v0.1 (`MSB`-first control bits, Elias gamma lengths/MSB offsets, 8-bit offset LSB). Specified in [docs/LZ0_FORMAT.md](docs/LZ0_FORMAT.md) (not compatible with ZX0).

---

## Quick Start

### Build & Run CLI
```bash
make lz0                             # builds bin/lz0 and bin/lz0dec
./bin/lz0 c input.bin output.lz0     # compress (default -6, LZ01 container)
./bin/lz0 c -9 --raw in.bin out.raw  # raw v0.1 stream without 8-byte LZ01 header
./bin/lz0 c --raw --c-header in.bin blob_lz0.h  # C header for firmware / boot paths
./bin/lz0 -i output.lz0              # inspect LZ01 sizes & ratio
./bin/lz0 -t output.lz0              # verify integrity in memory
./bin/lz0 d output.lz0 restored.bin  # decompress (use -f to overwrite existing file)
./bin/lz0dec -e tiny output.lz0 restored.bin
```

`lz0` accepts `-1..-9`, `--raw`, `--c-header` (`--embed`), `--name <ident>`, `--max-out <size>`, `-f`/`--force`, `-k`/`--keep`, and `-q`/`--quiet` (use `-` for stdin/stdout).

### Install via Package Managers
- **Homebrew**: `brew tap seb3773/tap && brew install lz0`
- **Rust (`crates.io`)**: `lz0-dec = "0.9"` (`#![no_std]` decoder) / `lz0 = "0.9"` (encoder + decoder)
- **npm (JS + WASM codec)**: `npm install @seb3773/lz0`
- **PyPI (pure-Python codec + inspector)**: `pip install lz0-dec`
- **Go (`CGO_ENABLED=0`, pure-Go codec)**: `go get github.com/seb3773/lz0/go@main`

Details and C/CMake/`pkg-config`/single-header guides: [docs/PACKAGING.md](docs/PACKAGING.md).

---

## Library Usage (`lz0.h`)

```c
#include "lz0.h"

lz0_config cfg;
lz0_config_level(&cfg, 6); /* thread-safe isolated config */

unsigned char *compressed = NULL;
size_t comp_size = 0;
if (lz0_compress_container(in, in_size, &compressed, &comp_size, &cfg, NULL) != 0) {
    /* error */
}

int64_t n = lz0_decompress_container(compressed, comp_size, out, out_cap);
free(compressed);
```

For minimal decoder-only embedding, use [lz0/lz0dec_min.h](lz0/lz0dec_min.h) (`#define LZ0DEC_IMPLEMENTATION`) or any of the assembly engines documented in [docs/DECODERS.md](docs/DECODERS.md).

---

## Encoder Presets (`-1..-9`)

| Levels | Search & Parser | Characteristics |
|---|---|---|
| `1` | Streaming greedy (`compress_fast_greedy`), 2-slot hash, no SA | Ultra-low heap (`1.01–3.95 B/B`), `~78 ms` on 19-file corpus |
| `2` | SDP (`K=2`), hash chain 4, no SA | Fast mid-tier (`48.81%`) |
| `3` | SDP (`K=2`), hash chain 4, `sa_win=4` | Introduces SA-IS suffix array (`46.21%`) |
| `4–6` | SDP (`K=2`), depth `6–8` BT + adaptive SA (`sa_win=0..4`), Pareto pruning | **Level 6 default**: `44.56%`, `3.7 s` on 5.86 MiB |
| `7–8` | Ultra SoA (`K=8..12`), depth `8–10` BT + `sa_win=4..8` | Balanced high-ratio steps (`44.03%` / `43.87%`) |
| `9` | Ultra tiered-SoA (`K=48`, `ultra_margin=8`), depth-24 BT + `sa_win=16` | Maximum ratio (`43.46%`), falls back to SDP above `16 MiB` |

Every 16 KiB window runs an independent entropy/stride/period classification for incompressible bailout (`star.png` stays `100.00%` / `+5 B` across `-1..-9` at ~`480–510 MB/s`). Architecture details: [docs/LZ0_ENCODER.md](docs/LZ0_ENCODER.md).

---

## Results Summary

Measured on Core i3-9100 (Linux x86-64, GCC `-O3`); full tables, extended corpus, ARM64/RV64/Rust/JS/WASM throughput, and peak memory are in [docs/BENCHMARKS.md](docs/BENCHMARKS.md):

| Set | Raw | LZ4 | LZ4HC -9 | LZ0 -1 | LZ0 -6 | LZ0 -9 |
|---|---:|---:|---:|---:|---:|---:|
| 19 files | 5,861,382 B | 64.43% | 53.46% | 53.47% | **44.56%** | **43.46%** |
| 8 concatenated blobs | 16,252,928 B | 80.85% | 75.82% | — | **67.46%** | **67.06%** |

`lz0dec_fast` (x86-64) reaches **402–1,316 MB/s** on text and binaries (multi-GB/s on pre-compressed media), while standalone decoders range from **117 B** (8086) and **160 B / 248 B** (Cortex-M0+ Thumb-1) to **2.9–3.3 KiB** (64-bit `fast` ASM).

---

## Documentation & Tests

- **Format & Decoder Spec**: [docs/LZ0_FORMAT.md](docs/LZ0_FORMAT.md) · [docs/LZ0_DECODER_SPEC.md](docs/LZ0_DECODER_SPEC.md)
- **Encoder & Benchmarks**: [docs/LZ0_ENCODER.md](docs/LZ0_ENCODER.md) · [docs/BENCHMARKS.md](docs/BENCHMARKS.md)
- **Decoders & Language Ports**: [docs/DECODERS.md](docs/DECODERS.md) (C, ASM, Rust, Go, Python, Pascal, JS, WASM)
- **Packaging & Embedding**: [docs/PACKAGING.md](docs/PACKAGING.md)

```bash
make test            # host unit, bounds, limits, vectors, c89_min, guard-page, SIMD, ultra16, quick bench
make enc_tiers       # AVX2 / SSE2 / C bit-exact parity
make sanitize        # ASan + UBSan suite
make test_arm64      # QEMU AArch64 tests
make test_riscv64    # QEMU RV64GC + RVV tests
make test_riscv32    # QEMU RV32IC tests
make test_armv6m     # QEMU ARMv6-M (Cortex-M0+ Thumb-1) tests
make test_z80        # z80asm + cycle-accurate Z80 interpreter
make test_rust       # Rust #![no_std] + PROT_NONE guard-page parity
make test_go         # pure-Go codec (safe/fast dec, enc 1..9) + C parity
make test_python     # pure-Python codec + C parity
make test_pascal     # Free Pascal / Delphi codec + C parity (-Cr -Co -Ct -gh)
make test_js         # Node JS decoder suite + C parity
make test_wasm       # Freestanding WASM32 codec parity & leak checks
```

## License

MIT. Copyright (c) 2026 seb3773. See [LICENSE](LICENSE).  
The choice of a trivial decoder and Elias gamma integers follows ZX0 by Einar Saukas.  
The benchmark-only comparison sources in `zx0_compressor/` and `zx0_decompressor/` are Copyright (c) 2021 Einar Saukas under the BSD-3-Clause license; they are not linked into `liblz0`, `lz0`, or `lz0dec`.  
Thanks to [@roytam1](https://github.com/roytam1) (`roytam1/gmbxwc`) for motivating zero-dependency pure-Python encoding in [python/lz0.py](python/lz0.py).
