// SPDX-License-Identifier: Apache-2.0
/* Filter catalogue, palettes, engine lifetime and shared pixel helpers. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nc_filters_priv.h"

static const char *const OPT_DITHER[] = { "Threshold", "Bayer", "Floyd", "Atkinson" };
static const char *const OPT_SHAPE[] = { "Dot", "Line", "Square", "Diamond" };
static const char *const OPT_MOTION[] = { "Still", "Shimmer" };
static const char *const OPT_FILL[] = { "Tone", "Steps", "Wing" };
static const char *const OPT_PATTERN[] = { "Coral", "Spots", "Maze", "Worms" };
static const char *const OPT_SCALE[] = { "Fine", "Medium", "Coarse" };
static const char *const OPT_TOPO[] = { "Lines", "Bands", "Both" };
static const char *const OPT_DOT[] = { "Dot", "Ring" };
static const char *const OPT_CHARSET[] = { "Classic", "Soft", "Binary", "Blocks" };
static const char *const OPT_ONOFF[] = { "Off", "On" };

#define RANGE(l, mn, mx, st, df, dec, u) { l, mn, mx, st, df, dec, u, NULL, 0 }
#define CHOICE(l, opts, df) \
    { l, 0, (int32_t)(sizeof(opts) / sizeof(opts[0])) - 1, 1, df, 0, "", opts, \
      (uint8_t)(sizeof(opts) / sizeof(opts[0])) }
#define CONTRAST(df) RANGE("Contrast", -60, 60, 1, df, 0, "")

/* Parameter order is part of the persisted settings layout (see README). */
static const nc_filter_desc_t FILTERS[NC_FILTER_COUNT] = {
    [NC_FILTER_DITHER] = { "1-BIT", "Error-diffusion dither", 4, {
            CHOICE("Method", OPT_DITHER, 3), RANGE("Pixel", 1, 6, 1, 2, 0, "px"),
            CONTRAST(10), RANGE("Level", -80, 80, 1, 0, 0, ""),
        }
    },
    [NC_FILTER_HALFTONE] = { "HALFTONE", "Rotated print screen", 4, {
            CHOICE("Shape", OPT_SHAPE, 0), RANGE("Cell", 4, 32, 1, 10, 0, "px"),
            RANGE("Angle", 0, 90, 1, 45, 0, "\xC2\xB0"), CONTRAST(0),
        }
    },
    [NC_FILTER_STIPPLE] = { "STIPPLE", "Botanical dot stippling", 5, {
            RANGE("Density", 1, 40, 1, 12, 0, "k"), RANGE("Dot", 5, 40, 1, 12, 1, "px"),
            RANGE("Gamma", 5, 30, 1, 19, 1, ""), CONTRAST(10), CHOICE("Motion", OPT_MOTION, 0),
        }
    },
    [NC_FILTER_CELLS] = { "CELLS", "Voronoi cells, wings, skin", 4, {
            CHOICE("Fill", OPT_FILL, 0), RANGE("Cell", 6, 60, 1, 18, 0, "px"),
            RANGE("Organic", 0, 100, 1, 85, 0, "%"), RANGE("Edge", 0, 60, 5, 15, 1, "px"),
        }
    },
    [NC_FILTER_GRAIN] = { "GRAIN", "Flow field: wood, fur, wind", 5, {
            RANGE("Spacing", 3, 16, 1, 6, 0, "px"), RANGE("Length", 4, 80, 1, 28, 0, "px"),
            RANGE("Wind", 0, 100, 1, 30, 0, "%"), RANGE("Width", 10, 40, 5, 10, 1, "px"),
            CONTRAST(15),
        }
    },
    [NC_FILTER_CORAL] = { "CORAL", "Turing reaction-diffusion", 4, {
            CHOICE("Pattern", OPT_PATTERN, 0), CHOICE("Scale", OPT_SCALE, 0),
            RANGE("Growth", 1, 30, 1, 4, 0, ""), RANGE("Tone", 0, 100, 1, 60, 0, "%"),
        }
    },
    [NC_FILTER_TOPO] = { "TOPO", "Topographic contour lines", 5, {
            CHOICE("Mode", OPT_TOPO, 0), RANGE("Levels", 3, 24, 1, 10, 0, ""),
            RANGE("Smooth", 1, 12, 1, 4, 0, ""), RANGE("Width", 1, 4, 1, 1, 0, "px"), CONTRAST(0),
        }
    },
    [NC_FILTER_SUNFLOWER] = { "SUNFLOWER", "Golden-angle phyllotaxis", 5, {
            RANGE("Seeds", 300, 12000, 100, 4000, 0, ""), RANGE("Size", 20, 140, 1, 95, 0, "%"),
            RANGE("Angle", 13600, 13900, 1, 13751, 2, "\xC2\xB0"), CONTRAST(15),
            CHOICE("Shape", OPT_DOT, 0),
        }
    },
    [NC_FILTER_ASCII] = { "ASCII", "Text-mode glyph art", 4, {
            CHOICE("Charset", OPT_CHARSET, 0), RANGE("Cell", 6, 24, 1, 10, 0, "px"),
            CONTRAST(15), CHOICE("Edges", OPT_ONOFF, 1),
        }
    },
};

