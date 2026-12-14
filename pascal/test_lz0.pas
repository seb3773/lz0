{
  test_lz0.pas - Comprehensive unit, security, and differential tests for lz0.pas.
}
program test_lz0;

{$IFDEF FPC}
  {$MODE OBJFPC}{$H+}
{$ENDIF}
{$POINTERMATH ON}

uses
  SysUtils, lz0;

function ReadAll(const Path: string): TBytes;
var
  F: file;
  Sz: Int64;
begin
  Result := nil;
  AssignFile(F, Path);
  FileMode := 0;
  Reset(F, 1);
  try
    Sz := FileSize(F);
    SetLength(Result, Sz);
    if Sz > 0 then
      BlockRead(F, Result[0], Sz);
  finally
    CloseFile(F);
  end;
end;

procedure WriteAll(const Path: string; const Data: TBytes);
var
  F: file;
begin
  AssignFile(F, Path);
  Rewrite(F, 1);
  try
    if Length(Data) > 0 then
      BlockWrite(F, Data[0], Length(Data));
  finally
    CloseFile(F);
  end;
end;

function BytesEqual(const A, B: TBytes): Boolean;
var
  I: SizeInt;
begin
  if Length(A) <> Length(B) then
    Exit(False);
  for I := 0 to Length(A) - 1 do
    if A[I] <> B[I] then
      Exit(False);
  Result := True;
end;

procedure AssertTrue(Cond: Boolean; const Msg: string);
begin
  if not Cond then
  begin
    WriteLn(StdErr, 'FAIL: ', Msg);
    Halt(1);
  end;
end;

procedure PackEliasBits(BitsCount: Integer; BitVal: Integer; out Raw: TBytes);
var
  TotalBits, NBytes, I, ByteIdx, BitIdx: Integer;
  procedure PutBit(B: Integer);
  begin
    if B <> 0 then
      Raw[ByteIdx] := Raw[ByteIdx] or Byte(1 shl (7 - BitIdx));
    Inc(BitIdx);
    if BitIdx = 8 then
    begin
      BitIdx := 0;
      Inc(ByteIdx);
    end;
  end;
begin
  { Encode a 1-byte literal header whose Elias length takes BitsCount pairs
    followed by stop bit 1, optional payload, then immediate EOF (1, 0). }
  TotalBits := (BitsCount * 2 + 1) + 2;
  NBytes := (TotalBits + 7) div 8;
  Raw := nil;
  SetLength(Raw, NBytes);
  FillChar(Raw[0], NBytes, 0);
  ByteIdx := 0;
  BitIdx := 0;
  for I := 1 to BitsCount do
  begin
    PutBit(0);
    PutBit(BitVal);
  end;
  PutBit(1);
  PutBit(1);
  PutBit(0);
end;

procedure TestGoldenVectors;
const
  Names: array[0..6] of string = (
    'onebyte', 'literals', 'overlap', 'mixed', 'matchlast', 'matchnew', 'eof_after_lit'
  );
var
  I, Lvl: Integer;
  BinData, RawData, ContData, OutBuf, EncC, EncR: TBytes;
  Got: SizeInt;
  Got64: Int64;
  U32: UInt32;
  EmptyCont: TBytes;
