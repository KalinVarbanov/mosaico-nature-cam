// SPDX-License-Identifier: Apache-2.0
/* Graphic filters: 1-BIT dither, HALFTONE, STIPPLE, TOPO and SUNFLOWER.
 * Spatial parameters are in 480-space pixels and scale with s = n / 480 so
 * the 240 preview and the 480 capture look alike. */
#include <math.h>
#include <string.h>

#include "nc_filters_priv.h"

#define PI_F 3.14159265f

static const uint8_t BAYER8[64] = {
    0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26,
    12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, 54, 22,
    3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25,
    15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, 61, 29, 53, 21,
};

static inline void add_err(int16_t *p, int v)
{
    const int s = *p + v;
    *p = (int16_t)nc_clampi(s, -2048, 2047);
}

int nc_run_dither(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    const int method = nc_clampi((int)v[0], 0, 3);
    const int pixel = nc_clampi((int)v[1], 1, 6);
    int m = NC_FRAME / pixel;
    if (m > n) {
        m = n;
    }
    nc_sample_gray(e, m, e->gray);
    nc_tone_lut((int)v[2], (int)v[3], e->lut);
    int16_t *err = (int16_t *)e->scratch;
    for (int i = 0; i < m * m; ++i) {
        err[i] = e->lut[e->gray[i]];
    }
    for (int y = 0; y < m; ++y) {
        for (int x = 0; x < m; ++x) {
            const int i = y * m + x;
            const int val = err[i];
            bool ink;
            if (method == 0) {
                ink = val < 128;
            } else if (method == 1) {
                ink = val < (int)BAYER8[(y & 7) * 8 + (x & 7)] * 4 + 2;
            } else {
                ink = val < 128;
                const int q = val - (ink ? 0 : 255);
                if (method == 2) {
                    if (x + 1 < m) {
                        add_err(&err[i + 1], q * 7 / 16);
                    }
                    if (y + 1 < m) {
                        if (x > 0) {
                            add_err(&err[i + m - 1], q * 3 / 16);
                        }
                        add_err(&err[i + m], q * 5 / 16);
                        if (x + 1 < m) {
                            add_err(&err[i + m + 1], q / 16);
                        }
                    }
                } else {
                    const int a = q / 8;
                    if (x + 1 < m) {
                        add_err(&err[i + 1], a);
                    }
                    if (x + 2 < m) {
                        add_err(&err[i + 2], a);
                    }
                    if (y + 1 < m) {
                        if (x > 0) {
                            add_err(&err[i + m - 1], a);
                        }
                        add_err(&err[i + m], a);
                        if (x + 1 < m) {
                            add_err(&err[i + m + 1], a);
                        }
                    }
                    if (y + 2 < m) {
                        add_err(&err[i + 2 * m], a);
                    }
                }
            }
            e->out[i] = ink ? c->ink565 : c->paper565;
        }
    }
    return m;
}

int nc_run_halftone(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    const int shape = nc_clampi((int)v[0], 0, 3);
    const float s = (float)n / NC_FRAME;
    const float cs = (float)nc_clampi((int)v[1], 2, 64) * s;
    nc_tone_lut((int)v[3], 0, e->lut);
    const int r_res = nc_clampi((int)lroundf((float)n / (cs * 0.5f)), 8, n);
    nc_sample_gray(e, r_res, e->gray2);
    const float a = (float)v[2] * PI_F / 180.0f, ca = cosf(a), sa = sinf(a), h = (float)n * 0.5f;
    const float k = (float)r_res / (float)n, inv_cs = 1.0f / cs;
    for (int y = 0; y < n; ++y) {
        const float py = (float)y + 0.5f - h;
        for (int x = 0; x < n; ++x) {
            const float px = (float)x + 0.5f - h;
            const float u = px * ca + py * sa, w = -px * sa + py * ca;
            const float uc = ((float)nc_floori(u * inv_cs) + 0.5f) * cs;
            const float wc = ((float)nc_floori(w * inv_cs) + 0.5f) * cs;
            const float fu = fabsf(u - uc), fw = fabsf(w - wc);
            const int sx = nc_clampi((int)((uc * ca - wc * sa + h) * k), 0, r_res - 1);
            const int sy = nc_clampi((int)((uc * sa + wc * ca + h) * k), 0, r_res - 1);
            const float dark = 1.0f - (float)e->lut[e->gray2[sy * r_res + sx]] * (1.0f / 255.0f);
            bool ink;
            switch (shape) {
            case 0: {
                const float r = cs * 0.7071f;
                ink = fu * fu + fw * fw < r * r * dark;
                break;
            }
            case 1:
                ink = fw < cs * 0.5f * dark;
                break;
            case 2: {
                const float r = cs * 0.5f * sqrtf(dark);
                ink = fu < r && fw < r;
                break;
            }
            default:
                ink = fu + fw < cs * sqrtf(dark);
                break;
            }
            e->out[y * n + x] = ink ? c->ink565 : c->paper565;
        }
    }
    return n;
}

