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
#include "datoviz/scene.h"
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
static const char* _path_line_mode_name(DvzPathLineMode mode)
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
 * Find the status entry of one attachment.
 *
 * @param line the path line state
 * @param attach_serial the attachment serial
 * @return the entry, or NULL when missing
 */
static DvzPathLineAttachStatus*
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
 * An entry left by an attachment that is no longer in the panel is reused, so detaching and
 * attaching again does not grow the table.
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
    for (uint32_t i = 0; i < line->status_count && entry == NULL; i++)
    {
        if (line->statuses[i].panel_id == panel->id &&
            !_path_line_panel_has_attach(panel, line->statuses[i].attach_serial))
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
    entry->staged_attempt = figure->scene->emit_attempt_serial;
    entry->staged_columns = facts->columns;
    return true;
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
    DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathLineAttachStatus* entry = _path_line_status_find(&path->line, attach->attach_serial);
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
    if (mode == DVZ_PATH_LINE_THIN)
    {
        // The drawn index: a successful draw implies a valid cache.
        const DvzPathThinGpuCache* thin = &path->line.thin;
        status.submitted_samples = thin->point_count;
        status.submitted_segments = thin->segment_count;
        status.submitted_runs = thin->run_count;
    }
    else
    {
        const DvzPathLineCounts* counts = _path_line_counts_refresh(visual);
        status.submitted_samples = counts->point_count;
        status.submitted_runs = counts->run_count;
        if (_scene_visual_has_dense_attr(visual, "line_width"))
            status.submitted_segments = path->gpu.segment_count;
        else
            // The primitive strip submits every adjacent pair, gaps included.
            status.submitted_segments = counts->point_count >= 2 ? counts->point_count - 1 : 0;
    }

    entry->committed = status;
    entry->has_committed = true;
    entry->staged_attempt = 0;
}



/**
 * Return whether a path visual has derived GPU data waiting for an emission.
 *
 * Only the drawn representation counts: a thin path ignores its inactive stroke cache, which
 * stays dirty until the path is stroked again. A stroked path is pending while its CPU bundle
 * is dirty, or while its current source is usable and its bundle has not been committed by a
 * successful emission.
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
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_line_mode requires a path visual");
        return DVZ_ERROR;
    }
    if (mode == DVZ_PATH_LINE_ENVELOPE || mode == DVZ_PATH_LINE_AUTO)
    {
        log_error(
            "path line mode %s is not available in this release; the mode stays %s",
            _path_line_mode_name(mode),
            _path_line_mode_name(_visual_family_state(visual)->path.line.mode));
        return DVZ_ERROR;
    }
    if (mode != DVZ_PATH_LINE_STROKED && mode != DVZ_PATH_LINE_THIN)
    {
        log_error("invalid path line mode %d", (int)mode);
        return DVZ_ERROR;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path line mode"))
        return DVZ_ERROR;

    DvzPathState* path = &_visual_family_state(visual)->path;
    if (path->line.mode == mode)
        return DVZ_OK;
    path->line.mode = mode;
    // THIN does not realize the stroke material; a later STROKED route must upload it.
    _visual_family_state(visual)->material_params_dirty = true;
    path->gpu.dirty = true;
    path->line.thin.dirty = true;
    // Both representations upload under the same index key: the GPU index is now foreign.
    path->line.thin.committed_serial = 0;
    _path_line_mark_attrs_dirty(visual);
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
