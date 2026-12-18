/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Point query policy                                                                           */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "../../query/internal.h"
#include "_assertions.h"
#include "_visual_internal.h"
#include "query_point_like.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static const DvzScenePointLikeQueryDesc POINT_QUERY_DESC = {
    .label = "point",
    .plan_id = "figure.query.point",
    .metadata_visual_type = DVZ_VISUAL_TYPE_POINT,
    .desc_kind = DVZ_SCENE_VISUAL_DESC_POINT,
    .point_like_kind = DVZ_SCENE_POINT_LIKE_POINT,
};



/**
 * Reuse authored circular point rows when camera and radius controls are uniform-only.
 *
 * This entry point is opt-in: the producer must not bake view, user scale, size scale or
 * pick-region controls into the cached rows. Other families and stateful/projected rows
 * retain the original revision keys. Result freshness still uses query_input_revision.
 *
 * @param ctx identity contribution using uniform-controlled point radii
 * @param plan plan with authored-geometry versions
 * @return whether the retained buffers match all geometry and identity keys
 */
bool _dvz_scene_query_reuse_point_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan)
{
    if (ctx == NULL || plan == NULL || ctx->visual == NULL || ctx->panel == NULL ||
        ctx->pending == NULL || ctx->identity == NULL ||
        ctx->identity->retained_geometry == NULL)
        return false;
    const DvzVisual* visual = ctx->visual;
    if (visual->type == DVZ_VISUAL_TYPE_POINT && visual->family_state != NULL &&
        _visual_family_state(visual)->marker_pick.enabled &&
        !visual->material.point_style_enabled && !visual->material.depth_cue_enabled &&
        visual->alpha_mode != DVZ_ALPHA_MASK && !_scene_query_has_item_state(visual) &&
        !_scene_query_attach_scaled(ctx->panel, visual, ctx->attach))
    {
        // Attribute versions, content generation, row count and figure id remain significant.
        plan->static_cache_keys[3] = 0;
        plan->static_cache_keys[7] = 0;
    }
    return _dvz_scene_query_reuse_geometry(ctx, plan);
}



/**
 * Return whether a point visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _point_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    return _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_POINT);
}



/**
 * Diagnose point profiles whose coverage is not represented by the solid-disc query.
 *
 * @param visual retained point visual
 * @param request query request
 * @param status output failure status
 * @return whether the current profile is unsupported
 */
static bool _point_query_reject_coverage(
    const DvzVisual* visual, const DvzQueryRequest* request, DvzQueryStatus* status)
{
    (void)request;
    const char* const inputs[] = {"position", "color", "size"};
    if (!_scene_query_dense_inputs_supported(visual, inputs, 3))
    {
        *status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        return true;
    }
    if (!visual->material.point_style_enabled && !visual->material.depth_cue_enabled &&
        visual->alpha_mode != DVZ_ALPHA_MASK)
        return false;
    *status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return true;
}


/**
 * Return whether the current point coverage can contribute to a shared identity pass.
 *
 * @param visual retained visual
 * @return whether coverage is supported
 */
static bool _point_query_identity_supported(const DvzVisual* visual)
{
    DvzQueryStatus status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return !_point_query_reject_coverage(visual, NULL, &status);
}


/**
 * Build a point-family r32uint item query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
bool _point_query_build(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    DvzQueryStatus status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    if (_point_query_reject_coverage(ctx->visual, &ctx->pending->request, &status))
        return false;
    if (_visual_family_state(ctx->visual)->marker_pick.enabled)
        return _scene_query_build_discs(ctx, out_plan);
    return _scene_query_point_like_build(ctx, &POINT_QUERY_DESC, out_plan);
}



/**
 * Decode a point-family r32uint item query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
bool _point_query_decode(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_POINT, out_result);
}




/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Check whether a point batch can participate in ordered circular picking.
 *
 * @param panel attached panel
 * @param attach point attachment
 * @return true for configured solid points
 */
static bool _point_query_paint_items(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    ANN(panel);
    ANN(attach);
    return attach->visual != NULL && _visual_family_state(attach->visual)->marker_pick.enabled &&
           _point_query_identity_supported(attach->visual);
}



/** Retain configured circular point rows through the shared identity query path. */
static bool _point_query_single_item_identity(const DvzVisual* visual)
{
    return _visual_family_state(visual)->marker_pick.enabled &&
           _point_query_identity_supported(visual);
}

/**
 * Return point visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_point_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "point",
        .family = DVZ_SCENE_VISUAL_FAMILY_POINT,
        .eligible = _point_query_eligible,
        .build = _point_query_build,
        .decode = _point_query_decode,
        .reject_unsupported = _point_query_reject_coverage,
        .readout = _scene_query_point_like_readout,
        .identity_supported = _point_query_identity_supported,
        .single_item_identity = _point_query_single_item_identity,
        .paint_items = _point_query_paint_items,
    };
    return &ops;
}
