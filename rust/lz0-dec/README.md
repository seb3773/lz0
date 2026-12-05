# lz0-dec

Zero-allocation `#![no_std]` decompressor for the **LZ0 v0.1** bitstream and **LZ01** container format.

## Features

- `#![no_std]` compatible (no `alloc` required, MSRV `1.81`).
- `#![forbid(unsafe_code)]` by default (`decode`, `decode_container`, `container_uncompressed_size`).
- Optional `fast` feature for bounds-checked unrolled hot loops (`unsafe` confined to explicit fast paths).
- Bounded error reporting via `DecodeError` on truncated, malformed, or overflowing inputs.

## Installation

```toml
[dependencies]
lz0-dec = "0.9"
# Or for maximum throughput:
# lz0-dec = { version = "0.9", features = ["fast"] }
```

## Quick Example

```rust
use lz0_dec::{container_uncompressed_size, decode, decode_container};

// Decode an LZ01 container
let expected = container_uncompressed_size(container)?;
let mut out = vec![0u8; expected];
let written = decode_container(container, &mut out)?;
assert_eq!(written, expected);

// Or decode a raw LZ0 v0.1 stream directly into a preallocated buffer
let written_raw = decode(raw_stream, &mut out)?;
```

