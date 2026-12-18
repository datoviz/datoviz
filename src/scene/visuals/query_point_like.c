/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Visual point-like query helpers                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "_alloc.h"
#include "_visual_internal.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "query_point_like.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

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
 * Return whether one retained point-like attribute has valid dense data.
 *
 * @param visual the visual
 * @param attr_name retained attribute name
 * @param item_size expected item size
 * @param out_attr output attribute
 * @return true when the attribute is present and dense
 */
static bool _query_point_like_attr(
    const DvzVisual* visual, const char* attr_name, uint32_t item_size,
    const DvzVisualAttr** out_attr)
{
    return _dvz_scene_query_dense_attr(visual, attr_name, item_size, out_attr);
}



static bool _query_point_like_upload_bytes(
    DvzFramePlan* plan, const char* resource_id, uint64_t byte_size, const char* data_tag,
    const void* data, DvzFramePlanResourceRole role, DvzVisualType visual_type,
    uint64_t item_count, uint32_t buffer_index)
{
    ANN(plan);
    DvzFramePlanUploadMeta meta = {
        .kind = DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER,
        .role = role,
        .visual_type = (uint32_t)visual_type,
        .buffer_index = buffer_index,
        .logical_item_count = item_count,
    };
    return dvz_frame_plan_upload_bytes(plan, resource_id, 0, byte_size, data_tag, data) &&
           dvz_frame_plan_upload_metadata(plan, &meta);
}



/**
 * Return the alpha factor of one item-state style row, mirroring `applyOneItemStateColor()`.
 *
 * @param style packed style row `{flags, alpha, tint_mix, scale}`
 * @return alpha multiplier
 */
static float _query_item_style_alpha(const float style[4])
{
    ANN(style);
    uint32_t flags = style[0] > 0.0f ? (uint32_t)(style[0] + 0.5f) : 0u;
    if ((flags & DVZ_ITEM_STATE_VISUAL_ALPHA) == 0)
        return 1.0f;
    float alpha = style[1];
    if (!(alpha > 0.0f))
        return 0.0f;
    return alpha > 1.0f ? 1.0f : alpha;
}



/**
 * Return the size factor of one item-state style row, mirroring `applyOneItemStateScale()`.
 *
 * @param style packed style row `{flags, alpha, tint_mix, scale}`
 * @return nonnegative size multiplier
 */
static float _query_item_style_scale(const float style[4])
{
    ANN(style);
    uint32_t flags = style[0] > 0.0f ? (uint32_t)(style[0] + 0.5f) : 0u;
    if ((flags & DVZ_ITEM_STATE_VISUAL_SCALE) == 0)
        return 1.0f;
    return style[3] > 0.0f ? style[3] : 0.0f;
}



/**
 * Return the source vertex index of one draw-order vertex, honouring a bound index buffer.
 *
 * @param visual retained visual
 * @param draw_index draw-order vertex index
 * @param out_index output source vertex index
 * @return true when the index is readable
 */
static bool _query_source_index(const DvzVisual* visual, uint64_t draw_index, uint64_t* out_index)
{
    ANN(visual);
    ANN(out_index);
    const DvzSceneBuffer* buffer = _visual_family_state(visual)->buffer;
    if (buffer == NULL || buffer->data == NULL || buffer->desc.byte_size == 0)
    {
        *out_index = draw_index;
        return true;
    }
    uint32_t stride = buffer->desc.stride;
    uint64_t offset = 0;
    if ((stride != sizeof(uint16_t) && stride != sizeof(uint32_t)) ||
        _dvz_mul_u64_overflows(draw_index, stride, &offset) ||
        offset > buffer->desc.byte_size || stride > buffer->desc.byte_size - offset)
    {
        return false;
    }
    const uint8_t* data = (const uint8_t*)buffer->data + offset;
    if (stride == sizeof(uint16_t))
    {
        uint16_t index = 0;
        dvz_memcpy(&index, sizeof(index), data, sizeof(index));
        *out_index = index;
    }
    else
    {
        uint32_t index = 0;
        dvz_memcpy(&index, sizeof(index), data, sizeof(index));
        *out_index = index;
    }
    return true;
}



/**
 * Return the draw-order index of one vertex of one primitive in the retained topology.
 *
 * @param topology retained primitive topology
 * @param primitive primitive index
 * @param vertex vertex index within the primitive
 * @return draw-order vertex index
 */
