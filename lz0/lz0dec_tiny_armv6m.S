/*
 * lz0dec_tiny_armv6m.S - Tiny freestanding LZ0 v0.1 decompressor for
 *                        ARMv6-M / Cortex-M0+ (Thumb-1 only)
 *
 * int lz0dec_tiny_armv6m(const unsigned char *in, int in_size,
 *                        unsigned char *out, int out_max);
 *
 * Size-oriented, contract-compliant LZ0 v0.1 assembly decompressor:
 * - Strict ARMv6-M (Thumb-1) instruction subset: every instruction is a
 *   16-bit encoding (no Thumb-2, no IT block, no cbz/cbnz, no movw/movt,
 *   no udiv/sdiv, no clz/rbit, no ubfx/bfi). Only `bl` is a 32-bit encoding,
 *   and it is used solely for intra-file subroutine calls.
 * - Zero heap allocations, zero lookup tables, zero literal pools: every
 *   constant in the code is built with movs/lsls/adds/subs.
 * - No unaligned memory access: literals and matches are copied byte by byte
 *   with ldrb/strb only (Cortex-M0+ hard-faults on unaligned ldr/ldrh).
 * - Full bounds validation matching lz0_decompress_to (guard-page safe):
 *   null/negative-size rejection, 32-bit pointer wrap-around rejection,
 *   input truncation, out_max overflow, offset == 0 / offset > out_pos,
 *   Elias and (msb << 8) - lsb integer overflow.
 * - AAPCS conformant: callee-saved r4-r7 are pushed, lr is saved on the
 *   stack, r8-r11 are never written, and r12 (ip, caller-saved scratch) is
 *   used to hold last_offset so no extra stack slot is needed for it.
 *   The bit reader is byte-identical to the one in
 *   lz0dec_ultra_tiny_armv6m.S; a fix to one must be mirrored in the other.
 *
 * Register map:
 *   r0  src (advances)          r6  bit-reader sentinel word
 *   r1  src_end                 r7  scratch (match byte / Elias return address)
 *   r2  out_ptr (advances)      r12 last_offset
 *   r3  out_end                 [sp+0] out_start
 *   r4  length / Elias accumulator
 *   r5  scratch (literal byte, offset LSB byte, msb overflow test)
 *
 * Stack: push {r2, r4, r5, r6, r7, lr} = 24 bytes, 8-byte aligned frame.
 * That is the minimum: out_start has to survive the whole decode and every
 * low register is already in use (r0-r3 are the only caller-saved ones), so
 * parking last_offset in r8 instead of r12 would cost the same 4 bytes.
 */

#if defined(__ELF__) && defined(__arm__) && !defined(__aarch64__) && !defined(_WIN32)

    .syntax unified
    .thumb
    .text
    .p2align 1

    .globl  lz0dec_tiny_armv6m
    .type   lz0dec_tiny_armv6m, %function
    .thumb_func
lz0dec_tiny_armv6m:
    push    {r2, r4, r5, r6, r7, lr}   /* [sp+0] = out_start (return length) */
    cmp     r0, #0
    beq     .Lt_fail
    cmp     r2, #0
    beq     .Lt_fail
    cmp     r1, #0                      /* in_size <= 0 */
    ble     .Lt_fail
    cmp     r3, #0                      /* out_max <= 0 */
    ble     .Lt_fail
    adds    r1, r0, r1                  /* r1 = in_end */
    bcs     .Lt_fail                    /* 32-bit pointer wrap-around */
    adds    r3, r2, r3                  /* r3 = out_end */
    bcs     .Lt_fail                    /* 32-bit pointer wrap-around */
    movs    r6, #0                      /* bit reader empty: first read refills */
    movs    r4, #1
    mov     r12, r4                     /* last_offset = 1 */

/* Literal run: the stream starts with an (implied) zero decision bit, so the
 * very first thing read is a literal length. */
.Lt_literal:
    bl      .Lt_elias0                  /* r4 = L (>= 1) */
    subs    r5, r1, r0                  /* input bytes left */
    cmp     r5, r4
    blo     .Lt_fail                    /* truncated literal run */
    subs    r5, r3, r2                  /* output bytes left */
    cmp     r5, r4
    blo     .Lt_fail                    /* would exceed out_max */
.Lt_lit_lp:
    ldrb    r5, [r0]
    strb    r5, [r2]
    adds    r0, #1
    adds    r2, #1
    subs    r4, #1
    bne     .Lt_lit_lp

.Lt_after_lit:
    /* Decision bit after a LiteralRun: 0 -> MatchLast, 1 -> new/EOF loop. */
    bl      .Lt_bit
    bcs     .Lt_new
    bl      .Lt_elias0                  /* MatchLast length */
