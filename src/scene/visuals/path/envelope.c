/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope: retained visual state, style facts and view-independent eligibility           */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/envelope.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_visual_internal.h"
#include "_visual_pipeline_internal.h"
#include "path/line_mode.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/cache.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Globals                                                                                      */
/*************************************************************************************************/

// Content stamps are process-unique, so a stamp read from any emitter identifies one content.
static atomic_uint_fast64_t _envelope_stamp_counter = 0;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return the version `_visual_bump_version()` gives after one bump.
 *
 * A range update calls the family hook before bumping the attribute version.
 *
 * @param version the current version
 * @return the next version
 */
static uint64_t _envelope_next_version(uint64_t version)
{
    return version == UINT64_MAX ? 1 : version + 1;
}



/**
 * Return the dense attribute of one visual, or NULL.
 *
 * @param visual the visual
 * @param name the attribute name
 * @param item_size the required item size
 * @return the attribute, or NULL when absent, empty or of another layout
 */
static const DvzVisualAttr*
_envelope_attr(const DvzVisual* visual, const char* name, uint32_t item_size)
{
    int idx = _attr_index(visual, name);
    if (idx < 0)
        return NULL;
    const DvzVisualAttr* attr = &visual->attrs[idx];
    if (attr->data == NULL || attr->item_count == 0 || attr->item_size != item_size)
        return NULL;
    return attr;
}



/**
 * Count the closed subpaths of one path, as the stroked lowering decides them.
 *
 * @param visual the path visual
 * @return the closed subpath count
 */
static uint64_t _envelope_closed_subpaths(const DvzVisual* visual)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const float* position = NULL;
    uint64_t count = 0;
    if (!_path_line_position(visual, &position, &count) || count == 0 || count > UINT32_MAX)
        return 0;
    uint64_t closed = 0;
    if (path->subpath_count == 0)
        return _path_stroke_subpath_closed(position, 0, (uint32_t)count) ? 1 : 0;
    uint64_t offset = 0;
    for (uint32_t i = 0; i < path->subpath_count; i++)
    {
        uint32_t length = path->subpath_lengths[i];
        if (offset + length > count)
            break;
        if (length > 0 && _path_stroke_subpath_closed(position, offset, length))
            closed++;
        offset += length;
    }
    return closed;
}



/**
 * Release the pending range capture.
 *
 * @param state the envelope state
 */
static void _envelope_pending_clear(DvzPathEnvelopeState* state)
{
    dvz_free(state->pending_old);
    state->pending_old = NULL;
    state->pending_first = 0;
    state->pending_count = 0;
    state->pending = false;
}



/**
 * Return whether the subpath lengths, if any, cover exactly the position rows.
 *
 * @param path the path state
 * @param count the position row count
 * @return whether the series can be indexed
 */
static bool _envelope_subpaths_cover(const DvzPathState* path, uint64_t count)
{
    if (path->subpath_count == 0)
        return true;
    if (path->subpath_lengths == NULL)
        return false;
    uint64_t consumed = 0;
    for (uint32_t i = 0; i < path->subpath_count; i++)
        consumed += path->subpath_lengths[i];
    return consumed == count;
}



/**
 * Consume an injected index-build failure (test hook), like a failed allocation.
 *
 * @param scene the scene, may be NULL
 * @return whether the build must fail
 */
static bool _envelope_index_fault(DvzScene* scene)
{
    if (scene == NULL || strcmp(scene->test.fail_payload_name, "envelope_index") != 0)
        return false;
    if (scene->test.fail_payload_skip > 0)
    {
        scene->test.fail_payload_skip--;
        return false;
    }
    scene->test.fail_payload_name[0] = '\0';
    log_error("path series index build failed (injected)");
    return true;
}



/**
 * Return the envelope state of one path requesting ENVELOPE or AUTO, or NULL.
 *
 * @param visual the visual
 * @return the state when the path requests ENVELOPE or AUTO
 */