static uint64_t _query_primitive_draw_index(
    DvzPrimitiveTopology topology, uint64_t primitive, uint32_t vertex)
{
    switch (topology)
    {
    case DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST:
        return primitive;
    case DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST:
        return 2 * primitive + vertex;
    case DVZ_PRIMITIVE_TOPOLOGY_LINE_STRIP:
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
        return primitive + vertex;
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        return vertex == 0 ? 0 : primitive + vertex;
    case DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
    default:
        return 3 * primitive + vertex;
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Build a point-like r32uint item query plan.
 *
 * @param ctx build context
 * @param desc point-like query descriptor
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
bool _scene_query_point_like_build(
    const DvzSceneQueryBuildContext* ctx, const DvzScenePointLikeQueryDesc* desc,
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
    ANN(out_plan);
    const char* label = desc->label;
    const DvzVisualType metadata_visual_type = desc->metadata_visual_type;
    DvzFigure* figure = ctx->figure;
    DvzPanel* panel = ctx->panel;
    DvzVisual* visual = ctx->visual;
    const DvzPendingQueryRequest* pending = ctx->pending;

    const DvzVisualAttr* pos_attr = NULL;
    const DvzVisualAttr* color_attr = NULL;
    const DvzVisualAttr* size_attr = NULL;
    if (!_query_point_like_attr(visual, "position", sizeof(vec3), &pos_attr) ||
        !_query_point_like_attr(visual, "color", sizeof(DvzColor), &color_attr) ||
        !_query_point_like_attr(visual, "size", sizeof(float), &size_attr))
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
        log_error("%s query request buffer size overflow", label);
        return false;
    }

    if (pos_attr->item_count >= UINT32_MAX)
        return false;
    // Retain only unprojected disc rows. Item state may change during hover
    // without advancing the figure revision, so those rows always take the full path.
    bool reuse = false;
    if (desc->prepare != NULL && ctx->identity != NULL &&
        ctx->identity->retained_geometry != NULL && !_scene_query_has_item_state(visual) &&
        !_scene_query_attach_scaled(panel, visual, ctx->attach))
    {
        uint64_t* keys = out_plan->static_cache_keys;
        keys[0] = pos_attr->version;
        keys[1] = color_attr->version;
        keys[2] = size_attr->version;
        keys[3] = figure->query_input_revision;
        keys[4] = figure->scene->query_content_generation;
        keys[5] = pos_attr->item_count;
        keys[6] = figure->id;
        dvz_memcpy(&keys[7], sizeof(keys[7]), &figure->user_scale, sizeof(float));
        reuse = _dvz_scene_query_reuse_point_geometry(ctx, out_plan);
    }
    const float* size_rows = (const float*)size_attr->data;
    if (!reuse)
    {
        if (desc->prepare == NULL &&
            !_scene_query_color_alpha(
                visual, pos_attr->item_count, false, &out_plan->scratch.query_alpha))
            return false;
        out_plan->scratch.query_identity =
            dvz_calloc(pos_attr->item_count, sizeof(DvzSceneQueryIdPayload));
        if (out_plan->scratch.query_identity == NULL)
        {
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
        const bool has_state = _scene_query_has_item_state(visual);
        for (uint32_t i = 0; i < pos_attr->item_count; i++)
        {
            out_plan->scratch.query_identity[i].id = i + 1u;
            // Disc queries resolve visibility from both paints, including hollow outlines.
            if (desc->prepare != NULL)
                continue;
            /* Items hidden by item state render nothing, so they carry neither identity nor depth.
             */
            out_plan->scratch.query_identity[i].alpha =
                !has_state || _scene_query_item_state_alpha(visual, i) > 0.0f
                    ? out_plan->scratch.query_alpha[i]
                    : 0.0f;
        }
        if (desc->prepare != NULL)
        {
            float* sizes = dvz_calloc(pos_attr->item_count, sizeof(float));
            out_plan->scratch.query_size = sizes;
            if (sizes == NULL)
            {
                _scene_query_scratch_destroy(&out_plan->scratch);
                return false;
            }
            desc->prepare(
                ctx, size_rows, (uint32_t)pos_attr->item_count, sizes,
                out_plan->scratch.query_identity);
            size_rows = sizes;
        }
        if (!_dvz_scene_query_encode_payload_ids(
                ctx, out_plan->scratch.query_identity, pos_attr->item_count))
        {
            log_error("%s query identity token range overflow", label);
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
    }

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_dvz_scene_query_target_extent(figure, panel, &target_width, &target_height))
        return false;


    char position_id[DVZ_SCENE_LABEL_SIZE];
    char color_id[DVZ_SCENE_LABEL_SIZE];
    char size_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "color", color_id, sizeof(color_id));
    _dvz_scene_query_resource_id(ctx, "size", size_id, sizeof(size_id));

    // Nonlinear axes: the query draws the attachment's scaled geometry, like the render.
    const void* position_rows = _scene_query_scaled_positions(
        ctx->panel, visual, ctx->attach, &out_plan->scratch, pos_attr->data, pos_attr->item_count,
        pos_attr->item_size);
    bool owned = _dvz_scene_query_plan_owned(ctx);
    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, desc->plan_id);
    bool ok = plan != NULL && position_rows != NULL;
    if (!reuse)
    {
        ok = ok &&
             _query_point_like_upload_bytes(
                 plan, position_id, position_bytes, "position", position_rows,
                 DVZ_FRAME_PLAN_RESOURCE_ROLE_POSITION, metadata_visual_type, pos_attr->item_count,
                 0) &&
             _query_point_like_upload_bytes(
                 plan, color_id, color_bytes, "query_id", out_plan->scratch.query_identity,
                 DVZ_FRAME_PLAN_RESOURCE_ROLE_COLOR, metadata_visual_type, color_attr->item_count,
                 1) &&
             _query_point_like_upload_bytes(
                 plan, size_id, size_bytes, "size", size_rows, DVZ_FRAME_PLAN_RESOURCE_ROLE_SIZE,
                 metadata_visual_type, size_attr->item_count, 2);
    }

    char material_id[DVZ_SCENE_LABEL_SIZE] = {0};
    if (ok && (metadata_visual_type == DVZ_VISUAL_TYPE_POINT ||
               metadata_visual_type == DVZ_VISUAL_TYPE_MARKER))
    {
        _dvz_scene_query_resource_id(ctx, "material", material_id, sizeof(material_id));
        DvzSceneMaterialParams* copy = dvz_malloc(sizeof(DvzSceneMaterialParams));
        ok = copy != NULL;
        if (ok)
        {
            _material_params_upload_payload(visual, copy);
            if (desc->prepare != NULL)
            {
                // Keep the visual multiplier in x. Disc queries use logical pixels.
                const DvzMarkerPickState* region = &_visual_family_state(visual)->marker_pick;
                copy->point_size_scale[1] = region->diameter_scale;
                copy->point_size_scale[2] = _scene_scale_or_one(figure->user_scale);
                copy->point_size_scale[3] = region->min_radius_px;
            }
            ok = _query_point_like_upload_bytes(
                plan, material_id, sizeof(DvzSceneMaterialParams), "material_params", copy,
                DVZ_FRAME_PLAN_RESOURCE_ROLE_MATERIAL_PARAMS, metadata_visual_type, 1, UINT32_MAX);
            if (ok)
            {
                DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
                node->u.upload.owned_data = copy;
                node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM |
                    DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE;
            }
            else dvz_free(copy);
        }
    }

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    dvz_strlcpy(metadata.material_id, material_id, sizeof(metadata.material_id));
    metadata.visual_type = (uint32_t)metadata_visual_type;
    metadata.renderable_kind = (uint32_t)DVZ_RENDERABLE_POINT_LIKE;
    metadata.desc_kind = (uint32_t)desc->desc_kind;
    metadata.point_like_kind = (uint32_t)desc->point_like_kind;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.query_explicit_ids = true;
    metadata.depth_test_enabled =
        visual->depth_test_enabled &&
        !(desc->prepare != NULL && ctx->attach != NULL && ctx->attach->source_paint);
    metadata.depth_compare_op = visual->depth_compare_op;
    metadata.vertex_count =
        pos_attr->item_count <= UINT32_MAX ? (uint32_t)pos_attr->item_count : 0;
    metadata.has_item_range = visual->has_item_range;
    metadata.item_range_first = visual->item_range_first;
    metadata.item_range_count = visual->item_range_count;
    dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.color_id, color_id, sizeof(metadata.color_id));
    dvz_strlcpy(metadata.size_id, size_id, sizeof(metadata.size_id));

    ok = ok && _dvz_scene_query_plan_close(ctx, plan, &metadata, target_width, target_height);
    if (!ok)
    {
        log_error(
            "%s query request %" PRIu64 " failed to assemble the GPU readback plan",
            label, pending->request.request_id);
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
    out_plan->retained_resource_bytes = position_bytes + color_bytes + size_bytes;
    out_plan->static_upload_bytes = reuse ? 0 : out_plan->retained_resource_bytes;
    out_plan->schema.fields = DVZ_SCENE_QUERY_SCHEMA_FIELD_ITEM_ID;
    out_plan->schema.value_kind = DVZ_QUERY_VALUE_NONE;
    out_plan->schema.profile = ctx->profile;
    out_plan->schema.format = DVZ_FORMAT_R32_UINT;
    out_plan->schema.byte_size = sizeof(uint32_t);
    return true;
}



