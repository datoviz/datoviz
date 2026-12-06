/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Sphere query policy                                                                          */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "datoviz/math/_cglm.h"
#include "_visual_pipeline.h"
#include "../../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether one retained attribute has valid dense data.
 *
 * @param visual the visual
 * @param attr_name retained attribute name
 * @param item_size expected item size
 * @param out_attr output attribute
 * @return true when the attribute is present and dense
 */
static bool _sphere_query_attr(
    const DvzVisual* visual, const char* attr_name, uint32_t item_size,
    const DvzVisualAttr** out_attr)
{
    return _dvz_scene_query_dense_attr(visual, attr_name, item_size, out_attr);
}



/**
 * Return the offscreen query target extent for one panel.
 *
 * @param figure parent figure
 * @param panel panel receiving the query
 * @param out_target_width output target width
 * @param out_target_height output target height
 * @return true when the extent is valid
 */
static bool _sphere_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height)
{
    return _dvz_scene_query_target_extent(figure, panel, out_target_width, out_target_height);
}



/**
 * Return whether a sphere visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _sphere_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    return _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_SPHERE);
}



/**
 * Diagnose sphere coverage profiles with view-dependent alpha or unsupported masks.
 *
 * @param visual retained sphere visual
 * @param request query request
 * @param status output failure status
 * @return whether the current profile is unsupported
 */
static bool _sphere_query_reject_coverage(
    const DvzVisual* visual, const DvzQueryRequest* request, DvzQueryStatus* status)
{
    (void)request;
    const char* const inputs[] = {"position", "color", "size"};
    if (!_scene_query_dense_inputs_supported(visual, inputs, 3))
    {
        *status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        return true;
    }
    if (visual->material.model != DVZ_MATERIAL_MODEL_LIMB && visual->alpha_mode != DVZ_ALPHA_MASK)
        return false;
    *status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return true;
}

/**
 * Return whether the current sphere coverage can contribute to a shared identity pass.
 *
 * @param visual retained visual
 * @return whether coverage is supported
 */
static bool _sphere_query_identity_supported(const DvzVisual* visual)
{
    DvzQueryStatus status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return !_sphere_query_reject_coverage(visual, NULL, &status);
}


