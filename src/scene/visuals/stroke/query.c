/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Stroke visual query helpers                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "../../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "datoviz/math/_cglm.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PATH_QUERY_VERTEX_SIDE_NEGATIVE 0x01u
#define PATH_QUERY_VERTEX_ENDPOINT_END  0x02u
#define PATH_QUERY_VERTEX_HAS_PREV      0x04u
#define PATH_QUERY_VERTEX_HAS_NEXT      0x08u
#define PATH_QUERY_VERTEX_SUBPATH_START 0x10u
#define PATH_QUERY_VERTEX_SUBPATH_END   0x20u



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return packed path vertex flags for one temporary query vertex.
 *
 * @param side_negative whether the vertex is on the negative normal side
 * @param endpoint_end whether the vertex belongs to the segment end endpoint
 * @param has_prev whether the endpoint has a previous path point
 * @param has_next whether the endpoint has a next path point
 * @param subpath_start whether the endpoint is the first point in an open subpath
 * @param subpath_end whether the endpoint is the last point in an open subpath
 * @return packed path vertex flags
 */
static uint32_t _path_query_vertex_flags(
    bool side_negative, bool endpoint_end, bool has_prev, bool has_next, bool subpath_start,
    bool subpath_end)
{
    uint32_t flags = 0;
    flags |= side_negative ? PATH_QUERY_VERTEX_SIDE_NEGATIVE : 0u;
    flags |= endpoint_end ? PATH_QUERY_VERTEX_ENDPOINT_END : 0u;
    flags |= has_prev ? PATH_QUERY_VERTEX_HAS_PREV : 0u;
    flags |= has_next ? PATH_QUERY_VERTEX_HAS_NEXT : 0u;
    flags |= subpath_start ? PATH_QUERY_VERTEX_SUBPATH_START : 0u;
    flags |= subpath_end ? PATH_QUERY_VERTEX_SUBPATH_END : 0u;
    return flags;
}



/**
 * Compare authored coordinates exactly without a squared-distance underflow tolerance.
 *
 * @param position flat vec3 position array
 * @param i0 first point index
 * @param i1 second point index
 * @return whether the coordinates are equal
 */
static bool _path_query_same_point(const float* position, uint64_t i0, uint64_t i1)
{
    return position[3 * i0 + 0] == position[3 * i1 + 0] &&
           position[3 * i0 + 1] == position[3 * i1 + 1] &&
           position[3 * i0 + 2] == position[3 * i1 + 2];
}



/**
 * Return the Euclidean distance between two path points.
 *
 * @param position flat vec3 position array
 * @param i0 first point index
 * @param i1 second point index
 * @return point distance in visual coordinates
 */
