CC ?= gcc
VERSION ?= 0.9.0
UNAME_S := $(shell uname -s 2>/dev/null || echo Linux)
UNAME_M := $(shell uname -m 2>/dev/null || echo x86_64)
DARWIN_CFLAGS := $(if $(filter Darwin,$(UNAME_S)),-D_DARWIN_C_SOURCE,)
STRIP_FLAG := $(if $(filter Darwin,$(UNAME_S)),,-s)
CFLAGS = -O3 -std=c11 -D_POSIX_C_SOURCE=200809L $(DARWIN_CFLAGS) -pthread -Wall -Wextra -Wno-unused-parameter
CFLAGS += -Izx0_compressor -Izx0_decompressor -Ilz0 -DLZ0_VERSION=\"$(VERSION)\"

ZX0_SRC = zx0_compressor/compress.c zx0_compressor/optimize.c \
          zx0_compressor/memory.c zx0_compressor/zx0_compress_wrapper.c \
          zx0_decompressor/zx0_decompress.c

# Encoder SIMD kernels: every architecture file is guarded by #if, so all of
# them can be listed for every target (foreign ones assemble to nothing; Win64
# and other targets fall back to the portable C tier in lz0_simd.c).
LZ0_SIMD_SRC = lz0/lz0_simd.c lz0/lz0_simd_x86_64.S lz0/lz0_simd_arm64.S lz0/lz0_simd_riscv64.S

LZ0_SRC = lz0/lz0_cost.c lz0/lz0_detect.c lz0/lz0_find.c lz0/lz0_sa.c lz0/lz0_bt.c lz0/lz0_parse.c \
          lz0/lz0_emit.c lz0/lz0_decompress.c lz0/lz0_compress.c lz0/lz0_ultra.c \
          $(LZ0_SIMD_SRC)

ifneq ($(filter arm64 aarch64,$(UNAME_M)),)
HOST_ASM_DEC = lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S
else ifeq ($(UNAME_M),riscv64)
HOST_ASM_DEC = lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S
else ifneq ($(filter riscv32%,$(UNAME_M)),)
HOST_ASM_DEC = lz0/lz0dec_tiny_riscv32.S lz0/lz0dec_ultra_tiny_riscv32.S
else ifneq ($(filter arm%,$(UNAME_M)),)
HOST_ASM_DEC = lz0/lz0dec_tiny_armv6m.S lz0/lz0dec_ultra_tiny_armv6m.S
else
HOST_ASM_DEC = lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S
endif

LZ0DEC_SRC = lz0/lz0dec_ref.c lz0/lz0dec_min.c $(HOST_ASM_DEC)

.PHONY: all bench clean test smoke bounds limits diag sdp32 scale prof cmpfind jumpsweep pruneab bits final gap saab streamab freeze vectors boundary malformed c89_min fuzz guard simd sa_probe enc_bench enc_tiers find_bench mem_peak lz0 lz0dec cli sanitize valgrind bench_all bench_ratio bench_formats bench_dec bench_dec_arm64 bench_dec_riscv64 bench_dec_rust bench_dec_js bench_blobs test_arm64 arm64 test_riscv64 riscv64 test_riscv32 riscv32 test_armv6m armv6m z80 test_z80 windows test_windows ultra16 test_rust test_go test_python test_pascal test_js wasm test_wasm bench_wasm dist dist_linux dist_arm64 dist_riscv64 dist_windows dist_macos

all: bin/lz0 bin/lz0dec bench/lz0_bench bench/lz0_smoke bench/lz0_bounds bench/lz0_diag_rep bench/lz0_sdp32 bench/lz0_scale bench/lz0_prof bench/lz0_cmpfind bench/lz0_jumpsweep bench/lz0_pruneab bench/lz0_bits bench/lz0_final

bench/lz0_bench_ratio: bench/bench_ratio.c $(ZX0_SRC) $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ bench/bench_ratio.c $(ZX0_SRC) $(LZ0_SRC) $(LZ0DEC_SRC) -lm

bench_ratio: bench/lz0_bench_ratio
	./bench/lz0_bench_ratio

bench/lz0_bench: bench/bench.c $(ZX0_SRC) $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/bench.c $(ZX0_SRC) $(LZ0_SRC)

bench/lz0_bench_blobs: bench/bench_blobs.c $(LZ0_SRC) $(LZ0DEC_SRC) bench/external/upkr/c_unpacker/unpack.c
	$(CC) $(CFLAGS) -o $@ bench/bench_blobs.c $(LZ0_SRC) $(LZ0DEC_SRC) bench/external/upkr/c_unpacker/unpack.c -llz4 -lm

bench_blobs: bench/lz0_bench_blobs
	./bench/lz0_bench_blobs

bench/lz0_bench_all: bench/bench_all.c $(ZX0_SRC) $(LZ0_SRC) $(LZ0DEC_SRC) bench/external/upkr/c_unpacker/unpack.c
	$(CC) $(CFLAGS) -o $@ bench/bench_all.c $(ZX0_SRC) $(LZ0_SRC) $(LZ0DEC_SRC) bench/external/upkr/c_unpacker/unpack.c -llz4 -lm

bench_all: bench/lz0_bench_all
	./bench/lz0_bench_all

bench/lz0_bench_formats: bench/bench_formats.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ bench/bench_formats.c $(LZ0_SRC) $(LZ0DEC_SRC) -llz4 -lz -lzstd -lm

bench_formats: bench/lz0_bench_formats
	bash bench/fetch_real_corpus.sh
	./bench/lz0_bench_formats

bench/lz0_bench_dec: bench/bench_dec.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ bench/bench_dec.c $(LZ0_SRC) $(LZ0DEC_SRC)

bench_dec: bench/lz0_bench_dec
	./bench/lz0_bench_dec

bench_dec_arm64: bench/bench_dec.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_CC) $(ARM64_CFLAGS) -o bench/lz0_bench_dec_arm64 bench/bench_dec.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./bench/lz0_bench_dec_arm64

