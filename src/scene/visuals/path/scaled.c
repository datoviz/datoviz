/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path scaled geometry on nonlinear 2D axes                                                    */
/*************************************************************************************************/

/*
 * Stroked paths rebuild their whole stroke bundle from scaled positions, so finite runs, flags
 * and distances follow the scaled geometry and a masked value breaks a run like a NaN source
 * value. Thin paths scale their positions and rebuild the finite-run index.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/internal.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "core/panel_layout_internal.h"
#include "path/line_mode.h"
#include "registry/registry.h"
#include "scene_emit/scale_build.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/cache.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether the current path lowering has a scaled form (thin or stroked).
 *
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @return whether the path can draw on a nonlinear axis
 */
bool _scene_path_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    if (_visual_family_state(visual)->path.rectangle_paint)
        return false;
    ANN(lowering);
    return lowering->path_thin_cache != NULL ||
           lowering->renderable_kind == DVZ_RENDERABLE_PATH_STROKE;
}


/**
 * Fold the path inputs of the scaled build into a variant stamp.
 *
 * @param figure the figure (screen scale of path distances)
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @param h the current stamp
 * @return the new stamp
 */
uint64_t _scene_path_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    (void)lowering;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    h = _scaled_build_hash(h, &path->line.subpaths_version, sizeof(path->line.subpaths_version));
    h = _scaled_build_hash(h, &path->subpath_count, sizeof(path->subpath_count));
    if (path->subpath_lengths != NULL)
        h = _scaled_build_hash(h, path->subpath_lengths, path->subpath_count * sizeof(uint32_t));
    h = _scaled_build_hash(h, &path->gap_start_px, sizeof(float));
    h = _scaled_build_hash(h, &path->gap_end_px, sizeof(float));
    float screen = _scene_screen_scale(figure);
    h = _scaled_build_hash(h, &screen, sizeof(screen));
    // Projected DATA-interpolated variants keep their zoom bucket in the signature; the budget
    // decides whether they are drawn.
    const uint64_t budget = _coord_tessellation_budget();
    h = _scaled_build_hash(h, &budget, sizeof(budget));
    const uint64_t max_buffer = figure != NULL ? figure->emit_max_buffer_size : 0;
    return _scaled_build_hash(h, &max_buffer, sizeof(max_buffer));
}


static bool _path_scaled_thin_index(
    DvzVisual* visual, DvzScaledBuild* build, const float* scaled, uint64_t count,
    const uint32_t* subpath_lengths);


/**
 * Record the diagnostics of a tessellated build; warn when it is above the budget.
 *
 * @param visual the path visual
 * @param build the build handle
 * @param tess the tessellation
 * @param view the stroke view of the tessellation, or NULL for a thin path
 * @param source_rows authored rows
 * @return whether the tessellation is drawable
 */
static bool _path_scaled_tess_report(
    const DvzVisual* visual, DvzScaledBuild* build, const DvzPathStrokeTess* tess,
    const DvzPathStrokeView* view, uint64_t source_rows)
{
    const DvzCoordChain* chain = _scaled_build_chain(build);
    DvzCoordTessReport report = {
        .tessellated = true,
        .bucket = chain->bucket,
        .source_rows = source_rows,
        .rows = tess->poly.count,
        .budget_exceeded = tess->poly.budget_exceeded,
        .depth_limited = tess->poly.depth_limited,
        .worst_error_px = tess->poly.worst_error_px,
    };
    // XA1: the budget bounds the derived stroke vertices, and the derived upload bytes must fit
    // the largest buffer of the capability snapshot; above either, only this attachment is not
    // drawn.
    uint64_t vertices = 0, indices = 0, bytes = 0;
    if (!report.budget_exceeded && tess->poly.count > 0)
    {
        bool overflow = false;
        if (view != NULL)
            overflow = !_path_stroke_view_counts(view, &vertices, &indices) ||
                       !_path_stroke_derived_bytes(vertices, indices, &bytes);
        else
        {
            // Thin paths (no stroke view) draw one vertex per row: position and color.
            vertices = tess->poly.count;
            overflow = _dvz_mul_u64_overflows(
                vertices, 3 * sizeof(float) + sizeof(DvzColor), &bytes);
        }
        report.budget_exceeded =
            overflow ||
            vertices > _coord_tessellation_budget() ||
            (chain->max_buffer_size > 0 && bytes > chain->max_buffer_size);
    }
    if (report.budget_exceeded)
    {
        report.rows = 0;
        _scaled_build_set_tess(build, &report);
        log_warn(
            "coord.tessellation.budget_exceeded: path visual %" PRIu64 " needs more than %" PRIu64
            " derived vertices or %" PRIu64 " upload bytes at this zoom; it is not drawn on that "
            "projected panel",
            visual->id, _coord_tessellation_budget(), chain->max_buffer_size);
        _scaled_build_unusable(build);
        return false;
    }
    report.vertices = vertices;
    report.bytes = bytes;
    if (report.depth_limited && _scaled_build_warn_once(build))
        log_warn(
            "coord.tessellation.depth_limited: path visual %" PRIu64 " keeps edges up to %.3g px "
            "from the projected curve at this zoom (subdivision depth limit)",
            visual->id, report.worst_error_px);
    _scaled_build_set_tess(build, &report);
    if (tess->poly.count == 0)
    {
        _scaled_build_unusable(build);
        return false;
    }
    return true;
}


