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

    if (in_size == 0) {
        if (!container)
            return NULL;
        uint8_t *hdr = (uint8_t *)malloc(8u);
        if (!hdr)
            return NULL;
        hdr[0] = 'L';
        hdr[1] = 'Z';
        hdr[2] = '0';
        hdr[3] = '1';
        hdr[4] = hdr[5] = hdr[6] = hdr[7] = 0;
        *out_len = 8u;
        return hdr;
    }
    if (!in)
        return NULL;

    lz0_config cfg;
    lz0_config_level(&cfg, level);

    unsigned char *raw = NULL;
    size_t raw_sz = 0;
    if (lz0_compress(in, (size_t)in_size, &raw, &raw_sz, &cfg, NULL) != 0)
        return NULL;

    if (!container) {
        *out_len = (uint32_t)raw_sz;
        return (uint8_t *)raw;
    }

    uint8_t *pkg = (uint8_t *)malloc(8u + raw_sz);
    if (!pkg) {
        free(raw);
        return NULL;
    }
    pkg[0] = 'L';
    pkg[1] = 'Z';
    pkg[2] = '0';
    pkg[3] = '1';
    pkg[4] = (uint8_t)(in_size & 0xffu);
    pkg[5] = (uint8_t)((in_size >> 8) & 0xffu);
    pkg[6] = (uint8_t)((in_size >> 16) & 0xffu);
    pkg[7] = (uint8_t)((in_size >> 24) & 0xffu);
    memcpy(pkg + 8, raw, raw_sz);
    free(raw);
    *out_len = (uint32_t)(8u + raw_sz);
    return pkg;
}

WASM_EXPORT("lz0_wasm_decompress_raw")
int32_t lz0_wasm_decompress_raw(const uint8_t *in, uint32_t in_size,
                                uint8_t *out, uint32_t out_cap) {
    int64_t r = lz0dec_min_ex(in, (size_t)in_size, out, (size_t)out_cap);
    if (r < 0 || r > (int64_t)INT32_MAX)
        return -1;
    return (int32_t)r;
}
