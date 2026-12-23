package lz0dec_test

import (
	"bytes"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"testing"

	lz0dec "github.com/seb3773/lz0/go"
)

func readRepoFile(t *testing.T, rel string) []byte {
	t.Helper()
	b, err := os.ReadFile(filepath.Join("..", rel))
	if err != nil {
		t.Fatalf("read %s: %v", rel, err)
	}
	return b
}

func TestVectorsAndContainers(t *testing.T) {
	emptyBin := readRepoFile(t, "tests/vectors/empty.bin")
	emptyCont := readRepoFile(t, "tests/vectors/empty.lz0")
	if len(emptyBin) != 0 {
		t.Fatalf("expected empty.bin to be empty")
	}
	sz, err := lz0dec.ContainerUncompressedSize(emptyCont)
	if err != nil || sz != 0 {
		t.Fatalf("ContainerUncompressedSize(empty) = (%d, %v), want (0, nil)", sz, err)
	}
	n, err := lz0dec.DecodeContainer(nil, emptyCont)
	if err != nil || n != 0 {
		t.Fatalf("DecodeContainer(nil, empty) = (%d, %v), want (0, nil)", n, err)
	}
	outEmpty, err := lz0dec.Decompress(emptyCont)
	if err != nil || len(outEmpty) != 0 {
		t.Fatalf("Decompress(empty) = (%v, %v), want ([], nil)", outEmpty, err)
	}

	vecs := []string{
		"onebyte",
		"literals",
		"overlap",
		"mixed",
		"matchlast",
		"matchnew",
		"eof_after_lit",
	}
	for _, name := range vecs {
		orig := readRepoFile(t, "tests/vectors/"+name+".bin")
		raw := readRepoFile(t, "tests/vectors/"+name+".lz0raw")
		cont := readRepoFile(t, "tests/vectors/"+name+".lz0")

		dst := make([]byte, len(orig))
		n, err := lz0dec.Decode(dst, raw)
		if err != nil || n != len(orig) || !bytes.Equal(dst[:n], orig) {
			t.Fatalf("%s raw decode mismatch: n=%d err=%v", name, n, err)
		}
		dstFast := make([]byte, len(orig))
		nf, err := lz0dec.DecodeFast(dstFast, raw)
		if err != nil || nf != len(orig) || !bytes.Equal(dstFast[:nf], orig) {
			t.Fatalf("%s raw DecodeFast mismatch: n=%d err=%v", name, nf, err)
		}

		sz, err := lz0dec.ContainerUncompressedSize(cont)
		if err != nil || sz != len(orig) {
			t.Fatalf("%s container size = (%d, %v), want %d", name, sz, err, len(orig))
		}
		dstCont := make([]byte, len(orig)+8)
		nc, err := lz0dec.DecodeContainer(dstCont, cont)
		if err != nil || nc != len(orig) || !bytes.Equal(dstCont[:nc], orig) {
			t.Fatalf("%s container decode mismatch: n=%d err=%v", name, nc, err)
		}
		ncf, err := lz0dec.DecodeContainerFast(dstCont, cont)
		if err != nil || ncf != len(orig) || !bytes.Equal(dstCont[:ncf], orig) {
			t.Fatalf("%s container DecodeFast mismatch: n=%d err=%v", name, ncf, err)
		}

		got, err := lz0dec.Decompress(cont)
		if err != nil || !bytes.Equal(got, orig) {
			t.Fatalf("%s Decompress mismatch: err=%v", name, err)
		}
	}
}

