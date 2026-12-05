/*
 * test_z80.c - Execution test for the assembled Z80 decoders
 *
 *   bin/lz0dec_tiny_z80.bin        (checked, full LZ0 v0.1 contract)
 *   bin/lz0dec_ultra_tiny_z80.bin  (trusted-stream, minimum .text)
 *
 * The decoders are plain Z80 machine code, so this file contains a Z80
 * interpreter that executes them instruction by instruction.  There is no
 * Z80 Linux toolchain or QEMU target to build a freestanding ELF for (unlike
 * tests/test_rv32.c and tests/test_armv6m.c, which run under QEMU with real
 * mmap2/mprotect guard pages), so the guard lives in-process here instead.
 * The
 * interpreter is used the way the ARM/RISC-V harnesses use mmap() +
 * PROT_NONE guard pages: every memory access is checked against an explicit
 * access map, and any read or write outside the region the decoder is
 * allowed to touch (its own code, the input stream, the output buffer, the
 * stack) is reported as a guard violation instead of silently succeeding.
 * The input stream region is exactly in_size bytes and the output region is
 * exactly out_max bytes, so a one-byte over-read or over-write fails.
 *
 * Coverage, mirroring tests/test_rv32.c and tests/test_armv6m.c:
 *   - interpreter self-test: all 8-bit ALU flags for every A,B pair,
 *     RLCA/RRCA/RLA/RRA, every CB rotate/shift, BIT for all 8 bits (the
 *     length-3 test), LDIR including the overlapping forward copy,
 *     ADD/SBC/ADC HL over boundary values, NEG, SCF/CCF, EX DE,HL,
 *     INC/DEC and PUSH/POP
 *   - register discipline: a clean machine and one with A/F/IY/shadows
 *     filled with junk must produce identical output; the shadow registers
 *     must survive (and IY for ultra_tiny), and the measured stack peak must
 *     stay inside the documented 14/10 bytes
 *   - argument and 16-bit wrap-around guards (NULL, 0, negative, in+in_size
 *     and out+out_max wrapping past 0xFFFF)
 *   - forged 16-bit overflow streams (Elias beyond 16 bits, msb >= 0x100,
 *     elias + 8 wrapping at 0x10000) checked against the min decoder
 *   - the golden raw vectors from tests/vectors (the same ones the ARM and
 *     RISC-V harnesses use), plus truncation at every cut point, undersized
 *     output buffers, and bit-flip mutation
 *   - corpus files compressed with the real encoder at levels 1, 6 and 9
 *   - the offset boundary table from test_ultra16.c
 *   - 300 randomized encode/decode round trips
 *
 * Build/run (hosted, like test_ultra16.c):
 *     make test_z80
 */
#define _POSIX_C_SOURCE 200809L
#include "lz0.h"
#include "lz0_internal.h"
#include "lz0dec.h" /* declares lz0dec_min, linked in from lz0/lz0dec_min.c */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Z80 interpreter                                                           */
/* ------------------------------------------------------------------------- */

#define CODE_ADDR 0x0000u
#define CODE_MAX  0x0600u
#define STACK_TOP 0x0E00u
#define OUT_ADDR  0x1000u
#define OUT_MAXZ  32767u
#define IN_ADDR   0x9000u
#define SENTINEL  0xFFFEu

#define F_C 0x01
#define F_N 0x02
#define F_P 0x04
#define F_X 0x08
#define F_H 0x10
#define F_Y 0x20
#define F_Z 0x40
#define F_S 0x80

typedef struct {
    uint16_t pc, sp, ix, iy;
    uint8_t a, f, b, c, d, e, h, l;
    uint16_t af2, bc2, de2, hl2;
    uint8_t mem[65536];
    uint8_t map[65536]; /* bit0 readable, bit1 writable */
    uint64_t cyc;
    uint32_t steps;
    uint16_t sp_min; /* deepest SP seen (the stack-budget assertion) */
} z80;

static int g_bad;
static char g_badmsg[200];

static void badf(const char *fmt, ...) {
    if (!g_bad) {
        va_list ap;
        g_bad = 1;
        va_start(ap, fmt);
        vsnprintf(g_badmsg, sizeof(g_badmsg), fmt, ap);
        va_end(ap);
    }
}
#define bad(...) badf(__VA_ARGS__)

static uint8_t rd(z80 *z, uint16_t a) {
    if (!(z->map[a] & 1)) {
        bad("read 0x%04X (not mapped for reading) pc=0x%04X", a, z->pc);
        return 0;
    }
    return z->mem[a];
}

static void wr(z80 *z, uint16_t a, uint8_t v) {
    if (!(z->map[a] & 2)) {
        bad("write 0x%04X (not mapped for writing) pc=0x%04X", a, z->pc);
        return;
    }
    z->mem[a] = v;
}

static uint8_t fetch(z80 *z) { return rd(z, z->pc++); }
static uint16_t fetch16(z80 *z) {
    uint16_t lo = fetch(z);
    uint16_t hi = fetch(z);
    return (uint16_t)(lo | (hi << 8));
}
static uint16_t rd16(z80 *z, uint16_t a) {
    uint16_t lo = rd(z, a);
    uint16_t hi = rd(z, (uint16_t)(a + 1));
    return (uint16_t)(lo | (hi << 8));
}
static void wr16(z80 *z, uint16_t a, uint16_t v) {
    wr(z, a, (uint8_t)v);
    wr(z, (uint16_t)(a + 1), (uint8_t)(v >> 8));
}

static void push16(z80 *z, uint16_t v) {
    z->sp = (uint16_t)(z->sp - 2);
    wr16(z, z->sp, v);
}
static uint16_t pop16(z80 *z) {
    uint16_t v = rd16(z, z->sp);
    z->sp = (uint16_t)(z->sp + 2);
    return v;
}

static uint8_t *reg8(z80 *z, int i) {
    switch (i) {
    case 0: return &z->b;
    case 1: return &z->c;
    case 2: return &z->d;
    case 3: return &z->e;
    case 4: return &z->h;
    case 5: return &z->l;
    case 7: return &z->a;
    default: return NULL;
    }
}

/* pf: 0 none, 1 = DD (IX), 2 = FD (IY).  Index 4/5 then mean IXH/IYH, IXL/IYL. */
static uint8_t get8(z80 *z, int i, int pf) {
    if (pf && (i == 4 || i == 5)) {
        uint16_t v = (pf == 1) ? z->ix : z->iy;
        return (uint8_t)((i == 4) ? (v >> 8) : (v & 0xFF));
    }
    return *reg8(z, i);
}

static void set8(z80 *z, int i, int pf, uint8_t v) {
    if (pf && (i == 4 || i == 5)) {
        uint16_t *p = (pf == 1) ? &z->ix : &z->iy;
        if (i == 4) *p = (uint16_t)((*p & 0x00FF) | ((uint16_t)v << 8));
        else *p = (uint16_t)((*p & 0xFF00) | v);
        return;
    }
    *reg8(z, i) = v;
}

static int parity_even(uint8_t v) { return (__builtin_parity(v) == 0); }

enum { A_ADD, A_ADC, A_SUB, A_SBC, A_AND, A_XOR, A_OR, A_CP };

static void alu8(z80 *z, int kind, uint8_t v) {
    uint8_t a = z->a, r = 0;
    int cin = (z->f & F_C) ? 1 : 0;
    int carry = 0, half = 0, ovf = 0;
    switch (kind) {
    case A_ADD:
        r = (uint8_t)(a + v);
        carry = ((int)a + v) > 0xFF;
        half = ((a & 0x0F) + (v & 0x0F)) > 0x0F;
        ovf = (~(a ^ v) & (a ^ r) & 0x80) != 0;
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H | F_P | F_S | F_Z | F_X | F_Y)) | (carry ? F_C : 0) |
                         ((r & F_S) ? F_S : 0) | (r == 0 ? F_Z : 0) | (half ? F_H : 0) |
                         (ovf ? F_P : 0) | (r & (F_X | F_Y)));
        break;
    case A_ADC:
        r = (uint8_t)(a + v + cin);
        carry = ((int)a + v + cin) > 0xFF;
        half = ((a & 0x0F) + (v & 0x0F) + cin) > 0x0F;
        ovf = (~(a ^ v) & (a ^ r) & 0x80) != 0;
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H | F_P | F_S | F_Z | F_X | F_Y)) | (carry ? F_C : 0) |
                         ((r & F_S) ? F_S : 0) | (r == 0 ? F_Z : 0) | (half ? F_H : 0) |
                         (ovf ? F_P : 0) | (r & (F_X | F_Y)));
        break;
    case A_SUB:
    case A_CP:
        r = (uint8_t)(a - v);
        carry = a < v;
        half = (a & 0x0F) < (v & 0x0F);
        ovf = ((a ^ v) & (a ^ r) & 0x80) != 0;
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H | F_P | F_S | F_Z | F_X | F_Y)) | (carry ? F_C : 0) | F_N |
                         ((r & F_S) ? F_S : 0) | (r == 0 ? F_Z : 0) | (half ? F_H : 0) |
                         (ovf ? F_P : 0) | ((kind == A_CP ? v : r) & (F_X | F_Y)));
        break;
    case A_SBC:
        r = (uint8_t)(a - v - cin);
        carry = ((int)a - v - cin) < 0;
        half = ((a & 0x0F) - (v & 0x0F) - cin) < 0;
        ovf = ((a ^ v) & (a ^ r) & 0x80) != 0;
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H | F_P | F_S | F_Z | F_X | F_Y)) | (carry ? F_C : 0) | F_N |
                         ((r & F_S) ? F_S : 0) | (r == 0 ? F_Z : 0) | (half ? F_H : 0) |
                         (ovf ? F_P : 0) | (r & (F_X | F_Y)));
        break;
    case A_AND:
        r = (uint8_t)(a & v);
        z->f = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | F_H | (parity_even(r) ? F_P : 0) |
                         (r & (F_X | F_Y)));
        break;
    case A_XOR:
        r = (uint8_t)(a ^ v);
        z->f = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | (parity_even(r) ? F_P : 0) |
                         (r & (F_X | F_Y)));
        break;
    case A_OR:
        r = (uint8_t)(a | v);
        z->f = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | (parity_even(r) ? F_P : 0) |
                         (r & (F_X | F_Y)));
        break;
    }
    if (kind != A_CP) z->a = r;
}

static void alu_inc(z80 *z, uint8_t *p) {
    uint8_t v = *p;
    uint8_t r = (uint8_t)(v + 1);
    z->f = (uint8_t)((z->f & F_C) | (r & F_S) | (r == 0 ? F_Z : 0) |
                     (((v & 0x0F) == 0x0F) ? F_H : 0) | (v == 0x7F ? F_P : 0) |
                     (r & (F_X | F_Y)));
    *p = r;
}

static void alu_dec(z80 *z, uint8_t *p) {
    uint8_t v = *p;
    uint8_t r = (uint8_t)(v - 1);
    z->f = (uint8_t)((z->f & F_C) | (r & F_S) | (r == 0 ? F_Z : 0) |
                     (((v & 0x0F) == 0) ? F_H : 0) | (v == 0x80 ? F_P : 0) | F_N |
                     (r & (F_X | F_Y)));
    *p = r;
}

static uint16_t rr_pair(const z80 *z, int i) {
    switch (i) {
    case 0: return (uint16_t)((z->b << 8) | z->c);
    case 1: return (uint16_t)((z->d << 8) | z->e);
    case 2: return (uint16_t)((z->h << 8) | z->l);
    default: return z->sp;
    }
}

static void adc16(z80 *z, uint16_t v) {
    uint16_t hl = (uint16_t)((z->h << 8) | z->l);
    int cin = (z->f & F_C) ? 1 : 0;
    uint32_t r32 = (uint32_t)hl + v + cin;
    uint16_t r = (uint16_t)r32;
    int ovf = (~(hl ^ v) & (hl ^ r) & 0x8000) != 0;
    z->h = (uint8_t)(r >> 8);
    z->l = (uint8_t)r;
    z->f = (uint8_t)(((r >> 8) & F_S) | (r == 0 ? F_Z : 0) |
                     ((((hl & 0x0FFF) + (v & 0x0FFF) + cin) > 0x0FFF) ? F_H : 0) |
                     (ovf ? F_P : 0) | ((r32 >> 16) & F_C) |
                     ((uint8_t)(r >> 8) & (F_X | F_Y)));
}

