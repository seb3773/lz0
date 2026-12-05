/*
 * test_armv6m.c - Freestanding ARMv6-M / Cortex-M0+ (Thumb-1) test runner
 *                 executed under qemu-arm-static.
 *
 * Verifies lz0dec_tiny_armv6m and lz0dec_ultra_tiny_armv6m against lz0dec_min
 * using Linux ARM EABI mmap2 + mprotect(PROT_NONE) guard pages on both input
 * and output buffers, covering golden vectors, truncations, out_max checks,
 * 32-bit pointer/msb wrap-around defences, 20000-case random differential
 * fuzzing against lz0dec_min, and optional stdin corpus frames.  The output
 * of every decode is also checked in a buffer that starts right after a guard
 * page, so a match that ran backwards past out_start faults.
 *
 * Syscalls (Linux ARM EABI, `svc #0`, number in r7):
 *   write=4, read=3, mmap2=192, mprotect=125, munmap=91, exit_group=248
 */
#include "lz0dec.h"
#define LZ0DEC_IMPLEMENTATION
#include "lz0dec_min.h"
#include <stddef.h>
#include <stdint.h>

#define PG_SIZE 4096u
#define PROT_NONE 0

/* The syscall stubs are naked so r7 can be loaded without trampling a frame
 * pointer: they save it (r7 is callee-saved on ARM) around the `svc`. */
__attribute__((naked)) static void arm_write(int fd, const void *buf, int n) {
    __asm__ volatile("push {r7, lr}\n\tmovs r7, #4\n\tsvc #0\n\tpop {r7, pc}\n");
}

__attribute__((naked)) static int arm_read(int fd, void *buf, int n) {
    __asm__ volatile("push {r7, lr}\n\tmovs r7, #3\n\tsvc #0\n\tpop {r7, pc}\n");
}

/* mmap2(NULL, len, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0) */
__attribute__((naked)) static int arm_mmap2(unsigned len) {
    __asm__ volatile("push {r4, r5, r7, lr}\n"
                     "movs r1, r0\n"        /* len (first argument arrives in r0) */
                     "movs r0, #0\n"
                     "movs r2, #3\n"
                     "movs r3, #0x22\n"
                     "movs r4, #0\n"
                     "subs r4, #1\n"
                     "movs r5, #0\n"
                     "movs r7, #192\n"
                     "svc #0\n"
                     "pop {r4, r5, r7, pc}\n");
}

__attribute__((naked)) static int arm_mprotect(void *addr, unsigned len, int prot) {
    __asm__ volatile("push {r7, lr}\n\tmovs r7, #125\n\tsvc #0\n\tpop {r7, pc}\n");
}

__attribute__((naked)) static int arm_munmap(void *addr, unsigned len) {
    __asm__ volatile("push {r7, lr}\n\tmovs r7, #91\n\tsvc #0\n\tpop {r7, pc}\n");
}

__attribute__((naked)) static void arm_exit(int code) {
    __asm__ volatile("push {r7, lr}\n\tmovs r7, #248\n\tsvc #0\n1:\tb 1b\n");
}

size_t strlen(const char *s);

static void arm_write_str(const char *s) { arm_write(1, s, (int)strlen(s)); }

static void arm_write_u32(uint32_t v) {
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
    arm_write_str(buf);
}

