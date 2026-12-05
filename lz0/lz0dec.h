#ifndef LZ0DEC_H
#define LZ0DEC_H

#include <stddef.h>
#include <stdint.h>

#ifndef LZ0_VERSION
#define LZ0_VERSION "0.9.0"
#endif

#ifdef __cplusplus
extern "C" {
#endif

int lz0dec_ref(const unsigned char *in, int in_size,
               unsigned char *out, int out_max);

int64_t lz0dec_ref_ex(const unsigned char *in, size_t in_size,
                      unsigned char *out, size_t out_max);

int lz0dec_min(const unsigned char *in, int in_size,
               unsigned char *out, int out_max);

int64_t lz0dec_min_ex(const unsigned char *in, size_t in_size,
                      unsigned char *out, size_t out_max);

#if (defined(__ELF__) || defined(_WIN32) || defined(__APPLE__)) && (defined(__x86_64__) || defined(_M_X64))
/*
 * Ultra-Tiny ASM: 143 B (ELF), 160 B (Win64 PE), zero table/heap.
 * WARNING: UNCHECKED trusted-stream API — caller guarantees valid non-empty
 * LZ0 v0.1 input and sufficient output capacity.
 */
int lz0dec_ultra_tiny_x86_64(const unsigned char *in, unsigned char *out);
/* Tiny ASM: 288 B (ELF), 304 B (Win64), zero table, full contract checks */
int lz0dec_tiny_x86_64(const unsigned char *in, int in_size,
                       unsigned char *out, int out_max);
/* Compact ASM: ~1.1 KiB, zero table, pure arithmetic */
int lz0dec_x86_64(const unsigned char *in, int in_size,
                  unsigned char *out, int out_max);
/* Fast ASM: dual-engine FAST/SAFE, branch-free Elias, segment window */
int lz0dec_fast_x86_64(const unsigned char *in, int in_size,
                       unsigned char *out, int out_max);
#endif

#if (defined(__ELF__) || defined(__APPLE__)) && (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_WIN32)
/*
 * Ultra-Tiny ASM: 224 B, zero stack/table; UNCHECKED trusted-stream API.
 */
int lz0dec_ultra_tiny_arm64(const unsigned char *in, unsigned char *out);
/* Tiny ASM: 376 B, zero stack/table, full contract checks */
int lz0dec_tiny_arm64(const unsigned char *in, int in_size,
                      unsigned char *out, int out_max);
/* Compact ASM: ~1.3 KiB, zero table, pure arithmetic */
int lz0dec_arm64(const unsigned char *in, int in_size,
                 unsigned char *out, int out_max);
/* Fast ASM: dual-engine FAST/SAFE, branch-free Elias, pure leaf */
int lz0dec_fast_arm64(const unsigned char *in, int in_size,
                      unsigned char *out, int out_max);
#endif

#if defined(__ELF__) && (defined(__riscv) && __riscv_xlen == 64) && !defined(_WIN32)
/*
 * Ultra-Tiny ASM: 188 B, zero stack/table; UNCHECKED trusted-stream API.
 */
int lz0dec_ultra_tiny_riscv64(const unsigned char *in, unsigned char *out);
/* Tiny ASM: ~300 B, zero stack/table, full contract checks */
int lz0dec_tiny_riscv64(const unsigned char *in, int in_size,
                        unsigned char *out, int out_max);
/* Compact ASM: ~1.1 KiB, zero table, pure arithmetic, pure leaf */
int lz0dec_riscv64(const unsigned char *in, int in_size,
                   unsigned char *out, int out_max);
/* Fast ASM: dual-engine FAST/SAFE, 64-bit window, pure leaf */
int lz0dec_fast_riscv64(const unsigned char *in, int in_size,
                        unsigned char *out, int out_max);
#endif

#if defined(__ELF__) && (defined(__riscv) && __riscv_xlen == 32) && !defined(_WIN32)
/*
 * Ultra-Tiny ASM (RV32IC): 168 B, zero stack/table/unaligned access;
 * UNCHECKED trusted-stream API.
 */
int lz0dec_ultra_tiny_riscv32(const unsigned char *in, unsigned char *out);
/* Tiny ASM (RV32IC): 298 B, zero stack/table/unaligned access, full checks */
int lz0dec_tiny_riscv32(const unsigned char *in, int in_size,
                        unsigned char *out, int out_max);
#endif

#if defined(__ELF__) && defined(__arm__) && !defined(__aarch64__) && !defined(_WIN32)
/*
 * Ultra-Tiny ASM (ARMv6-M / Thumb-1): 160 B, zero table/literal pool, ldrb/strb
 * only, 20-byte frame (r4-r7 + lr); UNCHECKED trusted-stream API.
 */
int lz0dec_ultra_tiny_armv6m(const unsigned char *in, unsigned char *out);
/* Tiny ASM (ARMv6-M / Thumb-1): 248 B, zero table, ldrb/strb only, full checks */
int lz0dec_tiny_armv6m(const unsigned char *in, int in_size,
                       unsigned char *out, int out_max);
#endif

#if (defined(__ELF__) || defined(_WIN32) || defined(__APPLE__)) && (defined(__x86_64__) || defined(_M_X64))
#define lz0dec_fast lz0dec_fast_x86_64
#define lz0dec_compact lz0dec_x86_64
#define lz0dec_tiny lz0dec_tiny_x86_64
#define lz0dec_ultra_tiny lz0dec_ultra_tiny_x86_64
#elif (defined(__ELF__) || defined(__APPLE__)) && (defined(__aarch64__) || defined(_M_ARM64)) && !defined(_WIN32)
#define lz0dec_fast lz0dec_fast_arm64
#define lz0dec_compact lz0dec_arm64
#define lz0dec_tiny lz0dec_tiny_arm64
#define lz0dec_ultra_tiny lz0dec_ultra_tiny_arm64
#elif defined(__ELF__) && (defined(__riscv) && __riscv_xlen == 64) && !defined(_WIN32)
#define lz0dec_fast lz0dec_fast_riscv64
#define lz0dec_compact lz0dec_riscv64
#define lz0dec_tiny lz0dec_tiny_riscv64
#define lz0dec_ultra_tiny lz0dec_ultra_tiny_riscv64
#elif defined(__ELF__) && (defined(__riscv) && __riscv_xlen == 32) && !defined(_WIN32)
#define lz0dec_fast lz0dec_min
#define lz0dec_compact lz0dec_min
#define lz0dec_tiny lz0dec_tiny_riscv32
#define lz0dec_ultra_tiny lz0dec_ultra_tiny_riscv32
#elif defined(__ELF__) && defined(__arm__) && !defined(__aarch64__) && !defined(_WIN32)
#define lz0dec_fast lz0dec_min
#define lz0dec_compact lz0dec_min
#define lz0dec_tiny lz0dec_tiny_armv6m
#define lz0dec_ultra_tiny lz0dec_ultra_tiny_armv6m
#else
#define lz0dec_fast lz0dec_min
#define lz0dec_compact lz0dec_min
#define lz0dec_tiny lz0dec_min
static inline int lz0dec_ultra_tiny(const unsigned char *in, unsigned char *out) {
    const unsigned char *op0 = out;
    uint32_t off = 1u, bits = 0x80u;
    #define LZ0_UT_NEXTBIT(bvar) do { \
        if ((bits & 0x7fu) == 0u) bits = ((uint32_t)(*in++) << 1) | 1u; \
        else bits <<= 1; \
        (bvar) = (bits >> 8) & 1u; \
    } while (0)
    #define LZ0_UT_ELIAS(outv, inv) do { \
        uint32_t _b, _p; \
        (outv) = 1u; \
        for (;;) { \
            LZ0_UT_NEXTBIT(_b); \
            if (_b) break; \
            LZ0_UT_NEXTBIT(_p); \
            (outv) = ((outv) << 1) | (_p ^ (uint32_t)(inv)); \
        } \
    } while (0)
    for (;;) {
        uint32_t l, b;
        LZ0_UT_ELIAS(l, 0);
        while (l--) *out++ = *in++;
        LZ0_UT_NEXTBIT(b);
        if (b) goto new_off;
        LZ0_UT_ELIAS(l, 0);
    do_match:
        { const unsigned char *s = out - off; while (l--) *out++ = *s++; }
        LZ0_UT_NEXTBIT(b);
        if (!b) continue;
    new_off:
        LZ0_UT_NEXTBIT(b);
        if (!b) break;
        LZ0_UT_ELIAS(off, 1);
        off = (off << 8) - (uint32_t)(*in++);
        l = 1u;
        while (l < 8u) { LZ0_UT_NEXTBIT(b); l = (l << 1) | b; }
        if (l == 15u) { LZ0_UT_ELIAS(l, 0); l += 8u; } else { l -= 6u; }
        goto do_match;
    }
    #undef LZ0_UT_NEXTBIT
    #undef LZ0_UT_ELIAS
    return (int)(out - op0);
}
#endif

