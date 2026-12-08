/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path AUTO line mode: execution profile keys, calibration rows and the pure decision         */
/*************************************************************************************************/

/*
 * Internal and CPU-only: no scene object, allocation or GPU state. A profile row is measured
 * work cost for one exact execution scope (executor, submission regime, device and driver) and
 * one workload domain. Nothing here infers a profile from a vendor, a device type or a shader
 * format; an unknown or partially known scope has no profile and AUTO draws STROKED.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene/enums.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

// Executor that will run an emitted frame. Known only to the owner that executes it.
typedef enum
{
    DVZ_SCENE_EXECUTOR_UNKNOWN = 0,
    DVZ_SCENE_EXECUTOR_VKLITE = 1, // native DRP2 vklite runtime
    DVZ_SCENE_EXECUTOR_WEBGPU = 2, // browser DRP2 WebGPU executor
} DvzSceneExecutor;

// How compute nodes of that frame reach the queue: the §6 per-pass overhead differs.
typedef enum
{
    DVZ_SCENE_EXEC_REGIME_UNKNOWN = 0,
    DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED = 1,     // one waited submit per compute pass
    DVZ_SCENE_EXEC_REGIME_NATIVE_BORROWED = 2,  // two barriers per pass in the frame recording
    DVZ_SCENE_EXEC_REGIME_WEBGPU_RETIRE = 3,    // one QueueSubmit per pass, retirement awaits
    DVZ_SCENE_EXEC_REGIME_WEBGPU_NO_RETIRE = 4, // one QueueSubmit per pass, no retirement await
} DvzSceneExecRegime;

typedef struct DvzSceneExecKey DvzSceneExecKey;
typedef struct DvzPathAutoProfile DvzPathAutoProfile;
typedef struct DvzPathAutoInput DvzPathAutoInput;
typedef struct DvzPathAutoDecision DvzPathAutoDecision;

#define DVZ_PATH_AUTO_FORMATS 16u
// Matched against the canonical Scene raster limit in the draw-fact collector.
#define DVZ_PATH_AUTO_RASTER_MAX_EXTENT (UINT32_C(1) << 24)

/* Actual draw settings, aggregated over every real draw of one attachment. */
typedef struct DvzPathAutoRenderFacts
{
    bool known;
    bool styled; /* authored cap/join signature has been normalized exactly once */
    uint32_t draws;
    uint32_t flags;
    uint32_t pass_mask;
    uint32_t sample_mask; /* bit log2(sample count) */
    uint32_t depth_compare_mask;
    uint32_t color_count;
    uint32_t colors[DVZ_PATH_AUTO_FORMATS];
    uint32_t depth_count;
    uint32_t depths[DVZ_PATH_AUTO_FORMATS];
    uint32_t max_color_attachments;
    uint64_t settings_signature; /* normalized draw descriptor and cap/join settings, no IDs */
    uint64_t tuple_signature; /* complete categorical tuples in actual draw order */
    uint64_t raster_pixels; /* sum of viewport/scissor intersection areas */
    double raster_width_min, raster_width_max; /* per-draw intersection extents */
    double raster_height_min, raster_height_max;
    double width_px;
} DvzPathAutoRenderFacts;

enum
{
    DVZ_PATH_AUTO_DRAW_WGSL = 1u << 0,
    DVZ_PATH_AUTO_DRAW_LEGACY = 1u << 1,
    DVZ_PATH_AUTO_DRAW_TRANSPARENT = 1u << 2,
    DVZ_PATH_AUTO_DRAW_DEPTH = 1u << 3,
    DVZ_PATH_AUTO_DRAW_SCENE_OCCLUDED = 1u << 4,
    DVZ_PATH_AUTO_DRAW_VOLUME_OCCLUDED = 1u << 5,
    DVZ_PATH_AUTO_DRAW_CAPTURE = 1u << 6,
    DVZ_PATH_AUTO_DRAW_OVERLAY = 1u << 7,
    DVZ_PATH_AUTO_DRAW_A2C = 1u << 8,
    DVZ_PATH_AUTO_DRAW_LOCAL = 1u << 9,
};

