#ifndef LZ0_INTERNAL_H
#define LZ0_INTERNAL_H

#include "lz0.h"
#include <string.h>

/* Unaligned, alias-safe 16-bit load; shared by finder and ultra injector. */
static inline uint32_t lz0_ld16(const unsigned char *p) {
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* Remaining literals in current Elias-gamma plateau before next +2b jump. */
static inline uint32_t lz0_lit_headroom(uint32_t lit_len) {
#if defined(__GNUC__) || defined(__clang__)
    uint32_t v = lit_len ? lit_len : 1u;
    return (~0u >> __builtin_clz(v)) - v;
#else
    uint32_t lim = 1u;
    while (lim < lit_len)
        lim = (lim << 1) | 1u;
    return lim - lit_len;
#endif
}

#define LZ0_INITIAL_OFFSET 1
#define LZ0_HASH_BITS 17
#define LZ0_HASH_SIZE (1u << LZ0_HASH_BITS)
#define LZ0_MAX_MATCH (1 << 24)
#define LZ0_JUMP_LEVELS 21
#define LZ0_CHAIN_NIL 0xffffffffu

typedef struct {
    uint32_t offset;
    uint32_t length;
} lz0_match;

#define LZ0_WIN_SHIFT 14
#define LZ0_WIN_SIZE  (1u << LZ0_WIN_SHIFT)

typedef enum {
    LZ0_FAM_UNKNOWN = 0,
    LZ0_FAM_TEXT = 1,
    LZ0_FAM_COMPRESSED = 2,
    LZ0_FAM_IMAGE_RAW = 3,
    LZ0_FAM_AUDIO_PCM = 4,
    LZ0_FAM_STRUCTURED = 5,
    LZ0_FAM_EXEC_OBJ = 6
} lz0_data_family_t;

typedef struct {
    lz0_data_family_t family;
    uint32_t hint_bpp;
    uint32_t hint_stride;
    uint8_t hint_stereo_16;
} lz0_buf_profile;

typedef struct {
    uint8_t is_high_entropy;
    uint8_t is_stereo_16;
    uint8_t num_strides;
    uint8_t num_diag;
    uint8_t local_tab;
    uint32_t bpp;
    uint32_t strides[8];
    uint32_t diag_offsets[16];
} lz0_win_info;

typedef struct {
    const unsigned char *in;
    uint32_t n;
    uint32_t *prev;
    uint32_t *head;
    uint32_t *head3;
    uint32_t *head4;
    uint32_t *jmp;
    uint32_t *sa;
    uint32_t *rank;
    uint32_t *lcp;
    uint32_t sa_n;
    int sa_win;
    int sa_sample;
    int min_match;
    int max_chain;
    int max_candidates;
    int score_k;
    int max_states;
    int jump_levels;     /* skip-list depth (0 = plain prev[] walks) */
    int jmp_slots;       /* words per byte in jmp[] (compact stride table) */
    int hash_bits;       /* dynamic log2 table size for head/head3/head4 */
    int hash_shift;      /* 32 - hash_bits */
    uint64_t jmp_walked; /* prev[] links walked by multi-step walks while jmp == NULL */
    uint32_t last_insert;
    uint32_t rle_start;
    uint32_t rle_end;
    int num_strides;
    uint32_t strides[8];
    uint32_t bpp;
    uint8_t is_stereo_16;
    uint8_t is_high_entropy;
    uint8_t local_tab;
    uint8_t data_family;
    int num_diag;
    uint32_t diag_offsets[16];
    int n_mru;
    uint32_t mru[8];
    uint32_t *bt_son;
    uint32_t *bt_head;
    uint32_t *bt_head2;
    uint32_t bt_next;
    int bt_depth;
    int bt_hbits;
    int bt_h2bits;
    int kc_score[64];
    /* Mirror of out[i].offset for the current candidate list (contiguous,
     * for vector search) and cached index of the worst slot (-1 = stale).
     * Both are maintained by keep_candidate() only. */
    uint32_t kc_off[64];
    int kc_worst;
    uint64_t kc_bloom[4];
    /* Resolved per-instance encoder options and optional diagnostics (only
     * populated from globals when opts.isolated == 0). */
    lz0_config opts;
    double sa_build_ms;
    void *census;
    /* Per-16 KiB window classification table (NULL on single-window / small inputs). */
    lz0_win_info *wins;
    uint32_t n_wins;
    uint32_t cur_win;
    size_t ultra_peak_ram;
    /* Periodic segment cache: once a match proves in[i]==in[i+p] on
     * [per_lo, per_end) (with a mismatch at per_end when per_end < n), later
     * probes along offset multiples of p compute exact length in O(1). */
    uint32_t per_p;
    uint32_t per_lo;
    uint32_t per_end;
    /* Starting byte within [0, n) for overlapped chunk parsing (0 = full buffer),
     * total input size in_n when borrowing global SA/wins, and BT slice base. */
    uint32_t in_n;
    uint32_t bt_base;
    uint32_t parse_start;
    uint8_t borrowed_sa;
    uint8_t borrowed_wins;
} lz0_finder;

/* Length of a match already implied by an active periodic segment, or -1. */
static inline int lz0_per_ml(const lz0_finder *f, uint32_t pos, uint32_t src, int maxl) {
    if (__builtin_expect(!f || !f->per_p, 1))
        return -1;
    uint32_t p = f->per_p;
    if (src < f->per_lo || src >= pos || pos >= f->per_end)
        return -1;
    if ((pos - src) % p != 0)
        return -1;
    int lim = (int)(f->per_end - pos);
    return lim < maxl ? lim : maxl;
}

typedef struct {
    uint32_t pos;
    uint32_t length;
    uint32_t offset;
} lz0_token;

typedef struct {
    lz0_token *t;
    uint32_t n;
    uint32_t cap;
} lz0_toklist;

typedef struct {
    uint64_t bits_decision;
    uint64_t bits_elias_len;
    uint64_t bits_offset;
    uint64_t bits_literal;
} lz0_bitacct;

int lz0_elias_bits(int value);
int lz0_len_payload_bits(int v);
int lz0_len_new_payload_bits(int v);
int lz0_cost_literal(int len);
int lz0_cost_last(int len);
int lz0_cost_new(int offset, int len);
int lz0_next_plateau_last(int len, int max_len);
int lz0_next_plateau_new(int len, int max_len);
int lz0_next_plateau_lit(int len, int max_len);
int lz0_len_payload_bits_c(const lz0_config *cfg, int v);
int lz0_len_new_payload_bits_c(const lz0_config *cfg, int v);
int lz0_cost_literal_c(const lz0_config *cfg, int len);
int lz0_cost_last_c(const lz0_config *cfg, int len);
int lz0_cost_new_c(const lz0_config *cfg, int offset, int len);
int lz0_next_plateau_last_c(const lz0_config *cfg, int len, int max_len);
int lz0_next_plateau_new_c(const lz0_config *cfg, int len, int max_len);
int lz0_next_plateau_lit_c(const lz0_config *cfg, int len, int max_len);

void lz0_opts_from_globals(const lz0_config *cfg, lz0_config *out);
int lz0_bt_update(lz0_finder *f, uint32_t pos, lz0_match *out, int maxout);
int lz0_finder_init_prof(lz0_finder *f, const unsigned char *in, uint32_t n,
                         const lz0_config *cfg, const lz0_buf_profile *ext_prof);
int lz0_finder_init_sa_master(lz0_finder *f, const unsigned char *in, uint32_t n,
                              const lz0_config *cfg);
int lz0_finder_init_worker(lz0_finder *f, const lz0_finder *master, uint32_t start,
                           uint32_t end, uint32_t bt_warmup);
int lz0_finder_init(lz0_finder *f, const unsigned char *in, uint32_t n,
                    const lz0_config *cfg);
void lz0_detect_profile(const unsigned char *in, uint32_t n, lz0_buf_profile *prof);
int lz0_detect_high_entropy(const unsigned char *in, uint32_t n);
int lz0_detect_strides(const unsigned char *in, uint32_t n, uint32_t *strides, int max_strides,
                       int single_window);
int lz0_detect_strides_win(const unsigned char *win, uint32_t win_sz, uint32_t *strides,
                           int n_existing, int max_strides);
uint32_t lz0_win_detect_bpp(const unsigned char *win, uint32_t wlen);
void lz0_populate_win_diag(lz0_win_info *wi, lz0_data_family_t fam);
void lz0_detect_apply_win_info(lz0_finder *f, const lz0_win_info *wi);
int lz0_detect_analyze_windows(lz0_finder *f, const lz0_buf_profile *prof,
                               lz0_win_info *pre_wins, uint32_t pre_nw);
int lz0_is_early_incompressible(const unsigned char *in, uint32_t n);
void lz0_finder_free(lz0_finder *f);
void lz0_finder_insert_upto(lz0_finder *f, uint32_t pos);
int lz0_matchlen(const unsigned char *a, const unsigned char *b, int max);
int lz0_find_matches(lz0_finder *f, uint32_t pos, uint32_t last_offset,
                     lz0_match *out, int *last_len);
int lz0_find_last_len(lz0_finder *f, uint32_t pos, uint32_t last_offset);
/* Deprecated experimental tuning globals: prefer lz0_config fields with isolated = 1. */
extern int lz0_force_chain_walk;
extern int lz0_chain_prune;
extern int lz0_chain_noskip;
extern int lz0_skip_thresh;
extern int lz0_skip_stride;
extern int lz0_hash4_probe;
extern int lz0_deep_probe;
extern int lz0_sa_win;
extern int lz0_sa_lcp;
extern int lz0_sa_sample;
extern int lz0_sa_hybrid;
extern int lz0_sa_thresh;
extern int lz0_sa_adapt;
extern int lz0_sa_csort_v2;
extern int lz0_sa_csort_smode;
extern int lz0_sa_pf_look;
extern int lz0_sa_count_mode;
extern int lz0_sa_algo;
extern int lz0_sdp_fine_matches;
extern int lz0_len2_max_off;
int lz0_is_len2_allowed(const lz0_finder *f, uint32_t off);
extern int lz0_sa_multiscale;
extern double lz0_sa_build_ms;

int lz0_sa_debug_build(const unsigned char *in, size_t n, int v2,
                       uint32_t **sa_out, uint32_t **rank_out);
int lz0_sa_debug_build_algo(const unsigned char *in, size_t n, int algo,
                            uint32_t **sa_out, uint32_t **rank_out);

void lz0_toklist_init(lz0_toklist *tl);
void lz0_toklist_free(lz0_toklist *tl);
int lz0_toklist_push(lz0_toklist *tl, uint32_t pos, uint32_t length, uint32_t offset);
lz0_token *lz0_toklist_extend(lz0_toklist *tl, uint32_t m);

int lz0_parse_greedy(lz0_finder *f, lz0_toklist *tl);
int lz0_parse_sdp(lz0_finder *f, lz0_toklist *tl);
int lz0_parse_ultra(lz0_finder *f, lz0_toklist *tl);
int lz0_parse_ultra_sdp(lz0_finder *f, lz0_toklist *tl);
extern int lz0_ultra_states;
extern size_t lz0_ultra_budget;
int lz0_ultra_states_for(uint32_t n);
size_t lz0_ram_ultra(uint32_t n);
int lz0_ultra_states_for_c(const lz0_config *cfg, uint32_t n);
size_t lz0_ram_ultra_c(const lz0_config *cfg, uint32_t n);
extern int lz0_ultra_margin;
extern int lz0_ultra_fine;
extern int lz0_ultra_inject;
extern int lz0_rle_tail;
int lz0_tokens_valid(const lz0_toklist *tl, uint32_t n);

typedef struct {
    uint32_t n_pos;
    uint64_t sum_states;
    uint32_t max_states;
    uint64_t sum_distinct_last;
    uint64_t n_evicted;
    uint64_t n_relax;
    size_t ram;
    double ms_alloc;
    double ms_insert;
    double ms_find;
    double ms_trans;
    double ms_back;
    uint64_t n_find;
    uint64_t n_pow2;
    uint64_t n_chain_visit;
    uint64_t n_chain_check;
    uint64_t n_hash4_probe;
    uint64_t n_deep_visit;
    uint64_t n_sa_cmp;
    uint64_t n_sa_ml_bytes;
    uint64_t n_sa_invoke;
    uint64_t n_sa_stop4;
    uint64_t n_sa_stop8;
    uint64_t n_sa_stop16;
    double ms_sa_build;
    double ms_sa_probe;
    double ms_sa_init;
    double ms_sa_k2;
    double ms_sa_csort;
    double ms_sa_copy;
    double ms_sa_rerank;
    double ms_sa_final;
    double ms_cs_clear;
    double ms_cs_count;
    double ms_cs_prefix;
    double ms_cs_scatter;
    uint32_t n_sa_passes;
    uint64_t n_sa_csort_n;
    uint64_t n_matchlen;
    uint64_t sum_ml;
    uint64_t max_ml;
    uint64_t hist_ml[32];
    uint64_t n_cand;
    uint64_t n_pos_full;
    uint64_t n_last_len;
    uint64_t n_trans_lit;
    uint64_t n_trans_last;
    uint64_t n_trans_new;
    uint64_t n_emit_new;
    uint64_t n_skip_off;
    uint64_t sum_cand_len;
    uint64_t max_cand_len;
    double ms_trans_lit;
    double ms_trans_lastlen;
    double ms_trans_last;
    double ms_trans_new;
    uint64_t n_new_plat_fixed;
    uint64_t n_new_plat_hi;
    uint64_t n_new_plat_ovf;
    uint64_t n_last_plat;
    uint64_t n_sa_ml;
    uint64_t n_sa_ml_ok;
    uint64_t sum_sa_ml;
    uint64_t max_sa_ml;
    uint64_t n_hash_comp;
    uint64_t n_head;
    uint64_t n_prev;
    uint64_t n_chain_ml;
    uint64_t n_chain_ok;
    uint64_t n_chain_rej_b0;
    uint64_t n_chain_rej_probe;
    uint64_t n_pow2_ml;
    uint64_t n_pow2_ok;
    uint64_t n_sa_src_skip;
    uint64_t n_sa_dup;
    uint64_t n_sa_new_kept;
    uint64_t n_sa_new_drop;
    uint64_t n_cand_hash;
    double ms_hash_pow2;
    double ms_hash_chain;
} lz0_sdp_census;

extern lz0_sdp_census *lz0_sdp_census_out;

typedef struct {
    uint64_t n_lit;
    uint64_t n_last;
    uint64_t n_new;
    uint64_t bytes_lit;
    uint64_t bytes_last;
    uint64_t bytes_new;
    uint64_t bits_lit_flag;
    uint64_t bits_lit_len;
    uint64_t bits_lit_pay;
    uint64_t bits_last_flag;
    uint64_t bits_last_len;
    uint64_t bits_new_flag;
    uint64_t bits_new_off_elias;
    uint64_t bits_new_off_lsb;
    uint64_t bits_new_len;
    uint64_t bits_eof;
    uint64_t sum_off;
    uint64_t hist_len[8];
    uint64_t hist_off[8];
    uint64_t nlen[33];
    uint64_t blen[33];
    uint64_t nlen_new[33];
    uint64_t nlen_last[33];
    uint64_t nlen_lit[33];
} lz0_stream_census;

extern lz0_stream_census *lz0_stream_census_out;
extern int lz0_legacy_single_window_scan;

typedef struct {
    uint16_t code;
    uint16_t inv_code;
    uint8_t nbits;
} lz0_elias_lut_t;

extern const lz0_elias_lut_t lz0_elias_lut[256];

int lz0_emit(const unsigned char *in, uint32_t n, const lz0_toklist *tl,
             unsigned char **out, size_t *out_sz, lz0_bitacct *acct);
int lz0_emit_cfg(const unsigned char *in, uint32_t n, const lz0_toklist *tl,
                 unsigned char **out, size_t *out_sz, lz0_bitacct *acct,
                 const lz0_config *cfg);

size_t lz0_ram_finder(uint32_t n, int jump_levels);
size_t lz0_ram_finder_c(const lz0_config *cfg, uint32_t n, int jump_levels);
size_t lz0_ram_sdp(uint32_t n, int k);

int64_t lz0_decompress_ex_cfg(const unsigned char *in, size_t in_size,
                              unsigned char *out, size_t out_max,
                              int len_code, int lsb_bits);

#endif
