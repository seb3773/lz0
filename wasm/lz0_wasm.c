#include "lz0.h"
#include "lz0dec_min.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WASM_EXPORT(name) __attribute__((export_name(name)))

WASM_EXPORT("lz0_wasm_alloc")
void *lz0_wasm_alloc(uint32_t size) {
    return malloc((size_t)size);
}

WASM_EXPORT("lz0_wasm_free")
void lz0_wasm_free(void *ptr) {
    free(ptr);
}

/* Compresses in[0..in_size) at the given level (1..9). When container != 0,
 * prefixes the standard 8-byte "LZ01" + LE uint32_t header. Writes the total
 * byte count to *out_len and returns a heap buffer the caller must free with
 * lz0_wasm_free(), or NULL on error. */
WASM_EXPORT("lz0_wasm_compress")
uint8_t *lz0_wasm_compress(const uint8_t *in, uint32_t in_size, int level,
                           int container, uint32_t *out_len) {
    if (!out_len)
        return NULL;
    *out_len = 0;

    lz0_config cfg;
    lz0_config_level(&cfg, level);

    unsigned char *out = NULL;
    size_t out_sz = 0;
    int rc = container
        ? lz0_compress_container(in, (size_t)in_size, &out, &out_sz, &cfg, NULL)
        : lz0_compress(in, (size_t)in_size, &out, &out_sz, &cfg, NULL);
    if (rc != 0 || out_sz > (size_t)UINT32_MAX) {
        free(out);
        return NULL;
    }
    *out_len = (uint32_t)out_sz;
    return (uint8_t *)out;
}

WASM_EXPORT("lz0_wasm_decompress_raw")
int32_t lz0_wasm_decompress_raw(const uint8_t *in, uint32_t in_size,
                                uint8_t *out, uint32_t out_cap) {
    int64_t r = lz0dec_min_ex(in, (size_t)in_size, out, (size_t)out_cap);
    if (r < 0 || r > (int64_t)INT32_MAX)
        return -1;
    return (int32_t)r;
}
