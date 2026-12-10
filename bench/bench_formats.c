#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <lz4.h>
#include <lz4hc.h>
#include <zlib.h>
#include <zstd.h>

#include "lz0.h"
#include "lz0dec.h"

typedef enum {
    CAT_TEXT_STRUCT = 0,
    CAT_BINARY_DATA = 1,
    CAT_MEDIA_RAW   = 2,
    CAT_COMPRESSED  = 3,
    CAT_COUNT       = 4
} file_cat_t;

static const char *cat_names[CAT_COUNT] = {
    "Text / Markup / Code / SQL",
    "Binaries / 3D / Telemetry",
    "Raw Media (WAV / BMP / TGA)",
    "Pre-compressed (MP3 / JPG / PNG / DOCX)"
};

typedef enum {
    CODEC_LZ0 = 0,
    CODEC_LZ4,
    CODEC_LZ4HC,
    CODEC_ZLIB,
    CODEC_ZSTD
} codec_kind_t;

typedef struct {
    const char *name;
    codec_kind_t kind;
    int level;
} codec_spec_t;

static const codec_spec_t CODECS[] = {
    { "lz0 -1",   CODEC_LZ0,   1 },
    { "lz0 -6",   CODEC_LZ0,   6 },
    { "lz0 -9",   CODEC_LZ0,   9 },
    { "lz4",      CODEC_LZ4,   1 },
    { "lz4hc -9", CODEC_LZ4HC, 9 },
    { "zlib -1",  CODEC_ZLIB,  1 },
    { "zlib -6",  CODEC_ZLIB,  6 },
    { "zlib -9",  CODEC_ZLIB,  9 },
    { "zstd -1",  CODEC_ZSTD,  1 },
    { "zstd -3",  CODEC_ZSTD,  3 },
    { "zstd -9",  CODEC_ZSTD,  9 },
};
enum { NUM_CODECS = (int)(sizeof(CODECS) / sizeof(CODECS[0])) };

typedef struct {
    size_t comp_sz;
    double enc_ns;
    double dec_ns;
    int ok;
} codec_res_t;

typedef struct {
    const char *path;
    const char *base;
    file_cat_t cat;
    size_t raw_sz;
    codec_res_t res[NUM_CODECS];
} file_row_t;

typedef struct {
    ZSTD_CCtx *zc;
    ZSTD_DCtx *zd;
} bench_ctx_t;

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static unsigned char *read_file_all(const char *path, size_t *sz_out) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }
    unsigned char *p = (unsigned char *)malloc((size_t)sz);
    if (!p) {
        fclose(f);
        return NULL;
    }
    if (fread(p, 1, (size_t)sz, f) != (size_t)sz) {
        free(p);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *sz_out = (size_t)sz;
    return p;
}

static int ends_with_ci(const char *s, const char *sfx) {
    size_t sl = strlen(s);
    size_t xl = strlen(sfx);
    if (sl < xl)
        return 0;
    const char *p = s + (sl - xl);
    for (size_t i = 0; i < xl; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)sfx[i]))
            return 0;
    }
    return 1;
}

