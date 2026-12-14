{
  lz0.pas - Zero-dependency pure Free Pascal / Delphi LZ0 v0.1 codec.

  Implements:
    - Zero-allocation raw & LZ01 container decompressors (matches lz0dec_ref.c)
    - Managed TBytes encoder (levels 1..9, LZ01 container & raw v0.1) & decoder

  License: MIT (c) 2026 seb3773
  Format specification: docs/LZ0_FORMAT.md (v0.1 bitstream, MSB-first bits,
  Elias gamma domain 1..2^30-1, inverted offset MSB, 8-bit offset LSB).
}
unit lz0;

{$IFDEF FPC}
  {$MODE OBJFPC}{$H+}
{$ENDIF}
{$POINTERMATH ON}

interface

uses
  SysUtils;

const
  LZ0_VERSION = '0.9.0';
  LZ0_CONTAINER_HDR_SIZE = 8;
  LZ0_MAX_ELIAS = 1 shl 30;
  LZ0_DEFAULT_MAX_OUT = 64 * 1024 * 1024;

type
  ELz0Error = class(Exception);

  { Byte array alias compatible across FPC and Delphi versions. }
  TLz0Bytes = TBytes;

{ Zero-allocation raw LZ0 v0.1 decoder.
  Returns decoded byte count (>= 1) on success, or -1 on any error
  (null pointers, non-positive sizes, truncated input, Elias >= 2^30,
  invalid offset, output overflow, or missing EOF). }
function Lz0DecompressRawBuf(InBuf: PByte; InSize: SizeInt;
  OutBuf: PByte; OutMax: SizeInt): SizeInt;

{ Reads the 8-byte 'LZ01' + uint32 LE uncompressed size container header.
  Returns True on valid header (PayloadSize >= 0), False otherwise. }
function Lz0ContainerUncompressedSize(InBuf: PByte; InSize: SizeInt;
  out UncompressedSize: UInt32): Boolean;

{ Zero-allocation LZ01 container decoder.
  Handles uncompressed_size = 0 (empty payload -> returns 0; OutBuf may be nil).
  Returns decoded byte count (>= 0) on success, or -1 on error. }
function Lz0DecompressContainerBuf(InBuf: PByte; InSize: SizeInt;
  OutBuf: PByte; OutMax: SizeInt): Int64;

{ High-level managed decoders (raise ELz0Error on invalid input or MaxOut exceeded). }
function Lz0DecodeRaw(const Data: TBytes;
  MaxOut: SizeInt = LZ0_DEFAULT_MAX_OUT): TBytes;
function Lz0DecodeContainer(const Data: TBytes;
  MaxOut: SizeInt = LZ0_DEFAULT_MAX_OUT): TBytes;
function Lz0Decode(const Data: TBytes;
  MaxOut: SizeInt = LZ0_DEFAULT_MAX_OUT): TBytes;

{ High-level managed encoders (Level 1..9; default 6).
  Lz0EncodeRaw rejects empty Data with ELz0Error; Lz0EncodeContainer emits
  the 8-byte empty LZ01 header for empty Data. }
function Lz0EncodeRaw(const Data: TBytes; Level: Integer = 6): TBytes;
function Lz0EncodeContainer(const Data: TBytes; Level: Integer = 6): TBytes;
function Lz0Encode(const Data: TBytes; Raw: Boolean = False;
  Level: Integer = 6): TBytes;

implementation

type
  TBitReader = record
    InPtr: PByte;
    InEnd: PByte;
    Bits: Byte;
  end;

  TBitWriter = record
    Buf: TBytes;
    Len: SizeInt;
    CtrlPos: SizeInt;
    Mask: Byte;
  end;

  TPrevKind = (pkNone, pkLit, pkLast, pkNew);

const
  LEVEL_MAX_CHAIN: array[1..9] of Integer = (
    16, 32, 64, 128, 192, 256, 512, 768, 1024
  );

