// SPDX-License-Identifier: Apache-2.0
/* ASCII filter: tone (and optionally contour direction) picks a glyph per
 * cell from a small built-in 8x8 font. Renders straight at 480x480: the tone
 * grid is tiny (480 / cell), so the cost is one pass of pixel writes. */
#include <math.h>
#include <string.h>

#include "nc_filters_priv.h"

/* 8x8 glyphs, one byte per row, MSB = leftmost pixel. */
enum {
    G_SPACE, G_DOT, G_COLON, G_DASH, G_EQUAL, G_PLUS, G_STAR, G_HASH, G_PERCENT, G_AT,
    G_LO_O, G_UP_O, G_ZERO, G_ONE, G_SLASH, G_BACKSLASH, G_BAR,
    G_SHADE1, G_SHADE2, G_SHADE3, G_FULL, G_COUNT
};

static const uint8_t FONT[G_COUNT][8] = {
    [G_SPACE] = { 0 },
    [G_DOT] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00 },
    [G_COLON] = { 0x00, 0x18, 0x18, 0x00, 0x00, 0x18, 0x18, 0x00 },
    [G_DASH] = { 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00 },
    [G_EQUAL] = { 0x00, 0x00, 0x7E, 0x00, 0x7E, 0x00, 0x00, 0x00 },
    [G_PLUS] = { 0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00 },
    [G_STAR] = { 0x00, 0x5A, 0x3C, 0x7E, 0x3C, 0x5A, 0x00, 0x00 },
    [G_HASH] = { 0x00, 0x24, 0x7E, 0x24, 0x24, 0x7E, 0x24, 0x00 },
    [G_PERCENT] = { 0x00, 0x62, 0x64, 0x08, 0x10, 0x26, 0x46, 0x00 },
    [G_AT] = { 0x3C, 0x42, 0x5A, 0x56, 0x5E, 0x40, 0x3C, 0x00 },
    [G_LO_O] = { 0x00, 0x00, 0x3C, 0x42, 0x42, 0x42, 0x3C, 0x00 },
    [G_UP_O] = { 0x3C, 0x42, 0x42, 0x42, 0x42, 0x42, 0x3C, 0x00 },
    [G_ZERO] = { 0x3C, 0x46, 0x4A, 0x52, 0x62, 0x42, 0x3C, 0x00 },
    [G_ONE] = { 0x08, 0x18, 0x28, 0x08, 0x08, 0x08, 0x3E, 0x00 },
    [G_SLASH] = { 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x00 },
    [G_BACKSLASH] = { 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x00 },
    [G_BAR] = { 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00 },
    [G_SHADE1] = { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 },
    [G_SHADE2] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 },
    [G_SHADE3] = { 0x77, 0xFF, 0xDD, 0xFF, 0x77, 0xFF, 0xDD, 0xFF },
    [G_FULL] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
};

/* Tone ramps, light to dark. */
static const uint8_t RAMP_CLASSIC[] = { G_SPACE, G_DOT, G_COLON, G_DASH, G_EQUAL, G_PLUS, G_STAR, G_HASH, G_PERCENT, G_AT };
static const uint8_t RAMP_SOFT[] = { G_SPACE, G_DOT, G_LO_O, G_UP_O, G_AT };
static const uint8_t RAMP_BINARY[] = { G_SPACE, G_ONE, G_ZERO };
static const uint8_t RAMP_BLOCKS[] = { G_SPACE, G_SHADE1, G_SHADE2, G_SHADE3, G_FULL };

static const struct {
    const uint8_t *glyphs;
    int count;
} RAMPS[] = {
    { RAMP_CLASSIC, sizeof(RAMP_CLASSIC) },
    { RAMP_SOFT, sizeof(RAMP_SOFT) },
    { RAMP_BINARY, sizeof(RAMP_BINARY) },
    { RAMP_BLOCKS, sizeof(RAMP_BLOCKS) },
};

int nc_run_ascii(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)n;
    (void)live;
    const int set = nc_clampi((int)v[0], 0, (int)(sizeof(RAMPS) / sizeof(RAMPS[0])) - 1);
    const int cell = nc_clampi((int)v[1], 4, 48);
    const bool edges = v[3] != 0;
    nc_tone_lut((int)v[2], 0, e->lut);

    /* Tone grid: one sample per glyph cell (ceil so the last partial cell is covered). */
    const int cols = (NC_FRAME + cell - 1) / cell;
    nc_sample_gray(e, cols, e->gray2);
    uint8_t *glyph = e->scratch;    /* cols * cols glyph indices */
    const uint8_t *ramp = RAMPS[set].glyphs;
    const int levels = RAMPS[set].count;
    for (int gy = 0; gy < cols; ++gy) {
        for (int gx = 0; gx < cols; ++gx) {
            const int i = gy * cols + gx;
            const int tone = e->lut[e->gray2[i]];
            const int dark = 255 - tone;
            uint8_t gidx = ramp[nc_clampi(dark * levels / 256, 0, levels - 1)];
            if (edges && gx > 0 && gy > 0 && gx < cols - 1 && gy < cols - 1 && dark > 40) {
                /* Contours draw as strokes along the edge (perpendicular to the gradient). */
                const int gxv = e->gray2[i + 1] - e->gray2[i - 1];
                const int gyv = e->gray2[i + cols] - e->gray2[i - cols];
                const int ax = gxv < 0 ? -gxv : gxv, ay = gyv < 0 ? -gyv : gyv;
                if (ax + ay > 48) {
                    if (ax > 2 * ay) {
                        gidx = G_BAR;
                    } else if (ay > 2 * ax) {
                        gidx = G_DASH;
                    } else {
                        gidx = ((gxv > 0) == (gyv > 0)) ? G_BACKSLASH : G_SLASH;
                    }
                }
            }
            glyph[i] = gidx;
        }
    }

    /* Glyph column/row for every output coordinate within a cell. */
    uint8_t *sub = glyph + cols * cols;     /* NC_FRAME entries: 8 * (x % cell) / cell */
    for (int p = 0; p < NC_FRAME; ++p) {
        sub[p] = (uint8_t)((p % cell) * 8 / cell);
    }
    for (int y = 0; y < NC_FRAME; ++y) {
        const uint8_t *grow = glyph + (y / cell) * cols;
        const int gr = sub[y];
        uint16_t *dst = e->out + y * NC_FRAME;
        for (int gx = 0, x0 = 0; x0 < NC_FRAME; ++gx, x0 += cell) {
            const uint8_t bits = FONT[grow[gx]][gr];
            const int x1 = x0 + cell < NC_FRAME ? x0 + cell : NC_FRAME;
            if (bits == 0) {
                for (int x = x0; x < x1; ++x) {
                    dst[x] = c->paper565;
                }
                continue;
            }
            for (int x = x0; x < x1; ++x) {
                dst[x] = (bits & (0x80 >> sub[x])) ? c->ink565 : c->paper565;
            }
        }
    }
    return NC_FRAME;
}