static void sbc16(z80 *z, uint16_t v) {
    uint16_t hl = (uint16_t)((z->h << 8) | z->l);
    int cin = (z->f & F_C) ? 1 : 0;
    int32_t r32 = (int32_t)hl - v - cin;
    uint16_t r = (uint16_t)r32;
    int ovf = ((hl ^ v) & (hl ^ r) & 0x8000) != 0;
    z->h = (uint8_t)(r >> 8);
    z->l = (uint8_t)r;
    z->f = (uint8_t)(((r >> 8) & F_S) | (r == 0 ? F_Z : 0) |
                     ((((int)(hl & 0x0FFF) - (int)(v & 0x0FFF) - cin) < 0) ? F_H : 0) |
                     (ovf ? F_P : 0) | F_N | (r32 < 0 ? F_C : 0) |
                     ((uint8_t)(r >> 8) & (F_X | F_Y)));
}

static void rot(z80 *z, uint8_t *p, int kind) {
    uint8_t v = *p, r = 0;
    int c = (z->f & F_C) ? 1 : 0;
    switch (kind) {
    case 0: /* RLC */ r = (uint8_t)((v << 1) | (v >> 7)); c = v >> 7; break;
    case 1: /* RRC */ r = (uint8_t)((v >> 1) | (v << 7)); c = v & 1; break;
    case 2: /* RL  */ r = (uint8_t)((v << 1) | c); c = v >> 7; break;
    case 3: /* RR  */ r = (uint8_t)((v >> 1) | (c << 7)); c = v & 1; break;
    case 4: /* SLA */ r = (uint8_t)(v << 1); c = v >> 7; break;
    case 5: /* SRA */ r = (uint8_t)((v >> 1) | (v & 0x80)); c = v & 1; break;
    case 6: /* SLL */ r = (uint8_t)((v << 1) | 1); c = v >> 7; break;
    default: /* SRL */ r = (uint8_t)(v >> 1); c = v & 1; break;
    }
    *p = r;
    z->f = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | (c ? F_C : 0) |
                     (parity_even(r) ? F_P : 0) | (r & (F_X | F_Y)));
}

