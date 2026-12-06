use lz0::{
    compress, compress_raw, compress_raw_with_stats, compress_with_stats, decompress,
    decompress_raw, CompressError, DecodeError,
};

#[test]
fn roundtrip_container_all_levels() {
    let sample = b"LZ0 Rust safe compressor + #![no_std] decoder roundtrip! ".repeat(32);

    for level in 1..=9 {
        let (comp, stats) = compress_with_stats(&sample, level).expect("compress failed");
        assert!(comp.starts_with(b"LZ01"));
        assert!(comp.len() < sample.len());
        assert!(stats.bits_total > 0);
        assert!(stats.n_literals >= 1);

        let restored = decompress(&comp).expect("decompress failed");
        assert_eq!(restored, sample, "mismatch at level {level}");
    }
}

#[test]
fn roundtrip_empty_and_single_byte() {
    let empty_cont = compress(&[], 6).expect("empty container compress failed");
    assert_eq!(empty_cont, b"LZ01\0\0\0\0");
    assert_eq!(
        decompress(&empty_cont).expect("empty decompress"),
        Vec::<u8>::new()
    );

    assert_eq!(compress_raw(&[], 6), Err(CompressError::EmptyInput));

    for level in [1, 6, 9] {
        let raw = compress_raw(b"Z", level).expect("1-byte raw compress failed");
        let mut out = [0u8; 4];
        let n = decompress_raw(&raw, &mut out).expect("1-byte raw decompress failed");
        assert_eq!(&out[..n], b"Z");
    }
}

#[test]
fn roundtrip_raw_with_stats() {
    let mut data = Vec::with_capacity(4096);
    for i in 0..4096u32 {
        data.push(((i.wrapping_mul(17) ^ (i >> 3)) & 0xFF) as u8);
    }
    data.extend_from_slice(&[b'A'; 512]);

    for level in [1, 3, 6, 8, 9] {
        let (raw, stats) = compress_raw_with_stats(&data, level).expect("raw compress failed");
        assert!(stats.total_ms >= 0.0);
        let mut out = vec![0u8; data.len()];
        let n = decompress_raw(&raw, &mut out).expect("raw decompress failed");
        assert_eq!(n, data.len());
        assert_eq!(out, data);
    }
}

#[test]
fn error_cases() {
    assert_eq!(compress(b"abc", 0), Err(CompressError::InvalidLevel(0)));
    assert_eq!(compress(b"abc", 10), Err(CompressError::InvalidLevel(10)));
    assert_eq!(compress_raw(b"abc", 0), Err(CompressError::InvalidLevel(0)));
    assert_eq!(
        decompress(b"LZ01\x00\x00\x00\x00extra"),
        Err(DecodeError::InvalidContainer)
    );
}

#[test]
fn concurrent_thread_safe_determinism() {
    let payload: Vec<u8> = (0..8192u32)
        .map(|i| ((i.wrapping_mul(37)) ^ (i >> 5)) as u8)
        .collect();

    for level in [1, 6, 9] {
        let expected = compress(&payload, level).expect("baseline failed");
        std::thread::scope(|s| {
            let mut handles = Vec::new();
            for _ in 0..4 {
                handles
                    .push(s.spawn(|| compress(&payload, level).expect("thread compress failed")));
            }
            for h in handles {
                assert_eq!(h.join().expect("thread panicked"), expected);
            }
        });
    }
}