int nc_run_stipple(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    const float s = (float)n / NC_FRAME;
    nc_sample_gray(e, n, e->gray);
    nc_tone_lut((int)v[3], 0, e->lut);
    const float gamma = (float)nc_clampi((int)v[2], 1, 50) / 10.0f;
    for (int t = 0; t < 256; ++t) {
        e->pw[t] = powf(1.0f - (float)e->lut[t] / 255.0f, gamma);
    }
    nc_fill(e->out, n, c->paper565);
    uint32_t rng = (v[4] && live) ? 0x9E3779B9u * (++e->frame) : 1234u;
    const int count = nc_clampi((int)v[0], 1, 60) * 1000;
    const float r = (float)nc_clampi((int)v[1], 1, 80) / 10.0f * s;
    int placed = 0;
    for (int tries = 0; placed < count && tries < count * 8; ++tries) {
        const float x = nc_randf(&rng) * (float)n, y = nc_randf(&rng) * (float)n;
        const float p = e->pw[e->gray[(int)y * n + (int)x]];
        if (nc_randf(&rng) < p) {
            nc_disc(e->out, n, x, y, r, c->ink565);
            ++placed;
        }
    }
    return n;
}

int nc_run_topo(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    const int mode = nc_clampi((int)v[0], 0, 2);
    const int levels = nc_clampi((int)v[1], 2, 32);
    const int smooth = nc_clampi((int)v[2], 1, 16);
    nc_tone_lut((int)v[4], 0, e->lut);
    /* Smoothing radius is in 480-space, so the field resolution is independent of n. */
    const int r_res = nc_clampi((int)lroundf(320.0f / (float)smooth), 8, 320);
    nc_sample_gray(e, r_res, e->gray2);
    float *fa = (float *)e->scratch;
    float *fb = fa + r_res * r_res;
    for (int i = 0; i < r_res * r_res; ++i) {
        fa[i] = e->gray2[i];
    }
    nc_blur3f(fa, fb, r_res);
    uint8_t *q = e->gray;
    const float k = (float)r_res / (float)n;
    for (int y = 0; y < n; ++y) {
        const float fy = nc_clampf(((float)y + 0.5f) * k - 0.5f, 0.0f, (float)r_res - 1.001f);
        const int y0 = (int)fy;
        const float ty = fy - (float)y0;
        for (int x = 0; x < n; ++x) {
            const float fx = nc_clampf(((float)x + 0.5f) * k - 0.5f, 0.0f, (float)r_res - 1.001f);
            const int x0 = (int)fx, i = y0 * r_res + x0;
            const float tx = fx - (float)x0;
            const float val = (fb[i] * (1.0f - tx) + fb[i + 1] * tx) * (1.0f - ty) +
                              (fb[i + r_res] * (1.0f - tx) + fb[i + r_res + 1] * tx) * ty;
            const int lv = e->lut[nc_clampi((int)val, 0, 255)] * levels / 256;
            q[y * n + x] = (uint8_t)(lv < levels ? lv : levels - 1);
        }
    }
    const int dw = nc_clampi((int)lroundf((float)v[3] * (float)n / NC_FRAME), 1, 8);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const int i = y * n + x, lv = q[i];
            const bool line = (x + dw < n && q[i + dw] != lv) || (y + dw < n && q[i + dw * n] != lv);
            const float t = (float)lv / (float)(levels - 1);
            uint16_t col;
            if (mode == 0) {
                col = line ? c->ink565 : c->paper565;
            } else if (mode == 1) {
                col = nc_mix565(c, 1.0f - t);
            } else {
                col = line ? c->ink565 : nc_mix565(c, 0.7f * (1.0f - t));
            }
            e->out[i] = col;
        }
    }
    return n;
}

int nc_run_sunflower(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    nc_sample_gray(e, n, e->gray);
    nc_tone_lut((int)v[3], 0, e->lut);
    nc_fill(e->out, n, c->paper565);
    const int seeds = nc_clampi((int)v[0], 100, 20000);
    const float size = (float)v[1] / 100.0f;
    const float ang = (float)v[2] / 100.0f * PI_F / 180.0f;
    const bool ring = v[4] != 0;
    const float spacing = ((float)n * 0.7072f) / sqrtf((float)seeds), h = (float)n * 0.5f;
    for (int i = 0; i < seeds; ++i) {
        const float r = spacing * sqrtf((float)i + 0.5f);
        /* Reduce i*ang in turns (it grows large) before the table lookup. */
        const float turns = (float)i * ang * (1.0f / (2.0f * PI_F));
        const float th = (turns - (float)nc_floori(turns)) * (2.0f * PI_F);
        const float x = h + r * nc_fast_cos(e, th), y = h + r * nc_fast_sin(e, th);
        if (x < -spacing || y < -spacing || x > (float)n + spacing || y > (float)n + spacing) {
            continue;
        }
        const int sx = nc_clampi((int)x, 0, n - 1), sy = nc_clampi((int)y, 0, n - 1);
        const float d = 1.0f - (float)e->lut[e->gray[sy * n + sx]] / 255.0f;
        const float rad = size * 0.95f * spacing * sqrtf(d);
        if (rad < 0.3f) {
            continue;
        }
        nc_disc(e->out, n, x, y, rad, c->ink565);
        if (ring && rad > 1.5f) {
            nc_disc(e->out, n, x, y, rad * 0.55f, c->paper565);
        }
    }
    return n;
}