/* The camera carousel. Hidden filters (STIPPLE, GRAIN, CORAL, SUNFLOWER) stay
 * in the engine and the host test; add them here to offer them again. */
static const nc_filter_t ACTIVE[] = {
    NC_FILTER_DITHER, NC_FILTER_HALFTONE, NC_FILTER_CELLS, NC_FILTER_TOPO, NC_FILTER_ASCII,
};
#define ACTIVE_COUNT ((int)(sizeof(ACTIVE) / sizeof(ACTIVE[0])))

static const nc_palette_t PALETTES[NC_PALETTE_COUNT] = {
    { "Ink", { 22, 22, 24 }, { 242, 238, 228 } },
    { "Mono", { 0, 0, 0 }, { 255, 255, 255 } },
    { "Cyanotype", { 18, 54, 104 }, { 232, 240, 244 } },
    { "Riso", { 255, 72, 150 }, { 250, 246, 234 } },
    { "Moss", { 34, 64, 44 }, { 222, 228, 196 } },
    { "Sepia", { 64, 38, 22 }, { 236, 220, 190 } },
    { "Amber", { 24, 14, 4 }, { 255, 170, 30 } },
};

static const nc_filter_run_t RUNNERS[NC_FILTER_COUNT] = {
    nc_run_dither, nc_run_halftone, nc_run_stipple, nc_run_cells,
    nc_run_grain, nc_run_coral, nc_run_topo, nc_run_sunflower, nc_run_ascii,
};

const nc_filter_desc_t *nc_filter_desc(nc_filter_t filter)
{
    return (unsigned)filter < NC_FILTER_COUNT ? &FILTERS[filter] : NULL;
}

int nc_active_filter_count(void)
{
    return ACTIVE_COUNT;
}

nc_filter_t nc_active_filter(int index)
{
    return ACTIVE[((index % ACTIVE_COUNT) + ACTIVE_COUNT) % ACTIVE_COUNT];
}

int nc_active_filter_index(nc_filter_t filter)
{
    for (int i = 0; i < ACTIVE_COUNT; ++i) {
        if (ACTIVE[i] == filter) {
            return i;
        }
    }
    return -1;
}

const nc_palette_t *nc_palette(unsigned index)
{
    return index < NC_PALETTE_COUNT ? &PALETTES[index] : NULL;
}

void nc_look_default(nc_look_t *look)
{
    if (!look) {
        return;
    }
    memset(look, 0, sizeof(*look));
    for (int f = 0; f < NC_FILTER_COUNT; ++f) {
        for (int p = 0; p < FILTERS[f].param_count; ++p) {
            look->values[f][p] = FILTERS[f].params[p].def;
        }
    }
}

bool nc_look_sanitize(nc_look_t *look)
{
    if (!look) {
        return false;
    }
    bool changed = false;
    if (nc_active_filter_index(look->filter) < 0) {
        look->filter = ACTIVE[0];
        changed = true;
    }
    if (look->palette >= NC_PALETTE_COUNT) {
        look->palette = 0;
        changed = true;
    }
    for (int f = 0; f < NC_FILTER_COUNT; ++f) {
        for (int p = 0; p < NC_MAX_PARAMS; ++p) {
            int32_t v = look->values[f][p];
            int32_t want = 0;
            if (p < FILTERS[f].param_count) {
                const nc_param_desc_t *d = &FILTERS[f].params[p];
                want = v < d->min ? d->min : (v > d->max ? d->max : v);
                want = d->min + ((want - d->min) / d->step) * d->step;
            }
            if (want != v) {
                look->values[f][p] = want;
                changed = true;
            }
        }
    }
    return changed;
}

