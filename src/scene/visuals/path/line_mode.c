/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path line modes and per-attachment status                                                    */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/line_mode.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "_visual_pipeline_internal.h"
#include "core/scene_notify_internal.h"
#include "core/panel_layout_internal.h"
#include "datoviz/scene.h"
#include "path/envelope.h"
#include "registry/registry.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/derived_upload.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return a stable name for one line mode.
 *
 * @param mode the line mode
 * @return the mode name
 */
const char* _path_line_mode_name(DvzPathLineMode mode)
{
    switch (mode)
    {
    case DVZ_PATH_LINE_STROKED:
        return "STROKED";
    case DVZ_PATH_LINE_THIN:
        return "THIN";
    case DVZ_PATH_LINE_ENVELOPE:
        return "ENVELOPE";
    case DVZ_PATH_LINE_AUTO:
        return "AUTO";
    default:
        return "invalid";
    }
}



/**
 * Return a stable name for one line reason.
 *
 * @param reason the reason
 * @return the reason name
 */
const char* _path_line_reason_name(DvzPathLineReason reason)
{
    static const char* const names[] = {
        "NONE",
        "NOT_EMITTED",
        "UNSUPPORTED_VISUAL_STATE",
        "NOT_OPAQUE",
        "UNSUPPORTED_BLEND",
        "DEPTH_CUE",
        "NON_UNIFORM_STYLE",
        "CLOSED_SUBPATH",
        "ENDPOINT_GAPS",
        "NON_PLANAR_Z",
        "NON_MONOTONE_X",
        "NO_FINITE_RUNS",
        "SINGLETON_RUNS",
        "UNSUPPORTED_TRANSFORM",
        "UNSUPPORTED_VIEW",
        "PRECISION_LIMIT",
        "RESOURCE_LIMIT",
        "UNCALIBRATED",
        "OUTPUT_NOT_SMALLER",
        "BELOW_THRESHOLD",
        "DASHED",
    };
    uint32_t i = (uint32_t)reason;
    return i < sizeof(names) / sizeof(names[0]) ? names[i] : "invalid";
}



/**
 * Mark every retained attribute of one visual for a full re-upload.
 *
 * A mode change swaps the resources behind the shared position and index keys, so both
 * representations must upload from retained data again.
 *
 * @param visual the path visual
 */
static void _path_line_mark_attrs_dirty(DvzVisual* visual)
{
    ANN(visual);
    for (uint32_t ai = 0; ai < visual->attr_count; ai++)
    {
        DvzVisualAttr* attr = &visual->attrs[ai];
        if (attr->data != NULL && attr->item_count > 0)
        {
            attr->dirty_first_item = 0;
            attr->dirty_item_count = attr->item_count;
        }
        if (attr->buffer != NULL)
            attr->buffer->dirty = true;
    }
}



/**
 * Refresh the versioned finite-run counts of one path visual.
 *
 * The counts are rebuilt only when the position payload or the subpaths changed.
 *
 * @param visual the path visual
 * @return the current counts; zero counts when the positions are not CPU-resident
 */
static const DvzPathLineCounts* _path_line_counts_refresh(DvzVisual* visual)
{
    ANN(visual);
    DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathLineCounts* counts = &path->line.counts;
    int idx = _attr_index(visual, "position");
    uint64_t version = idx >= 0 ? visual->attrs[idx].version : 0;
    if (counts->valid && counts->position_version == version &&
        counts->subpaths_version == path->line.subpaths_version)
        return counts;

    dvz_memset(counts, sizeof(DvzPathLineCounts), 0, sizeof(DvzPathLineCounts));
    counts->position_version = version;
    counts->subpaths_version = path->line.subpaths_version;
    const float* position = NULL;
    uint64_t point_count = 0;
    DvzPathFiniteScan scan = {0};
    if (_path_line_position(visual, &position, &point_count) &&
        _path_finite_scan(
            position, point_count, path->subpath_lengths, path->subpath_count, NULL, NULL,
            &scan))
    {
        counts->point_count = scan.point_count;
        counts->finite_segment_count = scan.finite_segment_count;
        counts->run_count = scan.run_count;
    }
    counts->valid = true;
    return counts;
}