static float _path_query_point_distance(const float* position, uint64_t i0, uint64_t i1)
{
    ANN(position);
    float dx = position[3 * i1 + 0] - position[3 * i0 + 0];
    float dy = position[3 * i1 + 1] - position[3 * i0 + 1];
    float dz = position[3 * i1 + 2] - position[3 * i0 + 2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}



/**
 * Return whether one query subpath repeats its first point as a closed-ring sentinel.
 *
 * @param position flat vec3 position array
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @return whether the first and last points are equal
 */
static bool _path_query_subpath_is_closed(
    const float* position, uint64_t offset, uint32_t length)
{
    ANN(position);
    if (length < 3)
        return false;

    const uint64_t first = offset;
    const uint64_t last = offset + length - 1;
    return position[3 * first + 0] == position[3 * last + 0] &&
           position[3 * first + 1] == position[3 * last + 1] &&
           position[3 * first + 2] == position[3 * last + 2];
}



/**
 * Return the previous adjacency point for one temporary query endpoint.
 *
 * @param position flat vec3 position array
 * @param point_idx endpoint point index
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @param closed whether the subpath repeats its first point at the end
 * @return previous adjacency point index
 */
static uint64_t _path_query_prev_index(
    const float* position, uint64_t point_idx, uint64_t offset, uint32_t length, bool closed)
{
    uint64_t candidate = point_idx;
    for (uint32_t step = 0; step + 1 < length; step++)
    {
        if (candidate > offset)
            candidate--;
        else if (closed)
            candidate = offset + length - 2;
        else
            return point_idx;
        if (!_path_query_same_point(position, candidate, point_idx))
            return candidate;
    }
    return point_idx;
}



/**
 * Return the next adjacency point for one temporary query endpoint.
 *
 * @param position flat vec3 position array
 * @param point_idx endpoint point index
 * @param offset first point index of the subpath
 * @param length subpath point count
 * @param closed whether the subpath repeats its first point at the end
 * @return next adjacency point index
 */
static uint64_t _path_query_next_index(
    const float* position, uint64_t point_idx, uint64_t offset, uint32_t length, bool closed)
{
    uint64_t candidate = point_idx;
    for (uint32_t step = 0; step + 1 < length; step++)
    {
        if (candidate + 1 < offset + length)
            candidate++;
        else if (closed)
            candidate = offset + 1;
        else
            return point_idx;
        if (!_path_query_same_point(position, candidate, point_idx))
            return candidate;
    }
    return point_idx;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether one retained stroke attribute has valid dense data.
 *
 * @param visual the visual
 * @param attr_name retained attribute name
 * @param item_size expected item size
 * @param out_attr output attribute
 * @return true when the attribute is present and dense
 */
bool _stroke_query_attr(
    const DvzVisual* visual, const char* attr_name, uint32_t item_size,
    const DvzVisualAttr** out_attr)
{
    return _dvz_scene_query_dense_attr(visual, attr_name, item_size, out_attr);
}



/**
 * Allocate one temporary stroke query buffer with checked size arithmetic.
 *
 * @param label diagnostic family label
 * @param out_ptr output pointer
 * @param count item count
 * @param item_size item byte size
 * @return true when allocation succeeds
 */
bool _stroke_query_alloc(
    const char* label, void** out_ptr, uint64_t count, uint64_t item_size)
{
    return _dvz_scene_query_alloc(label, out_ptr, count, item_size);
}



/**
 * Return the offscreen stroke query target extent for one panel.
 *
 * @param figure parent figure
 * @param panel panel receiving the query
 * @param out_target_width output target width
 * @param out_target_height output target height
 * @return true when the extent is valid
 */
bool _stroke_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height)
{
    return _dvz_scene_query_target_extent(figure, panel, out_target_width, out_target_height);
}



/**
 * Apply the request-centered MVP and viewport to a stroke query render node.
 *
 * @param plan frame plan
 * @param panel panel receiving the query
 * @param request_ndc request coordinate in panel-local NDC
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 */
void _stroke_query_apply_render_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const float* request_ndc, uint32_t target_width, uint32_t target_height)
{
    _dvz_scene_query_apply_render_state(plan, panel, visual, request_ndc, target_width, target_height);
}



/**
 * Mark the most recent stroke query upload node as an index buffer.
 *
 * @param plan the frame plan
 * @param stride index item stride in bytes
 */
void _stroke_query_mark_last_upload_index(DvzFramePlan* plan, uint32_t stride)
{
    ANN(plan);
    DvzFramePlanNode* node = plan->count > 0 ? &plan->nodes[plan->count - 1] : NULL;
    if (node == NULL || node->type != DVZ_FRAME_PLAN_NODE_UPLOAD)
        return;
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_INDEX;
    node->u.upload.item_stride = stride;
}



/**
 * Mark the most recent stroke query upload node as a material uniform buffer.
 *
 * @param plan the frame plan
 */
void _stroke_query_mark_last_upload_uniform(DvzFramePlan* plan)
{
    ANN(plan);
    DvzFramePlanNode* node = plan->count > 0 ? &plan->nodes[plan->count - 1] : NULL;
    if (node == NULL || node->type != DVZ_FRAME_PLAN_NODE_UPLOAD)
        return;
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_UNIFORM;
    node->u.upload.item_stride = sizeof(DvzSceneMaterialParams);
}