{ ------------------------- Low-level BitReader ------------------------- }

function BrReadByte(var R: TBitReader; out B: Byte): Boolean; inline;
begin
  if R.InPtr >= R.InEnd then
  begin
    B := 0;
    Exit(False);
  end;
  B := R.InPtr^;
  Inc(R.InPtr);
  Result := True;
end;

function BrReadBit(var R: TBitReader; out Bit: Integer): Boolean; inline;
var
  Shifted: Integer;
  B: Byte;
begin
  Shifted := Integer(R.Bits) shl 1;
  if (Shifted and $FF) = 0 then
  begin
    if not BrReadByte(R, B) then
    begin
      Bit := 0;
      Exit(False);
    end;
    Bit := (B shr 7) and 1;
    R.Bits := Byte(((B shl 1) or 1) and $FF);
  end
  else
  begin
    Bit := (R.Bits shr 7) and 1;
    R.Bits := Byte(Shifted and $FF);
  end;
  Result := True;
end;

function BrReadElias(var R: TBitReader; Inverted: Integer;
  out Value: SizeInt): Boolean;
var
  V, B, P: Integer;
begin
  V := 1;
  while True do
  begin
    if not BrReadBit(R, B) then
    begin
      Value := 0;
      Exit(False);
    end;
    if B <> 0 then
      Break;
    if not BrReadBit(R, P) then
    begin
      Value := 0;
      Exit(False);
    end;
    if V >= (LZ0_MAX_ELIAS shr 1) then
    begin
      Value := 0;
      Exit(False);
    end;
    V := (V shl 1) or (P xor Inverted);
  end;
  Value := V;
  Result := True;
end;

function BrReadLenNew(var R: TBitReader; out Len: SizeInt): Boolean;
var
  B0, B1, B2, X: Integer;
  Tail: SizeInt;
begin
  if (not BrReadBit(R, B2)) or (not BrReadBit(R, B1)) or
     (not BrReadBit(R, B0)) then
  begin
    Len := 0;
    Exit(False);
  end;
  X := (B2 shl 2) or (B1 shl 1) or B0;
  if X < 7 then
  begin
    Len := X + 2;
    Exit(True);
  end;
  if not BrReadElias(R, 0, Tail) then
  begin
    Len := 0;
    Exit(False);
  end;
  Len := Tail + 8;
  Result := True;
end;

function CopyMatchExact(OutStart: PByte; var OutPtr: PByte; OutEnd: PByte;
  Offset, Len: SizeInt): Boolean; inline;
var
  Src: PByte;
  I: SizeInt;
begin
  if (Offset < 1) or (Offset > (OutPtr - OutStart)) then
    Exit(False);
  if Len > (OutEnd - OutPtr) then
    Exit(False);
  Src := OutPtr - Offset;
  for I := 0 to Len - 1 do
  begin
    OutPtr^ := Src^;
    Inc(OutPtr);
    Inc(Src);
  end;
  Result := True;
end;

function Lz0DecompressRawBuf(InBuf: PByte; InSize: SizeInt;
  OutBuf: PByte; OutMax: SizeInt): SizeInt;
var
  R: TBitReader;
  OutPtr, OutEnd: PByte;
  LastOffset, Len, Msb, Off: SizeInt;
  Lsb: Byte;
  Bit: Integer;
  InNew: Boolean;
