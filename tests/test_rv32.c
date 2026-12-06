/*
 * test_rv32.c - Freestanding RV32IC test runner executed under qemu-riscv32.
 *
 * Verifies lz0dec_tiny_riscv32 and lz0dec_ultra_tiny_riscv32 against lz0dec_min
 * using Linux RV32 mmap2 + mprotect(PROT_NONE) guard pages on both input and
 * output buffers, covering golden vectors, truncations, out_max checks, 32-bit
 * pointer/msb wrap-around defenses, bit-flip fuzzing, and optional stdin frames.
 */
#include "lz0dec.h"
#define LZ0DEC_IMPLEMENTATION
#include "lz0dec_min.h"
#include <stddef.h>
#include <stdint.h>

#define PG_SIZE 4096u
#define PROT_NONE 0
#define PROT_RW 3
#define MAP_PRIVATE_ANON 0x22

static inline int32_t rv32_sys6(int32_t nr, int32_t a, int32_t b, int32_t c,
                                int32_t d, int32_t e, int32_t f) {
    register int32_t a7 __asm__("a7") = nr;
    register int32_t a0 __asm__("a0") = a;
    register int32_t a1 __asm__("a1") = b;
    register int32_t a2 __asm__("a2") = c;
    register int32_t a3 __asm__("a3") = d;
    register int32_t a4 __asm__("a4") = e;
    register int32_t a5 __asm__("a5") = f;
    __asm__ volatile("ecall"
                     : "+r"(a0)
                     : "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5), "r"(a7)
                     : "memory");
    return a0;
}

static void rv32_write_str(const char *s) {
    size_t len = 0;
    while (s[len])
        len++;
    rv32_sys6(64 /* write */, 1, (int32_t)(uintptr_t)s, (int32_t)len, 0, 0, 0);
}

static void rv32_write_u32(uint32_t v) {
    char buf[16];
    int i = 0;
    if (v == 0)
        buf[i++] = '0';
    else {
        char tmp[16];
        int k = 0;
        while (v) {
            tmp[k++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
        while (k--)
            buf[i++] = tmp[k];
    }
    buf[i] = '\0';
    rv32_write_str(buf);
}

static int rv32_read_exact(int fd, unsigned char *dst, size_t n);

#if defined(__riscv) && (__riscv_xlen == 32)
size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}
void *memset(void *dst, int c, size_t n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    for (size_t i = 0; i < n; i++)
        d[i] = (unsigned char)c;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t n) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}
#if !defined(__riscv_mul)
unsigned int __mulsi3(unsigned int a, unsigned int b) {
    unsigned int r = 0;
    while (b) {
        if (b & 1u)
            r += a;
        a <<= 1;
        b >>= 1;
    }
    return r;
}
unsigned int __udivsi3(unsigned int a, unsigned int b) {
    unsigned int q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1u);
        if (r >= b) {
            r -= b;
            q |= 1u << i;
        }
    }
    return q;
}
unsigned int __umodsi3(unsigned int a, unsigned int b) {
    unsigned int r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1u);
        if (r >= b)
            r -= b;
    }
    return r;
}
#endif
#endif

static int rv32_read_exact(int fd, unsigned char *dst, size_t n) {
    size_t got = 0;
    while (got < n) {
        int32_t r = rv32_sys6(63 /* read */, fd, (int32_t)(uintptr_t)(dst + got),
                              (int32_t)(n - got), 0, 0, 0);
        if (r <= 0)
            return (got == 0 && r == 0) ? 0 : -1;
        got += (size_t)r;
    }
    return 1;
}

typedef struct {
    unsigned char *map;
    size_t maplen;
    unsigned char *p;
} gbuf_t;

static gbuf_t galloc_ex(size_t n, int lead) {
    gbuf_t g;
    if (n == 0)
        n = 1;
    size_t body = ((n + PG_SIZE - 1u) / PG_SIZE) * PG_SIZE;
    g.maplen = body + PG_SIZE;
    int32_t ptr = rv32_sys6(222 /* mmap2 */, 0, (int32_t)g.maplen, PROT_RW,
                            MAP_PRIVATE_ANON, -1, 0);
    if ((uint32_t)ptr > 0xfffff000u) {
        rv32_write_str("mmap2 failed\n");
        rv32_sys6(93, 2, 0, 0, 0, 0, 0);
    }
    g.map = (unsigned char *)(uintptr_t)ptr;
    unsigned char *guard = lead ? g.map : g.map + body;
    if (rv32_sys6(226 /* mprotect */, (int32_t)(uintptr_t)guard,
                  (int32_t)PG_SIZE, PROT_NONE, 0, 0, 0) != 0) {
        rv32_write_str("mprotect failed\n");
        rv32_sys6(93, 2, 0, 0, 0, 0, 0);
    }
    g.p = lead ? g.map + PG_SIZE : g.map + body - n;
    return g;
}

