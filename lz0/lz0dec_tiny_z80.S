; ============================================================================
; lz0dec_tiny_z80.S - Size-oriented, contract-compliant LZ0 v0.1 decompressor
;                     for the Z80 (8-bit).
;
; Assembler: z80asm (Bas Wijnen), a plain Z80 assembler with no C ABI:
;     z80asm -o lz0dec_tiny_z80.bin lz0/lz0dec_tiny_z80.S
; The code is assembled for address 0 (see the `org` below): all intra-file
; `call`s are absolute, so load the blob at that address or change the one
; `org` line.  Nothing else depends on the load address.
;
; Register-level calling convention (there is no C ABI on this target):
;
;     in:   HL = in,  BC = in_size (a 16-bit int, must be > 0)
;           DE = out, IX = out_max  (a 16-bit int, must be > 0)
;     out:  HL = decoded size, DE = out_end, CF = 0
;           HL = 0xFFFF,         CF = 1 on error
;     clobbers AF, BC, DE, HL, IX, IY (IY is out_pos).  The shadow registers
;     and IFF1/IFF2 are untouched, and no shadow-register instruction is used
;     at all.  Stack use: a 6-byte frame (three words addressed through IX, so
;     every failure path unwinds from inside a subroutine with a single
;     `ld sp,ix`) and a 14-byte peak including the deepest nested call chain.
;
; Size: 338 bytes assembled (`z80asm`), 132 fewer than the 470-byte frame-
; first version this file started from.
;
; Full validation, matching lz0_decompress_to() / lz0dec_min / the ARM and
; RISC-V ports, guard-page safe on both buffers:
;   - in == NULL, out == NULL
;   - in_size < 0, out_max < 0 (16-bit int: bit 15 set counts as negative).
;     The out_max test is load-bearing, not bookkeeping: it is what makes
;     out_end (= out + out_max) a real upper bound.  Without it a "negative"
;     size would pass the wrapped-end check and allow stores past the caller's
;     buffer, so it must not be dropped as redundant with the wrap argument.
;   - 16-bit pointer wrap-around: in + in_size and out + out_max
;   - in_size == 0 and out_max == 0 are rejected on their first use (the first
;     bit read and the first literal bounds check), before any dereference of
;     a buffer that the caller did not declare; both still return the error
;     pair.  A wrapped out + out_max lands below `out`, so the first literal
;     check rejects it before any store.
;   - truncated stream: every control/bits/literal/LSB byte is bounds checked
;     against in_end before it is read
;   - any literal run or copy that would exceed out_end
;   - offset == 0 or offset > out_pos (checked before every match copy)
;   - Elias gamma and (msb << 8) integer overflow
;   - a stream that ends without EOF (never returns a size)
;
; Frame layout (IX = base = the value SP had just after the three pushes):
;     [ix+0..1] last_offset   [ix+2..3] out_end   [ix+4..5] in_end
;   The three bounds are validated or derived from the argument registers
;   before any push, so the entry block reads no frame slot at all: the whole
;   prologue is 48 bytes instead of the 119 a push-first layout needed (the
;   38 `(ix+d)` operands of the old decoder cost 114 bytes, 72 of them in the
;   prologue alone).  `out_end` is kept rather than `out_max`: the literal and
;   match checks then compare `out + L` against a pointer instead of
;   recomputing `out_pos + L` against a size, which also makes the
;   out + out_max wrap test fall out of the very first literal check.
;   out_pos, the number of bytes produced, is kept in IY: it is the value the
;   offset validation and the return value need, so no out_start slot exists.
;
;   The alternate register set cannot take the frame over.  `EXX` swaps BC, DE
;   and HL as one unit, so a working value and the bound it has to be compared
;   against can never be in the same bank: Z80 ALU operations reach either the
;   main or the shadow pair, never both, and `sbc hl,rr` has no shadow form.
;   `EX AF,AF'` would have to park the bit reservoir mid-stream, and the test
;   harness requires the shadow registers to come back untouched anyway.
;   Removing the prologue's `(ix+d)` reads is what paid here instead.  The
;   twelve frame operands that remain are forced: with HL = in, DE = out,
;   BC = L, IY = out_pos, IX = base and A = the bit reservoir, no pair is free
;   for a second bound, and a bound never fits in the pair that holds the value
;   it is compared with.  Sections, measured from the z80asm label file on both
;   blobs (each column sums to its blob; the shared helpers are counted once,
;   and every `call tbit` / `call tchkin` byte belongs to its calling section):
;
;     section              frame-first   this version
;     prologue                     119             48
;     tlit                          40             36
;     tmlast                        19              3
;     tmtail (shared tail)           -             12
;     tnew                          14             11
;     tnewm                         64             37
;     tbit                           0              4
;     tchkin                         0             16
;     trefill                       21              8
;     tchkout                       31             25
;     tmatch                        42             39
;     telias0                       27             19
;     telias1                       28             20
;     tlen3                         51             42
;     tend / tfail / tpop           14             13
;     tfail0                         0              5
;     total                        470            338
;
;   The two zero rows are new routines, and the `tbit` saving sits in its
;   callers: eleven inline `add a,a`/`jr nz`/`call trefill` triples (66 B) are
;   now ten `call tbit` (30 B) plus the four-byte routine.
;
; Implementation notes
;   - Bit reservoir in A, one bit of look-ahead in CF.  A holds the byte as
;     (b << 1) | 1: the marker 1 at the bottom keeps A non-zero until all
;     eight data bits are gone, so `add a,a` (next bit into CF) sets Z exactly
;     when the marker itself comes out.  That is the whole byte-boundary test,
;     it costs nothing, and it cannot be fooled by trailing zero bits.  The
;     refill ends with `scf` + `rla`, re-creating the marker and leaving the
;     new byte's bit 7 in CF, so a boundary needs no extra shift.  `tbit` is
;     that four-byte sequence once, called from ten sites, instead of the
;     inline `add a,a`/`jr nz`/`call trefill` triple the frame-first version
;     carried at eleven (the two match tails now share one).
;   - Elias accumulator in BC with `rl c` / `rl b`; the carry out of the
;     second rotate is the 16-bit overflow test (`jp c, tfail`).  The
;     inverted variant inserts `ccf` for the payload.
;   - Bounds are 16-bit pointer sums compared against the saved ends.  Where a
;     borrow test is smaller than a two-byte compare it is used: `(x + L - 1)
;     - end` borrows exactly when `x + L <= end`, so one `sbc` replaces the
;     high/low compare pair.  Every `sbc` here is entered with CF = 0, which
;     the preceding `add` guarantees on the path that did not carry.
;   - Copies use LDIR: overlap-safe forward byte copy (21 T-states/byte),
;     which is exactly the LZ0 match semantics.
;   - telias0 and telias1 stay separate: they differ by one `ccf` in the
;     payload and by nothing else, so a shared reader would have to test a
;     mode flag on every bit, which costs more per bit than the 20-byte second
;     reader it would save.
;     tfail0 (five bytes) repeats the error pair instead of jumping into tfail
;     because a failure before the frame exists cannot `ld sp,ix`.
;   - Cost, counted instruction by instruction by tests/test_z80.c on the
;     bench corpus at level 6: 176-247 T-states per decoded byte.  Sharing the
;     bit reader is what buys the 132 bytes: a `call tbit` costs 16 T-states
;     more than the inline `add a,a`/`jr nz` pair it replaces (17 + 4 + 11
;     against 4 + 12), which is the whole difference against the 156-218 T of
;     the frame-first version.
; ============================================================================

        org     0