begin
  if (InBuf = nil) or (OutBuf = nil) or (InSize <= 0) or (OutMax <= 0) then
    Exit(-1);

  R.InPtr := InBuf;
  R.InEnd := InBuf + InSize;
  R.Bits := $80;

  OutPtr := OutBuf;
  OutEnd := OutBuf + OutMax;
  LastOffset := 1;

  while True do
  begin
    { LiteralRun (leading bit 0 is omitted on the very first run) }
    if not BrReadElias(R, 0, Len) then
      Exit(-1);
    if Len > (OutEnd - OutPtr) then
      Exit(-1);
    if Len > (R.InEnd - R.InPtr) then
      Exit(-1);
    Move(R.InPtr^, OutPtr^, Len);
    Inc(R.InPtr, Len);
    Inc(OutPtr, Len);

    if not BrReadBit(R, Bit) then
      Exit(-1);
    InNew := (Bit <> 0);

    if not InNew then
    begin
      if not BrReadElias(R, 0, Len) then
        Exit(-1);
      if not CopyMatchExact(OutBuf, OutPtr, OutEnd, LastOffset, Len) then
        Exit(-1);
      if not BrReadBit(R, Bit) then
        Exit(-1);
      InNew := (Bit <> 0);
    end;

    while InNew do
    begin
      if not BrReadBit(R, Bit) then
        Exit(-1);
      if Bit = 0 then
        Exit(OutPtr - OutBuf);
      if not BrReadElias(R, 1, Msb) then
        Exit(-1);
      if not BrReadByte(R, Lsb) then
        Exit(-1);
      if Msb > (High(SizeInt) shr 8) then
        Exit(-1);
      Off := (Msb shl 8) - SizeInt(Lsb);
      if (Off < 1) or (Off > (OutPtr - OutBuf)) then
        Exit(-1);
      LastOffset := Off;
      if not BrReadLenNew(R, Len) then
        Exit(-1);
      if not CopyMatchExact(OutBuf, OutPtr, OutEnd, LastOffset, Len) then
        Exit(-1);
      if not BrReadBit(R, Bit) then
        Exit(-1);
      InNew := (Bit <> 0);
    end;
  end;
end;

function Lz0ContainerUncompressedSize(InBuf: PByte; InSize: SizeInt;
  out UncompressedSize: UInt32): Boolean;
begin
  UncompressedSize := 0;
  if (InBuf = nil) or (InSize < LZ0_CONTAINER_HDR_SIZE) then
    Exit(False);
  if (InBuf[0] <> Ord('L')) or (InBuf[1] <> Ord('Z')) or
     (InBuf[2] <> Ord('0')) or (InBuf[3] <> Ord('1')) then
    Exit(False);
  UncompressedSize := UInt32(InBuf[4]) or
                      (UInt32(InBuf[5]) shl 8) or
                      (UInt32(InBuf[6]) shl 16) or
                      (UInt32(InBuf[7]) shl 24);
  Result := True;
end;

function Lz0DecompressContainerBuf(InBuf: PByte; InSize: SizeInt;
  OutBuf: PByte; OutMax: SizeInt): Int64;
var
  Expected: UInt32;
  PayloadSize, Got: SizeInt;
begin
  if not Lz0ContainerUncompressedSize(InBuf, InSize, Expected) then
    Exit(-1);
  if Int64(Expected) > Int64(OutMax) then
    Exit(-1);
  PayloadSize := InSize - LZ0_CONTAINER_HDR_SIZE;
  if Expected = 0 then
  begin
    if PayloadSize <> 0 then
      Exit(-1);
    Exit(0);
  end;
  if (OutBuf = nil) or (PayloadSize <= 0) then
    Exit(-1);
  Got := Lz0DecompressRawBuf(InBuf + LZ0_CONTAINER_HDR_SIZE, PayloadSize,
                             OutBuf, SizeInt(Expected));
  if (Got < 0) or (Int64(Got) <> Int64(Expected)) then
    Exit(-1);
  Result := Int64(Got);
end;

{ ------------------------- Managed Decoders ------------------------- }

procedure GrowOutput(var OutBuf: TBytes; Needed, MaxOut: SizeInt);
var
  NewCap: SizeInt;
