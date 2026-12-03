/* Minimal C embedding example using liblz0 and lz0dec_min. */
#include "lz0.h"
#include "lz0dec_min.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *msg =
        "LZ0 v0.1 container & thread-safe isolated embedding example. "
        "LZ0 v0.1 container & thread-safe isolated embedding example.\n";
    size_t in_sz = strlen(msg);

    lz0_config cfg;
    lz0_config_level(&cfg, 6);
    cfg.isolated = 1;

    unsigned char *comp = NULL;
    size_t comp_sz = 0;
    if (lz0_compress_container((const unsigned char *)msg, in_sz, &comp, &comp_sz, &cfg, NULL) != 0) {
        fprintf(stderr, "compress failed\n");
        return 1;
    }

    uint32_t expected = 0;
    if (lz0_container_uncompressed_size(comp, comp_sz, &expected) != 0 || expected != (uint32_t)in_sz) {
        fprintf(stderr, "header inspect failed\n");
        free(comp);
        return 1;
    }

    unsigned char out1[256];
    unsigned char out2[256];
    int64_t r1 = lz0_decompress_container(comp, comp_sz, out1, sizeof(out1));
    int64_t r2 = lz0dec_min_ex(comp + LZ0_CONTAINER_HDR_SIZE,
                               comp_sz - LZ0_CONTAINER_HDR_SIZE,
                               out2, sizeof(out2));
    if (r1 != (int64_t)in_sz || r2 != (int64_t)in_sz ||
        memcmp(out1, msg, in_sz) != 0 || memcmp(out2, msg, in_sz) != 0) {
        fprintf(stderr, "decode mismatch (%lld, %lld)\n", (long long)r1, (long long)r2);
        free(comp);
        return 1;
    }

    printf("minimal_embed: %zu -> %zu bytes (LZ01 container), decoded=%lld B ok\n",
           in_sz, comp_sz, (long long)r1);
    free(comp);
    return 0;
}