static gbuf_t galloc(size_t n) { return galloc_ex(n, 0); }
static gbuf_t galloc_lead(size_t n) { return galloc_ex(n, 1); }

static void gfree(gbuf_t g) {
    rv32_sys6(215 /* munmap */, (int32_t)(uintptr_t)g.map, (int32_t)g.maplen, 0, 0, 0, 0);
}

static void cpy(unsigned char *d, const unsigned char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
}

static int eq(const unsigned char *a, const unsigned char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

static int fails = 0;
static uint32_t checks = 0;

static void check_diff(const char *tag, const unsigned char *src, int in_n,
                       int out_max, int test_utiny) {
    checks++;
    gbuf_t in = galloc((size_t)(in_n > 0 ? in_n : 0));
    if (in_n > 0)
        cpy(in.p, src, (size_t)in_n);

    gbuf_t ref = galloc((size_t)(out_max > 0 ? out_max : 0));
    gbuf_t out = galloc((size_t)(out_max > 0 ? out_max : 0));

    int rm = lz0dec_min(in.p, in_n, ref.p, out_max);
    int rt = lz0dec_tiny_riscv32(in.p, in_n, out.p, out_max);

    if (rt != rm || (rm > 0 && !eq(out.p, ref.p, (size_t)rm))) {
        rv32_write_str("FAIL tiny ");
        rv32_write_str(tag);
        rv32_write_str(" rm=");
        rv32_write_u32((uint32_t)(rm < 0 ? 999999 : rm));
        rv32_write_str(" rt=");
        rv32_write_u32((uint32_t)(rt < 0 ? 999999 : rt));
        rv32_write_str("\n");
        fails++;
    }

    if (test_utiny && rm > 0) {
        gbuf_t uout = galloc((size_t)out_max);
        int ru = lz0dec_ultra_tiny_riscv32(in.p, uout.p);
        if (ru != rm || !eq(uout.p, ref.p, (size_t)rm)) {
            rv32_write_str("FAIL utiny ");
            rv32_write_str(tag);
            rv32_write_str("\n");
            fails++;
        }
        gfree(uout);
    }

    gbuf_t lead = galloc_lead((size_t)(out_max > 0 ? out_max : 0));
    int rl = lz0dec_tiny_riscv32(in.p, in_n, lead.p, out_max);
    if (rl != rt || (rt > 0 && !eq(lead.p, out.p, (size_t)rt))) {
        rv32_write_str("FAIL tiny backread ");
        rv32_write_str(tag);
        rv32_write_str("\n");
        fails++;
    }
    gfree(lead);

    gfree(out);
    gfree(ref);
    gfree(in);
}

typedef struct {
    const char *name;
    const unsigned char *raw;
    int raw_len;
    const unsigned char *orig;
    int orig_len;
} vec_t;

static const unsigned char V_ONEBYTE_RAW[] = {0xc0, 'x'};
static const unsigned char V_ONEBYTE_ORG[] = {'x'};

static const unsigned char V_EOF_LIT_RAW[] = {'0', 'a', 'b'};
static const unsigned char V_EOF_LIT_ORG[] = {'a', 'b'};

static const unsigned char V_LIT_RAW[] = {'i', 'h', 'e', 'l', 'p', 'o', ' ', 'w', 'o', 'r', 'l', 'd'};
static const unsigned char V_LIT_ORG[] = "hello world";

static const unsigned char V_OVERLAP_RAW[] = {0x9c, 'a'};
static const unsigned char V_OVERLAP_ORG[] = {'a', 'a', 'a', 'a'};

static const unsigned char V_MATCHLAST_RAW[] = {0x95, 'q', 0x5c};
static unsigned char V_MATCHLAST_ORG[64];

static const unsigned char V_MATCHNEW_RAW[] = {'i', 'p', 'a', 't', 'e', 'e', 'r', 'n', '-', 'X', 'Y', '.', 0xfe, 0xee, '!', 0x18, '!', '!'};

static const unsigned char V_MIXED_RAW[] = {'O', 'a', 'b', 'c', 'd', 'e', 'f', 0xfa, 0x8f, 'z', 0xff, 0xe3, 0xf2, 0xec};
static const unsigned char V_MIXED_ORG[] = "abcdefabcdefzzzzzzzzzzzzzzabcdef";

static void check_vector_full(const char *name, const unsigned char *raw, int raw_len,
                              int expected_len, const unsigned char *expected) {
    /* Verify exact match & ultra_tiny */
    gbuf_t in = galloc((size_t)raw_len);
    cpy(in.p, raw, (size_t)raw_len);
    gbuf_t ref = galloc((size_t)expected_len);
    int rm = lz0dec_min(in.p, raw_len, ref.p, expected_len);
    if (rm != expected_len || (expected && !eq(ref.p, expected, (size_t)expected_len))) {
        rv32_write_str("FAIL ref baseline ");
        rv32_write_str(name);
        rv32_write_str("\n");
        fails++;
    }
    gfree(ref);
    gfree(in);

    check_diff(name, raw, raw_len, expected_len, 1);
    check_diff(name, raw, raw_len, expected_len + 17, 1);

    /* Truncations at every cut point */
    for (int t = 1; t < raw_len; t++)
        check_diff("trunc", raw, t, expected_len, 0);

    /* Output buffer too small */
    for (int cap = 1; cap < expected_len; cap++) {
        if (expected_len <= 64 || cap == 1 || cap == expected_len - 1 || cap == expected_len / 2)
            check_diff("short", raw, raw_len, cap, 0);
    }

    /* Bit-flip mutations */
    static uint32_t rng = 0x12345678u;
    unsigned char mut[256];
    if (raw_len <= (int)sizeof(mut)) {
        for (int f = 0; f < 40; f++) {
            cpy(mut, raw, (size_t)raw_len);
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            mut[rng % (uint32_t)raw_len] ^= (unsigned char)(1u << ((rng >> 8) & 7u));
            check_diff("flip", mut, raw_len, expected_len + 64, 0);
        }
    }
}

static uint32_t rnd(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static void fuzz_stage(void) {
    static const unsigned char *const seeds[] = {
        V_ONEBYTE_RAW, V_EOF_LIT_RAW, V_LIT_RAW, V_OVERLAP_RAW,
        V_MATCHLAST_RAW, V_MATCHNEW_RAW, V_MIXED_RAW
    };
    static const int seed_len[] = {
        (int)sizeof(V_ONEBYTE_RAW), (int)sizeof(V_EOF_LIT_RAW),
        (int)sizeof(V_LIT_RAW), (int)sizeof(V_OVERLAP_RAW),
        (int)sizeof(V_MATCHLAST_RAW), (int)sizeof(V_MATCHNEW_RAW),
        (int)sizeof(V_MIXED_RAW)
    };
    static const unsigned char pat[8] = {0x00, 0xff, 0xaa, 0x55, 0x80, 0x01, 0xfe, 0x60};
    static uint32_t rng = 0x9e3779b9u;
    unsigned char buf[128];

    for (int it = 0; it < 20000; it++) {
        uint32_t r = rnd(&rng);
        int n;
        if ((r & 3u) != 3u) {
            n = 1 + (int)(rnd(&rng) % 48u);
            for (int i = 0; i < n; i++) {
                uint32_t v = rnd(&rng);
                buf[i] = pat[(v >> 8) & 7u];
                if ((v & 3u) != 0u)
                    buf[i] ^= (unsigned char)(1u << ((v >> 16) & 7u));
            }
        } else {
            int s = (int)(rnd(&rng) % 7u);
            n = seed_len[s];
            cpy(buf, seeds[s], (size_t)n);
            int flips = 1 + (int)(rnd(&rng) % 3u);
            for (int f = 0; f < flips; f++)
                buf[rnd(&rng) % (uint32_t)n] ^= (unsigned char)(1u << (rnd(&rng) & 7u));
            if ((rnd(&rng) & 3u) == 0u)
                n = 1 + (int)(rnd(&rng) % (uint32_t)n);
        }
        check_diff("fuzz", buf, n, 1 + (int)(rnd(&rng) % 96u), 0);
    }
}

int main_c(void) {
    for (int i = 0; i < 64; i++)
        V_MATCHLAST_ORG[i] = 'q';

    /* 1. Invalid argument and 32-bit wrap-around checks */
    unsigned char tmp[16];
    if (lz0dec_tiny_riscv32(NULL, 4, tmp, 16) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, 0, tmp, 16) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, -1, tmp, 16) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, 2, NULL, 16) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, 2, tmp, 0) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, 2, tmp, -1) != -1 ||
        lz0dec_tiny_riscv32((const unsigned char *)(uintptr_t)0xfffffff0u, 0x100, tmp, 16) != -1 ||
        lz0dec_tiny_riscv32(V_ONEBYTE_RAW, 2, (unsigned char *)(uintptr_t)0xfffffff0u, 0x100) != -1) {
        rv32_write_str("FAIL arg/wrap guard\n");
        fails++;
    }

    /* 2. Malicious 32-bit (msb << 8) - lsb and Elias overflow vectors */
    static const unsigned char msb_wrap_stream[] = {
        0xea, 0x61, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0x99, 0xff, 0x00
    };
    static const unsigned char lit_len_overflow[] = {
        0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x60
    };
    static const unsigned char msb_overflow[] = {
        0xea, 0x61, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xac, 0xff
    };
    static const unsigned char len3_long_overflow[] = {
        0xfe, 0x61, 0xff, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xc0
    };
    static const unsigned char len_add_overflow[] = {
        0xfe, 0x61, 0xff, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xad,
        0x62, 0x80
    };
    check_diff("msb_wrap", msb_wrap_stream, (int)sizeof(msb_wrap_stream), 64, 0);
    check_diff("lit_len_ovf", lit_len_overflow, (int)sizeof(lit_len_overflow), 64, 0);
    check_diff("msb_ovf", msb_overflow, (int)sizeof(msb_overflow), 64, 0);
    check_diff("len3_long_ovf", len3_long_overflow, (int)sizeof(len3_long_overflow), 64, 0);
    check_diff("len_add_ovf", len_add_overflow, (int)sizeof(len_add_overflow), 64, 0);

    /* 3. Built-in golden vectors */
    check_vector_full("onebyte", V_ONEBYTE_RAW, sizeof(V_ONEBYTE_RAW), 1, V_ONEBYTE_ORG);
    check_vector_full("eof_after_lit", V_EOF_LIT_RAW, sizeof(V_EOF_LIT_RAW), 2, V_EOF_LIT_ORG);
    check_vector_full("literals", V_LIT_RAW, sizeof(V_LIT_RAW), 11, V_LIT_ORG);
    check_vector_full("overlap", V_OVERLAP_RAW, sizeof(V_OVERLAP_RAW), 4, V_OVERLAP_ORG);
    check_vector_full("matchlast", V_MATCHLAST_RAW, sizeof(V_MATCHLAST_RAW), 64, V_MATCHLAST_ORG);
    check_vector_full("matchnew", V_MATCHNEW_RAW, sizeof(V_MATCHNEW_RAW), 48, NULL);
    check_vector_full("mixed", V_MIXED_RAW, sizeof(V_MIXED_RAW), 32, V_MIXED_ORG);

    /* 4. Optional real corpus streams piped via stdin:
     * Frame format: [u32 raw_len][u32 orig_len][raw bytes][orig bytes] */
    uint32_t hdr[2];
    int stdin_frames = 0;
    while (rv32_read_exact(0, (unsigned char *)hdr, 8) == 1) {
        uint32_t raw_len = hdr[0];
        uint32_t orig_len = hdr[1];
        if (raw_len == 0 || orig_len == 0 || raw_len > 262144u || orig_len > 262144u) {
            rv32_write_str("FAIL bad stdin frame header\n");
            fails++;
            break;
        }
        gbuf_t in = galloc(raw_len);
        gbuf_t orig = galloc(orig_len);
        if (rv32_read_exact(0, in.p, raw_len) != 1 || rv32_read_exact(0, orig.p, orig_len) != 1) {
            rv32_write_str("FAIL truncated stdin frame\n");
            fails++;
            gfree(orig);
            gfree(in);
            break;
        }
        gbuf_t out_t = galloc(orig_len);
        gbuf_t out_u = galloc(orig_len);
        int rt = lz0dec_tiny_riscv32(in.p, (int)raw_len, out_t.p, (int)orig_len);
        int ru = lz0dec_ultra_tiny_riscv32(in.p, out_u.p);
        if (rt != (int)orig_len || !eq(out_t.p, orig.p, orig_len) ||
            ru != (int)orig_len || !eq(out_u.p, orig.p, orig_len)) {
            rv32_write_str("FAIL stdin corpus frame\n");
            fails++;
        }
        /* Out-of-bounds out_max & truncated raw checks on real corpus frame */
        gbuf_t out_short = galloc(orig_len - 1u);
        if (lz0dec_tiny_riscv32(in.p, (int)raw_len, out_short.p, (int)(orig_len - 1u)) != -1) {
            rv32_write_str("FAIL stdin corpus short out_max\n");
            fails++;
        }
        if (raw_len > 1u && lz0dec_tiny_riscv32(in.p, (int)(raw_len - 1u), out_t.p, (int)orig_len) != -1) {
            rv32_write_str("FAIL stdin corpus trunc\n");
            fails++;
        }
        gfree(out_short);
        gfree(out_u);
        gfree(out_t);
        gfree(orig);
        gfree(in);
        checks++;
        stdin_frames++;
    }

    /* 5. Random differential fuzzing. */
    fuzz_stage();

    if (fails == 0) {
        rv32_write_str("PASS test_rv32: ");
        rv32_write_u32(checks);
        rv32_write_str(" guarded checks");
        if (stdin_frames > 0) {
            rv32_write_str(" (+ ");
            rv32_write_u32((uint32_t)stdin_frames);
            rv32_write_str(" corpus streams)");
        }
        rv32_write_str(" OK\n");
        return 0;
    }
    return 1;
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "call main_c\n"
        "li a7, 93\n"
        "ecall\n");
}