begin
  if Needed <= Length(OutBuf) then
    Exit;
  NewCap := Length(OutBuf);
  if NewCap < 256 then
    NewCap := 256;
  while NewCap < Needed do
  begin
    if NewCap >= (MaxOut shr 1) then
    begin
      NewCap := MaxOut;
      Break;
    end;
    NewCap := NewCap shl 1;
  end;
  if NewCap > MaxOut then
    NewCap := MaxOut;
  SetLength(OutBuf, NewCap);
end;

function CopyMatchGrow(var OutBuf: TBytes; var OutPos: SizeInt;
  MaxOut, Offset, Len: SizeInt): Boolean;
var
  SrcPos, I: SizeInt;
begin
  if (Offset < 1) or (Offset > OutPos) then
    Exit(False);
  if Len > (MaxOut - OutPos) then
    Exit(False);
  GrowOutput(OutBuf, OutPos + Len, MaxOut);
  SrcPos := OutPos - Offset;
  for I := 0 to Len - 1 do
  begin
    OutBuf[OutPos] := OutBuf[SrcPos];
    Inc(OutPos);
    Inc(SrcPos);
  end;
  Result := True;
end;

function Lz0DecodeRaw(const Data: TBytes; MaxOut: SizeInt): TBytes;
var
  R: TBitReader;
  OutBuf: TBytes;
  OutPos, InitCap, LastOffset, Len, Msb, Off: SizeInt;
  Lsb: Byte;
  Bit: Integer;
  InNew: Boolean;
begin
  if Length(Data) = 0 then
    raise ELz0Error.Create('LZ0: empty raw input');
  if MaxOut <= 0 then
    raise ELz0Error.Create('LZ0: non-positive MaxOut');

  InitCap := Length(Data) * 2;
  if InitCap < 256 then
    InitCap := 256;
  if InitCap > MaxOut then
    InitCap := MaxOut;
  OutBuf := nil;
  SetLength(OutBuf, InitCap);

  R.InPtr := @Data[0];
  R.InEnd := @Data[0] + Length(Data);
  R.Bits := $80;

  OutPos := 0;
  LastOffset := 1;

  while True do
  begin
    if not BrReadElias(R, 0, Len) then
      raise ELz0Error.Create('LZ0: corrupt or truncated LiteralRun length');
    if Len > (MaxOut - OutPos) then
      raise ELz0Error.Create('LZ0: LiteralRun exceeds MaxOut');
    if Len > (R.InEnd - R.InPtr) then
      raise ELz0Error.Create('LZ0: truncated LiteralRun payload');
    GrowOutput(OutBuf, OutPos + Len, MaxOut);
    Move(R.InPtr^, OutBuf[OutPos], Len);
    Inc(R.InPtr, Len);
    Inc(OutPos, Len);

    if not BrReadBit(R, Bit) then
      raise ELz0Error.Create('LZ0: truncated LiteralRun terminator');
    InNew := (Bit <> 0);

    if not InNew then
    begin
      if not BrReadElias(R, 0, Len) then
        raise ELz0Error.Create('LZ0: corrupt or truncated MatchLast length');
      if not CopyMatchGrow(OutBuf, OutPos, MaxOut, LastOffset, Len) then
        raise ELz0Error.Create('LZ0: invalid MatchLast copy');
      if not BrReadBit(R, Bit) then
        raise ELz0Error.Create('LZ0: truncated MatchLast terminator');
      InNew := (Bit <> 0);
    end;

    while InNew do
    begin
      if not BrReadBit(R, Bit) then
        raise ELz0Error.Create('LZ0: truncated EOF/MatchNew decision bit');
      if Bit = 0 then
      begin
        SetLength(OutBuf, OutPos);
        Exit(OutBuf);
      end;
      if not BrReadElias(R, 1, Msb) then
        raise ELz0Error.Create('LZ0: corrupt or truncated offset MSB');
      if not BrReadByte(R, Lsb) then
        raise ELz0Error.Create('LZ0: truncated offset LSB');
      if Msb > (High(SizeInt) shr 8) then
        raise ELz0Error.Create('LZ0: offset overflow');
      Off := (Msb shl 8) - SizeInt(Lsb);
      if (Off < 1) or (Off > OutPos) then
        raise ELz0Error.Create('LZ0: invalid match offset');
      LastOffset := Off;
      if not BrReadLenNew(R, Len) then
        raise ELz0Error.Create('LZ0: corrupt or truncated MatchNew length');
      if not CopyMatchGrow(OutBuf, OutPos, MaxOut, LastOffset, Len) then
        raise ELz0Error.Create('LZ0: invalid MatchNew copy');
      if not BrReadBit(R, Bit) then
        raise ELz0Error.Create('LZ0: truncated MatchNew terminator');
      InNew := (Bit <> 0);
    end;
  end;
