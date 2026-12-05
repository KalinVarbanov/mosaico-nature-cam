// SPDX-License-Identifier: Apache-2.0
/* Nature-inspired filters: CELLS (Voronoi) and GRAIN (flow field). All work
 * buffers come from the engine. */
#include <math.h>
#include <string.h>

#include "nc_filters_priv.h"

#define PI_F 3.14159265f

/* ------------------------------------------------------------------ CELLS */

int nc_run_cells(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    const int fill = nc_clampi((int)v[0], 0, 2);
    const float s = (float)n / NC_FRAME;
    const float g = (float)nc_clampi((int)v[1], 4, 120) * s, row_h = g * 0.866f;
    const float jit = (float)nc_clampi((int)v[2], 0, 100) / 100.0f;
    const float ew = (float)v[3] / 10.0f * s;
    const int cols = nc_ceili((float)n / g) + 2, rows = nc_ceili((float)n / row_h) + 2;
    const int sw = cols + 4, sh = rows + 3, cells = sw * sh;

    /* Scratch layout: seeds x/y, per-cell luminance sum + count, per-cell
     * colour and edge threshold, owner per pixel, edge distance per pixel. */
    float *sx = (float *)e->scratch;
    float *sy = sx + cells;
    uint32_t *acc = (uint32_t *)(sy + cells);
    uint16_t *cell_col = (uint16_t *)(acc + (size_t)cells * 2);
    uint8_t *cell_edge = (uint8_t *)(cell_col + cells);
    uint16_t *owner = (uint16_t *)(cell_edge + ((cells + 1) & ~1));
    uint8_t *edge = (uint8_t *)(owner + (size_t)n * n);
    const size_t need = (size_t)(edge + (size_t)n * n - e->scratch);
    if (need > NC_SCRATCH_BYTES || cells > 65535) {
        return -1;
    }
    for (int j = -1; j < rows + 2; ++j) {
        for (int i = -2; i < cols + 2; ++i) {
            const int id = (j + 1) * sw + (i + 2);
            sx[id] = ((float)i + 0.5f + (float)(j & 1) * 0.5f + (nc_hash2(i, j, 1) - 0.5f) * jit) * g;
            sy[id] = ((float)j + 0.5f + (nc_hash2(i, j, 2) - 0.5f) * jit) * row_h;
        }
    }
    memset(acc, 0, (size_t)cells * 2 * sizeof(uint32_t));
    const float inv_g = 1.0f / g, inv_row = 1.0f / row_h;
    const int sn = e->src_n;
    for (int y = 0; y < n; ++y) {
        const float py = (float)y + 0.5f;
        const int gj = (int)(py * inv_row);
        const uint8_t *grow = e->gray_src + (size_t)(y * sn / n) * sn;
        for (int x = 0; x < n; ++x) {
            const float px = (float)x + 0.5f, cx = px * inv_g;
            /* Odd rows are offset by half a cell: centre each row's 3-seed window. */
            const int gi_even = nc_floori(cx), gi_odd = nc_floori(cx - 0.5f);
            float d1 = 1e30f, d2 = 1e30f;
            int best = 0;
            for (int j = gj - 1; j <= gj + 1; ++j) {
                const int gi = (j & 1) ? gi_odd : gi_even;
                for (int i = gi - 1; i <= gi + 1; ++i) {
                    const int id = (j + 1) * sw + (i + 2);
                    const float dx = sx[id] - px, dy = sy[id] - py, dd = dx * dx + dy * dy;
                    if (dd < d1) {
                        d2 = d1;
                        d1 = dd;
                        best = id;
                    } else if (dd < d2) {
                        d2 = dd;
                    }
                }
            }
            const int pi = y * n + x;
            owner[pi] = (uint16_t)best;
            edge[pi] = (uint8_t)nc_clampi((int)((sqrtf(d2) - sqrtf(d1)) * 16.0f), 0, 255);
            uint32_t *a = acc + (size_t)best * 2;
            a[0] += grow[x * sn / n];
            a[1] += 1;
        }
    }
    /* Per-cell tone -> colour (and, for Wing, edge width) once per cell. */
    const float ew16 = ew * 16.0f;
    for (int id = 0; id < cells; ++id) {
        const uint32_t cnt = acc[id * 2 + 1];
        const float dark = cnt ? 1.0f - (float)acc[id * 2] / (float)cnt / 255.0f : 0.0f;
        float t, width = ew16;
        if (fill == 0) {
            t = dark;                                           /* Tone */
        } else if (fill == 1) {
            t = (float)nc_floori(dark * 3.0f + 0.5f) / 3.0f;   /* Steps */
        } else {
            t = dark * 0.12f;                                   /* Wing */
            width = (ew16 > 9.6f ? ew16 : 9.6f) * (0.3f + 2.4f * dark * dark);
        }
        cell_col[id] = nc_mix565(c, t);
        cell_edge[id] = (uint8_t)nc_clampi((int)width, 0, 255);
    }
    for (int pi = 0; pi < n * n; ++pi) {
        const int id = owner[pi];
        e->out[pi] = edge[pi] < cell_edge[id] ? c->ink565 : cell_col[id];
    }
    return n;
}

