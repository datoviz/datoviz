/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope: retained visual state                                                         */
/*************************************************************************************************/

/*
 * The visual keeps the series index, the content stamps of the data the GPU passes read, and
 * the bookkeeping of the shared position upload. Per-attachment GPU state lives in the emitter
 * (see scene_emit/path_envelope.c); nothing here touches GPU resources.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "path/envelope_core.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct DvzPathEnvelopeState DvzPathEnvelopeState;

/* Outcome of the view-independent representation resolve of one ENVELOPE path. */
typedef enum
{
    DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE = 0, /* attachments may draw the envelope */
    DVZ_PATH_ENVELOPE_SERIES_INELIGIBLE,   /* every attachment draws exact STROKED: verdict */
    DVZ_PATH_ENVELOPE_SERIES_FAILED,       /* the index could not be built: fail and retry */
} DvzPathEnvelopeSeriesResult;

struct DvzPathEnvelopeState
{
    DvzPathSeriesIndex index;
    bool index_valid;
    uint64_t index_position_version; /* position attribute version the index describes */
    uint64_t index_subpaths_version;
    uint64_t runs_stamp;     /* process-unique per index build: identifies the run table */
    uint64_t position_stamp; /* process-unique per position content seen by the index */

    /* Shared position buffer. The committed emitter holds `gpu_position_stamp` content, except
     * rows [dirty_first, dirty_first + dirty_count) written since. */
    uint64_t gpu_position_stamp;
    uint64_t dirty_first;
    uint64_t dirty_count;
    uint64_t positions_attempt;     /* attempt that planned the position buffer */
    uint64_t staged_position_stamp; /* content that attempt leaves in the candidate emitter */
    uint64_t runs_attempt;          /* attempt that planned the run table */
    uint64_t style_attempt;         /* attempt that planned the style rows */
    /* Actual shared CPU preparation already performed within one emission attempt. */
    uint64_t auto_cost_attempt;
    uint64_t auto_prepare_samples;
    uint64_t auto_style_samples;

    /* Old rows of a range update, captured before the attribute is overwritten. */
    float* pending_old;
    uint64_t pending_first;
    uint64_t pending_count;
    bool pending;

    /* O(N) style scans, reused while the colour, width and position attributes are unchanged
     * (version, storage and row count), so replanning a view stays sublinear. */
    struct
    {
        bool valid;
        const void* color_data;
        uint64_t color_version;
        uint32_t color_count;
        const void* width_data;
        uint64_t width_version;
        uint32_t width_count;
        uint64_t position_version;
        uint64_t subpaths_version;
        bool uniform_color;
        bool uniform_width;
        uint8_t alpha_min;
        uint32_t rgba;
        float width;
        uint64_t closed_subpaths;
    } scan;

    /* Visual-level buffers exist in some emitter and must retire when the mode leaves
     * ENVELOPE. Cleared once a successful attempt retired them. */
    bool gpu_resident;
    uint64_t retire_attempt;

    /* Representation resolve of the current attempt (see _path_envelope_resolve_series()):
     * resolved once per attempt, before any stroke payload is built. */
    uint64_t series_attempt;
    DvzPathEnvelopeSeriesResult series_result;
    DvzPathEnvelopeVerdict series_verdict;

    /* Stroked expansion. It is built and uploaded only while some attachment draws STROKED,
     * and retired when none does. */
    uint64_t stroke_attempt;        /* attempt in which an attachment needs STROKED */
    uint64_t stroke_built_attempt;  /* attempt that appended the stroke bundle */
    uint64_t stroke_retire_attempt; /* attempt that retired the resident stroke bundle */
    bool stroke_needed;             /* the last successful emission drew some STROKED */

