package lz0dec

import (
	"encoding/binary"
	"math/bits"
)

const (
	safeEntryLiteral = iota
	safeEntryAfterLit
	safeEntryMatchLastBody
	safeEntryNewLoop
	safeEntryMatchNewBody
	safeEntryMatchNewLen
	safeEntryMatchNewLenTail
)

// loadWindow loads 64 MSB-first bits from leftover ++ src[ip:ip+8].
// Caller guarantees ip+8 <= len(src) and q <= 7.
func loadWindow(src []byte, ip int, leftover uint64, q uint) uint64 {
	rem := q ^ 7
	raw := binary.BigEndian.Uint64(src[ip : ip+8])
	return leftover | (raw >> rem)
}

func commitWindow(ip *int, q *uint, leftover *uint64, window uint64) {
	*ip += int(*q >> 3)
	qn := *q & 7
	*q = qn
	if qn == 7 {
		*leftover = 0
	} else {
		*leftover = window & (^uint64(0) << (57 + qn))
	}
}

func ensureWindow(src []byte, ip *int, q *uint, leftover *uint64, window *uint64) bool {
	if *q <= 28 {
		return true
	}
	commitWindow(ip, q, leftover, *window)
	if len(src)-*ip < 8 {
		return false
	}
	*window = loadWindow(src, *ip, *leftover, *q)
	return true
}

func eliasFast(window *uint64, q *uint, inverted int) (int, bool) {
	w := *window
	if int64(w) < 0 {
		*window = w << 1
		*q++
		return 1, true
	}
	ctrl := w & 0xAAAAAAAAAAAAAAAA
	lz := bits.LeadingZeros64(ctrl)
	if lz == 2 {
		p := int((w >> 62) & 1)
		*window = w << 3
		*q += 3
		return 2 | (p ^ inverted), true
	}
	if lz > 30 {
		return 0, false
	}
	v := uint32(w>>(64-uint(lz))) & 0x55555555
	v = (v | (v >> 1)) & 0x33333333
	v = (v | (v >> 2)) & 0x0F0F0F0F
	v = (v | (v >> 4)) & 0x00FF00FF
	v = (v | (v >> 8)) & 0x0000FFFF
	n := uint(lz >> 1)
	payload := int(v)
	if inverted != 0 {
		payload ^= (1 << n) - 1
	}
	consumed := uint(lz + 1)
	*window = w << consumed
	*q += consumed
	return (1 << n) | payload, true
}

func toBitReader(src []byte, ip int, leftover uint64, q uint) bitReader {
	if q >= 7 {
		return bitReader{src: src, pos: ip, mask: 1, val: 0}
	}
	k := 7 - q
	return bitReader{
		src:  src,
		pos:  ip,
		mask: byte(1 << k),
		val:  byte(leftover >> (64 - k)),
	}
}

func copyMatchFast(dst []byte, outPos, outFastEnd, offset, length int) (int, error) {
	if offset <= 0 || offset > outPos {
		return 0, ErrInvalidOffset
	}
	if length > len(dst)-outPos {
		return 0, ErrOutputTooSmall
	}
	if outPos <= outFastEnd && outPos+length <= outFastEnd {
		srcPos := outPos - offset
		if offset >= 16 {
			d := dst[outPos : outPos+16]
			s := dst[srcPos : srcPos+16]
			binary.LittleEndian.PutUint64(d[0:8], binary.LittleEndian.Uint64(s[0:8]))
			binary.LittleEndian.PutUint64(d[8:16], binary.LittleEndian.Uint64(s[8:16]))
			if length > 16 {
				for cur := 16; cur < length; cur += 16 {
					d = dst[outPos+cur : outPos+cur+16]
					s = dst[srcPos+cur : srcPos+cur+16]
					binary.LittleEndian.PutUint64(d[0:8], binary.LittleEndian.Uint64(s[0:8]))
					binary.LittleEndian.PutUint64(d[8:16], binary.LittleEndian.Uint64(s[8:16]))
				}
			}
			return outPos + length, nil
		}
		if offset >= 8 && length <= 8 {
			binary.LittleEndian.PutUint64(dst[outPos:outPos+8], binary.LittleEndian.Uint64(dst[srcPos:srcPos+8]))
			return outPos + length, nil
		}
		if offset == 1 {
			b := uint64(dst[srcPos]) * 0x0101010101010101
			binary.LittleEndian.PutUint64(dst[outPos:outPos+8], b)
			binary.LittleEndian.PutUint64(dst[outPos+8:outPos+16], b)
			if length <= 16 {
				return outPos + length, nil
			}
			if length <= 64 {
				for cur := 16; cur < length; cur += 16 {
					binary.LittleEndian.PutUint64(dst[outPos+cur:outPos+cur+8], b)
					binary.LittleEndian.PutUint64(dst[outPos+cur+8:outPos+cur+16], b)
				}
				return outPos + length, nil
			}
		}
	}
	return copyMatch(dst, outPos, offset, length)
}

