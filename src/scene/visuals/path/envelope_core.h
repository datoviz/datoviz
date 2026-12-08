/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope CPU core: series index, eligibility, precision, span planner, limits, ABI      */
/*************************************************************************************************/

/*
 * Internal and CPU-only. Nothing here allocates GPU state or touches scene objects, so the
 * caller can run every check before any effect. The GPU passes, draw substitution and query
 * blocker that consume these results belong to a later checkpoint.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene/enums.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

// Pinned GPU ABI. Positions are packed float words read as pos[3 * i + c]; a vec3 storage array
// (16-byte stride) is forbidden.
#define DVZ_PATH_ENVELOPE_POSITION_BYTES  12u
#define DVZ_PATH_ENVELOPE_RUN_BYTES       8u
#define DVZ_PATH_ENVELOPE_SLOT_WORDS      10u
#define DVZ_PATH_ENVELOPE_SLOT_BYTES      40u
#define DVZ_PATH_ENVELOPE_SEGMENTS_PER_SLOT 4u
#define DVZ_PATH_ENVELOPE_INSTANCE_WORDS  8u
#define DVZ_PATH_ENVELOPE_INSTANCE_BYTES  32u
#define DVZ_PATH_ENVELOPE_INSTANCE_P0     0u
#define DVZ_PATH_ENVELOPE_INSTANCE_A      12u
#define DVZ_PATH_ENVELOPE_INSTANCE_P1     16u
#define DVZ_PATH_ENVELOPE_INSTANCE_B      28u
#define DVZ_PATH_ENVELOPE_PARAM_WORDS     16u
#define DVZ_PATH_ENVELOPE_PARAM_STRIDE    256u
#define DVZ_PATH_ENVELOPE_EMPTY           0xFFFFFFFFu
#define DVZ_PATH_ENVELOPE_CAP_FLAG        0x80000000u
#define DVZ_PATH_ENVELOPE_WORKGROUP       128u

// Error budget of one screen coordinate, in physical pixels.
#define DVZ_PATH_ENVELOPE_PRECISION_MAX_PX 0.5
// Largest magnitude of a binned column or rectangle edge: every domain bound fits int64 exactly.
#define DVZ_PATH_ENVELOPE_DOMAIN_MAX 67108864.0



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct DvzPathSeriesIndex DvzPathSeriesIndex;
typedef struct DvzPathSeriesUpdate DvzPathSeriesUpdate;
typedef struct DvzPathEnvelopeStyle DvzPathEnvelopeStyle;
typedef struct DvzPathEnvelopeVerdict DvzPathEnvelopeVerdict;
typedef struct DvzPathEnvelopeView DvzPathEnvelopeView;
typedef struct DvzPathEnvelopeProjection DvzPathEnvelopeProjection;
typedef struct DvzPathEnvelopeSpan DvzPathEnvelopeSpan;
typedef struct DvzPathEnvelopeLimits DvzPathEnvelopeLimits;
typedef struct DvzPathEnvelopePlan DvzPathEnvelopePlan;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/* Retained CPU tables of one path's float32 xyz positions. */
struct DvzPathSeriesIndex
{
    uint64_t point_count;
    uint64_t finite_count;
    uint64_t* span_start; /* maximal finite intervals [start, end), owned */
    uint64_t* span_end;
    uint64_t span_count;
    uint64_t* run_start; /* finite spans split at subpaths, two rows or more, owned */
    uint64_t* run_end;
    uint64_t run_count;
    uint64_t singleton_count;
    uint64_t up;   /* strictly increasing adjacent pairs over all finite rows */
    uint64_t down; /* strictly decreasing adjacent pairs over all finite rows */
    float z_ref;
    uint64_t z_mismatch;
    double x_abs_max; /* conservative: never shrinks on range updates */
    double y_abs_max;
    double z_abs_max;
    uint64_t probes;   /* test instrumentation: x reads by planner and lookups */
    uint64_t rebuilds; /* test instrumentation */
};


/* Result of one range update. */
struct DvzPathSeriesUpdate
{
    uint64_t pred; /* nearest finite row before the range, UINT64_MAX when none */
    uint64_t succ; /* nearest finite row after the range, UINT64_MAX when none */
    bool rebuilt;
};


/* Retained style facts read by view-independent eligibility. The caller fills them. */
struct DvzPathEnvelopeStyle
{
    bool paint;
    bool custom_shader;
    bool item_range;
    bool item_state;
    bool dashed;
    bool alpha_mode_opaque;
    float material_opacity;
    float material_base_alpha;
    uint8_t color_alpha_min;
    bool blend_source_over;
    bool depth_cue;
    bool uniform_color;
    bool uniform_width;
    float width_px;
    uint64_t closed_subpaths;
    bool endpoint_gaps;
    bool reject_singletons;
};


/* First failing check, in the fixed eligibility order. */
struct DvzPathEnvelopeVerdict
{
    DvzPathLineReason reason; /* DVZ_PATH_LINE_REASON_NONE when eligible */
    uint64_t detail[2];
};


/*
 * One attachment's view. The three matrices are the float32 values the vertex shader reads,
 * column-major as uploaded (m[column][row]). The viewport is in physical framebuffer pixels.
 */
struct DvzPathEnvelopeView
{
    float model[4][4];
    float view[4][4];
    float proj[4][4];
    double viewport_x;
    double viewport_y;
    double viewport_width;
    double viewport_height;
    int64_t left;  /* first physical column of the clip domain */
    int64_t right; /* one past the last column */
};