begin
  EmptyCont := ReadAll('tests/vectors/empty.lz0');
  AssertTrue(Length(EmptyCont) = 8, 'empty.lz0 size');
  AssertTrue(Lz0ContainerUncompressedSize(@EmptyCont[0], Length(EmptyCont), U32), 'empty hdr');
  AssertTrue(U32 = 0, 'empty hdr size=0');
  AssertTrue(Lz0DecompressContainerBuf(@EmptyCont[0], Length(EmptyCont), nil, 0) = 0, 'empty zero-alloc');
  AssertTrue(Length(Lz0Decode(EmptyCont)) = 0, 'empty managed decode');

  for I := Low(Names) to High(Names) do
  begin
    BinData := ReadAll('tests/vectors/' + Names[I] + '.bin');
    RawData := ReadAll('tests/vectors/' + Names[I] + '.lz0raw');
    ContData := ReadAll('tests/vectors/' + Names[I] + '.lz0');

    OutBuf := nil;
    SetLength(OutBuf, Length(BinData));
    Got := Lz0DecompressRawBuf(@RawData[0], Length(RawData), @OutBuf[0], Length(OutBuf));
    AssertTrue(Got = Length(BinData), 'raw buf len ' + Names[I]);
    AssertTrue(BytesEqual(OutBuf, BinData), 'raw buf eq ' + Names[I]);

    FillChar(OutBuf[0], Length(OutBuf), 0);
    Got64 := Lz0DecompressContainerBuf(@ContData[0], Length(ContData), @OutBuf[0], Length(OutBuf));
    AssertTrue(Got64 = Length(BinData), 'cont buf len ' + Names[I]);
    AssertTrue(BytesEqual(OutBuf, BinData), 'cont buf eq ' + Names[I]);

    AssertTrue(BytesEqual(Lz0DecodeRaw(RawData), BinData), 'managed decode raw ' + Names[I]);
    AssertTrue(BytesEqual(Lz0Decode(ContData), BinData), 'managed decode cont ' + Names[I]);
    AssertTrue(BytesEqual(Lz0Decode(RawData), BinData), 'managed autodetect raw ' + Names[I]);

    for Lvl := 1 to 9 do
    begin
      if (Lvl <> 1) and (Lvl <> 6) and (Lvl <> 9) then
        Continue;
      EncC := Lz0Encode(BinData, False, Lvl);
      EncR := Lz0Encode(BinData, True, Lvl);
      AssertTrue(BytesEqual(Lz0Decode(EncC), BinData), 'roundtrip cont ' + Names[I]);
      AssertTrue(BytesEqual(Lz0DecodeRaw(EncR), BinData), 'roundtrip raw ' + Names[I]);
    end;
  end;
  WriteLn('golden vectors (decode + encode L1/L6/L9): OK');
end;

procedure TestMalformedAndLimits;
var
  MixedRaw, EmptyB, Trunc, ZeroFlood, DummyOut, OkBits, BadBits: TBytes;
  I: SizeInt;
  Raised: Boolean;
  Got: SizeInt;
begin
  EmptyB := nil;
  DummyOut := nil;
  SetLength(DummyOut, 64);

  { Zero-alloc raw checks }
  AssertTrue(Lz0DecompressRawBuf(nil, 10, @DummyOut[0], 64) = -1, 'nil inbuf');
  AssertTrue(Lz0DecompressRawBuf(@DummyOut[0], 0, @DummyOut[0], 64) = -1, 'zero insize');
  AssertTrue(Lz0DecompressRawBuf(@DummyOut[0], 10, nil, 64) = -1, 'nil outbuf');
  AssertTrue(Lz0DecompressRawBuf(@DummyOut[0], 10, @DummyOut[0], 0) = -1, 'zero outmax');

  MixedRaw := ReadAll('tests/vectors/mixed.lz0raw');
  for I := 1 to Length(MixedRaw) - 1 do
  begin
    Trunc := Copy(MixedRaw, 0, I);
    AssertTrue(Lz0DecompressRawBuf(@Trunc[0], Length(Trunc), @DummyOut[0], 64) = -1,
               'trunc raw buf');
    Raised := False;
    try
      Lz0DecodeRaw(Trunc);
    except
      on ELz0Error do Raised := True;
    end;
    AssertTrue(Raised, 'trunc managed raises');
  end;

  { Zero flood -> Elias overflow }
  ZeroFlood := nil;
  SetLength(ZeroFlood, 64);
  FillChar(ZeroFlood[0], 64, 0);
  AssertTrue(Lz0DecompressRawBuf(@ZeroFlood[0], 64, @DummyOut[0], 64) = -1, 'zero flood buf');

  { Exact Elias 2^30 boundary: 2^30 - 1 (29 pairs -> 0x3fffffff) would exceed OutMax
    after header, while 30 pairs (2^30) MUST fail with Elias overflow even before OutMax.
    Verify on a huge DummyOut=nil? No, test Lz0DecodeRaw where OutMax = 2^30-1 fails on payload,
    Wait: 29 pairs = 0x3fffffff < 2^30 triggers truncated payload (not Elias overflow) if input is short;
    check specifically that 30 pairs triggers -1 cleanly and 29 pairs in MatchLast/New stays valid! }
  PackEliasBits(30, 0, BadBits);
  AssertTrue(Lz0DecompressRawBuf(@BadBits[0], Length(BadBits), @DummyOut[0], 64) = -1, '2^30 bad');
  PackEliasBits(29, 1, OkBits);
  { 29 pairs = 0x3fffffff literal len fails cleanly on missing payload, never integer overflow }
  Got := Lz0DecompressRawBuf(@OkBits[0], Length(OkBits), @DummyOut[0], 64);
  AssertTrue(Got = -1, '2^30-1 cleanly bounded');

  { Empty raw encode must raise; empty container encode must return 8-byte LZ01 }
  AssertTrue(Length(Lz0Encode(EmptyB)) = 8, 'empty encode container');
  Raised := False;
  try
    Lz0EncodeRaw(EmptyB);
  except
    on ELz0Error do Raised := True;
  end;
  AssertTrue(Raised, 'empty raw encode raises');

  { Invalid level }
  Raised := False;
  try
    Lz0Encode(MixedRaw, False, 10);
  except
    on ELz0Error do Raised := True;
  end;
  AssertTrue(Raised, 'bad level raises');

  WriteLn('malformed & bounds (2^30, truncation, errors): OK');