// UNCALIBRATED detail codes, in reason_detail[0]; reason_detail[1] carries the value.
typedef enum
{
    DVZ_PATH_AUTO_NO_PROFILE = 1,      // unknown scope, or no measured row for it
    DVZ_PATH_AUTO_INVALID_PROFILE = 2, // the matched row fails validation
    // Value: 1 span, 2 slots, 3 windows, 4 segments, 5 overflow, 6 unavailable work,
    // 7 rendering, 8 capacity, 9 envelope bytes, 10 stroke work, 11 CPU preparation, 12 shared attachments.
    DVZ_PATH_AUTO_OUT_OF_DOMAIN = 3,
    DVZ_PATH_AUTO_COLD_UNMEASURED = 4, // cold uploads or allocations, value: cold bytes
    DVZ_PATH_AUTO_NONFINITE = 5,       // a prediction is not finite
    DVZ_PATH_AUTO_STROKE_COLD_UNMEASURED = 6, // warm lower bound did not establish a win
    DVZ_PATH_AUTO_SETUP_UNMEASURED = 7, // first/reset/different-render setup is not qualified
} DvzPathAutoUncalibrated;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/* Exact execution scope. Every field must match a row; an UNKNOWN executor or regime never
 * matches. */
struct DvzSceneExecKey
{
    uint32_t executor;       // DvzSceneExecutor
    uint32_t regime;         // DvzSceneExecRegime
    uint32_t vendor_id;      // PCI vendor of the executing device
    uint32_t device_id;      // PCI device of the executing device
    uint32_t driver_version; // vendor-encoded driver version
    uint32_t api_version;    // device API version
    uint32_t validation;     // 0 unknown, 1 disabled, 2 enabled on the executing context
    uint64_t memory_layout;  // exact memory heaps/types, not a vendor or UMA guess
    uint64_t device_settings; // requested enabled-feature settings of the actual GPU context
};

/*
 * One measured calibration row. Costs are in nanoseconds of the common timing objective of
 * the measurement. The terms are identifiable combinations within one regime (§6 work counts):
 *
 *   cache hit:     draws * (draw_fixed + draw_instance * 4S)
 *   changed view:  cache hit + view_fixed + scan_sample * 2 * span_samples + slot * S
 *                  + resolve_check * 2 * 4S * W + pass * (3W + 2)
 *   pending work:  + upload_byte * cold_bytes + prepare_sample * prepare_samples
 *                  + style_sample * style_samples + alloc_byte * allocation_bytes
 *                  + alloc_fixed * allocation_count
 *   setup:         + setup_fixed * setup_draws
 *   stroked:       draws * (stroke_fixed + stroke_segment * submitted_segments)
 *                  + stroke_rebuild_sample * stroke_rebuild_samples
 *                  + stroke_upload_byte * stroke_upload_bytes
 *                  + stroke_alloc_byte * stroke_allocation_bytes
 *                  + stroke_alloc_fixed * stroke_allocation_count
 *
 * `pass` includes the regime's per-pass submit/wait or barrier cost, `slot` the clear and emit
 * passes together. ENVELOPE is entered when envelope <= enter * stroked and kept while
 * envelope <= stay * stroked. `t_warn` is the STROKED submitted-density warning boundary in
 * samples per column; 0 disables the warning for this row.
 *
 * Allocation facts describe requested Scene buffers, not physical allocator or staging costs.
 * Pending source/style CPU work and buffer uploads are charged once per attachment prediction;
 * actual shared uploads remain deduplicated. A row declares bounded measured byte/capacity and
 * rendering domains. Exact categorical rendering tuples are preferable for production rows;
 * a nonexact row explicitly qualifies the entire declared subset product. If cold STROKED
 * work is unmeasured, only its warm lower bound may establish a conservative ENVELOPE win.
 */