/**
 * Return whether one panel still holds an attachment with the given serial.
 *
 * @param panel the panel
 * @param attach_serial the attachment serial
 * @return whether the attachment is present
 */
static bool _path_line_panel_has_attach(const DvzPanel* panel, uint64_t attach_serial)
{
    ANN(panel);
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].attach_serial == attach_serial)
            return true;
    }
    return false;
}



/**
 * Return whether any live panel of the scene still holds one attachment.
 *
 * @param scene the scene, may be NULL
 * @param attach_serial the attachment serial
 * @return whether the attachment is alive
 */
static bool _path_line_attach_alive(const DvzScene* scene, uint64_t attach_serial)
{
    if (scene == NULL)
        return false;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* figure = &scene->figures[fi];
        if (figure->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < figure->panel_count; pi++)
        {
            const DvzPanel* panel = &figure->panels[pi];
            if (panel->figure != NULL && _path_line_panel_has_attach(panel, attach_serial))
                return true;
        }
    }
    return false;
}



/**
 * Find the status entry of one attachment.
 *
 * @param line the path line state
 * @param attach_serial the attachment serial
 * @return the entry, or NULL when missing
 */
DvzPathLineAttachStatus*
_path_line_status_find(const DvzPathLineState* line, uint64_t attach_serial)
{
    ANN(line);
    if (attach_serial == 0)
        return NULL;
    for (uint32_t i = 0; i < line->status_count; i++)
    {
        if (line->statuses[i].attach_serial == attach_serial)
            return &line->statuses[i];
    }
    return NULL;
}



/**
 * Find or create the status entry of one attachment.
 *
 * An entry left by an attachment that no live panel of the scene holds any more is reused,
 * whatever its panel was, so detaching, destroying panels and creating new ones does not grow
 * the table beyond the live attachments.
 *
 * @param line the path line state
 * @param panel the panel holding the attachment
 * @param attach the attachment
 * @return the entry, or NULL on allocation failure
 */