; Frame word offsets, low byte first: every frame access below names its word
; instead of a bare displacement, so the assembler re-checks the layout.
LOFF:   equ     0               ; last_offset
EOFF:   equ     2               ; out_end
IEOFF:  equ     4               ; in_end

lz0dec_tiny_z80:
; --- argument validation, register only (nothing is dereferenced) ----------
        ld      a,h
        or      l
        jp      z, tfail0       ; in == NULL
        ld      a,d
        or      e
        jp      z, tfail0       ; out == NULL
        bit     7,b
        jp      nz, tfail0      ; in_size < 0
        push    ix
        pop     af              ; A = out_max high byte (F is dead here)
        or      a
        jp      m, tfail0       ; out_max < 0: load-bearing, see header

; --- frame: [4..5] in_end, [2..3] out_end, [0..1] last_offset --------------
        add     hl,bc           ; HL = in_end, CF = 16-bit wrap-around
        jp      c, tfail0
        push    hl              ; [4..5] = in_end
        sbc     hl,bc           ; HL = in  (CF = 0 on this path)
        add     ix,de           ; IX = out_end = out + out_max
        push    ix              ; [2..3] = out_end
        ld      bc,1
        push    bc              ; [0..1] = last_offset = 1
        ld      ix,0
        add     ix,sp           ; IX = frame base
        ld      iy,0            ; out_pos = 0
        xor     a               ; bit reservoir empty

