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

// Path query vertices use the DVZ_PATH_VERTEX_* flags and width payload of stroke/internal.h,
// exactly as the render cache does.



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
    flags |= side_negative ? DVZ_PATH_VERTEX_SIDE_NEGATIVE : 0u;
    flags |= endpoint_end ? DVZ_PATH_VERTEX_ENDPOINT_END : 0u;
    flags |= has_prev ? DVZ_PATH_VERTEX_HAS_PREV : 0u;
    flags |= has_next ? DVZ_PATH_VERTEX_HAS_NEXT : 0u;
    flags |= subpath_start ? DVZ_PATH_VERTEX_SUBPATH_START : 0u;
    flags |= subpath_end ? DVZ_PATH_VERTEX_SUBPATH_END : 0u;
    return flags;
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
    _dvz_scene_query_apply_render_state(
        plan, panel, visual, NULL, request_ndc, target_width, target_height);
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
 * Mark the most recent stroke query upload node as a pulled storage row array.
 *
 * @param plan the frame plan
 * @param stride the row stride in bytes
 */
static void _stroke_query_mark_last_upload_storage(DvzFramePlan* plan, uint32_t stride)
{
    ANN(plan);
    DvzFramePlanNode* node = plan->count > 0 ? &plan->nodes[plan->count - 1] : NULL;
    if (node == NULL || node->type != DVZ_FRAME_PLAN_NODE_UPLOAD)
        return;
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_STORAGE;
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
 * Reuse unscaled authored paths only. Envelope, rectangle and tessellated geometry
 * depend on the current view. Material uniforms are always refreshed separately.
 *
 * @param ctx query contribution
 * @param desc stroke query descriptor
 * @param scale logical stroke width scale
 * @param plan output plan
 * @return whether to reuse geometry, optionally with replacement widths in scratch
 */
static bool _stroke_query_reuse_path(
    const DvzSceneQueryBuildContext* ctx, const DvzStrokeQueryDesc* desc, float scale,
    DvzSceneQueryPlan* plan)
{
    const DvzVisual* visual = ctx->visual;
    if (ctx->identity == NULL || ctx->identity->retained_geometry == NULL ||
        visual->type != DVZ_VISUAL_TYPE_PATH ||
        desc->geometry_ctx != _path_stroke_query_geometry_scaled || ctx->physical_pixel_frame ||
        _visual_family_state(visual)->path.rectangle_paint ||
        _scene_query_attach_scaled(ctx->panel, visual, ctx->attach))
        return false;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    const DvzVisualAttr* position = NULL;
    const DvzVisualAttr* width = NULL;
    const DvzVisualAttr* color = NULL;
    if (!_stroke_query_attr(visual, "position", sizeof(vec3), &position) ||
        !_stroke_query_attr(visual, "line_width", sizeof(float), &width))
        return false;
    uint64_t* keys = plan->static_cache_keys;
    keys[0] = position->version;
    const DvzQueryGeometrySlot* prior = ctx->identity->retained_geometry;
    // Match geometry first. A shared width change only needs a new width stream.
    keys[1] = prior->versions[1];
    if (_stroke_query_attr(visual, "color", sizeof(DvzColor), &color))
        keys[2] = color->version;
    keys[3] = path->line.subpaths_version;
    dvz_memcpy(&keys[4], sizeof(keys[4]), &path->gap_start_px, sizeof(float));
    dvz_memcpy(&keys[5], sizeof(keys[5]), &path->gap_end_px, sizeof(float));
    dvz_memcpy(&keys[6], sizeof(keys[6]), &scale, sizeof(float));
    bool reuse = _dvz_scene_query_reuse_geometry(ctx, plan);
    keys[1] = width->version;
    if (!reuse || prior->versions[1] == width->version)
        return reuse;
    float value = 0;
    if (!_path_stroke_uniform_width(width, position->item_count, &value))
        return false;
    uint64_t n = (uint64_t)prior->vertex_count * DVZ_PATH_VERTEX_WIDTH_FLOATS;
    if (!_stroke_query_alloc("path", (void**)&plan->scratch.query_line_width, n, sizeof(float)))
        return false;
    for (uint64_t i = 0; i < n; i++)
        plan->scratch.query_line_width[i] = value * scale;
    return true;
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
    ASSERT(desc->geometry != NULL || desc->geometry_ctx != NULL);
    ANN(out_plan);

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_stroke_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
        return false;

    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    // Rectangle pixel frames use physical render widths. Other query targets retain logical
    // panel dimensions and apply only the user scale.
    const float screen_scale = ctx->physical_pixel_frame
                                   ? _scene_screen_scale(ctx->figure)
                                   : _scene_scale_or_one(ctx->figure->user_scale);
    // Path vertices carry their own and their neighbours' widths; all of them scale together.
    const uint32_t width_floats = desc->path_stroke ? DVZ_PATH_VERTEX_WIDTH_FLOATS : 1u;
    const bool reuse = _stroke_query_reuse_path(ctx, desc, screen_scale, out_plan);
    if (reuse)
    {
        vertex_count = ctx->identity->retained_geometry->vertex_count;
        index_count = ctx->identity->retained_geometry->index_count;
    }
    else
    {
        bool built =
            desc->geometry_ctx != NULL
                ? desc->geometry_ctx(ctx, &out_plan->scratch, &vertex_count, &index_count)
                : desc->geometry(ctx->visual, &out_plan->scratch, &vertex_count, &index_count);
        if (!built)
        {
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }

        // Nonlinear axes: the query draws the attachment's scaled geometry, like the render.
        float* query_rows[4] = {
            out_plan->scratch.query_position_start, out_plan->scratch.query_position_curr,
            out_plan->scratch.query_position_end, out_plan->scratch.query_position_next};
        for (uint32_t r = 0; r < 4 && !desc->scaled_geometry; r++)
        {
            if (!_scene_query_scale_inplace(
                    ctx->panel, ctx->visual, ctx->attach, query_rows[r], vertex_count, 3))
            {
                _scene_query_scratch_destroy(&out_plan->scratch);
                return false;
            }
        }

        for (uint64_t i = 0; i < vertex_count; i++)
        {
            for (uint32_t k = 0; k < width_floats; k++)
                out_plan->scratch.query_line_width[width_floats * i + k] *= screen_scale;
            if (desc->path_stroke)
            {
                out_plan->scratch.query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * i + 4] *=
                    screen_scale;
                out_plan->scratch.query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * i + 8] *=
                    screen_scale;
            }
        }
    }

    uint64_t position_bytes = 0;
    uint64_t id_bytes = 0;
    uint64_t width_bytes = 0;
    uint64_t flags_bytes = 0;
    uint64_t distance_bytes = 0;
    uint64_t index_bytes = 0;
    if (_dvz_mul_u64_overflows(vertex_count, 3 * sizeof(float), &position_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, sizeof(uint32_t), &id_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, width_floats * sizeof(float), &width_bytes) ||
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

    if (!reuse && !_dvz_scene_query_encode_ids(ctx, out_plan->scratch.query_ids, vertex_count))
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
    // Straight strokes pull their four row arrays from storage windows, as in rendering.
    const bool pulled = !desc->path_stroke;
    bool ok = plan != NULL;
    if (!reuse)
    {
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, position_start_id, 0, position_bytes, "position_start",
                       out_plan->scratch.query_position_start);
        if (ok && pulled)
            _stroke_query_mark_last_upload_storage(plan, 3 * sizeof(float));
        if (desc->path_stroke)
        {
            ok = ok && dvz_frame_plan_upload_bytes(
                           plan, position_id, 0, position_bytes, "position",
                           out_plan->scratch.query_position_curr);
        }
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, position_end_id, 0, position_bytes, "position_end",
                       out_plan->scratch.query_position_end);
        if (ok && pulled)
            _stroke_query_mark_last_upload_storage(plan, 3 * sizeof(float));
        ok = ok &&
             (!desc->path_stroke || dvz_frame_plan_upload_bytes(
                                        plan, position_next_id, 0, position_bytes, "position_next",
                                        out_plan->scratch.query_position_next));
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, id_id, 0, id_bytes, "query_id", out_plan->scratch.query_ids);
        if (ok && pulled)
            _stroke_query_mark_last_upload_storage(plan, sizeof(uint32_t));
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, line_width_id, 0, width_bytes, "line_width",
                       out_plan->scratch.query_line_width);
        if (ok && pulled)
            _stroke_query_mark_last_upload_storage(plan, sizeof(float));
        if (desc->path_stroke)
        {
            ok = ok &&
                 dvz_frame_plan_upload_bytes(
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
    }
    else if (out_plan->scratch.query_line_width != NULL)
    {
        ok = ok && dvz_frame_plan_upload_bytes(
                       plan, line_width_id, 0, width_bytes, "line_width",
                       out_plan->scratch.query_line_width);
        out_plan->static_upload_bytes = width_bytes;
    }
    if (desc->path_stroke)
    {
        out_plan->retained_resource_bytes = 4 * position_bytes + id_bytes + width_bytes +
                                            flags_bytes + distance_bytes + index_bytes;
        if (!reuse)
            out_plan->static_upload_bytes = out_plan->retained_resource_bytes;
    }
    // An override is copied into the plan, which may outlive the caller's descriptor.
    DvzSceneMaterialParams* material_copy = NULL;
    if (ok && (desc->material_params != NULL || ctx->physical_pixel_frame))
    {
        material_copy = (DvzSceneMaterialParams*)dvz_malloc(sizeof(DvzSceneMaterialParams));
        ok = material_copy != NULL;
        if (ok)
        {
            *material_copy = desc->material_params != NULL
                                 ? *desc->material_params
                                 : _visual_family_state(ctx->visual)->material_params;
            // Unused by ordinary path query coverage; this copy is private to the query plan.
            if (ctx->physical_pixel_frame)
                dvz_memcpy(
                    material_copy->standard_params, sizeof(vec4), ctx->pixel_frame, sizeof(vec4));
        }
    }
    ok = ok && dvz_frame_plan_upload_bytes(
                   plan, material_id, 0, sizeof(DvzSceneMaterialParams), "material_params",
                   material_copy != NULL ? (const void*)material_copy
                                         : &_visual_family_state(ctx->visual)->material_params);
    if (ok && material_copy != NULL)
    {
        plan->nodes[plan->count - 1].u.upload.owned_data = material_copy;
        material_copy = NULL;
    }
    dvz_free(material_copy);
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
    if (pulled)
    {
        metadata.storage_item_count = (uint32_t)vertex_count;
        metadata.storage_window_items = (uint32_t)_stroke_pull_window_items(ctx->visual);
    }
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

    ok = ok && _dvz_scene_query_plan_close_frame(
                   ctx, plan, &metadata, target_width, target_height, DVZ_FORMAT_R32_UINT,
                   !desc->query_frame_geometry);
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
 * The query draw uses the render layout: one storage row per item (start, end, one-based item
 * ID, width) and the window-local index list of one storage window. An item whose color alpha is
 * zero draws nothing in rendering, so its ID is zero and it never occludes another identity.
 *
 * @param visual segment or vector visual
 * @param scratch output scratch plan storage
 * @param out_vertex_count output storage row count, one per item
 * @param out_index_count output index count of one storage window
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
    const DvzVisualAttr* color_attr = NULL;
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
    if (!_stroke_query_attr(visual, "color", sizeof(DvzColor), &color_attr))
        return false;
    uint64_t item_count = vector_mode ? position_attr->item_count : start_attr->item_count;
    if (color_attr->item_count != item_count)
        return false;
    if (vector_mode)
    {
        if (vector_attr->item_count != item_count || width_attr->item_count != item_count)
            return false;
    }
    else if (end_attr->item_count != item_count || width_attr->item_count != item_count)
    {
        return false;
    }

    // One-based item IDs must fit in u32.
    uint64_t window_items = _stroke_pull_window_items(visual);
    uint64_t index_count = _scene_storage_index_count(item_count, window_items);
    if (item_count > DVZ_SCENE_STORAGE_ITEM_MAX || index_count == 0)
    {
        log_error("segment query request buffer size overflow");
        return false;
    }

    if (!_stroke_query_alloc(
            "segment", (void**)&scratch->query_position_start, item_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_position_end, item_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_line_width, item_count, sizeof(float)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_ids, item_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "segment", (void**)&scratch->query_indices, index_count, sizeof(uint32_t)))
    {
        return false;
    }
    _scene_storage_fill_window_indices(
        scratch->query_indices, index_count / DVZ_SCENE_STORAGE_QUAD_INDICES);

    const float* position_start = vector_mode ? NULL : (const float*)start_attr->data;
    const float* position_end = vector_mode ? NULL : (const float*)end_attr->data;
    const float* position = vector_mode ? (const float*)position_attr->data : NULL;
    const float* vector = vector_mode ? (const float*)vector_attr->data : NULL;
    const float* line_width = (const float*)width_attr->data;
    const DvzColor* color = (const DvzColor*)color_attr->data;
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
        const float* start = vector_mode ? vector_start : &position_start[3 * i];
        const float* end = vector_mode ? vector_end : &position_end[3 * i];
        dvz_memcpy(
            &scratch->query_position_start[3 * i], 3 * sizeof(float), start, 3 * sizeof(float));
        dvz_memcpy(&scratch->query_position_end[3 * i], 3 * sizeof(float), end, 3 * sizeof(float));
        scratch->query_line_width[i] = line_width[i];
        // The item ID is the authored source row, independent of its storage window.
        scratch->query_ids[i] = color[i].a == 0 ? 0u : (uint32_t)i + 1u;
    }

    *out_vertex_count = item_count;
    *out_index_count = index_count;
    return true;
}