static DvzPathEnvelopeState* _envelope_active_state(DvzVisual* visual)
{
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
        return NULL;
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (!_path_line_uses_envelope(line->mode))
        return NULL;
    return line->envelope;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return a new process-unique, non-zero content stamp.
 *
 * @return the stamp
 */
uint64_t _path_envelope_next_stamp(void)
{
    return (uint64_t)atomic_fetch_add_explicit(&_envelope_stamp_counter, 1, memory_order_relaxed) +
           1;
}



/**
 * Release the series index and pending capture, keeping the GPU bookkeeping.
 *
 * @param state the envelope state
 */
void _path_envelope_state_drop_index(DvzPathEnvelopeState* state)
{
    if (state == NULL)
        return;
    _path_series_index_destroy(&state->index);
    _envelope_pending_clear(state);
    state->index_valid = false;
    state->index_position_version = 0;
    state->index_subpaths_version = 0;
    state->runs_stamp = 0;
    state->position_stamp = 0;
    state->gpu_position_stamp = 0;
    state->dirty_first = 0;
    state->dirty_count = 0;
}



/**
 * Release one envelope state.
 *
 * @param state the state, may be NULL
 */
void _path_envelope_state_free(DvzPathEnvelopeState* state)
{
    if (state == NULL)
        return;
    _path_envelope_state_drop_index(state);
    dvz_free(state);
}



/**
 * Test style cache currency without scanning authored rows.
 *
 * @param visual path visual
 * @param state cached facts
 * @return whether the next style lookup is a cache hit
 */
static bool _envelope_style_current(const DvzVisual* visual, const DvzPathEnvelopeState* state)
{
    const DvzVisualAttr* color = _envelope_attr(visual, "color", sizeof(DvzColor));
    const DvzVisualAttr* width = _envelope_attr(visual, "line_width", sizeof(float));
    int idx = _attr_index(visual, "position");
    uint64_t version = idx >= 0 ? visual->attrs[idx].version : 0;
    return state->scan.valid && state->scan.color_data == (color ? color->data : NULL) &&
           state->scan.color_version == (color ? color->version : 0) &&
           state->scan.color_count == (color ? color->item_count : 0) &&
           state->scan.width_data == (width ? width->data : NULL) &&
           state->scan.width_version == (width ? width->version : 0) &&
           state->scan.width_count == (width ? width->item_count : 0) &&
           state->scan.position_version == version &&
           state->scan.subpaths_version == _visual_family_state(visual)->path.line.subpaths_version;
}



/**
 * Fill the view-independent style facts of one path visual.
 *
 * The colour, width and closed-subpath scans are O(N); with a state they are cached on the
 * attribute versions, so only a data change pays for them again.
 *
 * @param visual the path visual
 * @param state optional envelope state holding the scan cache
 * @param out output style facts
 * @param out_rgba optional output uniform colour, the first colour row's four bytes
 * @param out_width optional output uniform authored width, in logical pixels
 * @return always true; a missing colour or width makes the style non-uniform
 */
bool _path_envelope_style_facts(
    const DvzVisual* visual, DvzPathEnvelopeState* state, DvzPathEnvelopeStyle* out,
    uint32_t* out_rgba, float* out_width)
{
    ANN(visual);
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    const DvzPathState* path = &_visual_family_state(visual)->path;
    out->paint = visual->paint;
    out->custom_shader = visual->shader_desc.kind != DVZ_VISUAL_SHADER_NONE;
    out->item_range = visual->has_item_range || visual->draw_span_count > 0;
    out->item_state = _scene_visual_has_dense_attr(visual, "state_index") ||
                      _scene_visual_has_dense_attr(visual, "fragment_clip");
    out->dashed = false; // paths have no dash state; a future one adds its own reason first
    out->alpha_mode_opaque =
        visual->alpha_mode == DVZ_ALPHA_OPAQUE && visual->material.alpha_mode == DVZ_ALPHA_OPAQUE;
    out->material_opacity = visual->material.opacity;
    out->material_base_alpha = visual->material.base_color_factor[3];
    out->blend_source_over = visual->blend_mode == DVZ_BLEND_SOURCE_OVER;
    out->depth_cue = visual->material.depth_cue_enabled;
    out->endpoint_gaps = path->gap_start_px > 0.0f || path->gap_end_px > 0.0f;
    // MC02's first contract rejects singleton runs.
    out->reject_singletons = true;

    const DvzVisualAttr* color = _envelope_attr(visual, "color", sizeof(DvzColor));
    const DvzVisualAttr* width = _envelope_attr(visual, "line_width", sizeof(float));
    int pos_idx = _attr_index(visual, "position");
    uint64_t pos_version = pos_idx >= 0 ? visual->attrs[pos_idx].version : 0;
    DvzPathEnvelopeState local = {0};
    DvzPathEnvelopeState* cache = state != NULL ? state : &local;
    bool hit = _envelope_style_current(visual, cache);
    if (!hit)
    {
        dvz_memset(&cache->scan, sizeof(cache->scan), 0, sizeof(cache->scan));
        if (color != NULL)
        {
            const uint8_t* rows = (const uint8_t*)color->data;
            uint32_t rgba = 0;
            dvz_memcpy(&rgba, sizeof(rgba), rows, sizeof(rgba));
            bool uniform = true;
            uint8_t alpha_min = 255;
            for (uint32_t i = 0; i < color->item_count; i++)
            {
                uint32_t row = 0;
                dvz_memcpy(&row, sizeof(row), rows + 4u * i, sizeof(row));
                uniform = uniform && row == rgba;
                if (rows[4u * i + 3u] < alpha_min)
                    alpha_min = rows[4u * i + 3u];
            }
            cache->scan.uniform_color = uniform;
            cache->scan.alpha_min = alpha_min;
            cache->scan.rgba = rgba;
            cache->scan.color_data = color->data;
            cache->scan.color_version = color->version;
            cache->scan.color_count = color->item_count;
        }
        if (width != NULL)
        {
            const float* rows = (const float*)width->data;
            bool uniform = true;
            for (uint32_t i = 1; i < width->item_count && uniform; i++)
                uniform = rows[i] == rows[0];
            cache->scan.uniform_width = uniform;
            cache->scan.width = rows[0];
            cache->scan.width_data = width->data;
            cache->scan.width_version = width->version;
            cache->scan.width_count = width->item_count;
        }
        cache->scan.closed_subpaths = _envelope_closed_subpaths(visual);
        cache->scan.position_version = pos_version;
        cache->scan.subpaths_version = path->line.subpaths_version;
        cache->scan.valid = true;
    }
    // ENVELOPE replaces the stroked lane, which needs colour and width rows matching the
    // positions; otherwise STROKED draws the primitive strip and the style is not resolvable.
    int idx_pos = _attr_index(visual, "position");
    uint32_t rows = idx_pos >= 0 && visual->attrs[idx_pos].data != NULL
                        ? visual->attrs[idx_pos].item_count
                        : 0;
    bool lane = rows > 0 && color != NULL && width != NULL && color->item_count == rows &&
                width->item_count == rows;
    out->uniform_color = lane && cache->scan.uniform_color;
    out->color_alpha_min = color != NULL ? cache->scan.alpha_min : 255;
    out->uniform_width = lane && cache->scan.uniform_width;
    out->width_px = cache->scan.width;
    out->closed_subpaths = cache->scan.closed_subpaths;
    if (out_rgba != NULL)
        *out_rgba = cache->scan.rgba;
    if (out_width != NULL)
        *out_width = cache->scan.width;
    return true;
}



/**
 * Make the series index describe the current positions and subpaths.
 *
 * A range update keeps the index current through the attribute hooks; any other change
 * rebuilds it here in O(N) and gives it new stamps.
 *
 * @param visual the path visual
 * @param state the envelope state
 * @param scratch unused, reserved
 * @return false when the positions are not CPU-resident or the rebuild failed
 */
bool _path_envelope_index_refresh(
    DvzVisual* visual, DvzPathEnvelopeState* state, DvzPathSeriesIndex* scratch)
{
    (void)scratch;
    bool failed = false;
    return _path_envelope_index_refresh_ex(visual, state, &failed);
}



/**
 * Make the series index describe the current positions and subpaths, telling apart unusable
 * data from a failed build.
 *
 * @param visual the path visual
 * @param state the envelope state
 * @param out_failed set when the data is usable but the index could not be built (allocation
 *     failure); the caller fails the emission and `state->retry` keeps the retry demand
 * @return whether the index describes the current data
 */
bool _path_envelope_index_refresh_ex(
    DvzVisual* visual, DvzPathEnvelopeState* state, bool* out_failed)
{
    ANN(visual);
    ANN(state);
    ANN(out_failed);
    *out_failed = false;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    int idx = _attr_index(visual, "position");
    const float* position = NULL;
    uint64_t count = 0;
    if (idx < 0 || !_path_line_position(visual, &position, &count) ||
        !_envelope_subpaths_cover(path, count))
    {
        // Unusable data, not a failure: the verdict reports it and no retry is pending.
        _path_envelope_state_drop_index(state);
        state->retry = false;
        return false;
    }
    uint64_t version = visual->attrs[idx].version;
    if (state->index_valid && state->index_position_version == version &&
        state->index_subpaths_version == path->line.subpaths_version &&
        state->index.point_count == count)
        return true;

    _envelope_pending_clear(state);
    if (_envelope_index_fault(visual->scene) ||
        !_path_series_index_build(
            &state->index, position, count, path->subpath_lengths, path->subpath_count))
    {
        _path_envelope_state_drop_index(state);
        *out_failed = true;
        state->retry = true;
        return false;
    }
    state->retry = false;
    state->index_valid = true;
    state->index_position_version = version;
    state->index_subpaths_version = path->line.subpaths_version;
    state->runs_stamp = _path_envelope_next_stamp();
    state->position_stamp = _path_envelope_next_stamp();
    // The committed buffer content is unrelated to the new positions: upload all rows.
    state->gpu_position_stamp = 0;
    state->dirty_first = 0;
    state->dirty_count = 0;
    return true;
}



/**
 * Return the view-independent verdict of one path that already requests ENVELOPE.
 *
 * @param visual the path visual
 * @param state the envelope state
 * @return the verdict; NO_FINITE_RUNS when the positions cannot be indexed
 */
DvzPathEnvelopeVerdict _path_envelope_visual_verdict(DvzVisual* visual, DvzPathEnvelopeState* state)
{
    ANN(visual);
    ANN(state);
    if (_visual_family_state(visual)->path.dash.count > 0)
    {
        DvzPathEnvelopeVerdict dashed = {.reason = DVZ_PATH_LINE_REASON_DASHED};
        return dashed;
    }
    DvzPathEnvelopeStyle style = {0};
    (void)_path_envelope_style_facts(visual, state, &style, NULL, NULL);
    bool failed = false;
    if (!_path_envelope_index_refresh_ex(visual, state, &failed))
    {
        if (failed)
        {
            // An allocation failure, not a property of the data. The setter reports it as a
            // resource limit; emission uses _path_envelope_resolve_series(), which retries.
            DvzPathEnvelopeVerdict v = {.reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT};
            return v;
        }
        DvzPathSeriesIndex empty = {0};
        return _path_envelope_check_series(&style, &empty);
    }
    return _path_envelope_check_series(&style, &state->index);
}



/**
 * Resolve once per emission attempt whether an ENVELOPE path can draw the envelope at all.
 *
 * This is the view-independent half of the representation resolve, run before any stroke
 * payload is built: eligibility from the cached style scans and the series index, then the
 * view-independent resource limits of this attempt (row count, packed positions, run table).
 * The result is cached on the state for the attempt; attachments then resolve their views.
 * It is the one private resolver of the current view-independent representation: queries call
 * it with attempt zero, which reads and writes no cache.
 *
 * @param visual the path visual, requesting ENVELOPE with an allocated state
 * @param limits the limits of this emission's capabilities
 * @param attempt the emission attempt serial, zero outside an emission
 * @param out output verdict, NONE when eligible
 * @return ELIGIBLE, INELIGIBLE with the verdict, or FAILED when the index could not be built
 */
DvzPathEnvelopeSeriesResult _path_envelope_resolve_series(
    DvzVisual* visual, const DvzPathEnvelopeLimits* limits, uint64_t attempt,
    DvzPathEnvelopeVerdict* out)
{
    ANN(visual);
    ANN(limits);
    ANN(out);
    DvzPathEnvelopeState* state = _visual_family_state(visual)->path.line.envelope;
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    if (state == NULL)
    {
        out->reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT;
        out->detail[0] = sizeof(DvzPathEnvelopeState);
        return DVZ_PATH_ENVELOPE_SERIES_INELIGIBLE;
    }
    if (attempt != 0 && state->series_attempt == attempt)
    {
        *out = state->series_verdict;
        return state->series_result;
    }
    if (_visual_family_state(visual)->path.dash.count > 0)
    {
        // A dashed path draws only the stroked lane (AUTO); ENVELOPE refuses dashes at setters.
        out->reason = DVZ_PATH_LINE_REASON_DASHED;
        return DVZ_PATH_ENVELOPE_SERIES_INELIGIBLE;
    }

    if (attempt != 0 && state->auto_cost_attempt != attempt)
    {
        const float* positions = NULL;
        uint64_t rows = 0;
        (void)_path_line_position(visual, &positions, &rows);
        int idx = _attr_index(visual, "position");
        bool current = state->index_valid && idx >= 0 &&
                       state->index_position_version == visual->attrs[idx].version &&
                       state->index_subpaths_version ==
                           _visual_family_state(visual)->path.line.subpaths_version &&
                       state->index.point_count == rows;
        state->auto_cost_attempt = attempt;
        state->auto_prepare_samples = current ? 0 : rows;
        state->auto_style_samples = _envelope_style_current(visual, state) ? 0 : rows;
    }
    DvzPathEnvelopeStyle style = {0};
    (void)_path_envelope_style_facts(visual, state, &style, NULL, NULL);
    bool failed = false;
    DvzPathEnvelopeSeriesResult result = DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE;
    if (!_path_envelope_index_refresh_ex(visual, state, &failed))
    {
        if (failed)
        {
            result = DVZ_PATH_ENVELOPE_SERIES_FAILED;
            out->reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT;
        }
        else
        {
            DvzPathSeriesIndex empty = {0};
            *out = _path_envelope_check_series(&style, &empty);
            result = DVZ_PATH_ENVELOPE_SERIES_INELIGIBLE;
        }
    }
    else
    {
        *out = _path_envelope_check_series(&style, &state->index);
        if (out->reason == DVZ_PATH_LINE_REASON_NONE)
            *out = _path_envelope_check_series_limits(&state->index, limits);
        result = out->reason == DVZ_PATH_LINE_REASON_NONE ? DVZ_PATH_ENVELOPE_SERIES_ELIGIBLE
                                                          : DVZ_PATH_ENVELOPE_SERIES_INELIGIBLE;
    }
    // A failure is not cached: nothing of this attempt commits, and the next one retries.
    // Outside an emission (attempt zero, e.g. a query) nothing is cached either.
    if (attempt != 0 && result != DVZ_PATH_ENVELOPE_SERIES_FAILED)
    {
        state->series_attempt = attempt;
        state->series_result = result;
        state->series_verdict = *out;
    }
    return result;
}



/**
 * Check view-independent eligibility and allocate the envelope state on success.
 *
 * Nothing is allocated or changed when the check fails: the index is built in a local and
 * released.
 *
 * @param visual the path visual
 * @param out output verdict
 * @return whether the state is ready; false on ineligibility or allocation failure
 */
bool _path_envelope_try_enable(DvzVisual* visual, DvzPathEnvelopeVerdict* out)
{
    ANN(visual);
    ANN(out);
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    DvzPathEnvelopeState local = {0};
    DvzPathEnvelopeState* state = line->envelope != NULL ? line->envelope : &local;
    *out = _path_envelope_visual_verdict(visual, state);
    if (out->reason != DVZ_PATH_LINE_REASON_NONE)
    {
        if (state == &local)
            _path_envelope_state_drop_index(&local);
        return false;
    }
    if (state != &local)
        return true;
    DvzPathEnvelopeState* owned =
        (DvzPathEnvelopeState*)dvz_calloc(1, sizeof(DvzPathEnvelopeState));
    if (owned == NULL)
    {
        _path_envelope_state_drop_index(&local);
        out->reason = DVZ_PATH_LINE_REASON_RESOURCE_LIMIT;
        out->detail[0] = sizeof(DvzPathEnvelopeState);
        out->detail[1] = 0;
        return false;
    }
    *owned = local;
    line->envelope = owned;
    return true;
}



/**
 * Allocate the envelope state of an AUTO request, without any eligibility requirement.
 *
 * AUTO is valid for every path: eligibility is resolved per attachment at planning, where an
 * ineligible series draws STROKED with its reason. The index is built there too.
 *
 * @param visual the path visual
 * @return false on allocation failure only
 */
bool _path_envelope_ensure_state(DvzVisual* visual)
{
    ANN(visual);
    DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (line->envelope != NULL)
        return true;
    line->envelope = (DvzPathEnvelopeState*)dvz_calloc(1, sizeof(DvzPathEnvelopeState));
    return line->envelope != NULL;
}



/**
 * Capture the old rows of a position range update before they are overwritten.
 *
 * Called by `dvz_visual_set_data_range()` after validation and right before the copy. Only an
 * index that describes the current positions is updated incrementally; any other index is
 * rebuilt at the next planning.
 *
 * @param visual the visual
 * @param attr_name the storage attribute name
 * @param first_item first updated row
 * @param item_count updated row count
 */
void _path_envelope_before_range(
    DvzVisual* visual, const char* attr_name, uint32_t first_item, uint32_t item_count)
{
    DvzPathEnvelopeState* state = _envelope_active_state(visual);
    if (state == NULL || attr_name == NULL || strcmp(attr_name, "position") != 0)
        return;
    _envelope_pending_clear(state);
    int idx = _attr_index(visual, "position");
    const float* position = NULL;
    uint64_t count = 0;
    if (!state->index_valid || idx < 0 || !_path_line_position(visual, &position, &count) ||
        state->index_position_version != visual->attrs[idx].version ||
        state->index_subpaths_version != _visual_family_state(visual)->path.line.subpaths_version ||
        state->index.point_count != count || (uint64_t)first_item + item_count > count)
    {
        state->index_valid = false;
        return;
    }
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(item_count, 3u * sizeof(float), &bytes) || bytes > SIZE_MAX)
    {
        state->index_valid = false;
        return;
    }
    state->pending_old = (float*)dvz_malloc((size_t)bytes);
    if (state->pending_old == NULL)
    {
        state->index_valid = false;
        return;
    }
    dvz_memcpy(state->pending_old, (size_t)bytes, &position[3u * (uint64_t)first_item], (size_t)bytes);
    state->pending_first = first_item;
    state->pending_count = item_count;
    state->pending = true;
}



