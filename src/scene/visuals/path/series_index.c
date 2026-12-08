/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path series index and view-independent envelope eligibility                                  */
/*************************************************************************************************/

/*
 * A row is a gap when x, y or z is non-finite, as in stroked lowering. Runs are finite spans
 * split at subpath boundaries; only runs of two rows or more draw. Monotonicity is global over
 * every finite row in index order, across gaps, subpaths and singletons, tracked by counting
 * strictly increasing and strictly decreasing adjacent finite pairs. A range update compares
 * against the nearest finite rows outside the range, not the immediate neighbours.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/envelope_core.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether one packed xyz row is finite.
 *
 * @param row three floats
 * @return whether x, y and z are finite
 */
static bool _series_row_finite(const float* row)
{
    return isfinite(row[0]) && isfinite(row[1]) && isfinite(row[2]);
}



/**
 * Allocate one u64 table.
 *
 * @param count element count, zero allowed
 * @return the table, or NULL on failure
 */
static uint64_t* _series_alloc_u64(uint64_t count)
{
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(count > 0 ? count : 1, sizeof(uint64_t), &bytes) ||
        bytes > SIZE_MAX)
        return NULL;
    return (uint64_t*)dvz_calloc(1, (size_t)bytes);
}



/**
 * Count strictly increasing and decreasing adjacent pairs of a chain of x values.
 *
 * The chain is: the optional finite row before the range, the finite rows of a block, then the
 * optional finite row after the range.
 *
 * @param before x of the row before, used when has_before
 * @param has_before whether the chain starts with that row
 * @param block packed xyz rows of the block
 * @param count block row count
 * @param after x of the row after, used when has_after
 * @param has_after whether the chain ends with that row
 * @param out_up output increasing pair count
 * @param out_down output decreasing pair count
 */