func TestMalformedAndBounds(t *testing.T) {
	cases := []struct {
		name string
		raw  []byte
		cap  int
		want error
	}{
		{"empty_in", nil, 8, lz0dec.ErrEmptyInput},
		{"empty_out", []byte{0x9c, 'a'}, 0, lz0dec.ErrEmptyOutput},
		{"single_zero", []byte{0}, 8, lz0dec.ErrTruncatedInput},
		{"lit_missing", []byte{0x80, 'x'}, 16, lz0dec.ErrTruncatedInput},
		{"zero_runs", make([]byte, 8), 16, lz0dec.ErrLengthOverflow},
		{"bad_offset", []byte{0xf0, 'x', 254}, 16, lz0dec.ErrInvalidOffset},
	}
	for _, tc := range cases {
		dst := make([]byte, tc.cap)
		_, err := lz0dec.Decode(dst, tc.raw)
		if !errors.Is(err, tc.want) {
			t.Errorf("%s: got err=%v, want %v", tc.name, err, tc.want)
		}
	}

	// Literal 'a' + MatchLast(3) => "aaaa"
	streamAAAA := []byte{0x9c, 'a'}
	dst := make([]byte, 4)
	n, err := lz0dec.Decode(dst, streamAAAA)
	if err != nil || n != 4 || string(dst) != "aaaa" {
		t.Fatalf("streamAAAA got (%q, %d, %v)", dst, n, err)
	}
	if _, err := lz0dec.Decode(dst, streamAAAA[:1]); !errors.Is(err, lz0dec.ErrTruncatedInput) {
		t.Fatalf("truncated streamAAAA err=%v", err)
	}
	if _, err := lz0dec.Decode(make([]byte, 3), streamAAAA); !errors.Is(err, lz0dec.ErrOutputTooSmall) {
		t.Fatalf("undersized streamAAAA err=%v", err)
	}

	// Container edge cases
	badOut := make([]byte, 4)
	if _, err := lz0dec.DecodeContainer(badOut, []byte("LZ00\x00\x00\x00\x00")); !errors.Is(err, lz0dec.ErrInvalidContainer) {
		t.Fatalf("bad magic err=%v", err)
	}
	if _, err := lz0dec.DecodeContainer(badOut, []byte("LZ01\x00\x00\x00\x00extra")); !errors.Is(err, lz0dec.ErrInvalidContainer) {
		t.Fatalf("extra payload on empty err=%v", err)
	}
	if _, err := lz0dec.DecodeContainer(badOut, []byte("LZ01\x10\x00\x00\x00")); !errors.Is(err, lz0dec.ErrOutputTooSmall) {
		t.Fatalf("undersized container err=%v", err)
	}
}

func TestEliasOverflowNoPanic(t *testing.T) {
	zeros := make([]byte, 64)
	out := make([]byte, 64)
	_, err := lz0dec.Decode(out, zeros)
	if !errors.Is(err, lz0dec.ErrLengthOverflow) && !errors.Is(err, lz0dec.ErrTruncatedInput) {
		t.Fatalf("unexpected err for all-zeros stream: %v", err)
	}
	_, errF := lz0dec.DecodeFast(out, zeros)
	if !errors.Is(errF, lz0dec.ErrLengthOverflow) && !errors.Is(errF, lz0dec.ErrTruncatedInput) {
		t.Fatalf("unexpected DecodeFast err for all-zeros stream: %v", errF)
	}

	// Exact v0.1 Elias bound: 2^30 (30 pairs -> 0x40000000) MUST return ErrLengthOverflow;
	// 2^30 - 1 (29 pairs -> 0x3fffffff) must NOT return ErrLengthOverflow.
	var bwBad, bwOk bitWriter
	for i := 0; i < 30; i++ {
		bwBad.putBit(0)
		bwBad.putBit(0)
	}
	bwBad.putBit(1)
	if _, err := lz0dec.Decode(out, bwBad.buf); !errors.Is(err, lz0dec.ErrLengthOverflow) {
		t.Fatalf("Decode(2^30) got %v, want ErrLengthOverflow", err)
	}
	if _, err := lz0dec.DecodeFast(out, bwBad.buf); !errors.Is(err, lz0dec.ErrLengthOverflow) {
		t.Fatalf("DecodeFast(2^30) got %v, want ErrLengthOverflow", err)
	}
	for i := 0; i < 29; i++ {
		bwOk.putBit(0)
		bwOk.putBit(1)
	}
	bwOk.putBit(1)
	if _, err := lz0dec.Decode(out, bwOk.buf); !errors.Is(err, lz0dec.ErrOutputTooSmall) {
		t.Fatalf("Decode(2^30-1) got %v, want ErrOutputTooSmall", err)
	}
	if _, err := lz0dec.DecodeFast(out, bwOk.buf); !errors.Is(err, lz0dec.ErrOutputTooSmall) {
		t.Fatalf("DecodeFast(2^30-1) got %v, want ErrOutputTooSmall", err)
	}
}

func TestDeterministicFuzzNeverPanics(t *testing.T) {
	rng := uint32(0xCAFEBABE)
	next := func() uint32 {
		rng = rng*1664525 + 1013904223
		return rng
	}
	out := make([]byte, 1024)
	raw := make([]byte, 64)
	for i := 0; i < 10000; i++ {
		n := 1 + int(next()%64)
		for j := 0; j < n; j++ {
			raw[j] = byte(next() >> 24)
		}
		capOut := 1 + int(next()%512)
		_, _ = lz0dec.Decode(out[:capOut], raw[:n])
	}
}