static DvzPathLineAttachStatus* _path_line_status_entry(
    DvzPathLineState* line, const DvzPanel* panel, const DvzPanelAttach* attach)
{
    ANN(line);
    ANN(panel);
    ANN(attach);
    DvzPathLineAttachStatus* entry = _path_line_status_find(line, attach->attach_serial);
    if (entry != NULL)
        return entry;
    const DvzScene* scene = panel->figure != NULL ? panel->figure->scene : NULL;
    for (uint32_t i = 0; i < line->status_count && entry == NULL; i++)
    {
        if (!_path_line_attach_alive(scene, line->statuses[i].attach_serial))
            entry = &line->statuses[i];
    }
    if (entry == NULL)
    {
        if (line->status_count == line->status_capacity)
        {
            uint32_t capacity = line->status_capacity == 0 ? 2u : 2u * line->status_capacity;
            if (capacity <= line->status_capacity)
                return NULL;
            uint64_t bytes = 0;
            if (_dvz_mul_u64_overflows(capacity, sizeof(DvzPathLineAttachStatus), &bytes) ||
                bytes > SIZE_MAX)
                return NULL;
            DvzPathLineAttachStatus* grown =
                (DvzPathLineAttachStatus*)dvz_realloc(line->statuses, (size_t)bytes);
            if (grown == NULL)
                return NULL;
            line->statuses = grown;
            line->status_capacity = capacity;
        }
        entry = &line->statuses[line->status_count++];
    }
    dvz_memset(entry, sizeof(DvzPathLineAttachStatus), 0, sizeof(DvzPathLineAttachStatus));
    entry->panel_id = panel->id;
    entry->attach_serial = attach->attach_serial;
    return entry;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether every coordinate of one path row is finite.
 *
 * This is the stroked lowering's gap rule: a row with a non-finite x, y or z is a gap.
 *
 * @param position flat vec3 position array
 * @param row the row index
 * @return whether the row is finite
 */
bool _path_line_row_finite(const float* position, uint64_t row)
{
    ANN(position);
    return isfinite(position[3 * row + 0]) && isfinite(position[3 * row + 1]) &&
           isfinite(position[3 * row + 2]);
}



/**
 * Walk the finite authored segments of a path in authored order.
 *
 * An authored segment joins rows `i` and `i + 1` of one subpath. It is finite when both rows are
 * finite. Segment IDs number every authored segment, finite or not, in the order the stroked
 * query uses, so a thin segment reports the same ID as the stroked one.
 *
 * @param position flat vec3 position array
 * @param point_count row count
 * @param subpath_lengths subpath lengths, or NULL for one subpath
 * @param subpath_count subpath count, zero for one subpath
 * @param out_pairs optional output row pairs, two per finite segment
 * @param out_segment_ids optional output authored segment IDs, one per finite segment
 * @param out output counts
 * @return false when subpaths do not cover the rows or rows exceed 32-bit indices
 */
bool _path_finite_scan(
    const float* position, uint64_t point_count, const uint32_t* subpath_lengths,
    uint32_t subpath_count, uint32_t* out_pairs, uint32_t* out_segment_ids,
    DvzPathFiniteScan* out)
{
    ANN(out);
    dvz_memset(out, sizeof(DvzPathFiniteScan), 0, sizeof(DvzPathFiniteScan));
    out->first_finite_row = UINT64_MAX;
    if (point_count == 0)
        return true;
    ANN(position);
    if (point_count > UINT32_MAX)
    {
        log_error("path line index supports at most %u rows", UINT32_MAX);
        return false;
    }
    if (subpath_count > 0)
    {
        ANN(subpath_lengths);
        uint64_t consumed = 0;
        for (uint32_t i = 0; i < subpath_count; i++)
            consumed += subpath_lengths[i];
        if (consumed != point_count)
        {
            log_error("path subpath lengths must sum to the path point count");
            return false;
        }
    }

    out->point_count = point_count;
    uint64_t offset = 0;
    uint64_t authored = 0;
    uint64_t segment = 0;
    uint32_t effective_count = subpath_count > 0 ? subpath_count : 1;
    for (uint32_t sp = 0; sp < effective_count; sp++)
    {
        uint64_t length = subpath_count > 0 ? subpath_lengths[sp] : point_count;
        bool prev_finite = false;
        for (uint64_t i = 0; i < length; i++)
        {
            uint64_t row = offset + i;
            bool finite = _path_line_row_finite(position, row);
            if (finite && out->first_finite_row == UINT64_MAX)
                out->first_finite_row = row;
            if (i > 0)
            {
                uint64_t id = authored++;
                if (prev_finite && finite)
                {
                    // A run starts at its first finite edge: the row before it is a gap or
                    // the subpath start.
                    bool run_start = i == 1 || !_path_line_row_finite(position, row - 2);
                    if (run_start)
                        out->run_count++;
                    if (out_pairs != NULL)
                    {
                        out_pairs[2 * segment + 0] = (uint32_t)(row - 1);
                        out_pairs[2 * segment + 1] = (uint32_t)row;
                    }
                    if (out_segment_ids != NULL)
                        out_segment_ids[segment] = (uint32_t)id;
                    segment++;
                }
            }
            prev_finite = finite;
        }
        offset += length;
    }
    out->finite_segment_count = segment;
    return true;
}



/**
 * Return the CPU-resident dense positions of one path visual.
 *
 * @param visual the path visual
 * @param out_position output flat vec3 array
 * @param out_count output row count
 * @return whether dense vec3 positions are retained on the CPU
 */
bool _path_line_position(const DvzVisual* visual, const float** out_position, uint64_t* out_count)
{
    ANN(visual);
    ANN(out_position);
    ANN(out_count);
    *out_position = NULL;
    *out_count = 0;
    int idx = _attr_index(visual, "position");
    if (idx < 0)
        return false;
    const DvzVisualAttr* attr = &visual->attrs[idx];
    if (attr->data == NULL || attr->item_size != 3 * sizeof(float))
        return false;
    *out_position = (const float*)attr->data;
    *out_count = attr->item_count;
    return true;
}



/**
 * Release the line-mode state of one path visual.
 *
 * @param state the line state
 */
void _path_line_state_free(DvzPathLineState* state)
{
    if (state == NULL)
        return;
    _path_thin_cache_free(&state->thin);
    _path_envelope_state_free(state->envelope);
    dvz_free(state->statuses);
    dvz_memset(state, sizeof(DvzPathLineState), 0, sizeof(DvzPathLineState));
}



/**
 * Release path-owned line-mode state when a visual slot is reset.
 *
 * @param visual the path visual
 */
void _scene_path_visual_reset_state(DvzVisual* visual)
{
    ANN(visual);
    _path_line_state_free(&_visual_family_state(visual)->path.line);
}



/**
 * Stage the draw facts of one path attachment for the current emission attempt.
 *
 * Called while the attempt plans the attachment's draw. The facts stay staged until the
 * attempt succeeds; a later attempt overwrites them.
 *
 * @param figure the figure being emitted
 * @param panel the panel holding the attachment
 * @param attach the attachment
 * @param facts the draw facts resolved by the planner
 * @return false on allocation failure, which fails the draw
 */
bool _scene_path_visual_stage_attach(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzVisualAttachDrawFacts* facts)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(panel);
    ANN(attach);
    ANN(facts);
    DvzVisual* visual = attach->visual;
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
        return true;
    DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathLineAttachStatus* entry = _path_line_status_entry(&path->line, panel, attach);
    if (entry == NULL)
    {
        log_error("failed to allocate the path line status of an attachment");
        return false;
    }
    if (entry->staged_attempt != figure->scene->emit_attempt_serial)
    {
        // First draw of this attachment in the attempt: plan_attach decides it afterwards.
        entry->decided = false;
        entry->staged = (DvzPathLineStatus){DVZ_STRUCT_INIT_FIELDS(DvzPathLineStatus)};
        entry->envelope_staged_capacity = entry->envelope_capacity;
        entry->staged_query = (DvzPathEnvelopeQueryFacts){0};
        entry->staged_layout = (DvzPathLineDrawLayout){0};
    }
    entry->staged_attempt = figure->scene->emit_attempt_serial;
    entry->staged_columns = facts->columns;
    DvzPathLineDrawLayout layout = {
        .valid = true,
        .uniform = true,
        .max_buffer_size = facts->max_buffer_size,
        .target_width = facts->target_width,
        .target_height = facts->target_height,
        .raster_width = facts->raster.width,
        .raster_height = facts->raster.height,
        .panel_local = facts->raster.panel_local,
        .origin_x = facts->raster.origin_x,
        .origin_y = facts->raster.origin_y,
        .global_width = facts->raster.global_width,
        .global_height = facts->raster.global_height,
    };
    if (!entry->staged_layout.valid)
        entry->staged_layout = layout;
    else if (
        entry->staged_layout.target_width != layout.target_width ||
        entry->staged_layout.target_height != layout.target_height ||
        entry->staged_layout.raster_width != layout.raster_width ||
        entry->staged_layout.raster_height != layout.raster_height ||
        entry->staged_layout.panel_local != layout.panel_local ||
        entry->staged_layout.origin_x != layout.origin_x ||
        entry->staged_layout.origin_y != layout.origin_y ||
        entry->staged_layout.global_width != layout.global_width ||
        entry->staged_layout.global_height != layout.global_height)
        // Draws into different attachments: a query cannot pick one view for them all.
        entry->staged_layout.uniform = false;
    return true;
}



