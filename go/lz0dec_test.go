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

		sz, err := lz0dec.ContainerUncompressedSize(cont)
		if err != nil || sz != len(orig) {
			t.Fatalf("%s container size = (%d, %v), want %d", name, sz, err, len(orig))
		}
		dstCont := make([]byte, len(orig)+8)
		nc, err := lz0dec.DecodeContainer(dstCont, cont)
		if err != nil || nc != len(orig) || !bytes.Equal(dstCont[:nc], orig) {
			t.Fatalf("%s container decode mismatch: n=%d err=%v", name, nc, err)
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
		{"zero_runs", make([]byte, 8), 16, lz0dec.ErrTruncatedInput},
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
		}
	}
}

func FuzzDecode(f *testing.F) {
	f.Add([]byte{0x9c, 'a'})
	f.Add([]byte{0xf0, 'x', 254})
	f.Add(make([]byte, 32))
	f.Fuzz(func(t *testing.T, data []byte) {
		out := make([]byte, 4096)
		n, err := lz0dec.Decode(out, data)
		if err == nil && (n < 0 || n > len(out)) {
			t.Fatalf("invalid returned length %d", n)
		}
	})
}
