# LZ0 Decoders & Language Implementations

Every LZ0 decoder implements the same bitstream v0.1 ([LZ0_FORMAT.md](LZ0_FORMAT.md), [LZ0_DECODER_SPEC.md](LZ0_DECODER_SPEC.md)), requires zero dynamic memory allocation, and is verified against `lz0dec_ref` / `lz0dec_min` with `PROT_NONE` guard pages on both input and output buffers (or memory-mapped guard bounds in interpreters).

---

## C & Assembly Decoders

| File | Role / Contract | Code Size (`.text`) |
|---|---|---|
| `lz0/lz0_decompress.c` | Library decoder (`lz0_decompress_to`, `lz0_decompress_ex`, `lz0_decompress_container`) | — |
| `lz0/lz0dec_ref.c` | Educational C reference matching `LZ0_FORMAT.md` | — |
| `lz0/lz0dec_min.c` / `lz0dec_min.h` | Compact portable C function (single-header `#define LZ0DEC_IMPLEMENTATION`; strict C89 32-bit mode via `LZ0DEC_NO_INT64`, `make c89_min`) | 1,086 B (`x86-64`) / 1,004 B (`ARM64`) / 782 B (`RV64`) / 988 B (`ARMv6-M`) at `-Os` |
| `lz0/lz0dec_ultra_tiny_x86_16.S` | 16-bit 8086 real-mode bootsector/COM (`DS:SI` -> `ES:DI`), unchecked trusted stream | **117 B** (raw `.bin`) |
| `lz0/lz0dec_ultra_tiny_z80.S` | Z80 8-bit (`HL` -> `DE`), zero table, 2 B frame (10 B peak), unchecked trusted stream | **200 B** (raw `.bin`) |
| `lz0/lz0dec_tiny_z80.S` | Z80 8-bit (`HL`, `BC`, `DE`, `IX`), zero table, 6 B frame (14 B peak), full checks | **338 B** (raw `.bin`) |
| `lz0/lz0dec_ultra_tiny_armv6m.S` | ARMv6-M / Cortex-M0+ Thumb-1 (`(in, out)`), zero pool, `ldrb`/`strb` only, unchecked trusted stream | **160 B** |
| `lz0/lz0dec_tiny_armv6m.S` | ARMv6-M / Cortex-M0+ Thumb-1, zero pool, `ldrb`/`strb` only, full safety contract | **248 B** |
| `lz0/lz0dec_ultra_tiny_riscv32.S` | RISC-V 32 (`RV32IC`), zero stack, zero unaligned access, unchecked trusted stream | **168 B** |
| `lz0/lz0dec_tiny_riscv32.S` | RISC-V 32 (`RV32IC`), zero stack, zero unaligned access, full safety contract | **298 B** |
| `lz0/lz0dec_ultra_tiny_{x86_64,arm64,riscv64}.S` | 2-arg assembly (`(in, out)`), unchecked trusted stream | **143 B** (`x64`) / **224 B** (`ARM64`) / **188 B** (`RV64`) |
| `lz0/lz0dec_tiny_{x86_64,arm64,riscv64}.S` | Compact assembly with full safety contract | **288 B** (`x64`) / **376 B** (`ARM64`) / **300 B** (`RV64`) |
| `lz0/lz0dec_{x86_64,arm64,riscv64}.S` | Balanced table-free assembly | 1,151 B (`x64`) / 1,296 B (`ARM64`) / 1,056 B (`RV64`) |
| `lz0/lz0dec_fast_{x86_64,arm64,riscv64}.S` | High-throughput dual-engine assembly (branch-free Elias + wide copies + checked tail) | 2,898 B (`x64`) / 2,852 B (`ARM64`) / 3,280 B (`RV64`) |

### Architecture Notes & Verification