/**
 * Apply a captured range update, or invalidate the index after any other attribute change.
 *
 * @param visual the visual
 * @param attr_name the storage attribute name
 * @param range unused: a pending capture identifies the range path
 */
void _path_envelope_after_attr(DvzVisual* visual, const char* attr_name, bool range)
{
    (void)range;
    DvzPathEnvelopeState* state = _envelope_active_state(visual);
    if (state == NULL || attr_name == NULL || strcmp(attr_name, "position") != 0)
        return;
    if (!state->pending)
    {
        // A full set: the version check rebuilds the index at the next planning.
        state->index_valid = false;
        return;
    }
    const DvzPathState* path = &_visual_family_state(visual)->path;
    int idx = _attr_index(visual, "position");
    const float* position = NULL;
    uint64_t count = 0;
    DvzPathSeriesUpdate update = {0};
    bool ok = idx >= 0 && _path_line_position(visual, &position, &count) &&
              _path_series_update_range(
                  &state->index, position, count, state->pending_first, state->pending_count,
                  state->pending_old, path->subpath_lengths, path->subpath_count, &update);
    if (!ok)
    {
        _envelope_pending_clear(state);
        state->index_valid = false;
        return;
    }
    // dvz_visual_set_data_range() bumps the version right after this hook.
    state->index_position_version = _envelope_next_version(visual->attrs[idx].version);
    state->position_stamp = _path_envelope_next_stamp();
    if (update.rebuilt)
        state->runs_stamp = _path_envelope_next_stamp();
    uint64_t first = state->pending_first;
    uint64_t end = first + state->pending_count;
    if (state->dirty_count > 0)
    {
        uint64_t old_end = state->dirty_first + state->dirty_count;
        first = first < state->dirty_first ? first : state->dirty_first;
        end = end > old_end ? end : old_end;
    }
    state->dirty_first = first;
    state->dirty_count = end - first;
    _envelope_pending_clear(state);
}