static bool _path_scaled_stroke_tess(
    DvzVisual* visual, DvzScaledBuild* build, DvzPathGpuCache* cache, uint64_t source_rows)
{
    DvzPathStrokeTess tess = {0};
    DvzPathStrokeView view = {0};
    if (!_path_stroke_view_tessellate(visual, _scaled_build_chain(build), &tess, &view))
        return false;
    bool ok = true;
    if (_path_scaled_tess_report(visual, build, &tess, &view, source_rows))
        ok = _path_stroke_cache_build_view(visual, cache, &view);
    _path_stroke_tess_free(&tess);
    return ok;
}


static bool _path_scaled_stroke(DvzVisual* visual, DvzScaledBuild* build)
{
    const float* position = NULL;
    uint64_t count = 0;
    if (!_path_line_position(visual, &position, &count) || !_path_stroke_source_usable(visual))
    {
        _scaled_build_unusable(build);
        return true;
    }
    void** slot = _scaled_build_family_data(build);
    if (*slot == NULL)
    {
        *slot = dvz_calloc(1, sizeof(DvzPathGpuCache));
        if (*slot == NULL)
            return false;
    }
    DvzPathGpuCache* cache = (DvzPathGpuCache*)*slot;

    bool ok = false;
    if (_scaled_build_chain(build)->tessellate)
    {
        ok = _path_scaled_stroke_tess(visual, build, cache, count);
        if (ok && _scaled_build_is_unusable(build))
            return true;
    }
    else
    {
        float* scaled = (float*)dvz_calloc(count * 3, sizeof(float));
        if (scaled == NULL)
            return false;
        _scaled_build_apply_chain(visual, _scaled_build_chain(build), position, scaled, count, 3);
        ok = _path_stroke_cache_build(visual, cache, scaled);
        dvz_free(scaled);
    }
    if (!ok)
    {
        // Unusable attributes set invalid_skip; an allocation failure leaves the cache dirty.
        if (cache->invalid_skip)
            _scaled_build_unusable(build);
        return cache->invalid_skip;
    }

    // The bundle payloads borrow the family cache, which lives as long as the variant.
    uint32_t payload_count = 0;
    DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
    if (!_path_stroke_bundle_payloads(cache, payloads, &payload_count))
        return false;
    for (uint32_t i = 0; i < payload_count; i++)
    {
        DvzVisualUploadPayload* out = _scaled_build_add(
            build, payloads[i].name, NULL, payloads[i].data, payloads[i].item_size,
            payloads[i].item_count);
        if (out == NULL)
            return false;
        *out = payloads[i];
    }
    _scaled_build_set_vertex_count(build, cache->vertex_count);
    _scaled_build_set_index_count(build, cache->index_count);
    return true;
}


/**
 * Build the tessellated rows of a thin path: owned positions and interpolated colors.
 *
 * @param visual the thin path visual
 * @param build the build handle
 * @param source_rows authored rows
 * @param out_count output row count, 0 when not drawn
 * @param out_lengths output tessellated subpath lengths (owned by the caller)
 * @return the owned positions, or NULL (not drawn when `*out_count` is 0 and no failure)
 */
