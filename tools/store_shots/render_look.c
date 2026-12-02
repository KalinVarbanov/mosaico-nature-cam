// SPDX-License-Identifier: Apache-2.0
/* Render one look of the filter engine at capture quality, for picking store
 * shots without clicking through the simulator.
 * Build: gcc -O2 -I../../components/app_filters/include -I../../components/app_filters
 *        render_look.c ../../components/app_filters/nc_*.c -lm -o render_look
 * Usage: render_look <src.rgb565> <out.rgb565> <filter> <palette> <invert> [v0 .. v4]
 *        filter and palette are engine indices; "-" keeps a parameter's default. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nc_filters.h"

int main(int argc, char **argv)
{
    if (argc < 6) {
        fprintf(stderr, "usage: %s src out filter palette invert [v0..v4]\n", argv[0]);
        return 2;
    }
    const size_t n = (size_t)NC_FRAME * NC_FRAME;
    uint16_t *src = malloc(n * 2), *dst = malloc(n * 2);
    FILE *f = fopen(argv[1], "rb");
    if (!src || !dst || !f || fread(src, 2, n, f) != n) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    fclose(f);
    nc_look_t look;
    nc_look_default(&look);
    look.filter = (nc_filter_t)atoi(argv[3]);
    look.palette = (uint8_t)atoi(argv[4]);
    look.invert = atoi(argv[5]) != 0;
    for (int p = 0; p < NC_MAX_PARAMS && 6 + p < argc; ++p) {
        if (strcmp(argv[6 + p], "-") != 0) {
            look.values[look.filter][p] = atoi(argv[6 + p]);
        }
    }
    nc_look_sanitize(&look);
    nc_engine_t *engine = NULL;
    if (nc_engine_create(malloc, free, &engine) != 0 ||
        nc_engine_render(engine, &look, src, dst, NC_QUALITY_CAPTURE) != 0) {
        fprintf(stderr, "render failed\n");
        return 1;
    }
    f = fopen(argv[2], "wb");
    if (!f || fwrite(dst, 2, n, f) != n) {
        fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    fclose(f);
    nc_engine_destroy(engine);
    free(src);
    free(dst);
    return 0;
}
