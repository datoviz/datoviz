/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path AUTO line mode: calibration lookup for one emission scope                              */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "auto.h"



/*************************************************************************************************/
/*  Measured calibration rows                                                                    */
/*************************************************************************************************/

/*
 * Measured Linux x86_64 Release rows, from completed native borrowed desktop frames. Exact
 * device, driver, features, memory layout and validation settings must match. These rows
 * qualify one attachment only; mixed representations cannot assume a shared stroke rebuild
 * is avoided. Unknown scopes and workloads remain STROKED with UNCALIBRATED.
 *
 * Timing objective, fitting method, measured domains and limitations:
 * spec/scene/implementation/PATH_AUTO_CALIBRATION.md. T_warn is disabled until a warning
 * frame budget is qualified. Debug and other platforms have no measured production rows.
 */
#if defined(__linux__) && defined(__x86_64__) && defined(DVZ_PATH_AUTO_CALIBRATED_RELEASE)
static const DvzPathAutoProfile PATH_AUTO_MEASURED[] = {
    /* Training-bound misses on reserved timings E/S: 4/0; these are empirical costs. */
    {
        .key = {
            .executor = 1,
            .regime = 2,
            .vendor_id = 4318,
            .device_id = 11141,
            .driver_version = 2497446336,
            .api_version = 4211017,
            .validation = 1,
            .memory_layout = UINT64_C(1829020492819898177),
            .device_settings = UINT64_C(9012266980879451264),
        },
        .max_attachments = 1,
        .min_span_samples = UINT64_C(5244),
        .max_span_samples = UINT64_C(500000),
        .max_slots = UINT64_C(3854),
        .max_windows = UINT64_C(1),
        .max_segments = UINT64_C(499999),
        .max_capacity = UINT64_C(3854),
        .max_prepare_samples = UINT64_C(500000),
        .max_style_samples = UINT64_C(500000),
        .max_upload_bytes = UINT64_C(6000568),
        .max_allocation_bytes = UINT64_C(6648040),
        .max_stroke_rebuild_samples = UINT64_C(500000),
        .max_stroke_upload_bytes = UINT64_C(243999512),
        .max_stroke_allocation_bytes = UINT64_C(243999512),
        .render = {
            .known = true,
            .styled = true,
            .draws = 1,
            .flags = 8,
            .pass_mask = 1,
            .sample_mask = 1,
            .depth_compare_mask = 8,
            .max_color_attachments = 1,
            .color_count = 1,
            .depth_count = 0,
            .settings_signature = UINT64_C(5348023404637041622),
            .tuple_signature = UINT64_C(10896712446847074012),
            .raster_pixels = UINT64_C(8294400),
            .colors = {43},
            .depths = {0},
            .raster_width_min = 1280,
            .raster_width_max = 1280,
            .raster_height_min = 720,
            .raster_height_max = 720,
            .width_px = 1.5,
        },
        .exact_render = true,
        .min_width_px = 1.5,
        .max_width_px = 1.5,
        .min_raster_width = 640,
        .max_raster_width = 3840,
        .min_raster_height = 720,
        .max_raster_height = 2160,
        .draw_fixed = 1756165.1802083333,
        .draw_instance = 3.8360677083333306,
        .view_fixed = 1126231.3496564163,
        .scan_sample = 0.44557165034358104,
        .slot = 0,
        .resolve_check = 0,
        .pass = 0,
        .upload_byte = 0,
        .alloc_fixed = 0,
        .alloc_byte = 0.75040071438141309,
        .prepare_sample = 10.057918666666676,
        .style_sample = 10.186449999999997,
        .setup_fixed = 11757808.784069441,
        .stroke_fixed = 0,
        .stroke_segment = 2.4073468146936294,
        .stroke_rebuild_sample = 599.9328145423259,
        .stroke_upload_byte = 0,
        .stroke_alloc_fixed = 0,
        .stroke_alloc_byte = 0.40880089685414983,
        .enter = 0.56576270504316228,
        .stay = 0.70048114077965862,
        .t_warn = 0,
        .cold_measured = true, .setup_measured = true, .stroke_cold_measured = true,
    },
    /* Training-bound misses on reserved timings E/S: 0/3; these are empirical costs. */
    {
        .key = {
            .executor = 1,
            .regime = 2,
            .vendor_id = 32902,
            .device_id = 42880,
            .driver_version = 104865800,
            .api_version = 4211006,
            .validation = 1,
            .memory_layout = UINT64_C(15621570820932414990),
            .device_settings = UINT64_C(9588914899174247598),
        },
        .max_attachments = 1,
        .min_span_samples = UINT64_C(5244),
        .max_span_samples = UINT64_C(500000),
        .max_slots = UINT64_C(3854),
        .max_windows = UINT64_C(1),
        .max_segments = UINT64_C(499999),
        .max_capacity = UINT64_C(3854),
        .max_prepare_samples = UINT64_C(500000),
        .max_style_samples = UINT64_C(500000),
        .max_upload_bytes = UINT64_C(6000568),
        .max_allocation_bytes = UINT64_C(6648040),
        .max_stroke_rebuild_samples = UINT64_C(500000),
        .max_stroke_upload_bytes = UINT64_C(243999512),
        .max_stroke_allocation_bytes = UINT64_C(243999512),
        .render = {
            .known = true,
            .styled = true,
            .draws = 1,
            .flags = 8,
            .pass_mask = 1,
            .sample_mask = 1,
            .depth_compare_mask = 8,
            .max_color_attachments = 1,
            .color_count = 1,
            .depth_count = 0,
            .settings_signature = UINT64_C(5348023404637041622),
            .tuple_signature = UINT64_C(10896712446847074012),
            .raster_pixels = UINT64_C(8294400),
            .colors = {43},
            .depths = {0},
            .raster_width_min = 1280,
            .raster_width_max = 1280,
            .raster_height_min = 720,
            .raster_height_max = 720,
            .width_px = 1.5,
        },
        .exact_render = true,
        .min_width_px = 1.5,
        .max_width_px = 1.5,
        .min_raster_width = 640,
        .max_raster_width = 3840,
        .min_raster_height = 720,
        .max_raster_height = 2160,
        .draw_fixed = 0,
        .draw_instance = 2383.2119875454073,
        .view_fixed = 0,
        .scan_sample = 20.438124752464969,
        .slot = 0,
        .resolve_check = 0,
        .pass = 0,
        .upload_byte = 0,
        .alloc_fixed = 0,
        .alloc_byte = 0.51079766917769776,
        .prepare_sample = 43.180562000000016,
        .style_sample = 0,
        .setup_fixed = 22821058.524959851,
        .stroke_fixed = 3316968.7140600011,
        .stroke_segment = 22.714059999999993,
        .stroke_rebuild_sample = 774.903412,
        .stroke_upload_byte = 0,
        .stroke_alloc_fixed = 0,
        .stroke_alloc_byte = 0.41199442322292062,
        .enter = 0.70527799799540414,
        .stay = 0.80394291058388323,
        .t_warn = 0,
        .cold_measured = true, .setup_measured = true, .stroke_cold_measured = true,
    },
};