/**
 * Invalidate the series index after a subpath change.
 *
 * @param visual the path visual
 */
void _path_envelope_subpaths_changed(DvzVisual* visual)
{
    DvzPathEnvelopeState* state = _envelope_active_state(visual);
    if (state != NULL)
    {
        _envelope_pending_clear(state);
        state->index_valid = false;
        state->source_pending = true;
    }
}



/**
 * Record an envelope-relevant change that does not go through the attributes, such as
 * endpoint gaps, so an ENVELOPE path that draws no stroke still requests an emission.
 *
 * @param visual the path visual
 */
void _path_envelope_source_changed(DvzVisual* visual)
{
    DvzPathEnvelopeState* state = _envelope_active_state(visual);
    if (state != NULL)
    {
        state->source_pending = true;
        state->demand_stamp = _path_envelope_next_stamp();
    }
}



/**
 * Forget the GPU residency of the envelope after an emitter reset.
 *
 * The new emitter holds no envelope buffer: producer stamps are gone, so the next emission
 * uploads and computes again. Retired stroke buffers are gone too.
 *
 * @param line the path line state
 */
void _path_envelope_emitter_reset(DvzPathLineState* line)
{
    if (line == NULL || line->envelope == NULL)
        return;
    DvzPathEnvelopeState* state = line->envelope;
    state->gpu_position_stamp = 0;
    state->dirty_first = 0;
    state->dirty_count = 0;
    state->gpu_resident = false;
    state->positions_attempt = 0;
    state->runs_attempt = 0;
    state->style_attempt = 0;
    state->retire_attempt = 0;
    state->stroke_retire_attempt = 0;
    state->emitter_dropped = _path_line_uses_envelope(line->mode);
    state->demand_stamp = _path_envelope_next_stamp();
}