/**
 * Build temporary GPU stroke buffers from a stroke view.
 *
 * Query ids are the authored edge ids, also for tessellated views whose rows record their source
 * edge.
 *
 * @param visual path or vector visual
 * @param view the rows to build from (subpath lengths sum to the point count)
 * @param scratch output scratch plan storage
 * @param out_vertex_count output derived vertex count
 * @param out_index_count output derived index count
 * @return true when derived buffers were created
 */
static bool _path_stroke_query_geometry_view(
    const DvzVisual* visual, const DvzPathStrokeView* view, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count)
{
    ANN(visual);
    ANN(view);
    ANN(scratch);
    ANN(out_vertex_count);
    ANN(out_index_count);
    uint64_t vertex_count = 0;
    uint64_t index_count = 0;
    if (!_path_stroke_view_counts(view, &vertex_count, &index_count))
    {
        log_error("path query request buffer size overflow");
        return false;
    }
    const uint64_t point_count = view->point_count;
    const uint32_t* subpath_lengths = view->subpath_lengths;
    const uint32_t subpath_count = view->subpath_count;

    if (!_stroke_query_alloc(
            "path", (void**)&scratch->query_position_start, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_position_curr, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_position_end, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_position_next, vertex_count, 3 * sizeof(float)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_ids, vertex_count, sizeof(uint32_t)) ||
        !_stroke_query_alloc(
            "path", (void**)&scratch->query_line_width, vertex_count,
            DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float)) ||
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

    const float* position = view->position;
    const float* line_width = view->line_width;
    const DvzColor* colors = view->color;
    uint64_t segment = 0;
    uint64_t authored_segment = 0;
    uint64_t offset = 0;
    uint32_t effective_subpath_count = subpath_count > 0 ? subpath_count : 1;
    for (uint32_t sp = 0; sp < effective_subpath_count; sp++)
    {
        uint32_t length = subpath_count > 0 ? subpath_lengths[sp] : (uint32_t)point_count;
        if (length == 0)
            continue;
        bool closed = _path_stroke_subpath_closed(position, offset, length);
        const bool use_gaps = !closed && visual->type == DVZ_VISUAL_TYPE_PATH;
        float disks[8] = {0};
        _path_stroke_endpoint_disks(
            position, offset, length,
            use_gaps ? _visual_family_state(visual)->path.gap_start_px : 0.0f,
            use_gaps ? _visual_family_state(visual)->path.gap_end_px : 0.0f, disks);
        float cumulative = 0.0f;
        const uint64_t first_segment = segment;
        // Tessellated rows record their source edge: the subpath's first row is a source row.
        const uint64_t sub_base = authored_segment;
        const uint64_t sub_src0 = view->src_row != NULL ? view->src_row[offset] : 0;
        for (uint32_t i = 0; i + 1 < length; i++)
        {
            // Query IDs keep the authored edge numbering across omitted edges.
            uint64_t i0 = offset + i;
            uint64_t segment_id = view->src_row != NULL ? sub_base + (view->src_row[i0] - sub_src0)
                                                        : authored_segment++;
            uint64_t i1 = i0 + 1;
            uint64_t rows[4] = {0};
            bool run_start = false;
            bool emit =
                _path_stroke_edge_topology(position, offset, length, closed, i, rows, &run_start);
            if (run_start)
                cumulative = 0.0f;
            if (!emit)
                continue;
            float edge_length = _path_query_point_distance(position, i0, i1);
            uint32_t rectangle_flags = _path_rectangle_flags(visual, position, i0, i);
            bool has_prev = rows[0] != i0;
            bool has_next = rows[3] != i1;
            /* A segment whose two endpoint colors are fully transparent renders nothing. */
            bool covered = colors == NULL || colors[i0].a > 0 || colors[i1].a > 0;
            for (uint32_t j = 0; j < 4; j++)
            {
                bool endpoint_end = j >= 2;
                bool side_negative = j == 1 || j == 2;
                bool subpath_start = !has_prev && !endpoint_end;
                bool subpath_end = !has_next && endpoint_end;
                uint64_t dst = 4 * segment + j;
                dvz_memcpy(
                    &scratch->query_position_start[3 * dst], 3 * sizeof(float),
                    &position[3 * rows[0]], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_curr[3 * dst], 3 * sizeof(float),
                    &position[3 * i0], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_end[3 * dst], 3 * sizeof(float),
                    &position[3 * i1], 3 * sizeof(float));
                dvz_memcpy(
                    &scratch->query_position_next[3 * dst], 3 * sizeof(float),
                    &position[3 * rows[3]], 3 * sizeof(float));
                scratch->query_ids[dst] = covered ? (uint32_t)segment_id + 1u : 0u;
                float* widths = &scratch->query_line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * dst];
                widths[0] = line_width[rows[1]];
                widths[1] = line_width[rows[2]];
                scratch->query_path_flags[dst] = _path_query_vertex_flags(
                    side_negative, endpoint_end, has_prev, has_next, subpath_start, subpath_end);
                scratch->query_path_flags[dst] |= rectangle_flags;
                float* endpoint_data =
                    &scratch->query_path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * dst];
                endpoint_data[0] = endpoint_end ? cumulative + edge_length : cumulative;
                dvz_memcpy(endpoint_data + 1, sizeof(disks), disks, sizeof(disks));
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
        _path_stroke_link_neighbours(
            scratch->query_line_width, scratch->query_path_flags, first_segment, segment, closed);
        if (view->src_row != NULL)
            authored_segment = sub_base + (view->src_row[offset + length - 1] - sub_src0);
        offset += length;
    }

    *out_vertex_count = 4 * segment;
    *out_index_count = 6 * segment;
    if (segment == 0)
    {
        // Match the render cache: finite zero vertices, no item ID, degenerate triangles.
        dvz_memset(scratch->query_position_start, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(scratch->query_position_curr, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(scratch->query_position_end, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(scratch->query_position_next, 12 * sizeof(float), 0, 12 * sizeof(float));
        dvz_memset(scratch->query_ids, 4 * sizeof(uint32_t), 0, 4 * sizeof(uint32_t));
        dvz_memset(
            scratch->query_line_width, 4 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float), 0,
            4 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
        dvz_memset(scratch->query_path_flags, 4 * sizeof(uint32_t), 0, 4 * sizeof(uint32_t));
        dvz_memset(
            scratch->query_path_distance, 4 * DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float), 0,
            4 * DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float));
        dvz_memset(scratch->query_indices, 6 * sizeof(uint32_t), 0, 6 * sizeof(uint32_t));
        *out_vertex_count = 4;
        *out_index_count = 6;
    }
    return true;
}



/**
 * Fill a query stroke view with a visual's retained rows, or replacement positions.
 *
 * @param visual path or vector visual
 * @param position replacement vec3 positions, or NULL for the retained ones
 * @param out the view
 * @return false when the retained rows cannot be queried
 */
static bool _path_stroke_query_view_source(
    const DvzVisual* visual, const float* position, DvzPathStrokeView* out)
{
    ANN(visual);
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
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
    if (subpath_count > 0)
    {
        uint64_t consumed = 0;
        for (uint32_t i = 0; i < subpath_count; i++)
            consumed += subpath_lengths[i];
        if (consumed != point_count)
        {
            log_error("path query request subpath lengths must sum to the path point count");
            return false;
        }
    }
    const DvzVisualAttr* color_attr = NULL;
    out->position = position != NULL ? position : (const float*)pos_attr->data;
    out->color = _stroke_query_attr(visual, "color", sizeof(DvzColor), &color_attr) &&
                         color_attr->item_count == point_count
                     ? (const DvzColor*)color_attr->data
                     : NULL;
    out->line_width = (const float*)width_attr->data;
    out->point_count = point_count;
    out->subpath_lengths = subpath_lengths;
    out->subpath_count = subpath_count;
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
    DvzPathStrokeView view = {0};
    return _path_stroke_query_view_source(visual, NULL, &view) &&
           _path_stroke_query_geometry_view(
               visual, &view, scratch, out_vertex_count, out_index_count);
}



/**
 * Build the stroked path query geometry from the attachment's scaled positions.
 *
 * On a log or symlog axis the render rebuilds runs, joins, caps and endpoint-gap disks from the
 * scaled positions, so a masked sample ends a run. The query builds from the same scaled
 * positions to draw the same geometry. On a projected panel with DATA interpolation it builds
 * from the same tessellated rows as the render, with the authored edge ids. On linear axes it
 * uses the source positions.
 *
 * @param ctx build context
 * @param scratch output scratch plan storage
 * @param out_vertex_count output derived vertex count
 * @param out_index_count output derived index count
 * @return true when derived buffers were created
 */
bool _path_stroke_query_geometry_scaled(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryScratch* scratch,
    uint64_t* out_vertex_count, uint64_t* out_index_count)
{
    ANN(ctx);
    ANN(ctx->visual);
    const DvzVisual* visual = ctx->visual;
    DvzPathStrokeView view = {0};
    if (!_path_stroke_query_view_source(visual, NULL, &view))
        return false;
    if (!_scene_query_attach_scaled(ctx->panel, visual, ctx->attach))
        return _path_stroke_query_geometry_view(
            visual, &view, scratch, out_vertex_count, out_index_count);

    const DvzPanelAttach* attach = _scene_query_resolve_attach(ctx->panel, visual, ctx->attach);
    DvzCoordChain chain = {0};
    if (attach != NULL)
        _attach_coord_chain(ctx->panel, attach, &chain);
    if (chain.tessellate)
    {
        DvzPathStrokeTess tess = {0};
        DvzPathStrokeView tview = {0};
        if (!_path_stroke_view_tessellate(visual, &chain, &tess, &tview))
            return false;
        // Above the budget the render draws nothing; the empty view builds the inert geometry
        // without item ids, so the query misses too.
        bool ok = _path_stroke_query_geometry_view(
            visual, &tview, scratch, out_vertex_count, out_index_count);
        _path_stroke_tess_free(&tess);
        return ok;
    }

    const uint64_t count = view.point_count;
    float* scaled = NULL;
    if (!_stroke_query_alloc("path", (void**)&scaled, count, 3 * sizeof(float)))
        return false;
    dvz_memcpy(scaled, count * 3 * sizeof(float), view.position, count * 3 * sizeof(float));
    bool ok = _scene_query_scale_inplace(ctx->panel, visual, ctx->attach, scaled, count, 3);
    if (ok)
    {
        view.position = scaled;
        ok = _path_stroke_query_geometry_view(
            visual, &view, scratch, out_vertex_count, out_index_count);
    }
    dvz_free(scaled);
    return ok;
}