/**
 * Complete point-like readout fields after decode.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
bool _scene_query_point_like_readout(
    const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result)
{
    ANN(ctx);
    ANN(result);
    result->value_kind = DVZ_QUERY_VALUE_NONE;
    return true;
}



/*************************************************************************************************/
/*  Shared query validity                                                                        */
/*************************************************************************************************/

/**
 * Return whether a visual carries a dense per-item state attribute.
 *
 * @param visual retained visual
 * @return true when `item_state` is present
 */
bool _scene_query_has_item_state(const DvzVisual* visual)
{
    ANN(visual);
    const DvzVisualAttr* state = NULL;
    return _dvz_scene_query_dense_attr(visual, "item_state", sizeof(uint32_t), &state) &&
           state->item_count > 0;
}



/**
 * Return the item-state alpha multiplier of one item, mirroring `applyItemStateColor()`.
 *
 * Hidden items (alpha zero) contribute neither identity nor depth to queries (D03/D04).
 *
 * @param visual retained visual
 * @param item_index item index
 * @return alpha multiplier in [0, 1], 1 when the visual has no item state
 */
float _scene_query_item_state_alpha(const DvzVisual* visual, uint64_t item_index)
{
    ANN(visual);
    const DvzVisualAttr* state_attr = NULL;
    if (!_dvz_scene_query_dense_attr(visual, "item_state", sizeof(uint32_t), &state_attr) ||
        item_index >= state_attr->item_count)
    {
        return 1.0f;
    }
    uint32_t state = ((const uint32_t*)state_attr->data)[item_index];
    const DvzSceneItemStateStyleParams* params =
        &_visual_family_state(visual)->item_state_style_params;
    bool selected = (state & DVZ_ITEM_STATE_SELECTED) != 0;
    bool hovered = (state & DVZ_ITEM_STATE_HOVERED) != 0;
    float alpha = 1.0f;
    if (!selected)
        alpha *= _query_item_style_alpha(params->unselected);
    if (selected)
        alpha *= _query_item_style_alpha(params->selected);
    if (hovered)
        alpha *= _query_item_style_alpha(params->hovered);
    return alpha;
}