    /* Retry demand, independent of the stroke cache: */
    uint64_t demand_stamp; /* source/reset revision settled independently by each attachment */
    bool retry;           /* the index could not be built: the next emission retries */
    bool source_pending;  /* an envelope-relevant setter changed state since the last commit */
    bool emitter_dropped; /* the emitter was reset since the last commit */
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

uint64_t _path_envelope_next_stamp(void);

void _path_envelope_state_free(DvzPathEnvelopeState* state);

void _path_envelope_state_drop_index(DvzPathEnvelopeState* state);

bool _path_envelope_style_facts(
    const DvzVisual* visual, DvzPathEnvelopeState* state, DvzPathEnvelopeStyle* out,
    uint32_t* out_rgba, float* out_width);

bool _path_envelope_index_refresh(
    DvzVisual* visual, DvzPathEnvelopeState* state, DvzPathSeriesIndex* scratch);

bool _path_envelope_index_refresh_ex(
    DvzVisual* visual, DvzPathEnvelopeState* state, bool* out_failed);

DvzPathEnvelopeSeriesResult _path_envelope_resolve_series(
    DvzVisual* visual, const DvzPathEnvelopeLimits* limits, uint64_t attempt,
    DvzPathEnvelopeVerdict* out);

void _path_envelope_source_changed(DvzVisual* visual);

void _path_envelope_emitter_reset(DvzPathLineState* line);

bool _path_envelope_derived_pending(const DvzVisual* visual, bool* out_stroke_counts);

bool _path_envelope_attachment_pending(
    const DvzPanel* panel, const DvzPanelAttach* attach);

bool _path_envelope_stroke_needed_any(const DvzVisual* visual, uint64_t attempt);

DvzPathEnvelopeVerdict _path_envelope_visual_verdict(DvzVisual* visual, DvzPathEnvelopeState* state);

bool _path_envelope_try_enable(DvzVisual* visual, DvzPathEnvelopeVerdict* out);

bool _path_envelope_ensure_state(DvzVisual* visual);

void _path_envelope_before_range(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, uint32_t item_count);

void _path_envelope_after_attr(DvzVisual* visual, const char* attr_name, bool range);

void _path_envelope_subpaths_changed(DvzVisual* visual);

void _path_envelope_commit_visual(const DvzFigure* figure, DvzVisual* visual);

typedef struct DvzSceneQueryBuildContext DvzSceneQueryBuildContext;
typedef struct DvzSceneQueryScratch DvzSceneQueryScratch;
typedef struct DvzPathEnvelopeLayoutScope DvzPathEnvelopeLayoutScope;

/*
 * Representation and draw view of one path attachment in the current scene revision, resolved
 * for a query as the next emission would plan it: current source, style, view, rectangles and
 * eligibility, in the figure's one known render context (capabilities and physical target).
 */
typedef struct DvzPathEnvelopeQueryResolve
{
    bool envelope;            /* the attachment draws its envelope: queries see a blocker */
    bool empty;               /* the envelope reaches no pixel */
    DvzPathLineReason reason; /* why a requested ENVELOPE draws STROKED, NONE otherwise */
    DvzPathEnvelopeView view; /* matrices, attachment-pixel viewport and binned domain */
    DvzPathEnvelopeProjection projection;
    double scissor[4];        /* attachment pixels: x, y, width, height */
    double reach_px;          /* blocker radius around envelope geometry, physical pixels */
    uint32_t target_width;
    uint32_t target_height;
    int32_t origin_x;
    int32_t origin_y;
} DvzPathEnvelopeQueryResolve;

bool _path_envelope_query_resolve(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    DvzPathEnvelopeQueryResolve* out);

bool _path_envelope_query_resolve_in(
    DvzPathEnvelopeLayoutScope* layouts, const DvzFigure* figure, const DvzPanel* panel,
    DvzVisual* visual, DvzPathEnvelopeQueryResolve* out);

bool _path_envelope_query_active(const DvzPanel* panel, const DvzVisual* visual);

bool _path_envelope_query_active_in(
    DvzPathEnvelopeLayoutScope* layouts, const DvzPanel* panel, const DvzVisual* visual);

bool _path_envelope_query_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count);

void _path_envelope_query_material(const DvzVisual* visual, DvzSceneMaterialParams* out);