bench_dec_riscv64: bench/bench_dec.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o bench/lz0_bench_dec_riscv64 bench/bench_dec.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./bench/lz0_bench_dec_riscv64

bench/lz0_smoke: bench/smoke.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/smoke.c $(LZ0_SRC)

bench/lz0_bounds: bench/offset_bounds.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/offset_bounds.c $(LZ0_SRC)

bench/lz0_diag_rep: bench/diag_rep.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/diag_rep.c $(LZ0_SRC)

smoke: bench/lz0_smoke
	./bench/lz0_smoke

bounds: bench/lz0_bounds
	./bench/lz0_bounds

diag: bench/lz0_diag_rep
	./bench/lz0_diag_rep

bench/lz0_sdp32: bench/sdp32.c $(ZX0_SRC) $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/sdp32.c $(ZX0_SRC) $(LZ0_SRC)

sdp32: bench/lz0_sdp32
	./bench/lz0_sdp32

bench/lz0_scale: bench/scale.c $(ZX0_SRC) $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/scale.c $(ZX0_SRC) $(LZ0_SRC)

scale: bench/lz0_scale
	./bench/lz0_scale

bench/lz0_prof: bench/prof.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/prof.c $(LZ0_SRC)

prof: bench/lz0_prof
	./bench/lz0_prof 256K

bench/lz0_cmpfind: bench/cmp_find.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/cmp_find.c $(LZ0_SRC)

cmpfind: bench/lz0_cmpfind
	./bench/lz0_cmpfind

bench/lz0_jumpsweep: bench/jump_sweep.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/jump_sweep.c $(LZ0_SRC)

jumpsweep: bench/lz0_jumpsweep
	./bench/lz0_jumpsweep

bench/lz0_pruneab: bench/prune_ab.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/prune_ab.c $(LZ0_SRC)

pruneab: bench/lz0_pruneab
	./bench/lz0_pruneab

bench/lz0_bits: bench/bits.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/bits.c $(LZ0_SRC)

bits: bench/lz0_bits
	./bench/lz0_bits

bench/lz0_final: bench/final.c $(ZX0_SRC) $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/final.c $(ZX0_SRC) $(LZ0_SRC)

final: bench/lz0_final
	./bench/lz0_final

bench/lz0_gap: bench/gap.c $(ZX0_SRC) $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/gap.c $(ZX0_SRC) $(LZ0_SRC)

gap: bench/lz0_gap
	./bench/lz0_gap

bench/lz0_saab: bench/sa_ab.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/sa_ab.c $(LZ0_SRC)

saab: bench/lz0_saab
	./bench/lz0_saab

bench/lz0_streamab: bench/stream_ab.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/stream_ab.c $(LZ0_SRC)

streamab: bench/lz0_streamab
	./bench/lz0_streamab

bench/lz0_freeze: bench/freeze.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/freeze.c $(LZ0_SRC)

freeze: bench/lz0_freeze
	./bench/lz0_freeze

bin/lz0: lz0/lz0_cli.c $(LZ0_SRC) $(LZ0DEC_SRC)
	mkdir -p bin
	$(CC) $(CFLAGS) -o $@ lz0/lz0_cli.c $(LZ0_SRC) $(LZ0DEC_SRC)

bin/lz0dec: lz0/lz0dec_cli.c lz0/lz0dec_min.c $(HOST_ASM_DEC)
	mkdir -p bin
	$(CC) $(CFLAGS) $(STRIP_FLAG) -o $@ lz0/lz0dec_cli.c lz0/lz0dec_min.c $(HOST_ASM_DEC)

lz0: bin/lz0 bin/lz0dec

lz0dec: bin/lz0dec

bin/lz0_arm64: lz0/lz0_cli.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	mkdir -p bin
	$(ARM64_CC) $(ARM64_CFLAGS) -s -o $@ lz0/lz0_cli.c $(LZ0_SRC) $(ARM64_DEC_SRC)

bin/lz0dec_arm64: lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S
	mkdir -p bin
	$(ARM64_CC) $(ARM64_CFLAGS) -s -o $@ lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S

bin/lz0_riscv64: lz0/lz0_cli.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	mkdir -p bin
	$(RISCV64_CC) $(RISCV64_CFLAGS) -s -o $@ lz0/lz0_cli.c $(LZ0_SRC) $(RISCV64_DEC_SRC)

bin/lz0dec_riscv64: lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S
	mkdir -p bin
	$(RISCV64_CC) $(RISCV64_CFLAGS) -s -o $@ lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S

MINGW_CC ?= x86_64-w64-mingw32-gcc

bin/lz0.exe: lz0/lz0_cli.c $(LZ0_SRC) lz0/lz0dec_min.c lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S
	mkdir -p bin
	$(MINGW_CC) $(CFLAGS) -static -s -o $@ lz0/lz0_cli.c $(LZ0_SRC) lz0/lz0dec_min.c lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S

bin/lz0dec.exe: lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S
	mkdir -p bin
	$(MINGW_CC) $(CFLAGS) -static -s -o $@ lz0/lz0dec_cli.c lz0/lz0dec_min.c lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S

windows: bin/lz0.exe bin/lz0dec.exe

dist_linux: bin/lz0 bin/lz0dec bin/lz0dec_ultra_tiny_x86_16.bin
	mkdir -p build/dist/lz0-v$(VERSION)-linux-x86_64 dist
	cp bin/lz0 bin/lz0dec bin/lz0dec_ultra_tiny_x86_16.bin README.md LICENSE build/dist/lz0-v$(VERSION)-linux-x86_64/
	cp -r docs build/dist/lz0-v$(VERSION)-linux-x86_64/
	tar -czvf dist/lz0-v$(VERSION)-linux-x86_64.tar.gz -C build/dist lz0-v$(VERSION)-linux-x86_64
	rm -rf build/dist/lz0-v$(VERSION)-linux-x86_64

