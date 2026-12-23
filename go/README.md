# lz0dec (Go)

Zero-dependency pure-Go codec (`CGO_ENABLED=0`) for the **LZ0 v0.1** bitstream and **LZ01** container format (zero-allocation safe & fast decoders + native encoder levels `1..9`).

## Installation

```bash
go get github.com/seb3773/lz0/go
```

## Usage

```go
package main

import (
	"fmt"
	lz0dec "github.com/seb3773/lz0/go"
)

func main() {
	// Pure-Go encode (levels 1..9; LZ01 container or raw=true):
	//   cont, err := lz0dec.EncodeContainer(plain, 6)
	//   raw, err := lz0dec.EncodeRaw(plain, 9)
	// Zero-allocation decode (exact or 64-bit window fast engine):
	//   n, err := lz0dec.Decode(dst, raw)
	//   n, err := lz0dec.DecodeFast(dst, raw)
	//   n, err := lz0dec.DecodeContainerFast(dst, cont)
	// Or allocating helper for LZ01 containers:
	//   plain, err := lz0dec.Decompress(cont)
	_ = fmt.Sprint(lz0dec.ErrInvalidContainer)
}
```

## Tests & Fuzzing

```bash
cd go
go test -v ./...
go test -race ./...
go test -fuzz=FuzzDecode -fuzztime=5s
```