type bitWriter struct {
	buf     []byte
	ctrlIdx int
	mask    byte
}

func (bw *bitWriter) putBit(b int) {
	if bw.mask == 0 {
		bw.ctrlIdx = len(bw.buf)
		bw.buf = append(bw.buf, 0)
		bw.mask = 128
	}
	if b != 0 {
		bw.buf[bw.ctrlIdx] |= bw.mask
	}
	bw.mask >>= 1
}

func (bw *bitWriter) putElias(v, inv int) {
	bits := 0
	for x := v; x > 1; x >>= 1 {
		bits++
	}
	for i := bits - 1; i >= 0; i-- {
		bw.putBit(0)
		bw.putBit(((v >> i) & 1) ^ inv)
	}
	bw.putBit(1)
}

func (bw *bitWriter) putLenNew(length int) {
	v := length - 1
	if v <= 7 {
		x := v - 1
		bw.putBit((x >> 2) & 1)
		bw.putBit((x >> 1) & 1)
		bw.putBit(x & 1)
		return
	}
	bw.putBit(1)
	bw.putBit(1)
	bw.putBit(1)
	bw.putElias(v-7, 0)
}

func TestLongOverlapPeriods(t *testing.T) {
	offs := []int{1, 2, 3, 5, 7, 8, 9, 13, 16, 20, 31, 300}
	mlens := []int{2, 3, 8, 17, 65, 300}
	for _, off := range offs {
		for _, mlen := range mlens {
			expected := make([]byte, off+mlen)
			for i := 0; i < off; i++ {
				expected[i] = byte(i*37 + 11)
			}
			for i := 0; i < mlen; i++ {
				expected[off+i] = expected[i]
			}

			var bw bitWriter
			bw.putElias(off, 0)
			bw.buf = append(bw.buf, expected[:off]...)
			bw.putBit(1)
			bw.putBit(1)
			msb := ((off - 1) >> 8) + 1
			lsb := 255 - ((off - 1) & 255)
			bw.putElias(msb, 1)
			bw.buf = append(bw.buf, byte(lsb))
			bw.putLenNew(mlen)
			bw.putBit(1)
			bw.putBit(0)

			got := make([]byte, len(expected))
			n, err := lz0dec.Decode(got, bw.buf)
			if err != nil || n != len(expected) || !bytes.Equal(got, expected) {
				t.Fatalf("off=%d mlen=%d failed: n=%d err=%v", off, mlen, n, err)
			}
		}
	}
}

func TestZeroAllocs(t *testing.T) {
	raw := readRepoFile(t, "tests/vectors/mixed.lz0raw")
	orig := readRepoFile(t, "tests/vectors/mixed.bin")
	dst := make([]byte, len(orig))
	allocs := testing.AllocsPerRun(200, func() {
		n, err := lz0dec.Decode(dst, raw)
		if err != nil || n != len(orig) {
			t.Fatalf("decode failed: n=%d err=%v", n, err)
		}
	})
	if allocs != 0 {
		t.Fatalf("Decode allocated %.1f times, want 0", allocs)
	}
}

