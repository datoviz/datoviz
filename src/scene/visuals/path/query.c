/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Path query policy                                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_compat.h"
#include "_log.h"
#include "_visual_internal.h"
#include "path/envelope.h"
#include "path/internal.h"
#include "path/line_mode.h"
#include "stroke/internal.h"
#include "../../query/internal.h"
#include "_assertions.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether a path visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _path_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    ANN(visual);
    ANN(request);
    if (visual->type != DVZ_VISUAL_TYPE_PATH)
    {
        if (visual->type != DVZ_VISUAL_TYPE_VECTOR)
            return false;
        int vector_idx = _attr_index(visual, "vector");
        if (vector_idx >= 0 && visual->attrs[vector_idx].data != NULL &&
            visual->attrs[vector_idx].item_count > 0)
        {
            return false;
        }
    }
    if (request->target != DVZ_SCENE_TARGET_NONE && request->target != DVZ_SCENE_TARGET_ITEM &&
        request->target != DVZ_SCENE_TARGET_OBJECT &&
        request->target != DVZ_SCENE_TARGET_SEGMENT)
    {
        return false;
    }
    if (_path_line_query_is_thin(visual))
    {
        // Thin paths answer from their line list and need no line_width.
        const float* position = NULL;
        uint64_t point_count = 0;
        return _path_line_position(visual, &position, &point_count) && point_count > 0 &&
               (visual->query_capabilities & DVZ_QUERY_CAPABILITY_ITEM) != 0;
    }
    int width_idx = _attr_index(visual, "line_width");
    if (width_idx < 0)
        return false;
    const DvzVisualAttr* width = &visual->attrs[width_idx];
    if (width->data == NULL || width->item_count == 0 || width->item_size != sizeof(float))
        return false;
    return (visual->query_capabilities & DVZ_QUERY_CAPABILITY_ITEM) != 0;
}



/**
 * Build a path-family r32uint item query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
static bool _path_query_build(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    if (ctx->visual->type == DVZ_VISUAL_TYPE_PATH && _path_rectangle_error(ctx->visual))
    {
        out_plan->failure_status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        return false;
    }
    if (_path_line_query_is_thin(ctx->visual))
        return _path_thin_query_build(ctx, out_plan);
    // The representation of the current revision, as the next emission would plan it.
    DvzPathEnvelopeQueryResolve resolve = {0};
    if (!_path_envelope_query_resolve_in(
            ctx->layouts, ctx->figure, ctx->panel, ctx->visual, &resolve))
    {
        // Fail closed: an unresolvable ENVELOPE request must not expose authored IDs.
        log_error("path envelope query: the current representation could not be resolved");
        out_plan->failure_status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return false;
    }
    if (resolve.envelope)
    {
        // The envelope keeps no item identity: draw its precise blocker with one token.
        DvzSceneMaterialParams material = {0};
        _path_envelope_query_material(ctx->visual, &material);
        const DvzStrokeQueryDesc desc = {
            .label = "path envelope",
            .plan_id = "figure.query.path_envelope",
            .metadata_visual_type = DVZ_VISUAL_TYPE_PATH,
            .renderable_kind = DVZ_RENDERABLE_PATH_STROKE,
            .desc_kind = DVZ_SCENE_VISUAL_DESC_PATH,
            .path_stroke = true,
            .geometry_ctx = _path_envelope_query_geometry,
            .material_params = &material,
            .query_frame_geometry = true,
        };
        if (!_stroke_query_build(ctx, &desc, out_plan))
        {
            out_plan->failure_status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
            return false;
        }
        out_plan->representation_blocker = true;
        return true;
    }
    static const DvzStrokeQueryDesc desc = {
        .label = "path",
        .plan_id = "figure.query.path",
        .metadata_visual_type = DVZ_VISUAL_TYPE_PATH,
        .renderable_kind = DVZ_RENDERABLE_PATH_STROKE,
        .desc_kind = DVZ_SCENE_VISUAL_DESC_PATH,
        .path_stroke = true,
        .geometry_ctx = _path_stroke_query_geometry_scaled,
        .scaled_geometry = true,
    };
    DvzSceneQueryBuildContext frame = *ctx;
    if (_path_is_rectangle(ctx->visual) &&
        _dvz_scene_query_pixel_mvp(ctx, &frame.pixel_mvp, frame.pixel_frame))
        frame.physical_pixel_frame = true;
    return _stroke_query_build(&frame, &desc, out_plan);
}



/**
 * Decode a path-family r32uint item query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _path_query_decode(const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    ANN(ctx);
    ANN(ctx->build);
    ANN(ctx->build->visual);
    if (ctx->plan != NULL && ctx->plan->representation_blocker)
    {
        uint32_t token = 0;
        if (ctx->bytes == NULL || ctx->byte_size < sizeof(token))
            return false;
        dvz_memcpy(&token, sizeof(token), ctx->bytes, sizeof(token));
        if (token == 0)
            return false; // a miss falls through to lower visuals
        out_result->hit = false;
        out_result->visual_id =
            _scene_visual_public_id(ctx->build->figure->scene, ctx->build->visual);
        out_result->visual_family = DVZ_SCENE_VISUAL_FAMILY_PATH;
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION;
        return true;
    }
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_PATH, out_result);
}



/**
 * Complete path readout fields; a representation blocker has none.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
static bool _path_query_readout(const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result)
{
    ANN(ctx);
    if (ctx->plan != NULL && ctx->plan->representation_blocker)
        return true;
    return _stroke_query_readout(ctx, result);
}



/**
 * Report whether a path attachment draws its series envelope.
 *
 * @param ctx request context: panel, visual and request-scoped layouts
 * @param out_status output status of a hit on the attachment
 * @return whether the attachment is an envelope blocker
 */
static bool _path_query_representation_status(
    const DvzSceneQueryBuildContext* ctx, DvzQueryStatus* out_status)
{
    ANN(ctx);
    // Same resolution as the build; an unresolvable request blocks and its build then fails.
    if (!_path_envelope_query_active_in(ctx->layouts, ctx->panel, ctx->visual))
        return false;
    if (out_status != NULL)
        *out_status = DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION;
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return path visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_path_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "path",
        .family = DVZ_SCENE_VISUAL_FAMILY_PATH,
        .eligible = _path_query_eligible,
        .build = _path_query_build,
        .decode = _path_query_decode,
        .readout = _path_query_readout,
        .identity_supported = _dvz_scene_query_identity_always,
        .representation_status = _path_query_representation_status,
    };
    return &ops;
}
