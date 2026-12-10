#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

CC="${WASM_CC:-clang}"
LLD="${WASM_LLD:-$(command -v wasm-ld || find "${HOME}/.rustup" -name "rust-lld" 2>/dev/null | head -n 1 || true)}"
if [ -z "$LLD" ]; then
  echo "error: wasm-ld / rust-lld not found (install lld or set WASM_LLD)" >&2
  exit 1
fi

LLD_ARGS=()
if [ "$(basename "$LLD")" = "rust-lld" ]; then
  LLD_ARGS=(-flavor wasm)
fi

OPT="${WASM_OPT:--O3}"
OBJ_DIR="/tmp/lz0_wasm_obj_$$"
trap 'rm -rf "$OBJ_DIR"' EXIT
mkdir -p "$OBJ_DIR"

WFLAGS="--target=wasm32 -nostdlib $OPT -std=c11 -D_POSIX_C_SOURCE=200809L -isystem wasm/sysinc -Ilz0 -Wall -Wextra -Wno-unused-parameter"

"$CC" --target=wasm32 -nostdlib "$OPT" -std=c11 -fno-builtin -isystem wasm/sysinc -Wall -Wextra -c wasm/wasm_libc.c -o "$OBJ_DIR/wasm_libc.o"
"$CC" $WFLAGS -c wasm/lz0_wasm.c -o "$OBJ_DIR/lz0_wasm.o"
# lz0_simd.c includes two 64-bit ASM struct layout _Static_assert checks guarded by C11;
# compile as C99 so scalar C tier builds cleanly on 32-bit wasm32 without touching lz0/.
"$CC" --target=wasm32 -nostdlib "$OPT" -std=c99 -isystem wasm/sysinc -Ilz0 -Wall -Wextra -Wno-unused-parameter -c lz0/lz0_simd.c -o "$OBJ_DIR/lz0_simd.o"

for f in lz0_cost lz0_detect lz0_sa lz0_bt lz0_find lz0_parse lz0_emit lz0_decompress lz0_compress lz0_ultra lz0dec_min; do
  "$CC" $WFLAGS -c "lz0/$f.c" -o "$OBJ_DIR/$f.o"
done

"$LLD" "${LLD_ARGS[@]}" --no-entry --strip-all --export-dynamic -o wasm/lz0.wasm "$OBJ_DIR"/*.o
ls -lh wasm/lz0.wasm