/**
 * Fill the submitted counts of a STROKED draw.
 *
 * @param visual the path visual
 * @param status the status to fill
 */
static void _path_line_stroked_counts(DvzVisual* visual, DvzPathLineStatus* status)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const DvzPathLineCounts* counts = _path_line_counts_refresh(visual);
    status->submitted_samples = counts->point_count;
    status->submitted_runs = counts->run_count;
    if (_scene_visual_has_dense_attr(visual, "line_width"))
        status->submitted_segments = path->gpu.segment_count;
    else
        // The primitive strip submits every adjacent pair, gaps included.
        status->submitted_segments = counts->point_count >= 2 ? counts->point_count - 1 : 0;
}



/**
 * Return the segments a STROKED draw of the current source submits, without building it.
 *
 * Representation-first: the AUTO decision runs before any stroke bundle exists. The stroked
 * lane submits one quad per finite authored edge of an open subpath (the series AUTO can
 * envelope has no closed subpath); the primitive strip submits every adjacent pair, gaps
 * included. A built bundle reports the same count.
 *
 * @param visual the path visual
 * @return the submitted segment count
 */
uint64_t _path_line_stroked_segments(DvzVisual* visual)
{
    ANN(visual);
    const DvzPathLineCounts* counts = _path_line_counts_refresh(visual);
    if (_scene_visual_has_dense_attr(visual, "line_width"))
        return counts->finite_segment_count;
    return counts->point_count >= 2 ? counts->point_count - 1 : 0;
}



