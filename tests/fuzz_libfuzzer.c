/* LibFuzzer target for LZ0 raw streams, LZ01 containers, and round-trips. */
#include "lz0.h"
#include "lz0dec.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void lz0_fuzz_trap(void) {
    __builtin_trap();
}

static int has_host_asm_decoders(void) {
#if ((defined(__ELF__) || defined(_WIN32) || defined(__APPLE__)) && \
     (defined(__x86_64__) || defined(_M_X64))) || \
    ((defined(__ELF__) || defined(__APPLE__)) && \
     (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_WIN32)) || \
    (defined(__ELF__) && defined(__riscv) && __riscv_xlen == 64 && !defined(_WIN32))
    return 1;
#else
    return 0;
#endif
}

typedef int64_t (*ex_dec_fn)(const unsigned char *, size_t, unsigned char *, size_t);
typedef int (*asm_dec_fn)(const unsigned char *, int, unsigned char *, int);

static void check_asm_decoders(const uint8_t *data, int in_sz,
                               unsigned char *out, int cap, int with_canary,
                               int64_t expected_rc, const unsigned char *ref) {
    static const asm_dec_fn fns[3] = {
        lz0dec_compact, lz0dec_fast, lz0dec_tiny
    };
    for (size_t i = 0; i < 3; i++) {
        if (expected_rc > 0)
            memset(out, 0x5A, (size_t)expected_rc);
        if (with_canary)
            memset(out + cap, 0xA5, 64);
        int r = fns[i](data, in_sz, out, cap);
        if ((int64_t)r != expected_rc ||
            (expected_rc > 0 && memcmp(out, ref, (size_t)expected_rc) != 0))
            lz0_fuzz_trap();
        if (with_canary) {
            for (size_t k = 0; k < 64; k++) {
                if (out[cap + k] != 0xA5)
                    lz0_fuzz_trap();
            }
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static unsigned char out_a[65536];
    static unsigned char out_b[65536];
    static unsigned char out_c[65536];
    static unsigned char out_asm[65536 + 64];

    size_t cap = (size > 0) ? ((size_t)(data[0] & 63u) + 1u) * 1024u : 64u;
    if (cap > sizeof(out_a))
        cap = sizeof(out_a);

    /* 1. Raw decoder parity across C (_ex/min/ref) and host ASM (compact/fast/tiny). */
    int64_t ra = lz0_decompress_ex(data, size, out_a, cap);
    int64_t rb = lz0dec_min_ex(data, size, out_b, cap);
    int64_t rc = lz0dec_ref_ex(data, size, out_c, cap);
    if (ra != rb || ra != rc)
        lz0_fuzz_trap();
    if (ra > 0 && (memcmp(out_a, out_b, (size_t)ra) != 0 ||
                   memcmp(out_a, out_c, (size_t)ra) != 0))
        lz0_fuzz_trap();

    if (has_host_asm_decoders() && size <= (size_t)INT_MAX && cap <= (size_t)INT_MAX)
        check_asm_decoders(data, (int)size, out_asm, (int)cap, 1, ra, out_a);

    /* Exact-capacity decode check when cap == ra (tight buffer / redzone). */
    if (ra > 0 && (size_t)ra <= (size_t)INT_MAX) {
        static const ex_dec_fn ex_fns[3] = {
            lz0_decompress_ex, lz0dec_min_ex, lz0dec_ref_ex
        };
        size_t exact_cap = (size_t)ra;
        unsigned char *exact = (unsigned char *)malloc(exact_cap);
        if (exact) {
            for (size_t i = 0; i < 3; i++) {
                memset(exact, 0x5A, exact_cap);
                if (ex_fns[i](data, size, exact, exact_cap) != ra ||
                    memcmp(exact, out_a, exact_cap) != 0)
                    lz0_fuzz_trap();
            }
            if (has_host_asm_decoders() && size <= (size_t)INT_MAX)
                check_asm_decoders(data, (int)size, exact, (int)exact_cap, 0, ra, out_a);
            free(exact);
        }
    }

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