.Lt_copy:
    ldr     r7, [sp]                    /* out_start */
    subs    r5, r2, r7                  /* out_pos */
    cmp     r5, r12
    blo     .Lt_fail                    /* offset > out_pos */
    subs    r5, r3, r2                  /* output bytes left */
    cmp     r5, r4
    blo     .Lt_fail                    /* would exceed out_max */
    mov     r5, r12                     /* Thumb-1 has no high-register SUB */
    subs    r5, r2, r5                  /* r5 = out_pos - last_offset */
.Lt_match_lp:
    ldrb    r7, [r5]
    strb    r7, [r2]
    adds    r5, #1
    adds    r2, #1
    subs    r4, #1
    bne     .Lt_match_lp

.Lt_after_match:
    /* Decision bit after a Match: 0 -> next LiteralRun, 1 -> new/EOF loop. */
    bl      .Lt_bit
    bcc     .Lt_literal

.Lt_new:
    /* 0 -> EOF, 1 -> MatchNew */
    bl      .Lt_bit
    bcc     .Lt_eof
    bl      .Lt_elias1                  /* r4 = msb (>= 1) */
    lsrs    r5, r4, #24
    bne     .Lt_fail                    /* (msb << 8) would overflow 32 bits */
    cmp     r0, r1
    bcs     .Lt_fail                    /* truncated offset LSB byte */
    ldrb    r5, [r0]
    adds    r0, #1
    lsls    r4, r4, #8
    subs    r4, r4, r5                  /* offset = msb * 256 - lsb (>= 1) */
    mov     r12, r4                     /* last_offset = offset */
    movs    r4, #1
.Lt_len3_lp:
    bl      .Lt_bit
    adcs    r4, r4                      /* r4 = 2 * r4 + bit */
    cmp     r4, #8
    blo     .Lt_len3_lp                 /* exactly three bits: x in 0..7 */
    subs    r4, #15                     /* r4 == 0 iff x == 7 */
    beq     .Lt_len3_long
    adds    r4, #9                      /* L = x + 2 (2..8) */
    b       .Lt_copy
.Lt_len3_long:
    bl      .Lt_elias0
    adds    r4, #8                      /* L = elias + 8 (>= 9) */
    bcs     .Lt_fail                    /* elias + 8 overflowed 32 bits */
    b       .Lt_copy

.Lt_eof:
    pop     {r0, r4, r5, r6, r7}        /* r0 = out_start */
    subs    r0, r2, r0                  /* return out_ptr - out_start */
    pop     {pc}

.Lt_fail:
    pop     {r0, r4, r5, r6, r7}
    movs    r0, #1
    rsbs    r0, r0, #0                  /* return -1 */
    pop     {pc}

/* Read one bit into the carry flag (subroutine, called with bl). */
.Lt_bit:
    lsls    r6, r6, #1                  /* C = bit; Z = 1 when the byte is spent */
    bne     .Lt_bit_ret
    cmp     r0, r1
    bcs     .Lt_fail                    /* truncated control byte */
    ldrb    r6, [r0]
    adds    r0, #1
    lsls    r6, r6, #1                  /* byte bits 7..0 -> bits 30..23 */
    adds    r6, #1                      /* sentinel below the payload */
    lsls    r6, r6, #23
    b       .Lt_bit
.Lt_bit_ret:
    bx      lr

/* Elias gamma into r4. r7 holds the return address because .Lt_bit clobbers
 * lr. The inverted variant (offset msb) accumulates the complement u = ~v,
 * whose recursion u <- 2u + payload is the very same single `adcs` as the
 * plain code, and whose carry flag is an exact 32-bit overflow test (carry
 * set for the plain code, carry clear for the inverted one). */
.Lt_elias1:
    mov     r7, lr
    movs    r4, #2
    rsbs    r4, r4, #0                  /* r4 = ~1 = 0xFFFFFFFE */
.Lt_el1_lp:
    bl      .Lt_bit
    bcs     .Lt_el1_stop                /* stop bit */
    bl      .Lt_bit                     /* payload bit */
    adcs    r4, r4                      /* u = 2u + payload */
    bcc     .Lt_fail                    /* inverted Elias overflowed 32 bits */
    b       .Lt_el1_lp
.Lt_el1_stop:
    mvns    r4, r4                      /* r4 = msb (>= 1) */
    bx      r7

.Lt_elias0:
    mov     r7, lr
    movs    r4, #1
.Lt_el0_lp:
    bl      .Lt_bit
    bcs     .Lt_el0_stop                /* stop bit */
    bl      .Lt_bit                     /* payload bit */
    adcs    r4, r4                      /* r4 = 2 * r4 + payload */
    bcs     .Lt_fail                    /* Elias value overflowed 32 bits */
    b       .Lt_el0_lp
.Lt_el0_stop:
    bx      r7

    .size   lz0dec_tiny_armv6m, .-lz0dec_tiny_armv6m
    .section .note.GNU-stack,"",%progbits

#endif /* __ELF__ && __arm__ && !__aarch64__ && !_WIN32 */
