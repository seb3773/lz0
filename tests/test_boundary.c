#include "lz0.h"
#include "lz0_internal.h"
#include "lz0dec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int decode_all(const char *name, const unsigned char *in, uint32_t n,
                      const unsigned char *comp, size_t csz) {
    unsigned char *a = (unsigned char *)malloc((size_t)n + 8);
    unsigned char *b = (unsigned char *)malloc((size_t)n + 8);
    unsigned char *c = (unsigned char *)malloc((size_t)n + 8);
    int bad = 0;
    if (!a || !b || !c)
        bad = 1;
    else {
        int da = lz0_decompress_to(comp, (int)csz, a, (int)n);
        int db = lz0dec_ref(comp, (int)csz, b, (int)n);
        int dc = lz0dec_min(comp, (int)csz, c, (int)n);
        if (da != (int)n || db != (int)n || dc != (int)n)
            bad = 1;
        else if (memcmp(a, in, n) || memcmp(b, in, n) || memcmp(c, in, n))
            bad = 1;
#if defined(__x86_64__) || defined(_M_X64)
        unsigned char *d = (unsigned char *)malloc((size_t)n + 8);
        if (!d)
            bad = 1;
        else {
            int dut = lz0dec_ultra_tiny_x86_64(comp, d);
            if (dut != (int)n || memcmp(d, in, n))
                bad = 1;
            int dt = lz0dec_tiny_x86_64(comp, (int)csz, d, (int)n);
            if (dt != (int)n || memcmp(d, in, n))
                bad = 1;
            int dd = lz0dec_x86_64(comp, (int)csz, d, (int)n);
            if (dd != (int)n || memcmp(d, in, n))
                bad = 1;
            int df = lz0dec_fast_x86_64(comp, (int)csz, d, (int)n);
            if (df != (int)n || memcmp(d, in, n))
                bad = 1;
            free(d);
        }
#elif defined(__aarch64__) || defined(_M_ARM64)
        unsigned char *d = (unsigned char *)malloc((size_t)n + 8);
        if (!d)
            bad = 1;
        else {
            int dut = lz0dec_ultra_tiny_arm64(comp, d);
            if (dut != (int)n || memcmp(d, in, n))
                bad = 1;
            int dt = lz0dec_tiny_arm64(comp, (int)csz, d, (int)n);
            if (dt != (int)n || memcmp(d, in, n))
                bad = 1;
            int dd = lz0dec_arm64(comp, (int)csz, d, (int)n);
            if (dd != (int)n || memcmp(d, in, n))
                bad = 1;
            int df = lz0dec_fast_arm64(comp, (int)csz, d, (int)n);
            if (df != (int)n || memcmp(d, in, n))
                bad = 1;
            free(d);
        }
#elif (defined(__riscv) && __riscv_xlen == 64)
        unsigned char *d = (unsigned char *)malloc((size_t)n + 8);
        if (!d)
            bad = 1;
        else {
            int dut = lz0dec_ultra_tiny_riscv64(comp, d);
            if (dut != (int)n || memcmp(d, in, n))
                bad = 1;
            int dt = lz0dec_tiny_riscv64(comp, (int)csz, d, (int)n);
            if (dt != (int)n || memcmp(d, in, n))
                bad = 1;
            int dd = lz0dec_riscv64(comp, (int)csz, d, (int)n);
            if (dd != (int)n || memcmp(d, in, n))
                bad = 1;
            int df = lz0dec_fast_riscv64(comp, (int)csz, d, (int)n);
            if (df != (int)n || memcmp(d, in, n))
                bad = 1;
            free(d);
        }
#endif
    }
    printf("%-16s n=%u csz=%zu %s\n", name, n, csz, bad ? "FAIL" : "ok");
    free(a);
    free(b);
    free(c);
    return bad;
}

static int emit_rt(const char *name, const unsigned char *in, uint32_t n,
                   const lz0_toklist *tl) {
    unsigned char *comp = NULL;
    size_t csz = 0;
    lz0_bitacct acct;
    if (lz0_emit(in, n, tl, &comp, &csz, &acct) != 0) {
        printf("%s: emit fail\n", name);
        return 1;
    }
    int bad = decode_all(name, in, n, comp, csz);
    free(comp);
    return bad;
}

static int test_offset(uint32_t offset, uint32_t match_len) {
    uint32_t n = offset + match_len;
    unsigned char *in = (unsigned char *)malloc(n);
    if (!in)
        return 1;
    for (uint32_t i = 0; i < offset; i++)
        in[i] = (unsigned char)(i * 131u + 17u);
    for (uint32_t i = 0; i < match_len; i++)
        in[offset + i] = in[i];
    lz0_toklist tl;
    lz0_toklist_init(&tl);
    lz0_toklist_push(&tl, 0, offset, 0);
    lz0_toklist_push(&tl, offset, match_len, offset);
    char name[64];
    snprintf(name, sizeof(name), "off=%u", offset);
    int rc = emit_rt(name, in, n, &tl);
    lz0_toklist_free(&tl);
    free(in);
    return rc;
}

