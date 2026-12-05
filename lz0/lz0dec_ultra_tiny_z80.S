; ============================================================================
; lz0dec_ultra_tiny_z80.S - Extreme size-optimized trusted-stream LZ0 v0.1
;                           decompressor for the Z80 (8-bit).
;
; Assembler: z80asm (Bas Wijnen), a plain Z80 assembler with no C ABI:
;     z80asm -o lz0dec_ultra_tiny_z80.bin lz0/lz0dec_ultra_tiny_z80.S
; The result is a raw machine-code blob assembled for address 0, like the
; tiny decoder: only the intra-file `call`s are absolute, so either load the
; blob at 0 or move the `org` below to the load address.  Nothing else in the
; code depends on where it lives.
;
; Register-level calling convention (there is no C ABI on this target: an
; 8-bit Z80 C compiler ABI would add register shuffling to every call site):
;
;     in:   HL = in       (first stream byte)
;           DE = out      (first output byte)
;     out:  HL = decoded size
;           DE = out_end  (out + size)
;           CF = 0
;     clobbers AF, BC, DE, HL, IX.  IY, the shadow registers and IFF1/IFF2
;     are untouched.  Stack use: a 2-byte frame, 10 bytes peak including one
;     nested call's saves.
;
; Trusted-stream contract (identical in spirit to
; lz0dec_ultra_tiny_armv6m.S / lz0dec_ultra_tiny_riscv32.S): the caller
; guarantees a valid, non-empty LZ0 v0.1 stream and enough output space.
; Nothing is validated, not even a truncated stream: use lz0dec_tiny_z80
; when the stream or the buffers are not trustworthy.
;
; Implementation notes
;   - Bit reservoir in A, one bit of look-ahead in CF.  A held the byte as
;     (b << 1) | 1 when it was loaded: the marker 1 at the bottom keeps A
;     non-zero until all eight data bits are gone, so `add a,a` (which puts
;     the next bit in CF) sets Z exactly when the marker itself came out.
;     That is the only test needed, and it is free.  The refill finishes with
;     `scf` + `rla`, which re-creates the marker and leaves the new byte's
;     bit 7 in CF, so a boundary costs no extra shift.
;   - Elias gamma accumulator in BC, shifted with `rl c` / `rl b`: the carry
;     left by the second `rl` shifts in the payload bit, so one bit pair is
;     two rotates with no scratch register.  The inverted variant (offset
;     msb) inserts `ccf` and otherwise runs the very same code.
;   - length-3 code: three bits accumulated in C with the same `rl c`, then
;     `inc c` / `bit 3,c` tests the 111 prefix without touching A (which
;     holds the reservoir).
;   - offset = msb * 256 - lsb is computed with `neg` (which also yields the
;     borrow for the high byte) and two `sbc a,0`-style steps, A being saved
;     around it with `push af` / `pop af`.
;   - copies use LDIR: on the Z80 that is an overlap-safe forward byte copy
;     (21 T-states per byte), exactly the LZ0 match semantics.
;   - Elias and msb values above the 16-bit range are not detected here; a
;     valid stream for a 16-bit machine never produces them (the encoder's
;     offsets are at most out_pos <= out_max <= 32767, so msb <= 128).
;
; Cost, counted instruction by instruction by tests/test_z80.c on the bench
; corpus at level 6: 95-124 T-states per decoded byte (~11-16 T per control bit,
; 21 T per copied byte, and no bound checks at all).
; ============================================================================

        org     0

; ---------------------------------------------------------------------------
; entry: HL = in, DE = out.  out_start is saved on the stack for the return
; value; last_offset lives in IX (starts at 1, as the format requires).
; ---------------------------------------------------------------------------
lz0dec_ultra_tiny_z80:
        push    de              ; out_start (return value: out_end - out_start)
        xor     a               ; bit reservoir empty: A == 0 means "refill"
        ld      ix,1            ; last_offset = 1

; --- literal run: the stream starts with an implicit zero decision bit -------
ulit:
        call    uelias0         ; BC = L (>= 1)
        ldir                    ; copy L bytes: HL -> DE, both advance
        add     a,a             ; CF = decision bit, Z = reservoir spent
        jr      nz, ulit1
        call    urefill
ulit1:
        jr      c, unew         ; 1 -> new/EOF loop, 0 -> MatchLast
umlast:
        call    uelias0         ; BC = L (>= 1)
        call    ucopy
        add     a,a
        jr      nz, umlast1
        call    urefill
umlast1:
        jr      c, unew
        jr      ulit

