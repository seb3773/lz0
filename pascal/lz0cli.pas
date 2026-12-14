{
  lz0cli.pas - Minimal command-line example using the pure-Pascal lz0 unit.

  Usage:
    lz0cli e [-1..-9] [--raw] <input> <output>   Compress file
    lz0cli d [--raw] <input> <output>            Decompress file
    lz0cli i <input>                             Inspect LZ01 header & verify
}
program lz0cli;

{$IFDEF FPC}
  {$MODE OBJFPC}{$H+}
{$ENDIF}

uses
  SysUtils, lz0;

function ReadFileBytes(const Path: string): TBytes;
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

procedure WriteFileBytes(const Path: string; const Data: TBytes);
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

procedure PrintUsage;
begin
  WriteLn(StdErr, 'Usage:');
  WriteLn(StdErr, '  lz0cli e [-1..-9] [--raw] <input> <output>');
  WriteLn(StdErr, '  lz0cli d [--raw] <input> <output>');
  WriteLn(StdErr, '  lz0cli i <input>');
end;

var
  Cmd, Arg, InPath, OutPath: string;
  RawMode: Boolean;
  Level, I: Integer;
  PosArgs: array[0..1] of string;
  NPos: Integer;
  Src, Dst: TBytes;
  USize: UInt32;
begin
  if ParamCount < 2 then
  begin
    PrintUsage;
    Halt(1);
  end;
  Cmd := ParamStr(1);
  RawMode := False;
  Level := 6;
  NPos := 0;
  for I := 2 to ParamCount do
  begin
    Arg := ParamStr(I);
    if Arg = '--raw' then
      RawMode := True
    else if (Length(Arg) = 2) and (Arg[1] = '-') and
            (Arg[2] >= '1') and (Arg[2] <= '9') then
      Level := Ord(Arg[2]) - Ord('0')
    else if NPos < 2 then
    begin
      PosArgs[NPos] := Arg;
      Inc(NPos);
    end
    else
    begin
      PrintUsage;
      Halt(1);
    end;
  end;

  try
    if (Cmd = 'e') and (NPos = 2) then
    begin
      InPath := PosArgs[0];
      OutPath := PosArgs[1];
      Src := ReadFileBytes(InPath);
      Dst := Lz0Encode(Src, RawMode, Level);
      WriteFileBytes(OutPath, Dst);
      if Length(Src) > 0 then
        WriteLn(Format('%s -> %s (%d -> %d B, %.2f%%)',
                       [InPath, OutPath, Length(Src), Length(Dst),
                        100.0 * Length(Dst) / Length(Src)]))
      else
        WriteLn(Format('%s -> %s (0 -> %d B)', [InPath, OutPath, Length(Dst)]));
    end
    else if (Cmd = 'd') and (NPos = 2) then
    begin
      InPath := PosArgs[0];
      OutPath := PosArgs[1];
      Src := ReadFileBytes(InPath);
      if RawMode then
        Dst := Lz0DecodeRaw(Src)
      else
        Dst := Lz0Decode(Src);
      WriteFileBytes(OutPath, Dst);
      WriteLn(Format('%s -> %s (%d -> %d B)', [InPath, OutPath, Length(Src), Length(Dst)]));
    end
    else if (Cmd = 'i') and (NPos = 1) then
    begin
      InPath := PosArgs[0];
      Src := ReadFileBytes(InPath);
      if (Length(Src) < LZ0_CONTAINER_HDR_SIZE) or
         (not Lz0ContainerUncompressedSize(@Src[0], Length(Src), USize)) then
      begin
        WriteLn(StdErr, 'error: not an LZ01 container');
        Halt(1);
      end;
      Dst := Lz0DecodeContainer(Src);
      if USize > 0 then
        WriteLn(Format('%s: LZ01  compressed=%d B  payload=%d B  uncompressed=%u B  ratio=%.2f%%',
                       [InPath, Length(Src), Length(Src) - LZ0_CONTAINER_HDR_SIZE,
                        USize, 100.0 * Length(Src) / USize]))
      else
        WriteLn(Format('%s: LZ01  compressed=%d B  uncompressed=0 B', [InPath, Length(Src)]));
    end
    else
    begin
      PrintUsage;
      Halt(1);
    end;
  except
    on E: Exception do
    begin
      WriteLn(StdErr, 'lz0cli error: ', E.Message);
      Halt(1);
    end;
  end;
end.

