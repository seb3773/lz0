# lz0dec (Go)

Zero-dependency, zero-allocation pure-Go decoder (`CGO_ENABLED=0`) for the **LZ0 v0.1** bitstream and **LZ01** container format.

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
	// Zero-allocation decode into a caller-supplied buffer:
	//   n, err := lz0dec.Decode(dst, rawPayload)
	//   n, err := lz0dec.DecodeContainer(dst, lz01Container)
	// Or allocating helper for LZ01 containers:
	//   plain, err := lz0dec.Decompress(lz01Container)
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