static const DvzPathAutoProfile* const PATH_AUTO_ROWS = PATH_AUTO_MEASURED;
static const uint32_t PATH_AUTO_ROW_COUNT =
    sizeof(PATH_AUTO_MEASURED) / sizeof(PATH_AUTO_MEASURED[0]);
#else
static const DvzPathAutoProfile* const PATH_AUTO_ROWS = NULL;
static const uint32_t PATH_AUTO_ROW_COUNT = 0;
#endif



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether a requested line mode keeps the envelope state (index, buffers, demand).
 *
 * @param mode the requested mode
 * @return whether the mode is ENVELOPE or AUTO
 */
bool _path_line_uses_envelope(DvzPathLineMode mode)
{
    return mode == DVZ_PATH_LINE_ENVELOPE || mode == DVZ_PATH_LINE_AUTO;
}



/**
 * Return the calibration row of an execution scope.
 *
 * Tests may replace the production rows with synthetic ones through `scene->test`.
 *
 * @param scene the scene, may be NULL
 * @param key the scope; an unknown scope has no row
 * @return the exactly matching row, or NULL
 */
const DvzPathAutoProfile*
_path_auto_profile_for(const DvzScene* scene, const DvzSceneExecKey* key)
{
    if (scene != NULL && scene->test.auto_profiles_override)
        return _path_auto_profile_match(
            scene->test.auto_profiles, scene->test.auto_profile_count, key);
    return _path_auto_profile_match(PATH_AUTO_ROWS, PATH_AUTO_ROW_COUNT, key);
}



/**
 * Return the number of production calibration rows.
 *
 * @return the row count; 0 on unqualified build platforms
 */
uint32_t _path_auto_production_row_count(void) { return PATH_AUTO_ROW_COUNT; }
