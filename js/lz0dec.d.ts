export declare const ERROR_CODES: Readonly<{
  INVALID_ARGUMENT: "INVALID_ARGUMENT";
  OVERLAPPING_BUFFERS: "OVERLAPPING_BUFFERS";
  EMPTY_INPUT: "EMPTY_INPUT";
  EMPTY_OUTPUT: "EMPTY_OUTPUT";
  TRUNCATED_INPUT: "TRUNCATED_INPUT";
  INVALID_OFFSET: "INVALID_OFFSET";
  OUTPUT_TOO_SMALL: "OUTPUT_TOO_SMALL";
  LENGTH_OVERFLOW: "LENGTH_OVERFLOW";
  INVALID_CONTAINER: "INVALID_CONTAINER";
}>;

export type Lz0ErrorCode = (typeof ERROR_CODES)[keyof typeof ERROR_CODES];

export declare class Lz0Error extends Error {
  readonly code: Lz0ErrorCode;
  constructor(code: Lz0ErrorCode, message: string);
}

export declare function decode(input: Uint8Array, output: Uint8Array): number;
export declare function containerUncompressedSize(input: Uint8Array): number;
export declare function decodeContainer(input: Uint8Array, output: Uint8Array): number;