/* Execute one instruction.  Returns 0, or -1 on an unsupported opcode. */
static int z80_step(z80 *z) {
    uint8_t op = fetch(z);
    int pf = 0;
    if (op == 0xDD || op == 0xFD) {
        pf = (op == 0xDD) ? 1 : 2;
        z->cyc += 4;
        op = fetch(z);
    }

    if (pf && op == 0x21) { /* LD IX/IY,nn */
        uint16_t v = fetch16(z);
        if (pf == 1) z->ix = v; else z->iy = v;
        z->cyc += 14;
        return 0;
    }
    if (pf && (op == 0x23 || op == 0x2B)) { /* INC/DEC IX/IY */
        uint16_t *p = (pf == 1) ? &z->ix : &z->iy;
        *p = (uint16_t)(*p + (op == 0x23 ? 1 : -1));
        z->cyc += 10;
        return 0;
    }
    if (pf && op == 0xE5) { push16(z, (pf == 1) ? z->ix : z->iy); z->cyc += 15; return 0; }
    if (pf && op == 0xE1) {
        uint16_t v = pop16(z);
        if (pf == 1) z->ix = v; else z->iy = v;
        z->cyc += 14;
        return 0;
    }
    if (pf && op == 0xF9) { z->sp = (pf == 1) ? z->ix : z->iy; z->cyc += 10; return 0; }
    if (pf && (op == 0x09 || op == 0x19 || op == 0x29 || op == 0x39)) { /* ADD IX,rr */
        uint16_t *dst = (pf == 1) ? &z->ix : &z->iy;
        uint32_t r = (uint32_t)*dst + rr_pair(z, (op >> 4) & 3);
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H)) | (((r >> 16) & 1) ? F_C : 0) |
                         ((((*dst & 0x0FFF) + (rr_pair(z, (op >> 4) & 3) & 0x0FFF)) > 0x0FFF) ? F_H : 0));
        *dst = (uint16_t)r;
        z->cyc += 15;
        return 0;
    }
    if (pf && (op == 0x34 || op == 0x35)) { /* INC/DEC (IX+d) */
        int8_t d = (int8_t)fetch(z);
        uint16_t a = (uint16_t)(((pf == 1) ? z->ix : z->iy) + d);
        uint8_t v = rd(z, a);
        if (op == 0x34) alu_inc(z, &v); else alu_dec(z, &v);
        wr(z, a, v);
        z->cyc += 23;
        return 0;
    }
    if (pf && op == 0x36) { /* LD (IX+d),n */
        int8_t d = (int8_t)fetch(z);
        uint8_t v = fetch(z);
        wr(z, (uint16_t)(((pf == 1) ? z->ix : z->iy) + d), v);
        z->cyc += 19;
        return 0;
    }

    switch (op) {
    case 0x00: z->cyc += 4; return 0; /* NOP */
    case 0x07: case 0x0F: case 0x17: case 0x1F: { /* RLCA / RRCA / RLA / RRA */
        /* Only C, H and N are affected: S, Z and P/V survive.  RLA/RRA feed
         * the old carry back in, RLCA/RRCA the shifted-out bit. */
        uint8_t c, in;
        if (op & 8) { /* RRCA, RRA: bit 0 out */
            c = (uint8_t)(z->a & 1);
            in = (op & 0x10) ? (uint8_t)((z->f & F_C) ? 0x80 : 0) : (uint8_t)(c << 7);
            z->a = (uint8_t)((z->a >> 1) | in);
        } else { /* RLCA, RLA: bit 7 out */
            c = (uint8_t)(z->a >> 7);
            in = (op & 0x10) ? (uint8_t)((z->f & F_C) ? 1 : 0) : c;
            z->a = (uint8_t)((z->a << 1) | in);
        }
        z->f = (uint8_t)((z->f & ~(F_C | F_H | F_N)) | (c ? F_C : 0));
        z->cyc += 4;
        return 0;
    }
    case 0x01: case 0x11: case 0x21: case 0x31: { /* LD rr,nn */
        uint16_t v = fetch16(z);
        switch (op >> 4) {
        case 0: z->b = (uint8_t)(v >> 8); z->c = (uint8_t)v; break;
        case 1: z->d = (uint8_t)(v >> 8); z->e = (uint8_t)v; break;
        case 2: z->h = (uint8_t)(v >> 8); z->l = (uint8_t)v; break;
        default: z->sp = v; break;
        }
        z->cyc += 10;
        return 0;
    }
    case 0x03: case 0x13: case 0x23: case 0x33: { /* INC rr */
        switch (op >> 4) {
        case 0: { uint16_t v = (uint16_t)(((z->b << 8) | z->c) + 1); z->b = (uint8_t)(v >> 8); z->c = (uint8_t)v; break; }
        case 1: { uint16_t v = (uint16_t)(((z->d << 8) | z->e) + 1); z->d = (uint8_t)(v >> 8); z->e = (uint8_t)v; break; }
        case 2: { uint16_t v = (uint16_t)(((z->h << 8) | z->l) + 1); z->h = (uint8_t)(v >> 8); z->l = (uint8_t)v; break; }
        default: z->sp = (uint16_t)(z->sp + 1); break;
        }
        z->cyc += 6;
        return 0;
    }
    case 0x0B: case 0x1B: case 0x2B: case 0x3B: { /* DEC rr */
        switch (op >> 4) {
        case 0: { uint16_t v = (uint16_t)(((z->b << 8) | z->c) - 1); z->b = (uint8_t)(v >> 8); z->c = (uint8_t)v; break; }
        case 1: { uint16_t v = (uint16_t)(((z->d << 8) | z->e) - 1); z->d = (uint8_t)(v >> 8); z->e = (uint8_t)v; break; }
        case 2: { uint16_t v = (uint16_t)(((z->h << 8) | z->l) - 1); z->h = (uint8_t)(v >> 8); z->l = (uint8_t)v; break; }
        default: z->sp = (uint16_t)(z->sp - 1); break;
        }
        z->cyc += 6;
        return 0;
    }
    case 0x09: case 0x19: case 0x29: case 0x39: { /* ADD HL,rr */
        uint16_t hl = (uint16_t)((z->h << 8) | z->l);
        uint16_t v = rr_pair(z, (op >> 4) & 3);
        uint32_t r = (uint32_t)hl + v;
        z->f = (uint8_t)((z->f & ~(F_C | F_N | F_H)) | (((r >> 16) & 1) ? F_C : 0) |
                         ((((hl & 0x0FFF) + (v & 0x0FFF)) > 0x0FFF) ? F_H : 0));
        z->h = (uint8_t)(r >> 8);
        z->l = (uint8_t)r;
        z->cyc += 11;
        return 0;
    }
    case 0x10: { /* DJNZ */
        int8_t d = (int8_t)fetch(z);
        z->b = (uint8_t)(z->b - 1);
        z->cyc += 13;
        if (z->b) {
            z->pc = (uint16_t)(z->pc + d);
            z->cyc += 5;
        }
        return 0;
    }
    case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: { /* JR */
        int8_t d = (int8_t)fetch(z);
        int take = (op == 0x18) || ((op == 0x20) && !(z->f & F_Z)) ||
                   ((op == 0x28) && (z->f & F_Z)) || ((op == 0x30) && !(z->f & F_C)) ||
                   ((op == 0x38) && (z->f & F_C));
        z->cyc += 12;
        if (take) z->pc = (uint16_t)(z->pc + d);
        else z->cyc -= 5;
        return 0;
    }
    case 0x02: wr(z, (uint16_t)((z->b << 8) | z->c), z->a); z->cyc += 7; return 0;
    case 0x0A: z->a = rd(z, (uint16_t)((z->b << 8) | z->c)); z->cyc += 7; return 0;
    case 0x12: wr(z, (uint16_t)((z->d << 8) | z->e), z->a); z->cyc += 7; return 0;
    case 0x1A: z->a = rd(z, (uint16_t)((z->d << 8) | z->e)); z->cyc += 7; return 0;
    case 0x37: /* SCF */
        z->f = (uint8_t)((z->f & (F_S | F_Z | F_P)) | F_C | (z->f & (F_X | F_Y)));
        z->cyc += 4; return 0;
    case 0x3F: /* CCF */
        z->f = (uint8_t)((z->f & (F_S | F_Z | F_P)) | ((z->f & F_C) ? F_H : F_C) |
                         (z->f & (F_X | F_Y)));
        z->cyc += 4; return 0;
    case 0x2F: /* CPL */
        z->a = (uint8_t)~z->a;
        z->f = (uint8_t)(z->f | F_H | F_N);
        z->cyc += 4; return 0;
    case 0x27: /* DAA - not used by the decoders */
        bad("unsupported opcode DAA at pc=0x%04X", z->pc, 0);
        return -1;
    case 0x76: /* HALT - not used */
        bad("unsupported opcode HALT at pc=0x%04X", z->pc, 0);
        return -1;
    case 0xC3: z->pc = fetch16(z); z->cyc += 10; return 0;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA:
    case 0xE2: case 0xEA: case 0xF2: case 0xFA: { /* JP cc,nn */
        uint16_t t = fetch16(z);
        int take = 0;
        switch (op) {
        case 0xC2: take = !(z->f & F_Z); break;
        case 0xCA: take = (z->f & F_Z) != 0; break;
        case 0xD2: take = !(z->f & F_C); break;
        case 0xDA: take = (z->f & F_C) != 0; break;
        case 0xE2: take = !(z->f & F_P); break;
        case 0xEA: take = (z->f & F_P) != 0; break;
        case 0xF2: take = !(z->f & F_S); break;
        default: take = (z->f & F_S) != 0; break;
        }
        if (take) z->pc = t;
        z->cyc += 10;
        return 0;
    }
    case 0xCD: { uint16_t t = fetch16(z); push16(z, z->pc); z->pc = t; z->cyc += 17; return 0; }
    case 0xC4: case 0xCC: case 0xD4: case 0xDC:
    case 0xE4: case 0xEC: case 0xF4: case 0xFC: { /* CALL cc,nn */
        uint16_t t = fetch16(z);
        int take = 0;
        switch (op) {
        case 0xC4: take = !(z->f & F_Z); break;
        case 0xCC: take = (z->f & F_Z) != 0; break;
        case 0xD4: take = !(z->f & F_C); break;
        case 0xDC: take = (z->f & F_C) != 0; break;
        case 0xE4: take = !(z->f & F_P); break;
        case 0xEC: take = (z->f & F_P) != 0; break;
        case 0xF4: take = !(z->f & F_S); break;
        default: take = (z->f & F_S) != 0; break;
        }
        z->cyc += 10;
        if (take) { push16(z, z->pc); z->pc = t; z->cyc += 7; }
        return 0;
    }
    case 0xC9: z->pc = pop16(z); z->cyc += 10; return 0;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8:
    case 0xE0: case 0xE8: case 0xF0: case 0xF8: { /* RET cc */
        int take = 0;
        switch (op) {
        case 0xC0: take = !(z->f & F_Z); break;
        case 0xC8: take = (z->f & F_Z) != 0; break;
        case 0xD0: take = !(z->f & F_C); break;
        case 0xD8: take = (z->f & F_C) != 0; break;
        case 0xE0: take = !(z->f & F_P); break;
        case 0xE8: take = (z->f & F_P) != 0; break;
        case 0xF0: take = !(z->f & F_S); break;
        default: take = (z->f & F_S) != 0; break;
        }
        z->cyc += 5;
        if (take) { z->pc = pop16(z); z->cyc += 6; }
        return 0;
    }
    case 0xC1: case 0xD1: case 0xE1: case 0xF1: { /* POP */
        uint16_t v = pop16(z);
        switch ((op >> 4) & 3) {
        case 0: z->b = (uint8_t)(v >> 8); z->c = (uint8_t)v; break;
        case 1: z->d = (uint8_t)(v >> 8); z->e = (uint8_t)v; break;
        case 2: z->h = (uint8_t)(v >> 8); z->l = (uint8_t)v; break;
        default: z->a = (uint8_t)(v >> 8); z->f = (uint8_t)v; break;
        }
        z->cyc += 10;
        return 0;
    }
    case 0xC5: case 0xD5: case 0xE5: case 0xF5: { /* PUSH */
        uint16_t v;
        switch ((op >> 4) & 3) {
        case 0: v = (uint16_t)((z->b << 8) | z->c); break;
        case 1: v = (uint16_t)((z->d << 8) | z->e); break;
        case 2: v = (uint16_t)((z->h << 8) | z->l); break;
        default: v = (uint16_t)((z->a << 8) | z->f); break;
        }
        push16(z, v);
        z->cyc += 11;
        return 0;
    }
    case 0xE3: { /* EX (SP),HL */
        uint16_t hl = (uint16_t)((z->h << 8) | z->l);
        uint16_t t = rd16(z, z->sp);
        wr16(z, z->sp, hl);
        z->h = (uint8_t)(t >> 8);
        z->l = (uint8_t)t;
        z->cyc += 19;
        return 0;
    }
    case 0xEB: { /* EX DE,HL */
        uint8_t t = z->d; z->d = z->h; z->h = t;
        t = z->e; z->e = z->l; z->l = t;
        z->cyc += 4;
        return 0;
    }
    case 0xF9: z->sp = (uint16_t)((z->h << 8) | z->l); z->cyc += 6; return 0;
    case 0x08: { /* EX AF,AF' */
        uint16_t af = (uint16_t)((z->a << 8) | z->f);
        z->af2 = (uint16_t)(((z->af2 >> 8) << 8) | (z->af2 & 0xFF));
        uint16_t t = z->af2;
        z->af2 = af;
        z->a = (uint8_t)(t >> 8);
        z->f = (uint8_t)t;
        z->cyc += 4;
        return 0;
    }
    case 0xD9: { /* EXX */
        uint16_t t;
        t = z->bc2; z->bc2 = (uint16_t)((z->b << 8) | z->c); z->b = (uint8_t)(t >> 8); z->c = (uint8_t)t;
        t = z->de2; z->de2 = (uint16_t)((z->d << 8) | z->e); z->d = (uint8_t)(t >> 8); z->e = (uint8_t)t;
        t = z->hl2; z->hl2 = (uint16_t)((z->h << 8) | z->l); z->h = (uint8_t)(t >> 8); z->l = (uint8_t)t;
        z->cyc += 4;
        return 0;
    }
    case 0xC6: case 0xCE: case 0xD6: case 0xDE:
    case 0xE6: case 0xEE: case 0xF6: case 0xFE: { /* ALU A,n */
        uint8_t v = fetch(z);
        int kind = (op >> 3) & 7;
        static const int map[8] = { A_ADD, A_ADC, A_SUB, A_SBC, A_AND, A_XOR, A_OR, A_CP };
        alu8(z, map[kind], v);
        z->cyc += 7;
        return 0;
    }
    default: break;
    }

    /* LD r,r' / LD r,(HL) / LD (HL),r (0x40..0x7F) and the ALU block
     * (0x80..0xBF), with DD/FD turning H/L into IXH/IXL and (HL) into (IX+d). */
    if (op >= 0x40 && op <= 0x7F) {
        int dst = (op >> 3) & 7, src = op & 7;
        if (src == 6 || dst == 6) {
            uint16_t addr;
            if (pf) {
                int8_t d = (int8_t)fetch(z);
                addr = (uint16_t)(((pf == 1) ? z->ix : z->iy) + d);
                z->cyc += 15;
            } else {
                addr = (uint16_t)((z->h << 8) | z->l);
                z->cyc += 7;
            }
            if (dst == 6 && src == 6) { bad("LD (HL),(HL) at pc=0x%04X", z->pc, 0); return -1; }
            /* With DD/FD, H and L next to (IX+d)/(IY+d) stay H and L: only
             * the displacement form changes, never the register. */
            if (dst == 6) wr(z, addr, get8(z, src, 0));
            else set8(z, dst, 0, rd(z, addr));
            return 0;
        }
        set8(z, dst, pf, get8(z, src, pf));
        z->cyc += 4;
        return 0;
    }
    if (op >= 0x80 && op <= 0xBF) {
        int kind = (op >> 3) & 7;
        int src = op & 7;
        static const int map[8] = { A_ADD, A_ADC, A_SUB, A_SBC, A_AND, A_XOR, A_OR, A_CP };
        uint8_t v;
        if (src == 6) {
            uint16_t addr;
            if (pf) {
                int8_t d = (int8_t)fetch(z);
                addr = (uint16_t)(((pf == 1) ? z->ix : z->iy) + d);
                z->cyc += 15;
            } else {
                addr = (uint16_t)((z->h << 8) | z->l);
                z->cyc += 3;
            }
            v = rd(z, addr);
        } else {
            v = get8(z, src, pf);
        }
        alu8(z, map[kind], v);
        z->cyc += 4;
        return 0;
    }
    if (op >= 0x04 && op <= 0x3D && ((op & 7) == 4 || (op & 7) == 5)) {
        int idx = (op >> 3) & 7;
        if (idx == 6) {
            uint16_t addr;
            if (pf) {
                int8_t d = (int8_t)fetch(z);
                addr = (uint16_t)(((pf == 1) ? z->ix : z->iy) + d);
                z->cyc += 19;
            } else {
                addr = (uint16_t)((z->h << 8) | z->l);
                z->cyc += 7;
            }
            uint8_t v = rd(z, addr);
            if ((op & 0x01) == 0) alu_inc(z, &v); else alu_dec(z, &v);
            wr(z, addr, v);
            return 0;
        }
        {
            uint8_t *p = reg8(z, idx);
            if (pf && (idx == 4 || idx == 5)) {
                uint8_t v = get8(z, idx, pf);
                if ((op & 0x01) == 0) alu_inc(z, &v); else alu_dec(z, &v);
                set8(z, idx, pf, v);
            } else if ((op & 0x01) == 0) {
                alu_inc(z, p);
            } else {
                alu_dec(z, p);
            }
        }
        z->cyc += 4;
        return 0;
    }
    if (op >= 0x06 && op <= 0x3E && (op & 7) == 6) { /* LD r,n */
        int idx = (op >> 3) & 7;
        uint8_t v = fetch(z);
        if (idx == 6) {
            uint16_t addr = (uint16_t)((z->h << 8) | z->l);
            wr(z, addr, v);
            z->cyc += 10;
        } else {
            set8(z, idx, pf, v);
            z->cyc += 7;
        }
        return 0;
    }

    if (op == 0xCB) {
        uint8_t cb = fetch(z);
        int grp = cb >> 6, bit = (cb >> 3) & 7, idx = cb & 7;
        uint16_t addr = 0;
        uint8_t v;
        int ismem = (idx == 6);
        if (ismem) {
            if (pf) {
                int8_t d = (int8_t)fetch(z);
                addr = (uint16_t)(((pf == 1) ? z->ix : z->iy) + d);
                z->cyc += 12;
            } else {
                addr = (uint16_t)((z->h << 8) | z->l);
            }
            v = rd(z, addr);
        } else {
            v = get8(z, idx, pf);
        }
        if (grp == 0) {
            rot(z, &v, bit);
            z->cyc += 8 + (ismem ? 3 : 0);
        } else if (grp == 1) {
            /* BIT b,r: Z = !bit, H = 1, N = 0, PV = Z, S = bit if b == 7,
             * C is preserved and the undocumented X/Y flags are copies of
             * bits 3 and 5 of the operand. */
            int set = (v >> bit) & 1;
            z->f = (uint8_t)((z->f & F_C) | F_H | (set ? 0 : (F_Z | F_P)) |
                             ((bit == 7 && set) ? F_S : 0) | (v & (F_X | F_Y)));
            z->cyc += 8 + (ismem ? 4 : 0);
        } else {
            if (grp == 2) v = (uint8_t)(v & ~(1u << bit));
            else v = (uint8_t)(v | (1u << bit));
            z->cyc += 8 + (ismem ? 7 : 0);
        }
        if (ismem) wr(z, addr, v);
        else set8(z, idx, pf, v);
        return 0;
    }

    if (op == 0xED) {
        uint8_t ed = fetch(z);
        if (ed == 0xB0 || ed == 0xB8 || ed == 0xA8 || ed == 0xA0) { /* LDIR/LDDR/LDD/LDI */
            int step = (ed == 0xB0 || ed == 0xA0) ? 1 : -1;
            int rep = (ed == 0xB0 || ed == 0xB8);
            for (;;) {
                uint16_t hl = (uint16_t)((z->h << 8) | z->l);
                uint16_t de = (uint16_t)((z->d << 8) | z->e);
                uint16_t bc = (uint16_t)((z->b << 8) | z->c);
                uint8_t v = rd(z, hl);
                wr(z, de, v);
                hl = (uint16_t)(hl + step);
                de = (uint16_t)(de + step);
                bc = (uint16_t)(bc - 1);
                z->h = (uint8_t)(hl >> 8); z->l = (uint8_t)hl;
                z->d = (uint8_t)(de >> 8); z->e = (uint8_t)de;
                z->b = (uint8_t)(bc >> 8); z->c = (uint8_t)bc;
                z->f = (uint8_t)(z->f & ~(F_H | F_P | F_N));
                z->cyc += 21;
                if (!rep) break;
                if (bc == 0) { z->cyc -= 5; break; } /* last pass is 16 T */
            }
            return 0;
        }
        if (ed == 0x42 || ed == 0x52 || ed == 0x62 || ed == 0x72) { /* SBC HL,rr */
            sbc16(z, rr_pair(z, (ed >> 4) & 3));
            z->cyc += 15;
            return 0;
        }
        if (ed == 0x4A || ed == 0x5A || ed == 0x6A || ed == 0x7A) { /* ADC HL,rr */
            adc16(z, rr_pair(z, (ed >> 4) & 3));
            z->cyc += 15;
            return 0;
        }
        if (ed == 0x44) { /* NEG */
            uint8_t a = z->a;
            uint8_t r = (uint8_t)(0 - a);
            z->f = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | ((a & 15) ? F_H : 0) |
                             ((a == 0x80) ? F_P : 0) | F_N | (a != 0 ? F_C : 0) |
                             (r & (F_X | F_Y)));
            z->a = r;
            z->cyc += 8;
            return 0;
        }
        if (ed == 0x47) { z->a = (uint8_t)(z->a); z->cyc += 9; return 0; }
        bad("unsupported ED opcode ED %02X at pc=0x%04X", ed, z->pc);
        return -1;
    }

    bad("unsupported opcode 0x%02X (pf=%d) at pc=0x%04X", op, pf, z->pc);
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Map setup and execution driver                                            */
/* ------------------------------------------------------------------------- */

/* Preload bytes into the interpreter's memory before a run (used by the
 * API-guard cases, which do not go through the normal buffer setup). */
static const uint8_t *g_preload;
static uint16_t g_preload_addr;
static int g_preload_len;

static void map_region(z80 *z, uint32_t lo, uint32_t len, uint8_t perm) {
    for (uint32_t i = 0; i < len && lo + i < 65536u; i++) z->map[lo + i] |= perm;
}

typedef struct {
    int size;      /* HL on return (or -1 folded) */
    int cf;        /* carry flag on return */
    int de_ok;     /* DE == out + size */
    uint64_t cyc;
    uint16_t iy;   /* IY on return */
    uint16_t sp_min;
    uint16_t af2, bc2, de2, hl2; /* shadow registers on return */
} runres;

/* Stack budgets, measured from STACK_TOP: the 2-byte sentinel plus the
 * decoder's own peak (14 B for tiny: a 6-byte frame and four return addresses
 * from tnewm -> tlen3 -> telias0 -> tchkin, since tbit reaches trefill with a
 * `jr` and pushes nothing; 10 B for ultra_tiny: its 2-byte frame and ucopy's
 * pushes). */
#define TINY_STACK_BUDGET  16
#define UTINY_STACK_BUDGET 12

