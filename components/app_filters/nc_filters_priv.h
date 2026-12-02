// SPDX-License-Identifier: Apache-2.0
#pragma once

/* Internal engine state and helpers shared by the filter sources. */

#include "nc_filters.h"

#define NC_PREVIEW_N        240
#define NC_PIXELS           (NC_FRAME * NC_FRAME)
/* Shared scratch arena, reused by whichever filter is rendering. Sized for the
 * largest single-filter need (CELLS at 480: owner u16 + edge u8 + cell sums). */
#define NC_SCRATCH_BYTES    (1280u * 1024u)
/* CORAL (reaction-diffusion) simulation resolution upper bound. */
#define NC_RD_MAX_N         240
/* Sine lookup size (power of two); libm sinf/cosf are slow on the target. */
#define NC_SIN_LUT          1024

typedef struct {
    uint8_t r, g, b;
} nc_rgb_t;

typedef struct {
    nc_rgb_t ink;
    nc_rgb_t paper;
    uint16_t ink565;
    uint16_t paper565;
} nc_colors_t;

typedef struct {
    int n;                  /* 0 = not initialised */
    int16_t *a, *b, *a2, *b2; /* n*n each, Q15 concentrations (32767 = 1.0) */
    int32_t kq[256];        /* kill rate (Q15) per source tone, per frame */
    uint8_t *gray;          /* n*n luminance */
    uint32_t rng;
} nc_rd_state_t;

struct nc_engine {
    nc_alloc_fn_t alloc;
    nc_free_fn_t release;
    const uint16_t *src;    /* current source, valid during render */
    uint8_t *gray_src;      /* luminance of src, src_n x src_n */
    int src_n;              /* source side for the current render */
    uint8_t *gray;          /* resampled luminance, up to 480^2 */
    uint8_t *gray2;         /* second resampled buffer, up to 480^2 */
    uint16_t *out;          /* filter output, M x M, up to 480^2 */
    uint8_t *scratch;       /* NC_SCRATCH_BYTES */
    nc_rd_state_t rd;
    uint32_t frame;         /* render counter (shimmer seeds) */
    nc_clock_fn_t clock_us;
    nc_render_timing_t timing;
    uint8_t lut[256];       /* tone curve, per render */
    float pw[256];          /* per-tone probability/weight, per render */
    float sin_lut[NC_SIN_LUT + NC_SIN_LUT / 4]; /* sine table, extra quarter for cosine */
};

/* A filter renders M x M RGB565 pixels into e->out and returns M (or <0). */
typedef int (*nc_filter_run_t)(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n,
                               bool live);

int nc_run_dither(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_halftone(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_stipple(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_cells(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_grain(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_coral(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_topo(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_sunflower(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);
int nc_run_ascii(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live);

/* --- helpers (nc_common.c) --- */
static inline uint16_t nc_rgb565(int r, int g, int b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3));
}
static inline int nc_clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline float nc_clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
uint16_t nc_mix565(const nc_colors_t *c, float t);   /* t=0 paper, t=1 ink */
void nc_tone_lut(int contrast, int bright, uint8_t lut[256]);
/* Box-resample the source luminance to m x m into dst. */
void nc_sample_gray(const nc_engine_t *e, int m, uint8_t *dst);
/* 3x3 box blur of an m x m buffer (float in -> float out). */
void nc_blur3f(const float *src, float *dst, int m);
void nc_fill(uint16_t *dst, int m, uint16_t color);
void nc_disc(uint16_t *dst, int m, float cx, float cy, float r, uint16_t color);
uint32_t nc_rand_next(uint32_t *state);              /* mulberry32 */
static inline float nc_randf(uint32_t *state)
{
    return (float)(nc_rand_next(state) >> 8) * (1.0f / 16777216.0f);
}
float nc_hash2(int i, int j, int k);                 /* [0,1) */
/* Inline floor/ceil: the libm calls cost a function call per pixel. */
static inline int nc_floori(float x)
{
    const int i = (int)x;
    return i - (x < (float)i);
}
static inline int nc_ceili(float x)
{
    const int i = (int)x;
    return i + (x > (float)i);
}
/* Table sine/cosine for any angle in radians (about 0.4 percent error). */
static inline float nc_fast_sin(const nc_engine_t *e, float a)
{
    const int i = nc_floori(a * (NC_SIN_LUT / 6.28318531f));
    return e->sin_lut[i & (NC_SIN_LUT - 1)];
}
static inline float nc_fast_cos(const nc_engine_t *e, float a)
{
    const int i = nc_floori(a * (NC_SIN_LUT / 6.28318531f));
    return e->sin_lut[(i & (NC_SIN_LUT - 1)) + NC_SIN_LUT / 4];
}
float nc_vnoise(float x, float y);                   /* [0,1) smooth value noise */
