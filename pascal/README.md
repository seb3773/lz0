# LZ0 for Free Pascal / Delphi (`pascal/`)

Zero-dependency pure-Pascal reference codec (encoder + decoder) for the **LZ0 v0.1** bitstream and **LZ01** container format.

## Files

- [`lz0.pas`](lz0.pas) — Standalone unit (`{$MODE OBJFPC}{$H+}`, `{$POINTERMATH ON}`, compatible with Free Pascal 3.2+ / Lazarus / Delphi XE+).
- [`lz0cli.pas`](lz0cli.pas) — Minimal CLI example (`e`, `d`, `i`).
- [`test_lz0.pas`](test_lz0.pas) — Unit, security bounds, heaptrc leak check, fuzzing, and bidirectional C parity tests.

## Usage in Your Project

Copy `pascal/lz0.pas` into your project or add `-Fupascal` to `fpc`:

```pascal
uses
  SysUtils, lz0;

var
  Src, PackedCont, RawStream, Restored: TBytes;
  N: SizeInt;
begin
  { Managed TBytes API (LZ01 container or Raw=True, levels 1..9) }
  PackedCont := Lz0Encode(Src);            { default: LZ01 container, level 6 }
  RawStream  := Lz0Encode(Src, True, 9);   { raw v0.1 bitstream, level 9 }
  Restored   := Lz0Decode(PackedCont);     { auto-detects LZ01 vs raw }

  { Zero-allocation raw decoder (matches C lz0dec_ref.c; returns -1 on error) }
  N := Lz0DecompressRawBuf(@RawStream[0], Length(RawStream),
                           @Restored[0], Length(Restored));
end;
```

## Build & Test

```bash
make test_pascal
# or manually:
fpc -O2 -Cr -Co -Ct -gh -Fupascal -FE/tmp pascal/test_lz0.pas && /tmp/test_lz0
fpc -O3 -Fupascal -obin/lz0cli_pas pascal/lz0cli.pas
```

