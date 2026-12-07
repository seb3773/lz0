#define _POSIX_C_SOURCE 200809L
#include "lz0.h"
#include "lz0dec.h"
#include "lz0_stdio.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <io.h>
#define lz0_isatty(fd) _isatty(fd)
#define lz0_fileno(fp) _fileno(fp)
#else
#include <unistd.h>
#define lz0_isatty(fd) isatty(fd)
#define lz0_fileno(fp) fileno(fp)
#endif

#ifndef S_ISREG
#ifdef _S_IFREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#else
#define S_ISREG(m) 0
#endif
#endif

typedef struct {
    int level;
    int raw;
    int c_header;
    int force;
    int keep;
    int quiet;
    const char *sym_name;
    size_t max_out;
    int max_out_set;
} cli_opts;

static size_t opt_raw_max_out(const cli_opts *opt) {
    return opt->max_out_set ? opt->max_out : LZ0_DEFAULT_RAW_MAX_OUT;
}

static size_t opt_cont_max_out(const cli_opts *opt) {
    return opt->max_out_set ? opt->max_out : LZ0_DEFAULT_CONT_MAX_OUT;
}

static void print_usage(const char *prog) {
    fprintf(stderr, "LZ0 Compressor CLI v%s\n\n", LZ0_VERSION);
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  %s c [options] <in|-> <out|->     Compress input (default level 6)\n", prog);
    fprintf(stderr, "  %s d [options] <in|-> <out|->     Decompress input\n", prog);
    fprintf(stderr, "  %s -t | --test [options] <in...>  Verify compressed file(s) in memory\n", prog);
    fprintf(stderr, "  %s -i | --info [options] <in...>  Show LZ01 header sizes and ratio\n", prog);
    fprintf(stderr, "  %s -h | --help                    Show help\n", prog);
    fprintf(stderr, "  %s -v | --version                 Show version\n\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -1..-9            Compression level (default: -6)\n");
    fprintf(stderr, "  --raw             Raw LZ0 v0.1 bitstream (omit/skip 8-byte LZ01 header)\n");
    fprintf(stderr, "  --c-header        Emit a self-contained C header (alias: --embed)\n");
    fprintf(stderr, "  --name <ident>    C symbol base name for --c-header\n");
    fprintf(stderr, "  --max-out <bytes> Max decode cap (default: 512M container, 64M --raw; K/M/G)\n");
    fprintf(stderr, "  -f, --force       Overwrite existing output file or write binary to TTY\n");
    fprintf(stderr, "  -k, --keep        Keep input file (default; accepted for CLI parity)\n");
    fprintf(stderr, "  -q, --quiet       Suppress informational messages and non-fatal notices\n");
}

static int out_regular_exists(const char *path) {
    if (strcmp(path, "-") == 0)
        return 0;
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
        return 1;
    return 0;
}

static int check_out_target(const char *out_path, const cli_opts *opt, int binary_out) {
    if (strcmp(out_path, "-") == 0) {
        if (binary_out && !opt->force && lz0_isatty(lz0_fileno(stdout))) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: refusing to write binary data to terminal (use -f to force)\n");
            return -1;
        }
        return 0;
    }
    if (!opt->force && out_regular_exists(out_path)) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: '%s' already exists (use -f to overwrite)\n", out_path);
        return -1;
    }
    return 0;
}

static int valid_c_ident(const char *s) {
    if (!s || (!isalpha((unsigned char)s[0]) && s[0] != '_'))
        return 0;
    for (size_t i = 1; s[i]; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (!isalnum(ch) && ch != '_')
            return 0;
    }
    return 1;
}

static void derive_c_ident(const char *in_path, const char *override_name,
                           char *ident, size_t cap, char *upper, size_t ucap) {
    if (override_name) {
        snprintf(ident, cap, "%s", override_name);
    } else if (strcmp(in_path, "-") == 0) {
        snprintf(ident, cap, "lz0_payload");
    } else {
        const char *base = in_path;
        for (const char *p = in_path; *p; p++) {
            if (*p == '/' || *p == '\\')
                base = p + 1;
        }
        size_t pos = 0;
        if (!*base || isdigit((unsigned char)*base))
            ident[pos++] = '_';
        for (const char *p = base; *p && pos + 5 < cap; p++) {
            unsigned char ch = (unsigned char)*p;
            ident[pos++] = (isalnum(ch) || ch == '_') ? (char)ch : '_';
        }
        snprintf(ident + pos, cap - pos, "_lz0");
    }
    size_t u = 0;
    for (; ident[u] && u + 1 < ucap; u++)
        upper[u] = (char)toupper((unsigned char)ident[u]);
    upper[u] = '\0';
}