static file_cat_t classify_path(const char *path) {
    if (ends_with_ci(path, ".mp3") || ends_with_ci(path, ".jpg") ||
        ends_with_ci(path, ".jpeg") || ends_with_ci(path, ".png") ||
        ends_with_ci(path, ".webp") || ends_with_ci(path, ".gif") ||
        ends_with_ci(path, ".flac") || ends_with_ci(path, ".mp4") ||
        ends_with_ci(path, ".m4a") || ends_with_ci(path, ".ogg") ||
        ends_with_ci(path, ".opus") || ends_with_ci(path, ".docx") ||
        ends_with_ci(path, ".xlsx") || ends_with_ci(path, ".pptx") ||
        ends_with_ci(path, ".zip") || ends_with_ci(path, ".gz") ||
        ends_with_ci(path, ".zst") || ends_with_ci(path, ".xz") ||
        ends_with_ci(path, ".pdf") || ends_with_ci(path, ".webm"))
        return CAT_COMPRESSED;
    if (ends_with_ci(path, ".wav") || ends_with_ci(path, ".aiff") ||
        ends_with_ci(path, ".aif") || ends_with_ci(path, ".bmp") ||
        ends_with_ci(path, ".tga") || ends_with_ci(path, ".ppm") ||
        ends_with_ci(path, ".pgm") || ends_with_ci(path, ".tif") ||
        ends_with_ci(path, ".tiff") || ends_with_ci(path, ".hdr") ||
        ends_with_ci(path, ".raw") || ends_with_ci(path, ".pcm"))
        return CAT_MEDIA_RAW;
    if (ends_with_ci(path, ".bin") || ends_with_ci(path, ".exe") ||
        ends_with_ci(path, ".dll") || ends_with_ci(path, ".so") ||
        ends_with_ci(path, ".wasm") || ends_with_ci(path, ".stl") ||
        ends_with_ci(path, ".xls") || ends_with_ci(path, ".tar") ||
        ends_with_ci(path, ".sqlite") || ends_with_ci(path, ".db") ||
        ends_with_ci(path, ".pcap") || ends_with_ci(path, ".iso") ||
        ends_with_ci(path, ".npy") || ends_with_ci(path, ".fits") ||
        ends_with_ci(path, ".ttf") || ends_with_ci(path, ".otf") ||
        ends_with_ci(path, "/sum") || ends_with_ci(path, "/ptt5"))
        return CAT_BINARY_DATA;
    return CAT_TEXT_STRUCT;
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static size_t codec_dst_bound(codec_kind_t kind, size_t in_sz) {
    switch (kind) {
    case CODEC_LZ0:
        return in_sz + in_sz / 4u + 1024u;
    case CODEC_LZ4:
    case CODEC_LZ4HC:
        return (size_t)LZ4_compressBound((int)in_sz);
    case CODEC_ZLIB:
        return (size_t)compressBound((uLong)in_sz);
    case CODEC_ZSTD:
        return ZSTD_compressBound(in_sz);
    }
    return in_sz + 1024u;
}

static int compress_once(const codec_spec_t *c, bench_ctx_t *ctx,
                         const unsigned char *in, size_t in_sz,
                         unsigned char *dst_buf, size_t dst_cap,
                         unsigned char **out_ptr, size_t *out_sz, int *owns_out) {
    *owns_out = 0;
    if (c->kind == CODEC_LZ0) {
        lz0_config cfg;
        lz0_config_level(&cfg, c->level);
        unsigned char *lz0_out = NULL;
        size_t lz0_sz = 0;
        if (lz0_compress(in, in_sz, &lz0_out, &lz0_sz, &cfg, NULL) != 0)
            return -1;
        *out_ptr = lz0_out;
        *out_sz = lz0_sz;
        *owns_out = 1;
        return 0;
    }
    if (c->kind == CODEC_LZ4 || c->kind == CODEC_LZ4HC) {
        int r = (c->kind == CODEC_LZ4)
                    ? LZ4_compress_default((const char *)in, (char *)dst_buf,
                                           (int)in_sz, (int)dst_cap)
                    : LZ4_compress_HC((const char *)in, (char *)dst_buf,
                                      (int)in_sz, (int)dst_cap, c->level);
        if (r <= 0)
            return -1;
        *out_ptr = dst_buf;
        *out_sz = (size_t)r;
        return 0;
    }
    if (c->kind == CODEC_ZLIB) {
        uLongf dest_len = (uLongf)dst_cap;
        if (compress2(dst_buf, &dest_len, in, (uLong)in_sz, c->level) != Z_OK)
            return -1;
        *out_ptr = dst_buf;
        *out_sz = (size_t)dest_len;
        return 0;
    }
    size_t r = ZSTD_compressCCtx(ctx->zc, dst_buf, dst_cap, in, in_sz, c->level);
    if (ZSTD_isError(r))
        return -1;
    *out_ptr = dst_buf;
    *out_sz = r;
    return 0;
}

static int decompress_once(const codec_spec_t *c, bench_ctx_t *ctx,
                           const unsigned char *comp, size_t comp_sz,
                           unsigned char *dec, size_t raw_sz) {
    if (c->kind == CODEC_LZ0) {
        if (comp_sz <= (size_t)INT_MAX && raw_sz <= (size_t)INT_MAX) {
            int r = lz0dec_fast(comp, (int)comp_sz, dec, (int)raw_sz);
            return (r == (int)raw_sz) ? 0 : -1;
        }
        int64_t r = lz0_decompress_ex(comp, comp_sz, dec, raw_sz);
        return (r == (int64_t)raw_sz) ? 0 : -1;
    }
    if (c->kind == CODEC_LZ4 || c->kind == CODEC_LZ4HC) {
        int r = LZ4_decompress_safe((const char *)comp, (char *)dec,
                                    (int)comp_sz, (int)raw_sz);
        return (r == (int)raw_sz) ? 0 : -1;
    }
    if (c->kind == CODEC_ZLIB) {
        uLongf dest_len = (uLongf)raw_sz;
        int rc = uncompress(dec, &dest_len, comp, (uLong)comp_sz);
        return (rc == Z_OK && dest_len == (uLongf)raw_sz) ? 0 : -1;
    }
    size_t r = ZSTD_decompressDCtx(ctx->zd, dec, raw_sz, comp, comp_sz);
    return (!ZSTD_isError(r) && r == raw_sz) ? 0 : -1;
}

static codec_res_t bench_codec_on_file(const codec_spec_t *c, bench_ctx_t *ctx,
                                       const unsigned char *in, size_t in_sz,
                                       unsigned char *dst_buf, size_t dst_cap,
                                       unsigned char *dec_buf, int quick) {
    codec_res_t res = { 0, 0.0, 0.0, 0 };
    if (in_sz > (size_t)INT_MAX)
        return res;

    int min_enc = quick ? 1 : 3;
    int min_dec = quick ? 2 : 5;
    double enc_budget_ns = quick ? 5e6 : 35e6;
    double dec_budget_ns = quick ? 5e6 : 45e6;
    const int max_runs = 200;

    unsigned char *saved_comp = NULL;
    size_t saved_sz = 0;

    /* Untimed warm-up run + capture compressed payload for decode benchmark. */
    unsigned char *out_ptr = NULL;
    size_t out_sz = 0;
    int owns = 0;
    double tw0 = now_ns();
    if (compress_once(c, ctx, in, in_sz, dst_buf, dst_cap, &out_ptr, &out_sz, &owns) != 0)
        return res;
    double warm_ns = now_ns() - tw0;
    if (owns) {
        saved_comp = out_ptr;
        saved_sz = out_sz;
    } else {
        saved_comp = (unsigned char *)malloc(out_sz > 0 ? out_sz : 1u);
        if (!saved_comp)
            return res;
        memcpy(saved_comp, out_ptr, out_sz);
        saved_sz = out_sz;
    }

    if (warm_ns >= 400e6)
        min_enc = 1;
    else if (warm_ns >= 100e6 && min_enc > 2)
        min_enc = 2;

    double best_enc = 1e18;
    double total_enc = 0.0;
    for (int r = 0; r < max_runs; r++) {
        unsigned char *p = NULL;
        size_t sz = 0;
        int ow = 0;
        double t0 = now_ns();
        int rc = compress_once(c, ctx, in, in_sz, dst_buf, dst_cap, &p, &sz, &ow);
        double dt = now_ns() - t0;
        if (ow)
            free(p);
        if (rc != 0) {
            free(saved_comp);
            return res;
        }
        if (dt < best_enc)
            best_enc = dt;
        total_enc += dt;
        if (r + 1 >= min_enc && total_enc >= enc_budget_ns)
            break;
    }

    /* Warm-up decode + exact byte verification. */
    if (decompress_once(c, ctx, saved_comp, saved_sz, dec_buf, in_sz) != 0 ||
        memcmp(dec_buf, in, in_sz) != 0) {
        fprintf(stderr, "FAIL: round-trip mismatch for codec '%s'\n", c->name);
        free(saved_comp);
        return res;
    }

    double best_dec = 1e18;
    double total_dec = 0.0;
    for (int r = 0; r < max_runs; r++) {
        double t0 = now_ns();
        int rc = decompress_once(c, ctx, saved_comp, saved_sz, dec_buf, in_sz);
        double dt = now_ns() - t0;
        if (rc != 0) {
            free(saved_comp);
            return res;
        }
        if (dt < best_dec)
            best_dec = dt;
        total_dec += dt;
        if (r + 1 >= min_dec && total_dec >= dec_budget_ns)
            break;
    }

    free(saved_comp);
    res.comp_sz = saved_sz;
    res.enc_ns = best_enc;
    res.dec_ns = best_dec;
    res.ok = 1;
    return res;
}

static double mbs(size_t bytes, double ns) {
    if (ns <= 0.0)
        return 0.0;
    return ((double)bytes / (1024.0 * 1024.0)) / (ns / 1e9);
}

static const char *DEFAULT_CORPUS[] = {
    /* Real Text / Structured / Markup / Bio / 3D ASCII (50 KiB - 1 MiB & > 1 MiB) */
    "bench/corpus/alice29.txt",
    "bench/corpus/lcet10.txt",
    "bench/real_corpus/med_tsconfig.json",
    "bench/real_corpus/med_population.csv",
    "bench/real_corpus/med_chinook.sql",
    "bench/real_corpus/med_reflex.svg",
    "bench/corpus/dickens_5m.txt",
    "bench/real_corpus/silesia_reymont.txt",
    "bench/real_corpus/silesia_xml.xml",
    "bench/real_corpus/airport_codes.csv",
    "bench/real_corpus/countries.geojson",
    "bench/real_corpus/github_events.json",
    "bench/real_corpus/employees_dept.sql",
    "bench/real_corpus/ics_dns.log",
    "bench/real_corpus/ecoli.fasta",
    "bench/real_corpus/harta_racovita.svg",
    "bench/real_corpus/stanford_bunny.obj",
    /* Real Databases / Tarball / PCAP / Fonts / Binaries (50 KiB - 1 MiB & > 1 MiB) */
    "bench/ext_corpus/lz0_arm64_elf.bin",
    "bench/corpus/lz0_win64.exe",
    "bench/ext_corpus/lz0_wasm32.wasm",
    "bench/corpus/ptt5",
    "bench/real_corpus/med_wireshark.pcap",
    "bench/real_corpus/med_Inter.ttf",
    "bench/real_corpus/med_chinook.sqlite",
    "bench/real_corpus/sakila.sqlite",
    "bench/real_corpus/silesia_osdb.db",
    "bench/real_corpus/silesia_ooffice.dll",
    "bench/real_corpus/silesia_sao.bin",
    "bench/real_corpus/NotoSans.ttf",
    "bench/real_corpus/lz4_src.tar",
    "bench/real_corpus/wireshark.pcap",
    "bench/corpus/bash_x86_64.bin",
    /* Real Raw Media (50 KiB - 1 MiB & > 1 MiB) */
    "bench/real_corpus/med_ekia.wav",
    "bench/real_corpus/silesia_mr.raw",
    "bench/real_corpus/silesia_xray.raw",
    "bench/real_corpus/london_rain.wav",
    "bench/real_corpus/ball_bearing_raw.bmp",
    /* Real Pre-compressed / Multimedia / Documents (50 KiB - 1 MiB & > 1 MiB) */
    "bench/real_corpus/med_markitdown.docx",
    "bench/real_corpus/med_omega.webp",
    "bench/real_corpus/med_sw_ke.flac",
    "bench/real_corpus/med_flycatcher.mp3",
    "bench/real_corpus/med_mtr_hk.jpg",
    "bench/real_corpus/med_wasp.png",
    "bench/real_corpus/med_an_calor.pdf",
    "bench/real_corpus/synthwave.flac",
    "bench/real_corpus/swansong.ogg",
    "bench/real_corpus/poe_tale.mp3",
    "bench/real_corpus/bookshop.jpg",
    "bench/real_corpus/ball_bearing.png",
    "bench/real_corpus/brandwezen.tif",
    "bench/real_corpus/omakuva.webp",
    "bench/real_corpus/ozone_layer.gif",
    "bench/real_corpus/big_buck_bunny.mp4",
    "bench/real_corpus/nasa_manual.pdf",
};

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [--quick] [--medium] [--large] [--csv <out.csv>] [files...]\n", prog);
}