/**
 * Return whether a live attachment still needs its current source/reset revision emitted.
 *
 * @param panel the attachment's panel
 * @param attach the attachment
 * @return whether that attachment has unsettled usable envelope work
 */
bool _path_envelope_attachment_pending(
    const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (panel == NULL || attach == NULL || attach->visual == NULL)
        return false;
    const DvzVisual* visual = attach->visual;
    if (visual->type != DVZ_VISUAL_TYPE_PATH || !visual->visible ||
        !_scene_visual_source_usable(visual))
        return false;
    const DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    if (!_path_line_uses_envelope(line->mode) || line->envelope == NULL)
        return false;
    const DvzPathLineAttachStatus* entry = _path_line_status_find(line, attach->attach_serial);
    return line->envelope->retry || entry == NULL || !entry->has_committed ||
           entry->envelope_settled_stamp != line->envelope->demand_stamp;
}



/**
 * Aggregate actual STROKED ownership over live attachments in all figures.
 *
 * @param visual the path
 * @param attempt current candidate attempt, zero to use committed state only
 * @return whether an attachment requires the expanded bundle
 */
bool _path_envelope_stroke_needed_any(const DvzVisual* visual, uint64_t attempt)
{
    const DvzScene* scene = visual->scene;
    const DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* figure = &scene->figures[fi];
        if (figure->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < figure->panel_count; pi++)
        {
            const DvzPanel* panel = &figure->panels[pi];
            if (panel->figure != figure)
                continue;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
            {
                if (panel->visuals[ai].visual != visual || !visual->visible)
                    continue;
                const DvzPathLineAttachStatus* entry =
                    _path_line_status_find(line, panel->visuals[ai].attach_serial);
                if (entry == NULL)
                    continue;
                if (attempt != 0 && entry->staged_attempt == attempt && entry->decided)
                {
                    if (entry->staged.effective == DVZ_PATH_LINE_STROKED)
                        return true;
                }
                else if (entry->has_committed &&
                         entry->committed.effective == DVZ_PATH_LINE_STROKED)
                    return true;
            }
        }
    }
    return false;
}



