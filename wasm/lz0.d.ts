export type ByteInput = Uint8Array | ArrayBuffer | ArrayBufferView;

export interface EncodeOptions {
  /** Compression level from 1 (fastest) to 9 (best ratio). Default: 6. */
  level?: number;
  /** Wrap output in the 8-byte "LZ01" container header. Default: true. */
  container?: boolean;
}

export declare function containerUncompressedSize(input: ByteInput): number;

export declare class LZ0 {
  constructor(instance: WebAssembly.Instance);
  static create(source?: string | URL | ArrayBuffer | ArrayBufferView | WebAssembly.Module): Promise<LZ0>;
  readonly memoryBytes: number;
  encode(input: ByteInput, options?: EncodeOptions): Uint8Array;
  decodeRaw(input: ByteInput, outputOrCap: Uint8Array): number;
  decodeRaw(input: ByteInput, outputOrCap: number): Uint8Array;
  decode(input: ByteInput): Uint8Array;
  decode(input: ByteInput, output: Uint8Array): number;
  destroy(): void;
}