static int write_c_header(const char *out_path, const char *in_path, const cli_opts *opt,
                          const unsigned char *data, size_t data_sz, size_t uncomp_sz) {
    char ident[128];
    char upper[128];
    derive_c_ident(in_path, opt->sym_name, ident, sizeof(ident), upper, sizeof(upper));

    size_t cap = 512u + data_sz * 6u + (data_sz / 12u + 2u) * 6u;
    char *buf = (char *)malloc(cap);
    if (!buf)
        return -1;
    size_t off = 0;
    int n = snprintf(buf + off, cap - off,
        "/* Generated by lz0 v%s (%s) */\n"
        "#ifndef %s_H\n"
        "#define %s_H\n\n"
        "#include <stddef.h>\n"
        "#include <stdint.h>\n\n"
        "#define %s_UNCOMPRESSED_SIZE %zuULL\n"
        "#define %s_COMPRESSED_SIZE %zuULL\n"
        "#define %s_IS_RAW %d\n\n"
        "static const uint8_t %s[%zu] = {\n",
        LZ0_VERSION, opt->raw ? "raw v0.1" : "LZ01 container",
        upper, upper, upper, uncomp_sz, upper, data_sz, upper, opt->raw ? 1 : 0,
        ident, data_sz > 0 ? data_sz : 1u);
    if (n < 0 || (size_t)n >= cap - off) {
        free(buf);
        return -1;
    }
    off += (size_t)n;

    for (size_t i = 0; i < data_sz; i++) {
        const char *pre = (i % 12u == 0u) ? "    " : " ";
        const char *sep = (i + 1u < data_sz) ? "," : "";
        const char *nl = ((i % 12u == 11u) || (i + 1u == data_sz)) ? "\n" : "";
        n = snprintf(buf + off, cap - off, "%s0x%02x%s%s", pre, data[i], sep, nl);
        if (n < 0 || (size_t)n >= cap - off) {
            free(buf);
            return -1;
        }
        off += (size_t)n;
    }
    n = snprintf(buf + off, cap - off, "};\n\n#endif /* %s_H */\n", upper);
    if (n < 0 || (size_t)n >= cap - off) {
        free(buf);
        return -1;
    }
    off += (size_t)n;

    int rc = lz0_cli_write(out_path, (const unsigned char *)buf, off);
    free(buf);
    return rc;
}

static int decompress_raw_auto(const unsigned char *pay, size_t psz, size_t max_out,
                               unsigned char **out_buf, size_t *out_sz) {
    if (psz == 0)
        return -1;
    size_t cap = psz * 4u;
    if (cap < 4096u)
        cap = 4096u;
    if (cap > max_out)
        cap = max_out;
    for (;;) {
        unsigned char *out = (unsigned char *)malloc(cap);
        if (!out)
            return -1;
        int64_t d;
        if (psz <= (size_t)INT_MAX && cap <= (size_t)INT_MAX)
            d = lz0dec_fast(pay, (int)psz, out, (int)cap);
        else
            d = lz0_decompress_ex(pay, psz, out, cap);
        if (d >= 0) {
            *out_buf = out;
            *out_sz = (size_t)d;
            return 0;
        }
        free(out);
        if (cap >= max_out)
            return -1;
        cap = (cap > max_out / 2u) ? max_out : cap * 2u;
    }
}

