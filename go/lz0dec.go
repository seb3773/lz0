// Package lz0dec implements a zero-allocation, zero-dependency decoder for
// the LZ0 v0.1 raw bitstream and the 8-byte "LZ01" container format.
package lz0dec

import (
	"encoding/binary"
	"errors"
)

const (
	containerMagic = "LZ01"
	maxElias       = 1 << 30
	maxInt         = int(^uint(0) >> 1)
)

var (
	// ErrEmptyInput indicates an empty raw stream or mismatched container payload.
	ErrEmptyInput = errors.New("lz0dec: empty input stream")
	// ErrEmptyOutput indicates a zero-length destination buffer for a non-empty stream.
	ErrEmptyOutput = errors.New("lz0dec: empty output buffer")
	// ErrTruncatedInput indicates the stream ended before EOF or expected literal/offset bytes.
	ErrTruncatedInput = errors.New("lz0dec: truncated input stream")
	// ErrInvalidOffset indicates a zero, out-of-range, or overflowing match offset.
	ErrInvalidOffset = errors.New("lz0dec: invalid match offset")
	// ErrOutputTooSmall indicates the destination buffer cannot hold the decoded output.
	ErrOutputTooSmall = errors.New("lz0dec: output buffer too small")
	// ErrLengthOverflow indicates an Elias gamma integer exceeded addressable int range.
	ErrLengthOverflow = errors.New("lz0dec: length overflow")
	// ErrInvalidContainer indicates a missing or corrupt LZ01 container header.
	ErrInvalidContainer = errors.New("lz0dec: invalid LZ01 container header")
)

type bitReader struct {
	src  []byte
	pos  int
	mask byte
	val  byte
}

func (br *bitReader) readByte() (byte, error) {
	if br.pos >= len(br.src) {
		return 0, ErrTruncatedInput
	}
	b := br.src[br.pos]
	br.pos++
	return b, nil
}

func (br *bitReader) readBit() (int, error) {
	br.mask >>= 1
	if br.mask == 0 {
		b, err := br.readByte()
		if err != nil {
			return 0, err
		}
		br.val = b
		br.mask = 128
	}
	if br.val&br.mask != 0 {
		return 1, nil
	}
	return 0, nil
}

func (br *bitReader) readElias(inverted int) (int, error) {
	value := 1
	for {
		b, err := br.readBit()
		if err != nil {
			return 0, err
		}
		if b != 0 {
			return value, nil
		}
		p, err := br.readBit()
		if err != nil {
			return 0, err
		}
		if value >= maxElias>>1 {
			return 0, ErrLengthOverflow
		}
		value = (value << 1) | (p ^ inverted)
	}
}

func (br *bitReader) readLenNew() (int, error) {
	b2, err := br.readBit()
	if err != nil {
		return 0, err
	}
	b1, err := br.readBit()
	if err != nil {
		return 0, err
	}
	b0, err := br.readBit()
	if err != nil {
		return 0, err
	}
	x := (b2 << 2) | (b1 << 1) | b0
	if x < 7 {
		return x + 2, nil
	}
	n, err := br.readElias(0)
	if err != nil {
		return 0, err
	}
	if n > maxInt-8 {
		return 0, ErrLengthOverflow
	}
	return n + 8, nil
}

func copyMatch(dst []byte, outPos, offset, length int) (int, error) {
	if offset <= 0 || offset > outPos {
		return 0, ErrInvalidOffset
	}
	if length > len(dst)-outPos {
		return 0, ErrOutputTooSmall
	}
	if length == 0 {
		return outPos, nil
	}
	// First copy min(offset, length) bytes from already-decoded history;
	// if length > offset, double the copied prefix inside dst[outPos:].
	copied := copy(dst[outPos:outPos+length], dst[outPos-offset:outPos])
	for copied < length {
		copied += copy(dst[outPos+copied:outPos+length], dst[outPos:outPos+copied])
	}
	return outPos + length, nil
}