end;

procedure TestEdgeAndFuzz;
var
  Data, EncC, EncR, DecBuf: TBytes;
  Seed: UInt32;
  I, J, Sz, Alpha, Lvl: Integer;
  Got: SizeInt;
  Levels: array[0..2] of Integer = (1, 6, 9);

  function NextRand: UInt32;
  begin
    {$PUSH}{$R-}{$Q-}
    Seed := Seed * UInt32(1664525) + UInt32(1013904223);
    {$POP}
    Result := Seed;
  end;

begin
  { Edge 1: 4096-byte RLE }
  Data := nil;
  SetLength(Data, 4096);
  FillChar(Data[0], 4096, $41);
  for J := 0 to 2 do
  begin
    EncR := Lz0EncodeRaw(Data, Levels[J]);
    AssertTrue(Length(EncR) <= 10, 'RLE compactness');
    AssertTrue(BytesEqual(Lz0DecodeRaw(EncR), Data), 'RLE roundtrip');
  end;

  { Edge 2: Period 257 (crosses LSB/MSB boundary at offset 257) }
  SetLength(Data, 257 * 12);
  for I := 0 to High(Data) do
    Data[I] := Byte((I mod 257) and $FF);
  EncC := Lz0EncodeContainer(Data, 6);
  AssertTrue(BytesEqual(Lz0Decode(EncC), Data), 'period 257 roundtrip');

  { Edge 3: MatchLast length 1 exercise }
  SetLength(Data, 14);
  Move(PAnsiChar('ABCDXABCDYABCD')^, Data[0], 14);
  for J := 0 to 2 do
  begin
    EncR := Lz0EncodeRaw(Data, Levels[J]);
    AssertTrue(BytesEqual(Lz0DecodeRaw(EncR), Data), 'MatchLast-1 roundtrip');
  end;

  { 200 deterministic fuzz cases x 3 levels }
  Seed := $12345678;
  DecBuf := nil;
  for I := 1 to 200 do
  begin
    Sz := Integer(NextRand mod 512) + 1;
    Alpha := Integer(NextRand mod 63) + 2;
    SetLength(Data, Sz);
    for J := 0 to Sz - 1 do
      Data[J] := Byte(NextRand mod UInt32(Alpha));
    for J := 0 to 2 do
    begin
      Lvl := Levels[J];
      EncC := Lz0EncodeContainer(Data, Lvl);
      EncR := Lz0EncodeRaw(Data, Lvl);
      AssertTrue(BytesEqual(Lz0Decode(EncC), Data), 'fuzz cont');
      SetLength(DecBuf, Sz);
      Got := Lz0DecompressRawBuf(@EncR[0], Length(EncR), @DecBuf[0], Sz);
      AssertTrue((Got = Sz) and BytesEqual(DecBuf, Data), 'fuzz raw zero-alloc');
    end;
  end;
  WriteLn('edges + 200 deterministic fuzz x 3 levels: OK');