/**
 * Stage the once-per-visual density warning for a planned STROKED attachment draw.
 *
 * Requires the measured warning density of the attempt's verified execution scope; an unknown
 * scope never warns. Only the success of the staging attempt latches and logs it.
 *
 * @param figure the figure being emitted
 * @param visual the path visual
 * @param entry the attachment status, planned by this attempt
 * @param span_samples span rows when known, otherwise 0
 */
void _path_line_warn_stage(
    const DvzFigure* figure, DvzVisual* visual, const DvzPathLineAttachStatus* entry,
    uint64_t span_samples)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(visual);
    ANN(entry);
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (line->density_warned ||
        !_path_auto_warning_enabled(figure->scene, &figure->emit_exec))
        return;
    uint64_t samples = _path_line_counts_refresh(visual)->point_count;
    // The warning is measured only within this row's submitted-work domain. An uncalibrated
    // larger workload must not consume the lifetime latch before a later supported draw.
    DvzPathEnvelopeStyle style = {0};
    float width = 0;
    (void)_path_envelope_style_facts(visual, line->envelope, &style, NULL, &width);
    DvzPathAutoRenderFacts render = entry->staged_layout.auto_render;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    _path_auto_render_style(
        &render, path->cap_start, path->cap_end, path->join, path->miter_limit);
    render.width_px = style.uniform_width ? width * (double)_scene_screen_scale(figure) : NAN;
    const DvzPathAutoProfile* profile =
        _path_auto_profile_for(figure->scene, &figure->emit_exec, &render);
    if (profile == NULL || !(profile->t_warn > 0) ||
        _path_line_stroked_segments(visual) > profile->max_segments ||
        !_path_auto_render_in_domain(profile, &render))
        return;
    if (!_path_auto_density_reached(profile, samples, entry->staged_columns))
        return;
    line->warn_attempt = figure->scene->emit_attempt_serial;
    line->warn_samples = samples;
    line->warn_columns = entry->staged_columns;
    line->warn_span_samples = span_samples;
    line->warn_t = profile->t_warn;
}



/**
 * Latch and log the density warning staged by the attempt being committed.
 *
 * @param figure the emitted figure
 * @param visual the path visual
 */
static void _path_line_warn_commit(const DvzFigure* figure, const DvzVisual* visual)
{
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    uint64_t attempt = figure->scene->emit_attempt_serial;
    if (line->warn_attempt == 0 || line->warn_attempt != attempt)
        return;
    line->warn_attempt = 0;
    if (line->density_warned)
        return;
    line->density_warned = true;
    if (line->warn_span_samples > 0)
        log_warn(
            "path visual %" PRIu64 " draws STROKED at %" PRIu64 " samples over %" PRIu64
            " columns, at or above the measured %g samples per column (span: %" PRIu64
            " rows, gaps included)",
            (uint64_t)visual->id, line->warn_samples, line->warn_columns, line->warn_t,
            line->warn_span_samples);
    else
        log_warn(
            "path visual %" PRIu64 " draws STROKED at %" PRIu64 " samples over %" PRIu64
            " columns, at or above the measured %g samples per column",
            (uint64_t)visual->id, line->warn_samples, line->warn_columns, line->warn_t);
}