/* Freestanding runtime bits the compiler may still emit calls for. */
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
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) {
        for (size_t i = 0; i < n; i++)
            d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; i--)
            d[i - 1] = s[i - 1];
    }
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return (int)x[i] - (int)y[i];
    return 0;
}
void __aeabi_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy4(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memset(void *d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memclr(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memmove(void *d, const void *s, size_t n) { memmove(d, s, n); }

/* ARM EABI integer division helpers: Cortex-M0+ has no divide instruction.
 * __aeabi_uidivmod returns the quotient in r0 and the remainder in r1. */
__attribute__((naked)) unsigned int __aeabi_uidivmod(unsigned int n, unsigned int d) {
    __asm__ volatile("push {r4, lr}\n"
                     "movs r2, #0\n"        /* quotient */
                     "movs r3, #0\n"        /* remainder */
                     "movs r4, #1\n"
                     "lsls r4, r4, #31\n"   /* bit mask, MSB first */
                     "1:\n"
                     "lsls r3, r3, #1\n"
                     "tst r0, r4\n"
                     "beq 2f\n"
                     "adds r3, #1\n"
                     "2:\n"
                     "cmp r3, r1\n"
                     "blo 3f\n"
                     "subs r3, r3, r1\n"
                     "orrs r2, r4\n"
                     "3:\n"
                     "lsrs r4, r4, #1\n"
                     "bne 1b\n"
                     "movs r0, r2\n"
                     "movs r1, r3\n"
                     "pop {r4, pc}\n");
}

unsigned int __aeabi_uidiv(unsigned int n, unsigned int d) {
    return __aeabi_uidivmod(n, d);
}

static int arm_read_exact(int fd, unsigned char *dst, size_t n) {
    size_t got = 0;
    while (got < n) {
        int32_t r = arm_read(fd, dst + got, (int)(n - got));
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

/* Buffer of n bytes next to a PROT_NONE page.  By default the last byte is
 * immediately followed by that page, so any read or write past the requested
 * size faults.  With lead != 0 the layout is mirrored instead: the buffer
 * starts right after the guard page, so a read *before* the start faults
 * (used to prove a match never copies from before out_start). */
static gbuf_t galloc_ex(size_t n, int lead) {
    gbuf_t g;
    if (n == 0)
        n = 1; /* never hand out a pointer into the guard page */
    size_t body = ((n + PG_SIZE - 1u) / PG_SIZE) * PG_SIZE;
    g.maplen = body + PG_SIZE;
    int32_t ptr = arm_mmap2((unsigned)g.maplen);
    if ((uint32_t)ptr > 0xfffff000u) {
        arm_write_str("mmap2 failed\n");
        arm_exit(2);
    }
    g.map = (unsigned char *)(uintptr_t)ptr;
    unsigned char *guard = lead ? g.map : g.map + body;
    if (arm_mprotect(guard, PG_SIZE, PROT_NONE) != 0) {
        arm_write_str("mprotect failed\n");
        arm_exit(2);
    }
    g.p = lead ? g.map + PG_SIZE : g.map + body - n;
    return g;
}

static gbuf_t galloc(size_t n) { return galloc_ex(n, 0); }
static gbuf_t galloc_lead(size_t n) { return galloc_ex(n, 1); }

static void gfree(gbuf_t g) { arm_munmap(g.map, (unsigned)g.maplen); }

static int fails = 0;
static uint32_t checks = 0;

static void check_diff(const char *tag, const unsigned char *src, int in_n,
                       int out_max, int test_utiny) {
    checks++;
    gbuf_t in = galloc((size_t)(in_n > 0 ? in_n : 0));
    if (in_n > 0)
        memcpy(in.p, src, (size_t)in_n);

    gbuf_t ref = galloc((size_t)(out_max > 0 ? out_max : 0));
    gbuf_t out = galloc((size_t)(out_max > 0 ? out_max : 0));

    int rm = lz0dec_min(in.p, in_n, ref.p, out_max);
    int rt = lz0dec_tiny_armv6m(in.p, in_n, out.p, out_max);

    if (rt != rm || (rm > 0 && memcmp(out.p, ref.p, (size_t)rm) != 0)) {
        arm_write_str("FAIL tiny ");
        arm_write_str(tag);
        arm_write_str(" rm=");
        arm_write_u32((uint32_t)(rm < 0 ? 999999 : rm));
        arm_write_str(" rt=");
        arm_write_u32((uint32_t)(rt < 0 ? 999999 : rt));
        arm_write_str("\n");
        fails++;
    }

    if (test_utiny && rm > 0) {
        gbuf_t uout = galloc((size_t)out_max);
        int ru = lz0dec_ultra_tiny_armv6m(in.p, uout.p);
        if (ru != rm || memcmp(uout.p, ref.p, (size_t)rm) != 0) {
            arm_write_str("FAIL utiny ");
            arm_write_str(tag);
            arm_write_str("\n");
            fails++;
        }
        gfree(uout);
    }

    /* Repeat the decode into a buffer that begins immediately after a
     * PROT_NONE page: a match copy that ran before out_start would fault here
     * rather than quietly reading the same writable page. */
    gbuf_t lead = galloc_lead((size_t)(out_max > 0 ? out_max : 0));
    int rl = lz0dec_tiny_armv6m(in.p, in_n, lead.p, out_max);
    if (rl != rt || (rt > 0 && memcmp(lead.p, out.p, (size_t)rt) != 0)) {
        arm_write_str("FAIL tiny backread ");
        arm_write_str(tag);
        arm_write_str("\n");
        fails++;
    }
    gfree(lead);

    gfree(out);
    gfree(ref);
    gfree(in);
}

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
    memcpy(in.p, raw, (size_t)raw_len);
    gbuf_t ref = galloc((size_t)expected_len);
    int rm = lz0dec_min(in.p, raw_len, ref.p, expected_len);
    if (rm != expected_len || (expected && memcmp(ref.p, expected, (size_t)expected_len) != 0)) {
        arm_write_str("FAIL ref baseline ");
        arm_write_str(name);
        arm_write_str("\n");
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
            memcpy(mut, raw, (size_t)raw_len);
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

/* 6. Random differential stage: streams biased towards the bytes that matter
 * for this format (0x00/0xff/0xaa/0x55 and friends) and 1-3 bit mutations of
 * the golden vectors with random truncations, each decoded by lz0dec_min and
 * by the tiny decoder on guarded buffers with a random out_max.  The crafted
 * vectors above cannot cover this space; this stage is what would have caught
 * the elias + 8 wrap without hand-building the 31-payload-bit stream. */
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
            memcpy(buf, seeds[s], (size_t)n);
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
    if (lz0dec_tiny_armv6m(NULL, 4, tmp, 16) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, 0, tmp, 16) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, -1, tmp, 16) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, 2, NULL, 16) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, 2, tmp, 0) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, 2, tmp, -1) != -1 ||
        lz0dec_tiny_armv6m((const unsigned char *)(uintptr_t)0xfffffff0u, 0x100, tmp, 16) != -1 ||
        lz0dec_tiny_armv6m(V_ONEBYTE_RAW, 2, (unsigned char *)(uintptr_t)0xfffffff0u, 0x100) != -1) {
        arm_write_str("FAIL arg/wrap guard\n");
        fails++;
    }

    /* 2. Malicious 32-bit (msb << 8) - lsb overflow: literal "a" (so that
     * offset 1 would be legal) -> new_loop -> MatchNew -> inverted Elias
     * carrying msb = 2^24 + 1 -> the byte shifted out by msb << 8 is lost and
     * the offset would collapse to 256 - 0xFF = 1.  lz0dec_min rejects it
     * because msb * 256 - lsb is far beyond out_pos, so must we: without the
     * `lsrs r5, r4, #24` guard this stream decodes to 7 bytes instead of -1. */
    static const unsigned char msb_wrap_stream[] = {
        0xea, 0x61, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0x99, 0xff, 0x00
    };
    check_diff("msb_wrap", msb_wrap_stream, (int)sizeof(msb_wrap_stream), 64, 0);

    /* 3. 32-bit overflow inside the Elias codes themselves and inside the
     * MatchNew length L = elias + 8.  lz0dec_min rejects all three, so any
     * wrapped value that happened to pass the buffer checks shows up here. */
    static const unsigned char lit_len_overflow[] = {
        0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x60
    };
    static const unsigned char msb_overflow[] = {
        0xea, 0x61, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xac, 0xff
    };
    static const unsigned char len3_long_overflow[] = {
        0xfe, 0x61, 0xff, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xc0
    };
    /* The last one stops at elias == 0xFFFFFFFF, the only band where the
     * MatchNew L = elias + 8 addition itself wraps without any Elias carry.
     * A decoder that misses it copies 7 bytes and returns 9. */
    static const unsigned char len_add_overflow[] = {
        0xfe, 0x61, 0xff, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xad,
        0x62, 0x80
    };
    check_diff("lit_len_ovf", lit_len_overflow, (int)sizeof(lit_len_overflow), 64, 0);
    check_diff("msb_ovf", msb_overflow, (int)sizeof(msb_overflow), 64, 0);
    check_diff("len3_long_ovf", len3_long_overflow, (int)sizeof(len3_long_overflow), 64, 0);
    check_diff("len_add_ovf", len_add_overflow, (int)sizeof(len_add_overflow), 64, 0);

    /* 4. Built-in golden vectors */
    check_vector_full("onebyte", V_ONEBYTE_RAW, sizeof(V_ONEBYTE_RAW), 1, V_ONEBYTE_ORG);
    check_vector_full("eof_after_lit", V_EOF_LIT_RAW, sizeof(V_EOF_LIT_RAW), 2, V_EOF_LIT_ORG);
    check_vector_full("literals", V_LIT_RAW, sizeof(V_LIT_RAW), 11, V_LIT_ORG);
    check_vector_full("overlap", V_OVERLAP_RAW, sizeof(V_OVERLAP_RAW), 4, V_OVERLAP_ORG);
    check_vector_full("matchlast", V_MATCHLAST_RAW, sizeof(V_MATCHLAST_RAW), 64, V_MATCHLAST_ORG);
    check_vector_full("matchnew", V_MATCHNEW_RAW, sizeof(V_MATCHNEW_RAW), 48, NULL);
    check_vector_full("mixed", V_MIXED_RAW, sizeof(V_MIXED_RAW), 32, V_MIXED_ORG);

    /* 5. Optional real corpus streams piped via stdin:
     * Frame format: [u32 raw_len][u32 orig_len][raw bytes][orig bytes] */
    uint32_t hdr[2];
    int stdin_frames = 0;
    while (arm_read_exact(0, (unsigned char *)hdr, 8) == 1) {
        uint32_t raw_len = hdr[0];
        uint32_t orig_len = hdr[1];
        if (raw_len == 0 || orig_len == 0 || raw_len > 262144u || orig_len > 262144u) {
            arm_write_str("FAIL bad stdin frame header\n");
            fails++;
            break;
        }
        gbuf_t in = galloc(raw_len);
        gbuf_t orig = galloc(orig_len);
        if (arm_read_exact(0, in.p, raw_len) != 1 || arm_read_exact(0, orig.p, orig_len) != 1) {
            arm_write_str("FAIL truncated stdin frame\n");
            fails++;
            gfree(orig);
            gfree(in);
            break;
        }
        gbuf_t out_t = galloc(orig_len);
        gbuf_t out_u = galloc(orig_len);
        int rt = lz0dec_tiny_armv6m(in.p, (int)raw_len, out_t.p, (int)orig_len);
        int ru = lz0dec_ultra_tiny_armv6m(in.p, out_u.p);
        if (rt != (int)orig_len || memcmp(out_t.p, orig.p, orig_len) != 0 ||
            ru != (int)orig_len || memcmp(out_u.p, orig.p, orig_len) != 0) {
            arm_write_str("FAIL stdin corpus frame\n");
            fails++;
        }
        /* Out-of-bounds out_max & truncated raw checks on real corpus frame */
        gbuf_t out_short = galloc(orig_len - 1u);
        if (lz0dec_tiny_armv6m(in.p, (int)raw_len, out_short.p, (int)(orig_len - 1u)) != -1) {
            arm_write_str("FAIL stdin corpus short out_max\n");
            fails++;
        }
        if (raw_len > 1u && lz0dec_tiny_armv6m(in.p, (int)(raw_len - 1u), out_t.p, (int)orig_len) != -1) {
            arm_write_str("FAIL stdin corpus trunc\n");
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

    /* 6. Random differential fuzzing. */
    fuzz_stage();

    if (fails == 0) {
        arm_write_str("PASS test_armv6m: ");
        arm_write_u32(checks);
        arm_write_str(" guarded checks");
        if (stdin_frames > 0) {
            arm_write_str(" (+ ");
            arm_write_u32((uint32_t)stdin_frames);
            arm_write_str(" corpus streams)");
        }
        arm_write_str(" OK\n");
        return 0;
    }
    return 1;
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "bl main_c\n"
        "movs r7, #248\n"
        "svc #0\n");
}