static int cmd_c(const char *in_path, const char *out_path, const cli_opts *opt) {
    if (check_out_target(out_path, opt, !opt->c_header) != 0)
        return 1;
    size_t n = 0;
    unsigned char *in = lz0_cli_read(in_path, &n);
    if (!in) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: cannot read %s\n", in_path);
        return 1;
    }
    if (n > 0xffffffffu) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: input larger than 4GiB-1\n");
        free(in);
        return 1;
    }
    if (opt->raw && n == 0) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: raw LZ0 v0.1 stream cannot represent empty input\n");
        free(in);
        return 1;
    }

    unsigned char *comp = NULL;
    size_t csz = 0;
    lz0_config cfg;
    lz0_stats st;
    lz0_config_level(&cfg, opt->level);
    int rc_comp = opt->raw
        ? lz0_compress(in, n, &comp, &csz, &cfg, &st)
        : lz0_compress_container(in, n, &comp, &csz, &cfg, &st);
    if (rc_comp != 0) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: compress failed\n");
        free(in);
        return 1;
    }

    int rc = opt->c_header
        ? write_c_header(out_path, in_path, opt, comp, csz, n)
        : lz0_cli_write(out_path, comp, csz);
    if (rc != 0 && !opt->quiet)
        fprintf(stderr, "lz0: failed to write %s\n", out_path);
    free(comp);
    free(in);
    return rc != 0;
}

static int cmd_d(const char *in_path, const char *out_path, const cli_opts *opt) {
    if (check_out_target(out_path, opt, 0) != 0)
        return 1;
    size_t n = 0;
    unsigned char *cont = lz0_cli_read(in_path, &n);
    if (!cont) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: cannot read %s\n", in_path);
        return 1;
    }

    if (opt->raw) {
        unsigned char *out = NULL;
        size_t out_sz = 0;
        if (decompress_raw_auto(cont, n, opt_raw_max_out(opt), &out, &out_sz) != 0) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: raw decompress failed (increase --max-out or corrupt stream)\n");
            free(cont);
            return 1;
        }
        int rc = lz0_cli_write(out_path, out, out_sz);
        if (rc != 0 && !opt->quiet)
            fprintf(stderr, "lz0: failed to write %s\n", out_path);
        free(out);
        free(cont);
        return rc != 0;
    }

    uint32_t sz = 0;
    if (lz0_container_uncompressed_size(cont, n, &sz) != 0) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: not a valid LZ01 container\n");
        free(cont);
        return 1;
    }
    unsigned char *pay = cont + LZ0_CONTAINER_HDR_SIZE;
    size_t psz = n - LZ0_CONTAINER_HDR_SIZE;
    if (sz == 0) {
        int rc = (lz0_cli_write(out_path, NULL, 0) != 0);
        if (rc != 0 && !opt->quiet)
            fprintf(stderr, "lz0: failed to write %s\n", out_path);
        free(cont);
        return rc;
    }
    size_t max_out = opt_cont_max_out(opt);
    if ((uint64_t)sz > (uint64_t)max_out) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: uncompressed size (%u B) exceeds --max-out (%zu B)\n",
                    sz, max_out);
        free(cont);
        return 1;
    }
    unsigned char *out = (unsigned char *)malloc(sz);
    if (!out) {
        free(cont);
        return 1;
    }
    int64_t d;
    if (psz <= (size_t)INT_MAX && sz <= (uint32_t)INT_MAX)
        d = lz0dec_fast(pay, (int)psz, out, (int)sz);
    else
        d = lz0_decompress_ex(pay, psz, out, (size_t)sz);
    if (d < 0 || (uint64_t)d != (uint64_t)sz) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: decompress failed\n");
        free(out);
        free(cont);
        return 1;
    }
    int rc = lz0_cli_write(out_path, out, (size_t)d);
    if (rc != 0 && !opt->quiet)
        fprintf(stderr, "lz0: failed to write %s\n", out_path);
    free(out);
    free(cont);
    return rc != 0;
}

