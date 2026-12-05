/*
 * lz0dec_ultra_tiny_armv6m.S - Extreme size-optimized trusted-stream LZ0 v0.1
 *                              decompressor for ARMv6-M / Cortex-M0+ (Thumb-1)
 *
 * int lz0dec_ultra_tiny_armv6m(const unsigned char *in, unsigned char *out);
 *
 * - Strict ARMv6-M (Thumb-1) instruction subset: all instructions are 16-bit
 *   encodings, and the only 32-bit encoding used is `bl` for intra-file calls.
 * - Zero heap allocations, zero lookup tables, zero literal pools.
 * - No unaligned memory access: ldrb/strb only.
 * - AAPCS conformant with a single 20-byte frame holding exactly the
 *   callee-saved registers this code uses (r4-r7) plus lr; r8-r11 and r12 are
 *   never written. On ARMv6-M a literally zero-byte frame is impossible for
 *   this decoder: the byte copy loops need five low (r0-r7) registers and only
 *   four of those (r0-r3) are caller-saved; Thumb-1 also cannot use r8-r12 as
 *   the base or target of ldrb/strb, so they can only hold bounds, not the
 *   copy pointers.  The 20-byte frame leaves SP at 4 mod 8 while this leaf
 *   function runs; with no calls and an exact restore on every exit the
 *   caller's 8-byte alignment is untouched, so a 24-byte frame would only
 *   waste 4 bytes of stack.
 * - Unchecked trusted-input contract: the caller guarantees a valid non-empty
 *   LZ0 v0.1 stream and enough output capacity.
 * - Deliberately unlike lz0dec_tiny_armv6m.S, the two Elias variants share one
 *   kernel selected by a mode register: that is ~8 bytes of code smaller for
 *   the cost of one extra `subs` per bit pair, which only matters here.
 *   The bit reader is byte-identical to the tiny decoder's.
 *
 * Register map:
 *   r0  src (advances)          r5  last_offset
 *   r1  out_ptr (advances)      r6  scratch (Elias mode, copy src, offset LSB)
 *   r2  out_start               r7  scratch (copy byte, Elias return address)
 *   r3  length / Elias accumulator
 *   r4  bit-reader sentinel word
 */

#if defined(__ELF__) && defined(__arm__) && !defined(__aarch64__) && !defined(_WIN32)

    .syntax unified
    .thumb
    .text
    .p2align 1

    .globl  lz0dec_ultra_tiny_armv6m
    .type   lz0dec_ultra_tiny_armv6m, %function
    .thumb_func
lz0dec_ultra_tiny_armv6m:
    push    {r4, r5, r6, r7, lr}
    movs    r2, r1                      /* out_start */
    movs    r5, #1                      /* last_offset = 1 */
    movs    r4, #0                      /* bit reader empty: first read refills */

.Lu_literal:
    bl      .Lu_elias0                  /* r3 = L (>= 1) */
.Lu_lit_lp:
    ldrb    r7, [r0]
    strb    r7, [r1]
    adds    r0, #1
    adds    r1, #1
    subs    r3, #1
    bne     .Lu_lit_lp

    /* Decision bit after a LiteralRun: 0 -> MatchLast, 1 -> new/EOF loop. */
    bl      .Lu_bit
    bcs     .Lu_new
    bl      .Lu_elias0                  /* MatchLast length */
.Lu_copy:
    subs    r6, r1, r5                  /* r6 = out_ptr - last_offset */
.Lu_match_lp:
    ldrb    r7, [r6]
    strb    r7, [r1]
    adds    r6, #1
    adds    r1, #1
    subs    r3, #1
    bne     .Lu_match_lp

    /* Decision bit after a Match: 0 -> next LiteralRun, 1 -> new/EOF loop. */
    bl      .Lu_bit
    bcc     .Lu_literal

.Lu_new:
    /* 0 -> EOF, 1 -> MatchNew */
    bl      .Lu_bit
    bcc     .Lu_eof
    bl      .Lu_elias1                  /* r3 = msb (>= 1) */
    ldrb    r6, [r0]                    /* offset LSB byte */
    adds    r0, #1
    lsls    r5, r3, #8
    subs    r5, r5, r6                  /* last_offset = msb * 256 - lsb */
    movs    r3, #1
.Lu_len3_lp:
    bl      .Lu_bit
    adcs    r3, r3                      /* r3 = 2 * r3 + bit */
    cmp     r3, #8
    blo     .Lu_len3_lp                 /* exactly three bits: x in 0..7 */
    subs    r3, #15                     /* r3 == 0 iff x == 7 */
    beq     .Lu_len3_long
    adds    r3, #9                      /* L = x + 2 (2..8) */
    b       .Lu_copy
.Lu_len3_long:
    bl      .Lu_elias0
    adds    r3, #8                      /* L = elias + 8 (>= 9) */
    b       .Lu_copy

.Lu_eof:
    subs    r0, r1, r2                  /* return out_ptr - out_start */
    pop     {r4, r5, r6, r7, pc}

/* Read one bit into the carry flag (subroutine, called with bl). */
.Lu_bit:
    lsls    r4, r4, #1                  /* C = bit; Z = 1 when the byte is spent */
    bne     .Lu_bit_ret
    ldrb    r4, [r0]
    adds    r0, #1
    lsls    r4, r4, #1                  /* byte bits 7..0 -> bits 30..23 */
    adds    r4, #1                      /* sentinel below the payload */
    lsls    r4, r4, #23
    b       .Lu_bit
.Lu_bit_ret:
    bx      lr

/* Elias gamma into r3; r6 = 0 (plain) or 1 (inverted) selects the mode.
 * The plain variant accumulates v <- 2v + payload from v = 1.  The inverted
 * one accumulates u = -v from u = -1 through the very same `adcs` plus the
 * `subs r3, r3, r6`, i.e. u <- 2u + payload - mode, so u' = -(2v + ~payload);
 * the tail's rsbs turns the final u back into msb.  (The tiny decoder uses the
 * complement ~v instead, which needs no subtraction but a second kernel.)
 * r7 holds the return address because .Lu_bit clobbers lr. */
.Lu_elias1:
    movs    r6, #1
    movs    r3, #1
    rsbs    r3, r3, #0                  /* r3 = -1: accumulate -msb */
    b       .Lu_elias
.Lu_elias0:
    movs    r6, #0
    movs    r3, #1
.Lu_elias:
    mov     r7, lr
.Lu_el_lp:
    bl      .Lu_bit
    bcs     .Lu_el_done                 /* stop bit */
    bl      .Lu_bit                     /* payload bit */
    adcs    r3, r3                      /* r3 = 2 * r3 + payload */
    subs    r3, r3, r6                  /* inverted mode: payload XOR 1 */
    b       .Lu_el_lp
.Lu_el_done:
    cmp     r6, #0
    beq     .Lu_el_ret
    rsbs    r3, r3, #0
.Lu_el_ret:
    bx      r7

    .size   lz0dec_ultra_tiny_armv6m, .-lz0dec_ultra_tiny_armv6m
    .section .note.GNU-stack,"",%progbits

#endif /* __ELF__ && __arm__ && !__aarch64__ && !_WIN32 */