end;

procedure TestParityWithCCli;
const
  CorpusFiles: array[0..3] of string = (
    'bench/corpus/grammar.lsp',
    'bench/corpus/fields.c',
    'bench/corpus/cp.html',
    'bench/corpus/sum'
  );
  Engines: array[0..4] of string = ('fast', 'compact', 'tiny', 'ultra_tiny', 'min');
var
  CliBin, DecBin, TmpC, TmpPyPas, TmpDec: string;
  I, J, K: Integer;
  Orig, EncData, DecData: TBytes;
  Rc: LongInt;
  Levels: array[0..2] of string = ('-1', '-6', '-9');
  PasLevels: array[0..2] of Integer = (1, 6, 9);
begin
  CliBin := 'bin/lz0';
  DecBin := 'bin/lz0dec';
  if not FileExists(CliBin) then
  begin
    WriteLn('C CLI parity skipped (bin/lz0 not present)');
    Exit;
  end;

  TmpC := '/tmp/lz0_pas_c.lz0';
  TmpPyPas := '/tmp/lz0_pas_enc.lz0';
  TmpDec := '/tmp/lz0_pas_dec.bin';

  for I := Low(CorpusFiles) to High(CorpusFiles) do
  begin
    Orig := ReadAll(CorpusFiles[I]);

    { C -> Pascal }
    for J := 0 to 2 do
    begin
      Rc := ExecuteProcess(CliBin, ['c', '-f', '-q', Levels[J], CorpusFiles[I], TmpC]);
      AssertTrue(Rc = 0, 'C compress ' + CorpusFiles[I]);
      EncData := ReadAll(TmpC);
      DecData := Lz0Decode(EncData);
      AssertTrue(BytesEqual(DecData, Orig), 'C -> Pascal mismatch ' + CorpusFiles[I]);
    end;

    { Pascal -> C (lz0 -t + all 5 lz0dec engines) }
    for J := 0 to 2 do
    begin
      EncData := Lz0Encode(Orig, False, PasLevels[J]);
      AssertTrue(BytesEqual(Lz0Decode(EncData), Orig), 'Pascal self RT');
      WriteAll(TmpPyPas, EncData);
      Rc := ExecuteProcess(CliBin, ['-t', '-q', TmpPyPas]);
      AssertTrue(Rc = 0, 'bin/lz0 -t failed on Pascal output');
      if FileExists(DecBin) then
      begin
        for K := Low(Engines) to High(Engines) do
        begin
          Rc := ExecuteProcess(DecBin, ['-e', Engines[K], TmpPyPas, TmpDec]);
          AssertTrue(Rc = 0, 'lz0dec failed ' + Engines[K]);
          AssertTrue(BytesEqual(ReadAll(TmpDec), Orig), 'Pascal -> C engine ' + Engines[K]);
        end;
      end;
      WriteLn(Format('parity %-14s L%d: %6d -> %6d B (%.2f%%) OK',
                     [ExtractFileName(CorpusFiles[I]), PasLevels[J],
                      Length(Orig), Length(EncData) - 8,
                      100.0 * (Length(EncData) - 8) / Length(Orig)]));
    end;
  end;

  if FileExists(TmpC) then DeleteFile(TmpC);
  if FileExists(TmpPyPas) then DeleteFile(TmpPyPas);
  if FileExists(TmpDec) then DeleteFile(TmpDec);
end;

begin
  TestGoldenVectors;
  TestMalformedAndLimits;
  TestEdgeAndFuzz;
  TestParityWithCCli;
  WriteLn('ALL PASCAL TESTS PASSED');
end.