static void _series_chain_pairs(
    float before, bool has_before, const float* block, uint64_t count, float after,
    bool has_after, uint64_t* out_up, uint64_t* out_down)
{
    uint64_t up = 0;
    uint64_t down = 0;
    bool has_prev = has_before;
    float prev = before;
    for (uint64_t i = 0; i < count; i++)
    {
        const float* row = block + 3 * i;
        if (!_series_row_finite(row))
            continue;
        if (has_prev)
        {
            up += row[0] > prev ? 1u : 0u;
            down += row[0] < prev ? 1u : 0u;
        }
        prev = row[0];
        has_prev = true;
    }
    if (has_after && has_prev)
    {
        up += after > prev ? 1u : 0u;
        down += after < prev ? 1u : 0u;
    }
    *out_up = up;
    *out_down = down;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Release the tables of one series index.
 *
 * @param index the index
 */
void _path_series_index_destroy(DvzPathSeriesIndex* index)
{
    if (index == NULL)
        return;
    dvz_free(index->span_start);
    dvz_free(index->span_end);
    dvz_free(index->run_start);
    dvz_free(index->run_end);
    uint64_t probes = index->probes;
    uint64_t rebuilds = index->rebuilds;
    dvz_memset(index, sizeof(DvzPathSeriesIndex), 0, sizeof(DvzPathSeriesIndex));
    index->probes = probes;
    index->rebuilds = rebuilds;
}



/**
 * Rebuild one series index from packed float32 xyz positions in O(N).
 *
 * @param index the index, rebuilt in place; previous tables are released
 * @param position packed xyz rows
 * @param point_count row count
 * @param subpath_lengths subpath lengths, or NULL for one subpath
 * @param subpath_count subpath count, zero for one subpath
 * @return false when subpaths do not cover the rows or on allocation failure
 */
bool _path_series_index_build(
    DvzPathSeriesIndex* index, const float* position, uint64_t point_count,
    const uint32_t* subpath_lengths, uint32_t subpath_count)
{
    ANN(index);
    _path_series_index_destroy(index);
    index->rebuilds++;
    if (point_count > 0)
        ANN(position);
    if (subpath_count > 0)
    {
        ANN(subpath_lengths);
        uint64_t consumed = 0;
        for (uint32_t i = 0; i < subpath_count; i++)
            consumed += subpath_lengths[i];
        if (consumed != point_count)
        {
            log_error("path series subpath lengths must sum to the point count");
            return false;
        }
    }

    // First pass: count spans and runs.
    uint64_t span_count = 0;
    uint64_t run_count = 0;
    uint64_t sub = 0;
    uint64_t sub_end = subpath_count > 0 ? subpath_lengths[0] : point_count;
    uint64_t piece = 0; /* finite rows in the current subpath piece */
    bool prev_finite = false;
    for (uint64_t i = 0; i < point_count; i++)
    {
        while (subpath_count > 0 && i >= sub_end && sub + 1 < subpath_count)
            sub_end += subpath_lengths[++sub];
        bool subpath_start = i > 0 && subpath_count > 0 && i == sub_end - subpath_lengths[sub];
        bool finite = _series_row_finite(position + 3 * i);
        if (finite && !prev_finite)
            span_count++;
        if (!finite || subpath_start)
        {
            run_count += piece >= 2 ? 1u : 0u;
            piece = 0;
        }
        piece += finite ? 1u : 0u;
        prev_finite = finite;
    }
    run_count += piece >= 2 ? 1u : 0u;

    index->span_start = _series_alloc_u64(span_count);
    index->span_end = _series_alloc_u64(span_count);
    index->run_start = _series_alloc_u64(run_count);
    index->run_end = _series_alloc_u64(run_count);
    if (index->span_start == NULL || index->span_end == NULL || index->run_start == NULL ||
        index->run_end == NULL)
    {
        log_error("failed to allocate the path series index");
        _path_series_index_destroy(index);
        return false;
    }

    // Second pass: fill the tables, pair counters, z reference and extents.
    index->point_count = point_count;
    sub = 0;
    sub_end = subpath_count > 0 ? subpath_lengths[0] : point_count;
    prev_finite = false;
    bool has_prev_x = false;
    float prev_x = 0.0f;
    uint64_t piece_start = 0;
    piece = 0;
    for (uint64_t i = 0; i <= point_count; i++)
    {
        bool finite = false;
        bool subpath_start = false;
        if (i < point_count)
        {
            while (subpath_count > 0 && i >= sub_end && sub + 1 < subpath_count)
                sub_end += subpath_lengths[++sub];
            subpath_start = i > 0 && subpath_count > 0 && i == sub_end - subpath_lengths[sub];
            finite = _series_row_finite(position + 3 * i);
        }
        if (finite && !prev_finite)
            index->span_start[index->span_count] = i;
        if (!finite && prev_finite)
            index->span_end[index->span_count++] = i;
        if (!finite || subpath_start)
        {
            if (piece >= 2)
            {
                index->run_start[index->run_count] = piece_start;
                index->run_end[index->run_count++] = piece_start + piece;
            }
            else if (piece == 1)
            {
                index->singleton_count++;
            }
            piece = 0;
        }
        if (finite)
        {
            if (piece == 0)
                piece_start = i;
            piece++;
            const float* row = position + 3 * i;
            if (has_prev_x)
            {
                index->up += row[0] > prev_x ? 1u : 0u;
                index->down += row[0] < prev_x ? 1u : 0u;
            }
            prev_x = row[0];
            has_prev_x = true;
            if (index->finite_count == 0)
                index->z_ref = row[2];
            // -0 and +0 compare equal, so both lie on one plane.
            index->z_mismatch += row[2] != index->z_ref ? 1u : 0u;
            index->finite_count++;
            index->x_abs_max = fmax(index->x_abs_max, fabs((double)row[0]));
            index->y_abs_max = fmax(index->y_abs_max, fabs((double)row[1]));
            index->z_abs_max = fmax(index->z_abs_max, fabs((double)row[2]));
        }
        prev_finite = finite;
    }
    ASSERT(index->span_count == span_count);
    ASSERT(index->run_count == run_count);
    return true;
}



/**
 * Return the screen-independent x direction of the finite rows.
 *
 * @param index the index
 * @return +1 or -1 for monotone x, 0 when every finite x is equal, 2 when not monotone
 */
int _path_series_direction(const DvzPathSeriesIndex* index)
{
    ANN(index);
    if (index->up > 0 && index->down > 0)
        return 2;
    return index->up > 0 ? 1 : (index->down > 0 ? -1 : 0);
}



/**
 * Return the nearest finite row strictly before one row, in O(log spans).
 *
 * @param index the index
 * @param row the row
 * @return the finite row, or UINT64_MAX when none
 */
uint64_t _path_series_finite_pred(DvzPathSeriesIndex* index, uint64_t row)
{
    ANN(index);
    index->probes++;
    // k = number of spans that start before row.
    uint64_t lo = 0;
    uint64_t hi = index->span_count;
    while (lo < hi)
    {
        uint64_t mid = lo + (hi - lo) / 2;
        if (index->span_start[mid] < row)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0)
        return UINT64_MAX;
    uint64_t k = lo - 1;
    uint64_t end = index->span_end[k] < row ? index->span_end[k] : row;
    return end - 1;
}



/**
 * Return the nearest finite row at or after one row, in O(log spans).
 *
 * @param index the index
 * @param row the row
 * @return the finite row, or UINT64_MAX when none
 */
uint64_t _path_series_finite_succ(DvzPathSeriesIndex* index, uint64_t row)
{
    ANN(index);
    index->probes++;
    // k = first span that ends after row.
    uint64_t lo = 0;
    uint64_t hi = index->span_count;
    while (lo < hi)
    {
        uint64_t mid = lo + (hi - lo) / 2;
        if (index->span_end[mid] <= row)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == index->span_count)
        return UINT64_MAX;
    return index->span_start[lo] > row ? index->span_start[lo] : row;
}



/**
 * Apply one position range update.
 *
 * The pair counters change by the difference between the old and new chains formed by the
 * nearest finite rows outside the range and the finite rows inside it, in O(n + log N). The
 * tables are rebuilt in O(N) only when a row changes finiteness, when z stops matching, or when
 * the row count changed.
 *
 * @param index the index, describing the positions before the update
 * @param position packed xyz rows after the update
 * @param point_count row count after the update
 * @param first first updated row
 * @param count updated row count
 * @param old_rows packed xyz rows of the range before the update
 * @param subpath_lengths subpath lengths, used by a rebuild
 * @param subpath_count subpath count, used by a rebuild
 * @param out output update facts
 * @return false on an invalid range or a failed rebuild
 */
bool _path_series_update_range(
    DvzPathSeriesIndex* index, const float* position, uint64_t point_count, uint64_t first,
    uint64_t count, const float* old_rows, const uint32_t* subpath_lengths,
    uint32_t subpath_count, DvzPathSeriesUpdate* out)
{
    ANN(index);
    ANN(out);
    out->pred = UINT64_MAX;
    out->succ = UINT64_MAX;
    out->rebuilt = false;
    if (point_count != index->point_count)
    {
        // Growth or shrink moves every table: full rebuild.
        out->rebuilt = true;
        return _path_series_index_build(
            index, position, point_count, subpath_lengths, subpath_count);
    }
    if (first > point_count || count > point_count - first)
    {
        log_error("path series range update is outside the series");
        return false;
    }
    if (count == 0)
        return true;
    ANN(position);
    ANN(old_rows);

    out->pred = _path_series_finite_pred(index, first);
    out->succ = _path_series_finite_succ(index, first + count);
    bool has_pred = out->pred != UINT64_MAX;
    bool has_succ = out->succ != UINT64_MAX;
    float pred_x = has_pred ? position[3 * out->pred] : 0.0f;
    float succ_x = has_succ ? position[3 * out->succ] : 0.0f;
    const float* new_rows = position + 3 * first;

    uint64_t old_up = 0;
    uint64_t old_down = 0;
    uint64_t new_up = 0;
    uint64_t new_down = 0;
    _series_chain_pairs(pred_x, has_pred, old_rows, count, succ_x, has_succ, &old_up, &old_down);
    _series_chain_pairs(pred_x, has_pred, new_rows, count, succ_x, has_succ, &new_up, &new_down);
    ASSERT(old_up <= index->up && old_down <= index->down);
    index->up = index->up - old_up + new_up;
    index->down = index->down - old_down + new_down;

    bool finiteness_changed = false;
    for (uint64_t i = 0; i < count; i++)
    {
        const float* o = old_rows + 3 * i;
        const float* n = new_rows + 3 * i;
        bool of = _series_row_finite(o);
        bool nf = _series_row_finite(n);
        finiteness_changed |= of != nf;
        if (of)
            index->z_mismatch -= o[2] != index->z_ref ? 1u : 0u;
        if (nf)
        {
            index->z_mismatch += n[2] != index->z_ref ? 1u : 0u;
            index->x_abs_max = fmax(index->x_abs_max, fabs((double)n[0]));
            index->y_abs_max = fmax(index->y_abs_max, fabs((double)n[1]));
            index->z_abs_max = fmax(index->z_abs_max, fabs((double)n[2]));
        }
    }
    // A z mismatch may only mean the reference row itself moved: rescan once to decide.
    if (finiteness_changed || index->z_mismatch > 0)
    {
        out->rebuilt = true;
        return _path_series_index_build(
            index, position, point_count, subpath_lengths, subpath_count);
    }
    return true;
}



/**
 * Run the view-independent envelope eligibility checks in their fixed order.
 *
 * The checks read retained state only and stop at the first failure, before any allocation or
 * state change.
 *
 * @param style retained style facts
 * @param index the series index
 * @return the verdict
 */
DvzPathEnvelopeVerdict
_path_envelope_check_series(const DvzPathEnvelopeStyle* style, const DvzPathSeriesIndex* index)
{
    ANN(style);
    ANN(index);
    DvzPathEnvelopeVerdict v = {.reason = DVZ_PATH_LINE_REASON_NONE};
    if (style->paint || style->custom_shader || style->item_range || style->item_state ||
        style->dashed)
        v.reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_VISUAL_STATE;
    else if (
        !style->alpha_mode_opaque || !(style->material_opacity >= 1.0f) ||
        !(style->material_base_alpha >= 1.0f) || style->color_alpha_min < 255)
    {
        v.reason = DVZ_PATH_LINE_REASON_NOT_OPAQUE;
        v.detail[0] = style->color_alpha_min;
    }
    else if (!style->blend_source_over)
        v.reason = DVZ_PATH_LINE_REASON_UNSUPPORTED_BLEND;
    else if (style->depth_cue)
        v.reason = DVZ_PATH_LINE_REASON_DEPTH_CUE;
    else if (
        !style->uniform_color || !style->uniform_width || !isfinite(style->width_px) ||
        !(style->width_px > 0.0f))
        v.reason = DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE;
    else if (style->closed_subpaths > 0)
    {
        v.reason = DVZ_PATH_LINE_REASON_CLOSED_SUBPATH;
        v.detail[0] = style->closed_subpaths;
    }
    else if (style->endpoint_gaps)
        v.reason = DVZ_PATH_LINE_REASON_ENDPOINT_GAPS;
    else if (index->z_mismatch > 0)
    {
        v.reason = DVZ_PATH_LINE_REASON_NON_PLANAR_Z;
        v.detail[0] = index->z_mismatch;
    }
    else if (_path_series_direction(index) == 2)
    {
        v.reason = DVZ_PATH_LINE_REASON_NON_MONOTONE_X;
        v.detail[0] = index->up;
        v.detail[1] = index->down;
    }
    else if (index->run_count == 0)
        v.reason = DVZ_PATH_LINE_REASON_NO_FINITE_RUNS;
    else if (style->reject_singletons && index->singleton_count > 0)
    {
        v.reason = DVZ_PATH_LINE_REASON_SINGLETON_RUNS;
        v.detail[0] = index->singleton_count;
    }
    return v;
}
