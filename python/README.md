# lz0-dec (Python)

Zero-dependency pure-Python reference encoder, decoder, and token-level stream inspector for the **LZ0 v0.1** bitstream and **LZ01** container format.

## Installation

```bash
pip install lz0-dec
# Or directly from the repository:
pip install "./python"
```

## Library Usage

```python
import lz0

# Encode to an LZ01 container or a raw v0.1 stream (pure Python, levels 1..9)
compressed = lz0.encode(b"hello hello hello!", level=6)
raw_stream = lz0.encode(b"hello hello hello!", raw=True, level=6)

# Decode an LZ01 container (auto-detected) or raw stream
raw_data = lz0.decode(compressed)
raw_only = lz0.decode_raw(raw_stream)

# Inspect every decoded token
tokens = []
lz0.decode(compressed, on_token=tokens.append)
for tok in tokens[:10]:
    print(tok)
```

## CLI Codec & Inspector

```bash
lz0-py encode input.bin sample.lz0
lz0-py encode --raw -l 6 input.bin sample.raw
lz0-py inspect sample.lz0 --bits --summary
lz0-py decode sample.lz0 restored.bin
```

*Note: Pure-Python encoding support was motivated by [@roytam1](https://github.com/roytam1) (`roytam1/gmbxwc`'s standalone Python blob packer showing the usefulness of a zero-dependency pure-Python encoder in build scripts).*