dist_arm64: bin/lz0_arm64 bin/lz0dec_arm64
	mkdir -p build/dist/lz0-v$(VERSION)-linux-arm64 dist
	cp bin/lz0_arm64 build/dist/lz0-v$(VERSION)-linux-arm64/lz0
	cp bin/lz0dec_arm64 build/dist/lz0-v$(VERSION)-linux-arm64/lz0dec
	cp README.md LICENSE build/dist/lz0-v$(VERSION)-linux-arm64/
	cp -r docs build/dist/lz0-v$(VERSION)-linux-arm64/
	tar -czvf dist/lz0-v$(VERSION)-linux-arm64.tar.gz -C build/dist lz0-v$(VERSION)-linux-arm64
	rm -rf build/dist/lz0-v$(VERSION)-linux-arm64

dist_riscv64: bin/lz0_riscv64 bin/lz0dec_riscv64
	mkdir -p build/dist/lz0-v$(VERSION)-linux-riscv64 dist
	cp bin/lz0_riscv64 build/dist/lz0-v$(VERSION)-linux-riscv64/lz0
	cp bin/lz0dec_riscv64 build/dist/lz0-v$(VERSION)-linux-riscv64/lz0dec
	cp README.md LICENSE build/dist/lz0-v$(VERSION)-linux-riscv64/
	cp -r docs build/dist/lz0-v$(VERSION)-linux-riscv64/
	tar -czvf dist/lz0-v$(VERSION)-linux-riscv64.tar.gz -C build/dist lz0-v$(VERSION)-linux-riscv64
	rm -rf build/dist/lz0-v$(VERSION)-linux-riscv64

dist_windows: windows
	mkdir -p build/dist/lz0-v$(VERSION)-windows-x86_64 dist
	cp bin/lz0.exe bin/lz0dec.exe README.md LICENSE build/dist/lz0-v$(VERSION)-windows-x86_64/
	cp -r docs build/dist/lz0-v$(VERSION)-windows-x86_64/
	cd build/dist && zip -r ../../dist/lz0-v$(VERSION)-windows-x86_64.zip lz0-v$(VERSION)-windows-x86_64
	rm -rf build/dist/lz0-v$(VERSION)-windows-x86_64

dist_macos: bin/lz0 bin/lz0dec
	mkdir -p build/dist/lz0-v$(VERSION)-macos-$(UNAME_M) dist
	cp bin/lz0 bin/lz0dec README.md LICENSE build/dist/lz0-v$(VERSION)-macos-$(UNAME_M)/
	cp -r docs build/dist/lz0-v$(VERSION)-macos-$(UNAME_M)/
	tar -czvf dist/lz0-v$(VERSION)-macos-$(UNAME_M).tar.gz -C build/dist lz0-v$(VERSION)-macos-$(UNAME_M)
	rm -rf build/dist/lz0-v$(VERSION)-macos-$(UNAME_M)

dist: dist_linux dist_arm64 dist_riscv64 dist_windows

cli: bin/lz0 bin/lz0dec
	rm -f /tmp/lz0_cli.lz0 /tmp/lz0_cli.out /tmp/lz0_cli.raw /tmp/lz0_cli.h /tmp/lz0_cli_hdr.c /tmp/lz0_cli_hdr
	./bin/lz0 c tests/vectors/literals.bin /tmp/lz0_cli.lz0
	if ./bin/lz0 c -q tests/vectors/literals.bin /tmp/lz0_cli.lz0; then exit 1; fi
	./bin/lz0 c -f -k tests/vectors/literals.bin /tmp/lz0_cli.lz0
	./bin/lz0 -i /tmp/lz0_cli.lz0
	./bin/lz0 -t /tmp/lz0_cli.lz0
	./bin/lz0 d /tmp/lz0_cli.lz0 /tmp/lz0_cli.out
	cmp tests/vectors/literals.bin /tmp/lz0_cli.out
	./bin/lz0dec -e tiny /tmp/lz0_cli.lz0 /tmp/lz0_cli.out
	cmp tests/vectors/literals.bin /tmp/lz0_cli.out
	./bin/lz0dec -e ultra_tiny /tmp/lz0_cli.lz0 /tmp/lz0_cli.out
	cmp tests/vectors/literals.bin /tmp/lz0_cli.out
	./bin/lz0 c --raw -9 bench/corpus/fields.c /tmp/lz0_cli.raw
	./bin/lz0 -t --raw -q /tmp/lz0_cli.raw
	./bin/lz0 d --raw -f /tmp/lz0_cli.raw /tmp/lz0_cli.out
	cmp bench/corpus/fields.c /tmp/lz0_cli.out
	./bin/lz0 c --raw --c-header --name=test_embed_blob tests/vectors/mixed.bin /tmp/lz0_cli.h
	printf '#include <string.h>\n#define LZ0DEC_IMPLEMENTATION\n#include "lz0dec_min.h"\n#include "/tmp/lz0_cli.h"\nint main(void){unsigned char out[TEST_EMBED_BLOB_UNCOMPRESSED_SIZE]; int n=lz0dec_min(test_embed_blob,(int)TEST_EMBED_BLOB_COMPRESSED_SIZE,out,(int)sizeof(out)); return n==(int)TEST_EMBED_BLOB_UNCOMPRESSED_SIZE ? 0 : 1;}\n' > /tmp/lz0_cli_hdr.c
	$(CC) $(CFLAGS) /tmp/lz0_cli_hdr.c -o /tmp/lz0_cli_hdr && /tmp/lz0_cli_hdr
	if ./bin/lz0 -t -q --max-out 4 /tmp/lz0_cli.lz0; then exit 1; fi
	if ./bin/lz0 d -q -f --max-out=4 /tmp/lz0_cli.lz0 /tmp/lz0_cli.out; then exit 1; fi
	if ./bin/lz0dec --max-out 4 /tmp/lz0_cli.lz0 /tmp/lz0_cli.out 2>/dev/null; then exit 1; fi
	./bin/lz0 d -f --max-out 64 /tmp/lz0_cli.lz0 /tmp/lz0_cli.out
	./bin/lz0dec --max-out=64 /tmp/lz0_cli.lz0 /tmp/lz0_cli.out
	printf 'LZ01\000\000\000\100' > /tmp/lz0_cli_1g.lz0
	if ./bin/lz0 -t -q /tmp/lz0_cli_1g.lz0; then exit 1; fi
	if ./bin/lz0dec /tmp/lz0_cli_1g.lz0 /tmp/lz0_cli.out 2>/dev/null; then exit 1; fi
	rm -f /tmp/lz0_cli.lz0 /tmp/lz0_cli.out /tmp/lz0_cli.raw /tmp/lz0_cli.h /tmp/lz0_cli_hdr.c /tmp/lz0_cli_hdr /tmp/lz0_cli_1g.lz0

