# LZ0 encoder

Version: 0.1 (v0.9+ presets)

This document is **informative**. The raw bitstream is defined by `LZ0_FORMAT.md`. An encoder may use any method that emits a valid stream.

The historical baseline `H2C8` preset is preserved via `lz0_h2c8_apply()`; production levels `-1..-9` (`lz0_config_level()`) now pair bounded binary-tree matching with adaptive suffix-array probing (`sa_thresh` / `sa_adapt`). It is not required to reimplement it in order to decode LZ0.

## Pipeline (SDP levels 2..6 and Ultra levels 7..9)

```
input
  -> structural detection (lz0/lz0_detect.c: family, entropy, bpp/strides)
  -> fast probes (bin40, MRU, strides, 2D diag, RLE/period cache)
  -> bounded binary tree (bt_depth=6..24 in levels 4..9) or hash3 chain (levels 1..4)
  -> adaptive SA probe (skipped when best_len >= sa_thresh)
  -> candidate set (16..32)
  -> sparse DP (K=2, levels 2..6) or Tiered-SoA Ultra DP (K=8..48, levels 7..9)
  -> LEN=3 plateau emission
  -> token list
  -> bitstream (LSB=8, LEN=3)
```

Finder proposes matches. Parser chooses. Bitstream is behind `cost_*` / `lz0_emit`.

## Frozen defaults

Apply with `lz0_h2c8_apply()` after `lz0_config_default(cfg, LZ0_PARSE_SDP)`:

| Knob | Value |
|------|-------|
| parser | SDP |
| min_match | 2 |
| max_chain | 8 |
| max_candidates | 16 |
| max_states (K) | 2 |
| jump_levels | 0 |
| hash | hash3 + 2^k skip |
| SA | `lz0_sa_algo=1` (SA-IS) |
| SA oracle | `lz0_sa_algo=0` prefix-doubling, identical `sa[]`/`rank[]` |
| SA window | 16, hybrid on, adaptive on |
| lsb_bits | 8 |
| len_code | 3 |

Diagnostic flags (`lz0_chain_noskip`, `lz0_skip_thresh`, `lz0_hash4_probe`, `lz0_deep_probe`, `lz0_sa_lcp`, census) default off / NULL.

## SA builders

- `lz0_sa_algo=1` — production SA-IS
- `lz0_sa_algo=0` — prefix-doubling oracle

Both must produce identical `sa[]` and `rank[]` and therefore identical compressed streams.

Do not micro-optimize SA-IS further in v0.1.

## Tokens emitted

Same semantics as the format:

- LiteralRun
- MatchLast (only immediately after a literal)
- MatchNew (`L >= 2`)
- EOF (`1` then `0`)

`last_offset` starts at 1.

## Ultra parser (levels 7..9)

Levels 7..9 use `lz0_parse_ultra` (`lz0/lz0_ultra.c`) instead of the generic SDP:

- Tiered active-row SoA slab pool (`8 / 32 / 48|128|256` slots, future rows
  only, returned to slab free lists once expanded), with a 64-bit Bloom filter
  (tier 0), open-addressed `htab[256]` lookup (tier 2), `8x16` block-max
  eviction tracking, and cached worst-cost early reject.
- Reference-counted DAG backtrack arena (`u_bt_node`) with lazy literal
  anchor materialization.
- By default at level 9 (`lz0_config_level(cfg, 9)`), state count is pinned at
  `ultra_states = 48`, `ultra_margin = 8`, `ultra_fine = 0`, `ultra_inject = 0`,
  with a depth-24 bounded binary-tree matcher (`bt_depth = 24`, `sa_hybrid = 0`,
  `sa_thresh = 12`), `max_candidates = 32`, and suffix-array window
  `sa_win = 16` (`sa_adapt = 8` skewed probing). When `ultra_states <= 0`, automatic sizing computes
  `K = ultra_budget / ((n + 1) * 12)` (`768 MiB` default), clamped to `12..128`.
  Levels `4` (`bt_depth=6, max_chain=4, sa_win=0`), `5` (`bt_depth=6, sa_win=2, sa_thresh=8, sa_adapt=4`),
  and `6` (`bt_depth=8, sa_win=4, sa_thresh=10, sa_adapt=6`) use generic SDP `K=2`, while
  levels `7` (`bt_depth=8, sa_win=4, sa_thresh=10, sa_adapt=6, ultra_states=8, ultra_margin=4`)
  and `8` (`bt_depth=10, sa_win=8, sa_thresh=12, sa_adapt=8, ultra_states=12, ultra_margin=6`)
  use `lz0_parse_ultra`.
- Margin prune: a state costing more than `row_best + ultra_margin + elias(msb(offset))`
  bits is dropped (a single repeat match cannot win that back in practice).
- Length-2 matches are allowed at any offset (`lz0_len2_max_off = 0`).
- Inside long byte runs the finder still searches the last 64 positions
  (`lz0_rle_tail`), so matches that continue past a run are found.