/* ======================================================================== */
/* Z80 (8-bit) assembly decoders - register-level interface, no C prototype */
/*                                                                          */
/* `lz0/lz0dec_tiny_z80.S` and `lz0/lz0dec_ultra_tiny_z80.S` are assembled  */
/* by z80asm into raw machine code that is entered with the registers below */
/* instead of the C ABI, so nothing is declared for them in this header.    */
/* They are deliberately outside the per-architecture `#if` chain above;    */
/* the same is true of `lz0/lz0dec_ultra_tiny_x86_16.S`, which is 8086      */
/* real-mode machine code.  Callers load the `.bin` blob and jump to it:    */
/*                                                                          */
/*   lz0dec_tiny_z80        in  HL = in, BC = in_size, DE = out,            */
/*                              IX = out_max                                */
/*                          out HL = size, DE = out_end, CF = 0             */
/*                              HL = 0xFFFF, CF = 1 on any contract error   */
/*                              (16-bit int: sizes must be 1..32767)        */
/*   lz0dec_ultra_tiny_z80  in  HL = in, DE = out                           */
/*                          out HL = size, DE = out_end                     */
/*                              (unchecked trusted stream, like the ARM and */
/*                              RISC-V ports: no validation at all)         */
/*                                                                          */
/* lz0dec_tiny_z80 clobbers AF, BC, DE, HL, IX and IY (it holds out_pos);   */
/* lz0dec_ultra_tiny_z80 clobbers AF, BC, DE, HL and IX and preserves IY.   */
/* Both preserve the shadow registers and IFF1/IFF2, and return CF = 0 with */
/* DE = out_end on success.  Stack: a 6-byte frame, 14 bytes peak (tiny)    */
/* and a 2-byte frame, 10 bytes peak (ultra_tiny); every failure path of    */
/* the tiny decoder unwinds with a single `ld sp,ix`.  The measured sizes   */
/* are 338 B and 200 B, checked by `make test_z80`.                         */
/* ======================================================================== */

#ifdef __cplusplus
}
#endif

#endif