static int cmd_test_one(const char *in_path, const cli_opts *opt) {
    size_t n = 0;
    unsigned char *cont = lz0_cli_read(in_path, &n);
    if (!cont) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: cannot read %s\n", in_path);
        return 1;
    }
    if (opt->raw) {
        unsigned char *out = NULL;
        size_t out_sz = 0;
        if (decompress_raw_auto(cont, n, opt_raw_max_out(opt), &out, &out_sz) != 0) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: %s: FAIL (corrupt raw stream or --max-out exceeded)\n", in_path);
            free(cont);
            return 1;
        }
        if (!opt->quiet)
            printf("%s: OK (raw %zu -> %zu B)\n", in_path, n, out_sz);
        free(out);
        free(cont);
        return 0;
    }

    uint32_t sz = 0;
    if (lz0_container_uncompressed_size(cont, n, &sz) != 0) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: %s: FAIL (invalid LZ01 header)\n", in_path);
        free(cont);
        return 1;
    }
    if (sz == 0) {
        if (!opt->quiet)
            printf("%s: OK (8 -> 0 B)\n", in_path);
        free(cont);
        return 0;
    }
    size_t max_out = opt_cont_max_out(opt);
    if ((uint64_t)sz > (uint64_t)max_out) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: %s: FAIL (uncompressed size %u B exceeds --max-out %zu B)\n",
                    in_path, sz, max_out);
        free(cont);
        return 1;
    }
    unsigned char *out = (unsigned char *)malloc(sz);
    if (!out) {
        free(cont);
        return 1;
    }
    const unsigned char *pay = cont + LZ0_CONTAINER_HDR_SIZE;
    size_t psz = n - LZ0_CONTAINER_HDR_SIZE;
    int64_t d;
    if (psz <= (size_t)INT_MAX && sz <= (uint32_t)INT_MAX)
        d = lz0dec_fast(pay, (int)psz, out, (int)sz);
    else
        d = lz0_decompress_ex(pay, psz, out, (size_t)sz);
    free(out);
    free(cont);
    if (d < 0 || (uint64_t)d != (uint64_t)sz) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: %s: FAIL (corrupt or truncated stream)\n", in_path);
        return 1;
    }
    if (!opt->quiet)
        printf("%s: OK (%zu -> %u B, %.2f%%)\n", in_path, n, sz,
               (double)n * 100.0 / (double)sz);
    return 0;
}

static int cmd_info_one(const char *in_path, const cli_opts *opt) {
    size_t n = 0;
    unsigned char *cont = lz0_cli_read(in_path, &n);
    if (!cont) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: cannot read %s\n", in_path);
        return 1;
    }
    uint32_t sz = 0;
    if (lz0_container_uncompressed_size(cont, n, &sz) != 0) {
        if (!opt->quiet)
            fprintf(stderr, "lz0: %s: not a valid LZ01 container\n", in_path);
        free(cont);
        return 1;
    }
    size_t psz = n - LZ0_CONTAINER_HDR_SIZE;
    free(cont);
    if (!opt->quiet) {
        if (sz > 0)
            printf("%s: LZ01  compressed=%zu B  payload=%zu B  uncompressed=%u B  ratio=%.2f%%\n",
                   in_path, n, psz, sz, (double)n * 100.0 / (double)sz);
        else
            printf("%s: LZ01  compressed=%zu B  payload=0 B  uncompressed=0 B  ratio=n/a\n",
                   in_path, n);
    }
    return 0;
}