struct DvzPathAutoProfile
{
    DvzSceneExecKey key;
    // Workload domain measured by the row; values outside it are UNCALIBRATED.
    uint32_t max_attachments; // 0 leaves sharing unbounded; measured rows qualify this explicitly
    uint64_t min_span_samples;
    uint64_t max_span_samples;
    uint64_t max_slots;
    uint64_t max_windows;
    uint64_t max_segments;
    uint64_t max_capacity;
    uint64_t max_prepare_samples;
    uint64_t max_style_samples;
    uint64_t max_upload_bytes;
    uint64_t max_allocation_bytes;
    uint64_t max_stroke_rebuild_samples;
    uint64_t max_stroke_upload_bytes;
    uint64_t max_stroke_allocation_bytes;
    /* Explicit measured rendering domain; masks declare the supported combinations. */
    DvzPathAutoRenderFacts render;
    bool exact_render; /* exact categorical tuple; false explicitly declares its subset product */
    double min_width_px;
    double max_width_px;
    double min_raster_width, max_raster_width;
    double min_raster_height, max_raster_height;
    double draw_fixed;
    double draw_instance;
    double view_fixed;
    double scan_sample;
    double slot;
    double resolve_check;
    double pass;
    double stroke_fixed;
    double stroke_segment;
    bool cold_measured; // pending envelope uploads, allocation and CPU preparation are measured
    double upload_byte;
    double alloc_fixed;
    double alloc_byte;
    double prepare_sample;
    double style_sample;
    bool setup_measured;
    double setup_fixed; /* per draw whose existing shader/pipeline setup is not proven warm */
    bool stroke_cold_measured;
    double stroke_rebuild_sample;
    double stroke_upload_byte;
    double stroke_alloc_fixed;
    double stroke_alloc_byte;
    double enter;
    double stay;
    double t_warn;
};

/* Facts of one attachment decision, all from the current attempt or committed history. */
struct DvzPathAutoInput
{
    DvzPathLineReason reason; // eligibility or plan failure, NONE when the plan is valid
    uint64_t detail[2];
    uint32_t attachment_count; // all live attachments of this visual in the scene
    uint64_t span_samples;     // raw rows of the selected span, gaps and guards included
    uint64_t slots;            // S
    uint64_t windows;          // W
    uint64_t stroke_segments;  // segments the STROKED draw submits
    bool cache_hit;            // the emitter holds instances of exactly this plan
    bool committed_envelope;   // last successful committed effective mode was ENVELOPE
    uint64_t cold_bytes;       // every pending source/run/style/compute-parameter upload
    bool cold_alloc;           // allocation_count > 0; legacy pure callers may specify one
    uint64_t capacity;
    uint64_t prepare_samples;
    uint64_t style_samples;
    uint64_t allocation_bytes;
    uint32_t allocation_count;
    uint64_t stroke_rebuild_samples;
    uint64_t stroke_upload_bytes;
    uint64_t stroke_allocation_bytes;
    uint32_t stroke_allocation_count;
    bool work_known;
    uint32_t setup_draws; /* conservative readiness classification, not a vkCreatePipeline count */
    DvzPathAutoRenderFacts render;
};

struct DvzPathAutoDecision
{
    DvzPathLineMode effective; // STROKED or ENVELOPE, never THIN or AUTO
    DvzPathLineReason reason;
    uint64_t detail[2];
    double envelope_ns; // predicted, 0 when no comparison ran
    double limit_ns;    // threshold ratio times the predicted STROKED cost
    bool stroke_lower_bound; // unmeasured cold alternative: only the warm lower bound was used
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _path_exec_key_known(const DvzSceneExecKey* key);

bool _path_exec_key_equal(const DvzSceneExecKey* a, const DvzSceneExecKey* b);

bool _path_auto_profile_valid(const DvzPathAutoProfile* profile);

bool _path_auto_render_in_domain(
    const DvzPathAutoProfile* profile, const DvzPathAutoRenderFacts* render);

uint64_t _path_auto_settings_mix(uint64_t hash, uint64_t value);

void _path_auto_render_style(
    DvzPathAutoRenderFacts* render, uint32_t cap_start, uint32_t cap_end,
    uint32_t join, float miter_limit);

bool _path_auto_render_same(
    const DvzPathAutoRenderFacts* a, const DvzPathAutoRenderFacts* b);

bool _path_auto_render_add_draw(
    DvzPathAutoRenderFacts* aggregate, const DvzPathAutoRenderFacts* draw);

bool _path_auto_render_dimensions_valid(const DvzPathAutoRenderFacts* render);

const DvzPathAutoProfile* _path_auto_profile_match(
    const DvzPathAutoProfile* rows, uint32_t row_count, const DvzSceneExecKey* key,
    const DvzPathAutoRenderFacts* render);

DvzPathAutoDecision
_path_auto_decide(const DvzPathAutoProfile* profile, const DvzPathAutoInput* in);

bool _path_auto_density_reached(
    const DvzPathAutoProfile* profile, uint64_t submitted_samples, uint64_t columns);