void nc_param_format(const nc_param_desc_t *desc, int32_t value, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!desc) {
        out[0] = '\0';
        return;
    }
    if (desc->options) {
        const int i = nc_clampi((int)value, 0, desc->option_count - 1);
        snprintf(out, out_size, "%s", desc->options[i]);
        return;
    }
    if (desc->decimals == 0) {
        snprintf(out, out_size, "%ld%s", (long)value, desc->unit);
        return;
    }
    int32_t div = 1;
    for (int i = 0; i < desc->decimals; ++i) {
        div *= 10;
    }
    const int32_t whole = value / div;
    int32_t frac = value % div;
    if (frac < 0) {
        frac = -frac;
    }
    snprintf(out, out_size, "%ld.%0*ld%s", (long)whole, (int)desc->decimals, (long)frac, desc->unit);
}

/* ------------------------------------------------------------------ */

int nc_engine_create(nc_alloc_fn_t alloc, nc_free_fn_t release, nc_engine_t **out_engine)
{
    if (!alloc || !release || !out_engine) {
        return -1;
    }
    *out_engine = NULL;
    nc_engine_t *e = alloc(sizeof(*e));
    if (!e) {
        return -2;
    }
    memset(e, 0, sizeof(*e));
    e->alloc = alloc;
    e->release = release;
    const size_t rd_cells = (size_t)NC_RD_MAX_N * NC_RD_MAX_N;
    e->gray_src = alloc(NC_PIXELS);
    e->gray = alloc(NC_PIXELS);
    e->gray2 = alloc(NC_PIXELS);
    e->out = alloc(NC_PIXELS * sizeof(uint16_t));
    e->scratch = alloc(NC_SCRATCH_BYTES);
    e->rd.a = alloc(rd_cells * sizeof(int16_t));
    e->rd.b = alloc(rd_cells * sizeof(int16_t));
    e->rd.a2 = alloc(rd_cells * sizeof(int16_t));
    e->rd.b2 = alloc(rd_cells * sizeof(int16_t));
    e->rd.gray = alloc(rd_cells);
    for (int i = 0; i < NC_SIN_LUT + NC_SIN_LUT / 4; ++i) {
        e->sin_lut[i] = sinf((float)i * (6.28318531f / NC_SIN_LUT));
    }
    if (!e->gray_src || !e->gray || !e->gray2 || !e->out || !e->scratch || !e->rd.a || !e->rd.b ||
            !e->rd.a2 || !e->rd.b2 || !e->rd.gray) {
        nc_engine_destroy(e);
        return -2;
    }
    *out_engine = e;
    return 0;
}

void nc_engine_destroy(nc_engine_t *e)
{
    if (!e) {
        return;
    }
    void *bufs[] = { e->gray_src, e->gray, e->gray2, e->out, e->scratch, e->rd.a, e->rd.b,
                     e->rd.a2, e->rd.b2, e->rd.gray
                   };
    for (size_t i = 0; i < sizeof(bufs) / sizeof(bufs[0]); ++i) {
        if (bufs[i]) {
            e->release(bufs[i]);
        }
    }
    e->release(e);
}

void nc_engine_set_clock(nc_engine_t *e, nc_clock_fn_t clock_us)
{
    if (e) {
        e->clock_us = clock_us;
    }
}

void nc_engine_last_timing(const nc_engine_t *e, nc_render_timing_t *out)
{
    if (e && out) {
        *out = e->timing;
    }
}

void nc_engine_reset_state(nc_engine_t *e)
{
    if (e) {
        e->rd.n = 0;
    }
}