end;

function Lz0DecodeContainer(const Data: TBytes; MaxOut: SizeInt): TBytes;
var
  Expected: UInt32;
  Got: Int64;
begin
  Result := nil;
  if Length(Data) < LZ0_CONTAINER_HDR_SIZE then
    raise ELz0Error.Create('LZ0: invalid LZ01 container header');
  if not Lz0ContainerUncompressedSize(@Data[0], Length(Data), Expected) then
    raise ELz0Error.Create('LZ0: invalid LZ01 container magic');
  if Int64(Expected) > Int64(MaxOut) then
    raise ELz0Error.CreateFmt('LZ0: container size %u exceeds MaxOut %d',
                              [Expected, MaxOut]);
  if Expected = 0 then
  begin
    if Length(Data) <> LZ0_CONTAINER_HDR_SIZE then
      raise ELz0Error.Create('LZ0: non-empty payload in zero-size container');
    Exit;
  end;
  SetLength(Result, Expected);
  Got := Lz0DecompressContainerBuf(@Data[0], Length(Data), @Result[0],
                                   SizeInt(Expected));
  if Got <> Int64(Expected) then
    raise ELz0Error.Create('LZ0: corrupt or truncated LZ01 stream');
end;

function Lz0Decode(const Data: TBytes; MaxOut: SizeInt): TBytes;
var
  Dummy: UInt32;
begin
  if (Length(Data) >= LZ0_CONTAINER_HDR_SIZE) and
     Lz0ContainerUncompressedSize(@Data[0], Length(Data), Dummy) then
    Result := Lz0DecodeContainer(Data, MaxOut)
  else
    Result := Lz0DecodeRaw(Data, MaxOut);
end;

{ ------------------------- Encoder ------------------------- }

procedure BwInit(var W: TBitWriter; InitCap: SizeInt);
begin
  if InitCap < 64 then
    InitCap := 64;
  W.Buf := nil;
  SetLength(W.Buf, InitCap);
  W.Len := 0;
  W.CtrlPos := -1;
  W.Mask := 0;
end;

procedure BwEnsure(var W: TBitWriter; Extra: SizeInt); inline;
var
  NewCap: SizeInt;
begin
  if W.Len + Extra <= Length(W.Buf) then
    Exit;
  NewCap := Length(W.Buf);
  if NewCap < 64 then
    NewCap := 64;
  while NewCap < W.Len + Extra do
    NewCap := NewCap shl 1;
  SetLength(W.Buf, NewCap);
end;

procedure BwWriteBit(var W: TBitWriter; Bit: Integer); inline;
begin
  if W.Mask = 0 then
  begin
    BwEnsure(W, 1);
    W.CtrlPos := W.Len;
    W.Buf[W.Len] := 0;
    Inc(W.Len);
    W.Mask := 128;
  end;
  if Bit <> 0 then
    W.Buf[W.CtrlPos] := W.Buf[W.CtrlPos] or W.Mask;
  W.Mask := W.Mask shr 1;
end;

procedure BwWriteByte(var W: TBitWriter; B: Byte); inline;
begin
  BwEnsure(W, 1);
  W.Buf[W.Len] := B;
  Inc(W.Len);