; --- literal run: the first decision bit is implicit ------------------------
tlit:
        call    telias0         ; BC = L (>= 1)
; The literal run is the only token that reads its bytes with LDIR, so its
; in_end check has one site only: (in + L - 1) - in_end must not borrow.
        push    af
        push    hl
        add     hl,bc
        jp      c, tfail        ; 16-bit wrap-around
        dec     hl
        push    bc
        ld      c,(ix+IEOFF)
        ld      b,(ix+IEOFF+1)  ; BC = in_end
        sbc     hl,bc           ; CF = 0 here, see the header
        pop     bc
        jp      nc, tfail       ; in + L > in_end: truncated literal
        pop     hl
        pop     af
        call    tchkout         ; out + L <= out_end ?
        ldir
        call    tbit
        jp      c, tnew         ; 1 -> new/EOF loop, 0 -> MatchLast

; --- MatchLast -------------------------------------------------------------
tmlast:
        call    telias0         ; BC = L (>= 1)
; --- shared tail of MatchLast and MatchNew ---------------------------------
; Invariant: tchkout has already added L to out_pos, and tmatch relies on that
; to test last_offset against out_pos - L.  Keep the two calls in this order.
tmtail:
        call    tchkout
        call    tmatch
        call    tbit
        jp      nc, tlit        ; 0 -> next literal block

; --- new/EOF loop: 0 -> EOF, 1 -> MatchNew ---------------------------------
tnew:
        call    tbit
        jr      c, tnewm
        push    iy
        pop     hl              ; HL = out_pos = decoded size
        jp      tend

tnewm:
        call    telias1         ; BC = msb (>= 1)
        push    af              ; A holds the bit reservoir
        ld      a,b
        or      a
        jp      nz, tfail       ; (msb << 8) would not fit in 16 bits
        ld      b,c
        ld      c,0             ; BC = msb << 8
        call    tchkin          ; the offset LSB byte must exist
        ld      a,(hl)
        inc     hl
        neg                     ; A = -lsb, CF = (lsb != 0)
        ld      c,a
        ld      a,b
        sbc     a,0             ; high byte = msb - (lsb != 0)
        ld      b,a             ; BC = offset = msb * 256 - lsb (>= 1)
        pop     af
        ld      (ix+LOFF),c
        ld      (ix+LOFF+1),b   ; last_offset = offset
        call    tlen3           ; BC = L (>= 2)
        jp      tmtail

; ---------------------------------------------------------------------------
; tbit: CF = next bit.  A holds (byte << 1) | 1, so `add a,a` shifts the next
; bit into CF and clears Z exactly when only the marker was left.
; ---------------------------------------------------------------------------
tbit:
        add     a,a
        ret     nz
        jr      trefill

; ---------------------------------------------------------------------------
; tchkin: fail unless HL < in_end, i.e. unless one more stream byte exists.
; Clobbers A and the flags; HL, BC, DE, IX and IY survive.
; ---------------------------------------------------------------------------
tchkin:
        ld      a,h
        cp      (ix+IEOFF+1)
        ret     c               ; H < in_end high: a byte is available
        jp      nz, tfail       ; H > in_end high: past the end
        ld      a,l
        cp      (ix+IEOFF)
        ret     c
        jp      tfail           ; HL == in_end: nothing left

; ---------------------------------------------------------------------------
; trefill: the reservoir byte is spent (A == 0).  Bounds-check HL against
; in_end, load the next byte and rebuild the reservoir/marker pair; CF = the
; new byte's bit 7.
; ---------------------------------------------------------------------------
trefill:
        call    tchkin
        ld      a,(hl)
        inc     hl
        scf                     ; marker ...
        rla                     ; ... below the byte; CF = its bit 7
        ret

