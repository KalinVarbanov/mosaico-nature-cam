// SPDX-License-Identifier: Apache-2.0
#pragma once

/* Portable generative photo filters (no ESP-IDF or GSP dependency).
 * Contracts, memory budget and threading rules: ../README.md. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Side of the square source and output frame, in pixels. */
#define NC_FRAME            480
#define NC_MAX_PARAMS       5
#define NC_PALETTE_COUNT    7

typedef enum {
    NC_FILTER_DITHER = 0,
    NC_FILTER_HALFTONE,
    NC_FILTER_STIPPLE,
    NC_FILTER_CELLS,
    NC_FILTER_GRAIN,
    NC_FILTER_RETIRED_5,      /**< No filter (was CORAL): ids are stored in looks and photos. */
    NC_FILTER_TOPO,
    NC_FILTER_SUNFLOWER,
    NC_FILTER_ASCII,
    NC_FILTER_COUNT,
} nc_filter_t;

/** One tunable parameter. Values are integers; a real value is
 *  value / 10^decimals. A parameter with options is a choice (index 0..n-1). */
typedef struct {
    const char *label;
    int32_t min;
    int32_t max;
    int32_t step;
    int32_t def;
    uint8_t decimals;
    const char *unit;                 /**< Display suffix, may be "". */
    const char *const *options;       /**< NULL for a range parameter. */
    uint8_t option_count;
} nc_param_desc_t;

typedef struct {
    const char *name;                 /**< Short upper-case title, e.g. "HALFTONE". */
    const char *subtitle;             /**< One-line description. */
    uint8_t param_count;
    nc_param_desc_t params[NC_MAX_PARAMS];
} nc_filter_desc_t;

typedef struct {
    const char *name;
    uint8_t ink[3];                   /**< Colour of dark tones (RGB888). */
    uint8_t paper[3];                 /**< Colour of light tones (RGB888). */
} nc_palette_t;

/** Everything that determines how a frame looks. Plain value type. */
typedef struct {
    nc_filter_t filter;
    int32_t values[NC_FILTER_COUNT][NC_MAX_PARAMS];
    uint8_t palette;
    bool invert;
    /** Flip left-right, for the camera turned away from the user. The engine
     *  ignores it; the camera applies it while scaling the source. Sits in
     *  former padding, so stored looks keep their size. */
    bool mirror;
} nc_look_t;

typedef enum {
    NC_QUALITY_PREVIEW = 0,           /**< Internal work resolution 240. */
    NC_QUALITY_CAPTURE,               /**< Internal work resolution 480. */
} nc_quality_t;

typedef void *(*nc_alloc_fn_t)(size_t size);
typedef void (*nc_free_fn_t)(void *ptr);

typedef struct nc_engine nc_engine_t;

const nc_filter_desc_t *nc_filter_desc(nc_filter_t filter);

/** Filters offered in the UI carousel, in order. Every filter stays in the
 *  engine; the active list only decides what the camera offers. */
int nc_active_filter_count(void);
nc_filter_t nc_active_filter(int index);
/** Carousel position of filter, or -1 when it is not active. */
int nc_active_filter_index(nc_filter_t filter);
const nc_palette_t *nc_palette(unsigned index);

/** Reset every filter's parameters, palette 0, no invert, filter DITHER. */
void nc_look_default(nc_look_t *look);
/** Clamp and step-align every value; returns true if anything changed. */
bool nc_look_sanitize(nc_look_t *look);
/** Format the current value of a parameter ("1.2px", "Floyd"). */
void nc_param_format(const nc_param_desc_t *desc, int32_t value, char *out, size_t out_size);

/** Allocates all work buffers (~2.4 MB) with alloc; returns 0 on success. */
int nc_engine_create(nc_alloc_fn_t alloc, nc_free_fn_t release, nc_engine_t **out_engine);
void nc_engine_destroy(nc_engine_t *engine);

/** Render one frame. src and dst are NC_FRAME x NC_FRAME RGB565 (native
 *  little-endian uint16, tightly packed) and must not overlap. Not thread
 *  safe: one engine per rendering task. Returns 0 on success (-1 for a
 *  retired filter id). */
int nc_engine_render(nc_engine_t *engine, const nc_look_t *look, const uint16_t *src,
                     uint16_t *dst, nc_quality_t quality);

/** As nc_engine_render(), with a smaller square source (src_n x src_n, 16..480)
 *  for previews: a 240 source removes the full-size luminance pass. Capture
 *  quality should get a 480 source. */
int nc_engine_render_src(nc_engine_t *engine, const nc_look_t *look, const uint16_t *src, int src_n,
                         uint16_t *dst, nc_quality_t quality);

/** Optional microsecond clock used to time render stages (NULL disables). */
typedef int64_t (*nc_clock_fn_t)(void);
void nc_engine_set_clock(nc_engine_t *engine, nc_clock_fn_t clock_us);

/** Stage durations of the last render, in microseconds (0 without a clock). */
typedef struct {
    int64_t luma_us;        /* source RGB565 -> luminance */
    int64_t filter_us;      /* the filter itself */
    int64_t upscale_us;     /* work resolution -> 480 */
} nc_render_timing_t;
void nc_engine_last_timing(const nc_engine_t *engine, nc_render_timing_t *out);

#ifdef __cplusplus
}
#endif