/**
 * Return whether an ENVELOPE path has envelope work waiting for an emission.
 *
 * The stroke cache counts only while the last successful emission drew some attachment
 * STROKED; an ENVELOPE-only path ignores it, as THIN does.
 *
 * @param visual the path visual
 * @param out_stroke_counts set when the caller must also report the stroke cache
 * @return whether envelope work is pending
 */
bool _path_envelope_derived_pending(const DvzVisual* visual, bool* out_stroke_counts)
{
    ANN(visual);
    ANN(out_stroke_counts);
    const DvzPathLineState* line = &_visual_family_state(visual)->path.line;
    const DvzPathEnvelopeState* state = line->envelope;
    *out_stroke_counts = true;
    if (!_path_line_uses_envelope(line->mode) || state == NULL)
        return false;
    *out_stroke_counts = _path_envelope_stroke_needed_any(visual, 0);
    const DvzScene* scene = visual->scene;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        const DvzFigure* figure = &scene->figures[fi];
        if (figure->scene != scene)
            continue;
        for (uint32_t pi = 0; pi < figure->panel_count; pi++)
        {
            const DvzPanel* panel = &figure->panels[pi];
            if (panel->figure != figure)
                continue;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
                if (panel->visuals[ai].visual == visual &&
                    _path_envelope_attachment_pending(panel, &panel->visuals[ai]))
                    return true;
        }
    }
    return false;
}



