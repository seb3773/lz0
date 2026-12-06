use core::ffi::{c_int, c_void};
use core::fmt;
use core::mem::MaybeUninit;
use core::ptr;
use core::slice;

pub use lz0_dec::{self, container_uncompressed_size, decode, decode_container, DecodeError};
pub use lz0_sys;

extern "C" {
    fn free(ptr: *mut c_void);
}

struct CAllocGuard(*mut u8);

impl Drop for CAllocGuard {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: pointer was allocated by C's malloc inside lz0_compress(_container).
            unsafe { free(self.0.cast::<c_void>()) };
        }
    }
}

/// Errors returned during LZ0 compression.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CompressError {
    /// Input slice is empty when compressing a raw LZ0 v0.1 stream (use `compress` for empty inputs).
    EmptyInput,
    /// Compression level must be in `1..=9`.
    InvalidLevel(u8),
    /// Input exceeds the 4 GiB - 1 (`u32::MAX`) `"LZ01"` container size limit.
    InputTooLarge,
    /// Underlying C compressor returned a failure status or null buffer.
    CompressionFailed,
}

impl fmt::Display for CompressError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::EmptyInput => f.write_str("raw LZ0 v0.1 stream cannot represent empty input"),
            Self::InvalidLevel(lvl) => {
                write!(f, "invalid LZ0 compression level {lvl} (expected 1..=9)")
            }
            Self::InputTooLarge => f.write_str("input exceeds 4 GiB - 1 container limit"),
            Self::CompressionFailed => f.write_str("LZ0 compression failed"),
        }
    }
}

impl std::error::Error for CompressError {}

/// Encoder timing, memory, and bit-accounting statistics.
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct Stats {
    pub finder_ms: f64,
    pub parse_ms: f64,
    pub emit_ms: f64,
    pub total_ms: f64,
    pub peak_ram: usize,
    pub bits_decision: u64,
    pub bits_elias_len: u64,
    pub bits_offset: u64,
    pub bits_literal: u64,
    pub bits_total: u64,
    pub n_literals: u32,
    pub n_last: u32,
    pub n_new: u32,
}

impl From<lz0_sys::lz0_stats> for Stats {
    fn from(s: lz0_sys::lz0_stats) -> Self {
        Self {
            finder_ms: s.finder_ms,
            parse_ms: s.parse_ms,
            emit_ms: s.emit_ms,
            total_ms: s.total_ms,
            peak_ram: s.peak_ram,
            bits_decision: s.bits_decision,
            bits_elias_len: s.bits_elias_len,
            bits_offset: s.bits_offset,
            bits_literal: s.bits_literal,
            bits_total: s.bits_total,
            n_literals: s.n_literals,
            n_last: s.n_last,
            n_new: s.n_new,
        }
    }
}

fn compress_inner(
    input: &[u8],
    level: u8,
    container: bool,
) -> Result<(Vec<u8>, Stats), CompressError> {
    if !(1..=9).contains(&level) {
        return Err(CompressError::InvalidLevel(level));
    }
    if container && input.len() > u32::MAX as usize {
        return Err(CompressError::InputTooLarge);
    }
    if !container && input.is_empty() {
        return Err(CompressError::EmptyInput);
    }

    let mut cfg = MaybeUninit::<lz0_sys::lz0_config>::uninit();
    let mut c_stats = lz0_sys::lz0_stats::default();
    let mut out_ptr: *mut u8 = ptr::null_mut();
    let mut out_sz: usize = 0;

    // Empty container input can pass a non-null dangling slice pointer cleanly; C only reads `input.len()` bytes.
    let in_ptr = if input.is_empty() {
        ptr::NonNull::<u8>::dangling().as_ptr()
    } else {
        input.as_ptr()
    };

    // SAFETY: `lz0_config_level` initializes all fields of `cfg` with `isolated = 1`.
    // `in_ptr` is valid for `input.len()` bytes (or unused when `input.len() == 0` in container mode).
    let rc = unsafe {
        lz0_sys::lz0_config_level(cfg.as_mut_ptr(), c_int::from(level));
        let cfg_init = cfg.assume_init();
        if container {
            lz0_sys::lz0_compress_container(
                in_ptr,
                input.len(),
                &mut out_ptr,
                &mut out_sz,
                &cfg_init,
                &mut c_stats,
            )
        } else {
            lz0_sys::lz0_compress(
                in_ptr,
                input.len(),
                &mut out_ptr,
                &mut out_sz,
                &cfg_init,
                &mut c_stats,
            )
        }
    };

    let guard = CAllocGuard(out_ptr);
    if rc != 0 || guard.0.is_null() {
        return Err(CompressError::CompressionFailed);
    }

    // SAFETY: `lz0_compress(_container)` succeeded and populated `guard.0` with `out_sz` initialized bytes.
    let result = unsafe { slice::from_raw_parts(guard.0, out_sz) }.to_vec();
    Ok((result, Stats::from(c_stats)))
}

/// Compresses `input` at preset `level` (`1..=9`) into an 8-byte `"LZ01"` container.
pub fn compress(input: &[u8], level: u8) -> Result<Vec<u8>, CompressError> {
    compress_inner(input, level, true).map(|(bytes, _)| bytes)
}

/// Compresses `input` into an `"LZ01"` container and returns encoder statistics.
pub fn compress_with_stats(input: &[u8], level: u8) -> Result<(Vec<u8>, Stats), CompressError> {
    compress_inner(input, level, true)
}

/// Compresses `input` at preset `level` (`1..=9`) into a raw LZ0 v0.1 stream (without `"LZ01"` header).
pub fn compress_raw(input: &[u8], level: u8) -> Result<Vec<u8>, CompressError> {
    compress_inner(input, level, false).map(|(bytes, _)| bytes)
}

/// Compresses `input` into a raw LZ0 v0.1 stream and returns encoder statistics.
pub fn compress_raw_with_stats(input: &[u8], level: u8) -> Result<(Vec<u8>, Stats), CompressError> {
    compress_inner(input, level, false)
}

/// Decompresses an `"LZ01"` container into a newly allocated `Vec<u8>` using `lz0-dec`.
pub fn decompress(container: &[u8]) -> Result<Vec<u8>, DecodeError> {
    let expected = container_uncompressed_size(container).ok_or(DecodeError::InvalidContainer)?;
    if expected == 0 {
        return if container.len() == lz0_sys::LZ0_CONTAINER_HDR_SIZE {
            Ok(Vec::new())
        } else {
            Err(DecodeError::InvalidContainer)
        };
    }
    let payload = &container[lz0_sys::LZ0_CONTAINER_HDR_SIZE..];
    let mut out = vec![0u8; expected];
    let written = decompress_raw(payload, &mut out)?;
    if written != expected {
        return Err(DecodeError::InvalidContainer);
    }
    Ok(out)
}

/// Decompresses a raw LZ0 v0.1 stream into `output` using `lz0-dec` (with zero extra heap allocations).
pub fn decompress_raw(raw: &[u8], output: &mut [u8]) -> Result<usize, DecodeError> {
    #[cfg(feature = "fast-dec")]
    {
        lz0_dec::fast::decode(raw, output)
    }
    #[cfg(not(feature = "fast-dec"))]
    {
        lz0_dec::decode(raw, output)
    }
}