/**
 * Return the item-state size multiplier of one item, mirroring `applyItemStateScale()`.
 *
 * @param visual retained visual
 * @param item_index item index
 * @return nonnegative multiplier, 1 when the visual has no item state
 */
float _scene_query_item_state_scale(const DvzVisual* visual, uint64_t item_index)
{
    ANN(visual);
    const DvzVisualAttr* state_attr = NULL;
    if (!_dvz_scene_query_dense_attr(visual, "item_state", sizeof(uint32_t), &state_attr) ||
        item_index >= state_attr->item_count)
    {
        return 1.0f;
    }
    const uint32_t state = ((const uint32_t*)state_attr->data)[item_index];
    const DvzSceneItemStateStyleParams* params =
        &_visual_family_state(visual)->item_state_style_params;
    float scale = _query_item_style_scale(
        (state & DVZ_ITEM_STATE_SELECTED) != 0 ? params->selected : params->unselected);
    if ((state & DVZ_ITEM_STATE_HOVERED) != 0)
        scale *= _query_item_style_scale(params->hovered);
    return scale;
}



/**
 * Return the per-item colors uploaded to point-like and sphere query shaders.
 *
 * The query shaders drop fragments whose color alpha is zero. Item-state alpha is folded into
 * the uploaded alpha so hidden items are dropped by the same test; no hit is decided here.
 *
 * @param label diagnostic family label
 * @param visual retained visual
 * @param color_attr dense color attribute
 * @param scratch scratch storage owning derived colors
 * @param out_data output color data pointer
 * @return true on success
 */
