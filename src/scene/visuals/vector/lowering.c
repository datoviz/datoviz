/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Vector visual lowering                                                                       */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "vector/internal.h"

#include "_alloc.h"
#include "_assertions.h"
#include "_visual_pipeline_internal.h"
#include "registry/registry.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/derived_upload.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether a vector visual lowers through path-stroke geometry.
 *
 * @param visual the retained visual
 * @return whether the vector has path-style point data
 */
static bool _vector_uses_path_stroke(const DvzVisual* visual)
{
    ANN(visual);
    return visual->type == DVZ_VISUAL_TYPE_VECTOR &&
           !_scene_visual_has_dense_attr(visual, "vector") &&
           _scene_visual_has_dense_attr(visual, "position") &&
           _scene_visual_has_dense_attr(visual, "color") &&
           _scene_visual_has_dense_attr(visual, "line_width");
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Report pending uploads only for the vector representation that will be drawn.
 *
 * The inactive representation's cache is ignored. The drawn one is pending while its CPU cache
 * is dirty: one emission settles it, even for an unusable source. While the current source is
 * usable, it is also pending while its bundle is uncommitted, the other representation owns the
 * shared resources, or the vector's material params are not uploaded. Those states wait for a
 * usable source, checked fresh rather than from the last decision, and the source edit that makes
 * it usable requests the frame by itself.
 *
 * @param visual retained vector visual
 * @return whether its active derived geometry or material needs emission
 */
bool _scene_vector_visual_derived_upload_pending(const DvzVisual* visual)
{
    ANN(visual);
    const DvzVectorState* vector = &_visual_family_state(visual)->vector;
    bool curved = _vector_uses_path_stroke(visual);
    if (curved ? vector->path_gpu.dirty : vector->stroke_gpu.dirty)
        return true;
    if (!_scene_visual_source_usable(visual))
        return false;
    // A representation whose resources the other one overwrote must upload again, even when
    // no attribute is dirty.
    uint64_t resident = curved ? vector->path_gpu.resident_generation
                               : vector->stroke_gpu.resident_generation;
    bool uncommitted =
        curved ? _path_stroke_upload_uncommitted(visual) : _stroke_quad_upload_uncommitted(visual);
    return uncommitted || resident != vector->resource_generation ||
           _visual_family_state(visual)->material_params_dirty;
}



/**
 * Resolve vector visual lowering facts.
 *
 * @param visual the retained visual
 * @param out output lowering facts
 * @return whether lowering facts were resolved
 */
bool _scene_vector_visual_lowering(const DvzVisual* visual, DvzVisualLowering* out)
{
    ANN(visual);
    ANN(out);

    dvz_memset(out, sizeof(DvzVisualLowering), 0, sizeof(DvzVisualLowering));
    out->draw_position_attr = "position";
    out->renderable_kind = _vector_uses_path_stroke(visual) ? DVZ_RENDERABLE_PATH_STROKE
                                                            : DVZ_RENDERABLE_STROKE_QUAD;
    out->desc_kind = out->renderable_kind == DVZ_RENDERABLE_PATH_STROKE
                         ? _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PATH)
                         : _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_SEGMENT);
    out->needs_material_params = true;
    out->needs_vector_params_sync = true;
    out->stroke_quad_cache = &_visual_family_state(visual)->vector.stroke_gpu;
    out->path_stroke_cache = &_visual_family_state(visual)->vector.path_gpu;
    return true;
}



/**
 * Return whether the retained source of a vector visual can be lowered to its active stroke.
 *
 * Straight vectors check the pulled stroke quads, curved vectors the stroked path.
 *
 * @param visual the vector visual
 * @param lowering the resolved lowering facts
 * @return whether the current source is usable
 */
bool _scene_vector_visual_source_usable(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    ANN(visual);
    ANN(lowering);
    if (lowering->renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
        lowering->stroke_quad_cache != NULL)
        return _stroke_quad_source_usable(visual, true);
    if (lowering->renderable_kind == DVZ_RENDERABLE_PATH_STROKE &&
        lowering->path_stroke_cache != NULL)
        return _path_stroke_source_usable(visual);
    return true;
}



/**
 * Resolve vector visual bind-group role metadata.
 *
 * @param visual the visual descriptor
 * @param controller_mode the visual's panel controller attachment mode
 * @param out the output bind descriptor
 * @return whether a bind descriptor was resolved
 */
bool _scene_vector_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out)
{
    ANN(visual);
    ANN(out);
    dvz_memset(out, sizeof(DvzSceneVisualBindDesc), 0, sizeof(DvzSceneVisualBindDesc));
    out->uses_scene_occlusion_set2 = visual->scene_occluded;
    out->scene_occlusion = visual->scene_occlusion;
    out->controller_mode = controller_mode;

    DvzSceneVisualPassCaps caps = {0};
    if (!_scene_visual_pass_caps_from_desc(visual, DVZ_ALPHA_OPAQUE, controller_mode, &caps))
        return false;
    out->uses_common_set0 = caps.uses_common_set;
    out->uses_fixed_common = caps.fixed_controller;
    out->uses_material_set1 = caps.uses_material_set;
    out->material_buffer_id = visual->material_buffer_id;
    return true;
}