static int test_len(uint32_t L) {
    uint32_t n = 1 + L;
    unsigned char *in = (unsigned char *)malloc(n);
    if (!in)
        return 1;
    in[0] = 0xA5;
    memset(in + 1, 0xA5, L);
    lz0_toklist tl;
    lz0_toklist_init(&tl);
    lz0_toklist_push(&tl, 0, 1, 0);
    lz0_toklist_push(&tl, 1, L, 1);
    char name[64];
    snprintf(name, sizeof(name), "len=%u", L);
    int rc = emit_rt(name, in, n, &tl);
    lz0_toklist_free(&tl);
    free(in);
    return rc;
}

static int test_long_then_far_mn(void) {
    /* Exercise FAST engine .Ff_new after a long match length code (n >= 9)
     * across all 8 initial bit-buffer alignments (q + 31 reaching >= 64). */
    const uint32_t off1 = 8500000u; /* msb=33204 (n=15, 31 bits) */
    const uint32_t off2 = 8450000u; /* msb=33008 (n=15, 31 bits) */
    const uint32_t long_len = 4723u; /* lc=7, Elias n=12 (25 bits) */
    const uint32_t tail_len = 32u;
    const uint32_t max_lit0 = 10u;
    const uint32_t cap = off1 + max_lit0 + long_len + 64u + tail_len;
    unsigned char *in = (unsigned char *)malloc(cap);
    if (!in)
        return 1;
    for (uint32_t i = 0; i < off1; i++)
        in[i] = (unsigned char)((i * 131u + (i >> 7) * 17u) ^ 0x5Au);

    int fail = 0;
    for (uint32_t lit0 = 1; lit0 <= max_lit0; lit0++) {
        lz0_toklist tl;
        lz0_toklist_init(&tl);
        uint32_t p = 0;
        lz0_toklist_push(&tl, p, off1 + lit0, 0);
        p += off1 + lit0;
        for (uint32_t k = 0; k < long_len; k++)
            in[p + k] = in[p - off1 + k];
        lz0_toklist_push(&tl, p, long_len, off1);
        p += long_len;
        for (uint32_t k = 0; k < 15u; k++)
            in[p + k] = in[p - off2 + k];
        lz0_toklist_push(&tl, p, 15u, off2);
        p += 15u;
        for (uint32_t k = 0; k < tail_len; k++)
            in[p + k] = (unsigned char)(k ^ 0xA3u);
        lz0_toklist_push(&tl, p, tail_len, 0);
        p += tail_len;

        char name[64];
        snprintf(name, sizeof(name), "far_mn_lit%u", lit0);
        fail |= emit_rt(name, in, p, &tl);
        lz0_toklist_free(&tl);
    }

    /* Also exercise .F_after_lit -> long MatchLast -> far MatchNew */
    for (uint32_t lit1 = 1; lit1 <= 8u; lit1++) {
        lz0_toklist tl;
        lz0_toklist_init(&tl);
        uint32_t p = 0;
        lz0_toklist_push(&tl, p, off1, 0);
        p += off1;
        for (uint32_t k = 0; k < 15u; k++)
            in[p + k] = in[p - 100u + k];
        lz0_toklist_push(&tl, p, 15u, 100u);
        p += 15u;
        for (uint32_t k = 0; k < lit1; k++)
            in[p + k] = (unsigned char)(k + 1u);
        lz0_toklist_push(&tl, p, lit1, 0);
        p += lit1;
        for (uint32_t k = 0; k < long_len; k++)
            in[p + k] = in[p - 100u + k];
        lz0_toklist_push(&tl, p, long_len, 100u);
        p += long_len;
        for (uint32_t k = 0; k < 15u; k++)
            in[p + k] = in[p - off2 + k];
        lz0_toklist_push(&tl, p, 15u, off2);
        p += 15u;
        for (uint32_t k = 0; k < tail_len; k++)
            in[p + k] = (unsigned char)(k ^ 0x3Cu);
        lz0_toklist_push(&tl, p, tail_len, 0);
        p += tail_len;

        char name[64];
        snprintf(name, sizeof(name), "ml_far_mn%u", lit1);
        fail |= emit_rt(name, in, p, &tl);
        lz0_toklist_free(&tl);
    }
    free(in);
    return fail;
}

int main(void) {
    int fail = 0;
    const uint32_t offs[] = {1, 127, 128, 129, 32639, 32640, 32641, 65535, 131072};
    for (size_t i = 0; i < sizeof(offs) / sizeof(offs[0]); i++)
        fail |= test_offset(offs[i], 32);
    fail |= test_offset(5u * 1024u * 1024u, 64);
    fail |= test_long_then_far_mn();
    const uint32_t lens[] = {1, 2, 3, 7, 8, 9, 10, 11, 15, 16};
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++)
        fail |= test_len(lens[i]);
    return fail ? 1 : 0;
}