tests/test_vectors: tests/test_vectors.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_vectors.c $(LZ0_SRC) $(LZ0DEC_SRC)

vectors: tests/test_vectors
	./tests/test_vectors

tests/test_boundary: tests/test_boundary.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_boundary.c $(LZ0_SRC) $(LZ0DEC_SRC)

boundary: tests/test_boundary
	./tests/test_boundary

tests/test_malformed: tests/test_malformed.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_malformed.c $(LZ0_SRC) $(LZ0DEC_SRC)

malformed: tests/test_malformed
	./tests/test_malformed

tests/test_c89_min: tests/test_c89_min.c lz0/lz0dec_min.h
	$(CC) -O2 -std=c89 -pedantic -Wall -Wextra -Werror -Ilz0 -o $@ tests/test_c89_min.c

c89_min: tests/test_c89_min
	./tests/test_c89_min

tests/test_guard: tests/test_guard.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_guard.c $(LZ0_SRC) $(LZ0DEC_SRC)

# Guard-page memory-safety + differential test (all decoders vs lz0dec_ref)
guard: tests/test_guard
	./tests/test_guard

tests/test_fuzz: tests/test_fuzz.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_fuzz.c $(LZ0_SRC) $(LZ0DEC_SRC)

fuzz: tests/test_fuzz
	./tests/test_fuzz

tests/fuzz_libfuzzer: tests/fuzz_libfuzzer.c $(LZ0_SRC) $(LZ0DEC_SRC)
	clang -O2 -g -fsanitize=fuzzer,address,undefined -Izx0_compressor -Izx0_decompressor -Ilz0 -DLZ0_VERSION=\"$(VERSION)\" -o $@ tests/fuzz_libfuzzer.c $(LZ0_SRC) $(LZ0DEC_SRC)

fuzz_libfuzzer: tests/fuzz_libfuzzer
	./tests/fuzz_libfuzzer -max_total_time=10

tests/test_simd: tests/test_simd.c $(LZ0_SIMD_SRC) lz0/lz0_simd.h
	$(CC) $(CFLAGS) -o $@ tests/test_simd.c $(LZ0_SIMD_SRC)

# Differential test: every SIMD tier of every encoder kernel against the C
# reference, inputs placed against a PROT_NONE guard page.
simd: tests/test_simd
	./tests/test_simd

