#![no_std]
#![allow(non_camel_case_types)]

use core::ffi::{c_double, c_int, c_uchar};

pub const LZ0_VERSION: &str = "0.9.0";
pub const LZ0_CONTAINER_HDR_SIZE: usize = 8;

pub type lz0_parse_t = c_int;
pub const LZ0_PARSE_GREEDY: lz0_parse_t = 1;
pub const LZ0_PARSE_SDP: lz0_parse_t = 11;
pub const LZ0_PARSE_ULTRA: lz0_parse_t = 12;

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct lz0_config {
    pub min_match: c_int,
    pub max_chain: c_int,
    pub max_candidates: c_int,
    pub parser: lz0_parse_t,
    pub score_k: c_int,
    pub max_states: c_int,
    pub jump_levels: c_int,
    pub bt_depth: c_int,
    pub isolated: c_int,
    pub level: c_int,
    pub offset_lsb_bits: c_int,
    pub len_code: c_int,
    pub chain_prune: c_int,
    pub chain_noskip: c_int,
    pub skip_thresh: c_int,
    pub skip_stride: c_int,
    pub hash4_probe: c_int,
    pub deep_probe: c_int,
    pub sa_win: c_int,
    pub sa_lcp: c_int,
    pub sa_sample: c_int,
    pub sa_hybrid: c_int,
    pub sa_thresh: c_int,
    pub sa_adapt: c_int,
    pub sa_multiscale: c_int,
    pub sa_csort_v2: c_int,
    pub sa_csort_smode: c_int,
    pub sa_pf_look: c_int,
    pub sa_count_mode: c_int,
    pub sa_algo: c_int,
    pub sdp_fine_matches: c_int,
    pub len2_max_off: c_int,
    pub rle_tail: c_int,
    pub ultra_states: c_int,
    pub ultra_budget: usize,
    pub ultra_margin: c_int,
    pub ultra_fine: c_int,
    pub ultra_inject: c_int,
    pub legacy_single_window_scan: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct lz0_stats {
    pub finder_ms: c_double,
    pub parse_ms: c_double,
    pub emit_ms: c_double,
    pub total_ms: c_double,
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

extern "C" {
    pub static mut lz0_offset_lsb_bits: c_int;
    pub static mut lz0_len_code: c_int;

    pub fn lz0_config_default(cfg: *mut lz0_config, parser: lz0_parse_t);
    pub fn lz0_config_level(cfg: *mut lz0_config, level: c_int);
    pub fn lz0_h2c8_apply();

    pub fn lz0_compress(
        in_ptr: *const c_uchar,
        in_sz: usize,
        out: *mut *mut c_uchar,
        out_sz: *mut usize,
        cfg: *const lz0_config,
        stats: *mut lz0_stats,
    ) -> c_int;

    pub fn lz0_decompress_to(
        in_ptr: *const c_uchar,
        in_size: c_int,
        out: *mut c_uchar,
        out_max: c_int,
    ) -> c_int;

    pub fn lz0_decompress_ex(
        in_ptr: *const c_uchar,
        in_size: usize,
        out: *mut c_uchar,
        out_max: usize,
    ) -> i64;

    pub fn lz0_container_uncompressed_size(
        in_ptr: *const c_uchar,
        in_sz: usize,
        out_sz: *mut u32,
    ) -> c_int;

    pub fn lz0_compress_container(
        in_ptr: *const c_uchar,
        in_sz: usize,
        out: *mut *mut c_uchar,
        out_sz: *mut usize,
        cfg: *const lz0_config,
        stats: *mut lz0_stats,
    ) -> c_int;

    pub fn lz0_decompress_container(
        in_ptr: *const c_uchar,
        in_sz: usize,
        out: *mut c_uchar,
        out_max: usize,
    ) -> i64;
}