/* Seed every register the decoders must not depend on or clobber. */
static int g_dirty;

/* Map a region: bit0 readable, bit1 writable. */
typedef struct {
    uint32_t lo, len;
    uint8_t perm;
} region;

/* Optional single-step trace for debugging (Z80_TRACE / Z80_TRACE_ARG and
 * Z80_TRACE_MAX, the number of instructions printed, default 130). */
static void trace_steps(z80 *z, int tmax) {
    while (z->pc != SENTINEL && z->steps < (unsigned)tmax) {
        printf("  pc=%04X op=%02X %02X A=%02X HL=%04X BC=%04X DE=%04X IX=%04X IY=%04X SP=%04X F=%02X\n",
               z->pc, z->mem[z->pc], z->mem[(uint16_t)(z->pc + 1)], z->a,
               (unsigned)((z->h << 8) | z->l), (unsigned)((z->b << 8) | z->c),
               (unsigned)((z->d << 8) | z->e), z->ix, z->iy, z->sp, z->f);
        if (z80_step(z) != 0) break;
        z->steps++;
    }
}

/* Run the decoder with explicit registers and an explicit access map. */
static int run_args(const uint8_t *code, size_t code_sz, const region *rgs, int nr,
                    uint16_t a_hl, uint16_t a_bc, uint16_t a_de, uint16_t a_ix,
                    uint16_t *hl_out, int *cf_out) {
    static z80 z;
    memset(&z, 0, sizeof(z));
    g_bad = 0;
    g_badmsg[0] = 0;
    if (code_sz > CODE_MAX) {
        bad("decoder binary too large: %u bytes", (unsigned)code_sz, 0);
        return -1;
    }
    memcpy(z.mem, code, code_sz);
    if (g_preload && g_preload_len > 0)
        memcpy(z.mem + g_preload_addr, g_preload, (size_t)g_preload_len);
    for (int i = 0; i < nr; i++) map_region(&z, rgs[i].lo, rgs[i].len, rgs[i].perm);
    map_region(&z, CODE_ADDR, (uint32_t)code_sz, 1);
    map_region(&z, STACK_TOP - 0x600u, 0x600u, 3);
    z.sp = STACK_TOP;
    push16(&z, SENTINEL);
    z.h = (uint8_t)(a_hl >> 8);
    z.l = (uint8_t)a_hl;
    z.b = (uint8_t)(a_bc >> 8);
    z.c = (uint8_t)a_bc;
    z.d = (uint8_t)(a_de >> 8);
    z.e = (uint8_t)a_de;
    z.ix = a_ix;
    z.steps = 0;
    if (getenv("Z80_TRACE_ARG"))
        trace_steps(&z, getenv("Z80_TRACE_MAX") ? atoi(getenv("Z80_TRACE_MAX")) : 130);
    while (z.pc != SENTINEL) {
        if (++z.steps > 20000000u) {
            bad("step limit exceeded (pc=0x%04X)", z.pc, 0);
            return -1;
        }
        if (z80_step(&z) != 0) return -1;
        if (g_bad) {
            if (getenv("Z80_TRACE_ARG")) printf("  bad: %s\n", g_badmsg);
            return -1;
        }
    }
    if (hl_out) *hl_out = (uint16_t)((z.h << 8) | z.l);
    if (cf_out) *cf_out = (z.f & F_C) ? 1 : 0;
    if (z.sp != STACK_TOP) {
        bad("stack not restored: sp=0x%04X", z.sp, 0);
        return -1;
    }
    return 0;
}

static int run_once(const uint8_t *code, size_t code_sz, const uint8_t *in, int in_sz,
                    int out_max, uint8_t *out, runres *res) {
    static z80 z2;
    region rgs[2];
    int nr = 0;
    memset(&z2, 0, sizeof(z2));
    g_bad = 0;
    g_badmsg[0] = 0;
    if (code_sz > CODE_MAX) {
        bad("decoder binary too large: %u bytes", (unsigned)code_sz, 0);
        return -1;
    }
    map_region(&z2, CODE_ADDR, (uint32_t)code_sz, 1);
    if (out_max > 0) rgs[nr].lo = OUT_ADDR, rgs[nr].len = (uint32_t)out_max, rgs[nr].perm = 3, nr++;
    if (in_sz > 0) rgs[nr].lo = IN_ADDR, rgs[nr].len = (uint32_t)in_sz, rgs[nr].perm = 1, nr++;
    memcpy(z2.mem + CODE_ADDR, code, code_sz);
    if (in_sz > 0) memcpy(z2.mem + IN_ADDR, in, (size_t)in_sz);
    if (out_max > 0) memcpy(z2.mem + OUT_ADDR, out, (size_t)out_max);

    for (int i = 0; i < nr; i++) map_region(&z2, rgs[i].lo, rgs[i].len, rgs[i].perm);
    map_region(&z2, STACK_TOP - 0x600u, 0x600u, 3);
    z2.sp = STACK_TOP;
    push16(&z2, SENTINEL);
    z2.h = (uint8_t)(IN_ADDR >> 8);
    z2.l = (uint8_t)IN_ADDR;
    z2.d = (uint8_t)(OUT_ADDR >> 8);
    z2.e = (uint8_t)OUT_ADDR;
    z2.b = (uint8_t)((unsigned)in_sz >> 8);
    z2.c = (uint8_t)(unsigned)in_sz;
    z2.ix = (uint16_t)out_max;
    if (g_dirty) {
        /* Nothing in the contract may depend on entry A/F/IY, and the
         * shadow registers must come back untouched. */
        z2.a = 0xA5;
        z2.f = 0x5A;
        z2.iy = 0xA5A5;
        z2.af2 = 0x5A5A;
        z2.bc2 = 0xA55A;
        z2.de2 = 0x5AA5;
        z2.hl2 = 0xA5A5;
    }
    z2.sp_min = z2.sp;

    z2.steps = 0;
    if (getenv("Z80_TRACE")) {
        printf("start: HL=%04X BC=%04X DE=%04X IX=%04X SP=%04X\n", (unsigned)((z2.h << 8) | z2.l),
               (unsigned)((z2.b << 8) | z2.c), (unsigned)((z2.d << 8) | z2.e), z2.ix, z2.sp);
        trace_steps(&z2, getenv("Z80_TRACE_MAX") ? atoi(getenv("Z80_TRACE_MAX")) : 130);
    }
    while (z2.pc != SENTINEL) {
        if (++z2.steps > 20000000u) {
            bad("step limit exceeded (pc=0x%04X)", z2.pc, 0);
            return -1;
        }
        if (z80_step(&z2) != 0) return -1;
        if (z2.sp < z2.sp_min) z2.sp_min = z2.sp;
        if (g_bad) {
            if (getenv("Z80_DUMP")) {
                printf("  stream(%d):", in_sz);
                for (int i = 0; i < in_sz && i < 512; i++) printf(" %02X", in[i]);
                printf("\n  out_max=%d\n", out_max);
            }
            return -1;
        }
    }

    res->cf = (z2.f & F_C) ? 1 : 0;
    res->size = (int)(((uint16_t)z2.h << 8) | z2.l);
    res->cyc = z2.cyc;
    res->iy = z2.iy;
    res->sp_min = z2.sp_min;
    res->af2 = z2.af2;
    res->bc2 = z2.bc2;
    res->de2 = z2.de2;
    res->hl2 = z2.hl2;
    {
        uint16_t de = (uint16_t)((z2.d << 8) | z2.e);
        res->de_ok = (res->cf || res->size <= 0) ? 1
                                                 : (de == (uint16_t)(OUT_ADDR + res->size));
    }
    if (z2.sp != STACK_TOP) {
        bad("stack not restored: sp=0x%04X", z2.sp, 0);
        return -1;
    }
    if (out_max > 0) memcpy(out, z2.mem + OUT_ADDR, (size_t)out_max);
    return 0;
}

static int fails = 0;
static unsigned long checks = 0;   /* interpreter self-test assertions */
static unsigned long streams = 0;  /* decoder-vs-oracle stream comparisons */

static void report_fail(const char *tag, const char *what, int a, int b) {
    printf("FAIL %-28s %s (a=%d b=%d)\n", tag, what, a, b);
    fails++;
}

/* ------------------------------------------------------------------------- */
/* Interpreter self-test                                                     */
/* ------------------------------------------------------------------------- */

static const uint8_t ST_PROG[] = {
    0x21, 0x00, 0x00, /* 0: ld hl,fval*0x0101 (patched: seeds A and F) */
    0xE5,             /* 3: push hl */
    0xF1,             /* 4: pop af      -> A = F = fval */
    0x3E, 0x00,       /* 5: ld a,a      (patched) */
    0x06, 0x00,       /* 7: ld b,b      (patched) */
    0x00,             /* 9: alu op      (patched) */
    0xC9              /* 10: ret */
};

static void st_alu(int kind, int opcode, int a, int b, int cin) {
    static z80 z;
    memset(&z, 0, sizeof(z));
    g_bad = 0;
    map_region(&z, 0, sizeof(ST_PROG), 1);
    map_region(&z, STACK_TOP - 0x100u, 0x100u, 3);
    memcpy(z.mem, ST_PROG, sizeof(ST_PROG));
    uint8_t fval = (uint8_t)(cin ? 0xFF : 0xFE); /* C = cin in the seeded F */
    z.mem[1] = fval;
    z.mem[2] = fval;
    z.mem[6] = (uint8_t)a;
    z.mem[8] = (uint8_t)b;
    z.mem[9] = (uint8_t)opcode;
    z.sp = STACK_TOP;
    push16(&z, SENTINEL);
    z.pc = 0;
    while (z.pc != SENTINEL) {
        if (z80_step(&z) != 0 || g_bad) {
            printf("FAIL selftest harness: %s\n", g_badmsg);
            fails++;
            return;
        }
        if (z.steps++ > 100) break;
    }
    /* reference model */
    uint8_t ra = (uint8_t)a, rb = (uint8_t)b, rr;
    uint8_t rf = 0;
    int c;
    switch (kind) {
    case A_ADD:
        rr = (uint8_t)(ra + rb); c = ((int)ra + rb) > 0xFF;
        rf = (uint8_t)((c ? F_C : 0) | (rr & F_S) | (rr == 0 ? F_Z : 0) |
                       ((((ra & 15) + (rb & 15)) > 15) ? F_H : 0) |
                       ((~(ra ^ rb) & (ra ^ rr) & 0x80) ? F_P : 0) | (rr & (F_X | F_Y)));
        break;
    case A_ADC:
        rr = (uint8_t)(ra + rb + cin); c = ((int)ra + rb + cin) > 0xFF;
        rf = (uint8_t)((c ? F_C : 0) | (rr & F_S) | (rr == 0 ? F_Z : 0) |
                       ((((ra & 15) + (rb & 15) + cin) > 15) ? F_H : 0) |
                       ((~(ra ^ rb) & (ra ^ rr) & 0x80) ? F_P : 0) | (rr & (F_X | F_Y)));
        break;
    case A_SUB:
    case A_CP:
        rr = (uint8_t)(ra - rb); c = ra < rb;
        rf = (uint8_t)((c ? F_C : 0) | F_N | (rr & F_S) | (rr == 0 ? F_Z : 0) |
                       (((ra & 15) < (rb & 15)) ? F_H : 0) |
                       (((ra ^ rb) & (ra ^ rr) & 0x80) ? F_P : 0) |
                       ((kind == A_CP ? rb : rr) & (F_X | F_Y)));
        break;
    case A_SBC:
        rr = (uint8_t)(ra - rb - cin); c = ((int)ra - rb - cin) < 0;
        rf = (uint8_t)((c ? F_C : 0) | F_N | (rr & F_S) | (rr == 0 ? F_Z : 0) |
                       ((((int)(ra & 15) - (rb & 15) - cin) < 0) ? F_H : 0) |
                       (((ra ^ rb) & (ra ^ rr) & 0x80) ? F_P : 0) | (rr & (F_X | F_Y)));
        break;
    case A_AND:
        rr = (uint8_t)(ra & rb);
        rf = (uint8_t)((rr & F_S) | (rr == 0 ? F_Z : 0) | F_H |
                       (parity_even(rr) ? F_P : 0) | (rr & (F_X | F_Y)));
        break;
    case A_XOR:
        rr = (uint8_t)(ra ^ rb);
        rf = (uint8_t)((rr & F_S) | (rr == 0 ? F_Z : 0) | (parity_even(rr) ? F_P : 0) |
                       (rr & (F_X | F_Y)));
        break;
    default: /* A_OR */
        rr = (uint8_t)(ra | rb);
        rf = (uint8_t)((rr & F_S) | (rr == 0 ? F_Z : 0) | (parity_even(rr) ? F_P : 0) |
                       (rr & (F_X | F_Y)));
        break;
    }
    checks++;
    if (kind != A_CP && z.a != rr) {
        printf("FAIL selftest ALU %d a=%d b=%d cin=%d: A=%d want %d\n", kind, a, b, cin, z.a,
               rr);
        fails++;
    } else if (z.f != rf) {
        printf("FAIL selftest ALU %d a=%d b=%d cin=%d: F=%02X want %02X (A=%d want %d)\n", kind,
               a, b, cin, z.f, rf, z.a, rr);
        fails++;
    }
}