; --- new/EOF loop: 0 -> EOF, 1 -> MatchNew -----------------------------------
unew:
        add     a,a
        jr      nz, unew1
        call    urefill
unew1:
        jr      c, unewm
        ld      h,d             ; HL = out_end
        ld      l,e
        pop     bc              ; out_start
        or      a
        sbc     hl,bc           ; HL = size
        ret

unewm:
        call    uelias1         ; BC = msb (>= 1)
        push    af              ; A is the bit reservoir
        ld      b,c             ; BC = msb << 8 (msb < 256 for any 16-bit offset)
        ld      c,0
        ld      a,(hl)          ; A = offset LSB byte
        inc     hl
        neg                     ; A = -lsb, CF = (lsb != 0)
        ld      c,a             ; low byte of the offset
        ld      a,b
        sbc     a,0             ; high byte = msb - (lsb != 0)
        ld      b,a
        pop     af
        push    bc
        pop     ix              ; last_offset = msb * 256 - lsb
        call    ulen3           ; BC = L (>= 2)
        call    ucopy
        add     a,a
        jr      nz, unewm1
        call    urefill
unewm1:
        jr      nc, ulit        ; 0 -> next literal run
        jr      unew            ; 1 -> continue the new/EOF loop

; ---------------------------------------------------------------------------
; ucopy: copy BC bytes from DE - last_offset to DE (overlap-safe, LDIR).
; Preserves HL (the stream pointer), destroys BC (ends at 0).
; ---------------------------------------------------------------------------
ucopy:
        push    hl              ; save the stream pointer
        push    de              ; save the destination
        push    ix
        pop     hl              ; HL = last_offset
        ex      de,hl           ; HL = out_ptr, DE = last_offset
        or      a
        sbc     hl,de           ; HL = out_ptr - last_offset
        pop     de              ; DE = out_ptr
        ldir
        pop     hl              ; restore the stream pointer
        ret

; ---------------------------------------------------------------------------
; uelias0: Elias gamma (payload not inverted) -> BC = v >= 1
; uelias1: Elias gamma (payload inverted, offset msb) -> BC = msb >= 1
; Both consume the reservoir at HL with the inline fast path and share
; urefill for the byte boundary.
; ---------------------------------------------------------------------------
uelias0:
        ld      bc,1
uel0:
        add     a,a
        jr      nz, uel0a
        call    urefill
uel0a:
        jr      c, uel0d        ; stop bit
        add     a,a             ; CF = payload bit
        jr      nz, uel0b
        call    urefill
uel0b:
        rl      c               ; BC = 2 * BC + payload
        rl      b
        jr      uel0
uel0d:
        ret

uelias1:
        ld      bc,1
uel1:
        add     a,a
        jr      nz, uel1a
        call    urefill
uel1a:
        jr      c, uel1d        ; stop bit
        add     a,a             ; CF = payload bit
        jr      nz, uel1b
        call    urefill
uel1b:
        ccf                     ; inverted: payload XOR 1
        rl      c               ; BC = 2 * BC + payload
        rl      b
        jr      uel1
uel1d:
        ret

; ---------------------------------------------------------------------------
; ulen3: MatchNew length -> BC = L >= 2
; Three bits accumulate x in 0..7; x == 7 continues with Elias gamma + 8.
; ---------------------------------------------------------------------------
ulen3:
        ld      bc,0
        add     a,a
        jr      nz, ul31
        call    urefill
ul31:
        rl      c
        add     a,a
        jr      nz, ul32
        call    urefill
ul32:
        rl      c
        add     a,a
        jr      nz, ul33
        call    urefill
ul33:
        rl      c               ; C = x (0..7)
        inc     c
        bit     3,c             ; x + 1 == 8  <=>  x == 7  (A is untouched)
        jr      nz, ulen3l
        inc     c               ; C = x + 2 (2..8), B is still 0
        ret
ulen3l:
        call    uelias0         ; BC = v
        inc     bc              ; L = v + 8: eight `inc bc` need no scratch
        inc     bc
        inc     bc
        inc     bc
        inc     bc
        inc     bc
        inc     bc
        inc     bc
        ret

; ---------------------------------------------------------------------------
; urefill: load the next stream byte (trusted stream: no bound check).
; Reached only when the previous byte's marker came out (A == 0); returns with
; A = (byte << 1) | 1 so that A stays non-zero until eight bits are gone, and
; with bit 7 of the byte in CF, i.e. the next bit is already delivered.
; ---------------------------------------------------------------------------
urefill:
        ld      a,(hl)
        inc     hl
        scf                     ; marker ...
        rla                     ; ... below the byte; CF = its bit 7
        ret