static int parse_flag(int argc, char **argv, int *idx, cli_opts *opt) {
    const char *a = argv[*idx];
    if (a[0] == '-' && a[1] >= '1' && a[1] <= '9' && a[2] == '\0') {
        opt->level = a[1] - '0';
        return 1;
    }
    if (!strcmp(a, "--raw")) {
        opt->raw = 1;
        return 1;
    }
    if (!strcmp(a, "--c-header") || !strcmp(a, "--embed")) {
        opt->c_header = 1;
        return 1;
    }
    if (!strcmp(a, "-f") || !strcmp(a, "--force")) {
        opt->force = 1;
        return 1;
    }
    if (!strcmp(a, "-k") || !strcmp(a, "--keep")) {
        opt->keep = 1;
        return 1;
    }
    if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) {
        opt->quiet = 1;
        return 1;
    }
    if (!strcmp(a, "--name")) {
        if (*idx + 1 >= argc || !valid_c_ident(argv[*idx + 1])) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: --name requires a valid C identifier\n");
            return -1;
        }
        opt->sym_name = argv[++(*idx)];
        return 1;
    }
    if (!strncmp(a, "--name=", 7)) {
        if (!valid_c_ident(a + 7)) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: --name requires a valid C identifier\n");
            return -1;
        }
        opt->sym_name = a + 7;
        return 1;
    }
    if (!strcmp(a, "--max-out")) {
        if (*idx + 1 >= argc || lz0_cli_parse_size(argv[*idx + 1], &opt->max_out) != 0) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: invalid --max-out size\n");
            return -1;
        }
        opt->max_out_set = 1;
        (*idx)++;
        return 1;
    }
    if (!strncmp(a, "--max-out=", 10)) {
        if (lz0_cli_parse_size(a + 10, &opt->max_out) != 0) {
            if (!opt->quiet)
                fprintf(stderr, "lz0: invalid --max-out size\n");
            return -1;
        }
        opt->max_out_set = 1;
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    if (argc == 2) {
        if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
            print_usage(argv[0]);
            return 0;
        }
        if (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version")) {
            printf("lz0 %s\n", LZ0_VERSION);
            return 0;
        }
    }

    int mode = 0; /* 1=c, 2=d, 3=test, 4=info */
    int start = 2;
    if (!strcmp(argv[1], "c")) mode = 1;
    else if (!strcmp(argv[1], "d")) mode = 2;
    else if (!strcmp(argv[1], "-t") || !strcmp(argv[1], "--test") || !strcmp(argv[1], "t")) mode = 3;
    else if (!strcmp(argv[1], "-i") || !strcmp(argv[1], "--info") || !strcmp(argv[1], "i")) mode = 4;
    else if (argv[1][0] == '-') {
        /* Allow leading -t / -i even after -q / -f, e.g. lz0 -q -t file.lz0 */
        start = 1;
        for (int j = 1; j < argc; j++) {
            if (!strcmp(argv[j], "--")) break;
            if (!strcmp(argv[j], "-h") || !strcmp(argv[j], "--help")) { print_usage(argv[0]); return 0; }
            if (!strcmp(argv[j], "-v") || !strcmp(argv[j], "--version")) { printf("lz0 %s\n", LZ0_VERSION); return 0; }
            if (!strcmp(argv[j], "-t") || !strcmp(argv[j], "--test")) { mode = 3; break; }
            if (!strcmp(argv[j], "-i") || !strcmp(argv[j], "--info")) { mode = 4; break; }
        }
    }
    if (mode == 0) {
        print_usage(argv[0]);
        return 1;
    }

    cli_opts opt = { 6, 0, 0, 0, 1, 0, NULL, LZ0_DEFAULT_CONT_MAX_OUT, 0 };
    const char **pos = (const char **)malloc((size_t)argc * sizeof(char *));
    if (!pos)
        return 1;
    int npos = 0;
    int end_opts = 0;
    for (int i = start; i < argc; i++) {
        const char *a = argv[i];
        if (!end_opts) {
            if (!strcmp(a, "--")) {
                end_opts = 1;
                continue;
            }
            if (!strcmp(a, "-t") || !strcmp(a, "--test") || !strcmp(a, "-i") || !strcmp(a, "--info"))
                continue;
            int r = parse_flag(argc, argv, &i, &opt);
            if (r < 0) {
                free((void *)pos);
                return 1;
            }
            if (r > 0)
                continue;
            if (a[0] == '-' && a[1] != '\0') {
                if (!opt.quiet)
                    fprintf(stderr, "lz0: unknown option '%s'\n", a);
                free((void *)pos);
                return 1;
            }
        }
        pos[npos++] = a;
    }

    int rc = 1;
    if (mode == 1) {
        if (npos != 2) {
            if (!opt.quiet)
                fprintf(stderr, "usage: lz0 c [options] <in|-> <out|->\n");
        } else {
            rc = cmd_c(pos[0], pos[1], &opt);
        }
    } else if (mode == 2) {
        if (npos != 2) {
            if (!opt.quiet)
                fprintf(stderr, "usage: lz0 d [options] <in|-> <out|->\n");
        } else {
            rc = cmd_d(pos[0], pos[1], &opt);
        }
    } else if (mode == 3) {
        if (npos < 1) {
            if (!opt.quiet)
                fprintf(stderr, "usage: lz0 -t [options] <in.lz0...>\n");
        } else {
            rc = 0;
            for (int k = 0; k < npos; k++)
                rc |= cmd_test_one(pos[k], &opt);
        }
    } else if (mode == 4) {
        if (npos < 1) {
            if (!opt.quiet)
                fprintf(stderr, "usage: lz0 -i [options] <in.lz0...>\n");
        } else {
            rc = 0;
            for (int k = 0; k < npos; k++)
                rc |= cmd_info_one(pos[k], &opt);
        }
    }

    free((void *)pos);
    return rc ? 1 : 0;
}