// Decode decompresses a raw LZ0 v0.1 stream from src into dst without heap
// allocations and returns the number of uncompressed bytes written.
// dst and src must not overlap.
func Decode(dst, src []byte) (int, error) {
	if len(src) == 0 {
		return 0, ErrEmptyInput
	}
	if len(dst) == 0 {
		return 0, ErrEmptyOutput
	}

	br := bitReader{src: src}
	lastOffset := 1
	outPos := 0

	for {
		litLen, err := br.readElias(0)
		if err != nil {
			return 0, err
		}
		if litLen > len(dst)-outPos {
			return 0, ErrOutputTooSmall
		}
		if litLen > len(br.src)-br.pos {
			return 0, ErrTruncatedInput
		}
		copy(dst[outPos:outPos+litLen], br.src[br.pos:br.pos+litLen])
		br.pos += litLen
		outPos += litLen

		bit, err := br.readBit()
		if err != nil {
			return 0, err
		}
		if bit == 0 {
			length, err := br.readElias(0)
			if err != nil {
				return 0, err
			}
			outPos, err = copyMatch(dst, outPos, lastOffset, length)
			if err != nil {
				return 0, err
			}
			next, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if next == 0 {
				continue
			}
		}

		for {
			cont, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if cont == 0 {
				return outPos, nil
			}
			msb, err := br.readElias(1)
			if err != nil {
				return 0, err
			}
			t, err := br.readByte()
			if err != nil {
				return 0, err
			}
			if uint64(msb) > (^uint64(0))>>8 {
				return 0, ErrInvalidOffset
			}
			off64 := (uint64(msb) << 8) - uint64(t)
			if off64 == 0 || off64 > uint64(outPos) {
				return 0, ErrInvalidOffset
			}
			lastOffset = int(off64)

			length, err := br.readLenNew()
			if err != nil {
				return 0, err
			}
			outPos, err = copyMatch(dst, outPos, lastOffset, length)
			if err != nil {
				return 0, err
			}
			afterMatch, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if afterMatch == 0 {
				break
			}
		}
	}
}

// ContainerUncompressedSize inspects the 8-byte "LZ01" header and returns the
// declared uncompressed size.
func ContainerUncompressedSize(src []byte) (int, error) {
	if len(src) < 8 || string(src[:4]) != containerMagic {
		return 0, ErrInvalidContainer
	}
	sz := binary.LittleEndian.Uint32(src[4:8])
	if uint64(sz) > uint64(maxInt) {
		return 0, ErrLengthOverflow
	}
	return int(sz), nil
}

// DecodeContainer decompresses an "LZ01" container (8-byte header + raw
// stream) into dst without heap allocations. Empty containers (declared size 0
// and empty payload) return (0, nil) even when dst is empty.
func DecodeContainer(dst, src []byte) (int, error) {
	expected, err := ContainerUncompressedSize(src)
	if err != nil {
		return 0, err
	}
	payload := src[8:]
	if expected == 0 {
		if len(payload) != 0 {
			return 0, ErrInvalidContainer
		}
		return 0, nil
	}
	if len(dst) < expected {
		return 0, ErrOutputTooSmall
	}
	written, err := Decode(dst[:expected], payload)
	if err != nil {
		return 0, err
	}
	if written != expected {
		return 0, ErrInvalidContainer
	}
	return written, nil
}

// Decompress allocates an exact output slice from the "LZ01" header and
// returns the decoded bytes.
func Decompress(src []byte) ([]byte, error) {
	expected, err := ContainerUncompressedSize(src)
	if err != nil {
		return nil, err
	}
	if expected == 0 {
		if len(src) != 8 {
			return nil, ErrInvalidContainer
		}
		return []byte{}, nil
	}
	dst := make([]byte, expected)
	if _, err := DecodeContainer(dst, src); err != nil {
		return nil, err
	}
	return dst, nil
}