/**
 * Commit the visual-level envelope uploads and retirements of a successful attempt.
 *
 * Called for every visible attachment of the committed figure, drawn or not. Idempotent: the
 * first call commits, later ones find nothing staged.
 *
 * @param figure the emitted figure
 * @param visual the path visual
 */
void _path_envelope_commit_visual(const DvzFigure* figure, DvzVisual* visual)
{
    ANN(figure);
    ANN(figure->scene);
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
        return;
    DvzPathEnvelopeState* state = _visual_family_state(visual)->path.line.envelope;
    if (state == NULL)
        return;
    uint64_t attempt = figure->scene->emit_attempt_serial;
    if (state->positions_attempt != 0 && state->positions_attempt == attempt)
    {
        // The candidate emitter, now committed, holds the staged positions.
        state->gpu_position_stamp = state->staged_position_stamp;
        state->dirty_first = 0;
        state->dirty_count = 0;
        state->positions_attempt = 0;
    }
    if ((state->runs_attempt != 0 && state->runs_attempt == attempt) ||
        (state->style_attempt != 0 && state->style_attempt == attempt))
    {
        state->gpu_resident = true;
        state->runs_attempt = 0;
        state->style_attempt = 0;
    }
    if (state->retire_attempt != 0 && state->retire_attempt == attempt)
    {
        state->gpu_resident = false;
        state->gpu_position_stamp = 0;
        state->retire_attempt = 0;
    }
    // This emission planned every drawn attachment of the visual from the current source, so
    // its source and reset demand is settled; an undrawn attachment asks again when a layout
    // or attachment change makes it drawn.
    if (state->series_attempt == attempt)
        state->stroke_needed = _path_envelope_stroke_needed_any(visual, attempt);
    state->source_pending = false;
    state->emitter_dropped = false;
    if (state->stroke_retire_attempt != 0 && state->stroke_retire_attempt == attempt)
    {
        // No attachment drew STROKED: the bundle left the emitter and its CPU expansion goes
        // too. It is rebuilt from the retained attributes if a fallback needs it again.
        DvzPathGpuCache* cache = &_visual_family_state(visual)->path.gpu;
        _path_stroke_gpu_cache_free(cache);
        cache->dirty = true;
        state->stroke_retire_attempt = 0;
    }
}