/**
 * Build a stroke-family r32uint item query plan.
 *
 * @param ctx build context
 * @param desc stroke query descriptor
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
bool _stroke_query_build(
    const DvzSceneQueryBuildContext* ctx, const DvzStrokeQueryDesc* desc,
    DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(desc);
    ANN(desc->label);
    ANN(desc->plan_id);
    ANN(desc->geometry);
    ANN(out_plan);

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_stroke_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
        return false;

    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (!desc->geometry(ctx->visual, &out_plan->scratch, &vertex_count, &index_count))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    // Query targets use logical panel dimensions. Only user scale applies here;
    // render uploads separately lower styles to the physical framebuffer plane.
    const float screen_scale = _scene_scale_or_one(ctx->figure->user_scale);
    for (uint64_t i = 0; i < vertex_count; i++)
    {
        out_plan->scratch.query_line_width[i] *= screen_scale;
        if (desc->path_stroke)
        {
            out_plan->scratch.query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * i + 4] *=
                screen_scale;
            out_plan->scratch.query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * i + 8] *=
                screen_scale;
        }
    }

    uint64_t position_bytes = 0;
    uint64_t id_bytes = 0;
    uint64_t width_bytes = 0;
    uint64_t flags_bytes = 0;
    uint64_t distance_bytes = 0;
    uint64_t index_bytes = 0;
    if (
        _dvz_mul_u64_overflows(vertex_count, 3 * sizeof(float), &position_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, sizeof(uint32_t), &id_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, sizeof(float), &width_bytes) ||
        (desc->path_stroke &&
         (_dvz_mul_u64_overflows(vertex_count, sizeof(uint32_t), &flags_bytes) ||
          _dvz_mul_u64_overflows(
              vertex_count, DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float), &distance_bytes))) ||
        _dvz_mul_u64_overflows(index_count, sizeof(uint32_t), &index_bytes))
    {
        log_error("%s query request buffer size overflow", desc->label);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    if (!_dvz_scene_query_encode_ids(ctx, out_plan->scratch.query_ids, vertex_count))
    {
        log_error("%s query identity token range overflow", desc->label);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    char position_start_id[DVZ_SCENE_LABEL_SIZE];
    char position_id[DVZ_SCENE_LABEL_SIZE];
    char position_end_id[DVZ_SCENE_LABEL_SIZE];
    char position_next_id[DVZ_SCENE_LABEL_SIZE];
    char id_id[DVZ_SCENE_LABEL_SIZE];
    char line_width_id[DVZ_SCENE_LABEL_SIZE];
    char path_flags_id[DVZ_SCENE_LABEL_SIZE];
    char path_distance_id[DVZ_SCENE_LABEL_SIZE];
    char index_id[DVZ_SCENE_LABEL_SIZE];
    char material_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(
        ctx, "position_start", position_start_id, sizeof(position_start_id));
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "position_end", position_end_id, sizeof(position_end_id));
    _dvz_scene_query_resource_id(
        ctx, "position_next", position_next_id, sizeof(position_next_id));
    _dvz_scene_query_resource_id(ctx, "id", id_id, sizeof(id_id));
    _dvz_scene_query_resource_id(ctx, "line_width", line_width_id, sizeof(line_width_id));
    _dvz_scene_query_resource_id(ctx, "path_flags", path_flags_id, sizeof(path_flags_id));
    _dvz_scene_query_resource_id(
        ctx, "path_distance", path_distance_id, sizeof(path_distance_id));
    _dvz_scene_query_resource_id(ctx, "index", index_id, sizeof(index_id));
    _dvz_scene_query_resource_id(ctx, "material", material_id, sizeof(material_id));

    bool owned = _dvz_scene_query_plan_owned(ctx);
    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, desc->plan_id);
    out_plan->scratch.plan = owned ? plan : NULL;
    bool ok = plan != NULL;
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, position_start_id, 0, position_bytes, "position_start",
                   out_plan->scratch.query_position_start);
    if (desc->path_stroke)
    {
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, position_id, 0, position_bytes, "position",
                       out_plan->scratch.query_position_curr);
    }
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, position_end_id, 0, position_bytes, "position_end",
                   out_plan->scratch.query_position_end) &&
         (!desc->path_stroke ||
          dvz_frame_plan_upload_bytes(
              plan, position_next_id, 0, position_bytes, "position_next",
              out_plan->scratch.query_position_next)) &&
         dvz_frame_plan_upload_bytes(
             plan, id_id, 0, id_bytes, "query_id", out_plan->scratch.query_ids) &&
         dvz_frame_plan_upload_bytes(
             plan, line_width_id, 0, width_bytes, "line_width",
             out_plan->scratch.query_line_width);
    if (desc->path_stroke)
    {
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, path_flags_id, 0, flags_bytes, "path_flags",
                       out_plan->scratch.query_path_flags) &&
             dvz_frame_plan_upload_bytes(
                 plan, path_distance_id, 0, distance_bytes, "path_distance",
                 out_plan->scratch.query_path_distance);
    }
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, index_id, 0, index_bytes, "index", out_plan->scratch.query_indices);
    if (ok)
        _stroke_query_mark_last_upload_index(plan, sizeof(uint32_t));
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, material_id, 0, sizeof(DvzSceneMaterialParams), "material_params",
                   &_visual_family_state(ctx->visual)->material_params);
    if (ok)
        _stroke_query_mark_last_upload_uniform(plan);

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    metadata.visual_type = (uint32_t)desc->metadata_visual_type;
    metadata.renderable_kind = desc->renderable_kind;
    metadata.desc_kind = (uint32_t)desc->desc_kind;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.depth_test_enabled = ctx->visual->depth_test_enabled;
    metadata.depth_compare_op = ctx->visual->depth_compare_op;
    metadata.vertex_count = (uint32_t)vertex_count;
    metadata.index_count = (uint32_t)index_count;
    dvz_strlcpy(metadata.position_start_id, position_start_id, sizeof(metadata.position_start_id));
    if (desc->path_stroke)
        dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.position_end_id, position_end_id, sizeof(metadata.position_end_id));
    if (desc->path_stroke)
        dvz_strlcpy(metadata.position_next_id, position_next_id, sizeof(metadata.position_next_id));
    dvz_strlcpy(metadata.color_id, id_id, sizeof(metadata.color_id));
    dvz_strlcpy(metadata.line_width_id, line_width_id, sizeof(metadata.line_width_id));
    dvz_strlcpy(metadata.index_id, index_id, sizeof(metadata.index_id));
    dvz_strlcpy(metadata.material_id, material_id, sizeof(metadata.material_id));
    if (desc->path_stroke)
    {
        dvz_strlcpy(metadata.path_flags_id, path_flags_id, sizeof(metadata.path_flags_id));
        dvz_strlcpy(
            metadata.path_distance_id, path_distance_id, sizeof(metadata.path_distance_id));
    }

    ok = ok && _dvz_scene_query_plan_close(ctx, plan, &metadata, target_width, target_height);
    if (!ok)
    {
        log_error(
            "%s query request %" PRIu64 " failed to assemble the GPU readback plan",
            desc->label, ctx->pending->request.request_id);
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
 * Complete stroke-family readout fields after decode.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
bool _stroke_query_readout(const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result)
{
    ANN(ctx);
    ANN(result);
    result->value_kind = DVZ_QUERY_VALUE_NONE;
    return true;
}



/**
 * Build temporary GPU stroke buffers for one segment or straight-vector visual.
 *
 * @param visual segment or vector visual
 * @param scratch output scratch plan storage
 * @param out_vertex_count output derived vertex count
 * @param out_index_count output derived index count
 * @return true when derived buffers were created
 */