- **64-bit servers & desktops (`x86-64`, `AArch64`, `RV64`)**:
  - `lz0dec` defaults to `lz0dec_fast` on Linux, macOS (`x86-64` / `ARM64`), and Windows (`x86-64` falls back safely where ELF-only `fast` is unsupported, or uses Win64-enabled engines).
  - AArch64 and RV64 `ultra_tiny`, `tiny`, and `compact` decoders are pure leaf functions with 0 bytes stack frame (`tiny_x86_64` saves only `rbp`; `ultra_tiny_x86_64` saves `rbx` and `out_start`).
  - Checked via `make test` (`tests/test_guard.c` with `PROT_NONE` pages), `make test_arm64`, and `make test_riscv64`.
- **32-bit Microcontrollers (`RV32IC`, `ARMv6-M / Cortex-M0+`)**:
  - Zero unaligned memory accesses (`lb`/`sb` on RV32IC, `ldrb`/`strb` on ARMv6-M).
  - `ARMv6-M` uses strictly 16-bit Thumb-1 instructions (with intra-file `bl` as the only 32-bit encoding), zero literal pools, and AAPCS-compliant frames (`24 B` tiny, `20 B` ultra_tiny).
  - Checked under QEMU user-mode with real `mmap2` + `mprotect(PROT_NONE)` guard pages via `make test_riscv32` and `make test_armv6m`.
- **8/16-bit Retro Targets (`8086 real-mode`, `Z80`)**:
  - `lz0/lz0dec_ultra_tiny_x86_16.S`: `117 B` flat binary (`DS:SI` -> `ES:DI`), verified in segmented 8086 execution (`DS != ES` and `DS == ES`) via `make ultra16`.
  - `lz0/lz0dec_tiny_z80.S` (`338 B`, 6 B IX frame / 14 B peak stack, `176–247 T/byte`) and `lz0/lz0dec_ultra_tiny_z80.S` (`200 B`, 2 B frame / 10 B peak stack, `95–124 T/byte`): register-level interface documented in `.S` headers, assembled by `z80asm`, and verified via a cycle-accurate guarded Z80 interpreter (`make test_z80`, `712k+` ALU self-checks + `873` stream checks).

---

## Pure Language & WebAssembly Implementations

| Language | Package / Location | Allocations | Capabilities | Verification |
|---|---|---|---|---|
| **Rust** (`#![no_std]`) | `rust/lz0-dec` (`crates.io`: `lz0-dec`) | Zero (`no_std`, no `alloc`) | Safe (`#![forbid(unsafe_code)]`) + opt-in `fast` (`unsafe`) | `make test_rust` (`PROT_NONE` C FFI parity) |
| **Go** (`CGO_ENABLED=0`) | `go/` (`github.com/seb3773/lz0/go`) | Zero (`Decode`, `DecodeFast`, `DecodeContainer*`) | Pure-Go safe & 64-bit window fast decoders + native encoder (`1..9`) | `make test_go` (`go test -race`, `FuzzDecode` parity) |
| **Python** | `python/lz0.py` (`PyPI`: `lz0-dec`) | Standard Python `bytes` | Pure-Python encoder (`-l 1..9`), `BitReader`, token inspector CLI (`lz0-py`), decoder | `make test_python` (`10` test suites + bidirectional C parity) |
| **Free Pascal / Delphi** | `pascal/lz0.pas` | Zero (`Lz0DecompressRawBuf`) or `TBytes` | Pure-Pascal zero-alloc raw/container decoder + native encoder (`1..9`) & `lz0cli.pas` | `make test_pascal` (`-Cr -Co -Ct -gh` heaptrc + bidirectional C parity) |
| **JavaScript / TS** | `js/lz0dec.mjs` (`npm`: `@seb3773/lz0`) | Zero (`Uint8Array` caller buffer) | Strict bounds/overlap checks (`Lz0Error`), `.d.ts` typings | `make test_js`, `make bench_dec_js` |
| **WebAssembly** | `wasm/lz0.wasm` (`npm`: `@seb3773/lz0/wasm`) | Freestanding WASM32 arena | Full C encoder (`-1..-9`) + decoder (`clang --target=wasm32 -nostdlib`) | `make test_wasm`, `make bench_wasm` |