end;

procedure BwWriteBytes(var W: TBitWriter; Src: PByte; Count: SizeInt); inline;
begin
  if Count <= 0 then
    Exit;
  BwEnsure(W, Count);
  Move(Src^, W.Buf[W.Len], Count);
  Inc(W.Len, Count);
end;

function BitLength(V: SizeInt): Integer; inline;
var
  K: Integer;
  T: SizeInt;
begin
  K := 0;
  T := V;
  while T > 0 do
  begin
    Inc(K);
    T := T shr 1;
  end;
  Result := K;
end;

procedure BwWriteElias(var W: TBitWriter; Value: SizeInt; Inverted: Integer);
var
  K, Shift: Integer;
begin
  if (Value < 1) or (Value >= LZ0_MAX_ELIAS) then
    raise ELz0Error.Create('LZ0: Elias value out of range');
  K := BitLength(Value) - 1;
  for Shift := K - 1 downto 0 do
  begin
    BwWriteBit(W, 0);
    BwWriteBit(W, ((Integer(Value shr Shift)) and 1) xor Inverted);
  end;
  BwWriteBit(W, 1);
end;

procedure BwWriteLenNew(var W: TBitWriter; Len: SizeInt);
var
  V, X: SizeInt;
begin
  V := Len - 1;
  if V <= 7 then
  begin
    X := V - 1;
    BwWriteBit(W, Integer((X shr 2) and 1));
    BwWriteBit(W, Integer((X shr 1) and 1));
    BwWriteBit(W, Integer(X and 1));
  end
  else
  begin
    BwWriteBit(W, 1);
    BwWriteBit(W, 1);
    BwWriteBit(W, 1);
    BwWriteElias(W, V - 7, 0);
  end;
end;

function Hash3Slot(P: PByte; HashMask, HashShift: UInt32): UInt32; inline;
var
  V: UInt32;
begin
  V := UInt32(P[0]) or (UInt32(P[1]) shl 8) or (UInt32(P[2]) shl 16);
  {$PUSH}{$R-}{$Q-}
  Result := ((V * UInt32($9E3779B1)) shr HashShift) and HashMask;
  {$POP}
end;