/**
 * Commit the line-mode status of one emitted path attachment.
 *
 * Called from the figure's successful-emission hook only, so a failed emission leaves every
 * status unchanged. Only an attachment whose draw this attempt planned is committed; its
 * counts describe the retained state the emission just consumed. The thin index staged by
 * this attempt is committed here too.
 *
 * @param figure the emitted figure
 * @param panel the panel holding the attachment
 * @param attach the emitted attachment
 */
void _scene_path_visual_commit_attach(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(panel);
    ANN(attach);
    DvzVisual* visual = attach->visual;
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
        return;
    _path_thin_upload_commit(visual);
    // Visual-level envelope state commits even when this attachment was not drawn: the
    // emission settled its demand, and the sweep retired what no draw uses.
    _path_envelope_commit_visual(figure, visual);
    // The visual-level warning latch, before any attachment status of this commit.
    _path_line_warn_commit(figure, visual);
    DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathLineAttachStatus* entry = _path_line_status_find(&path->line, attach->attach_serial);
    if (entry != NULL && entry->staged_attempt != figure->scene->emit_attempt_serial)
    {
        // Not drawn by this emission: the sweep retired its envelope buffers.
        entry->envelope_capacity = 0;
    }
    if (entry == NULL || entry->staged_attempt == 0 ||
        entry->staged_attempt != figure->scene->emit_attempt_serial)
        return;
    DvzPathLineMode mode = path->line.mode;

    DvzPathLineStatus status = {DVZ_STRUCT_INIT_FIELDS(DvzPathLineStatus)};
    status.requested = mode;
    status.effective = mode;
    status.reason = DVZ_PATH_LINE_REASON_NONE;
    status.status_flags = 0;
    status.emit_serial = figure->emit_serial;
    status.columns = entry->staged_columns;
    if (entry->decided)
        entry->envelope_capacity = entry->envelope_staged_capacity;
    entry->query = (DvzPathEnvelopeQueryFacts){0};
    // Every planned draw commits its layout, whatever its mode: a later query resolves the
    // current representation in it, including an ENVELOPE request made after this emission.
    entry->layout = entry->staged_layout;
    // The scope a CURRENT query of an AUTO attachment resolves its representation with.
    if (entry->decided && _path_line_uses_envelope(mode) && entry->staged.requested == mode)
    {
        // Planned by plan_attach: ENVELOPE, or STROKED with the reason (an ENVELOPE fallback
        // or an AUTO decision). AUTO commits the hysteresis input of the next decision.
        status = entry->staged;
        status.emit_serial = figure->emit_serial;
        status.columns = entry->staged_columns;
        if (status.effective == DVZ_PATH_LINE_STROKED)
            _path_line_stroked_counts(visual, &status);
        else
            entry->query = entry->staged_query;
    }
    else if (mode == DVZ_PATH_LINE_THIN)
    {
        // The drawn index: a successful draw implies a valid cache.
        const DvzPathThinGpuCache* thin = &path->line.thin;
        status.submitted_samples = thin->point_count;
        status.submitted_segments = thin->segment_count;
        status.submitted_runs = thin->run_count;
    }
    else
    {
        // AUTO never reports itself as effective: an attachment with no planned
        // representation draws STROKED.
        if (mode == DVZ_PATH_LINE_AUTO)
            status.effective = DVZ_PATH_LINE_STROKED;
        _path_line_stroked_counts(visual, &status);
    }
    // Statuses committed after the latch report it; older ones are not rewritten.
    if (path->line.density_warned)
        status.status_flags |= DVZ_PATH_LINE_STATUS_DENSITY_WARNED;

    entry->committed = status;
    entry->has_committed = true;
    if (path->line.envelope != NULL)
        entry->envelope_settled_stamp = path->line.envelope->demand_stamp;
    entry->staged_attempt = 0;
}



