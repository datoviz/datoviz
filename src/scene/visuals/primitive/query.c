/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Primitive query policy                                                                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "datoviz/math/_cglm.h"
#include "frame_plan/frame_plan.h"
#include "_visual_pipeline.h"
#include "query_geometry.h"
#include "../../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "_scene.h"
#include "primitive/internal.h"
#include "core/coord_transform_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return the offscreen query target extent for one panel.
 *
 * @param figure parent figure
 * @param panel panel receiving the query
 * @param out_target_width output target width
 * @param out_target_height output target height
 * @return true when the extent is valid
 */
static bool _primitive_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height)
{
    return _dvz_scene_query_target_extent(figure, panel, out_target_width, out_target_height);
}



/**
 * Return whether a primitive visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _primitive_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    return _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_PRIMITIVE);
}



/**
 * Replace the de-indexed query triangles of a DATA-interpolated fill by its tessellation.
 *
 * @param ctx the query build context
 * @param scratch the query scratch holding source rows and ids
 * @param vertex_count in: source rows; out: derived rows
 * @param topology output draw topology
 * @param out_replaced whether the rows were replaced by projected rows
 * @return false on allocation failure
 */
static bool _primitive_query_fill(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch, uint64_t* vertex_count,
    uint32_t* topology, bool* out_replaced)
{
    *out_replaced = false;
    const DvzPanelAttach* attach = _scene_query_resolve_attach(ctx->panel, ctx->visual, ctx->attach);
    if (attach == NULL || !_attach_coord_tessellates(ctx->panel, attach) ||
        *topology != DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        return true;
    DvzCoordChain chain = {0};
    _attach_coord_chain(ctx->panel, attach, &chain);
    float* rows = NULL;
    uint32_t* ids = NULL;
    uint64_t count = 0;
    if (!_scene_primitive_query_fill(
            ctx->visual, &chain, (const float*)scratch->query_positions, scratch->query_ids,
            *vertex_count, &rows, &ids, &count))
        return false;
    if (rows == NULL)
    {
        // Nothing drawn (above the budget): one degenerate triangle with the miss id.
        count = 3;
        rows = (float*)dvz_calloc(3 * count, sizeof(float));
        ids = (uint32_t*)dvz_calloc(count, sizeof(uint32_t));
        if (rows == NULL || ids == NULL)
        {
            dvz_free(rows);
            dvz_free(ids);
            return false;
        }
    }
    dvz_free(scratch->query_positions);
    dvz_free(scratch->query_ids);
    scratch->query_positions = (vec3*)rows;
    scratch->query_ids = ids;
    *vertex_count = count;
    *topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    *out_replaced = true;
    return true;
}



/**
 * Build a primitive-family r32uint item query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
static bool _primitive_query_build(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(out_plan);

    uint64_t vertex_count = 0;
    uint32_t topology = 0;
    if (!_scene_query_indexed_primitive_geometry(
            "primitive", ctx->visual, &out_plan->scratch, &vertex_count, &topology))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_primitive_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    _scene_query_primitive_validity(
        ctx->visual, vertex_count, topology, out_plan->scratch.query_ids, vertex_count);
    // A DATA-interpolated fill on a projected panel draws its tessellated triangles; each keeps
    // the id of its source triangle (XA4).
    bool projected_fill = false;
    if (!_primitive_query_fill(ctx, &out_plan->scratch, &vertex_count, &topology, &projected_fill))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }
    uint64_t position_bytes = 0;
    uint64_t id_bytes = 0;
    if (
        _dvz_mul_u64_overflows(vertex_count, sizeof(vec3), &position_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, sizeof(uint32_t), &id_bytes))
    {
        log_error("primitive query request buffer size overflow");
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    if (!_dvz_scene_query_encode_ids(ctx, out_plan->scratch.query_ids, vertex_count))
    {
        log_error("primitive query identity token range overflow");
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    char position_id[DVZ_SCENE_LABEL_SIZE];
    char id_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "id", id_id, sizeof(id_id));

    bool owned = _dvz_scene_query_plan_owned(ctx);
    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, "figure.query.primitive");
    out_plan->scratch.plan = owned ? plan : NULL;
    // Nonlinear axes: the query draws the attachment's scaled geometry, like the render.
    bool ok = plan != NULL &&
              (projected_fill ||
               _scene_query_scale_inplace(
                   ctx->panel, ctx->visual, ctx->attach,
                   (float*)out_plan->scratch.query_positions, position_bytes / sizeof(vec3), 3));
    DvzFramePlanUploadDesc position_upload = dvz_frame_plan_upload_desc();
    position_upload.resource_id = position_id;
    position_upload.byte_size = position_bytes;
    position_upload.data_tag = "position";
    position_upload.data = out_plan->scratch.query_positions;
    position_upload.topology = topology;
    ok = ok && dvz_frame_plan_upload_ex(plan, &position_upload);
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, id_id, 0, id_bytes, "query_id", out_plan->scratch.query_ids);

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    metadata.visual_type = (uint32_t)DVZ_VISUAL_TYPE_PRIMITIVE;
    metadata.renderable_kind = (uint32_t)DVZ_RENDERABLE_INDEXED_MESH;
    metadata.desc_kind = (uint32_t)DVZ_SCENE_VISUAL_DESC_PRIMITIVE;
    metadata.topology = topology;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.depth_test_enabled = ctx->visual->depth_test_enabled;
    metadata.depth_compare_op = ctx->visual->depth_compare_op;
    metadata.vertex_count = (uint32_t)vertex_count;
    dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.color_id, id_id, sizeof(metadata.color_id));

    ok = ok && _dvz_scene_query_plan_close(ctx, plan, &metadata, target_width, target_height);
    if (!ok)
    {
        log_error(
            "primitive query request %" PRIu64 " failed to assemble the GPU readback plan",
            ctx->pending->request.request_id);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    out_plan->target_width = target_width;
    out_plan->target_height = target_height;
    out_plan->format = DVZ_FORMAT_R32_UINT;
    out_plan->byte_size = sizeof(uint32_t);
    return true;
}



/**
 * Decode a primitive-family r32uint item query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _primitive_query_decode(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_item_id(ctx, DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE, out_result);
}



/**
 * Complete primitive-family readout fields after decode.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
static bool _primitive_query_readout(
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
 * Return primitive visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_primitive_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "primitive",
        .family = DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE,
        .eligible = _primitive_query_eligible,
        .build = _primitive_query_build,
        .decode = _primitive_query_decode,
        .readout = _primitive_query_readout,
        .identity_supported = _dvz_scene_query_identity_always,
    };
    return &ops;
}
