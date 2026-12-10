#include "lz0_find_common.h"

static inline uint32_t det_le16(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static inline uint32_t det_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint32_t det_be16(const unsigned char *p) {
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

static inline uint32_t det_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void add_unique_stride(uint32_t *strides, int *n_out, int max_strides, uint32_t val) {
    if (val == 0 || *n_out >= max_strides)
        return;
    for (int k = 0; k < *n_out; k++) {
        if (strides[k] == val)
            return;
    }
    strides[(*n_out)++] = val;
}

static int parse_pnm_header(const unsigned char *in, uint32_t n, uint32_t *bpp_out,
                            uint32_t *stride_out) {
    if (n < 9 || in[0] != 'P' || (in[1] != '5' && in[1] != '6'))
        return 0;
    if (in[2] != ' ' && in[2] != '\n' && in[2] != '\r' && in[2] != '\t')
        return 0;
    uint32_t lim = n < 256u ? n : 256u;
    uint32_t pos = 2u;
    uint32_t vals[3] = {0, 0, 0};
    int nv = 0;
    while (pos < lim && nv < 3) {
        while (pos < lim && (in[pos] == ' ' || in[pos] == '\n' || in[pos] == '\r' ||
                             in[pos] == '\t'))
            pos++;
        if (pos < lim && in[pos] == '#') {
            while (pos < lim && in[pos] != '\n')
                pos++;
            continue;
        }
        if (pos >= lim || in[pos] < '0' || in[pos] > '9')
            return 0;
        uint32_t v = 0;
        while (pos < lim && in[pos] >= '0' && in[pos] <= '9') {
            if (v > 65535u)
                return 0;
            v = v * 10u + (uint32_t)(in[pos] - '0');
            pos++;
        }
        vals[nv++] = v;
    }
    if (nv < 3 || vals[0] == 0 || vals[0] > 32768u || vals[1] == 0 || vals[2] == 0 ||
        vals[2] > 65535u)
        return 0;
    uint32_t chans = (in[1] == '6') ? 3u : 1u;
    uint32_t bps = (vals[2] > 255u) ? 2u : 1u;
    uint32_t bpp = chans * bps;
    *bpp_out = bpp >= 2u ? bpp : 0u;
    *stride_out = vals[0] * bpp;
    return 1;
}

static int looks_like_text(const unsigned char *in, uint32_t n) {
    uint32_t m = n < 4096u ? n : 4096u;
    if (m < 64u)
        return 0;
    uint32_t ok = 0;
    for (uint32_t i = 0; i < m; i++) {
        unsigned char c = in[i];
        if (c == 0)
            return 0;
        if ((c >= 0x20u && c <= 0x7eu) || c == '\n' || c == '\r' || c == '\t' || c >= 0x80u)
            ok++;
    }
    return ok * 100u >= m * 88u;
}

void lz0_detect_profile(const unsigned char *in, uint32_t n, lz0_buf_profile *prof) {
    memset(prof, 0, sizeof(*prof));
    if (!in || n < 12u)
        return;

    /* 1. Audio PCM containers (RIFF/WAVE, AIFF, Sun AU) */
    if (n >= 36u && memcmp(in, "RIFF", 4) == 0 && memcmp(in + 8, "WAVE", 4) == 0) {
        uint32_t pos = 12u;
        uint32_t scan_lim = n < 512u ? n : 512u;
        while (pos + 8u <= scan_lim) {
            uint32_t csz = det_le32(in + pos + 4u);
            if (memcmp(in + pos, "fmt ", 4) == 0 && pos + 24u <= n && csz >= 16u) {
                uint32_t fmt = det_le16(in + pos + 8u);
                uint32_t chans = det_le16(in + pos + 10u);
                uint32_t align = det_le16(in + pos + 20u);
                uint32_t bits = det_le16(in + pos + 22u);
                if ((fmt == 1u || fmt == 3u) && align >= 2u && align <= 8u) {
                    prof->family = LZ0_FAM_AUDIO_PCM;
                    prof->hint_bpp = align;
                    prof->hint_stereo_16 = (chans == 2u && bits == 16u && align == 4u) ? 1u : 0u;
                    return;
                }
                break;
            }
            if (csz > scan_lim || pos + 8u + csz + (csz & 1u) <= pos)
                break;
            pos += 8u + csz + (csz & 1u);
        }
    }
    if (n >= 38u && memcmp(in, "FORM", 4) == 0 &&
        (memcmp(in + 8, "AIFF", 4) == 0 || memcmp(in + 8, "AIFC", 4) == 0)) {
        uint32_t pos = 12u;
        uint32_t scan_lim = n < 512u ? n : 512u;
        while (pos + 8u <= scan_lim) {
            uint32_t csz = det_be32(in + pos + 4u);
            if (memcmp(in + pos, "COMM", 4) == 0 && pos + 16u <= n && csz >= 18u) {
                uint32_t chans = det_be16(in + pos + 8u);
                uint32_t bits = det_be16(in + pos + 14u);
                uint32_t bpp = chans * ((bits + 7u) / 8u);
                if (bpp >= 2u && bpp <= 8u) {
                    prof->family = LZ0_FAM_AUDIO_PCM;
                    prof->hint_bpp = bpp;
                    prof->hint_stereo_16 = (chans == 2u && bits == 16u) ? 1u : 0u;
                    return;
                }
                break;
            }
            if (csz > scan_lim || pos + 8u + csz + (csz & 1u) <= pos)
                break;
            pos += 8u + csz + (csz & 1u);
        }
    }
    if (n >= 24u && memcmp(in, ".snd", 4) == 0) {
        uint32_t hdr_sz = det_be32(in + 4u);
        uint32_t enc = det_be32(in + 12u);
        uint32_t chans = det_be32(in + 20u);
        if (hdr_sz >= 24u && hdr_sz <= n && chans >= 1u && chans <= 8u && enc >= 2u && enc <= 5u) {
            uint32_t bps = (enc == 2u) ? 1u : (enc == 3u) ? 2u : (enc == 4u) ? 3u : 4u;
            uint32_t bpp = chans * bps;
            if (bpp >= 2u && bpp <= 8u) {
                prof->family = LZ0_FAM_AUDIO_PCM;
                prof->hint_bpp = bpp;
                prof->hint_stereo_16 = (chans == 2u && enc == 3u) ? 1u : 0u;
                return;
            }
        }
    }

    /* 2. Raw raster image formats (BMP, Farbfeld, PNM, uncompressed TGA, DICOM) */
    if (n >= 54u && memcmp(in, "BM", 2) == 0) {
        uint32_t dib_sz = det_le32(in + 14u);
        uint32_t comp = det_le32(in + 30u);
        int32_t bw = (int32_t)det_le32(in + 18u);
        uint32_t bpp_bits = det_le16(in + 28u);
        if (dib_sz >= 40u && comp == 0u && bw > 0 && bw <= 32768 &&
            (bpp_bits == 16u || bpp_bits == 24u || bpp_bits == 32u)) {
            uint32_t bpp_bytes = bpp_bits / 8u;
            uint32_t row_stride = (((uint32_t)bw * bpp_bits + 31u) / 32u) * 4u;
            prof->family = LZ0_FAM_IMAGE_RAW;
            prof->hint_bpp = bpp_bytes >= 2u ? bpp_bytes : 0u;
            if (row_stride >= 64u && row_stride <= 65536u)
                prof->hint_stride = row_stride;
            return;
        }
    }
    if (n >= 16u && memcmp(in, "farbfeld", 8) == 0) {
        uint32_t w = det_be32(in + 8u);
        if (w > 0 && w <= 16384u) {
            prof->family = LZ0_FAM_IMAGE_RAW;
            prof->hint_bpp = 8u;
            if (w * 8u >= 64u && w * 8u <= 65536u)
                prof->hint_stride = w * 8u;
            return;
        }
    }
    {
        uint32_t bpp = 0, stride = 0;
        if (parse_pnm_header(in, n, &bpp, &stride)) {
            prof->family = LZ0_FAM_IMAGE_RAW;
            prof->hint_bpp = bpp;
            if (stride >= 64u && stride <= 65536u)
                prof->hint_stride = stride;
            return;
        }
    }
    if (n >= 132u && memcmp(in + 128u, "DICM", 4) == 0) {
        prof->family = LZ0_FAM_IMAGE_RAW;
        return;
    }

    /* 3. Structured containers / databases (SQLite, TAR, PCAP, WAD, HDF5, Parquet, Arrow, FITS) */
    if (n >= 18u && memcmp(in, "SQLite format 3\0", 16) == 0) {
        uint32_t page_sz = det_be16(in + 16u);
        if (page_sz == 1u)
            page_sz = 65536u;
        prof->family = LZ0_FAM_STRUCTURED;
        if (page_sz >= 512u && page_sz <= 65536u)
            prof->hint_stride = page_sz;
        return;
    }
    if (n >= 512u && memcmp(in + 257u, "ustar", 5) == 0) {
        prof->family = LZ0_FAM_STRUCTURED;
        prof->hint_stride = 512u;
        return;
    }
    {
        uint32_t m32 = det_le32(in);
        if (m32 == 0xa1b2c3d4u || m32 == 0xd4c3b2a1u || m32 == 0xa1b23c4du ||
            m32 == 0x4d3cb2a1u || m32 == 0x0a0d0d0au ||
            memcmp(in, "IWAD", 4) == 0 || memcmp(in, "PWAD", 4) == 0 ||
            memcmp(in, "\x89HDF\r\n\x1a\n", 8) == 0 || memcmp(in, "PAR1", 4) == 0 ||
            memcmp(in, "ARROW1", 6) == 0 || memcmp(in, "SIMPLE  =", 9) == 0) {
            prof->family = LZ0_FAM_STRUCTURED;
            return;
        }
    }

    /* 4. Executables & object archives (ELF, PE, Mach-O, WASM, Dalvik, Unix .a) */
    {
        uint32_t m32 = det_le32(in);
        if (memcmp(in, "\x7f" "ELF", 4) == 0 || memcmp(in, "\0asm", 4) == 0 ||
            memcmp(in, "dex\n", 4) == 0 || memcmp(in, "!<arch>\n", 8) == 0 ||
            m32 == 0xfeedfaceu || m32 == 0xcefaedfeu || m32 == 0xfeedfacfu ||
            m32 == 0xcffaedfeu) {
            prof->family = LZ0_FAM_EXEC_OBJ;
            return;
        }
        if (n >= 64u && in[0] == 'M' && in[1] == 'Z') {
            uint32_t pe_off = det_le32(in + 60u);
            if (pe_off <= n - 4u && memcmp(in + pe_off, "PE\0\0", 4) == 0) {
                prof->family = LZ0_FAM_EXEC_OBJ;
                return;
            }
        }
    }

    /* 5. Already-compressed containers & media (advisory only; actual bypass is
     * decided by slice-level entropy checks in lz0_is_early_incompressible). */
    if ((in[0] == 0xff && in[1] == 0xd8 && in[2] == 0xff) ||
        memcmp(in, "\x89PNG\r\n\x1a\n", 8) == 0 || memcmp(in, "GIF8", 4) == 0 ||
        memcmp(in, "fLaC", 4) == 0 || memcmp(in, "OggS", 4) == 0 ||
        memcmp(in, "PK\x03\x04", 4) == 0 ||
        (in[0] == 0x1f && in[1] == 0x8b && in[2] == 0x08) ||
        (in[0] == 0x28 && in[1] == 0xb5 && in[2] == 0x2f && in[3] == 0xfd) ||
        memcmp(in, "\xfd" "7zXZ\0", 6) == 0 || memcmp(in, "BZh", 3) == 0 ||
        memcmp(in, "7z\xbc\xaf\x27\x1c", 6) == 0 || memcmp(in, "%PDF-", 5) == 0 ||
        memcmp(in, "ID3", 3) == 0 || memcmp(in + 4u, "ftyp", 4) == 0 ||
        (memcmp(in, "RIFF", 4) == 0 && memcmp(in + 8, "WEBP", 4) == 0)) {
        prof->family = LZ0_FAM_COMPRESSED;
        return;
    }

    /* 6. Uncompressed TGA heuristic (low false-positive check after excluding other magics) */
    if (n >= 18u && (in[1] == 0u || in[1] == 1u) && (in[2] == 2u || in[2] == 3u)) {
        uint32_t w = det_le16(in + 12u);
        uint32_t h = det_le16(in + 14u);
        uint32_t bpp_bits = in[16];
        if (w >= 16u && w <= 16384u && h >= 16u && h <= 16384u &&
            (bpp_bits == 16u || bpp_bits == 24u || bpp_bits == 32u)) {
            uint64_t need = 18ull + (uint64_t)in[0] + (uint64_t)w * (uint64_t)h * (bpp_bits / 8u);
            if ((uint64_t)n >= need && (uint64_t)n <= need + 4096ull) {
                uint32_t bpp_bytes = bpp_bits / 8u;
                prof->family = LZ0_FAM_IMAGE_RAW;
                prof->hint_bpp = bpp_bytes >= 2u ? bpp_bytes : 0u;
                if (w * bpp_bytes >= 64u && w * bpp_bytes <= 65536u)
                    prof->hint_stride = w * bpp_bytes;
                return;
            }
        }
    }

    /* 7. Printable ASCII / UTF-8 text family */
    if (looks_like_text(in, n)) {
        prof->family = LZ0_FAM_TEXT;
        return;
    }
}

/* Stride and periodic pattern auto-detection (single window). */
int lz0_detect_strides_win(const unsigned char *win, uint32_t win_sz, uint32_t *strides,
                           int n_existing, int max_strides) {
    if (win_sz < 64 || n_existing >= max_strides)
        return n_existing;
    uint32_t M = win_sz < 8192 ? win_sz : 8192;

    size_t base_matches = 0, base_total = 0;
    static const int primes[] = {19, 23, 29, 31};
    for (int k = 0; k < 4; k++) {
        int p = primes[k];
        if (p < (int)M) {
            uint32_t len = M - (uint32_t)p;
            base_matches += lz0_simd_count_eq(win + p, win, len, 4);
            base_total += (len + 3) / 4;
        }
    }
    double baseline = base_total ? (double)base_matches / (double)base_total : 0.05;
    double thresh = baseline * 2.5;
    if (thresh < 0.18)
        thresh = 0.18;

    int n_out = n_existing;
    uint32_t max_p = (M / 2 < 1024) ? (M / 2) : 1024;

    /* SQLite database page size, TAR ustar, uncompressed BMP header */
    if (win_sz >= 18 && memcmp(win, "SQLite format 3\0", 16) == 0 && n_out < max_strides) {
        uint32_t page_sz = det_be16(win + 16);
        if (page_sz == 1)
            page_sz = 65536;
        if (page_sz >= 512 && page_sz <= 65536)
            add_unique_stride(strides, &n_out, max_strides, page_sz);
    }
    if (win_sz >= 512 && memcmp(win + 257, "ustar", 5) == 0)
        add_unique_stride(strides, &n_out, max_strides, 512u);

    if (win_sz >= 54 && memcmp(win, "BM", 2) == 0 && n_out < max_strides) {
        uint32_t dib_sz = det_le32(win + 14);
        uint32_t comp = det_le32(win + 30);
        int32_t bw = (int32_t)det_le32(win + 18);
        uint32_t bpp_bits = det_le16(win + 28);
        if (dib_sz >= 40 && comp == 0 && bw > 0 && bw <= 32768 &&
            (bpp_bits == 16 || bpp_bits == 24 || bpp_bits == 32)) {
            uint32_t bpp_bytes = bpp_bits / 8u;
            uint32_t row_stride = (((uint32_t)bw * bpp_bits + 31u) / 32u) * 4u;
            if (bpp_bytes >= 2u)
                add_unique_stride(strides, &n_out, max_strides, bpp_bytes);
            if (row_stride >= 64u && row_stride <= 65536u)
                add_unique_stride(strides, &n_out, max_strides, row_stride);
        }
    }

    /* Check for MP3 CBR frame strides (e.g. 576, 417, 418, 626, 1044) */
    static const uint16_t mp3_candidates[] = {
        384, 417, 418, 576, 626, 627, 835, 836, 1044, 1045
    };
    uint32_t best_mp3_stride = 0;
    int best_mp3_matches = 0;
    for (int m = 0; m < 10; m++) {
        uint32_t p = (uint32_t)mp3_candidates[m];
        if (p + 4 < M) {
            int sync_matches = 0;
            for (uint32_t i = p; i + 4 <= M; i++) {
                if (win[i] == 0xFF && (win[i + 1] & 0xE0) == 0xE0 &&
                    memcmp(win + i, win + i - p, 4) == 0 &&
                    ((win[i + 1] >> 3) & 3) != 1 && ((win[i + 1] >> 1) & 3) == 1 &&
                    ((win[i + 2] >> 4) & 15) != 0 && ((win[i + 2] >> 4) & 15) != 15 &&
                    ((win[i + 2] >> 2) & 3) != 3) {
                    sync_matches++;
                }
            }
            if (sync_matches > best_mp3_matches && sync_matches >= 3) {
                best_mp3_matches = sync_matches;
                best_mp3_stride = p;
            }
        }
    }
    if (best_mp3_stride > 0)
        add_unique_stride(strides, &n_out, max_strides, best_mp3_stride);

    /* Check for Ogg container page strides (OggS) */
    uint32_t last_oggs = 0;
    int oggs_count = 0;
    uint32_t oggs_stride = 0;
    for (uint32_t i = 0; i + 4 <= M; i++) {
        if (win[i] == 'O' && win[i + 1] == 'g' && win[i + 2] == 'g' && win[i + 3] == 'S') {
            if (oggs_count > 0 && oggs_stride == 0)
                oggs_stride = i - last_oggs;
            last_oggs = i;
            oggs_count++;
        }
    }
    if (oggs_stride >= 64 && oggs_stride <= 16384)
        add_unique_stride(strides, &n_out, max_strides, oggs_stride);

    typedef struct {
        uint32_t p;
        double rate;
    } cand_p_t;
    cand_p_t cands[1024];
    int n_cands = 0;

    for (uint32_t p = 2; p <= max_p; p++) {
        uint32_t step = (p <= 32) ? 1 : 2;
        uint32_t len = M - p;
        size_t matches = lz0_simd_count_eq(win + p, win, len, step);
        size_t total = (len + step - 1) / step;
        double rate = total ? (double)matches / (double)total : 0;
        if (rate >= thresh && n_cands < 1024) {
            cands[n_cands].p = p;
            cands[n_cands].rate = rate;
            n_cands++;
        }
    }

    if (win_sz >= 8192) {
        static const uint32_t large_candidates[] = {2048, 4096, 5760, 7680, 8192};
        for (int lc = 0; lc < 5; lc++) {
            uint32_t p = large_candidates[lc];
            if (win_sz >= p + 2048) {
                uint32_t test_len = win_sz - p;
                if (test_len > 32768)
                    test_len = 32768;
                size_t matches = lz0_simd_count_eq(win + p, win, test_len, 4);
                size_t total = (test_len + 3) / 4;
                double rate = total ? (double)matches / (double)total : 0;
                if (rate >= thresh && n_cands < 1024) {
                    cands[n_cands].p = p;
                    cands[n_cands].rate = rate;
                    n_cands++;
                }
            }
        }
    }

    for (int i = 0; i < n_cands - 1; i++) {
        for (int j = i + 1; j < n_cands; j++) {
            if (cands[j].rate > cands[i].rate) {
                cand_p_t tmp = cands[i];
                cands[i] = cands[j];
                cands[j] = tmp;
            }
        }
    }

    for (int i = 0; i < n_cands && n_out < max_strides; i++) {
        uint32_t p = cands[i].p;
        int exists = 0;
        for (int k = 0; k < n_out; k++) {
            uint32_t s = strides[k];
            if (s > 0) {
                if (p == s) {
                    exists = 1;
                    break;
                }
                if (p > s && (p % s == 0) && (p / s <= 8)) {
                    exists = 1;
                    break;
                }
                if (s > p && (s % p == 0) && (s / p <= 8)) {
                    exists = 1;
                    break;
                }
            }
        }
        if (!exists)
            strides[n_out++] = p;
    }
    return n_out;
}

int lz0_legacy_single_window_scan = 0;

int lz0_detect_strides(const unsigned char *in, uint32_t n, uint32_t *strides, int max_strides,
                       int single_window) {
    if (n < 64 || max_strides <= 0)
        return 0;
    int n_out = lz0_detect_strides_win(in, n, strides, 0, max_strides);
    if (single_window)
        return n_out;

    if (n > 32768 && n_out < max_strides) {
        uint32_t step = n / 4;
        if (step < 32768)
            step = 32768;
        for (uint32_t off = step; off < n && n_out < max_strides; off += step)
            n_out = lz0_detect_strides_win(in + off, n - off, strides, n_out, max_strides);
    }
    return n_out;
}

int lz0_detect_high_entropy(const unsigned char *in, uint32_t n) {
    if (n < 1024)
        return 0;
    size_t sample = n < 16384 ? n : 16384;
    uint32_t counts[256] = {0};
    for (size_t i = 0; i < sample; i++)
        counts[in[i]]++;
    int distinct = 0;
    uint32_t max_c = 0;
    for (int i = 0; i < 256; i++) {
        if (counts[i] > 0)
            distinct++;
        if (counts[i] > max_c)
            max_c = counts[i];
    }
    if (distinct < 250 || (uint64_t)max_c * 1000u >= (uint64_t)sample * 18u)
        return 0;
    uint32_t m = n < 4096u ? n : 4096u;
    for (uint32_t p = 2u; p <= 16u; p++) {
        uint32_t len = m - p;
        if (lz0_simd_count_eq(in + p, in, len, 1u) * 20u >= len)
            return 0;
    }
    return 1;
}

static inline void win_add_diag_offset(lz0_win_info *wi, uint32_t off) {
    if (off < 2 || wi->num_diag >= 16)
        return;
    for (int i = 0; i < (int)wi->num_diag; i++) {
        if (wi->diag_offsets[i] == off)
            return;
    }
    wi->diag_offsets[wi->num_diag++] = off;
}

void lz0_populate_win_diag(lz0_win_info *wi, lz0_data_family_t fam) {
    wi->bpp = 0;
    wi->is_stereo_16 = 0;
    wi->num_diag = 0;
    for (int i = 0; i < (int)wi->num_strides; i++) {
        uint32_t s = wi->strides[i];
        if (s >= 2 && s <= 8 && wi->bpp == 0)
            wi->bpp = s;
        if (s == 4 && fam != LZ0_FAM_EXEC_OBJ && fam != LZ0_FAM_TEXT &&
            fam != LZ0_FAM_STRUCTURED)
            wi->is_stereo_16 = 1;
    }
    if (wi->bpp > 0) {
        uint32_t bpp = wi->bpp;
        for (int s = 0; s < (int)wi->num_strides && wi->num_diag < 12; s++) {
            uint32_t stride = wi->strides[s];
            if (stride >= 64 && stride > 2 * bpp) {
                win_add_diag_offset(wi, stride - bpp);
                win_add_diag_offset(wi, stride + bpp);
                if (stride > 4 * bpp) {
                    win_add_diag_offset(wi, stride - 2 * bpp);
                    win_add_diag_offset(wi, stride + 2 * bpp);
                }
                win_add_diag_offset(wi, 2 * stride - bpp);
                win_add_diag_offset(wi, 2 * stride + bpp);
                if (stride > 4 * bpp) {
                    win_add_diag_offset(wi, 2 * stride - 2 * bpp);
                    win_add_diag_offset(wi, 2 * stride + 2 * bpp);
                }
            }
        }
        if (wi->is_stereo_16) {
            win_add_diag_offset(wi, 2);
            win_add_diag_offset(wi, 6);
        }
    } else if (!wi->is_high_entropy && wi->num_strides > 0) {
        for (int s = 0; s < (int)wi->num_strides && wi->num_diag < 12; s++) {
            uint32_t stride = wi->strides[s];
            if (stride >= 16 && stride <= 4096) {
                win_add_diag_offset(wi, stride - 1);
                win_add_diag_offset(wi, stride + 1);
                win_add_diag_offset(wi, stride - 2);
                win_add_diag_offset(wi, stride + 2);
                win_add_diag_offset(wi, stride - 3);
                win_add_diag_offset(wi, stride + 3);
                win_add_diag_offset(wi, stride - 4);
                win_add_diag_offset(wi, stride + 4);
            }
        }
    }
}

uint32_t lz0_win_detect_bpp(const unsigned char *win, uint32_t wlen) {
    uint32_t m = wlen < 4096u ? wlen : 4096u;
    if (m < 128u)
        return 0;
    double best_rate = 0.18;
    uint32_t best_p = 0;
    for (uint32_t p = 2u; p <= 8u; p++) {
        uint32_t cmp_len = m - p;
        size_t matches = lz0_simd_count_eq(win + p, win, cmp_len, 1u);
        double rate = (double)matches / (double)cmp_len;
        if (rate > best_rate) {
            best_rate = rate;
            best_p = p;
        }
    }
    return best_p;
}

static uint32_t lz0_count_bigrams_4k(const unsigned char *s, uint32_t slen) {
    uint64_t seen[1024];
    memset(seen, 0, sizeof(seen));
    uint32_t total = 0;
    for (uint32_t j = 0; j + 1u < slen; j++) {
        uint32_t bg = ((uint32_t)s[j] << 8) | (uint32_t)s[j + 1u];
        uint64_t bit = 1ULL << (bg & 63u);
        uint64_t word = seen[bg >> 6];
        if ((word & bit) == 0) {
            seen[bg >> 6] = word | bit;
            total++;
        }
    }
    return total;
}

int lz0_is_early_incompressible(const unsigned char *in, uint32_t n) {
    if (!in || n < 4096u)
        return 0;
    lz0_simd_init();

    uint32_t step_w = (n <= 262144u) ? 4096u : 16384u;
    uint32_t n_slices = 0;
    uint32_t bad_slices = 0;
    for (uint32_t off = 0; off < n; off += step_w) {
        const unsigned char *s = in + off;
        uint32_t slen = n - off;
        if (slen > 4096u) {
            slen = 4096u;
        } else if (slen < 1024u) {
            s = in + n - 4096u;
            slen = 4096u;
        }
        uint32_t counts[256] = {0};
        for (uint32_t j = 0; j < slen; j++)
            counts[s[j]]++;
        int distinct = 0;
        uint32_t max_c = 0;
        for (int i = 0; i < 256; i++) {
            if (counts[i] > 0)
                distinct++;
            if (counts[i] > max_c)
                max_c = counts[i];
        }
        uint32_t local_r4 = 0;
        for (uint32_t j = 0; j + 3u < slen; j++) {
            if (s[j] == s[j + 1u] && s[j] == s[j + 2u] && s[j] == s[j + 3u])
                local_r4++;
        }
        int bad = 0;
        if (distinct < 240 || (uint64_t)max_c * 1000u >= (uint64_t)slen * 45u || local_r4 >= 48u) {
            bad = 1;
        } else if ((uint64_t)max_c * 1000u >= (uint64_t)slen * 28u) {
            uint32_t min_bg = (slen >= 4096u) ? 3550u : (uint32_t)((uint64_t)slen * 3550u / 4096u);
            if (lz0_count_bigrams_4k(s, slen) < min_bg)
                bad = 1;
        }
        if (bad)
            bad_slices++;
        n_slices++;
        if (n - off < step_w)
            break;
    }
    uint32_t max_bad = (n <= 65536u) ? 0u : (n_slices + 15u) / 16u;
    if (bad_slices > max_bad)
        return 0;

    uint32_t p_offs[2];
    int n_poffs = 1;
    if (n >= 16384u) {
        p_offs[0] = n / 3u;
        p_offs[1] = 2u * (n / 3u);
        if (p_offs[1] + 4096u > n)
            p_offs[1] = n - 4096u;
        n_poffs = 2;
    } else if (n >= 8192u) {
        p_offs[0] = n / 2u - 2048u;
    } else {
        p_offs[0] = 0u;
    }
    for (int o = 0; o < n_poffs; o++) {
        const unsigned char *sm = in + p_offs[o];
        for (uint32_t p = 2u; p <= 16u; p++) {
            uint32_t len = 4096u - p;
            if (lz0_simd_count_eq(sm + p, sm, len, 1u) * 10u >= len)
                return 0;
        }
    }

    uint32_t ht[4096];
    memset(ht, 0, sizeof(ht));
    uint32_t stride = (n <= 65536u) ? 1u : 8u;
    uint32_t mask = (n <= 65536u) ? 31u : 3u;
    uint64_t est_matched = 0;
    uint64_t est_limit = (n / 48u > 256u) ? (uint64_t)(n / 48u) : 256u;
    uint32_t pos = 0;
    while (pos + 12u <= n) {
        uint32_t v;
        memcpy(&v, in + pos, 4u);
        uint32_t h = v * 0x9E3779B1u;
        if ((h & mask) == 0) {
            uint32_t slot = (h >> 20) & 4095u;
            uint32_t prev1 = ht[slot];
            ht[slot] = pos + 1u;
            if (prev1) {
                uint32_t prev = prev1 - 1u;
                if (memcmp(in + prev, in + pos, 6u) == 0) {
                    uint32_t max_ml = n - pos;
                    if (max_ml > 16384u)
                        max_ml = 16384u;
                    uint32_t ml = 6u;
                    while (ml < max_ml && in[prev + ml] == in[pos + ml])
                        ml++;
                    if (ml >= 12u) {
                        est_matched += (ml >= 64u) ? (uint64_t)ml : (uint64_t)ml * 4u;
                        if (est_matched >= est_limit)
                            return 0;
                        uint32_t adv = (ml + stride - 1u) / stride * stride;
                        pos += adv;
                        continue;
                    }
                }
            }
        }
        pos += stride;
    }
    return 1;
}

void lz0_detect_apply_win_info(lz0_finder *f, const lz0_win_info *wi) {
    f->is_high_entropy = wi->is_high_entropy;
    f->is_stereo_16 = wi->is_stereo_16;
    f->local_tab = wi->local_tab;
    f->bpp = wi->bpp;
    f->num_strides = wi->num_strides;
    for (int i = 0; i < (int)wi->num_strides; i++)
        f->strides[i] = wi->strides[i];
    f->num_diag = wi->num_diag;
    for (int i = 0; i < (int)wi->num_diag; i++)
        f->diag_offsets[i] = wi->diag_offsets[i];
}

int lz0_detect_analyze_windows(lz0_finder *f, const lz0_buf_profile *prof,
                               lz0_win_info *pre_wins, uint32_t pre_nw) {
    const unsigned char *in = f->in;
    uint32_t n = f->n;
    lz0_data_family_t fam = prof ? prof->family : LZ0_FAM_UNKNOWN;

    if (n <= LZ0_WIN_SIZE || f->opts.legacy_single_window_scan) {
        lz0_win_info wi;
        memset(&wi, 0, sizeof(wi));
        wi.is_high_entropy = (uint8_t)lz0_detect_high_entropy(in, n);
        if (f->opts.max_candidates >= 16) {
            int single_win = f->opts.legacy_single_window_scan;
            int ns = lz0_detect_strides(in, n, wi.strides, single_win ? 4 : 8, single_win);
            if (!single_win && prof && prof->hint_bpp >= 2u && prof->hint_bpp <= 8u)
                add_unique_stride(wi.strides, &ns, 8, prof->hint_bpp);
            if (!single_win && prof && prof->hint_stride >= 64u && prof->hint_stride <= 65536u)
                add_unique_stride(wi.strides, &ns, 8, prof->hint_stride);
            wi.num_strides = (uint8_t)ns;
            lz0_populate_win_diag(&wi, fam);
            if (prof && prof->hint_stereo_16)
                wi.is_stereo_16 = 1;
            wi.local_tab = (!wi.is_high_entropy && wi.num_strides > 0 && wi.bpp == 0) ? 1u : 0u;
        }
        lz0_detect_apply_win_info(f, &wi);
        return 0;
    }

    uint32_t g_strides[8] = {0};
    int g_ns = 0;
    uint32_t g_bpp = 0;
    if (f->opts.max_candidates >= 16) {
        g_ns = lz0_detect_strides(in, n, g_strides, 8, 0);
        if (prof && prof->hint_bpp >= 2u && prof->hint_bpp <= 8u)
            add_unique_stride(g_strides, &g_ns, 8, prof->hint_bpp);
        if (prof && prof->hint_stride >= 64u && prof->hint_stride <= 65536u)
            add_unique_stride(g_strides, &g_ns, 8, prof->hint_stride);
        for (int i = 0; i < g_ns; i++) {
            if (g_strides[i] >= 2u && g_strides[i] <= 8u && g_bpp == 0)
                g_bpp = g_strides[i];
        }
    }
    uint8_t g_num_strides = (uint8_t)g_ns;
    uint32_t nw = pre_wins ? pre_nw : ((n + LZ0_WIN_SIZE - 1u) >> LZ0_WIN_SHIFT);
    lz0_win_info *wins =
        pre_wins ? pre_wins : (lz0_win_info *)calloc((size_t)nw, sizeof(lz0_win_info));
    if (!wins) {
        lz0_win_info wi;
        memset(&wi, 0, sizeof(wi));
        wi.is_high_entropy = (uint8_t)lz0_detect_high_entropy(in, n);
        wi.num_strides = g_num_strides;
        memcpy(wi.strides, g_strides, sizeof(g_strides));
        lz0_populate_win_diag(&wi, fam);
        wi.local_tab = (!wi.is_high_entropy && wi.num_strides > 0 && wi.bpp == 0) ? 1u : 0u;
        lz0_detect_apply_win_info(f, &wi);
        return 0;
    }

    for (uint32_t w = 0; w < nw; w++) {
        uint32_t off = w << LZ0_WIN_SHIFT;
        uint32_t wlen = n - off;
        if (wlen > LZ0_WIN_SIZE)
            wlen = LZ0_WIN_SIZE;
        lz0_win_info *wi = &wins[w];
        if (!pre_wins) {
            wi->is_high_entropy =
                (wlen >= 1024u)
                    ? (uint8_t)lz0_detect_high_entropy(in + off, wlen)
                    : (w > 0 ? wins[w - 1u].is_high_entropy : 0);
        }

        /* Re-evaluate family locally on later windows so mixed/concatenated blobs
         * can recover raw media, structured tables, or text inside a file. */
        lz0_buf_profile wprof;
        memset(&wprof, 0, sizeof(wprof));
        lz0_data_family_t wfam = fam;
        int win_new_magic = 0;
        if (w == 0 && prof) {
            wprof = *prof;
            wfam = prof->family;
        } else if (w > 0 && wlen >= 64u) {
            lz0_detect_profile(in + off, wlen, &wprof);
            if (wprof.family != LZ0_FAM_UNKNOWN && wprof.family != LZ0_FAM_TEXT) {
                wfam = wprof.family;
                win_new_magic = 1;
            } else if (fam == LZ0_FAM_TEXT || fam == LZ0_FAM_COMPRESSED) {
                wfam = (wprof.family == LZ0_FAM_TEXT)
                           ? LZ0_FAM_TEXT
                           : (wi->is_high_entropy ? LZ0_FAM_COMPRESSED : LZ0_FAM_UNKNOWN);
            } else if ((fam == LZ0_FAM_IMAGE_RAW || fam == LZ0_FAM_AUDIO_PCM) &&
                       wprof.family == LZ0_FAM_TEXT) {
                wfam = LZ0_FAM_TEXT;
            }
        }

        if (f->opts.max_candidates >= 16) {
            if (wfam == LZ0_FAM_TEXT) {
                if (fam == LZ0_FAM_TEXT) {
                    wi->num_strides = g_num_strides;
                    memcpy(wi->strides, g_strides, sizeof(g_strides));
                    lz0_populate_win_diag(wi, LZ0_FAM_TEXT);
                } else {
                    wi->num_strides = 0;
                    wi->bpp = 0;
                    wi->is_stereo_16 = 0;
                    wi->num_diag = 0;
                    wi->local_tab = 0;
                }
                continue;
            }

            uint32_t local_bpp = lz0_win_detect_bpp(in + off, wlen);
            if (win_new_magic && wprof.hint_bpp >= 2u && wprof.hint_bpp <= 8u && local_bpp == 0u)
                local_bpp = wprof.hint_bpp;

            if (win_new_magic && (wprof.hint_bpp > 0 || wprof.hint_stride > 0)) {
                int nws = 0;
                if (wprof.hint_bpp >= 2u && wprof.hint_bpp <= 8u)
                    add_unique_stride(wi->strides, &nws, 8, wprof.hint_bpp);
                if (wprof.hint_stride >= 64u && wprof.hint_stride <= 65536u)
                    add_unique_stride(wi->strides, &nws, 8, wprof.hint_stride);
                nws = lz0_detect_strides_win(in + off, wlen, wi->strides, nws, 8);
                wi->num_strides = (uint8_t)nws;
            } else if (local_bpp > 0 && (g_bpp == 0 || fam == LZ0_FAM_TEXT || fam == LZ0_FAM_COMPRESSED)) {
                if (w > 0 && wins[w - 1u].bpp == local_bpp && wins[w - 1u].num_strides > 0) {
                    wi->num_strides = wins[w - 1u].num_strides;
                    memcpy(wi->strides, wins[w - 1u].strides, sizeof(wi->strides));
                } else {
                    wi->num_strides =
                        (uint8_t)lz0_detect_strides_win(in + off, wlen, wi->strides, 0, 8);
                }
                if (wi->num_strides <= 1 && wlen >= 4096u) {
                    static const uint32_t row_cands[] = {
                        512, 640, 768, 960, 1024, 1280, 1536, 1600, 1920,
                        2048, 2560, 3072, 3840, 4096, 4800, 5760, 6144, 7200, 7680, 8192
                    };
                    uint32_t best_r = 0;
                    double best_rate = 0.22;
                    for (int rc = 0; rc < (int)(sizeof(row_cands) / sizeof(row_cands[0])); rc++) {
                        uint32_t p = row_cands[rc];
                        if (p < wlen && wlen - p >= 1024u) {
                            uint32_t tl = wlen - p;
                            if (tl > 8192u)
                                tl = 8192u;
                            size_t eq = lz0_simd_count_eq(in + off + p, in + off, tl, 4u);
                            double rt = (double)eq / (double)((tl + 3u) / 4u);
                            if (rt > best_rate) {
                                best_rate = rt;
                                best_r = p;
                            }
                        }
                    }
                    if (best_r > 0 && wi->num_strides < 8) {
                        int nws = (int)wi->num_strides;
                        add_unique_stride(wi->strides, &nws, 8, best_r);
                        wi->num_strides = (uint8_t)nws;
                    }
                }
            } else if (g_bpp > 0 && local_bpp == 0) {
                int kept = 0;
                for (int i = 0; i < (int)g_num_strides; i++) {
                    if (g_strides[i] > 8u)
                        wi->strides[kept++] = g_strides[i];
                }
                wi->num_strides = (uint8_t)kept;
            } else {
                wi->num_strides = g_num_strides;
                memcpy(wi->strides, g_strides, sizeof(g_strides));
            }
            lz0_populate_win_diag(wi, wfam);
            if (wprof.hint_stereo_16 && wi->bpp == 4u)
                wi->is_stereo_16 = 1u;
            if (!wi->is_high_entropy && wi->bpp == 0 && local_bpp == 0 && wlen >= 512u &&
                (g_num_strides > 0 || wfam == LZ0_FAM_UNKNOWN || win_new_magic)) {
                uint32_t ls[8];
                int ln = lz0_detect_strides_win(in + off, wlen, ls, 0, 8);
                int has_tab = 0;
                for (int k = 0; k < ln; k++) {
                    if (ls[k] > 8u) {
                        has_tab = 1;
                        break;
                    }
                }
                if (has_tab) {
                    wi->local_tab = 1u;
                    if (wi->num_strides == 0) {
                        int nws = 0;
                        for (int k = 0; k < ln && nws < 8; k++)
                            add_unique_stride(wi->strides, &nws, 8, ls[k]);
                        wi->num_strides = (uint8_t)nws;
                        lz0_populate_win_diag(wi, wfam);
                    }
                }
            }
        }
    }
    f->wins = wins;
    f->n_wins = nw;
    f->cur_win = 0;
    lz0_detect_apply_win_info(f, &wins[0]);
    return 0;
}