bool _stroke_quad_query_geometry(
    const DvzVisual* visual, DvzSceneQueryScratch* scratch, uint64_t* out_vertex_count,
    uint64_t* out_index_count)
{
    ANN(visual);
    ANN(scratch);
    ANN(out_vertex_count);
    ANN(out_index_count);

    const DvzVisualAttr* start_attr = NULL;
    const DvzVisualAttr* end_attr = NULL;
    const DvzVisualAttr* position_attr = NULL;
    const DvzVisualAttr* vector_attr = NULL;
    const DvzVisualAttr* width_attr = NULL;
    bool vector_mode = visual->type == DVZ_VISUAL_TYPE_VECTOR;
    if (vector_mode)
    {
        if (!_stroke_query_attr(visual, "position", sizeof(vec3), &position_attr) ||
            !_stroke_query_attr(visual, "vector", sizeof(vec3), &vector_attr) ||
            !_stroke_query_attr(visual, "line_width", sizeof(float), &width_attr))
        {
            return false;
        }
    }
    else
    {
        if (!_stroke_query_attr(visual, "position_start", sizeof(vec3), &start_attr) ||
            !_stroke_query_attr(visual, "position_end", sizeof(vec3), &end_attr) ||
            !_stroke_query_attr(visual, "line_width", sizeof(float), &width_attr))
        {
            return false;
        }
    }
    uint64_t item_count = vector_mode ? position_attr->item_count : start_attr->item_count;
    if (vector_mode)
    {
        if (vector_attr->item_count != item_count || width_attr->item_count != item_count)
            return false;
    }
    else if (end_attr->item_count != item_count || width_attr->item_count != item_count)
    {
        return false;
    }

    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (_dvz_mul_u64_overflows(item_count, 4, &vertex_count) ||
        _dvz_mul_u64_overflows(item_count, 6, &index_count) || vertex_count > UINT32_MAX)
    {
        log_error("segment query request buffer size overflow");
        return false;
    }

    if (!_stroke_query_alloc(
            "segment",
            (void**)&scratch->query_position_start, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "segment",
            (void**)&scratch->query_position_end, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_line_width, vertex_count, sizeof(float)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_ids, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_indices, index_count, sizeof(uint32_t)))
    {
        return false;
    }

    const float* position_start = vector_mode ? NULL : (const float*)start_attr->data;
    const float* position_end = vector_mode ? NULL : (const float*)end_attr->data;
    const float* position = vector_mode ? (const float*)position_attr->data : NULL;
    const float* vector = vector_mode ? (const float*)vector_attr->data : NULL;
    const float* line_width = (const float*)width_attr->data;
    for (uint64_t i = 0; i < item_count; i++)
    {
        float vector_start[3] = {0};
        float vector_end[3] = {0};
        if (vector_mode)
        {
            float scale = _visual_family_state(visual)->vector.scale;
            float head_factor = 1.0f;
            float tail_factor = 0.0f;
            if (_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_CENTER)
            {
                tail_factor = -0.5f;
                head_factor = 0.5f;
            }
            else if (_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_HEAD)
            {
                tail_factor = -1.0f;
                head_factor = 0.0f;
            }
            for (uint32_t k = 0; k < 3; k++)
            {
                float delta = vector[3 * i + k] * scale;
                vector_start[k] = position[3 * i + k] + tail_factor * delta;
                vector_end[k] = position[3 * i + k] + head_factor * delta;
            }
        }
        for (uint32_t j = 0; j < 4; j++)
        {
            uint64_t dst = 4 * i + j;
            const float* start = vector_mode ? vector_start : &position_start[3 * i];
            const float* end = vector_mode ? vector_end : &position_end[3 * i];
            dvz_memcpy(
                &scratch->query_position_start[3 * dst], 3 * sizeof(float), start,
                3 * sizeof(float));
            dvz_memcpy(
                &scratch->query_position_end[3 * dst], 3 * sizeof(float), end,
                3 * sizeof(float));
            scratch->query_line_width[dst] = line_width[i];
            scratch->query_ids[dst] = (uint32_t)i + 1u;
        }
        scratch->query_indices[6 * i + 0] = (uint32_t)(4 * i + 0);
        scratch->query_indices[6 * i + 1] = (uint32_t)(4 * i + 1);
        scratch->query_indices[6 * i + 2] = (uint32_t)(4 * i + 2);
        scratch->query_indices[6 * i + 3] = (uint32_t)(4 * i + 0);
        scratch->query_indices[6 * i + 4] = (uint32_t)(4 * i + 2);
        scratch->query_indices[6 * i + 5] = (uint32_t)(4 * i + 3);
    }

    *out_vertex_count = vertex_count;
    *out_index_count = index_count;
    return true;
}