bool _scene_query_effective_colors(
    const char* label, const DvzVisual* visual, const DvzVisualAttr* color_attr,
    DvzSceneQueryScratch* scratch, const void** out_data)
{
    ANN(label);
    ANN(visual);
    ANN(color_attr);
    ANN(scratch);
    ANN(out_data);
    *out_data = color_attr->data;
    if (!_scene_query_has_item_state(visual))
        return true;
    DvzColor* colors = NULL;
    if (!_dvz_scene_query_alloc(label, (void**)&colors, color_attr->item_count, sizeof(DvzColor)))
        return false;
    const DvzColor* source = (const DvzColor*)color_attr->data;
    for (uint64_t i = 0; i < color_attr->item_count; i++)
    {
        colors[i] = source[i];
        if (!(_scene_query_item_state_alpha(visual, i) > 0.0f))
            colors[i].a = 0;
    }
    dvz_free(scratch->query_colors);
    scratch->query_colors = colors;
    *out_data = colors;
    return true;
}



/**
 * Clear the one-based IDs of expanded primitives that render no covered fragment.
 *
 * A primitive is dropped when its item is hidden by item state or when every source vertex has
 * zero color alpha (the interpolated alpha is then zero everywhere, matching the render shader's
 * discard). The query shader discards ID zero, so dropped primitives contribute neither identity
 * nor depth.
 *
 * @param visual retained mesh or primitive visual
 * @param base_vertex_count expanded vertex count of one instance
 * @param draw_topology expanded draw topology (point, line or triangle list)
 * @param ids expanded one-based IDs
 * @param vertex_count total expanded vertex count
 */
void _scene_query_primitive_validity(
    const DvzVisual* visual, uint64_t base_vertex_count, uint32_t draw_topology, uint32_t* ids,
    uint64_t vertex_count)
{
    ANN(visual);
    if (ids == NULL || base_vertex_count == 0 || vertex_count % base_vertex_count != 0)
        return;
    uint32_t prim_vertex_count = draw_topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST  ? 1u
                                 : draw_topology == DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST ? 2u
                                                                                      : 3u;
    if (base_vertex_count % prim_vertex_count != 0)
        return;

    const DvzVisualAttr* pos_attr = NULL;
    const DvzVisualAttr* color_attr = NULL;
    if (!_dvz_scene_query_dense_attr(visual, "position", sizeof(vec3), &pos_attr))
        return;
    bool has_colors =
        _dvz_scene_query_dense_attr(visual, "color", sizeof(DvzColor), &color_attr) &&
        color_attr->item_count == pos_attr->item_count;
    bool any_transparent = false;
    if (has_colors)
    {
        const DvzColor* colors = (const DvzColor*)color_attr->data;
        for (uint64_t i = 0; i < color_attr->item_count && !any_transparent; i++)
            any_transparent = colors[i].a == 0;
    }
    bool has_state = _scene_query_has_item_state(visual);
    if (!any_transparent && !has_state)
        return;

    const DvzColor* colors = has_colors ? (const DvzColor*)color_attr->data : NULL;
    DvzPrimitiveTopology topology = _visual_family_state(visual)->topology;
    uint64_t instance_count = vertex_count / base_vertex_count;
    uint64_t primitive_count = base_vertex_count / prim_vertex_count;
    for (uint64_t inst = 0; inst < instance_count; inst++)
    {
        bool hidden = has_state && !(_scene_query_item_state_alpha(visual, inst) > 0.0f);
        for (uint64_t prim = 0; prim < primitive_count; prim++)
        {
            bool covered = !hidden;
            if (covered && any_transparent)
            {
                covered = false;
                for (uint32_t j = 0; j < prim_vertex_count && !covered; j++)
                {
                    uint64_t source = 0;
                    if (!_query_source_index(
                            visual, _query_primitive_draw_index(topology, prim, j), &source) ||
                        source >= color_attr->item_count || colors[source].a > 0)
                    {
                        covered = true;
                    }
                }
            }
            if (covered)
                continue;
            uint64_t first = inst * base_vertex_count + prim * prim_vertex_count;
            for (uint32_t j = 0; j < prim_vertex_count; j++)
                ids[first + j] = 0;
        }
    }
}