func TestParityWithCCliIfPresent(t *testing.T) {
	cli := filepath.Join("..", "bin", "lz0")
	if _, err := os.Stat(cli); err != nil {
		t.Skip("bin/lz0 not built")
	}
	tmp := t.TempDir()
	samples := []string{
		"bench/corpus/fields.c",
		"bench/corpus/cp.html",
		"bench/corpus/sum",
	}
	for _, rel := range samples {
		orig := readRepoFile(t, rel)
		for _, lvl := range []string{"-1", "-6", "-9"} {
			outPath := filepath.Join(tmp, filepath.Base(rel)+lvl+".lz0")
			cmd := exec.Command(cli, "c", lvl, filepath.Join("..", rel), outPath)
			if out, err := cmd.CombinedOutput(); err != nil {
				t.Fatalf("lz0 %s %s: %v\n%s", lvl, rel, err, out)
			}
			cont, err := os.ReadFile(outPath)
			if err != nil {
				t.Fatalf("read compressed: %v", err)
			}
			got, err := lz0dec.Decompress(cont)
			if err != nil || !bytes.Equal(got, orig) {
				t.Fatalf("parity mismatch %s %s: err=%v", rel, lvl, err)
			}
			fastOut := make([]byte, len(orig))
			nf, err := lz0dec.DecodeContainerFast(fastOut, cont)
			if err != nil || nf != len(orig) || !bytes.Equal(fastOut[:nf], orig) {
				t.Fatalf("DecodeContainerFast parity mismatch %s %s: n=%d err=%v", rel, lvl, nf, err)
			}
		}
	}

	// Go -> C parity (lz0 -t and lz0dec engines)
	decBin := filepath.Join("..", "bin", "lz0dec")
	for _, rel := range samples {
		orig := readRepoFile(t, rel)
		for _, lvl := range []int{1, 6, 9} {
			cont, err := lz0dec.EncodeContainer(orig, lvl)
			if err != nil {
				t.Fatalf("EncodeContainer(%s, %d): %v", rel, lvl, err)
			}
			outPath := filepath.Join(tmp, filepath.Base(rel)+"_go.lz0")
			if err := os.WriteFile(outPath, cont, 0o600); err != nil {
				t.Fatalf("write go container: %v", err)
			}
			if out, err := exec.Command(cli, "-t", "-q", outPath).CombinedOutput(); err != nil {
				t.Fatalf("bin/lz0 -t failed on go L%d %s: %v\n%s", lvl, rel, err, out)
			}
			if _, err := os.Stat(decBin); err == nil {
				decPath := filepath.Join(tmp, "dec.bin")
				for _, eng := range []string{"fast", "tiny", "ultra_tiny"} {
					if out, err := exec.Command(decBin, "-e", eng, outPath, decPath).CombinedOutput(); err != nil {
						t.Fatalf("lz0dec -e %s failed on go L%d %s: %v\n%s", eng, lvl, rel, err, out)
					}
					decBytes, err := os.ReadFile(decPath)
					if err != nil || !bytes.Equal(decBytes, orig) {
						t.Fatalf("lz0dec -e %s mismatch on go L%d %s", eng, lvl, rel)
					}
				}
			}
		}
	}
}

func TestEncodeRoundtripAndLevels(t *testing.T) {
	emptyCont, err := lz0dec.Encode(nil, false, 6)
	if err != nil || string(emptyCont) != "LZ01\x00\x00\x00\x00" {
		t.Fatalf("Encode(nil) = (%x, %v)", emptyCont, err)
	}
	if _, err := lz0dec.EncodeRaw(nil, 6); !errors.Is(err, lz0dec.ErrEmptyInput) {
		t.Fatalf("EncodeRaw(nil) got %v, want ErrEmptyInput", err)
	}
	if _, err := lz0dec.Encode([]byte("abc"), false, 0); !errors.Is(err, lz0dec.ErrInvalidLevel) {
		t.Fatalf("level 0 got %v, want ErrInvalidLevel", err)
	}
	if _, err := lz0dec.Encode([]byte("abc"), false, 10); !errors.Is(err, lz0dec.ErrInvalidLevel) {
		t.Fatalf("level 10 got %v, want ErrInvalidLevel", err)
	}

	rle4k := bytes.Repeat([]byte{'A'}, 4096)
	period257 := make([]byte, 257*12)
	for i := range period257 {
		period257[i] = byte(i % 257)
	}
	cases := [][]byte{
		[]byte("x"),
		[]byte("AA"),
		rle4k,
		period257,
		[]byte("ABCDXABCDYABCD"),
	}
	for _, name := range []string{"onebyte", "literals", "overlap", "mixed", "matchlast", "matchnew", "eof_after_lit"} {
		cases = append(cases, readRepoFile(t, "tests/vectors/"+name+".bin"))
	}

	for _, data := range cases {
		for _, lvl := range []int{1, 6, 9} {
			raw, err := lz0dec.EncodeRaw(data, lvl)
			if err != nil {
				t.Fatalf("EncodeRaw len=%d lvl=%d: %v", len(data), lvl, err)
			}
			out := make([]byte, len(data))
			n, err := lz0dec.Decode(out, raw)
			if err != nil || n != len(data) || !bytes.Equal(out, data) {
				t.Fatalf("Decode roundtrip len=%d lvl=%d: n=%d err=%v", len(data), lvl, n, err)
			}
			nf, err := lz0dec.DecodeFast(out, raw)
			if err != nil || nf != len(data) || !bytes.Equal(out, data) {
				t.Fatalf("DecodeFast roundtrip len=%d lvl=%d: n=%d err=%v", len(data), lvl, nf, err)
			}
		}
	}

	// 200 deterministic fuzz inputs x 3 levels
	rng := uint32(0x13579BDF)
	next := func() uint32 {
		rng = rng*1664525 + 1013904223
		return rng
	}
	for i := 0; i < 200; i++ {
		sz := 1 + int(next()%512)
		alpha := 2 + int(next()%63)
		data := make([]byte, sz)
		for j := range data {
			data[j] = byte(int(next()) % alpha)
		}
		for _, lvl := range []int{1, 6, 9} {
			raw, err := lz0dec.EncodeRaw(data, lvl)
			if err != nil {
				t.Fatalf("fuzz encode len=%d lvl=%d: %v", sz, lvl, err)
			}
			out := make([]byte, sz)
			if n, err := lz0dec.DecodeFast(out, raw); err != nil || n != sz || !bytes.Equal(out, data) {
				t.Fatalf("fuzz DecodeFast len=%d lvl=%d: n=%d err=%v", sz, lvl, n, err)
			}
		}
	}
}

