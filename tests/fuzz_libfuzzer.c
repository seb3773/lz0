/* LibFuzzer target for LZ0 raw streams, LZ01 containers, and round-trips. */
#include "lz0.h"
#include "lz0dec.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void lz0_fuzz_trap(void) {
    __builtin_trap();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static unsigned char out_a[65536];
    static unsigned char out_b[65536];
    static unsigned char out_c[65536];

    size_t cap = (size > 0) ? ((size_t)(data[0] & 63u) + 1u) * 1024u : 64u;
    if (cap > sizeof(out_a))
        cap = sizeof(out_a);

    /* 1. Raw decoder parity across lz0_decompress_ex, lz0dec_min_ex, lz0dec_ref_ex. */
    int64_t ra = lz0_decompress_ex(data, size, out_a, cap);
    int64_t rb = lz0dec_min_ex(data, size, out_b, cap);
    int64_t rc = lz0dec_ref_ex(data, size, out_c, cap);
    if (ra != rb || ra != rc)
        lz0_fuzz_trap();
    if (ra > 0 && (memcmp(out_a, out_b, (size_t)ra) != 0 ||
                   memcmp(out_a, out_c, (size_t)ra) != 0))
        lz0_fuzz_trap();

    /* 2. LZ01 container decoder fuzzing (arbitrary header/payload bytes). */
    int64_t rcont = lz0_decompress_container(data, size, out_a, sizeof(out_a));
    if (rcont > (int64_t)sizeof(out_a))
        lz0_fuzz_trap();

    /* 3. Bounded container compress + decompress round-trip across levels 1..9. */
    if (size >= 1 && size <= 8193) {
        int level = 1 + (int)(data[0] % 9u);
        const uint8_t *src = data + 1;
        size_t src_sz = size - 1;
        lz0_config cfg;
        lz0_config_level(&cfg, level);
        unsigned char *comp = NULL;
        size_t csz = 0;
        if (lz0_compress_container(src, src_sz, &comp, &csz, &cfg, NULL) != 0)
            lz0_fuzz_trap();
        int64_t dec = lz0_decompress_container(comp, csz, out_b, sizeof(out_b));
        if (dec != (int64_t)src_sz ||
            (src_sz > 0 && memcmp(src, out_b, src_sz) != 0))
            lz0_fuzz_trap();
        free(comp);
    }

    return 0;
}