int main(int argc, char **argv) {
    int quick = 0;
    int medium_only = 0;
    int large_only = 0;
    const char *csv_path = NULL;
    const char **user_files = (const char **)malloc((size_t)(argc + 1) * sizeof(char *));
    int n_user = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            free((void *)user_files);
            return 0;
        }
        if (strcmp(argv[i], "--quick") == 0) {
            quick = 1;
            continue;
        }
        if (strcmp(argv[i], "--medium") == 0) {
            medium_only = 1;
            continue;
        }
        if (strcmp(argv[i], "--large") == 0) {
            large_only = 1;
            continue;
        }
        if (strcmp(argv[i], "--csv") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "error: missing path for --csv\n");
                free((void *)user_files);
                return 1;
            }
            csv_path = argv[++i];
            continue;
        }
        user_files[n_user++] = argv[i];
    }

    const char **paths = n_user > 0 ? user_files : DEFAULT_CORPUS;
    int n_paths = n_user > 0 ? n_user : (int)(sizeof(DEFAULT_CORPUS) / sizeof(DEFAULT_CORPUS[0]));

    file_row_t *rows = (file_row_t *)calloc((size_t)n_paths, sizeof(file_row_t));
    if (!rows) {
        free((void *)user_files);
        return 1;
    }

    bench_ctx_t ctx = { ZSTD_createCCtx(), ZSTD_createDCtx() };
    if (!ctx.zc || !ctx.zd) {
        fprintf(stderr, "error: failed to allocate ZSTD contexts\n");
        ZSTD_freeCCtx(ctx.zc);
        ZSTD_freeDCtx(ctx.zd);
        free(rows);
        free((void *)user_files);
        return 1;
    }

    FILE *csv_fp = NULL;
    if (csv_path) {
        csv_fp = fopen(csv_path, "w");
        if (!csv_fp) {
            fprintf(stderr, "error: cannot open CSV '%s'\n", csv_path);
            ZSTD_freeCCtx(ctx.zc);
            ZSTD_freeDCtx(ctx.zd);
            free(rows);
            free((void *)user_files);
            return 1;
        }
        fprintf(csv_fp, "file,category,raw_bytes,codec,comp_bytes,ratio_pct,enc_mbs,dec_mbs\n");
    }

    int n_rows = 0;
    for (int p = 0; p < n_paths; p++) {
        size_t raw_sz = 0;
        unsigned char *in = read_file_all(paths[p], &raw_sz);
        if (!in) {
            fprintf(stderr, "[skip] missing or empty: %s\n", paths[p]);
            continue;
        }
        if (large_only && raw_sz < 4u * 1024u * 1024u) {
            free(in);
            continue;
        }
        if (medium_only && (raw_sz < 50u * 1024u || raw_sz > 1024u * 1024u)) {
            free(in);
            continue;
        }
        size_t dst_cap = 0;
        for (int c = 0; c < NUM_CODECS; c++) {
            size_t b = codec_dst_bound(CODECS[c].kind, raw_sz);
            if (b > dst_cap)
                dst_cap = b;
        }
        unsigned char *dst_buf = (unsigned char *)malloc(dst_cap);
        unsigned char *dec_buf = (unsigned char *)malloc(raw_sz);
        if (!dst_buf || !dec_buf) {
            free(in);
            free(dst_buf);
            free(dec_buf);
            continue;
        }

        file_row_t *row = &rows[n_rows++];
        row->path = paths[p];
        row->base = base_name(paths[p]);
        row->cat = classify_path(paths[p]);
        row->raw_sz = raw_sz;

        printf("Benchmarking %-28s (%9zu B)...\n", row->base, raw_sz);
        fflush(stdout);
        for (int c = 0; c < NUM_CODECS; c++) {
            row->res[c] = bench_codec_on_file(&CODECS[c], &ctx, in, raw_sz,
                                              dst_buf, dst_cap, dec_buf, quick);
            if (csv_fp && row->res[c].ok) {
                double ratio = (double)row->res[c].comp_sz * 100.0 / (double)raw_sz;
                fprintf(csv_fp, "%s,%s,%zu,%s,%zu,%.2f,%.2f,%.2f\n",
                        row->base, cat_names[row->cat], raw_sz, CODECS[c].name,
                        row->res[c].comp_sz, ratio,
                        mbs(raw_sz, row->res[c].enc_ns),
                        mbs(raw_sz, row->res[c].dec_ns));
            }
        }
        free(in);
        free(dst_buf);
        free(dec_buf);
    }

    if (csv_fp)
        fclose(csv_fp);

    /* Per-file Ratio & Speed matrix */
    printf("\n=== Detailed Multi-Format Results (Ratio %% | Enc MB/s | Dec MB/s) ===\n");
    for (int cat = 0; cat < CAT_COUNT; cat++) {
        int has_any = 0;
        for (int r = 0; r < n_rows; r++) {
            if ((int)rows[r].cat == cat) {
                has_any = 1;
                break;
            }
        }
        if (!has_any)
            continue;

        printf("\n## %s\n", cat_names[cat]);
        printf("%-26s %10s", "File", "Raw B");
        for (int c = 0; c < NUM_CODECS; c++)
            printf(" | %-19s", CODECS[c].name);
        printf("\n");

        for (int r = 0; r < n_rows; r++) {
            if ((int)rows[r].cat != cat)
                continue;
            printf("%-26.26s %10zu", rows[r].base, rows[r].raw_sz);
            for (int c = 0; c < NUM_CODECS; c++) {
                codec_res_t *cr = &rows[r].res[c];
                if (!cr->ok) {
                    printf(" | %-19s", "ERR");
                } else {
                    double pct = (double)cr->comp_sz * 100.0 / (double)rows[r].raw_sz;
                    double em = mbs(rows[r].raw_sz, cr->enc_ns);
                    double dm = mbs(rows[r].raw_sz, cr->dec_ns);
                    printf(" | %5.1f%% %5.0f/%5.0f", pct, em, dm);
                }
            }
            printf("\n");
        }
    }

    /* Aggregate summaries: 50K-1M Compressible, >1M Compressible, Pre-compressed, Overall */
    printf("\n=== Aggregate Byte-Weighted Summary ===\n");
    for (int group = 0; group < 4; group++) {
        const char *gname = (group == 0) ? "Compressible 50 KiB - 1 MiB (Text + Bin + RawMedia)"
                          : (group == 1) ? "Compressible > 1 MiB (Text + Bin + RawMedia)"
                          : (group == 2) ? "Pre-compressed (MP3 / JPG / PNG / WebP / FLAC / DOCX / PDF / MP4)"
                                         : "ALL FILES COMBINED";
        size_t tot_raw = 0;
        size_t tot_comp[NUM_CODECS];
        double sum_enc_ns[NUM_CODECS];
        double sum_dec_ns[NUM_CODECS];
        memset(tot_comp, 0, sizeof(tot_comp));
        memset(sum_enc_ns, 0, sizeof(sum_enc_ns));
        memset(sum_dec_ns, 0, sizeof(sum_dec_ns));

        for (int r = 0; r < n_rows; r++) {
            int is_comp = (rows[r].cat != CAT_COMPRESSED);
            int match = (group == 3) ||
                        (group == 0 && is_comp && rows[r].raw_sz <= 1024u * 1024u) ||
                        (group == 1 && is_comp && rows[r].raw_sz > 1024u * 1024u) ||
                        (group == 2 && !is_comp);
            if (!match)
                continue;
            tot_raw += rows[r].raw_sz;
            for (int c = 0; c < NUM_CODECS; c++) {
                if (rows[r].res[c].ok) {
                    tot_comp[c] += rows[r].res[c].comp_sz;
                    sum_enc_ns[c] += rows[r].res[c].enc_ns;
                    sum_dec_ns[c] += rows[r].res[c].dec_ns;
                }
            }
        }
        if (tot_raw == 0)
            continue;
        printf("\n-- %s (%zu B) --\n", gname, tot_raw);
        printf("%-10s %12s %8s %11s %11s\n", "Codec", "Total B", "Ratio", "Enc MB/s", "Dec MB/s");
        for (int c = 0; c < NUM_CODECS; c++) {
            double pct = (double)tot_comp[c] * 100.0 / (double)tot_raw;
            printf("%-10s %12zu %7.2f%% %11.1f %11.1f\n",
                   CODECS[c].name, tot_comp[c], pct,
                   mbs(tot_raw, sum_enc_ns[c]), mbs(tot_raw, sum_dec_ns[c]));
        }
    }

    ZSTD_freeCCtx(ctx.zc);
    ZSTD_freeDCtx(ctx.zd);
    free(rows);
    free((void *)user_files);
    return 0;
}