/**
 * Return whether a path visual has derived GPU data waiting for an emission.
 *
 * Only the drawn representation counts: a thin path ignores its inactive stroke cache, which
 * stays dirty until the path is stroked again. A stroked path is pending while its CPU bundle
 * is dirty, or while its current source is usable and its bundle has not been committed by a
 * successful emission. An ENVELOPE path is pending for its own envelope demand (index retry,
 * source edits outside the attributes, emitter reset) while its source is usable, and for its
 * stroke bundle only while the last emission drew some attachment STROKED.
 *
 * @param visual the path visual
 * @return whether an emission is needed for derived data
 */
bool _scene_path_visual_derived_upload_pending(const DvzVisual* visual)
{
    ANN(visual);
    const DvzPathState* path = &_visual_family_state(visual)->path;
    if (path->line.mode == DVZ_PATH_LINE_THIN)
        return _path_thin_upload_pending(visual);
    if (_path_line_uses_envelope(path->line.mode))
    {
        // Attribute, material and mode edits are pending by themselves. The stroke bundle
        // is not kept for picking or for a fallback that no attachment draws.
        bool stroke_counts = true;
        if (_path_envelope_derived_pending(visual, &stroke_counts) &&
            _scene_visual_source_usable(visual))
            return true;
        if (!stroke_counts)
            return false;
    }
    // A stroke bundle that a failed emission did not upload stays pending, unless the current
    // source is unusable: only a source edit, pending by itself, can make it drawable again.
    return path->gpu.dirty ||
           (_path_stroke_upload_uncommitted(visual) && _scene_visual_source_usable(visual));
}



/**
 * Return whether a path visual currently requests the thin representation.
 *
 * @param visual the visual
 * @return whether the visual is a thin path
 */
bool _path_line_query_is_thin(const DvzVisual* visual)
{
    return visual != NULL && visual->type == DVZ_VISUAL_TYPE_PATH &&
           _visual_family_state(visual)->path.line.mode == DVZ_PATH_LINE_THIN;
}



/**
 * Request the line representation of a path visual.
 *
 * @param visual the path visual
 * @param mode the requested line mode
 * @return DVZ_OK on success, DVZ_ERROR with the mode unchanged otherwise
 */
DvzResult dvz_path_set_line_mode(DvzVisual* visual, DvzPathLineMode mode)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_line_mode requires a path visual");
        return DVZ_ERROR;
    }
    if (mode != DVZ_PATH_LINE_STROKED && mode != DVZ_PATH_LINE_THIN &&
        mode != DVZ_PATH_LINE_ENVELOPE && mode != DVZ_PATH_LINE_AUTO)
    {
        log_error("invalid path line mode %d", (int)mode);
        return DVZ_ERROR;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path line mode"))
        return DVZ_ERROR;

    DvzPathState* path = &_visual_family_state(visual)->path;
    if (path->line.mode == mode)
        return DVZ_OK;
    if (path->dash.count > 0 && (mode == DVZ_PATH_LINE_THIN || mode == DVZ_PATH_LINE_ENVELOPE))
    {
        // Dashes exist only in the stroked lane: never drop them silently.
        log_error(
            "path line mode %s refused: the path is dashed; the mode stays %s",
            _path_line_mode_name(mode), _path_line_mode_name(path->line.mode));
        return DVZ_ERROR;
    }
    if (mode == DVZ_PATH_LINE_ENVELOPE)
    {
        // View-independent eligibility first: on failure nothing is allocated or changed.
        DvzPathEnvelopeVerdict verdict = {0};
        if (!_path_envelope_try_enable(visual, &verdict))
        {
            log_error(
                "path line mode ENVELOPE refused: %s (%" PRIu64 ", %" PRIu64 "); the mode stays %s",
                _path_line_reason_name(verdict.reason), verdict.detail[0], verdict.detail[1],
                _path_line_mode_name(path->line.mode));
            return DVZ_ERROR;
        }
    }
    else if (mode == DVZ_PATH_LINE_AUTO)
    {
        // AUTO is valid for any path: each attachment resolves eligibility and cost at
        // planning, and draws STROKED with the reason when ENVELOPE does not apply or no
        // measured profile covers the emission. Only the state allocation can fail here.
        if (!_path_envelope_ensure_state(visual))
        {
            log_error(
                "path line mode AUTO refused: %s; the mode stays %s",
                _path_line_reason_name(DVZ_PATH_LINE_REASON_RESOURCE_LIMIT),
                _path_line_mode_name(path->line.mode));
            return DVZ_ERROR;
        }
    }
    if (_path_line_uses_envelope(path->line.mode) && !_path_line_uses_envelope(mode))
    {
        // Keep the GPU bookkeeping so the next emission retires the envelope buffers.
        _path_envelope_state_drop_index(path->line.envelope);
    }
    const bool swaps_stroke_keys =
        path->line.mode == DVZ_PATH_LINE_THIN || mode == DVZ_PATH_LINE_THIN;
    path->line.mode = mode;
    // THIN does not realize the stroke material; a later STROKED route must upload it.
    _visual_family_state(visual)->material_params_dirty = true;
    if (swaps_stroke_keys)
    {
        path->gpu.dirty = true;
        path->line.thin.dirty = true;
        // THIN and STROKED upload under the same index key; ENVELOPE uses separate keys.
        path->line.thin.committed_serial = 0;
        _path_line_mark_attrs_dirty(visual);
    }
    _scene_notify_visual_changed(visual);
    return DVZ_OK;
}



