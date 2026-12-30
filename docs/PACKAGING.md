# Packaging & Multi-Ecosystem Integration

LZ0 provides first-class packages and build definitions across C/C++, Homebrew, Rust, Go, JavaScript/WASM, Python, and Free Pascal/Delphi.

---

## C / C++

### 1. System Install (`make install` + `pkg-config`)
```bash
make install PREFIX=/usr/local   # installs lz0/lz0dec CLIs, liblz0.a, liblz0dec.a, headers, and lz0.pc
cc app.c $(pkg-config --cflags --libs lz0) -o app
```

### 2. CMake (`FetchContent`, `add_subdirectory`, or `find_package`)
[CMakeLists.txt](../CMakeLists.txt) exports `lz0::lz0` (compressor + library decoder) and `lz0::lz0dec` (standalone C/ASM decoders), plus `lz0Config.cmake` and `lz0.pc`:

```cmake
find_package(lz0 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE lz0::lz0 lz0::lz0dec)
```

See [examples/minimal_embed.c](../examples/minimal_embed.c) for a minimal complete example.

### 3. Single-Header Decoder / CLI Embedded Headers
- Drop [lz0/lz0dec_min.h](../lz0/lz0dec_min.h) directly into any C/C++ project with `#define LZ0DEC_IMPLEMENTATION` in one translation unit (zero dependencies, zero heap). Optional `#define LZ0DEC_STATIC` marks helpers `static`, and `#define LZ0DEC_NO_INT64` builds `lz0dec_min()` in strict ANSI C89 without `<stdint.h>` or 64-bit integer types (validated via `make c89_min`).
- Or generate ready-to-compile C arrays straight from the CLI (for firmware/boot paths):
  ```bash
  ./bin/lz0 c --raw --c-header --name=fw_blob firmware.bin fw_blob_lz0.h
  ```

---

## Homebrew (macOS & Linuxbrew)

Maintained in `seb3773/homebrew-tap` (template at [packaging/homebrew/lz0.rb](../packaging/homebrew/lz0.rb)):

```bash
brew tap seb3773/tap
brew install lz0
```

---

## Rust (`crates.io` — `lz0` & `lz0-dec`)

Two crates cover both full host compression and `#![no_std]` decompression:

1. **`lz0-dec`** ([rust/lz0-dec](../rust/lz0-dec)): zero-allocation, zero-dependency `#![no_std]` decoder (`#![forbid(unsafe_code)]` by default, optional `fast` feature).
2. **`lz0`** + **`lz0-sys`** ([rust/lz0](../rust/lz0), [rust/lz0-sys](../rust/lz0-sys)): safe full codec (C/SIMD encoder compiled via `cc` + `lz0-dec` decompression, ideal for host tools or compressing assets in `build.rs`).

```toml
# Decoder only (bare-metal / #![no_std] friendly):
[dependencies]
lz0-dec = "0.9"
# lz0-dec = { version = "0.9", features = ["fast"] }

# Full encoder + decoder (requires C compiler via cc):
# lz0 = "0.9"
```

```rust
// Full encode + decode (`lz0`):
let compressed = lz0::compress(data, 6)?;
let restored = lz0::decompress(&compressed)?;

// Zero-alloc #![no_std] decode (`lz0-dec`):
use lz0_dec::{container_uncompressed_size, decode_container};
let expected = container_uncompressed_size(container)?;
let mut out = vec![0u8; expected];
let written = decode_container(container, &mut out)?;
```

```bash
cargo test --manifest-path rust/Cargo.toml --workspace --all-features
make test_rust
```

---

## Go (`CGO_ENABLED=0` — `github.com/seb3773/lz0/go`)

Zero-dependency, pure-Go (no `unsafe`) codec for both raw v0.1 streams and `LZ01` containers: safe and 64-bit window fast zero-allocation decoders (`Decode`, `DecodeContainer`, `DecodeFast`, `DecodeContainerFast`), plus a native encoder (`EncodeRaw`, `EncodeContainer`, `Encode`, levels `1..9`).

```bash
go get github.com/seb3773/lz0/go@main
```

```go
import lz0dec "github.com/seb3773/lz0/go"

// Pure-Go encode (levels 1..9; LZ01 container, raw, or raw flag):
containerBytes, err := lz0dec.EncodeContainer(plain, 6)
rawPayload, err := lz0dec.EncodeRaw(plain, 9)
encoded, err := lz0dec.Encode(plain, false, 6)

// Zero-allocation decode into caller buffer (exact or 64-bit window fast engine):
n, err := lz0dec.Decode(dst, rawPayload)
n, err = lz0dec.DecodeContainer(dst, containerBytes)
n, err = lz0dec.DecodeFast(dst, rawPayload)
n, err = lz0dec.DecodeContainerFast(dst, containerBytes)

// Allocating convenience wrapper for LZ01 containers:
restored, err := lz0dec.Decompress(containerBytes)
```

```bash
make test_go
```

---

## JavaScript / TypeScript / WebAssembly (`npm` — `@seb3773/lz0`)

```bash
npm install @seb3773/lz0
```

- **Pure JS zero-allocation decoder** (`@seb3773/lz0`, [js/lz0dec.mjs](../js/lz0dec.mjs) + [js/lz0dec.d.ts](../js/lz0dec.d.ts)):
  ```javascript
  import { decode, decodeContainer, containerUncompressedSize } from "@seb3773/lz0";

  const out = new Uint8Array(containerUncompressedSize(lz0Bytes));
  const size = decodeContainer(lz0Bytes, out);
  ```
- **Freestanding WASM32 full codec** (`@seb3773/lz0/wasm`, `154.9 KiB` raw / `49.4 KiB` gzipped, [wasm/lz0.mjs](../wasm/lz0.mjs) + [wasm/lz0.d.ts](../wasm/lz0.d.ts)):
  ```javascript
  import { LZ0 } from "@seb3773/lz0/wasm";

  const lz0 = await LZ0.create();
  const compressed = lz0.encode(rawBytes, { level: 6 }); // LZ01 container (or container: false)
  const restored = lz0.decode(compressed);
  ```

---

## Python (`PyPI` — `lz0-dec`)

Pure-Python zero-dependency reference encoder, decoder, and token-level stream inspector ([python/lz0.py](../python/lz0.py), [python/pyproject.toml](../python/pyproject.toml)):

```bash
pip install lz0-dec
```

```bash
lz0-py encode input.bin sample.lz0
lz0-py inspect sample.lz0 --bits --summary
lz0-py decode sample.lz0 out.bin
```

---

## Free Pascal / Delphi (`pascal/lz0.pas`)

Zero-dependency standalone Pascal unit compatible with Free Pascal 3.2+, Lazarus, and Delphi XE+ ([pascal/lz0.pas](../pascal/lz0.pas), [pascal/README.md](../pascal/README.md)):

- `Lz0DecompressRawBuf` / `Lz0DecompressContainerBuf`: zero-allocation pointer API matching `lz0dec_ref.c`.
- `Lz0Encode` / `Lz0Decode`: managed `TBytes` API with levels `1..9` and `LZ01` / raw support.

```bash
make test_pascal
```