static void upscale_nearest(const uint16_t *src, int m, uint16_t *dst)
{
    if (m == NC_FRAME) {
        memcpy(dst, src, NC_PIXELS * sizeof(uint16_t));
        return;
    }
    if (m * 2 == NC_FRAME) {
        /* Exact 2x (the 240 preview): one 32-bit write per source pixel, then
         * duplicate the row. dst rows are 4-byte aligned (960-byte stride). */
        for (int y = 0; y < m; ++y) {
            const uint16_t *s = src + (size_t)y * m;
            uint32_t *d = (uint32_t *)(dst + (size_t)y * 2 * NC_FRAME);
            for (int x = 0; x < m; ++x) {
                d[x] = (uint32_t)s[x] * 0x00010001u;
            }
            memcpy(dst + (size_t)(y * 2 + 1) * NC_FRAME, d, NC_FRAME * sizeof(uint16_t));
        }
        return;
    }
    for (int y = 0; y < NC_FRAME; ++y) {
        const uint16_t *row = src + (size_t)(y * m / NC_FRAME) * m;
        uint16_t *d = dst + (size_t)y * NC_FRAME;
        if (y > 0 && (y * m / NC_FRAME) == ((y - 1) * m / NC_FRAME)) {
            memcpy(d, d - NC_FRAME, NC_FRAME * sizeof(uint16_t));
            continue;
        }
        for (int x = 0; x < NC_FRAME; ++x) {
            d[x] = row[x * m / NC_FRAME];
        }
    }
}

int nc_engine_render_src(nc_engine_t *e, const nc_look_t *look, const uint16_t *src, int src_n,
                         uint16_t *dst, nc_quality_t quality)
{
    if (!e || !look || !src || !dst || (unsigned)look->filter >= NC_FILTER_COUNT || src_n < 16 ||
            src_n > NC_FRAME) {
        return -1;
    }
    const nc_palette_t *pal = &PALETTES[look->palette < NC_PALETTE_COUNT ? look->palette : 0];
    const uint8_t *ink = look->invert ? pal->paper : pal->ink;
    const uint8_t *paper = look->invert ? pal->ink : pal->paper;
    const nc_colors_t colors = {
        .ink = { ink[0], ink[1], ink[2] },
        .paper = { paper[0], paper[1], paper[2] },
        .ink565 = nc_rgb565(ink[0], ink[1], ink[2]),
        .paper565 = nc_rgb565(paper[0], paper[1], paper[2]),
    };
    e->src = src;
    e->src_n = src_n;
    const int64_t t0 = e->clock_us ? e->clock_us() : 0;
    for (int i = 0; i < src_n * src_n; ++i) {
        const uint16_t p = src[i];
        const int r = (p >> 8) & 0xF8, g = (p >> 3) & 0xFC, b = (p << 3) & 0xF8;
        e->gray_src[i] = (uint8_t)((77 * r + 150 * g + 29 * b) >> 8);
    }
    const int64_t t1 = e->clock_us ? e->clock_us() : 0;
    const int n = quality == NC_QUALITY_CAPTURE ? NC_FRAME : NC_PREVIEW_N;
    /* Filters that always render 480x480 write straight into dst (no copy). */
    static const bool FULL_RES[NC_FILTER_COUNT] = {
        [NC_FILTER_CORAL] = true, [NC_FILTER_ASCII] = true,
    };
    uint16_t *const work_out = e->out;
    const bool direct = FULL_RES[look->filter];
    if (direct) {
        e->out = dst;
    }
    const int m = RUNNERS[look->filter](e, look->values[look->filter], &colors, n,
                                        quality == NC_QUALITY_PREVIEW);
    e->out = work_out;
    e->src = NULL;
    if (m <= 0 || m > NC_FRAME) {
        return -3;
    }
    const int64_t t2 = e->clock_us ? e->clock_us() : 0;
    if (!direct || m != NC_FRAME) {
        if (direct) {
            return -3;  /* a full-resolution filter must return NC_FRAME */
        }
        upscale_nearest(e->out, m, dst);
    }
    const int64_t t3 = e->clock_us ? e->clock_us() : 0;
    e->timing = (nc_render_timing_t) { t1 - t0, t2 - t1, t3 - t2 };
    return 0;
}

int nc_engine_render(nc_engine_t *e, const nc_look_t *look, const uint16_t *src, uint16_t *dst,
                     nc_quality_t quality)
{
    return nc_engine_render_src(e, look, src, NC_FRAME, dst, quality);
}

/* ------------------------------------------------------------------ helpers */

uint16_t nc_mix565(const nc_colors_t *c, float t)
{
    t = nc_clampf(t, 0.0f, 1.0f);
    return nc_rgb565((int)(c->paper.r + (c->ink.r - c->paper.r) * t),
                     (int)(c->paper.g + (c->ink.g - c->paper.g) * t),
                     (int)(c->paper.b + (c->ink.b - c->paper.b) * t));
}