/**
 * Return the line representation requested for a path visual.
 *
 * @param visual the path visual
 * @return the requested mode, or DVZ_PATH_LINE_STROKED for an invalid visual
 */
DvzPathLineMode dvz_path_line_mode(const DvzVisual* visual)
{
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_line_mode requires a path visual");
        return DVZ_PATH_LINE_STROKED;
    }
    return _visual_family_state(visual)->path.line.mode;
}



/**
 * Copy the committed line-mode status of a path visual in one panel.
 *
 * @param panel the panel holding the attachment
 * @param visual the path visual attached once to the panel
 * @param out output status
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult
dvz_panel_path_line_status(const DvzPanel* panel, const DvzVisual* visual, DvzPathLineStatus* out)
{
    if (panel == NULL || visual == NULL || out == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_panel_path_line_status requires a panel, a path visual and an output");
        return DVZ_ERROR;
    }
    const DvzPanelAttach* attach = NULL;
    uint32_t attach_count = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual != visual)
            continue;
        attach = &panel->visuals[i];
        attach_count++;
    }
    if (attach_count == 0)
    {
        log_error("dvz_panel_path_line_status: the path visual is not attached to the panel");
        return DVZ_ERROR;
    }
    if (attach_count > 1)
    {
        log_error(
            "dvz_panel_path_line_status: the path visual is attached %u times to the panel",
            attach_count);
        return DVZ_ERROR;
    }

    const DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    const DvzPathLineAttachStatus* entry = _path_line_status_find(line, attach->attach_serial);
    if (entry != NULL && entry->has_committed)
    {
        *out = entry->committed;
        return DVZ_OK;
    }
    *out = (DvzPathLineStatus){DVZ_STRUCT_INIT_FIELDS(DvzPathLineStatus)};
    out->requested = line->mode;
    out->effective = line->mode;
    out->reason = DVZ_PATH_LINE_REASON_NOT_EMITTED;
    return DVZ_OK;
}



/**
 * Path attribute hook: stroke material invalidation, then the envelope index update.
 *
 * @param visual the path visual
 * @param attr_name the storage attribute name
 * @param item_count the item count of the update
 * @return true
 */
bool _scene_path_visual_after_attr_set(DvzVisual* visual, const char* attr_name, uint32_t item_count)
{
    if (!_scene_stroke_visual_after_attr_set(visual, attr_name, item_count))
        return false;
    _path_envelope_after_attr(visual, attr_name, false);
    return true;
}



/**
 * Path range hook: capture the rows a range update is about to overwrite.
 *
 * @param visual the path visual
 * @param attr_name the storage attribute name
 * @param first_item first updated row
 * @param item_count updated row count
 */
void _scene_path_visual_before_attr_range_set(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, uint32_t item_count)
{
    _path_envelope_before_range(visual, attr_name, first_item, item_count);
}