func decodeSafeTail(dst, src []byte, ip, outPos, lastOffset int, leftover uint64, q uint, entry int) (int, error) {
	br := toBitReader(src, ip, leftover, q)
	for {
		switch entry {
		case safeEntryLiteral:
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
			entry = safeEntryAfterLit

		case safeEntryAfterLit:
			bit, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if bit == 0 {
				entry = safeEntryMatchLastBody
			} else {
				entry = safeEntryNewLoop
			}

		case safeEntryMatchLastBody:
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
				entry = safeEntryLiteral
			} else {
				entry = safeEntryNewLoop
			}

		case safeEntryNewLoop:
			cont, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if cont == 0 {
				return outPos, nil
			}
			entry = safeEntryMatchNewBody

		case safeEntryMatchNewBody:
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
			entry = safeEntryMatchNewLen

		case safeEntryMatchNewLen:
			length, err := br.readLenNew()
			if err != nil {
				return 0, err
			}
			outPos, err = copyMatch(dst, outPos, lastOffset, length)
			if err != nil {
				return 0, err
			}
			after, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if after == 0 {
				entry = safeEntryLiteral
			} else {
				entry = safeEntryNewLoop
			}

		case safeEntryMatchNewLenTail:
			e, err := br.readElias(0)
			if err != nil {
				return 0, err
			}
			if e > maxInt-8 {
				return 0, ErrLengthOverflow
			}
			outPos, err = copyMatch(dst, outPos, lastOffset, e+8)
			if err != nil {
				return 0, err
			}
			after, err := br.readBit()
			if err != nil {
				return 0, err
			}
			if after == 0 {
				entry = safeEntryLiteral
			} else {
				entry = safeEntryNewLoop
			}
		}
	}
}