function Lz0EncodeRaw(const Data: TBytes; Level: Integer): TBytes;
var
  N, Pos, LitStart, LastOff, MaxTokLen: SizeInt;
  MaxChain: Integer;
  UseLazy, CanLast, UseLast: Boolean;
  HashBits: Integer;
  HashSize, HashMask, HashShift: UInt32;
  Heads, Prev: array of Int32;
  InPtr: PByte;
  W: TBitWriter;
  PrevKind: TPrevKind;
  BestLen, BestOff, LL, NextLen, NextOff, NextLL, Margin: SizeInt;
  P, EndIns: SizeInt;
  I: UInt32;

  procedure InsertPos(Idx: SizeInt); inline;
  var
    Slot: UInt32;
  begin
    if Idx + 3 <= N then
    begin
      Slot := Hash3Slot(InPtr + Idx, HashMask, HashShift);
      Prev[Idx] := Heads[Slot];
      Heads[Slot] := Int32(Idx);
    end;
  end;

  procedure FindMatch(Idx: SizeInt; out MatchLen, MatchOff: SizeInt);
  var
    Slot: UInt32;
    Cand, Chain: Int32;
    Limit, CurLen, Off: SizeInt;
    P0, C0: PByte;
  begin
    MatchLen := 0;
    MatchOff := 0;
    if Idx + 3 > N then
      Exit;
    Slot := Hash3Slot(InPtr + Idx, HashMask, HashShift);
    Cand := Heads[Slot];
    Limit := N - Idx;
    if Limit > MaxTokLen then
      Limit := MaxTokLen;
    P0 := InPtr + Idx;
    Chain := 0;
    while (Cand >= 0) and (Chain < MaxChain) do
    begin
      C0 := InPtr + Cand;
      if (MatchLen > 0) and (C0[MatchLen] <> P0[MatchLen]) then
      begin
        Cand := Prev[Cand];
        Inc(Chain);
        Continue;
      end;
      if (C0[0] = P0[0]) and (C0[1] = P0[1]) and (C0[2] = P0[2]) then
      begin
        CurLen := 3;
        while (CurLen < Limit) and (C0[CurLen] = P0[CurLen]) do
          Inc(CurLen);
        if CurLen > MatchLen then
        begin
          Off := Idx - SizeInt(Cand);
          if (((Off - 1) shr 8) + 1) < LZ0_MAX_ELIAS then
          begin
            MatchLen := CurLen;
            MatchOff := Off;
            if MatchLen >= Limit then
              Break;
          end;
        end;
      end;
      Cand := Prev[Cand];
      Inc(Chain);
    end;
  end;

  function LastMatchLen(Idx, Off: SizeInt): SizeInt; inline;
  var
    Limit, CurLen: SizeInt;
    P0, C0: PByte;
  begin
    if (Off < 1) or (Off > Idx) then
      Exit(0);
    P0 := InPtr + Idx;
    C0 := P0 - Off;
    Limit := N - Idx;
    if Limit > MaxTokLen then
      Limit := MaxTokLen;
    CurLen := 0;
    while (CurLen < Limit) and (C0[CurLen] = P0[CurLen]) do
      Inc(CurLen);
    Result := CurLen;
  end;

  procedure EmitLit(StartIdx, EndIdx: SizeInt);
  var
    Chunk: SizeInt;
  begin
    while StartIdx < EndIdx do
    begin
      Chunk := EndIdx - StartIdx;
      if Chunk > MaxTokLen then
        Chunk := MaxTokLen;
      if PrevKind <> pkNone then
        BwWriteBit(W, 0);
      BwWriteElias(W, Chunk, 0);
      BwWriteBytes(W, InPtr + StartIdx, Chunk);
      PrevKind := pkLit;
      Inc(StartIdx, Chunk);
    end;
  end;