static void st_rot(int opcode, int a, int cin) {
    static z80 z;
    memset(&z, 0, sizeof(z));
    g_bad = 0;
    map_region(&z, 0, sizeof(ST_PROG), 1);
    map_region(&z, STACK_TOP - 0x100u, 0x100u, 3);
    memcpy(z.mem, ST_PROG, sizeof(ST_PROG));
    uint8_t fval = (uint8_t)(cin ? 0xFF : 0xFE); /* C = cin in the seeded F */
    uint8_t f = fval, r, c;
    z.mem[1] = fval;
    z.mem[2] = fval;
    z.mem[6] = (uint8_t)a;
    z.mem[9] = (uint8_t)opcode;
    z.sp = STACK_TOP;
    push16(&z, SENTINEL);
    z.pc = 0;
    while (z.pc != SENTINEL) {
        if (z80_step(&z) != 0 || g_bad) {
            printf("FAIL selftest ROT harness: %s\n", g_badmsg);
            fails++;
            return;
        }
    }
    if (opcode == 0x07) { c = (uint8_t)(a >> 7); r = (uint8_t)((a << 1) | c); }
    else if (opcode == 0x0F) { c = (uint8_t)(a & 1); r = (uint8_t)((a >> 1) | (c << 7)); }
    else if (opcode == 0x17) { c = (uint8_t)(a >> 7); r = (uint8_t)((a << 1) | (f & 1)); }
    else { c = (uint8_t)(a & 1); r = (uint8_t)((a >> 1) | ((f & 1) << 7)); }
    f = (uint8_t)((f & ~(F_C | F_H | F_N)) | (c ? F_C : 0));
    checks++;
    if (z.a != r || z.f != f) {
        printf("FAIL selftest ROT op=%02X a=%d cin=%d: A=%d want %d, F=%02X want %02X\n",
               opcode, a, cin, z.a, r, z.f, f);
        fails++;
    }
}

static void st_pushpop(void) {
    static const uint8_t P[] = {
        0x21, 0xB1, 0xE0, /* ld hl,0xE0B1 */
        0xE5,             /* push hl */
        0xF1,             /* pop af      -> A = 0xE0, F = 0xB1 */
        0xF5,             /* push af */
        0xE1,             /* pop hl      -> HL = 0xE0B1, A and F unchanged */
        0xC9
    };
    static z80 z;
    memset(&z, 0, sizeof(z));
    g_bad = 0;
    map_region(&z, 0, sizeof(P), 1);
    map_region(&z, STACK_TOP - 0x100u, 0x100u, 3);
    memcpy(z.mem, P, sizeof(P));
    z.sp = STACK_TOP;
    push16(&z, SENTINEL);
    z.pc = 0;
    while (z.pc != SENTINEL) {
        if (z80_step(&z) != 0 || g_bad) {
            printf("FAIL selftest PUSH/POP harness: %s\n", g_badmsg);
            fails++;
            return;
        }
    }
    checks++;
    if ((z.h << 8 | z.l) != 0xE0B1 || z.a != 0xE0 || z.f != 0xB1) {
        printf("FAIL selftest PUSH/POP: HL=%04X A=%02X F=%02X want E0B1 E0 B1\n",
               (unsigned)((z.h << 8) | z.l), z.a, z.f);
        fails++;
    }
}

static void st_incdec(void) {
    /* inc r / dec r for r = B,C,D,E,H,L,(HL),A: the operand is bits 5..3,
     * bit 0 clear = inc, set = dec, r == 6 means (HL). */
    static const uint8_t PROG[] = {
        0x21, 0x00, 0x30, /* ld hl,0x3000 */
        0x36, 0x05,       /* ld (hl),5 */
        0x00,             /* inc/dec, patched */
        0xC9
    };
    for (int r = 0; r < 8; r++) {
        for (int dec = 0; dec < 2; dec++) {
            static z80 z;
            uint8_t prog[sizeof(PROG)];
            uint8_t init[8] = { 5, 5, 5, 5, 0x30, 0x00, 5, 5 };
            memcpy(prog, PROG, sizeof(PROG));
            prog[5] = (uint8_t)((r << 3) | (dec ? 5 : 4));
            memset(&z, 0, sizeof(z));
            g_bad = 0;
            map_region(&z, 0, sizeof(prog), 1);
            map_region(&z, 0x3000, 0x10, 3);
            map_region(&z, STACK_TOP - 0x100u, 0x100u, 3);
            memcpy(z.mem, prog, sizeof(prog));
            z.mem[0x3000] = 5;
            z.b = 5; z.c = 5; z.d = 5; z.e = 5; z.h = 0x30; z.l = 0x00; z.a = 5;
            z.sp = STACK_TOP;
            push16(&z, SENTINEL);
            z.pc = 0;
            while (z.pc != SENTINEL) {
                if (z80_step(&z) != 0 || g_bad) {
                    printf("FAIL selftest INC/DEC harness (r=%d dec=%d op=%02X): %s\n", r, dec,
                           prog[5], g_badmsg);
                    fails++;
                    return;
                }
            }
            checks++;
            {
                uint8_t got;
                if (r == 6) got = z.mem[0x3000];
                else if (r == 0) got = z.b;
                else if (r == 1) got = z.c;
                else if (r == 2) got = z.d;
                else if (r == 3) got = z.e;
                else if (r == 4) got = z.h;
                else if (r == 5) got = z.l;
                else got = z.a;
                uint8_t want = (uint8_t)(dec ? init[r] - 1u : init[r] + 1u);
                if (got != want) {
                    printf("FAIL selftest %s r=%d: %d want %d\n", dec ? "DEC" : "INC", r, got,
                           want);
                    fails++;
                }
            }
        }
    }
}


/* --- self-tests for everything the decoders actually use ---------------- */
/*
 * The decoders lean on CBD (BIT 3,C), LDIR, ADD/SBC/ADC HL and the 16-bit
 * carry chain, NEG, SCF/CCF and the CB rotations.  None of that is exercised
 * by the ALU table above, so each group below runs the real opcode on the
 * interpreter and compares against a separate reference model written from
 * the Z80 flag rules.
 */

/* Run a short program on a fresh machine: code at 0, a 2 KiB data page at
 * 0x2000 (pre-filled with `data` when it is not NULL) and a stack page. */
static void st_exec_data(const uint8_t *prog, size_t len, const uint8_t *data, z80 *z) {
    memset(z, 0, sizeof(*z));
    g_bad = 0;
    map_region(z, 0, (uint32_t)len, 1);
    map_region(z, 0x2000u, 0x0800u, 3);
    map_region(z, STACK_TOP - 0x200u, 0x200u, 3);
    memcpy(z->mem, prog, len);
    if (data) memcpy(z->mem + 0x2000, data, 0x0800);
    z->sp = STACK_TOP;
    push16(z, SENTINEL);
    z->pc = 0;
    while (z->pc != SENTINEL) {
        if (z80_step(z) != 0 || g_bad) {
            printf("FAIL selftest program: %s\n", g_badmsg);
            fails++;
            return;
        }
        if (z->steps++ > 200000u) {
            printf("FAIL selftest step limit\n");
            fails++;
            return;
        }
    }
}

static void st_exec(const uint8_t *prog, size_t len, z80 *z) {
    st_exec_data(prog, len, NULL, z);
}

/* ld hl,seed*0x0101 / push hl / pop af / ld a,a / op0 op1 / ret */
static void st_seed_prog(uint8_t p[10], uint8_t seed, uint8_t a, uint8_t op0, uint8_t op1) {
    static const uint8_t P[] = { 0x21, 0, 0, 0xE5, 0xF1, 0x3E, 0, 0, 0, 0xC9 };
    memcpy(p, P, sizeof(P));
    p[1] = seed;
    p[2] = seed;
    p[6] = a;
    p[7] = op0;
    p[8] = op1;
}

/* BIT b,r: Z = !bit, H = 1, N = 0, S = bit when b == 7, C preserved, X/Y from
 * the operand.  P/V is officially undefined, so it is not compared. */
static void st_bit(int b, int a, int cin) {
    static z80 z;
    uint8_t p[10];
    uint8_t f = (uint8_t)(cin ? 0xFF : 0xFE);
    st_seed_prog(p, f, (uint8_t)a, 0xCB, (uint8_t)(0x40 | (b << 3) | 7));
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    int set = (a >> b) & 1;
    uint8_t rf = (uint8_t)((f & F_C) | F_H | (set ? 0 : F_Z) |
                           ((b == 7 && set) ? F_S : 0) | (a & (F_X | F_Y)));
    checks++;
    if (z.a != (uint8_t)a || (uint8_t)(z.f & ~F_P) != (uint8_t)(rf & ~F_P)) {
        printf("FAIL selftest BIT %d,a=%02X cin=%d: A=%02X F=%02X want F=%02X\n", b, a, cin, z.a,
               z.f, rf);
        fails++;
    }
}

/* CB rotations/shifts on A: RLC RRC RL RR SLA SRA SLL SRL. */
static void st_cbrot(int kind, int a, int cin) {
    static z80 z;
    uint8_t p[10];
    uint8_t f = (uint8_t)(cin ? 0xFF : 0xFE);
    st_seed_prog(p, f, (uint8_t)a, 0xCB, (uint8_t)((kind << 3) | 7));
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    int v = a, r, c;
    switch (kind) {
    case 0: r = (v << 1) | (v >> 7); c = v >> 7; break;  /* RLC */
    case 1: r = (v >> 1) | (v << 7); c = v & 1; break;   /* RRC */
    case 2: r = (v << 1) | cin; c = v >> 7; break;       /* RL  */
    case 3: r = (v >> 1) | (cin << 7); c = v & 1; break; /* RR  */
    case 4: r = v << 1; c = v >> 7; break;               /* SLA */
    case 5: r = (v >> 1) | (v & 0x80); c = v & 1; break; /* SRA */
    case 6: r = (v << 1) | 1; c = v >> 7; break;         /* SLL */
    default: r = v >> 1; c = v & 1; break;               /* SRL */
    }
    r &= 0xFF;
    uint8_t rf = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | (c ? F_C : 0) |
                           (parity_even(r) ? F_P : 0) | (r & (F_X | F_Y)));
    checks++;
    if (z.a != (uint8_t)r || z.f != rf) {
        printf("FAIL selftest CB %d a=%02X cin=%d: A=%02X F=%02X want A=%02X F=%02X\n", kind, a,
               cin, z.a, z.f, (uint8_t)r, rf);
        fails++;
    }
}

/* LDIR: forward, overlap-safe copy; BC = 0, H = 0, N = 0, P/V = 0 and C
 * cleared (the interpreters of both decoders leave C alone, so a copy that
 * changed C would be caught here rather than by luck). */
static void st_ldir(int src, int dst, int n) {
    static z80 z;
    uint8_t p[] = { 0x21, 0, 0, 0x11, 0, 0, 0x01, 0, 0, 0xED, 0xB0, 0xC9 };
    uint8_t data[0x800], model[0x800];
    int saddr = 0x2000 + src, daddr = 0x2000 + dst;
    for (int i = 0; i < (int)sizeof(data); i++) data[i] = (uint8_t)(i * 37 + 11);
    p[1] = (uint8_t)saddr;
    p[2] = (uint8_t)(saddr >> 8);
    p[4] = (uint8_t)daddr;
    p[5] = (uint8_t)(daddr >> 8);
    p[7] = (uint8_t)n;
    p[8] = (uint8_t)(n >> 8);
    st_exec_data(p, sizeof(p), data, &z);
    if (fails) return;
    memcpy(model, data, sizeof(model));
    for (int i = 0; i < n; i++) model[dst + i] = model[src + i];
    checks++;
    if (memcmp(z.mem + 0x2000, model, sizeof(model)) != 0) {
        printf("FAIL selftest LDIR src=%d dst=%d n=%d: memory differs\n", src, dst, n);
        fails++;
        return;
    }
    if ((z.b | z.c) != 0 || (z.f & (F_H | F_N | F_P | F_C)) != 0) {
        printf("FAIL selftest LDIR src=%d dst=%d n=%d: BC=%02X%02X F=%02X\n", src, dst, n, z.b,
               z.c, z.f);
        fails++;
    }
}