- From 16 MiB (`n > 0x00ffffff`) `lz0_parse_ultra` calls the generic SDP
  parser, because the position no longer fits in the packed state. The
  level-9 finder is unchanged. `lz0_parse_sdp` clamps `K` to `8` above
  `2 MiB` (`n > 2048 * 1024`).

An exhaustive ZX0-style reference parser (`bench/ultra/lz0_opt_ref.c`) shows
the remaining gap to optimal is about 0.05 % on 32 KiB samples.

## Speed-only paths

These change speed, never output. Every variant gives a bit-identical stream
(verified by `make enc_tiers`, `make simd`, and `make sa_probe`):

- `lz0_simd_matchlen` (`lz0/lz0_simd.h`): one inline 64-bit compare covers the
  first 8 bytes, then the active vector tier runs (AVX2 64/32 B, SSE2 and NEON
  32/16 B, RVV strip-mined, C fallback). Tails use overlapping in-bounds loads,
  so nothing past `max` is read. `make simd` checks every tier against a byte
  loop, with both operands ending on `PROT_NONE` pages.
- Level 9 / SA hot-loop kernels (`lz0/lz0_simd.h`, `lz0/lz0_simd_*.S`):
  - `lz0_u_row_prep`: vectorized Elias-gamma width computation and per-slot
    margin/cutoff check inside `lz0_ultra.c` (`AVX2`, `NEON`, `RVV 1.0`, C).
  - `lz0_sa_scan_side`: vectorized right/left rank-window scanning with exact
    early cutoff update (`in_l2` / `nhits`) in `sa_probe_core` (`AVX2`, `NEON`,
    `RVV 1.0`, C).
  - Row key/cost/argmax/candidate-filter primitives (`lz0_u_find_key`,
    `lz0_u_row_worst`, `lz0_u_find_min`, `lz0_u_row_scan_block`, `lz0_kc_worst`,
    `lz0_kc_filter_pareto`, `lz0_cand_pick_best`), tested over 50,000 random
    cases per kernel by `make simd`.
- SA probe run-ahead (`sa_probe_neighbors`, `lz0/lz0_find.c`): while distance
  `d` is compared, the input bytes for `d + LZ0_SA_PF_K` (default 8) are
  prefetched. The run-ahead never passes the next adaptive stop (d = 4, 8)
  before that stop is ruled out. It is only used from `LZ0_SA_PF_MIN_INPUT`
  (default 2 MiB) up, since on cache-resident inputs it costs more than it
  hides. Probe order and results are unchanged.

## Structural classifier (`lz0/lz0_detect.c`)

Before and during matching, `lz0/lz0_detect.c` classifies input data (`lz0_data_family_t`: `LZ0_FAM_TEXT`, `LZ0_FAM_COMPRESSED`, `LZ0_FAM_IMAGE_RAW`, `LZ0_FAM_AUDIO_PCM`, `LZ0_FAM_STRUCTURED`, `LZ0_FAM_EXEC_OBJ`) and detects repeating byte strides and entropy:

- `lz0_is_early_incompressible()` bails out early into a literal-only stream on high-entropy payloads (even after short headers).
- `lz0_detect_analyze_windows()` and `lz0_detect_strides_win()` run per window so concatenated mixed blobs can switch family, `bpp`, and stride hints locally inside a single LZ0 stream.

## Shared-SA parallel chunking

For non-greedy presets with suffix-array probing (`sa_win > 0`, `sa_hybrid == 0`) on inputs `>= 2 MiB` (and `< 2 GiB`), `compress_parallel()` (`lz0/lz0_compress.c`) shares one suffix array across worker threads (`lz0_choose_threads()`):

- Automatically scales up to `8` threads while keeping at least `512 KiB` per chunk (overridable via `LZ0_THREADS`).
- Uses a bounded BT warmup overlap (default `256 KiB`, overridable via `LZ0_OVERLAP_KB`).

## API

```c
void lz0_config_default(lz0_config *cfg, lz0_parse_t parser);
void lz0_config_level(lz0_config *cfg, int level);
void lz0_h2c8_apply(void); /* deprecated: use lz0_config_level(&cfg, 6) */
int lz0_compress(const unsigned char *in, size_t in_sz,
                 unsigned char **out, size_t *out_sz,
                 const lz0_config *cfg, lz0_stats *stats);
int lz0_compress_container(const unsigned char *in, size_t in_sz,
                           unsigned char **out, size_t *out_sz,
                           const lz0_config *cfg, lz0_stats *stats);
```

`lz0_compress` allocates `*out`. Caller frees it. Empty input is rejected by this API (`in_sz == 0` returns `-1`). Empty files are a container concern (`lz0 c` writes size 0, empty payload).

## Decoder independence

Changing the encoder, SA constructor, or DP search must not change the format. Golden vectors in `tests/vectors/` lock the bitstream. Independent decoders `lz0dec_ref.c` and `lz0dec_min.c` do not include encoder headers.
