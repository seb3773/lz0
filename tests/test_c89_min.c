/*
 * test_c89_min.c - Strict ANSI C89 test for lz0dec_min.h without int64_t.
 * Compiled with -std=c89 -pedantic -Wall -Wextra -Werror -DLZ0DEC_NO_INT64.
 */
#define LZ0DEC_NO_INT64
#define LZ0DEC_STATIC
#define LZ0DEC_IMPLEMENTATION
#include "lz0dec_min.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *read_file(const char *path, int *sz_out) {
    FILE *f;
    long sz;
    unsigned char *buf;

    f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (unsigned char *)malloc((size_t)(sz > 0 ? sz : 1));
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *sz_out = (int)sz;
    return buf;
}

static int test_vectors(void) {
    static const char *names[] = {
        "onebyte", "literals", "overlap", "mixed",
        "matchlast", "matchnew", "eof_after_lit"
    };
    size_t i;
    int bad = 0;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char p_bin[128], p_raw[128];
        unsigned char *expected, *raw, *out;
        int esz = 0, rsz = 0, got;

        sprintf(p_bin, "tests/vectors/%s.bin", names[i]);
        sprintf(p_raw, "tests/vectors/%s.lz0raw", names[i]);
        expected = read_file(p_bin, &esz);
        raw = read_file(p_raw, &rsz);
        out = (unsigned char *)malloc((size_t)(esz > 0 ? esz : 1));
        if (!expected || !raw || !out) {
            bad = 1;
        } else {
            got = lz0dec_min(raw, rsz, out, esz);
            if (got != esz || memcmp(out, expected, (size_t)esz) != 0) {
                fprintf(stderr, "c89 vector FAIL: %s (got=%d exp=%d)\n",
                        names[i], got, esz);
                bad = 1;
            }
        }
        free(expected);
        free(raw);
        free(out);
    }
    return bad;
}

static int test_malformed(void) {
    unsigned char out[64];
    unsigned char zeros[64];
    unsigned char *mixed;
    int msz = 0, i, bad = 0;

    /* 1-byte literal 'A' (stop=1), decision=1, flag=1 (0xE0 = 1110_0000),
       then 5 + 48 + 5 zero bits + stop bit 1 -> msb with >= 26 pairs (>= 2^26 >= 2^24).
       Tests 32-bit shift-overflow defense on msb * 256. */
    static const unsigned char msb_ge_2p24[] = {
        0xE0, 0x41,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04,
        0xFF, 0x00, 0x80
    };
    /* Literal length 2^30 (30 zero pairs) -> Elias overflow */
    static const unsigned char elias_2p30[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x41
    };

    memset(zeros, 0, sizeof(zeros));
    if (lz0dec_min(NULL, 4, out, 64) != -1 ||
        lz0dec_min(zeros, 0, out, 64) != -1 ||
        lz0dec_min(zeros, -1, out, 64) != -1 ||
        lz0dec_min(zeros, 4, NULL, 64) != -1 ||
        lz0dec_min(zeros, 4, out, 0) != -1 ||
        lz0dec_min(zeros, 64, out, 64) != -1 ||
        lz0dec_min(msb_ge_2p24, (int)sizeof(msb_ge_2p24), out, 64) != -1 ||
        lz0dec_min(elias_2p30, (int)sizeof(elias_2p30), out, 64) != -1) {
        fprintf(stderr, "c89 malformed check FAIL\n");
        bad = 1;
    }

    mixed = read_file("tests/vectors/mixed.lz0raw", &msz);
    if (!mixed || msz <= 1) {
        bad = 1;
    } else {
        if (lz0dec_min(mixed, msz, out, 4) != -1)
            bad = 1;
        for (i = 1; i < msz; i++) {
            if (lz0dec_min(mixed, i, out, 64) != -1)
                bad = 1;
        }
    }
    free(mixed);
    return bad;
}

int main(void) {
    if (test_vectors() != 0 || test_malformed() != 0)
        return 1;
    printf("c89_min (LZ0DEC_NO_INT64, strict -std=c89 -pedantic): ok\n");
    return 0;
}