/* ADD HL,rr: H from bit 11, C from bit 15, N = 0, S/Z/P/X/Y preserved. */
static void st_add16(int op, int hl, int v) {
    static z80 z;
    uint8_t p[] = { 0x21, 0, 0, 0xE5, 0xF1, 0x21, 0, 0, 0x01, 0, 0, 0, 0xC9 };
    uint8_t seed = 0xFE;
    p[1] = seed;
    p[2] = seed;
    p[6] = (uint8_t)hl;
    p[7] = (uint8_t)(hl >> 8);
    p[9] = (uint8_t)v;
    p[10] = (uint8_t)(v >> 8);
    p[11] = (uint8_t)op;
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    int r = hl + v;
    uint8_t rf = (uint8_t)((seed & ~(F_C | F_N | F_H)) | ((r >> 16) & 1 ? F_C : 0) |
                           ((((hl & 0x0FFF) + (v & 0x0FFF)) > 0x0FFF) ? F_H : 0));
    checks++;
    if (((z.h << 8) | z.l) != (r & 0xFFFF) || z.f != rf) {
        printf("FAIL selftest ADD16 op=%02X hl=%04X v=%04X: HL=%04X F=%02X want HL=%04X F=%02X\n",
               op, hl, v, (unsigned)((z.h << 8) | z.l), z.f, (unsigned)(r & 0xFFFF), rf);
        fails++;
    }
}

/* SBC HL,BC (ED 42) and ADC HL,BC (ED 4A). */
static void st_sbcadc16(int op, int hl, int v, int cin) {
    static z80 z;
    uint8_t p[] = { 0x21, 0, 0, 0xE5, 0xF1, 0x21, 0, 0, 0x01, 0, 0, 0xED, 0, 0xC9 };
    uint8_t seed = (uint8_t)(cin ? 0xFF : 0xFE);
    p[1] = seed;
    p[2] = seed;
    p[6] = (uint8_t)hl;
    p[7] = (uint8_t)(hl >> 8);
    p[9] = (uint8_t)v;
    p[10] = (uint8_t)(v >> 8);
    p[12] = (uint8_t)op;
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    uint8_t rf;
    int r;
    if (op == 0x42) { /* SBC HL,BC */
        r = hl - v - cin;
        int ovf = ((hl ^ v) & (hl ^ r) & 0x8000) != 0;
        rf = (uint8_t)((((r >> 8) & 0xFF) & F_S) | ((r & 0xFFFF) == 0 ? F_Z : 0) |
                       ((((hl & 0x0FFF) - (v & 0x0FFF) - cin) < 0) ? F_H : 0) |
                       (ovf ? F_P : 0) | F_N | (r < 0 ? F_C : 0) |
                       (uint8_t)((r >> 8) & (F_X | F_Y)));
    } else { /* ADC HL,BC */
        r = hl + v + cin;
        int ovf = (~(hl ^ v) & (hl ^ r) & 0x8000) != 0;
        rf = (uint8_t)((((r >> 8) & 0xFF) & F_S) | ((r & 0xFFFF) == 0 ? F_Z : 0) |
                       ((((hl & 0x0FFF) + (v & 0x0FFF) + cin) > 0x0FFF) ? F_H : 0) |
                       (ovf ? F_P : 0) | ((r >> 16) & F_C) |
                       (uint8_t)((r >> 8) & (F_X | F_Y)));
    }
    checks++;
    if (((z.h << 8) | z.l) != (r & 0xFFFF) || z.f != rf) {
        printf("FAIL selftest %s hl=%04X v=%04X cin=%d: HL=%04X F=%02X want HL=%04X F=%02X\n",
               op == 0x42 ? "SBC16" : "ADC16", hl, v, cin, (unsigned)((z.h << 8) | z.l), z.f,
               (unsigned)(r & 0xFFFF), rf);
        fails++;
    }
}

/* NEG: A = -A, H on the borrow from bit 4, P/V only for 0x80. */
static void st_neg(int a) {
    static z80 z;
    uint8_t p[] = { 0x3E, 0, 0xED, 0x44, 0xC9 };
    p[1] = (uint8_t)a;
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    uint8_t r = (uint8_t)(0 - a);
    uint8_t rf = (uint8_t)((r & F_S) | (r == 0 ? F_Z : 0) | ((a & 15) ? F_H : 0) |
                           (a == 0x80 ? F_P : 0) | F_N | (a != 0 ? F_C : 0) |
                           (r & (F_X | F_Y)));
    checks++;
    if (z.a != r || z.f != rf) {
        printf("FAIL selftest NEG a=%02X: A=%02X F=%02X want A=%02X F=%02X\n", a, z.a, z.f, r, rf);
        fails++;
    }
}

/* SCF (0x37) and CCF (0x3F): A and the other flags must survive. */
static void st_scf_ccf(int op, int f) {
    static z80 z;
    uint8_t p[] = { 0x21, 0, 0, 0xE5, 0xF1, 0x3E, 0x12, 0, 0xC9 };
    p[1] = (uint8_t)f;
    p[2] = (uint8_t)f;
    p[7] = (uint8_t)op;
    st_exec(p, sizeof(p), &z);
    if (fails) return;
    uint8_t rf;
    if (op == 0x37) {
        rf = (uint8_t)((f & ~(F_H | F_N)) | F_C);
    } else {
        rf = (uint8_t)((f & ~(F_H | F_N | F_C)) | ((f & F_C) ? F_H : 0) |
                       ((f & F_C) ? 0 : F_C));
    }
    checks++;
    if (z.f != rf || z.a != 0x12) {
        printf("FAIL selftest op=%02X F=%02X: F=%02X want %02X (A=%02X)\n", op, f, z.f, rf, z.a);
        fails++;
    }
}

/* EX DE,HL swaps the pairs and leaves every flag alone. */
static void st_exdehl(void) {
    static z80 z;
    static const uint8_t P[] = { 0x21, 0x34, 0x12, 0x11, 0xCD, 0xAB, 0xEB, 0xC9 };
    st_exec(P, sizeof(P), &z);
    if (fails) return;
    checks++;
    if (((z.h << 8) | z.l) != 0xABCD || ((z.d << 8) | z.e) != 0x1234 || z.f != 0) {
        printf("FAIL selftest EX DE,HL: DE=%04X HL=%04X F=%02X\n", (unsigned)((z.d << 8) | z.e),
               (unsigned)((z.h << 8) | z.l), z.f);
        fails++;
    }
}

static void selftest_interpreter(void) {
    /* 0xC6 add a,n / 0xCE adc a,n / 0xD6 sub n / 0xDE sbc a,n /
     * 0xE6 and n / 0xEE xor n / 0xF6 or n / 0xFE cp n, all with n = B via
     * the A-only forms: use the register forms 0x80..0xBF instead. */
    static const int opc[8] = { 0x80, 0x88, 0x90, 0x98, 0xA0, 0xA8, 0xB0, 0xB8 };
    for (int k = 0; k < 8; k++) {
        for (int a = 0; a < 256; a++) {
            for (int b = 0; b < 256; b++) {
                st_alu(k, opc[k], a, b, 0);
                if (fails) return;
            }
        }
    }
    for (int k = 0; k < 8; k++) {
        for (int a = 0; a < 256; a++) {
            for (int b = 0; b < 256; b += 3) {
                st_alu(k, opc[k], a, b, 1);
                if (fails) return;
            }
        }
    }
    {
        static const int ropc[4] = { 0x07, 0x0F, 0x17, 0x1F };
        for (int k = 0; k < 4; k++) {
            for (int a = 0; a < 256; a++) {
                st_rot(ropc[k], a, 0);
                st_rot(ropc[k], a, 1);
                if (fails) return;
            }
        }
    }
    st_pushpop();
    st_incdec();
    /* CBD: the length-3 test in both decoders is BIT 3,C */
    for (int b = 0; b < 8; b++)
        for (int a = 0; a < 256; a++) {
            st_bit(b, a, 0);
            st_bit(b, a, 1);
            if (fails) return;
        }
    /* CB rotations/shifts on A, carry in and out */
    for (int k = 0; k < 8; k++)
        for (int a = 0; a < 256; a++) {
            st_cbrot(k, a, 0);
            st_cbrot(k, a, 1);
            if (fails) return;
        }
    /* LDIR, including the overlapping forward copy a match does */
    st_ldir(0x000, 0x040, 9);  /* disjoint */
    st_ldir(0x000, 0x002, 9);  /* dst overlaps src: forward copy */
    st_ldir(0x010, 0x011, 1);
    st_ldir(0x030, 0x130, 0x40);
    if (fails) return;
    /* ADD/SBC/ADC HL,rr over the boundary values that matter */
    {
        static const int vals[] = { 0x0000, 0x0001, 0x00FF, 0x0100, 0x0FFF, 0x1000, 0x7FFF,
                                    0x8000, 0x8001, 0xFFFE, 0xFFFF };
        for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++)
            for (size_t j = 0; j < sizeof(vals) / sizeof(vals[0]); j++) {
                st_add16(0x09, vals[i], vals[j]);
                st_sbcadc16(0x42, vals[i], vals[j], 0);
                st_sbcadc16(0x42, vals[i], vals[j], 1);
                st_sbcadc16(0x4A, vals[i], vals[j], 0);
                st_sbcadc16(0x4A, vals[i], vals[j], 1);
                if (fails) return;
            }
    }
    for (int a = 0; a < 256; a++) st_neg(a);
    if (fails) return;
    for (int f = 0; f < 256; f++) {
        st_scf_ccf(0x37, f);
        st_scf_ccf(0x3F, f);
        if (fails) return;
    }
    st_exdehl();
    printf("interpreter self-test: %lu checks (ALU, CB, LDIR, 16-bit, NEG, SCF/CCF)\n", checks);
}

/* ------------------------------------------------------------------------- */
/* Differential decoder tests                                                */
/* ------------------------------------------------------------------------- */

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *b = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1);
    if (!b) { fclose(f); return NULL; }
    if (sz > 0 && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return NULL; }
    fclose(f);
    *n = (size_t)sz;
    return b;
}

static uint8_t g_utiny[CODE_MAX];
static size_t g_utiny_sz;
static uint8_t g_tiny[CODE_MAX];
static size_t g_tiny_sz;

/* Z80_ONLY="95 71 5c" restricts the run to one stream (debugging aid). */
static int only_filter(const uint8_t *raw, int len) {
    const char *want = getenv("Z80_ONLY");
    if (!want) return 1;
    for (int i = 0; i < len; i++) {
        unsigned v;
        while (*want == ' ') want++;
        if (sscanf(want, "%2x", &v) != 1 || v != raw[i]) return 0;
        want += 2;
    }
    return 1;
}

/* Run the checked decoder and compare with lz0dec_min. */
static void check_case(const char *tag, const uint8_t *raw, int raw_len, int out_max,
                       int run_ultra) {
    uint8_t ref[OUT_MAXZ];
    uint8_t out[OUT_MAXZ];
    runres r;
    if (!only_filter(raw, raw_len)) return;
    streams++;

    if (raw_len < 0 || raw_len > (int)(0xFF00u - IN_ADDR) || out_max < 0 ||
        out_max > (int)OUT_MAXZ) {
        report_fail(tag, "harness size limit", raw_len, out_max);
        return;
    }
    memset(ref, 0, sizeof(ref));
    memset(out, 0xA5, sizeof(out));
    int rm = lz0dec_min(raw, raw_len, ref, out_max);
    if (rm > out_max) rm = -2;

    if (run_once(g_tiny, g_tiny_sz, raw, raw_len, out_max, out, &r) != 0) {
        if (g_bad) printf("  (%s: %s)\n", tag, g_badmsg);
        if (getenv("Z80_DUMP")) {
            printf("  stream(%d):", raw_len);
            for (int i = 0; i < raw_len && i < 512; i++) printf(" %02X", raw[i]);
            printf("\n  out_max=%d\n", out_max);
        }
        report_fail(tag, "tiny execution error", raw_len, out_max);
        return;
    }
    int rt = r.cf ? -1 : r.size;
    if (r.cf && r.size != 0xFFFF) {
        report_fail(tag, "tiny error HL != 0xFFFF", r.size, 0);
        return;
    }
    if (rt != rm) {
        if (getenv("Z80_DUMP")) {
            printf("  stream(%d):", raw_len);
            for (int i = 0; i < raw_len && i < 512; i++) printf(" %02X", raw[i]);
            printf("\n  out_max=%d\n", out_max);
        }
        report_fail(tag, "tiny/min mismatch", rt, rm);
        return;
    }
    if (rt > 0 && memcmp(out, ref, (size_t)rt) != 0) {
        report_fail(tag, "tiny output differs", rt, 0);
        return;
    }
    if (!r.de_ok) {
        report_fail(tag, "tiny DE != out + size", r.size, 0);
        return;
    }
    /* On success the contract allows writes only in [0, size): the 0xA5
     * filler above size must still be there.  (On error the buffer contents
     * are unspecified, exactly as in lz0dec_min.) */
    if (rt > 0) {
        for (int i = rt; i < out_max; i++) {
            if (out[i] != 0xA5) {
                report_fail(tag, "tiny wrote past the decoded size", i, out[i]);
                return;
            }
        }
    }

    if (run_ultra && rm > 0) {
        runres u;
        uint8_t uout[OUT_MAXZ];
        memset(uout, 0x5A, sizeof(uout));
        /* The trusted decoder has no output bound: give it exactly the
         * space the stream needs, so any over-write is caught. */
        if (run_once(g_utiny, g_utiny_sz, raw, raw_len, rm, uout, &u) != 0) {
            if (g_bad) printf("  (%s: %s)\n", tag, g_badmsg);
            report_fail(tag, "ultra execution error", raw_len, rm);
            return;
        }
        if (u.cf || u.size != rm) {
            report_fail(tag, "ultra size mismatch", u.size, rm);
            return;
        }
        if (memcmp(uout, ref, (size_t)rm) != 0) {
            report_fail(tag, "ultra output differs", rm, 0);
            return;
        }
        if (!u.de_ok) {
            report_fail(tag, "ultra DE != out + size", u.size, 0);
            return;
        }
    }
}