tests/test_sa_probe: tests/test_sa_probe.c lz0/lz0_cost.c lz0/lz0_detect.c lz0/lz0_parse.c lz0/lz0_emit.c lz0/lz0_decompress.c lz0/lz0_compress.c lz0/lz0_ultra.c $(LZ0_SIMD_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_sa_probe.c lz0/lz0_cost.c lz0/lz0_detect.c lz0/lz0_parse.c lz0/lz0_emit.c lz0/lz0_decompress.c lz0/lz0_compress.c lz0/lz0_ultra.c $(LZ0_SIMD_SRC) -lm

sa_probe: tests/test_sa_probe
	./tests/test_sa_probe

tests/test_threadsafe: tests/test_threadsafe.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -pthread -o $@ tests/test_threadsafe.c $(LZ0_SRC) $(LZ0DEC_SRC)

threadsafe: tests/test_threadsafe
	./tests/test_threadsafe

tests/test_window: tests/test_window.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_window.c $(LZ0_SRC) $(LZ0DEC_SRC)

window: tests/test_window
	./tests/test_window

tests/test_limits: tests/test_limits.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_limits.c $(LZ0_SRC) $(LZ0DEC_SRC)

limits: tests/test_limits
	./tests/test_limits

bench/lz0_enc_bench: bench/enc_bench.c $(LZ0_SRC) $(LZ0DEC_SRC)
	$(CC) $(CFLAGS) -o $@ bench/enc_bench.c $(LZ0_SRC) $(LZ0DEC_SRC) -lm

ENC_BENCH_FILES ?= bench/corpus/*
ENC_BENCH_LEVELS ?= 1,3,6,8,9
ENC_BENCH_REPS ?= 3

# Encoder speed + bit-exactness: per file/level size, FNV-1a hash of the
# compressed stream, best-of-N time; every stream is decoded by three decoders.
enc_bench: bench/lz0_enc_bench
	./bench/lz0_enc_bench $(ENC_BENCH_REPS) $(ENC_BENCH_LEVELS) $(ENC_BENCH_FILES)

# Same streams with each SIMD tier forced: hashes must be identical.
enc_tiers: bench/lz0_enc_bench
	@ref=$$(LZ0_SIMD=0 ./bench/lz0_enc_bench 1 1,6,9 bench/corpus/cp.html bench/corpus/fields.c bench/corpus/sum | awk '/ L[169] /{print $$1,$$2,$$4,$$5}'); \
	tiers="1 0"; case "$$(uname -m)" in x86_64|amd64) tiers="2 1 0";; esac; \
	for t in $$tiers; do \
		echo "== LZ0_SIMD=$$t"; \
		out=$$(LZ0_SIMD=$$t ./bench/lz0_enc_bench 1 1,6,9 bench/corpus/cp.html bench/corpus/fields.c bench/corpus/sum); \
		echo "$$out" | grep -v TOTAL; \
		cur=$$(echo "$$out" | awk '/ L[169] /{print $$1,$$2,$$4,$$5}'); \
		test "$$cur" = "$$ref" || { echo "FAIL: SIMD tier $$t hash mismatch!"; exit 1; }; \
	done

bench/lz0_find_bench: bench/find_bench.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/find_bench.c $(LZ0_SRC)

FIND_BENCH_LEVELS ?= 1,6,8,9

# Match-finder alone (insert + find_matches at every position): best-of-N
# time and an FNV-1a hash of every candidate list. Two builds return the
# same candidates iff all hashes match.
find_bench: bench/lz0_find_bench
	./bench/lz0_find_bench $(ENC_BENCH_REPS) $(FIND_BENCH_LEVELS) $(ENC_BENCH_FILES)

bench/lz0_mem_peak: bench/mem_peak.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ bench/mem_peak.c $(LZ0_SRC)

MEM_PEAK_LEVELS ?= 1,3,6,8,9

# Encoder peak heap (exact, allocator interposed) + stream hash per file/level.
mem_peak: bench/lz0_mem_peak
	./bench/lz0_mem_peak $(MEM_PEAK_LEVELS) $(ENC_BENCH_FILES)

SANITIZE_CFLAGS = -fsanitize=address,undefined -fno-omit-frame-pointer -g -O2 -std=c11 -D_POSIX_C_SOURCE=200809L $(DARWIN_CFLAGS) -Wall -Wextra -Wno-unused-parameter -Izx0_compressor -Izx0_decompressor -Ilz0

sanitize:
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_vectors tests/test_vectors.c $(LZ0_SRC) $(LZ0DEC_SRC)
	./tests/test_vectors
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_boundary tests/test_boundary.c $(LZ0_SRC) $(LZ0DEC_SRC)
	./tests/test_boundary
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_malformed tests/test_malformed.c $(LZ0_SRC) $(LZ0DEC_SRC)
	./tests/test_malformed
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_fuzz tests/test_fuzz.c $(LZ0_SRC) $(LZ0DEC_SRC)
	./tests/test_fuzz
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_simd tests/test_simd.c $(LZ0_SIMD_SRC)
	./tests/test_simd 50000
	$(CC) $(SANITIZE_CFLAGS) -o tests/test_limits tests/test_limits.c $(LZ0_SRC) $(LZ0DEC_SRC)
	./tests/test_limits
	@echo "All tests passed cleanly under ASan + UBSan."

valgrind: bin/lz0
	valgrind --leak-check=full --error-exitcode=1 ./bin/lz0 c -f README.md /tmp/lz0_vg.lz0
	valgrind --leak-check=full --error-exitcode=1 ./bin/lz0 d -f /tmp/lz0_vg.lz0 /tmp/lz0_vg.out
	cmp README.md /tmp/lz0_vg.out
	rm -f /tmp/lz0_vg.lz0 /tmp/lz0_vg.out
	@echo "Valgrind: zero leaks detected."

bin/lz0dec_ultra_tiny_x86_16.bin: lz0/lz0dec_ultra_tiny_x86_16.S
	mkdir -p bin
	as --32 $< -o $@.o
	objcopy -O binary -j .text $@.o $@
	rm -f $@.o

tests/test_ultra16: tests/test_ultra16.c $(LZ0_SRC)
	$(CC) $(CFLAGS) -o $@ tests/test_ultra16.c $(LZ0_SRC)

ultra16: bin/lz0dec_ultra_tiny_x86_16.bin tests/test_ultra16
	./tests/test_ultra16

ULTRA16_TARGET := $(if $(and $(filter Linux,$(UNAME_S)),$(filter x86_64 amd64,$(UNAME_M))),ultra16,)

test: smoke bounds limits bench/lz0_bench vectors boundary malformed c89_min guard simd sa_probe threadsafe window $(ULTRA16_TARGET)
	./bench/lz0_bench --quick

ARM64_CC ?= aarch64-linux-gnu-gcc
ARM64_EMU ?= $(shell command -v qemu-aarch64-static 2>/dev/null || echo qemu-aarch64)
ARM64_CFLAGS = -O3 -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Izx0_compressor -Izx0_decompressor -Ilz0 -DLZ0_VERSION=\"$(VERSION)\" -static
ARM64_DEC_SRC = lz0/lz0dec_ref.c lz0/lz0dec_min.c lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S

test_arm64: lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S
	@echo "=== Cross-compiling and running ARM64 / AArch64 tests under QEMU ==="
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_vectors_arm64 tests/test_vectors.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_vectors_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_boundary_arm64 tests/test_boundary.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_boundary_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_malformed_arm64 tests/test_malformed.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_malformed_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_fuzz_arm64 tests/test_fuzz.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_fuzz_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_guard_arm64 tests/test_guard.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_guard_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_simd_arm64 tests/test_simd.c $(LZ0_SIMD_SRC)
	$(ARM64_EMU) ./tests/test_simd_arm64 50000
	$(ARM64_CC) $(ARM64_CFLAGS) -Wno-unused-parameter -o tests/test_sa_probe_arm64 tests/test_sa_probe.c lz0/lz0_cost.c lz0/lz0_detect.c lz0/lz0_parse.c lz0/lz0_emit.c lz0/lz0_decompress.c lz0/lz0_compress.c lz0/lz0_ultra.c $(LZ0_SIMD_SRC) -lm
	$(ARM64_EMU) ./tests/test_sa_probe_arm64
	$(ARM64_CC) $(ARM64_CFLAGS) -o tests/test_limits_arm64 tests/test_limits.c $(LZ0_SRC) $(ARM64_DEC_SRC)
	$(ARM64_EMU) ./tests/test_limits_arm64
	@echo "All ARM64 (AArch64) tests passed cleanly under QEMU!"

arm64: test_arm64

RISCV64_CC ?= riscv64-linux-gnu-gcc
RISCV64_EMU ?= $(shell command -v qemu-riscv64-static 2>/dev/null || echo qemu-riscv64)
# Same emulator with the V extension enabled (exercises the RVV encoder tier).
RISCV64_EMU_V ?= $(RISCV64_EMU) -cpu rv64,v=true,vlen=128
RISCV64_CFLAGS = -O3 -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Izx0_compressor -Izx0_decompressor -Ilz0 -DLZ0_VERSION=\"$(VERSION)\" -static
RISCV64_DEC_SRC = lz0/lz0dec_ref.c lz0/lz0dec_min.c lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S

test_riscv64: lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S
	@echo "=== Cross-compiling and running RISC-V 64 tests under QEMU ==="
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_vectors_riscv64 tests/test_vectors.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_vectors_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_boundary_riscv64 tests/test_boundary.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_boundary_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_malformed_riscv64 tests/test_malformed.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_malformed_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_fuzz_riscv64 tests/test_fuzz.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_fuzz_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_guard_riscv64 tests/test_guard.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_guard_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_simd_riscv64 tests/test_simd.c $(LZ0_SIMD_SRC)
	$(RISCV64_EMU) ./tests/test_simd_riscv64 20000
	$(RISCV64_EMU_V) ./tests/test_simd_riscv64 20000
	$(RISCV64_EMU_V) ./tests/test_vectors_riscv64
	$(RISCV64_EMU_V) ./tests/test_fuzz_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -Wno-unused-parameter -o tests/test_sa_probe_riscv64 tests/test_sa_probe.c lz0/lz0_cost.c lz0/lz0_detect.c lz0/lz0_parse.c lz0/lz0_emit.c lz0/lz0_decompress.c lz0/lz0_compress.c lz0/lz0_ultra.c $(LZ0_SIMD_SRC) -lm
	$(RISCV64_EMU_V) ./tests/test_sa_probe_riscv64
	$(RISCV64_CC) $(RISCV64_CFLAGS) -o tests/test_limits_riscv64 tests/test_limits.c $(LZ0_SRC) $(RISCV64_DEC_SRC)
	$(RISCV64_EMU) ./tests/test_limits_riscv64
	@echo "All RISC-V 64 tests passed cleanly under QEMU!"

riscv64: test_riscv64

RISCV32_CLANG ?= clang
RISCV32_LLD ?= $(shell command -v ld.lld 2>/dev/null || find $(HOME)/.rustup -name ld.lld 2>/dev/null | head -n 1)
RISCV32_EMU ?= $(shell command -v qemu-riscv32-static 2>/dev/null || echo qemu-riscv32)
RISCV32_DEC_SRC = lz0/lz0dec_tiny_riscv32.S lz0/lz0dec_ultra_tiny_riscv32.S

test_riscv32: bin/lz0 tests/test_rv32.c $(RISCV32_DEC_SRC)
	@echo "=== Cross-compiling and running RISC-V 32 (RV32IC) tests under QEMU ==="
	@test -n "$(RISCV32_LLD)" || { echo "error: ld.lld not found (install lld or set RISCV32_LLD)"; exit 1; }
	mkdir -p tests/.rv32_obj
	$(RISCV32_CLANG) --target=riscv32 -march=rv32ic -mabi=ilp32 -ffreestanding -fno-builtin -nostdlib -O2 -std=c11 -Wall -Wextra -Ilz0 -c tests/test_rv32.c -o tests/.rv32_obj/test_rv32.o
	$(RISCV32_CLANG) --target=riscv32 -march=rv32ic -mabi=ilp32 -c lz0/lz0dec_tiny_riscv32.S -o tests/.rv32_obj/tiny.o
	$(RISCV32_CLANG) --target=riscv32 -march=rv32ic -mabi=ilp32 -c lz0/lz0dec_ultra_tiny_riscv32.S -o tests/.rv32_obj/utiny.o
	$(RISCV32_LLD) -m elf32lriscv -static tests/.rv32_obj/*.o -o tests/test_rv32_elf
	rm -rf tests/.rv32_obj
	$(RISCV32_EMU) ./tests/test_rv32_elf < /dev/null
	$(PYTHON) -c 'import struct,subprocess,tempfile,os,sys; files=["bench/corpus/fields.c","bench/corpus/grammar.lsp","bench/corpus/xargs.1","bench/corpus/cp.html","bench/corpus/sum","bench/corpus/alice29.txt","bench/corpus/lz0_win64.exe"]; exec("with tempfile.TemporaryDirectory() as d:\n p=os.path.join(d,\"c.lz0\")\n for f in files:\n  o=open(f,\"rb\").read()\n  for l in (1,6,9):\n   subprocess.run([\"./bin/lz0\",\"c\",\"-f\",f\"-{l}\",f,p],check=True,stdout=subprocess.DEVNULL)\n   r=open(p,\"rb\").read()[8:]\n   sys.stdout.buffer.write(struct.pack(\"<II\",len(r),len(o))+r+o)")' | $(RISCV32_EMU) ./tests/test_rv32_elf
	@echo "All RISC-V 32 (RV32IC) tests passed cleanly under QEMU!"

riscv32: test_riscv32

ARM32_CLANG ?= clang
ARM32_LLD ?= $(shell command -v ld.lld 2>/dev/null || find $(HOME)/.rustup -name ld.lld 2>/dev/null | head -n 1)
ARM32_EMU ?= $(shell command -v qemu-arm-static 2>/dev/null || echo qemu-arm)
ARM32_TARGET = --target=armv6m-none-eabi -mcpu=cortex-m0plus -march=armv6-m -mthumb
ARM32_DEC_SRC = lz0/lz0dec_tiny_armv6m.S lz0/lz0dec_ultra_tiny_armv6m.S

# ---- Z80 (8-bit): assembled with z80asm to raw position-dependent blobs ----
# The decoders have a register-level interface (no C ABI); tests/test_z80.c
# executes the machine code in a Z80 interpreter instead of a C call.
Z80ASM ?= z80asm
Z80ASM_BIN := $(shell command -v $(Z80ASM) 2>/dev/null)
Z80_CHECK = @test -n "$(Z80ASM_BIN)" || { echo "error: $(Z80ASM) not found (install z80asm or set Z80ASM=...)"; exit 1; }
Z80_DEC_BIN = bin/lz0dec_tiny_z80.bin bin/lz0dec_ultra_tiny_z80.bin

bin/lz0dec_tiny_z80.bin: lz0/lz0dec_tiny_z80.S
	$(Z80_CHECK)
	mkdir -p bin
	$(Z80ASM) -o $@ $<

bin/lz0dec_ultra_tiny_z80.bin: lz0/lz0dec_ultra_tiny_z80.S
	$(Z80_CHECK)
	mkdir -p bin
	$(Z80ASM) -o $@ $<

tests/test_z80: tests/test_z80.c $(LZ0_SRC) lz0/lz0dec_min.c
	$(CC) $(CFLAGS) -o $@ tests/test_z80.c lz0/lz0dec_min.c $(LZ0_SRC)

z80: $(Z80_DEC_BIN)
	@ls -l $(Z80_DEC_BIN)

test_z80: $(Z80_DEC_BIN) tests/test_z80
	$(Z80_CHECK)
	@echo "=== Z80 decoder tests (machine code executed by tests/test_z80.c) ==="
	./tests/test_z80 bin/lz0dec_tiny_z80.bin bin/lz0dec_ultra_tiny_z80.bin

test_armv6m: bin/lz0 tests/test_armv6m.c $(ARM32_DEC_SRC)
	@echo "=== Cross-compiling and running ARMv6-M (Cortex-M0+) tests under QEMU ==="
	@test -n "$(ARM32_LLD)" || { echo "error: ld.lld not found (install lld or set ARM32_LLD)"; exit 1; }
	mkdir -p tests/.armv6m_obj
	$(ARM32_CLANG) $(ARM32_TARGET) -ffreestanding -fno-builtin -nostdlib -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter -Ilz0 -c tests/test_armv6m.c -o tests/.armv6m_obj/test_armv6m.o
	$(ARM32_CLANG) $(ARM32_TARGET) -c lz0/lz0dec_tiny_armv6m.S -o tests/.armv6m_obj/tiny.o
	$(ARM32_CLANG) $(ARM32_TARGET) -c lz0/lz0dec_ultra_tiny_armv6m.S -o tests/.armv6m_obj/utiny.o
	$(ARM32_LLD) -m armelf_linux_eabi -static -e _start tests/.armv6m_obj/*.o -o tests/test_armv6m_elf
	@size tests/.armv6m_obj/tiny.o tests/.armv6m_obj/utiny.o || true
	rm -rf tests/.armv6m_obj
	$(ARM32_EMU) ./tests/test_armv6m_elf < /dev/null
	$(PYTHON) -c 'import struct,subprocess,tempfile,os,sys; files=["bench/corpus/fields.c","bench/corpus/grammar.lsp","bench/corpus/xargs.1","bench/corpus/cp.html","bench/corpus/sum","bench/corpus/alice29.txt","bench/corpus/lz0_win64.exe"]; exec("with tempfile.TemporaryDirectory() as d:\n p=os.path.join(d,\"c.lz0\")\n for f in files:\n  o=open(f,\"rb\").read()\n  for l in (1,6,9):\n   subprocess.run([\"./bin/lz0\",\"c\",\"-f\",f\"-{l}\",f,p],check=True,stdout=subprocess.DEVNULL)\n   r=open(p,\"rb\").read()[8:]\n   sys.stdout.buffer.write(struct.pack(\"<II\",len(r),len(o))+r+o)")' | $(ARM32_EMU) ./tests/test_armv6m_elf
	@echo "All ARMv6-M (Cortex-M0+) tests passed cleanly under QEMU!"

armv6m: test_armv6m

RUN_WIN ?= WINEDEBUG=-all wine
WIN_DEC_SRC = lz0/lz0dec_ref.c lz0/lz0dec_min.c lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S

test_windows: windows
	@echo "=== Cross-compiling and running Win64 tests ==="
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_vectors.exe tests/test_vectors.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_vectors.exe
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_boundary.exe tests/test_boundary.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_boundary.exe
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_malformed.exe tests/test_malformed.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_malformed.exe
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_fuzz.exe tests/test_fuzz.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_fuzz.exe
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_simd.exe tests/test_simd.c $(LZ0_SIMD_SRC)
	$(RUN_WIN) ./tests/test_simd.exe 50000
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_limits.exe tests/test_limits.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_limits.exe
	$(MINGW_CC) $(CFLAGS) -static -o tests/test_window.exe tests/test_window.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_window.exe
	$(MINGW_CC) $(CFLAGS) -pthread -static -o tests/test_threadsafe.exe tests/test_threadsafe.c $(LZ0_SRC) $(WIN_DEC_SRC)
	$(RUN_WIN) ./tests/test_threadsafe.exe
	$(RUN_WIN) ./bin/lz0.exe c -f tests/vectors/literals.bin build_win_cli.lz0
	$(RUN_WIN) ./bin/lz0dec.exe -e fast build_win_cli.lz0 build_win_cli.out
	cmp tests/vectors/literals.bin build_win_cli.out
	$(RUN_WIN) ./bin/lz0dec.exe -e tiny build_win_cli.lz0 build_win_cli.out
	cmp tests/vectors/literals.bin build_win_cli.out
	$(RUN_WIN) ./bin/lz0dec.exe -e ultra_tiny build_win_cli.lz0 build_win_cli.out
	cmp tests/vectors/literals.bin build_win_cli.out
	rm -f build_win_cli.lz0 build_win_cli.out
	@echo "All Win64 tests passed cleanly!"

clean:
	rm -f bench/lz0_* bench/dump_rep bench/debug_a3 bench/count_bench bench/scatter_bench
	rm -f bin/lz0* tests/test_vectors tests/test_boundary tests/test_malformed tests/test_c89_min tests/test_fuzz tests/fuzz_libfuzzer tests/test_guard tests/test_simd tests/test_sa_probe tests/test_threadsafe tests/test_window tests/test_limits tests/test_ultra16 tests/test_guard_rust tests/test_rv32_elf tests/test_armv6m_elf tests/test_z80 tests/*_arm64 tests/*_riscv64 tests/*.exe
	rm -rf dist build

CARGO ?= $(shell command -v cargo 2>/dev/null || echo $(HOME)/.cargo/bin/cargo)
RUST_LDLIBS := $(if $(filter Darwin,$(UNAME_S)),-lm,-lpthread -ldl -lm)
RUST_SRC = rust/Cargo.toml rust/lz0-dec/Cargo.toml rust/lz0-dec-ffi/Cargo.toml rust/lz0-sys/Cargo.toml rust/lz0/Cargo.toml $(wildcard rust/lz0-dec/src/*.rs) $(wildcard rust/lz0-dec-ffi/src/*.rs) $(wildcard rust/lz0-sys/src/*.rs) rust/lz0-sys/build.rs $(wildcard rust/lz0-sys/csrc/*) $(wildcard rust/lz0/src/*.rs)

rust/target/release/liblz0_dec_ffi.a: $(RUST_SRC)
	PATH="$(HOME)/.cargo/bin:$(PATH)" $(CARGO) build --manifest-path rust/Cargo.toml -p lz0-dec-ffi --release

tests/test_guard_rust: tests/test_guard_rust.c $(LZ0_SRC) lz0/lz0dec_ref.c rust/target/release/liblz0_dec_ffi.a
	$(CC) $(CFLAGS) -o $@ tests/test_guard_rust.c $(LZ0_SRC) lz0/lz0dec_ref.c rust/target/release/liblz0_dec_ffi.a $(RUST_LDLIBS)

test_rust: tests/test_guard_rust
	for f in rust/lz0-sys/csrc/*; do cmp -s "$$f" "lz0/$$(basename "$$f")" || { echo "error: $$f differs from lz0/$$(basename "$$f")"; exit 1; }; done
	PATH="$(HOME)/.cargo/bin:$(PATH)" $(CARGO) test --manifest-path rust/Cargo.toml -p lz0-dec --no-default-features
	PATH="$(HOME)/.cargo/bin:$(PATH)" $(CARGO) test --manifest-path rust/Cargo.toml -p lz0-dec --all-features
	PATH="$(HOME)/.cargo/bin:$(PATH)" $(CARGO) test --manifest-path rust/Cargo.toml -p lz0 --no-default-features
	PATH="$(HOME)/.cargo/bin:$(PATH)" $(CARGO) test --manifest-path rust/Cargo.toml -p lz0 --all-features
	./tests/test_guard_rust

bench/lz0_bench_dec_rust: bench/bench_dec_rust.c $(LZ0_SRC) $(LZ0DEC_SRC) rust/target/release/liblz0_dec_ffi.a
	$(CC) $(CFLAGS) -o $@ bench/bench_dec_rust.c $(LZ0_SRC) $(LZ0DEC_SRC) rust/target/release/liblz0_dec_ffi.a $(RUST_LDLIBS)

bench_dec_rust: bench/lz0_bench_dec_rust
	./bench/lz0_bench_dec_rust

PYTHON ?= python3

test_python: bin/lz0
	$(PYTHON) -m unittest discover -s python -p "test_*.py" -v

FPC ?= fpc

test_pascal: bin/lz0 bin/lz0dec
	mkdir -p build/pascal
	$(FPC) -O2 -Cr -Co -Ct -gh -vewnh -Fupascal -FEbuild/pascal pascal/test_lz0.pas
	./build/pascal/test_lz0
	$(FPC) -O3 -Cr -Co -vewnh -Fupascal -FEbuild/pascal pascal/lz0cli.pas
	./build/pascal/lz0cli e tests/vectors/mixed.bin build/pascal/mixed.lz0
	./bin/lz0 -t -q build/pascal/mixed.lz0
	./build/pascal/lz0cli d build/pascal/mixed.lz0 build/pascal/mixed.out
	cmp tests/vectors/mixed.bin build/pascal/mixed.out

GO ?= go

test_go: bin/lz0
	cd go && $(GO) test -v ./...

NODE ?= node

test_js: bin/lz0
	$(NODE) --test js/test_lz0.mjs

bench_dec_js: bin/lz0
	$(NODE) js/bench_lz0.mjs

wasm:
	./wasm/build.sh

test_wasm: wasm/lz0.wasm
	$(NODE) --test wasm/test_wasm.mjs

bench_wasm: bin/lz0 wasm/lz0.wasm
	$(NODE) wasm/bench_wasm.mjs

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
LIBDIR ?= $(PREFIX)/lib
INCLUDEDIR ?= $(PREFIX)/include
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
AR ?= ar

build/liblz0.a: $(LZ0_SRC)
	mkdir -p build/obj
	for s in $(LZ0_SRC); do \
		$(CC) $(CFLAGS) -c "$$s" -o "build/obj/$$(basename $$s).o" || exit 1; \
	done
	rm -f $@
	$(AR) rcs $@ build/obj/*.o

build/liblz0dec.a: $(LZ0DEC_SRC)
	mkdir -p build/obj_dec
	for s in $(LZ0DEC_SRC); do \
		$(CC) $(CFLAGS) -c "$$s" -o "build/obj_dec/$$(basename $$s).o" || exit 1; \
	done
	rm -f $@
	$(AR) rcs $@ build/obj_dec/*.o

build/lz0.pc: lz0.pc.in
	mkdir -p build
	sed -e 's|@PREFIX@|$(PREFIX)|g' \
	    -e 's|@LIBDIR@|$(LIBDIR)|g' \
	    -e 's|@INCLUDEDIR@|$(INCLUDEDIR)|g' \
	    -e 's|@VERSION@|$(VERSION)|g' lz0.pc.in > $@

.PHONY: lib install
lib: build/liblz0.a build/liblz0dec.a build/lz0.pc

install: bin/lz0 bin/lz0dec lib
	install -d "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(LIBDIR)" "$(DESTDIR)$(INCLUDEDIR)" "$(DESTDIR)$(PKGCONFIGDIR)"
	install -m 755 bin/lz0 bin/lz0dec "$(DESTDIR)$(BINDIR)/"
	install -m 644 build/liblz0.a build/liblz0dec.a "$(DESTDIR)$(LIBDIR)/"
	install -m 644 lz0/lz0.h lz0/lz0dec.h lz0/lz0dec_min.h "$(DESTDIR)$(INCLUDEDIR)/"
	install -m 644 build/lz0.pc "$(DESTDIR)$(PKGCONFIGDIR)/"
