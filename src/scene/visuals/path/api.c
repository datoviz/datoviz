/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path visual API                                                                              */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "stroke/internal.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Create a path visual.
 *
 * Path visuals use primitive line-strip rendering unless a per-point `line_width` attribute is
 * present, in which case scene emission lowers them to path-native screen-space strokes.
 *
 * @param scene the scene
 * @param flags variant flags
 * @return the visual, or NULL on allocation failure
 */
DvzVisual* dvz_path(DvzScene* scene, uint32_t flags)
{
    ANN(scene);
    DvzVisual* visual = _scene_alloc_visual(scene, DVZ_VISUAL_TYPE_PATH, flags);
    if (visual == NULL)
        return NULL;
    _visual_family_state(visual)->topology = DVZ_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    _visual_family_state(visual)->material_params_dirty = true;
    return visual;
}



/**
 * Configure path endpoint caps.
 *
 * @param visual the path visual
 * @param start_cap cap applied to each open subpath start
 * @param end_cap cap applied to each open subpath end
 * @return 0 on success, -1 on validation error
 */
DvzResult dvz_path_set_caps(DvzVisual* visual, DvzSegmentCap start_cap, DvzSegmentCap end_cap)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_caps requires a path visual");
        return -1;
    }
    if (!_stroke_cap_valid(start_cap) || !_stroke_cap_valid(end_cap))
    {
        log_error("invalid path cap");
        return -1;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path caps"))
        return -1;

    if (_visual_family_state(visual)->path.cap_start == start_cap && _visual_family_state(visual)->path.cap_end == end_cap)
        return 0;
    _visual_family_state(visual)->path.cap_start = start_cap;
    _visual_family_state(visual)->path.cap_end = end_cap;
    _path_sync_params(visual);
    _visual_bump_version(&visual->material.version);
    _visual_family_state(visual)->material_params_dirty = true;
    _scene_notify_visual_changed(visual);
    return 0;
}



/**
 * Configure path joins and miter limit.
 *
 * @param visual the path visual
 * @param join the path join style
 * @param miter_limit positive finite miter limit
 * @return 0 on success, -1 on validation error
 */
DvzResult dvz_path_set_join(DvzVisual* visual, DvzPathJoin join, float miter_limit)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_join requires a path visual");
        return -1;
    }
    if (!_stroke_join_valid(join))
    {
        log_error("invalid path join");
        return -1;
    }
    if (!isfinite(miter_limit) || miter_limit <= 0.0f)
    {
        log_error("path miter_limit must be positive and finite");
        return -1;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path join"))
        return -1;

    if (_visual_family_state(visual)->path.join == join && _visual_family_state(visual)->path.miter_limit == miter_limit)
        return 0;
    _visual_family_state(visual)->path.join = join;
    _visual_family_state(visual)->path.miter_limit = miter_limit;
    _path_sync_params(visual);
    _visual_bump_version(&visual->material.version);
    _visual_family_state(visual)->material_params_dirty = true;
    _scene_notify_visual_changed(visual);
    return 0;
}



/**
 * Set explicit subpath lengths for a path visual.
 *
 * @param visual the path visual
 * @param subpath_count number of subpaths
 * @param lengths point count for each subpath
 * @return 0 on success, -1 on error
 */
DvzResult dvz_path_set_subpaths(DvzVisual* visual, uint32_t subpath_count, const uint32_t* lengths)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_subpaths requires a path visual");
        return -1;
    }
    DvzResult result = _stroke_set_path_subpaths(
        visual, subpath_count, lengths, "path", &_visual_family_state(visual)->path.subpath_lengths,
        &_visual_family_state(visual)->path.subpath_count, &_visual_family_state(visual)->path.gpu);
    if (result == DVZ_OK)
    {
        // Thin indices and line-mode counts are keyed by this version.
        _visual_family_state(visual)->path.line.subpaths_version++;
        _visual_family_state(visual)->path.line.thin.dirty = true;
        _path_envelope_subpaths_changed(visual);
    }
    return result;
}



/**
 * Configure disk exclusion at every open subpath's authored endpoints.
 *
 * @param visual path visual
 * @param start_px nonnegative finite start radius in logical pixels
 * @param end_px nonnegative finite end radius in logical pixels
 * @return DVZ_OK on success, or an error on invalid input or forbidden mutation
 */
DvzResult dvz_path_set_endpoint_gaps(DvzVisual* visual, float start_px, float end_px)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH || !isfinite(start_px) ||
        !isfinite(end_px) || start_px < 0 || end_px < 0)
    {
        log_error("path endpoint gaps require a path and finite nonnegative radii");
        return -1;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path endpoint gaps"))
        return -1;
    DvzPathState* state = &_visual_family_state(visual)->path;
    if (state->gap_start_px == start_px && state->gap_end_px == end_px)
        return DVZ_OK;
    state->gap_start_px = start_px;
    state->gap_end_px = end_px;
    state->gpu.dirty = true;
    // An ENVELOPE path that draws no stroke bundle ignores the dirty cache: request the
    // emission that re-resolves its representation.
    _path_envelope_source_changed(visual);
    _scene_notify_visual_changed(visual);
    return DVZ_OK;
}



/**
 * Return whether a visual is a dashed path.
 *
 * Family-agnostic planners use this instead of testing the visual type.
 *
 * @param visual the visual
 * @return whether it is a path with a non-solid dash
 */
bool _path_visual_is_dashed(const DvzVisual* visual)
{
    return visual != NULL && visual->type == DVZ_VISUAL_TYPE_PATH &&
           _visual_family_state(visual)->path.dash.count > 0;
}



/**
 * Dash a stroked path in screen space on the GPU.
 *
 * @param visual the path visual
 * @param dash the dash pattern, or NULL or a zero count for a solid stroke
 * @return DVZ_OK on success, or an error; the previous dash is kept on error
 */
DvzResult dvz_path_set_dash(DvzVisual* visual, const DvzStrokeDash* dash)
{
    if (visual && visual->type == DVZ_VISUAL_TYPE_PATH &&
        _visual_family_state(visual)->path.rectangle_paint)
        return DVZ_ERROR;
    if (visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        log_error("dvz_path_set_dash requires a path visual");
        return DVZ_ERROR;
    }
    DvzStrokeDashResolved resolved;
    if (!_stroke_dash_resolve(dash, "dvz_path_set_dash", &resolved))
        return DVZ_ERROR;
    DvzPathState* path = &_visual_family_state(visual)->path;
    if (resolved.count > 0 &&
        (path->line.mode == DVZ_PATH_LINE_THIN || path->line.mode == DVZ_PATH_LINE_ENVELOPE))
    {
        log_error(
            "dvz_path_set_dash refused: line mode %s cannot draw dashes; use STROKED or AUTO",
            _path_line_mode_name(path->line.mode));
        return DVZ_ERROR;
    }
    if (!_scene_visual_mutation_allowed(visual->scene, "update path dash"))
        return DVZ_ERROR;
    if (_stroke_dash_equal(&path->dash, &resolved))
        return DVZ_OK;
    const bool representation = (path->dash.count > 0) != (resolved.count > 0);
    path->dash = resolved;
    _path_sync_params(visual);
    _visual_bump_version(&visual->material.version);
    _visual_family_state(visual)->material_params_dirty = true;
    if (representation)
    {
        // Solid and dashed draws use different pipelines and per-view arc resources; AUTO
        // re-resolves its representation.
        path->gpu.dirty = true;
        _path_envelope_source_changed(visual);
    }
    _scene_notify_visual_changed(visual);
    return DVZ_OK;
}
