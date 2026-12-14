/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Mesh visual pipeline descriptors                                                             */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "mesh/internal.h"

#include <vulkan/vulkan_core.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_visual_pipeline_internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Apply textured mesh vertex layout metadata.
 *
 * @param caps resolved pass capabilities for the visual
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param visual the visual descriptor
 * @param out the output pipeline descriptor
 */
static void _mesh_textured_pipeline_desc(
    const DvzSceneVisualPassCaps* caps, bool pass_needs_depth, bool wboit_accumulation,
    DvzAlphaMode alpha_mode, const DvzSceneVisualDesc* visual, DvzSceneVisualPipelineDesc* out)
{
    ANN(caps);
    ANN(visual);
    ANN(out);

    out->vertex_buffer_count = 4;
    out->binding_count = 4;
    out->attr_count = 4;
    _scene_visual_pipeline_attr(out, 0, 0, 0, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 1, 1, 1, DVZ_FORMAT_R8G8B8A8_UNORM, 4 * sizeof(uint8_t));
    _scene_visual_pipeline_attr(out, 2, 2, 2, DVZ_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float));
    _scene_visual_pipeline_attr(out, 3, 3, 3, DVZ_FORMAT_R32G32_SFLOAT, 2 * sizeof(float));
    out->needs_common_layout = caps->uses_common_set;
    out->needs_image_layout = caps->uses_image_set;
    out->needs_material_layout = caps->needs_material_layout;
    out->uses_textured_mesh_layout = caps->uses_image_set;
    _scene_visual_pipeline_apply_standard_depth_state(
        caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual->depth_compare_op, out);
}



/**
 * Apply untextured mesh vertex layout metadata.
 *
 * @param caps resolved pass capabilities for the visual
 * @param picking whether the render pass is a picking pass
 * @param pass_needs_depth whether the containing render pass has a depth attachment
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param alpha_mode visual alpha mode
 * @param visual the visual descriptor
 * @param out the output pipeline descriptor
 */
static void _mesh_primitive_pipeline_desc(
    const DvzSceneVisualPassCaps* caps, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, const DvzSceneVisualDesc* visual,
    DvzSceneVisualPipelineDesc* out)
{
    ANN(caps);
    ANN(visual);
    ANN(out);

    out->vertex_buffer_count = (visual->has_normal ? 3u : 2u) +
                               (visual->has_instance_transform ? 1u : 0u) +
                               (visual->has_item_state ? 1u : 0u);
    out->binding_count = out->vertex_buffer_count;
    out->attr_count = (visual->has_normal ? 3u : 2u) +
                      (visual->has_instance_transform ? 4u : 0u) +
                      (visual->has_item_state ? 1u : 0u);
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
    if (visual->has_item_state)
    {
        uint32_t attr = (visual->has_normal ? 3u : 2u) +
                        (visual->has_instance_transform ? 4u : 0u);
        uint32_t binding = (visual->has_normal ? 3u : 2u) +
                           (visual->has_instance_transform ? 1u : 0u);
        _scene_visual_pipeline_attr(out, attr, binding, 7, DVZ_FORMAT_R32_UINT, sizeof(uint32_t));
        out->step_modes[binding] = visual->has_indexed_item_state
                                       ? DVZ_DRP2_VERTEX_STEP_MODE_VERTEX
                                       : DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE;
    }

    if (visual->has_surface_quad)
    {
        out->binding_count++;
        out->vertex_buffer_count++;
        for (uint32_t i = 0; i < 5; i++)
        {
            uint32_t attr = out->attr_count++;
            _scene_visual_pipeline_attr(
                out, attr, 2, 2 + i,
                i < 4 ? DVZ_FORMAT_R32G32B32A32_SFLOAT : DVZ_FORMAT_R8G8B8A8_UNORM,
                sizeof(DvzSurfaceQuadVertex));
            out->offsets[attr] = i * 4 * sizeof(float);
        }
    }

    if (visual->has_fragment_clip)
    {
        _scene_visual_pipeline_attr(
            out, out->attr_count++, out->binding_count++, 8, DVZ_FORMAT_R32G32_SFLOAT,
            sizeof(vec2));
        out->vertex_buffer_count++;
    }

    out->needs_common_layout = caps->uses_common_set;
    out->needs_material_layout = caps->needs_material_layout && !picking;
    out->needs_item_state_style_layout = visual->has_item_state && !picking;
    out->needs_indexed_item_state_layout = visual->has_indexed_item_state && !picking;
    _scene_visual_pipeline_apply_standard_depth_state(
        caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual->depth_compare_op, out);
}



/**
 * Resolve mesh visual pipeline metadata.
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
bool _scene_mesh_visual_pipeline_desc(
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

    if (_scene_visual_desc_is_textured_mesh(visual->kind))
    {
        _mesh_textured_pipeline_desc(
            &caps, pass_needs_depth, wboit_accumulation, alpha_mode, visual, out);
        return true;
    }
    if (_scene_visual_desc_is_primitive(visual->kind))
    {
        _mesh_primitive_pipeline_desc(
            &caps, picking, pass_needs_depth, wboit_accumulation, alpha_mode, visual, out);
        return true;
    }
    return false;
}