/**
 * Build a sphere-family r32uint item query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
static bool _sphere_query_build(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(out_plan);

    DvzQueryStatus status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    if (_sphere_query_reject_coverage(ctx->visual, &ctx->pending->request, &status))
        return false;

    const DvzVisualAttr* pos_attr = NULL;
    const DvzVisualAttr* color_attr = NULL;
    const DvzVisualAttr* size_attr = NULL;
    if (!_sphere_query_attr(ctx->visual, "position", sizeof(vec3), &pos_attr) ||
        !_sphere_query_attr(ctx->visual, "color", sizeof(DvzColor), &color_attr) ||
        !_sphere_query_attr(ctx->visual, "size", sizeof(float), &size_attr))
    {
        return false;
    }
    if (
        color_attr->item_count != pos_attr->item_count ||
        size_attr->item_count != pos_attr->item_count)
    {
        return false;
    }

    uint64_t position_bytes = 0;
    uint64_t color_bytes = 0;
    uint64_t size_bytes = 0;
    if (_dvz_mul_u64_overflows(pos_attr->item_count, pos_attr->item_size, &position_bytes) ||
        _dvz_mul_u64_overflows(
            color_attr->item_count, sizeof(DvzSceneQueryIdPayload), &color_bytes) ||
        _dvz_mul_u64_overflows(size_attr->item_count, size_attr->item_size, &size_bytes))
    {
        log_error("sphere query request buffer size overflow");
        return false;
    }

    if (pos_attr->item_count >= UINT32_MAX)
        return false;
    if (!_scene_query_color_alpha(
            ctx->visual, pos_attr->item_count, true, &out_plan->scratch.query_alpha))
        return false;
    out_plan->scratch.query_identity =
        dvz_calloc(pos_attr->item_count, sizeof(DvzSceneQueryIdPayload));
    if (out_plan->scratch.query_identity == NULL)
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }
    for (uint32_t i = 0; i < pos_attr->item_count; i++)
    {
        out_plan->scratch.query_identity[i].id = i + 1u;
        /* Items hidden by item state render nothing, so they carry neither identity nor depth. */
        out_plan->scratch.query_identity[i].alpha =
            _scene_query_item_state_alpha(ctx->visual, i) > 0.0f
                ? out_plan->scratch.query_alpha[i]
                : 0.0f;
    }
    if (!_dvz_scene_query_encode_payload_ids(
            ctx, out_plan->scratch.query_identity, pos_attr->item_count))
    {
        log_error("sphere query identity token range overflow");
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_sphere_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
        return false;


    char position_id[DVZ_SCENE_LABEL_SIZE];
    char color_id[DVZ_SCENE_LABEL_SIZE];
    char size_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "color", color_id, sizeof(color_id));
    _dvz_scene_query_resource_id(ctx, "size", size_id, sizeof(size_id));

    bool owned = _dvz_scene_query_plan_owned(ctx);
    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, "figure.query.sphere");
    bool ok = plan != NULL;
    ok = ok &&
         dvz_frame_plan_upload_bytes(
             plan, position_id, 0, position_bytes, "position", pos_attr->data) &&
         dvz_frame_plan_upload_bytes(
             plan, color_id, 0, color_bytes, "query_id", out_plan->scratch.query_identity) &&
         dvz_frame_plan_upload_bytes(plan, size_id, 0, size_bytes, "size", size_attr->data);

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    metadata.visual_type = (uint32_t)DVZ_VISUAL_TYPE_SPHERE;
    metadata.renderable_kind = (uint32_t)DVZ_RENDERABLE_POINT_LIKE;
    metadata.desc_kind = (uint32_t)DVZ_SCENE_VISUAL_DESC_SPHERE;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.query_explicit_ids = true;
    metadata.vertex_count = (uint32_t)pos_attr->item_count;
    metadata.has_item_range = ctx->visual->has_item_range;
    metadata.item_range_first = ctx->visual->item_range_first;
    metadata.item_range_count = ctx->visual->item_range_count;
    metadata.depth_test_enabled = ctx->visual->depth_test_enabled;
    metadata.depth_compare_op = ctx->visual->depth_compare_op;
    dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.color_id, color_id, sizeof(metadata.color_id));
    dvz_strlcpy(metadata.size_id, size_id, sizeof(metadata.size_id));

    ok = ok && _dvz_scene_query_plan_close(ctx, plan, &metadata, target_width, target_height);
    if (!ok)
    {
        log_error(
            "sphere query request %" PRIu64 " failed to assemble the GPU readback plan",
            ctx->pending->request.request_id);
        if (owned)
            dvz_frame_plan_destroy(plan);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    out_plan->scratch.plan = owned ? plan : NULL;
    out_plan->target_width = target_width;
    out_plan->target_height = target_height;
    out_plan->format = DVZ_FORMAT_R32_UINT;
    out_plan->byte_size = sizeof(uint32_t);
    out_plan->derived_vertex_count = pos_attr->item_count;
    out_plan->static_upload_bytes = position_bytes + color_bytes + size_bytes;
    out_plan->retained_resource_bytes = out_plan->static_upload_bytes;
    return true;
}



/**
 * Decode a sphere-family r32uint item query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _sphere_query_decode(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_SPHERE, out_result);
}



/**
 * Complete sphere-family readout fields after decode.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
static bool _sphere_query_readout(
    const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result)
{
    ANN(ctx);
    ANN(result);
    result->value_kind = DVZ_QUERY_VALUE_NONE;
    return true;
}




/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return sphere visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_sphere_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "sphere",
        .family = DVZ_SCENE_VISUAL_FAMILY_SPHERE,
        .eligible = _sphere_query_eligible,
        .build = _sphere_query_build,
        .decode = _sphere_query_decode,
        .reject_unsupported = _sphere_query_reject_coverage,
        .readout = _sphere_query_readout,
        .identity_supported = _sphere_query_identity_supported,
    };
    return &ops;
}