/*
 * Screen-x and screen-y affines and their conservative error bounds.
 *
 * s(x) = alpha * x + beta is the exact screen x of the stored float32 matrix chain, evaluated
 * in double. Every position the GPU may produce for a row, by the compute binning
 * fl(x * a + c) or by the vertex-shader chain proj * view * model in any association, fused or
 * not, then the viewport transform and subpixel snapping, lies within e_x of s(x) for every
 * finite row of the series. e_y bounds the screen y the same way.
 */
struct DvzPathEnvelopeProjection
{
    double alpha;
    double beta;
    double gamma; /* screen y scale */
    double delta; /* screen y offset */
    float a;      /* float32 coefficients for the compute binning */
    float c;
    double e_x;
    double e_y;
    double e_coef; /* parts of e_x, for diagnostics and tests */
    double e_draw; /* includes e_ftz */
    double e_ftz;  /* flush-to-zero part of e_draw, in px */
    double e_bin;
};


/* Selected horizontal span of one view. */
struct DvzPathEnvelopeSpan
{
    bool empty; /* no member can reach the domain: no envelope work */
    int sigma;  /* +1 when screen x increases with the source index */
    uint64_t p_lo;
    uint64_t p_hi;
    uint64_t r_lo;
    uint64_t r_hi;
    uint64_t span_samples; /* raw rows p_hi - p_lo + 1, gaps and off-screen rows included */
    uint64_t span_runs;
    uint64_t probes; /* x reads */
};


/* Device limits that bound one envelope path. */
struct DvzPathEnvelopeLimits
{
    uint64_t max_buffer_size;
    uint64_t max_storage_binding;
    uint64_t storage_align;
    uint32_t max_workgroups_per_dim;
    uint32_t max_storage_buffers_per_stage;
};


/* Per-view CPU plan. */
struct DvzPathEnvelopePlan
{
    DvzPathEnvelopeVerdict verdict;
    DvzPathEnvelopeProjection projection;
    DvzPathEnvelopeSpan span;
    uint64_t bins;
    uint64_t slots;
    uint64_t capacity;
    uint64_t submitted_instances;
    uint64_t window_samples;
    uint64_t window_first; /* first window index */
    uint64_t window_count;
    uint64_t compute_passes; /* 3 W + 2 */
    uint64_t gpu_bytes;      /* slots, instances and params at the chosen capacity */
};



/*************************************************************************************************/
/*  Series index                                                                                 */
/*************************************************************************************************/

bool _path_series_index_build(
    DvzPathSeriesIndex* index, const float* position, uint64_t point_count,
    const uint32_t* subpath_lengths, uint32_t subpath_count);

void _path_series_index_destroy(DvzPathSeriesIndex* index);

int _path_series_direction(const DvzPathSeriesIndex* index);

uint64_t _path_series_finite_pred(DvzPathSeriesIndex* index, uint64_t row);

uint64_t _path_series_finite_succ(DvzPathSeriesIndex* index, uint64_t row);

bool _path_series_update_range(
    DvzPathSeriesIndex* index, const float* position, uint64_t point_count, uint64_t first,
    uint64_t count, const float* old_rows, const uint32_t* subpath_lengths,
    uint32_t subpath_count, DvzPathSeriesUpdate* out);

DvzPathEnvelopeVerdict
_path_envelope_check_series(const DvzPathEnvelopeStyle* style, const DvzPathSeriesIndex* index);



/*************************************************************************************************/
/*  Projection, span, limits and ABI                                                             */
/*************************************************************************************************/

DvzPathEnvelopeVerdict _path_envelope_projection(
    const DvzPathEnvelopeView* view, const DvzPathSeriesIndex* index,
    DvzPathEnvelopeProjection* out);

bool _path_envelope_find_span(
    DvzPathSeriesIndex* index, const float* position, const DvzPathEnvelopeProjection* projection,
    int64_t left, int64_t right, DvzPathEnvelopeSpan* out);

DvzPathEnvelopePlan _path_envelope_plan_view(
    DvzPathSeriesIndex* index, const float* position, const DvzPathEnvelopeView* view,
    const DvzPathEnvelopeLimits* limits, uint64_t old_capacity);

DvzPathEnvelopeLimits _path_envelope_portable_limits(void);

DvzPathEnvelopeVerdict _path_envelope_check_series_limits(
    const DvzPathSeriesIndex* index, const DvzPathEnvelopeLimits* limits);

DvzPathEnvelopeVerdict _path_envelope_domain(
    double x0, double x1, double reach_px, int64_t* out_left, int64_t* out_right);

uint32_t _path_envelope_ykey(float y);

void _path_envelope_encode_instance(
    const float p0[3], uint32_t a, const float p1[3], uint32_t b,
    uint32_t out[DVZ_PATH_ENVELOPE_INSTANCE_WORDS]);

double _path_envelope_cap_reach(DvzSegmentCap cap, double width_px);

double _path_envelope_blocker_reach(DvzSegmentCap start_cap, DvzSegmentCap end_cap, double width_px);

DvzPathEnvelopeLimits _path_envelope_limits_for(uint64_t max_buffer_size);

bool _path_envelope_floor_i64(double value, int64_t* out);

DvzPathEnvelopeVerdict _path_envelope_view_domain(
    double vx, double vy, double vw, double vh, double sx, double sy, double sw, double sh,
    double reach_px, DvzPathEnvelopeView* view, bool* out_empty);
