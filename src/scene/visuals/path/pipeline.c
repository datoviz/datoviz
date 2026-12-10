/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path visual pipeline descriptors                                                             */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/internal.h"

#include <vulkan/vulkan_core.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_visual_pipeline_internal.h"
#include "datoviz/drp2/enums.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Resolve path-stroke pipeline metadata.
 *
 * @param visual the visual descriptor
 * @param caps resolved pass capabilities for the visual
 * @param picking whether the render pass is a picking pass
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param out the output pipeline descriptor
 */
static void _path_stroke_pipeline_desc(
    const DvzSceneVisualDesc* visual, const DvzSceneVisualPassCaps* caps, bool picking,
    bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzSceneVisualPipelineDesc* out)
{
    ANN(visual);
    ANN(caps);
    ANN(out);

    out->vertex_buffer_count = 8;
    out->binding_count = 8;
    out->attr_count = 11;
    _scene_visual_pipeline_attr(out, 0, 0, 0, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 1, 1, 1, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 2, 2, 2, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 3, 3, 3, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 4, 4, 4, DVZ_FORMAT_R8G8B8A8_UNORM, 4 * sizeof(uint8_t));
    // Binding 5 packs the segment's own widths (location 5) and its neighbours' widths at the
    // joints (locations 5 and 10): see DVZ_PATH_VERTEX_WIDTH_FLOATS.
    _scene_visual_pipeline_attr(
        out, 5, 5, 5, DVZ_FORMAT_R32G32B32A32_SFLOAT,
        DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
    _scene_visual_pipeline_attr(out, 6, 6, 6, DVZ_FORMAT_R32_UINT, sizeof(uint32_t));
    _scene_visual_pipeline_attr(out, 7, 7, 7, DVZ_FORMAT_R32_SFLOAT, 9 * sizeof(float));
    _scene_visual_pipeline_attr(out, 8, 7, 8, DVZ_FORMAT_R32G32B32A32_SFLOAT, 9 * sizeof(float));
    _scene_visual_pipeline_attr(out, 9, 7, 9, DVZ_FORMAT_R32G32B32A32_SFLOAT, 9 * sizeof(float));
    _scene_visual_pipeline_attr(
        out, 10, 5, 10, DVZ_FORMAT_R32G32_SFLOAT, DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
    out->offsets[8] = sizeof(float);
    out->offsets[9] = 5 * sizeof(float);
    out->offsets[10] = 4 * sizeof(float);
    if (visual->path_dash)
    {
        // Dashed draws bind the dash resolve output at binding 6: per vertex, the path flags
        // (location 6) then the arc bits at the segment start (location 11, dash shaders only).
        _scene_visual_pipeline_attr(out, 6, 6, 6, DVZ_FORMAT_R32_UINT, 2 * sizeof(uint32_t));
        if (!picking)
        {
            out->attr_count = 12;
            _scene_visual_pipeline_attr(
                out, 11, 6, 11, DVZ_FORMAT_R32_SFLOAT, 2 * sizeof(uint32_t));
            out->offsets[11] = sizeof(uint32_t);
        }
    }
    out->needs_common_layout = caps->uses_common_set;
    out->needs_material_layout = caps->needs_material_layout;
    _scene_visual_pipeline_apply_standard_depth_state(
        caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual->depth_compare_op, out);
}



/**
 * Resolve the path envelope pipeline: instance-rate segment endpoints, per-vertex style.
 *
 * Binding 0 is the 32-byte instance row (p0 at 0, a at 12, p1 at 16, b at 28); binding 1 holds
 * six identical (RGBA8, physical width) rows, one per quad corner.
 *
 * @param visual the visual descriptor
 * @param caps resolved pass capabilities for the visual
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param out the output pipeline descriptor
 */
static void _path_envelope_pipeline_desc(
    const DvzSceneVisualDesc* visual, const DvzSceneVisualPassCaps* caps, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzSceneVisualPipelineDesc* out)
{
    ANN(visual);
    ANN(caps);
    ANN(out);
    out->vertex_buffer_count = 2;
    out->binding_count = 2;
    out->attr_count = 6;
    _scene_visual_pipeline_attr(out, 0, 0, 0, DVZ_FORMAT_R32G32B32_SFLOAT, 32);
    _scene_visual_pipeline_attr(out, 1, 0, 1, DVZ_FORMAT_R32_UINT, 32);
    _scene_visual_pipeline_attr(out, 2, 0, 2, DVZ_FORMAT_R32G32B32_SFLOAT, 32);
    _scene_visual_pipeline_attr(out, 3, 0, 3, DVZ_FORMAT_R32_UINT, 32);
    _scene_visual_pipeline_attr(out, 4, 1, 4, DVZ_FORMAT_R8G8B8A8_UNORM, 8);
    _scene_visual_pipeline_attr(out, 5, 1, 5, DVZ_FORMAT_R32_SFLOAT, 8);
    out->offsets[1] = 12;
    out->offsets[2] = 16;
    out->offsets[3] = 28;
    out->offsets[5] = 4;
    out->step_modes[0] = DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE;
    out->needs_common_layout = caps->uses_common_set;
    out->needs_material_layout = caps->needs_material_layout;
    _scene_visual_pipeline_apply_standard_depth_state(
        caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual->depth_compare_op, out);
}



/**
 * Resolve indexed path pipeline metadata.
 *
 * @param visual the visual descriptor
 * @param caps resolved pass capabilities for the visual
 * @param picking whether the render pass is a picking pass
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param out the output pipeline descriptor
 */
static void _path_primitive_pipeline_desc(
    const DvzSceneVisualDesc* visual, const DvzSceneVisualPassCaps* caps, bool picking,
    bool pass_needs_depth, bool wboit_accumulation, DvzAlphaMode alpha_mode,
    DvzSceneVisualPipelineDesc* out)
{
    ANN(visual);
    ANN(caps);
    ANN(out);

    out->vertex_buffer_count =
        (visual->has_normal ? 3u : 2u) + (visual->has_instance_transform ? 1u : 0u);
    out->binding_count = out->vertex_buffer_count;
    out->attr_count = (visual->has_normal ? 3u : 2u) +
                      (visual->has_instance_transform ? 4u : 0u);
    _scene_visual_pipeline_attr(out, 0, 0, 0, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 1, 1, 1, DVZ_FORMAT_R8G8B8A8_UNORM, 4 * sizeof(uint8_t));
    if (visual->has_normal)
    {
        _scene_visual_pipeline_attr(
            out, 2, 2, 2, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    }
    if (visual->has_instance_transform)
    {
        uint32_t transform_binding = visual->has_normal ? 3 : 2;
        _scene_visual_pipeline_instance_transform(out, transform_binding, transform_binding);
    }
    out->needs_common_layout = caps->uses_common_set;
    out->needs_material_layout = caps->needs_material_layout && !picking;
    _scene_visual_pipeline_apply_standard_depth_state(
        caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual->depth_compare_op, out);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve path visual pipeline metadata.
 *
 * @param visual the visual descriptor
 * @param picking whether the render pass is a picking pass
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param controller_mode controller attachment mode for the visual
 * @param out the output pipeline descriptor
 * @return whether a pipeline descriptor was resolved
 */
bool _scene_path_visual_pipeline_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneShaderFormat shader_format, DvzSceneVisualPipelineDesc* out)
{
    ANN(visual);
    ANN(out);
    dvz_memset(out, sizeof(DvzSceneVisualPipelineDesc), 0, sizeof(DvzSceneVisualPipelineDesc));

    DvzSceneVisualPassCaps caps = {0};
    if (!_scene_visual_pass_caps_from_desc(visual, alpha_mode, controller_mode, &caps))
        return false;

    out->topology = visual->topology;
    out->has_depth_state = pass_needs_depth;
    out->needs_scene_occlusion_layout = visual->scene_occluded;
    if (pass_needs_depth)
    {
        out->depth_write_enabled = false;
        out->depth_compare_op = DVZ_COMPARE_OP_ALWAYS;
    }

    if (_scene_visual_desc_is_path(visual->kind) && visual->path_envelope)
    {
        _path_envelope_pipeline_desc(
            visual, &caps, pass_needs_depth, wboit_accumulation, alpha_mode, out);
        return true;
    }
    if (_scene_visual_desc_is_path(visual->kind))
    {
        _path_stroke_pipeline_desc(
            visual, &caps, picking, pass_needs_depth, wboit_accumulation, alpha_mode, out);
        return true;
    }
    if (_scene_visual_desc_is_primitive(visual->kind))
    {
        _path_primitive_pipeline_desc(
            visual, &caps, picking, pass_needs_depth, wboit_accumulation, alpha_mode, out);
        return true;
    }
    return false;
}