begin
  if (Level < 1) or (Level > 9) then
    raise ELz0Error.CreateFmt('LZ0: compression level must be in 1..9 (got %d)',
                              [Level]);
  N := Length(Data);
  if N = 0 then
    raise ELz0Error.Create('LZ0: cannot encode empty raw stream');

  MaxChain := LEVEL_MAX_CHAIN[Level];
  UseLazy := Level >= 2;
  MaxTokLen := LZ0_MAX_ELIAS - 1;

  HashBits := 12;
  while (HashBits < 17) and ((SizeInt(1) shl HashBits) < N) do
    Inc(HashBits);
  HashSize := UInt32(1) shl HashBits;
  HashMask := HashSize - 1;
  HashShift := UInt32(32 - HashBits);

  Heads := nil;
  Prev := nil;
  SetLength(Heads, HashSize);
  for I := 0 to HashSize - 1 do
    Heads[I] := -1;
  SetLength(Prev, N);
  for P := 0 to N - 1 do
    Prev[P] := -1;

  InPtr := @Data[0];
  BwInit(W, N + 16);
  LastOff := 1;
  Pos := 0;
  LitStart := 0;
  PrevKind := pkNone;

  while Pos < N do
  begin
    FindMatch(Pos, BestLen, BestOff);
    LL := LastMatchLen(Pos, LastOff);
    CanLast := (PrevKind = pkLit) or (LitStart < Pos);
    UseLast := False;

    if CanLast and (LL >= 1) and ((BestLen < 3) or (LL >= BestLen - 1)) then
    begin
      BestLen := LL;
      BestOff := LastOff;
      UseLast := True;
    end
    else if (not CanLast) and (LL >= 2) and ((LL >= 3) or (LastOff <= 256)) and
            (LL >= BestLen) then
    begin
      BestLen := LL;
      BestOff := LastOff;
    end;

    if (BestLen < 2) and (not UseLast) then
    begin
      InsertPos(Pos);
      Inc(Pos);
      Continue;
    end;

    InsertPos(Pos);
    if UseLazy and (Pos + 1 < N) and not (UseLast and (BestLen = 1)) then
    begin
      FindMatch(Pos + 1, NextLen, NextOff);
      NextLL := LastMatchLen(Pos + 1, LastOff);
      if (NextLL >= 1) and ((NextLen < 3) or (NextLL >= NextLen - 1)) then
      begin
        if UseLast then
          Margin := 1
        else
          Margin := 0;
        if NextLL > BestLen + Margin then
        begin
          Inc(Pos);
          Continue;
        end;
      end
      else
      begin
        if UseLast then
          Margin := 2
        else
          Margin := 1;
        if NextLen > BestLen + Margin then
        begin
          Inc(Pos);
          Continue;
        end;
      end;
    end;

    if LitStart < Pos then
      EmitLit(LitStart, Pos);

    if UseLast and (PrevKind = pkLit) then
    begin
      BwWriteBit(W, 0);
      BwWriteElias(W, BestLen, 0);
      PrevKind := pkLast;
    end
    else
    begin
      BwWriteBit(W, 1);
      BwWriteBit(W, 1);
      BwWriteElias(W, ((BestOff - 1) shr 8) + 1, 1);
      BwWriteByte(W, Byte(255 - ((BestOff - 1) and 255)));
      BwWriteLenNew(W, BestLen);
      LastOff := BestOff;
      PrevKind := pkNew;
    end;

    EndIns := Pos + BestLen;
    for P := Pos + 1 to EndIns - 1 do
      InsertPos(P);
    Pos := EndIns;
    LitStart := Pos;
  end;

  if LitStart < Pos then
    EmitLit(LitStart, Pos);
  BwWriteBit(W, 1);
  BwWriteBit(W, 0);

  Result := W.Buf;
  SetLength(Result, W.Len);
end;

function Lz0EncodeContainer(const Data: TBytes; Level: Integer): TBytes;
var
  N: Int64;
  Payload: TBytes;
  U32: UInt32;
begin
  if (Level < 1) or (Level > 9) then
    raise ELz0Error.CreateFmt('LZ0: compression level must be in 1..9 (got %d)',
                              [Level]);
  N := Int64(Length(Data));
  if N > Int64(High(UInt32)) then
    raise ELz0Error.Create('LZ0: input size exceeds LZ01 32-bit limit');

  Result := nil;
  if N = 0 then
  begin
    SetLength(Result, LZ0_CONTAINER_HDR_SIZE);
    Result[0] := Ord('L');
    Result[1] := Ord('Z');
    Result[2] := Ord('0');
    Result[3] := Ord('1');
    Result[4] := 0;
    Result[5] := 0;
    Result[6] := 0;
    Result[7] := 0;
    Exit;
  end;

  Payload := Lz0EncodeRaw(Data, Level);
  SetLength(Result, LZ0_CONTAINER_HDR_SIZE + Length(Payload));
  Result[0] := Ord('L');
  Result[1] := Ord('Z');
  Result[2] := Ord('0');
  Result[3] := Ord('1');
  U32 := UInt32(N);
  Result[4] := Byte(U32 and $FF);
  Result[5] := Byte((U32 shr 8) and $FF);
  Result[6] := Byte((U32 shr 16) and $FF);
  Result[7] := Byte((U32 shr 24) and $FF);
  Move(Payload[0], Result[LZ0_CONTAINER_HDR_SIZE], Length(Payload));
end;

function Lz0Encode(const Data: TBytes; Raw: Boolean; Level: Integer): TBytes;
begin
  if Raw then
    Result := Lz0EncodeRaw(Data, Level)
  else
    Result := Lz0EncodeContainer(Data, Level);
end;

end.

