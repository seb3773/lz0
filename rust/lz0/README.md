# lz0

Safe Rust bindings for the **LZ0 v0.1** lossless compressor (backed by `lz0-sys`) and zero-allocation `#![no_std]` decompressor (backed by `lz0-dec`).

- **Compression**: levels `1..=9` (`compress`, `compress_raw`, `compress_with_stats`, `compress_raw_with_stats`), thread-safe via isolated per-call `lz0_config`.
- **Decompression**: pure-Rust `lz0_dec` (`decompress`, `decompress_raw`, plus re-exported `lz0_dec` and optional `fast-dec` feature).

## Example

```rust
use lz0::{compress, decompress};

let data = b"LZ0 Rust compression roundtrip! ".repeat(16);
let compressed = compress(&data, 6)?;
let restored = decompress(&compressed)?;
assert_eq!(restored, data);
# Ok::<(), Box<dyn std::error::Error>>(())
```

## Build-script (`build.rs`) Workflow for Embedded / MCU Targets

A common pattern is compressing firmware assets in `build.rs` using `lz0` on the host, then embedding the blob with `include_bytes!` and decompressing at runtime on `#![no_std]` targets (Cortex-M0+, RV32, AArch64) with [`lz0-dec`](https://crates.io/crates/lz0-dec).

