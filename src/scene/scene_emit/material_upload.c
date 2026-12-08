/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene visual material upload emission                                                        */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "_scene_resource_key.h"
#include "core/panel_layout_internal.h"
#include "scene_emit/internal.h"
#include "scene_emit/visual_lowering.h"
#include "_visual_internal.h"
#include "datoviz/drp2/runtime.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Emit material parameter uploads for one visual.
 *
 * @param plan the destination frame plan
 * @param visual the visual
 * @param visual_index the scene visual index
 * @return whether no upload was due or it was appended; false fails the emission
 */
bool _scene_emit_visual_material_upload(
    const DvzFigure* figure, DvzFramePlan* plan, DvzVisual* visual, uint32_t visual_index)
{
    ANN(figure);
    ANN(plan);
    ANN(visual);
    if (!_visual_family_state(visual)->material_params_dirty)
        return true;
    if (_scene_emit_payload_fault(figure, "material_params"))
        return false;

    char material_resource_id[128];
    if (!_scene_visual_attr_resource_key(
            figure, visual, visual_index, "material_params", material_resource_id,
            sizeof(material_resource_id)))
    {
        return false;
    }
    DvzSceneMaterialParams* params =
        (DvzSceneMaterialParams*)dvz_malloc(sizeof(DvzSceneMaterialParams));
    if (params == NULL)
        return false;
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
    {
        dvz_free(params);
        return false;
    }
    DvzSceneMaterialParams authored = {0};
    _material_params_upload_payload(visual, &authored);
    if (!_scene_payload_lower_fields(
            figure, &authored, sizeof(DvzSceneMaterialParams), lowering.material_param_fields,
            lowering.material_param_field_count, params))
    {
        dvz_free(params);
        return false;
    }
    if (!dvz_frame_plan_upload_bytes(
            plan, material_resource_id, 0, sizeof(DvzSceneMaterialParams), "material_params",
            params))
    {
        dvz_free(params);
        return false;
    }
    plan->nodes[plan->count - 1].u.upload.owned_data = params;
    if (!_scene_attach_upload_metadata(
            plan, visual, visual_index, DVZ_FRAME_PLAN_RESOURCE_ROLE_MATERIAL_PARAMS,
            DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, UINT32_MAX, 1))
        return false;
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM |
                                  DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
                                  DVZ_DRP2_BUFFER_USAGE_COPY_DST;
    // The params are in the plan: only a successful emission of this attempt clears them.
    _visual_family_state(visual)->material_params_staged_attempt =
        figure->scene != NULL ? figure->scene->emit_attempt_serial : 0;
    return true;
}



/**
 * Emit item-state style parameter uploads for one visual.
 *
 * @param plan the destination frame plan
 * @param visual the visual
 * @param visual_index the scene visual index
 * @return whether no upload was due or it was appended; false fails the emission
 */
bool _scene_emit_visual_item_state_style_upload(
    const DvzFigure* figure, DvzFramePlan* plan, DvzVisual* visual, uint32_t visual_index)
{
    ANN(figure);
    ANN(plan);
    ANN(visual);
    if (!_visual_family_state(visual)->item_state_style_params_dirty)
        return true;

    char resource_id[128];
    if (!_scene_visual_attr_resource_key(
            figure, visual, visual_index, "item_state_style", resource_id, sizeof(resource_id)))
    {
        return false;
    }
    DvzSceneItemStateStyleParams* params =
        (DvzSceneItemStateStyleParams*)dvz_malloc(sizeof(DvzSceneItemStateStyleParams));
    if (params == NULL)
        return false;
    *params = _visual_family_state(visual)->item_state_style_params;
    if (!dvz_frame_plan_upload_bytes(
            plan, resource_id, 0, sizeof(DvzSceneItemStateStyleParams), "item_state_style",
            params))
    {
        dvz_free(params);
        return false;
    }
    plan->nodes[plan->count - 1].u.upload.owned_data = params;
    if (!_scene_attach_upload_metadata(
            plan, visual, visual_index, DVZ_FRAME_PLAN_RESOURCE_ROLE_ITEM_STATE_STYLE,
            DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER, UINT32_MAX, 1))
        return false;
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM |
                                  DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
                                  DVZ_DRP2_BUFFER_USAGE_COPY_DST;
    return true;
}