/**
 * Build temporary GPU stroke buffers for one stroked path or curved-vector visual.
 *
 * @param visual path or vector visual
 * @param scratch output scratch plan storage
 * @param out_vertex_count output derived vertex count
 * @param out_index_count output derived index count
 * @return true when derived buffers were created
 */
bool _path_stroke_query_geometry(
    const DvzVisual* visual, DvzSceneQueryScratch* scratch, uint64_t* out_vertex_count,
    uint64_t* out_index_count)
{
    ANN(visual);
    ANN(scratch);
    ANN(out_vertex_count);
    ANN(out_index_count);

    const DvzVisualAttr* pos_attr = NULL;
    const DvzVisualAttr* width_attr = NULL;
    if (!_stroke_query_attr(visual, "position", sizeof(vec3), &pos_attr) ||
        !_stroke_query_attr(visual, "line_width", sizeof(float), &width_attr))
    {
        return false;
    }
    uint64_t point_count = pos_attr->item_count;
    if (width_attr->item_count != point_count || point_count < 2)
        return false;

    const uint32_t* subpath_lengths = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                          ? _visual_family_state(visual)->vector.subpath_lengths
                                          : _visual_family_state(visual)->path.subpath_lengths;
    uint32_t subpath_count = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                 ? _visual_family_state(visual)->vector.subpath_count
                                 : _visual_family_state(visual)->path.subpath_count;

    uint64_t segment_count = 0;
    uint64_t consumed = 0;
    if (subpath_count > 0)
    {
        for (uint32_t i = 0; i < subpath_count; i++)
        {
            uint32_t length = subpath_lengths[i];
            consumed += length;
            if (length >= 2)
                segment_count += length - 1;
        }
        if (consumed != point_count)
        {
            log_error("path query request subpath lengths must sum to the path point count");
            return false;
        }
    }
    else
    {
        segment_count = point_count - 1;
    }

    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (_dvz_mul_u64_overflows(segment_count, 4, &vertex_count) ||
        _dvz_mul_u64_overflows(segment_count, 6, &index_count) || vertex_count > UINT32_MAX)
    {
        log_error("path query request buffer size overflow");
        return false;
    }

    if (!_stroke_query_alloc(
            "path",
            (void**)&scratch->query_position_start, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path",
            (void**)&scratch->query_position_curr, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path",
            (void**)&scratch->query_position_end, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path",
            (void**)&scratch->query_position_next, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_ids, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_line_width, vertex_count, sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_path_flags, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_path_distance, vertex_count,
            DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_indices, index_count, sizeof(uint32_t)))
    {
        return false;
    }

    const float* position = (const float*)pos_attr->data;
    const float* line_width = (const float*)width_attr->data;
    const DvzVisualAttr* color_attr = NULL;
    const DvzColor* colors =
        _stroke_query_attr(visual, "color", sizeof(DvzColor), &color_attr) &&
                color_attr->item_count == point_count
            ? (const DvzColor*)color_attr->data
            : NULL;
    uint64_t segment = 0;
    uint64_t authored_segment = 0;
    uint64_t offset = 0;
    uint32_t effective_subpath_count = subpath_count > 0 ? subpath_count : 1;
    for (uint32_t sp = 0; sp < effective_subpath_count; sp++)
    {
        uint32_t length = subpath_count > 0 ? subpath_lengths[sp] : (uint32_t)point_count;
        bool closed = _path_query_subpath_is_closed(position, offset, length);
        float cumulative = 0.0f;
        bool has_extent = false;
        for (uint32_t i = 0; i + 1 < length; i++)
            has_extent = has_extent ||
                         !_path_query_same_point(position, offset + i, offset + i + 1);
        closed = closed && has_extent;
        for (uint32_t i = 0; i + 1 < length; i++)
        {
            uint64_t segment_id = authored_segment++;
            uint64_t i0 = offset + i;
            uint64_t i1 = i0 + 1;
            float edge_length = _path_query_point_distance(position, i0, i1);
            // Keep source rows and endpoint styles intact. Only the derived
            // zero-length edges disappear; a point-only subpath keeps one disk.
            if (_path_query_same_point(position, i0, i1) && (has_extent || i > 0))
                continue;
            uint64_t prev_idx = _path_query_prev_index(position, i0, offset, length, closed);
            uint64_t next_idx = _path_query_next_index(position, i1, offset, length, closed);
            bool has_prev = prev_idx != i0;
            bool has_next = next_idx != i1;
            /* A segment whose two endpoint colors are fully transparent renders nothing. */
            bool covered = colors == NULL || colors[i0].a > 0 || colors[i1].a > 0;
            for (uint32_t j = 0; j < 4; j++)
            {
                bool endpoint_end = j >= 2;
                bool side_negative = j == 1 || j == 2;
                uint64_t point_idx = endpoint_end ? i1 : i0;
                // Coincident open endpoints retain the authored first/last
                // style; interior nonzero edges retain their own endpoint styles.
                if (!closed && !has_prev && !endpoint_end)
                    point_idx = offset;
                if (!closed && !has_next && endpoint_end)
                    point_idx = offset + length - 1;
                bool subpath_start = !closed && !has_prev && !endpoint_end;
                bool subpath_end = !closed && !has_next && endpoint_end;
                uint64_t dst = 4 * segment + j;
                dvz_memcpy(
                    &scratch->query_position_start[3 * dst], 3 * sizeof(float),
                    &position[3 * prev_idx], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_curr[3 * dst], 3 * sizeof(float),
                    &position[3 * i0], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_end[3 * dst], 3 * sizeof(float),
                    &position[3 * i1], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_next[3 * dst], 3 * sizeof(float),
                    &position[3 * next_idx], 3 * sizeof(float));
                scratch->query_ids[dst] = covered ? (uint32_t)segment_id + 1u : 0u;
                scratch->query_line_width[dst] = line_width[point_idx];
                scratch->query_path_flags[dst] = _path_query_vertex_flags(
                    side_negative, endpoint_end, has_prev, has_next, subpath_start, subpath_end);
                scratch->query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * dst] =
                    endpoint_end ? cumulative + edge_length : cumulative;
                float* endpoint_data =
                    &scratch->query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * dst];
                dvz_memcpy(
                    endpoint_data + 1, 3 * sizeof(float), position + 3 * offset,
                    3 * sizeof(float));
                dvz_memcpy(
                    endpoint_data + 5, 3 * sizeof(float), position + 3 * (offset + length - 1),
                    3 * sizeof(float));
                const bool use_gaps = !closed && visual->type == DVZ_VISUAL_TYPE_PATH;
                endpoint_data[4] = use_gaps ? _visual_family_state(visual)->path.gap_start_px : 0;
                endpoint_data[8] = use_gaps ? _visual_family_state(visual)->path.gap_end_px : 0;
            }
            scratch->query_indices[6 * segment + 0] = (uint32_t)(4 * segment + 0);
            scratch->query_indices[6 * segment + 1] = (uint32_t)(4 * segment + 1);
            scratch->query_indices[6 * segment + 2] = (uint32_t)(4 * segment + 2);
            scratch->query_indices[6 * segment + 3] = (uint32_t)(4 * segment + 0);
            scratch->query_indices[6 * segment + 4] = (uint32_t)(4 * segment + 2);
            scratch->query_indices[6 * segment + 5] = (uint32_t)(4 * segment + 3);
            segment++;
            cumulative += edge_length;
        }
        offset += length;
    }

    *out_vertex_count = 4 * segment;
    *out_index_count = 6 * segment;
    return true;
}
