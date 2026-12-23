package lz0dec

import (
	"encoding/binary"
	"errors"
	"math"
	"math/bits"
)

// ErrInvalidLevel indicates a compression level outside the supported 1..9 range.
var ErrInvalidLevel = errors.New("lz0dec: compression level must be in 1..9")

var levelMaxChain = [10]int{0, 16, 32, 64, 128, 192, 256, 512, 768, 1024}

type bitWriter struct {
	buf     []byte
	ctrlPos int
	mask    byte
}

func (bw *bitWriter) writeBit(b int) {
	if bw.mask == 0 {
		bw.ctrlPos = len(bw.buf)
		bw.buf = append(bw.buf, 0)
		bw.mask = 128
	}
	if b != 0 {
		bw.buf[bw.ctrlPos] |= bw.mask
	}
	bw.mask >>= 1
}

func (bw *bitWriter) writeByte(b byte) {
	bw.buf = append(bw.buf, b)
}

func (bw *bitWriter) writeBytes(p []byte) {
	bw.buf = append(bw.buf, p...)
}

func (bw *bitWriter) writeElias(v, inverted int) error {
	if v < 1 || v >= maxElias {
		return ErrLengthOverflow
	}
	k := bits.Len(uint(v)) - 1
	for shift := k - 1; shift >= 0; shift-- {
		bw.writeBit(0)
		bw.writeBit(((v >> shift) & 1) ^ inverted)
	}
	bw.writeBit(1)
	return nil
}

func (bw *bitWriter) writeLenNew(length int) error {
	v := length - 1
	if v <= 7 {
		x := v - 1
		bw.writeBit((x >> 2) & 1)
		bw.writeBit((x >> 1) & 1)
		bw.writeBit(x & 1)
		return nil
	}
	bw.writeBit(1)
	bw.writeBit(1)
	bw.writeBit(1)
	return bw.writeElias(v-7, 0)
}

func hash3Slot(src []byte, pos int, hashMask, hashShift uint32) uint32 {
	v := uint32(src[pos]) | (uint32(src[pos+1]) << 8) | (uint32(src[pos+2]) << 16)
	return ((v * 0x9E3779B1) >> hashShift) & hashMask
}

