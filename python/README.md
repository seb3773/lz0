# lz0-dec (Python)

Zero-dependency pure-Python reference decoder and token-level stream inspector for the **LZ0 v0.1** bitstream and **LZ01** container format.

## Installation

```bash
pip install lz0-dec
# Or directly from the repository:
pip install "./python"
```

## Library Usage

```python
import lz0

# Decode an LZ01 container (auto-detected) or raw stream
raw_data = lz0.decode(container_bytes)
raw_only = lz0.decode_raw(raw_bytes)

# Inspect every decoded token
tokens = []
lz0.decode(container_bytes, on_token=tokens.append)
for tok in tokens[:10]:
    print(tok)
```

## CLI Inspector / Decoder

```bash
lz0-py inspect sample.lz0 --bits --summary
lz0-py decode sample.lz0 restored.bin
```