func TestZeroAllocsFast(t *testing.T) {
	src := bytes.Repeat([]byte("The quick brown fox jumps over the lazy dog. "), 128)
	raw, err := lz0dec.EncodeRaw(src, 6)
	if err != nil {
		t.Fatalf("EncodeRaw: %v", err)
	}
	dst := make([]byte, len(src))
	allocs := testing.AllocsPerRun(200, func() {
		n, err := lz0dec.DecodeFast(dst, raw)
		if err != nil || n != len(src) {
			t.Fatalf("DecodeFast failed: n=%d err=%v", n, err)
		}
	})
	if allocs != 0 {
		t.Fatalf("DecodeFast allocated %.1f times, want 0", allocs)
	}
}

func FuzzDecode(f *testing.F) {
	f.Add([]byte{0x9c, 'a'})
	f.Add([]byte{0xf0, 'x', 254})
	f.Add(make([]byte, 32))
	f.Fuzz(func(t *testing.T, data []byte) {
		outRef := make([]byte, 4096)
		outFast := make([]byte, 4096)
		nRef, errRef := lz0dec.Decode(outRef, data)
		nFast, errFast := lz0dec.DecodeFast(outFast, data)
		if (errRef == nil) != (errFast == nil) {
			t.Fatalf("err mismatch: Decode=(%d,%v) DecodeFast=(%d,%v)", nRef, errRef, nFast, errFast)
		}
		if errRef == nil {
			if nRef != nFast || nRef < 0 || nRef > len(outRef) || !bytes.Equal(outRef[:nRef], outFast[:nFast]) {
				t.Fatalf("output mismatch: nRef=%d nFast=%d", nRef, nFast)
			}
		}
	})
}

func TestDecodeLongMatchThenFarMatchNew(t *testing.T) {
	const (
		off1    = 8500000
		off2    = 8450000
		longLen = 4723
		tailLen = 32
	)
	base := make([]byte, off1+16+longLen+64+tailLen)
	for i := 0; i < off1; i++ {
		base[i] = byte((i*131 + (i>>7)*17) ^ 0x5A)
	}
	for lit0 := 1; lit0 <= 10; lit0++ {
		p := off1 + lit0
		for k := 0; k < longLen; k++ {
			base[p+k] = base[p-off1+k]
		}
		p2 := p + longLen
		for k := 0; k < 15; k++ {
			base[p2+k] = base[p2-off2+k]
		}
		p3 := p2 + 15
		for k := 0; k < tailLen; k++ {
			base[p3+k] = byte(k ^ 0xA3)
		}
		total := p3 + tailLen

		var bw bitWriter
		bw.putElias(p, 0)
		bw.buf = append(bw.buf, base[:p]...)
		bw.putBit(1)
		bw.putBit(1)
		bw.putElias(((off1-1)>>8)+1, 1)
		bw.buf = append(bw.buf, byte(255-((off1-1)&255)))
		bw.putLenNew(longLen)
		bw.putBit(1)
		bw.putBit(1)
		bw.putElias(((off2-1)>>8)+1, 1)
		bw.buf = append(bw.buf, byte(255-((off2-1)&255)))
		bw.putLenNew(15)
		bw.putBit(0)
		bw.putElias(tailLen, 0)
		bw.buf = append(bw.buf, base[p3:total]...)
		bw.putBit(1)
		bw.putBit(0)

		got := make([]byte, total)
		n, err := lz0dec.DecodeFast(got, bw.buf)
		if err != nil || n != total || !bytes.Equal(got, base[:total]) {
			t.Fatalf("lit0=%d DecodeFast failed: n=%d err=%v", lit0, n, err)
		}
	}
}
