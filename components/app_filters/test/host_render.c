// SPDX-License-Identifier: Apache-2.0
/* Host check for the filter engine: renders every filter from a raw RGB565
 * 480x480 source, reports timing and writes raw RGB565 outputs.
 * Build: gcc -O2 -I../include -I.. host_render.c ../nc_*.c -lm -o host_render
 * Usage: host_render <source.rgb565> <out_dir> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nc_filters.h"

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int write_raw(const char *dir, const char *name, const char *suffix, const uint16_t *px)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s_%s.rgb565", dir, name, suffix);
    FILE *f = fopen(path, "wb");
    if (!f) {
        return -1;
    }
    const size_t w = fwrite(px, sizeof(uint16_t), NC_FRAME * NC_FRAME, f);
    fclose(f);
    return w == NC_FRAME * NC_FRAME ? 0 : -1;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s source.rgb565 out_dir\n", argv[0]);
        return 2;
    }
    uint16_t *src = malloc(NC_FRAME * NC_FRAME * 2), *dst = malloc(NC_FRAME * NC_FRAME * 2);
    FILE *f = fopen(argv[1], "rb");
    if (!src || !dst || !f || fread(src, 2, NC_FRAME * NC_FRAME, f) != NC_FRAME * NC_FRAME) {
        fprintf(stderr, "cannot read source\n");
        return 1;
    }
    fclose(f);
    nc_engine_t *engine = NULL;
    if (nc_engine_create(malloc, free, &engine) != 0) {
        fprintf(stderr, "engine alloc failed\n");
        return 1;
    }
    nc_look_t look;
    nc_look_default(&look);
    if (nc_look_sanitize(&look)) {
        fprintf(stderr, "FAIL: defaults are not sanitized\n");
        return 1;
    }
    int failures = 0;
    for (int fi = 0; fi < NC_FILTER_COUNT; ++fi) {
        look.filter = (nc_filter_t)fi;
        const nc_filter_desc_t *d = nc_filter_desc(look.filter);
        if (fi == NC_FILTER_RETIRED_5) {
            continue;
        }
        const int warm = 20;
        double t0 = now_ms();
        for (int i = 0; i < warm; ++i) {
            failures += nc_engine_render(engine, &look, src, dst, NC_QUALITY_PREVIEW) != 0;
        }
        const double preview_ms = (now_ms() - t0) / warm;
        failures += write_raw(argv[2], d->name, "preview", dst) != 0;
        t0 = now_ms();
        failures += nc_engine_render(engine, &look, src, dst, NC_QUALITY_CAPTURE) != 0;
        const double capture_ms = now_ms() - t0;
        failures += write_raw(argv[2], d->name, "capture", dst) != 0;
        printf("%-10s preview %6.1f ms  capture %6.1f ms\n", d->name, preview_ms, capture_ms);
    }
    /* Every option of every choice parameter and the extremes must render. */
    for (int fi = 0; fi < NC_FILTER_COUNT; ++fi) {
        look.filter = (nc_filter_t)fi;
        const nc_filter_desc_t *d = nc_filter_desc(look.filter);
        for (int p = 0; p < d->param_count; ++p) {
            const int32_t keep = look.values[fi][p];
            const int32_t probes[2] = { d->params[p].min, d->params[p].max };
            for (int q = 0; q < 2; ++q) {
                look.values[fi][p] = probes[q];
                for (int quality = 0; quality < 2; ++quality) {
                    if (nc_engine_render(engine, &look, src, dst, (nc_quality_t)quality) != 0) {
                        printf("FAIL %s %s=%ld quality=%d\n", d->name, d->params[p].label,
                               (long)probes[q], quality);
                        ++failures;
                    }
                }
            }
            look.values[fi][p] = keep;
        }
    }
    char text[24];
    nc_param_format(&nc_filter_desc(NC_FILTER_SUNFLOWER)->params[2], 13751, text, sizeof(text));
    printf("format check: %s\n", text);
    nc_engine_destroy(engine);
    free(src);
    free(dst);
    printf(failures ? "FAILURES: %d\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