/* ------------------------------------------------------------------ GRAIN */

int nc_run_grain(nc_engine_t *e, const int32_t *v, const nc_colors_t *c, int n, bool live)
{
    (void)live;
    const float s = (float)n / NC_FRAME;
    const int r_res = n / 2;
    nc_tone_lut((int)v[4], 0, e->lut);
    nc_sample_gray(e, r_res, e->gray2);
    const size_t cells = (size_t)r_res * r_res;
    float *lb = (float *)e->scratch;
    float *tmp = lb + cells;
    float *fvx = tmp + cells;
    float *fvy = fvx + cells;
    if ((size_t)((uint8_t *)(fvy + cells) - e->scratch) > NC_SCRATCH_BYTES) {
        return -1;
    }
    for (size_t i = 0; i < cells; ++i) {
        lb[i] = e->gray2[i];
    }
    nc_blur3f(lb, tmp, r_res);
    nc_blur3f(tmp, lb, r_res);

    /* Direction field: contour tangent blended with smooth "wind" noise. */
    const float nz = (float)nc_clampi((int)v[2], 0, 100) / 100.0f;
    const float ns = 1.0f / (70.0f * s), cell_px = (float)n / (float)r_res;
    for (int y = 0; y < r_res; ++y) {
        const int yu = y > 0 ? y - 1 : y, yd = y < r_res - 1 ? y + 1 : y;
        for (int x = 0; x < r_res; ++x) {
            const int xl = x > 0 ? x - 1 : x, xr = x < r_res - 1 ? x + 1 : x;
            const float gx = lb[y * r_res + xr] - lb[y * r_res + xl];
            const float gy = lb[yd * r_res + x] - lb[yu * r_res + x];
            const float mag = sqrtf(gx * gx + gy * gy);
            const float na = nc_vnoise(((float)x + 0.5f) * cell_px * ns, ((float)y + 0.5f) * cell_px * ns) * PI_F * 4.0f;
            float wi = mag / 18.0f;
            wi = (wi > 1.0f ? 1.0f : wi) * (1.0f - nz);
            const float wn = nz + 0.08f;
            /* Tangent (-gy, gx)/mag, i.e. perpendicular to the gradient. */
            float vx = (mag > 1e-3f ? -gy / mag : 0.0f) * wi + nc_fast_cos(e, na) * wn;
            float vy = (mag > 1e-3f ? gx / mag : 0.0f) * wi + nc_fast_sin(e, na) * wn;
            const float l = sqrtf(vx * vx + vy * vy);
            fvx[y * r_res + x] = l > 1e-6f ? vx / l : 1.0f;
            fvy[y * r_res + x] = l > 1e-6f ? vy / l : 0.0f;
        }
    }

    nc_fill(e->out, n, c->paper565);
    const float k = (float)r_res / (float)n;
    const float sp = (float)nc_clampi((int)v[0], 2, 32) * s;
    const int steps = nc_clampi((int)((float)v[1] * s / 2.0f), 2, 200);
    const float width = (float)v[3] / 10.0f;
    uint32_t rng = 99u;
    for (float gy0 = 0.0f; gy0 < (float)n; gy0 += sp) {
        for (float gx0 = 0.0f; gx0 < (float)n; gx0 += sp) {
            const float x0 = gx0 + nc_randf(&rng) * sp, y0 = gy0 + nc_randf(&rng) * sp;
            const int c0 = nc_clampi((int)(y0 * k), 0, r_res - 1) * r_res + nc_clampi((int)(x0 * k), 0, r_res - 1);
            const float d = 1.0f - (float)e->lut[nc_clampi((int)lb[c0], 0, 255)] / 255.0f;
            if (nc_randf(&rng) > d * 1.15f) {
                continue;
            }
            const float w = width * s * (0.6f + 0.8f * d);
            for (int dir = 0; dir < 2; ++dir) {
                const float sign = dir == 0 ? 1.0f : -1.0f;
                float x = x0, y = y0, pdx = fvx[c0] * sign, pdy = fvy[c0] * sign;
                for (int st = 0; st < steps; ++st) {
                    const int ci = nc_clampi((int)(y * k), 0, r_res - 1) * r_res + nc_clampi((int)(x * k), 0, r_res - 1);
                    float vx = fvx[ci], vy = fvy[ci];
                    if (vx * pdx + vy * pdy < 0.0f) {
                        vx = -vx;
                        vy = -vy;
                    }
                    x += vx;
                    y += vy;
                    pdx = vx;
                    pdy = vy;
                    if (x < 0.0f || y < 0.0f || x >= (float)n || y >= (float)n) {
                        break;
                    }
                    const int cj = nc_clampi((int)(y * k), 0, r_res - 1) * r_res + nc_clampi((int)(x * k), 0, r_res - 1);
                    if (e->lut[nc_clampi((int)lb[cj], 0, 255)] > 238) {
                        break;
                    }
                    if (w <= 1.2f) {
                        e->out[(int)y * n + (int)x] = c->ink565;
                    } else {
                        nc_disc(e->out, n, x, y, w * 0.5f, c->ink565);
                    }
                }
            }
        }
    }
    return n;
}