/* --- golden vectors (identical to tests/test_rv32.c) --------------------- */

static const uint8_t V_ONEBYTE_RAW[] = { 0xc0, 'x' };
static const uint8_t V_EOF_LIT_RAW[] = { '0', 'a', 'b' };
static const uint8_t V_LIT_RAW[] = { 'i', 'h', 'e', 'l', 'p', 'o', ' ', 'w', 'o', 'r', 'l', 'd' };
static const uint8_t V_OVERLAP_RAW[] = { 0x9c, 'a' };
static const uint8_t V_MATCHLAST_RAW[] = { 0x95, 'q', 0x5c };
static const uint8_t V_MATCHNEW_RAW[] = { 'i', 'p', 'a', 't', 'e', 'e', 'r', 'n', '-',
                                          'X', 'Y', '.', 0xfe, 0xee, '!', 0x18, '!', '!' };
static const uint8_t V_MIXED_RAW[] = { 'O', 'a', 'b', 'c', 'd', 'e', 'f', 0xfa, 0x8f,
                                       'z', 0xff, 0xe3, 0xf2, 0xec };

typedef struct {
    const char *name;
    const uint8_t *raw;
    int raw_len;
    int expected_len;
} vec_t;

static const vec_t g_vecs[] = {
    { "onebyte", V_ONEBYTE_RAW, (int)sizeof(V_ONEBYTE_RAW), 1 },
    { "eof_after_lit", V_EOF_LIT_RAW, (int)sizeof(V_EOF_LIT_RAW), 2 },
    { "literals", V_LIT_RAW, (int)sizeof(V_LIT_RAW), 11 },
    { "overlap", V_OVERLAP_RAW, (int)sizeof(V_OVERLAP_RAW), 4 },
    { "matchlast", V_MATCHLAST_RAW, (int)sizeof(V_MATCHLAST_RAW), 64 },
    { "matchnew", V_MATCHNEW_RAW, (int)sizeof(V_MATCHNEW_RAW), 48 },
    { "mixed", V_MIXED_RAW, (int)sizeof(V_MIXED_RAW), 32 },
};

/* --- forged streams ------------------------------------------------------ */

typedef struct {
    uint8_t buf[8192];
    int len;
    int ctrl_pos;
    int ctrl_bits;
} bw_t;

static void bw_init(bw_t *w) {
    memset(w, 0, sizeof(*w));
    w->ctrl_pos = -1;
}
static void bw_bit(bw_t *w, int b) {
    if (w->ctrl_pos < 0 || w->ctrl_bits == 8) {
        if (w->len >= (int)sizeof(w->buf)) { printf("bw overflow\n"); exit(2); }
        w->ctrl_pos = w->len++;
        w->buf[w->ctrl_pos] = 0;
        w->ctrl_bits = 0;
    }
    if (b) w->buf[w->ctrl_pos] |= (uint8_t)(1u << (7 - w->ctrl_bits));
    w->ctrl_bits++;
}
static void bw_byte(bw_t *w, int v) {
    if (w->len >= (int)sizeof(w->buf)) { printf("bw overflow\n"); exit(2); }
    w->buf[w->len++] = (uint8_t)v;
}
static void bw_elias(bw_t *w, unsigned v, int inverted) {
    int k = 0;
    while ((v >> (k + 1)) != 0) k++;
    for (int i = k - 1; i >= 0; i--) {
        bw_bit(w, 0);
        bw_bit(w, ((v >> i) & 1) ^ (inverted ? 1 : 0));
    }
    bw_bit(w, 1);
}

static void check_forged(bw_t *w, int out_max) {
    check_case("forged", w->buf, w->len, out_max, 0);
}

static void forged_streams(void) {
    bw_t w;

    /* 1. Elias literal length that overflows 16 bits: 17 payload bits of 1
     *    grow the accumulator past 0xFFFF (the ARM/RISC-V decoders catch the
     *    32-bit equivalent). */
    bw_init(&w);
    for (int i = 0; i < 17; i++) { bw_bit(&w, 0); bw_bit(&w, 1); }
    bw_bit(&w, 1);
    check_forged(&w, 64);

    /* 2. Offset msb >= 0x100: MSB with 8 payload bits set (inverted), then the
     *    LSB byte.  (msb << 8) cannot fit in 16 bits, so this must fail even
     *    though the min decoder would also reject the huge offset. */
    bw_init(&w);
    bw_elias(&w, 1, 0);            /* literal run of 1 byte */
    bw_byte(&w, 'a');
    bw_bit(&w, 1);                 /* decision: enter new/EOF loop */
    bw_bit(&w, 1);                 /* MatchNew */
    bw_elias(&w, 0x101, 1);        /* inverted Elias, msb = 0x101 */
    bw_byte(&w, 0xFF);             /* lsb */
    check_forged(&w, 64);

    /* 3. elias + 8 wrap at 0x10000: length-3 long form with Elias = 0xFFF8
     *    (v + 8 = 0x10000). */
    bw_init(&w);
    bw_elias(&w, 2, 0);            /* literal run of 2 bytes */
    bw_byte(&w, 'a');
    bw_byte(&w, 'b');
    bw_bit(&w, 1);                 /* enter new/EOF loop */
    bw_bit(&w, 1);                 /* MatchNew */
    bw_elias(&w, 1, 1);            /* msb = 1 -> offset 1 (valid) */
    bw_byte(&w, 0xFF);
    bw_bit(&w, 1); bw_bit(&w, 1); bw_bit(&w, 1); /* length prefix 111 */
    bw_elias(&w, 0xFFF8, 0);       /* v = 0xFFF8 -> L = 0x10000 */
    check_forged(&w, 64);

    /* 4. Same length code but with a length that is merely larger than
     *    out_max: must be rejected, not clamped. */
    bw_init(&w);
    bw_elias(&w, 2, 0);
    bw_byte(&w, 'a');
    bw_byte(&w, 'b');
    bw_bit(&w, 1);
    bw_bit(&w, 1);
    bw_elias(&w, 1, 1);
    bw_byte(&w, 0xFF);
    bw_bit(&w, 0); bw_bit(&w, 0); bw_bit(&w, 0); /* length prefix 000 -> L = 2 */
    check_forged(&w, 3);           /* 2 bytes fit, but out_max 3 is fine: L = 2 */
    check_forged(&w, 1);           /* now it cannot fit */

    /* 5. Offset 0 cannot be encoded, but a forged msb=1 / lsb=0 stream yields
     *    offset 256 with out_pos 1: rejected as offset > out_pos. */
    bw_init(&w);
    bw_elias(&w, 1, 0);
    bw_byte(&w, 'a');
    bw_bit(&w, 1);
    bw_bit(&w, 1);
    bw_elias(&w, 1, 1);
    bw_byte(&w, 0x00);
    bw_bit(&w, 0); bw_bit(&w, 0); bw_bit(&w, 0);
    check_forged(&w, 64);

    /* 6. Truncated control byte: the stream ends in the middle of an Elias
     *    code (no payload, no stop bit). */
    for (int cut = 1; cut <= 8; cut++) {
        bw_init(&w);
        bw_elias(&w, 300, 0);
        w.len = cut;
        if (w.len > 0) check_forged(&w, 512);
    }
}

/* --- vectors, truncation, short buffers, bit flips ----------------------- */

static void bitflip_and_truncation(const uint8_t *raw, int raw_len, int expected_len) {
    for (int t = 1; t < raw_len; t++) check_case("trunc", raw, t, expected_len, 0);
    for (int cap = 1; cap < expected_len; cap++) {
        if (expected_len <= 64 || cap == 1 || cap == expected_len - 1 || cap == expected_len / 2)
            check_case("short", raw, raw_len, cap, 0);
    }
    uint8_t mut[512];
    if (raw_len <= (int)sizeof(mut)) {
        uint32_t rng = 0x12345678u;
        for (int f = 0; f < 40; f++) {
            memcpy(mut, raw, (size_t)raw_len);
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            mut[rng % (uint32_t)raw_len] ^= (uint8_t)(1u << ((rng >> 8) & 7u));
            check_case("flip", mut, raw_len, expected_len + 64, 1);
        }
    }
}

static void golden_vectors(void) {
    for (size_t i = 0; i < sizeof(g_vecs) / sizeof(g_vecs[0]); i++) {
        uint8_t ref[512];
        int rm = lz0dec_min(g_vecs[i].raw, g_vecs[i].raw_len, ref, g_vecs[i].expected_len);
        if (rm != g_vecs[i].expected_len) {
            printf("FAIL oracle disagrees with golden vector %s (%d != %d)\n", g_vecs[i].name, rm,
                   g_vecs[i].expected_len);
            fails++;
            continue;
        }
        check_case(g_vecs[i].name, g_vecs[i].raw, g_vecs[i].raw_len, g_vecs[i].expected_len, 1);
        check_case(g_vecs[i].name, g_vecs[i].raw, g_vecs[i].raw_len, g_vecs[i].expected_len + 17, 1);
        bitflip_and_truncation(g_vecs[i].raw, g_vecs[i].raw_len, g_vecs[i].expected_len);
        /* The golden raw files on disk must match the in-file copy. */
        {
            char p1[256];
            snprintf(p1, sizeof(p1), "tests/vectors/%s.lz0raw", g_vecs[i].name);
            size_t n = 0;
            uint8_t *f = read_file(p1, &n);
            if (f) {
                checks++;
                if ((int)n != g_vecs[i].raw_len || memcmp(f, g_vecs[i].raw, n) != 0) {
                    report_fail(g_vecs[i].name, ".lz0raw differs from built-in copy", (int)n,
                                g_vecs[i].raw_len);
                }
                free(f);
            }
        }
    }
}

/* --- API contract / wrap-around ------------------------------------------ */