static float* _path_scaled_thin_tess(
    DvzVisual* visual, DvzScaledBuild* build, uint64_t source_rows, uint64_t* out_count,
    uint32_t** out_lengths, bool* out_failed)
{
    *out_count = 0;
    *out_lengths = NULL;
    *out_failed = false;
    DvzPathStrokeTess tess = {0};
    DvzPathStrokeView view = {0};
    if (!_path_stroke_view_tessellate(visual, _scaled_build_chain(build), &tess, &view))
    {
        *out_failed = true;
        return NULL;
    }
    float* position = NULL;
    if (_path_scaled_tess_report(visual, build, &tess, NULL, source_rows) &&
        tess.poly.count <= UINT32_MAX)
    {
        if (tess.color != NULL &&
            _scaled_build_add(
                build, "color", tess.color, NULL, sizeof(DvzColor), tess.poly.count) == NULL)
        {
            tess.color = NULL;
            *out_failed = true;
        }
        else
        {
            // Ownership moves to the build (color) and the caller (positions, lengths).
            tess.color = NULL;
            position = tess.poly.position;
            *out_count = tess.poly.count;
            *out_lengths = tess.poly.subpath_lengths;
            tess.poly.position = NULL;
            tess.poly.subpath_lengths = NULL;
        }
    }
    else if (tess.poly.count > UINT32_MAX)
    {
        _scaled_build_unusable(build);
    }
    _path_stroke_tess_free(&tess);
    return position;
}


static bool _path_scaled_thin(DvzVisual* visual, DvzScaledBuild* build)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const float* position = NULL;
    uint64_t count = 0;
    if (!_path_line_position(visual, &position, &count) || count == 0 || count > UINT32_MAX)
    {
        _scaled_build_unusable(build);
        return true;
    }
    const uint32_t* subpath_lengths = path->subpath_lengths;
    uint32_t* tess_lengths = NULL;
    float* scaled = NULL;
    if (_scaled_build_chain(build)->tessellate)
    {
        bool failed = false;
        uint64_t rows = 0;
        scaled = _path_scaled_thin_tess(visual, build, count, &rows, &tess_lengths, &failed);
        if (failed)
            return false;
        if (scaled == NULL)
            return true;
        count = rows;
        subpath_lengths = tess_lengths;
    }
    else
    {
        scaled = (float*)dvz_calloc(count * 3, sizeof(float));
        if (scaled == NULL)
            return false;
        _scaled_build_apply_chain(visual, _scaled_build_chain(build), position, scaled, count, 3);
    }
    if (_scaled_build_add(build, "position", scaled, NULL, 3 * sizeof(float), count) == NULL)
    {
        dvz_free(tess_lengths);
        return false;
    }
    bool ok = _path_scaled_thin_index(visual, build, scaled, count, subpath_lengths);
    dvz_free(tess_lengths);
    return ok;
}


static bool _path_scaled_thin_index(
    DvzVisual* visual, DvzScaledBuild* build, const float* scaled, uint64_t count,
    const uint32_t* subpath_lengths)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    DvzPathFiniteScan scan = {0};
    if (!_path_finite_scan(scaled, count, subpath_lengths, path->subpath_count, NULL, NULL, &scan))
    {
        _scaled_build_unusable(build);
        return true;
    }
    uint64_t pairs = scan.finite_segment_count > 0 ? scan.finite_segment_count : 1;
    if (2 * pairs > UINT32_MAX)
        return false;
    uint32_t* indices = (uint32_t*)dvz_calloc(2 * pairs, sizeof(uint32_t));
    if (indices == NULL)
        return false;
    if (scan.finite_segment_count > 0)
    {
        DvzPathFiniteScan filled = {0};
        if (!_path_finite_scan(
                scaled, count, subpath_lengths, path->subpath_count, indices, NULL, &filled))
        {
            dvz_free(indices);
            return false;
        }
    }
    else
    {
        // Same inert pair as the source thin index: no finite edge rasterizes nothing.
        uint64_t row = scan.first_finite_row != UINT64_MAX ? scan.first_finite_row : 0;
        indices[0] = (uint32_t)row;
        indices[1] = (uint32_t)row;
    }
    DvzVisualUploadPayload* index =
        _scaled_build_add(build, "index", indices, NULL, sizeof(uint32_t), 2 * pairs);
    if (index == NULL)
        return false;
    index->index = true;
    _scaled_build_set_index_count(build, 2 * pairs);
    if (visual->ops != NULL && visual->ops->upload_position_topology)
        _scaled_build_set_topology(build, _scene_visual_lowering_position_topology(visual));
    return true;
}


/**
 * Build the scaled payloads of a path for its current lowering.
 *
 * @param visual the path visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_path_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    ANN(visual);
    ANN(lowering);
    if (lowering->path_thin_cache != NULL)
        return _path_scaled_thin(visual, build);
    return _path_scaled_stroke(visual, build);
}


/**
 * Release the stroke bundle a scaled path variant owns.
 *
 * @param family_data the DvzPathGpuCache slot, or NULL
 */
void _scene_path_scaled_free(void* family_data)
{
    if (family_data == NULL)
        return;
    _path_stroke_gpu_cache_free((DvzPathGpuCache*)family_data);
    dvz_free(family_data);
}