// EncodeRaw compresses non-empty src into a raw LZ0 v0.1 bitstream.
// Supported compression levels are 1 (fastest greedy) through 9 (deep lazy search).
func EncodeRaw(src []byte, level int) ([]byte, error) {
	if level < 1 || level > 9 {
		return nil, ErrInvalidLevel
	}
	n := len(src)
	if n == 0 {
		return nil, ErrEmptyInput
	}

	maxChain := levelMaxChain[level]
	useLazy := level >= 2
	const maxTokLen = maxElias - 1

	hashBits := uint(12)
	for hashBits < 17 && (1<<hashBits) < n {
		hashBits++
	}
	hashSize := 1 << hashBits
	hashMask := uint32(hashSize - 1)
	hashShift := uint32(32 - hashBits)

	heads := make([]int32, hashSize)
	for i := range heads {
		heads[i] = -1
	}
	prev := make([]int32, n)
	for i := range prev {
		prev[i] = -1
	}

	insertPos := func(idx int) {
		if idx+3 <= n {
			slot := hash3Slot(src, idx, hashMask, hashShift)
			prev[idx] = heads[slot]
			heads[slot] = int32(idx)
		}
	}

	findMatch := func(idx int) (int, int) {
		if idx+3 > n {
			return 0, 0
		}
		slot := hash3Slot(src, idx, hashMask, hashShift)
		cand := heads[slot]
		limit := n - idx
		if limit > maxTokLen {
			limit = maxTokLen
		}
		bestLen := 0
		bestOff := 0
		chain := 0
		b0, b1, b2 := src[idx], src[idx+1], src[idx+2]
		for cand >= 0 && chain < maxChain {
			c := int(cand)
			if bestLen > 0 && src[c+bestLen] != src[idx+bestLen] {
				cand = prev[c]
				chain++
				continue
			}
			if src[c] == b0 && src[c+1] == b1 && src[c+2] == b2 {
				curLen := 3
				for curLen < limit && src[c+curLen] == src[idx+curLen] {
					curLen++
				}
				if curLen > bestLen {
					off := idx - c
					if ((off-1)>>8)+1 < maxElias {
						bestLen = curLen
						bestOff = off
						if bestLen >= limit {
							break
						}
					}
				}
			}
			cand = prev[c]
			chain++
		}
		return bestLen, bestOff
	}

	lastMatchLen := func(idx, off int) int {
		if off < 1 || off > idx {
			return 0
		}
		c := idx - off
		limit := n - idx
		if limit > maxTokLen {
			limit = maxTokLen
		}
		curLen := 0
		for curLen < limit && src[c+curLen] == src[idx+curLen] {
			curLen++
		}
		return curLen
	}

	bw := bitWriter{
		buf:     make([]byte, 0, n+16),
		ctrlPos: -1,
	}
	const (
		prevNone = 0
		prevLit  = 1
		prevLast = 2
		prevNew  = 3
	)
	prevKind := prevNone
	emitLit := func(start, end int) error {
		for start < end {
			chunk := end - start
			if chunk > maxTokLen {
				chunk = maxTokLen
			}
			if prevKind != prevNone {
				bw.writeBit(0)
			}
			if err := bw.writeElias(chunk, 0); err != nil {
				return err
			}
			bw.writeBytes(src[start : start+chunk])
			prevKind = prevLit
			start += chunk
		}
		return nil
	}

	lastOff := 1
	pos := 0
	litStart := 0

	for pos < n {
		bestLen, bestOff := findMatch(pos)
		ll := lastMatchLen(pos, lastOff)
		canLast := prevKind == prevLit || litStart < pos
		useLast := false

		if canLast && ll >= 1 && (bestLen < 3 || ll >= bestLen-1) {
			bestLen, bestOff, useLast = ll, lastOff, true
		} else if !canLast && ll >= 2 && (ll >= 3 || lastOff <= 256) && ll >= bestLen {
			bestLen, bestOff = ll, lastOff
		}

		if bestLen < 2 && !useLast {
			insertPos(pos)
			pos++
			continue
		}

		insertPos(pos)
		// Do not defer a 1-byte MatchLast: 2 bits + chained token beats a literal byte + token.
		if useLazy && pos+1 < n && !(useLast && bestLen == 1) {
			nextLen, _ := findMatch(pos + 1)
			nextLL := lastMatchLen(pos+1, lastOff)
			if nextLL >= 1 && (nextLen < 3 || nextLL >= nextLen-1) {
				margin := 0
				if useLast {
					margin = 1
				}
				if nextLL > bestLen+margin {
					pos++
					continue
				}
			} else {
				margin := 1
				if useLast {
					margin = 2
				}
				if nextLen > bestLen+margin {
					pos++
					continue
				}
			}
		}

		if litStart < pos {
			if err := emitLit(litStart, pos); err != nil {
				return nil, err
			}
		}

		if useLast && prevKind == prevLit {
			bw.writeBit(0)
			if err := bw.writeElias(bestLen, 0); err != nil {
				return nil, err
			}
			prevKind = prevLast
		} else {
			bw.writeBit(1)
			bw.writeBit(1)
			msb := ((bestOff - 1) >> 8) + 1
			if err := bw.writeElias(msb, 1); err != nil {
				return nil, err
			}
			bw.writeByte(byte(255 - ((bestOff - 1) & 255)))
			if err := bw.writeLenNew(bestLen); err != nil {
				return nil, err
			}
			lastOff = bestOff
			prevKind = prevNew
		}

		endIns := pos + bestLen
		for p := pos + 1; p < endIns; p++ {
			insertPos(p)
		}
		pos = endIns
		litStart = pos
	}

	if litStart < pos {
		if err := emitLit(litStart, pos); err != nil {
			return nil, err
		}
	}
	bw.writeBit(1)
	bw.writeBit(0)
	return bw.buf, nil
}

// EncodeContainer compresses src into an 8-byte "LZ01" container followed by
// the raw LZ0 v0.1 stream. Empty input produces the 8-byte empty LZ01 header.
func EncodeContainer(src []byte, level int) ([]byte, error) {
	if level < 1 || level > 9 {
		return nil, ErrInvalidLevel
	}
	if uint64(len(src)) > math.MaxUint32 {
		return nil, ErrLengthOverflow
	}
	if len(src) == 0 {
		out := make([]byte, 8)
		copy(out[:4], containerMagic)
		return out, nil
	}
	payload, err := EncodeRaw(src, level)
	if err != nil {
		return nil, err
	}
	out := make([]byte, 8+len(payload))
	copy(out[:4], containerMagic)
	binary.LittleEndian.PutUint32(out[4:8], uint32(len(src)))
	copy(out[8:], payload)
	return out, nil
}

// Encode compresses src as an "LZ01" container (default) or a raw LZ0 v0.1
// stream when raw is true.
func Encode(src []byte, raw bool, level int) ([]byte, error) {
	if raw {
		return EncodeRaw(src, level)
	}
	return EncodeContainer(src, level)
}