; ---------------------------------------------------------------------------
; tchkout: BC = L (>= 1).  Fails unless out + L <= out_end, then advances
; out_pos by L.  DE, the output pointer, is advanced by the copy itself.
; ---------------------------------------------------------------------------
tchkout:
        push    hl              ; HL is the caller's stream pointer
        ld      h,d
        ld      l,e             ; HL = out
        add     hl,bc           ; HL = out + L, CF = 16-bit wrap-around
        jp      c, tfail
        dec     hl              ; HL = out + L - 1 (DEC leaves CF alone: 0)
        push    bc
        ld      c,(ix+EOFF)
        ld      b,(ix+EOFF+1)   ; BC = out_end
        sbc     hl,bc           ; borrow <=> out + L <= out_end
        pop     bc
        jp      nc, tfail       ; out + L > out_end
        add     iy,bc           ; out_pos += L: ADD IY,rr sets no flags on a
                                ; real Z80, so never branch on flags after it
        pop     hl
        ret

; ---------------------------------------------------------------------------
; tmatch: BC = L.  Fails unless last_offset <= out_pos - L (so the source lies
; inside the output buffer), then copies L bytes from out - last_offset out.
; out_pos already includes this copy (tchkout added L).
; ---------------------------------------------------------------------------
tmatch:
        push    hl              ; the stream pointer must survive
        push    iy
        pop     hl              ; HL = out_pos
        push    bc
        ld      c,(ix+LOFF)
        ld      b,(ix+LOFF+1)   ; BC = last_offset
        or      a
        sbc     hl,bc           ; HL = out_pos - last_offset
        pop     bc
        jp      c, tfail        ; last_offset > out_pos
        sbc     hl,bc           ; out_pos - last_offset - L  (CF = 0 here)
        jp      c, tfail        ; L > out_pos - last_offset: source outside
        ld      h,d
        ld      l,e             ; HL = out
        push    bc
        ld      c,(ix+LOFF)
        ld      b,(ix+LOFF+1)
        sbc     hl,bc           ; HL = out - last_offset (CF = 0 here)
        pop     bc
        ldir
        pop     hl
        ret

; ---------------------------------------------------------------------------
; telias0 / telias1: Elias gamma -> BC = v >= 1 (payload plain / inverted).
; A 16-bit overflow of the accumulator is a truncated or forged stream.
; ---------------------------------------------------------------------------
telias0:
        ld      bc,1
tel0:
        call    tbit
        ret     c               ; stop bit
        call    tbit
        rl      c               ; BC = 2 * BC + payload
        rl      b
        jp      c, tfail        ; Elias value overflowed 16 bits
        jr      tel0

telias1:
        ld      bc,1
tel1:
        call    tbit
        ret     c
        call    tbit
        ccf                     ; inverted payload
        rl      c
        rl      b
        jp      c, tfail
        jr      tel1

; ---------------------------------------------------------------------------
; tlen3: MatchNew length -> BC = L >= 2 (three-bit code, then Elias + 8)
; ---------------------------------------------------------------------------
tlen3:
        ld      bc,0
        call    tbit
        rl      c
        call    tbit
        rl      c
        call    tbit
        rl      c               ; C = x (0..7)
        inc     c
        bit     3,c             ; x + 1 == 8  <=>  x == 7
        jr      nz, tlen3l
        inc     c               ; C = x + 2 (2..8), B is still 0
        ret
tlen3l:
        call    telias0         ; BC = v
        push    af
        ld      a,c
        add     a,8
        ld      c,a
        ld      a,b
        adc     a,0
        jp      c, tfail        ; L = v + 8 overflowed 16 bits
        ld      b,a
        pop     af
        ret

; ---------------------------------------------------------------------------
; Return paths.  IX points at the three saved words, so `ld sp,ix` plus three
; pops unwinds the frame from anywhere, including inside a nested call.  Both
; exits set their result and flags first (`ld sp,...` and `pop` touch no
; flags) and then share the unwind.
; ---------------------------------------------------------------------------
tend:
        or      a               ; CF = 0: success
        jr      tpop
tfail:
        ld      hl,0xFFFF
        scf                     ; CF = 1: contract violation
tpop:
        ld      sp,ix
        pop     bc
        pop     bc
        pop     bc
        ret

; ---------------------------------------------------------------------------
; Failures before the frame exists (there is nothing to unwind yet): they only
; have to set the error pair and return.
; ---------------------------------------------------------------------------
tfail0:
        ld      hl,0xFFFF
        scf
        ret