// DecodeFast decompresses a raw LZ0 v0.1 stream into dst without heap
// allocations using a 64-bit MSB-first bit window, branch-free SWAR Elias
// decoding (n <= 15), and 16-byte interior copies, falling back to exact
// checks at buffer boundaries.
func DecodeFast(dst, src []byte) (int, error) {
	if len(src) == 0 {
		return 0, ErrEmptyInput
	}
	if len(dst) == 0 {
		return 0, ErrEmptyOutput
	}
	if len(src) < 16 || len(dst) < 16 {
		return Decode(dst, src)
	}

	inFastEnd := len(src) - 16
	outFastEnd := len(dst) - 16
	ip := 0
	outPos := 0
	lastOffset := 1
	q := uint(7)
	var leftover uint64
	window := loadWindow(src, ip, leftover, q)

	for {
		if !ensureWindow(src, &ip, &q, &leftover, &window) {
			return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryLiteral)
		}
		litLen, ok := eliasFast(&window, &q, 0)
		if !ok {
			commitWindow(&ip, &q, &leftover, window)
			return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryLiteral)
		}
		commitWindow(&ip, &q, &leftover, window)

		if litLen > len(dst)-outPos {
			return 0, ErrOutputTooSmall
		}
		if litLen > len(src)-ip {
			return 0, ErrTruncatedInput
		}
		if litLen == 1 {
			dst[outPos] = src[ip]
		} else if litLen <= 16 && ip <= inFastEnd && outPos <= outFastEnd {
			d := dst[outPos : outPos+16]
			s := src[ip : ip+16]
			binary.LittleEndian.PutUint64(d[0:8], binary.LittleEndian.Uint64(s[0:8]))
			binary.LittleEndian.PutUint64(d[8:16], binary.LittleEndian.Uint64(s[8:16]))
		} else {
			copy(dst[outPos:outPos+litLen], src[ip:ip+litLen])
		}
		ip += litLen
		outPos += litLen

		if ip > inFastEnd || outPos > outFastEnd {
			return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryAfterLit)
		}
		window = loadWindow(src, ip, leftover, q)

		dec := int64(window) < 0
		window <<= 1
		q++

		if !dec {
			if !ensureWindow(src, &ip, &q, &leftover, &window) {
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryMatchLastBody)
			}
			length, ok := eliasFast(&window, &q, 0)
			if !ok {
				commitWindow(&ip, &q, &leftover, window)
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryMatchLastBody)
			}
			var err error
			outPos, err = copyMatchFast(dst, outPos, outFastEnd, lastOffset, length)
			if err != nil {
				return 0, err
			}
			dec2 := int64(window) < 0
			window <<= 1
			q++
			if !dec2 {
				if ip <= inFastEnd && outPos <= outFastEnd {
					continue
				}
				commitWindow(&ip, &q, &leftover, window)
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryLiteral)
			}
		}

		for {
			if !ensureWindow(src, &ip, &q, &leftover, &window) {
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryNewLoop)
			}
			isNew := int64(window) < 0
			window <<= 1
			q++
			if !isNew {
				return outPos, nil
			}
			msb, ok := eliasFast(&window, &q, 1)
			if !ok {
				commitWindow(&ip, &q, &leftover, window)
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryMatchNewBody)
			}
			commitWindow(&ip, &q, &leftover, window)
			if ip >= len(src) {
				return 0, ErrTruncatedInput
			}
			t := src[ip]
			ip++
			if uint64(msb) > (^uint64(0))>>8 {
				return 0, ErrInvalidOffset
			}
			off64 := (uint64(msb) << 8) - uint64(t)
			if off64 == 0 || off64 > uint64(outPos) {
				return 0, ErrInvalidOffset
			}
			lastOffset = int(off64)

			if len(src)-ip < 8 {
				return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryMatchNewLen)
			}
			window = loadWindow(src, ip, leftover, q)
			x := int(window >> 61)
			window <<= 3
			q += 3
			var length int
			if x < 7 {
				length = x + 2
			} else {
				e, ok := eliasFast(&window, &q, 0)
				if !ok {
					commitWindow(&ip, &q, &leftover, window)
					return decodeSafeTail(dst, src, ip, outPos, lastOffset, leftover, q, safeEntryMatchNewLenTail)
				}
				length = e + 8
			}
			var err error
			outPos, err = copyMatchFast(dst, outPos, outFastEnd, lastOffset, length)
			if err != nil {
				return 0, err
			}
			afterMatch := int64(window) < 0
			window <<= 1
			q++
			if !afterMatch {
				break
			}
		}
	}
}

// DecodeContainerFast decompresses an "LZ01" container into dst without heap
// allocations using DecodeFast.
func DecodeContainerFast(dst, src []byte) (int, error) {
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
	written, err := DecodeFast(dst[:expected], payload)
	if err != nil {
		return 0, err
	}
	if written != expected {
		return 0, ErrInvalidContainer
	}
	return written, nil
}

