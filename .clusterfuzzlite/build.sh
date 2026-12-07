#!/bin/bash -eu

mkdir -p "$WORK/obj"

C_SRCS=(
  lz0/lz0_cost.c
  lz0/lz0_find.c
  lz0/lz0_sa.c
  lz0/lz0_bt.c
  lz0/lz0_parse.c
  lz0/lz0_emit.c
  lz0/lz0_decompress.c
  lz0/lz0_compress.c
  lz0/lz0_ultra.c
  lz0/lz0_simd.c
  lz0/lz0dec_ref.c
  lz0/lz0dec_min.c
  tests/fuzz_libfuzzer.c
)

ASM_SRCS=(
  lz0/lz0_simd_x86_64.S
  lz0/lz0_simd_arm64.S
  lz0/lz0_simd_riscv64.S
)

case "$(uname -m)" in
  x86_64|amd64)
    ASM_SRCS+=(lz0/lz0dec_x86_64.S lz0/lz0dec_fast_x86_64.S lz0/lz0dec_tiny_x86_64.S lz0/lz0dec_ultra_tiny_x86_64.S)
    ;;
  aarch64|arm64)
    ASM_SRCS+=(lz0/lz0dec_arm64.S lz0/lz0dec_fast_arm64.S lz0/lz0dec_tiny_arm64.S lz0/lz0dec_ultra_tiny_arm64.S)
    ;;
  riscv64)
    ASM_SRCS+=(lz0/lz0dec_riscv64.S lz0/lz0dec_fast_riscv64.S lz0/lz0dec_tiny_riscv64.S lz0/lz0dec_ultra_tiny_riscv64.S)
    ;;
esac

OBJS=()
for s in "${C_SRCS[@]}"; do
  obj="$WORK/obj/$(basename "$s").o"
  "$CC" $CFLAGS -std=c11 -D_POSIX_C_SOURCE=200809L \
    -Ilz0 -Izx0_compressor -Izx0_decompressor -DLZ0_VERSION='"0.9.0"' \
    -c "$s" -o "$obj"
  OBJS+=("$obj")
done

for s in "${ASM_SRCS[@]}"; do
  obj="$WORK/obj/$(basename "$s").o"
  "$CC" -c "$s" -o "$obj"
  OBJS+=("$obj")
done

"$CXX" $CXXFLAGS "${OBJS[@]}" $LIB_FUZZING_ENGINE -o "$OUT/fuzz_libfuzzer"

if command -v zip >/dev/null 2>&1; then
  zip -j "$OUT/fuzz_libfuzzer_seed_corpus.zip" tests/vectors/*.lz0 tests/vectors/*.lz0raw
fi