void nc_tone_lut(int contrast, int bright, uint8_t lut[256])
{
    const float c = (float)contrast * 2.55f;
    const float f = (259.0f * (c + 255.0f)) / (255.0f * (259.0f - c));
    for (int v = 0; v < 256; ++v) {
        lut[v] = (uint8_t)nc_clampi((int)lroundf(f * (float)(v - 128) + 128.0f + (float)bright), 0, 255);
    }
}

void nc_sample_gray(const nc_engine_t *e, int m, uint8_t *dst)
{
    const int sn = e->src_n;
    if (m == sn) {
        memcpy(dst, e->gray_src, (size_t)m * m);
        return;
    }
    if (m > sn) {   /* nearest upsample: capture-quality pass on a small source */
        for (int y = 0; y < m; ++y) {
            const uint8_t *row = e->gray_src + (size_t)(y * sn / m) * sn;
            for (int x = 0; x < m; ++x) {
                dst[y * m + x] = row[x * sn / m];
            }
        }
        return;
    }
    for (int y = 0; y < m; ++y) {
        const int y0 = y * sn / m;
        int y1 = (y + 1) * sn / m;
        if (y1 <= y0) {
            y1 = y0 + 1;
        }
        for (int x = 0; x < m; ++x) {
            const int x0 = x * sn / m;
            int x1 = (x + 1) * sn / m;
            if (x1 <= x0) {
                x1 = x0 + 1;
            }
            uint32_t sum = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint8_t *row = e->gray_src + (size_t)yy * sn;
                for (int xx = x0; xx < x1; ++xx) {
                    sum += row[xx];
                }
            }
            dst[y * m + x] = (uint8_t)(sum / (uint32_t)((y1 - y0) * (x1 - x0)));
        }
    }
}

void nc_blur3f(const float *src, float *dst, int m)
{
    for (int y = 0; y < m; ++y) {
        for (int x = 0; x < m; ++x) {
            float s = 0.0f;
            int cnt = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = y + dy;
                if (yy < 0 || yy >= m) {
                    continue;
                }
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx;
                    if (xx < 0 || xx >= m) {
                        continue;
                    }
                    s += src[yy * m + xx];
                    ++cnt;
                }
            }
            dst[y * m + x] = s / (float)cnt;
        }
    }
}

void nc_fill(uint16_t *dst, int m, uint16_t color)
{
    for (int i = 0; i < m * m; ++i) {
        dst[i] = color;
    }
}

void nc_disc(uint16_t *dst, int m, float cx, float cy, float r, uint16_t color)
{
    if (r < 0.75f) {
        const int x = (int)cx, y = (int)cy;
        if (cx >= 0.0f && cy >= 0.0f && x < m && y < m) {
            dst[y * m + x] = color;
        }
        return;
    }
    const float r2 = r * r;
    const int x0 = nc_clampi(nc_floori(cx - r), 0, m - 1), x1 = nc_clampi(nc_ceili(cx + r), 0, m - 1);
    const int y0 = nc_clampi(nc_floori(cy - r), 0, m - 1), y1 = nc_clampi(nc_ceili(cy + r), 0, m - 1);
    for (int y = y0; y <= y1; ++y) {
        const float dy = (float)y + 0.5f - cy;
        for (int x = x0; x <= x1; ++x) {
            const float dx = (float)x + 0.5f - cx;
            if (dx * dx + dy * dy <= r2) {
                dst[y * m + x] = color;
            }
        }
    }
}

uint32_t nc_rand_next(uint32_t *state)
{
    uint32_t a = (*state += 0x6D2B79F5u);
    uint32_t t = (a ^ (a >> 15)) * (1u | a);
    t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
    return t ^ (t >> 14);
}

float nc_hash2(int i, int j, int k)
{
    uint32_t h = (uint32_t)i * 374761393u + (uint32_t)j * 668265263u + (uint32_t)k * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}

float nc_vnoise(float x, float y)
{
    const int xi = nc_floori(x), yi = nc_floori(y);
    const float fx = (float)xi, fy = (float)yi;
    float xf = x - fx, yf = y - fy;
    xf = xf * xf * (3.0f - 2.0f * xf);
    yf = yf * yf * (3.0f - 2.0f * yf);
    const float a = nc_hash2(xi, yi, 7), b = nc_hash2(xi + 1, yi, 7);
    const float c = nc_hash2(xi, yi + 1, 7), d = nc_hash2(xi + 1, yi + 1, 7);
    return a + (b - a) * xf + (c - a) * yf + (a - b - c + d) * xf * yf;
}