static void api_guards(void) {
    static const uint8_t one[] = { 0xc0, 'x' };
    uint16_t hl = 0;
    int cf = 0;
    static z80 z;

    /* Negative cases: each must return -1 with CF set, without touching any
     * unmapped byte.  Input and output are mapped only when their ranges are
     * representable, so a wrap-around case has nothing mapped at all. */
    struct {
        const char *what;
        uint16_t in, in_sz, out, out_max;
    } neg[] = {
        { "NULL in", 0x0000, 4, OUT_ADDR, 16 },
        { "NULL in, in_size 0", 0x0000, 0, OUT_ADDR, 16 },
        { "in_size 0", IN_ADDR, 0, OUT_ADDR, 16 },
        { "in_size -1", IN_ADDR, 0xFFFF, OUT_ADDR, 16 },
        { "in_size INT16_MIN", IN_ADDR, 0x8000, OUT_ADDR, 16 },
        { "NULL out", IN_ADDR, 2, 0x0000, 16 },
        { "out_max 0", IN_ADDR, 2, OUT_ADDR, 0 },
        { "out_max -1", IN_ADDR, 2, OUT_ADDR, 0xFFFF },
        { "out_max INT16_MIN", IN_ADDR, 2, OUT_ADDR, 0x8000 },
        { "in + in_size wrap", 0xFFF0, 0x0100, OUT_ADDR, 16 },
        { "out + out_max wrap", IN_ADDR, 2, 0xFFF0, 0x0100 },
    };
    for (size_t i = 0; i < sizeof(neg) / sizeof(neg[0]); i++) {
        region rgs[2];
        int nr = 0;
        memset(&z, 0, sizeof(z));
        checks++;
        if (neg[i].in_sz > 0 && (uint32_t)neg[i].in + neg[i].in_sz <= 0x10000u &&
            neg[i].in_sz <= 16u) {
            rgs[nr].lo = neg[i].in;
            rgs[nr].len = neg[i].in_sz;
            rgs[nr].perm = 1;
            nr++;
            memcpy(z.mem + neg[i].in, one, sizeof(one) <= neg[i].in_sz ? sizeof(one) : 0);
        }
        if (neg[i].out_max > 0 && (uint32_t)neg[i].out + neg[i].out_max <= 0x10000u &&
            neg[i].out_max <= 64u) {
            rgs[nr].lo = neg[i].out;
            rgs[nr].len = neg[i].out_max;
            rgs[nr].perm = 3;
            nr++;
        }
        g_preload = NULL;
        if (run_args(g_tiny, g_tiny_sz, rgs, nr, neg[i].in, neg[i].in_sz, neg[i].out,
                     neg[i].out_max, &hl, &cf) != 0) {
            report_fail(neg[i].what, "execution error", g_bad, 0);
        } else if (!cf || hl != 0xFFFF) {
            report_fail(neg[i].what, "not rejected", cf, (int)hl);
        }
    }

    /* Positive control: the same setup path must decode the one-byte vector. */
    {
        region rgs[2];
        memset(&z, 0, sizeof(z));
        memcpy(z.mem + IN_ADDR, one, sizeof(one));
        rgs[0].lo = IN_ADDR;
        rgs[0].len = sizeof(one);
        rgs[0].perm = 1;
        rgs[1].lo = OUT_ADDR;
        rgs[1].len = 16;
        rgs[1].perm = 3;
        g_preload = one;
        g_preload_addr = IN_ADDR;
        g_preload_len = (int)sizeof(one);
        checks++;
        if (run_args(g_tiny, g_tiny_sz, rgs, 2, IN_ADDR, sizeof(one), OUT_ADDR, 16, &hl, &cf) !=
            0) {
            report_fail("api control", "execution error", g_bad, 0);
        } else if (cf || hl != 1) {
            report_fail("api control", "not decoded", cf, (int)hl);
        }
    }
}

/* --- register discipline: entry state, preserved registers, stack -------- */

/* Both decoders must ignore A/F/IY on entry and leave the shadow registers
 * and the interrupt state alone; the tiny one owns IY (out_pos) and the ultra
 * one preserves it.  The measured stack peak must stay inside the documented
 * budget. */
static void dirty_run(const char *tag, const uint8_t *code, size_t code_sz, const uint8_t *raw,
                      int raw_len, int n, int ultra) {
    uint8_t clean[OUT_MAXZ], dirty[OUT_MAXZ];
    runres rc, rd;
    const char *who = ultra ? "ultra" : "tiny";
    char what[64];

    memset(clean, 0x33, sizeof(clean));
    if (run_once(code, code_sz, raw, raw_len, n, clean, &rc) != 0) return;
    g_dirty = 1;
    memset(dirty, 0x33, sizeof(dirty));
    int err = run_once(code, code_sz, raw, raw_len, n, dirty, &rd);
    g_dirty = 0;
    streams++;
    int len = rc.size > 0 ? rc.size : 0;

    if (err != 0 || rd.cf != rc.cf || rd.size != rc.size ||
        memcmp(clean, dirty, (size_t)len) != 0) {
        snprintf(what, sizeof(what), "%s depends on entry registers", who);
        report_fail(tag, what, rd.size, rc.size);
        return;
    }
    if (ultra && rd.iy != 0xA5A5) {
        report_fail(tag, "ultra clobbers IY", rd.iy, 0);
        return;
    }
    if (rd.af2 != 0x5A5A || rd.bc2 != 0xA55A || rd.de2 != 0x5AA5 || rd.hl2 != 0xA5A5) {
        snprintf(what, sizeof(what), "%s clobbers the shadow registers", who);
        report_fail(tag, what, rd.af2, rd.hl2);
        return;
    }
    if ((int)(STACK_TOP)-rd.sp_min > (ultra ? UTINY_STACK_BUDGET : TINY_STACK_BUDGET)) {
        snprintf(what, sizeof(what), "%s stack peak over budget", who);
        report_fail(tag, what, (int)(STACK_TOP)-rd.sp_min,
                    ultra ? UTINY_STACK_BUDGET : TINY_STACK_BUDGET);
    }
}

/* The same check for any one stream: clean and dirty must agree and the
 * callee-saved state must survive.  Vectors keep it short, a corpus stream
 * makes sure a long match does not behave differently. */
static void dirty_case(const char *tag, const uint8_t *raw, int raw_len, int n) {
    dirty_run(tag, g_tiny, g_tiny_sz, raw, raw_len, n, 0);
    dirty_run(tag, g_utiny, g_utiny_sz, raw, raw_len, n, 1);
}

static void reg_discipline(void) {
    for (size_t i = 0; i < sizeof(g_vecs) / sizeof(g_vecs[0]); i++)
        dirty_case(g_vecs[i].name, g_vecs[i].raw, g_vecs[i].raw_len, g_vecs[i].expected_len);
}

/* --- offsets, corpus, randomized round trips ----------------------------- */

static void offsets_and_corpus(void) {
    /* Offset boundary table from tests/test_ultra16.c, limited to what a
     * 16-bit decoder can address. */
    const uint32_t offs[] = { 1, 2, 3, 127, 128, 129, 255, 256, 257, 258, 511, 512, 1000, 4095,
                              4096, 4097, 16383, 16384, 16385, 32700, 32767 - 32 };
    lz0_config cfg;
    lz0_config_level(&cfg, 6);
    for (size_t i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
        uint32_t off = offs[i];
        uint32_t ml = 32, n = off + ml;
        if (n > 32767u) continue;
        uint8_t *in = (uint8_t *)malloc(n);
        for (uint32_t k = 0; k < off; k++) in[k] = (uint8_t)(k * 131u + 17u);
        for (uint32_t k = 0; k < ml; k++) in[off + k] = in[k];
        lz0_toklist tl;
        lz0_toklist_init(&tl);
        lz0_toklist_push(&tl, 0, off, 0);
        lz0_toklist_push(&tl, off, ml, off);
        uint8_t *comp = NULL;
        size_t cs = 0;
        lz0_bitacct acct;
        if (lz0_emit(in, n, &tl, &comp, &cs, &acct) == 0 && cs <= 8192) {
            char tag[32];
            snprintf(tag, sizeof(tag), "off=%u", off);
            check_case(tag, comp, (int)cs, (int)n, 1);
        }
        free(comp);
        lz0_toklist_free(&tl);
        free(in);
    }

    static const char *corp[] = { "bench/corpus/fields.c", "bench/corpus/cp.html",
                                  "bench/corpus/xargs.1", "bench/corpus/grammar.lsp" };
    for (size_t i = 0; i < sizeof(corp) / sizeof(corp[0]); i++) {
        size_t n = 0;
        uint8_t *in = read_file(corp[i], &n);
        if (!in) {
            printf("note: %s not found, skipped\n", corp[i]);
            continue;
        }
        if (n == 0 || n > 32767u) {
            printf("note: %s is %zu bytes, outside the 16-bit window, skipped\n", corp[i], n);
            free(in);
            continue;
        }
        static const int lvls[] = { 1, 6, 9 };
        int done = 0;
        for (size_t li = 0; li < sizeof(lvls) / sizeof(lvls[0]); li++) {
            int lvl = lvls[li];
            lz0_config_level(&cfg, lvl);
            uint8_t *comp = NULL;
            size_t cs = 0;
            lz0_stats st;
            if (lz0_compress(in, n, &comp, &cs, &cfg, &st) != 0 || cs > 8192) {
                free(comp);
                continue;
            }
            char tag[64];
            snprintf(tag, sizeof(tag), "corpus %s -%d", corp[i], lvl);
            check_case(tag, comp, (int)cs, (int)n, 1);
            if (lvl == 6) dirty_case(tag, comp, (int)cs, (int)n);
            /* One byte short of the real size must be rejected. */
            check_case(tag, comp, (int)cs, (int)n - 1, 0);
            /* One byte short of the stream must be rejected. */
            if (cs > 1) check_case(tag, comp, (int)cs - 1, (int)n, 0);
            free(comp);
            done++;
        }
        if (!done) printf("note: %s did not compress into the harness window, skipped\n", corp[i]);
        free(in);
    }
}

/* Informational: T-states per decoded byte, counted by the interpreter. */
static void cycles_report(void) {
    lz0_config cfg;
    lz0_config_level(&cfg, 6);
    static const char *corp[] = { "bench/corpus/fields.c", "bench/corpus/cp.html",
                                  "bench/corpus/xargs.1", "bench/corpus/grammar.lsp" };
    for (size_t i = 0; i < sizeof(corp) / sizeof(corp[0]); i++) {
        size_t n = 0;
        uint8_t *in = read_file(corp[i], &n);
        if (!in || n == 0 || n > 32767u) {
            free(in);
            continue;
        }
        uint8_t *comp = NULL;
        size_t cs = 0;
        lz0_stats st;
        if (lz0_compress(in, n, &comp, &cs, &cfg, &st) != 0 || cs > 8192) {
            free(comp);
            free(in);
            continue;
        }
        static uint8_t out[OUT_MAXZ];
        runres r;
        if (run_once(g_tiny, g_tiny_sz, comp, (int)cs, (int)n, out, &r) == 0 && !r.cf &&
            r.size == (int)n) {
            double tb = (double)r.cyc / (double)n;
            printf("cycles %-22s in %6zu B  tiny %5.1f T/byte", corp[i], cs, tb);
            if (run_once(g_utiny, g_utiny_sz, comp, (int)cs, (int)n, out, &r) == 0 &&
                !r.cf && r.size == (int)n) {
                printf("   ultra_tiny %5.1f T/byte", (double)r.cyc / (double)n);
            }
            printf("\n");
        }
        free(comp);
        free(in);
    }
}

static void random_round_trips(void) {
    lz0_config cfg;
    lz0_config_level(&cfg, 5);
    uint32_t rng = 0x16B00716u;
    for (int i = 0; i < 300; i++) {
        rng = rng * 1664525u + 1013904223u;
        size_t n = 1 + (rng % 700u);
        uint8_t *in = (uint8_t *)malloc(n);
        for (size_t k = 0; k < n; k++) {
            rng = rng * 1664525u + 1013904223u;
            in[k] = (k < 8 || (i & 1)) ? (uint8_t)(rng >> 24)
                                       : in[k - 1 - (rng % 7u)];
        }
        uint8_t *comp = NULL;
        size_t cs = 0;
        lz0_stats st;
        if (lz0_compress(in, n, &comp, &cs, &cfg, &st) == 0 && cs <= 8192) {
            check_case("fuzz", comp, (int)cs, (int)n, 1);
        }
        free(comp);
        free(in);
    }
}

int main(int argc, char **argv) {
    const char *tiny_path = (argc > 1) ? argv[1] : "bin/lz0dec_tiny_z80.bin";
    const char *utiny_path = (argc > 2) ? argv[2] : "bin/lz0dec_ultra_tiny_z80.bin";

    size_t n = 0;
    uint8_t *b = read_file(tiny_path, &n);
    if (!b || n == 0 || n > CODE_MAX) {
        printf("FAIL: cannot read %s (%zu bytes)\n", tiny_path, n);
        free(b);
        return 1;
    }
    memcpy(g_tiny, b, n);
    g_tiny_sz = n;
    free(b);

    b = read_file(utiny_path, &n);
    if (!b || n == 0 || n > CODE_MAX) {
        printf("FAIL: cannot read %s (%zu bytes)\n", utiny_path, n);
        free(b);
        return 1;
    }
    memcpy(g_utiny, b, n);
    g_utiny_sz = n;
    free(b);

    printf("test_z80: tiny=%zu B  ultra_tiny=%zu B\n", g_tiny_sz, g_utiny_sz);

    /* The three sizes published in README.md, in the .S headers and in
     * lz0dec.h must match the blobs exactly, so a silent growth of either
     * decoder fails here instead of invalidating those figures. */
    if (g_tiny_sz != 338)
        report_fail("size", "tiny blob is not the published 338 B", (int)g_tiny_sz, 338);
    if (g_utiny_sz != 200)
        report_fail("size", "ultra_tiny blob is not the published 200 B", (int)g_utiny_sz, 200);

    selftest_interpreter();
    if (fails) return 1;

    api_guards();
    forged_streams();
    golden_vectors();
    reg_discipline();
    offsets_and_corpus();
    random_round_trips();
    if (!fails) cycles_report();

    if (fails) {
        printf("FAIL test_z80: %d failure(s) in %lu stream comparisons + %lu self-checks\n", fails,
               streams, checks);
        return 1;
    }
    printf("PASS test_z80: %lu stream comparisons + %lu interpreter self-checks"
           " (tiny %zu B, ultra_tiny %zu B)\n",
           streams, checks, g_tiny_sz, g_utiny_sz);
    return 0;
}
