/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Mesh query policy                                                                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "datoviz/math/_cglm.h"
#include "frame_plan/frame_plan.h"
#include "_visual_pipeline.h"
#include "_visual_pipeline_internal.h"
#include "query_geometry.h"
#include "registry/registry.h"
#include "mesh/internal.h"
#include "domain/field_internal.h"
#include "../../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzMeshQueryTextured DvzMeshQueryTextured;

/* How a mesh query evaluates the rendered coverage of one visual. */
typedef enum
{
    /* Untextured mesh: the geometry query with per-primitive validity matches rendering. */
    DVZ_MESH_QUERY_COVERAGE_GEOMETRY,
    /* Textured mesh whose texture x vertex x material alpha the query shader evaluates. */
    DVZ_MESH_QUERY_COVERAGE_TEXTURED,
    /* Textured mesh whose coverage the query cannot evaluate: its geometry is drawn as unknown
     * coverage and a frontmost fragment fails closed instead of reporting a geometry-only hit. */
    DVZ_MESH_QUERY_COVERAGE_UNAVAILABLE,
} DvzMeshQueryCoverage;

/* Retained inputs a textured-mesh query needs to evaluate the rendered coverage. */
struct DvzMeshQueryTextured
{
    const DvzVisualAttr* positions;
    /* Dense per-vertex normals, required like textured rendering. */
    const DvzVisualAttr* normals;
    const DvzVisualAttr* texcoords;
    const DvzVisualAttr* colors;
    DvzSampledField* field;
    uint32_t texture_format;
    uint32_t bytes_per_texel;
    uint64_t texture_bytes;
};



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
static bool _mesh_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height)
{
    return _dvz_scene_query_target_extent(figure, panel, out_target_width, out_target_height);
}



/**
 * Return whether a mesh visual can answer one query request.
 *
 * @param panel the panel
 * @param visual the visual
 * @param request query request
 * @return true when the family should try the request
 */
static bool _mesh_query_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    ANN(panel);
    ANN(visual);
    ANN(request);
    if (visual->type != DVZ_VISUAL_TYPE_MESH)
        return false;
    if (request->target == DVZ_SCENE_TARGET_FACE)
        return (visual->query_capabilities & DVZ_QUERY_CAPABILITY_FACE) != 0;
    return _dvz_scene_query_item_target_eligible(visual, request, DVZ_VISUAL_TYPE_MESH);
}



/**
 * Allow rendered mesh context to supply GPU navigation depth without enabling selection.
 *
 * @param panel panel receiving the navigation gesture
 * @param visual retained visual
 * @param request private face/depth request
 * @return whether this is the mesh GPU navigation-depth path
 */
static bool _mesh_query_navigation_depth_eligible(
    const DvzPanel* panel, const DvzVisual* visual, const DvzQueryRequest* request)
{
    if (visual->type != DVZ_VISUAL_TYPE_MESH || request->target != DVZ_SCENE_TARGET_FACE ||
        request->profile != DVZ_QUERY_PROFILE_U64_RG32)
        return false;
    // Panel/pixel overlays do not share the camera projection used to resolve the pan plane.
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        if (attach->visual == visual && attach->controller_mode != DVZ_CONTROLLER_FIXED &&
            (attach->coord_space == DVZ_VISUAL_COORD_DATA ||
             attach->coord_space == DVZ_VISUAL_COORD_VIEW))
            return true;
    }
    return false;
}



/**
 * Accept ordinary identity queries and GPU face identity/depth pairs.
 *
 * @param ctx query build context
 * @param profile selected query payload profile
 * @return whether the requested target has a supported payload schema
 */
static bool _mesh_query_supports_profile(
    const DvzSceneQueryBuildContext* ctx, DvzQueryProfile profile)
{
    /* Face depth pairs come from the untextured identity/depth stage only. */
    return profile == DVZ_QUERY_PROFILE_U32_R32 ||
           (profile == DVZ_QUERY_PROFILE_U64_RG32 &&
            ctx->pending->request.target == DVZ_SCENE_TARGET_FACE &&
            _visual_family_state(ctx->visual)->field == NULL);
}



/**
 * Return whether mesh query geometry and coverage have retained bounded input payloads.
 *
 * @param visual retained mesh visual
 * @return whether the current coverage and geometry profile is supported
 */
static bool _mesh_query_inputs_supported(const DvzVisual* visual)
{
    // Ordinary triangle tokens would report a diagonal and miss the outer half of the stroke.
    if (_scene_visual_has_dense_attr(visual, "surface_quad"))
        return false;
    const char* const inputs[] = {"position", "color", "instance_transform", "fragment_clip"};
    const DvzSceneBuffer* index = _visual_family_state(visual)->buffer;
    /* Textured meshes evaluate texture x vertex x material coverage, including the mask cutoff,
     * in their own query stage; that stage has no fragment clip, so clipped textured meshes fail
     * closed. Untextured masked meshes have no per-fragment cutoff stage and also fail closed. */
    bool textured = _visual_family_state(visual)->field != NULL;
    /* Textured coverage it cannot evaluate (limb material, missing inputs) still draws geometry
     * and fails closed when frontmost, in decode. */
    bool coverage_supported =
        textured ? !_scene_visual_has_dense_attr(visual, "fragment_clip")
                 : visual->alpha_mode != DVZ_ALPHA_MASK &&
                       visual->material.model != DVZ_MATERIAL_MODEL_LIMB;
    return coverage_supported &&
           _scene_query_dense_inputs_supported(visual, inputs, 4) &&
           _scene_mesh_fragment_clip_error(visual) == NULL &&
           (index == NULL || index->desc.byte_size == 0 || index->data != NULL);
}


/**
 * Return the retained geometry revisions which invalidate mesh query uploads.
 *
 * @param visual retained mesh visual
 * @param out_versions output revision tuple
 * @return true when required mesh position data exists
 */
static bool _mesh_query_static_versions(
    const DvzVisual* visual,
    uint64_t out_versions[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT])
{
    ANN(visual);
    ANN(out_versions);
    const DvzVisualAttr* positions = NULL;
    if (!_dvz_scene_query_dense_attr(visual, "position", sizeof(vec3), &positions))
        return false;

    out_versions[0] = positions->version;
    const DvzSceneBuffer* buffer = _visual_family_state(visual)->buffer;
    if (buffer != NULL)
    {
        out_versions[1] = buffer->id;
        out_versions[2] = buffer->content_revision;
        out_versions[3] = buffer->extent_revision;
        out_versions[4] = buffer->lifecycle_revision;
    }
    int transform_idx = _attr_index(visual, "instance_transform");
    if (transform_idx >= 0 && visual->attrs[transform_idx].data != NULL)
    {
        out_versions[5] = visual->attrs[transform_idx].version;
        out_versions[6] = visual->attrs[transform_idx].item_count;
    }
    out_versions[7] = (uint64_t)_visual_family_state(visual)->topology;
    int color = _attr_index(visual, "color");
    if (color >= 0)
        out_versions[8] = visual->attrs[color].version;
    out_versions[9] = visual->material.version;
    // Primitive material shading is selected by normals; item-state parameters only style color.
    out_versions[10] = _scene_visual_has_dense_attr(visual, "normal");
    int clip = _attr_index(visual, "fragment_clip");
    if (clip >= 0)
        out_versions[11] = visual->attrs[clip].version;
    return true;
}



/**
 * Return whether retained mesh-query uploads must be refreshed.
 *
 * @param executor retained query executor
 * @param visual retained mesh visual
 * @param versions current geometry revision tuple
 * @return true when static resources should be uploaded
 */
static bool _mesh_query_needs_static_upload(
    const DvzSceneRequestExecutor* executor, const DvzVisual* visual,
    const uint64_t versions[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT])
{
    if (executor == NULL)
        return true;
    if (
        executor->query_static_cache_family != DVZ_SCENE_VISUAL_FAMILY_MESH ||
        executor->query_static_cache_visual != visual ||
        executor->query_static_cache_key_count != DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT)
    {
        return true;
    }
    for (uint32_t i = 0; i < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; i++)
    {
        if (executor->query_static_cache_keys[i] != versions[i])
            return true;
    }
    return false;
}



/**
 * Return the expanded vertex count of one mesh instance.
 *
 * @param visual retained mesh visual
 * @param vertex_count total expanded query vertex count
 * @return per-instance vertex count
 */
static uint64_t _mesh_query_base_vertex_count(const DvzVisual* visual, uint64_t vertex_count)
{
    ANN(visual);
    const DvzVisualAttr* transforms = NULL;
    if (!_dvz_scene_query_dense_attr(
            visual, "instance_transform", 16 * sizeof(float), &transforms) ||
        transforms->item_count == 0)
    {
        return vertex_count;
    }
    return vertex_count / transforms->item_count;
}



/**
 * Resolve the normals a textured-mesh query uploads.
 *
 * @param visual retained mesh visual
 * @param positions dense positions
 * Textured rendering requires per-vertex normals for every material model (`mesh/desc.c`), so
 * the query requires them too and never claims coverage for a mesh that cannot render.
 *
 * @param out_normals output dense normals
 * @return false when normals are missing or mis-sized
 */
static bool _mesh_query_textured_normals(
    const DvzVisual* visual, const DvzVisualAttr* positions, const DvzVisualAttr** out_normals)
{
    ANN(visual);
    ANN(positions);
    ANN(out_normals);
    const DvzVisualAttr* normals = NULL;
    if (_dvz_scene_query_dense_attr(visual, "normal", sizeof(vec3), &normals) &&
        normals->item_count == positions->item_count)
    {
        *out_normals = normals;
        return true;
    }
    *out_normals = NULL;
    return false;
}



/**
 * Resolve the retained inputs of a textured-mesh coverage query.
 *
 * The textured query uses the inputs textured rendering requires: dense per-vertex texcoords and
 * normals, optional vertex colors and a CPU-resident 2D texture. A textured mesh whose coverage
 * cannot be evaluated never falls back to a geometry-only hit; the caller fails closed instead.
 *
 * @param visual retained mesh visual
 * @param out output inputs, filled for DVZ_MESH_QUERY_COVERAGE_TEXTURED
 * @param out_reason output reason for DVZ_MESH_QUERY_COVERAGE_UNAVAILABLE, or NULL
 * @return the coverage mode of the visual
 */
static DvzMeshQueryCoverage _mesh_query_textured_inputs(
    const DvzVisual* visual, DvzMeshQueryTextured* out, const char** out_reason)
{
    ANN(visual);
    ANN(out);
    *out = (DvzMeshQueryTextured){0};
    if (out_reason != NULL)
        *out_reason = NULL;
    const char* reason = NULL;
    DvzSampledField* field = _visual_family_state(visual)->field;
    if (field == NULL)
        return DVZ_MESH_QUERY_COVERAGE_GEOMETRY;

    int transform_idx = _attr_index(visual, "instance_transform");
    uint64_t pixels = 0;
    if (field->buffer != NULL)
    {
        /* The texels live in a scene buffer on the render runtime; the query runtime has no
         * CPU copy it can trust (compute passes may write the buffer). */
        reason = "the texture field is backed by an external GPU scene buffer";
    }
    else if (
        field->data == NULL || field->desc.dim != DVZ_FIELD_DIM_2D || field->desc.width == 0 ||
        field->desc.height == 0)
    {
        reason = "the texture field has no CPU-resident 2D pixel data";
    }
    else if (transform_idx >= 0 && visual->attrs[transform_idx].data != NULL)
    {
        reason = "instanced textured meshes are not supported";
    }
    else if (!_dvz_scene_query_dense_attr(visual, "position", sizeof(vec3), &out->positions))
    {
        reason = "per-vertex positions are missing";
    }
    else if (
        !_dvz_scene_query_dense_attr(visual, "texcoords", sizeof(vec2), &out->texcoords) ||
        out->texcoords->item_count != out->positions->item_count)
    {
        /* Rendering rejects this mesh too: it cannot sample the texture without texcoords. */
        reason = "per-vertex texcoords are missing or do not match the vertex count";
    }
    else if (!_mesh_query_textured_normals(visual, out->positions, &out->normals))
    {
        reason = "textured meshes need per-vertex normals, which are missing or do not "
                 "match the vertex count";
    }
    else if (
        !_field_format_texture_format(field->desc.format, &out->texture_format) ||
        !_field_format_bytes_per_texel(field->desc.format, &out->bytes_per_texel) ||
        _dvz_mul_u64_overflows(field->desc.width, field->desc.height, &pixels) ||
        _dvz_mul_u64_overflows(pixels, out->bytes_per_texel, &out->texture_bytes) ||
        out->texture_bytes == 0)
    {
        reason = "the texture field format cannot be uploaded to the query target";
    }
    if (reason != NULL)
    {
        *out = (DvzMeshQueryTextured){0};
        if (out_reason != NULL)
            *out_reason = reason;
        return DVZ_MESH_QUERY_COVERAGE_UNAVAILABLE;
    }

    if (!_dvz_scene_query_dense_attr(visual, "color", sizeof(DvzColor), &out->colors) ||
        out->colors->item_count != out->positions->item_count)
    {
        out->colors = NULL;
    }
    out->field = field;
    return DVZ_MESH_QUERY_COVERAGE_TEXTURED;
}



/**
 * Return the source vertex index of one draw-order vertex, honouring a bound index buffer.
 *
 * @param visual retained mesh visual
 * @param draw_index draw-order vertex index
 * @param source_count source vertex count
 * @param out_index output source vertex index
 * @return true when the index is readable and in range
 */
static bool _mesh_query_source_index(
    const DvzVisual* visual, uint64_t draw_index, uint64_t source_count, uint64_t* out_index)
{
    ANN(visual);
    ANN(out_index);
    uint64_t index = draw_index;
    const DvzSceneBuffer* buffer = _visual_family_state(visual)->buffer;
    if (buffer != NULL && buffer->data != NULL && buffer->desc.byte_size > 0)
    {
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
            uint16_t value = 0;
            dvz_memcpy(&value, sizeof(value), data, sizeof(value));
            index = value;
        }
        else
        {
            uint32_t value = 0;
            dvz_memcpy(&value, sizeof(value), data, sizeof(value));
            index = value;
        }
    }
    if (index >= source_count)
        return false;
    *out_index = index;
    return true;
}



/**
 * Return the draw-order index of one vertex of one primitive in the retained topology.
 *
 * This is the expansion used by the geometry query helpers, so expanded attributes line up with
 * the expanded positions and identities.
 *
 * @param topology retained primitive topology
 * @param primitive primitive index
 * @param vertex vertex index within the primitive
 * @return draw-order vertex index
 */
static uint64_t _mesh_query_draw_index(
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



/**
 * Expand textured-mesh texcoords and packed normal + vertex alpha to the query draw order.
 *
 * @param visual retained mesh visual
 * @param inputs textured query inputs
 * @param vertex_count expanded query vertex count
 * @param draw_topology expanded draw topology
 * @param out_uv output texcoords, `vertex_count` entries
 * @param out_normal_alpha output vec4 per vertex: normal xyz, vertex color alpha in w
 * @return true when every expanded vertex was resolved
 */
static bool _mesh_query_textured_expand(
    const DvzVisual* visual, const DvzMeshQueryTextured* inputs, uint64_t vertex_count,
    uint32_t draw_topology, vec2* out_uv, float* out_normal_alpha)
{
    ANN(visual);
    ANN(inputs);
    ANN(out_uv);
    ANN(out_normal_alpha);
    uint32_t prim_vertex_count = draw_topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST  ? 1u
                                 : draw_topology == DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST ? 2u
                                                                                      : 3u;
    if (vertex_count % prim_vertex_count != 0)
        return false;
    DvzPrimitiveTopology topology = _visual_family_state(visual)->topology;
    uint64_t source_count = inputs->positions->item_count;
    ANN(inputs->normals);
    const float* normals = (const float*)inputs->normals->data;
    const float* texcoords = (const float*)inputs->texcoords->data;
    const DvzColor* colors = inputs->colors != NULL ? (const DvzColor*)inputs->colors->data : NULL;
    uint64_t primitive_count = vertex_count / prim_vertex_count;
    for (uint64_t prim = 0; prim < primitive_count; prim++)
    {
        for (uint32_t j = 0; j < prim_vertex_count; j++)
        {
            uint64_t source = 0;
            if (!_mesh_query_source_index(
                    visual, _mesh_query_draw_index(topology, prim, j), source_count, &source))
            {
                return false;
            }
            uint64_t dst = prim * prim_vertex_count + j;
            out_uv[dst][0] = texcoords[2 * source + 0];
            out_uv[dst][1] = texcoords[2 * source + 1];
            out_normal_alpha[4 * dst + 0] = normals[3 * source + 0];
            out_normal_alpha[4 * dst + 1] = normals[3 * source + 1];
            out_normal_alpha[4 * dst + 2] = normals[3 * source + 2];
            /* Same value as the RGBA8 UNORM vertex color alpha read by textured rendering. */
            out_normal_alpha[4 * dst + 3] =
                colors != NULL ? (float)colors[source].a / 255.0f : 1.0f;
        }
    }
    return true;
}



/**
 * Append the textured-mesh coverage uploads and fill the textured render metadata.
 *
 * Uploads the expanded texcoords and packed normal + vertex alpha, the full texture and the
 * material uniform, so the query shader evaluates texture x vertex x material alpha and the mask
 * cutoff exactly as textured rendering does.
 *
 * @param ctx build context
 * @param plan plan receiving the uploads
 * @param inputs textured query inputs
 * @param scratch query scratch receiving the expanded texcoords
 * @param vertex_count expanded query vertex count
 * @param topology expanded draw topology
 * @param metadata render metadata to complete
 * @return true when every upload was appended
 */
static bool _mesh_query_textured_uploads(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan, const DvzMeshQueryTextured* inputs,
    DvzSceneQueryScratch* scratch, uint64_t vertex_count, uint32_t topology,
    DvzFramePlanVisualMeta* metadata)
{
    ANN(ctx);
    ANN(plan);
    ANN(inputs);
    ANN(scratch);
    ANN(metadata);

    uint64_t uv_bytes = 0;
    uint64_t normal_alpha_bytes = 0;
    if (_dvz_mul_u64_overflows(vertex_count, sizeof(vec2), &uv_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, 4 * sizeof(float), &normal_alpha_bytes))
    {
        log_error("textured mesh query request buffer size overflow");
        return false;
    }
    if (!_dvz_scene_query_alloc(
            "mesh", (void**)&scratch->query_texcoords, vertex_count, sizeof(vec2)))
    {
        return false;
    }
    float* normal_alpha = (float*)dvz_calloc(vertex_count, 4 * sizeof(float));
    if (normal_alpha == NULL)
    {
        log_error("textured mesh query normal allocation failed");
        return false;
    }
    if (!_mesh_query_textured_expand(
            ctx->visual, inputs, vertex_count, topology, scratch->query_texcoords, normal_alpha))
    {
        log_error("textured mesh query attribute expansion failed");
        dvz_free(normal_alpha);
        return false;
    }

    char normal_id[DVZ_SCENE_LABEL_SIZE];
    char texcoords_id[DVZ_SCENE_LABEL_SIZE];
    char texture_id[DVZ_SCENE_LABEL_SIZE];
    char material_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "normal_alpha", normal_id, sizeof(normal_id));
    _dvz_scene_query_resource_id(ctx, "texcoords", texcoords_id, sizeof(texcoords_id));
    _dvz_scene_query_resource_id(ctx, "texture", texture_id, sizeof(texture_id));
    _dvz_scene_query_resource_id(ctx, "material", material_id, sizeof(material_id));

    /* The plan owns the packed normal buffer once its upload node exists. */
    if (!dvz_frame_plan_upload_bytes(
            plan, normal_id, 0, normal_alpha_bytes, "normal_alpha", normal_alpha))
    {
        dvz_free(normal_alpha);
        return false;
    }
    plan->nodes[plan->count - 1].u.upload.owned_data = normal_alpha;

    const DvzSampledField* field = inputs->field;
    DvzFramePlanUploadDesc texture_upload = dvz_frame_plan_upload_desc();
    texture_upload.resource_id = texture_id;
    texture_upload.byte_size = inputs->texture_bytes;
    texture_upload.data_tag = "texture";
    texture_upload.data = field->data;
    texture_upload.texture_format = inputs->texture_format;
    texture_upload.texture_bytes_per_texel = inputs->bytes_per_texel;
    texture_upload.texture_width = field->desc.width;
    texture_upload.texture_height = field->desc.height;
    texture_upload.texture_depth = 1;
    texture_upload.texture_alloc_width = field->desc.width;
    texture_upload.texture_alloc_height = field->desc.height;
    texture_upload.texture_alloc_depth = 1;

    bool ok = dvz_frame_plan_upload_bytes(
                  plan, texcoords_id, 0, uv_bytes, "texcoords", scratch->query_texcoords) &&
              dvz_frame_plan_upload_ex(plan, &texture_upload) &&
              dvz_frame_plan_upload_metadata(
                  plan, &(DvzFramePlanUploadMeta){
                            .kind = DVZ_FRAME_PLAN_RESOURCE_KIND_TEXTURE_2D,
                            .role = DVZ_FRAME_PLAN_RESOURCE_ROLE_TEXTURE,
                            .color_role = field->desc.color_role,
                            .visual_index = UINT32_MAX,
                            .buffer_index = UINT32_MAX,
                        }) &&
              dvz_frame_plan_upload_bytes(
                  plan, material_id, 0, sizeof(DvzSceneMaterialParams), "material_params",
                  &_visual_family_state(ctx->visual)->material_params);
    if (!ok)
        return false;
    DvzFramePlanNode* material = &plan->nodes[plan->count - 1];
    material->u.upload.buffer_usage =
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_UNIFORM;
    material->u.upload.item_stride = sizeof(DvzSceneMaterialParams);

    metadata->desc_kind = (uint32_t)_scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_MESH);
    metadata->image_nearest_sampler = _visual_family_state(ctx->visual)->image_nearest_sampler;
    dvz_strlcpy(metadata->normal_id, normal_id, sizeof(metadata->normal_id));
    dvz_strlcpy(metadata->texcoords_id, texcoords_id, sizeof(metadata->texcoords_id));
    dvz_strlcpy(metadata->texture_id, texture_id, sizeof(metadata->texture_id));
    dvz_strlcpy(metadata->material_id, material_id, sizeof(metadata->material_id));
    return true;
}



/**
 * Build a mesh-family r32uint item or face query plan.
 *
 * @param ctx build context
 * @param out_plan output query plan
 * @return true when the plan was assembled
 */
static bool _mesh_query_build(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* out_plan)
{
    ANN(ctx);
    ANN(ctx->figure);
    ANN(ctx->panel);
    ANN(ctx->visual);
    ANN(ctx->pending);
    ANN(out_plan);

    DvzSceneTargetKind target = ctx->pending->request.target;
    if (target == DVZ_SCENE_TARGET_NONE || target == DVZ_SCENE_TARGET_OBJECT)
        target = DVZ_SCENE_TARGET_ITEM;
    if (!_mesh_query_supports_profile(ctx, ctx->profile))
        return false;
    const bool with_depth = ctx->profile == DVZ_QUERY_PROFILE_U64_RG32;
    const uint32_t payload_size = with_depth ? 2 * sizeof(uint32_t) : sizeof(uint32_t);
    const uint32_t payload_format = with_depth ? DVZ_FORMAT_R32G32_UINT : DVZ_FORMAT_R32_UINT;

    if (!_mesh_query_inputs_supported(ctx->visual))
        return false;

    uint64_t versions[DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT] = {0};
    if (!_mesh_query_static_versions(ctx->visual, versions))
        return false;
    bool owned = _dvz_scene_query_plan_owned(ctx);
    /* Textured meshes evaluate their rendered coverage (D03); their per-request texture and
     * attribute uploads are outside the retained geometry cache, so they always upload. An
     * unavailable textured coverage keeps the geometry draw so the visual still owns its depth;
     * decode turns any frontmost token into an explicit unsupported result. */
    DvzMeshQueryTextured textured_inputs = {0};
    bool textured = _mesh_query_textured_inputs(ctx->visual, &textured_inputs, NULL) ==
                    DVZ_MESH_QUERY_COVERAGE_TEXTURED;
    /* Scaled positions depend on the attachment's coordinate chain, not only on the retained
     * revisions, so they are never served from (or recorded as) the retained cache: another
     * attachment of the visual, or a domain change, must not reuse them. */
    const bool scaled = _scene_query_attach_scaled(ctx->panel, ctx->visual, ctx->attach);
    bool include_static_uploads =
        !owned || textured || scaled ||
        _mesh_query_needs_static_upload(ctx->executor, ctx->visual, versions);

    // Encoded face tokens depend on the preceding contributions as well as geometry.
    // Mutable item-state alpha is outside the static version vector.
    if (!owned && !textured && !scaled && ctx->identity->retained_geometry != NULL &&
        !_scene_query_has_item_state(ctx->visual))
    {
        for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
            out_plan->static_cache_keys[k] = versions[k];
        include_static_uploads = !_dvz_scene_query_reuse_geometry(ctx, out_plan);
    }

    uint64_t vertex_count = 0;
    uint32_t topology = 0;
    if (!_scene_query_mesh_target_geometry_info(
            "mesh", ctx->visual, target, &vertex_count, &topology))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }
    if (include_static_uploads)
    {
        const DvzVisualAttr* positions = NULL;
        if (!_dvz_scene_query_dense_attr(ctx->visual, "position", sizeof(vec3), &positions) ||
            !_scene_query_color_alpha(
                ctx->visual, positions->item_count,
                _scene_visual_has_dense_attr(ctx->visual, "normal"),
                &out_plan->scratch.query_alpha))
            return false;
        uint64_t uploaded_vertex_count = 0;
        uint32_t uploaded_topology = 0;
        if (
            !_scene_query_mesh_target_geometry(
                "mesh", ctx->visual, target, &out_plan->scratch, &uploaded_vertex_count,
                &uploaded_topology) ||
            uploaded_vertex_count != vertex_count || uploaded_topology != topology)
        {
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
        _scene_query_primitive_validity(
            ctx->visual, _mesh_query_base_vertex_count(ctx->visual, vertex_count), topology,
            out_plan->scratch.query_ids, vertex_count);
        if (!_dvz_scene_query_encode_ids(ctx, out_plan->scratch.query_ids, vertex_count))
        {
            log_error("mesh query identity token range overflow");
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
    }

    /* Untextured meshes carry the encoded token with the effective alpha; the textured query
     * stage reads plain tokens and evaluates alpha per fragment. */
    if (include_static_uploads && !textured)
    {
        out_plan->scratch.query_identity =
            dvz_calloc(vertex_count, sizeof(DvzSceneQueryIdPayload));
        if (out_plan->scratch.query_identity == NULL)
        {
            _scene_query_scratch_destroy(&out_plan->scratch);
            return false;
        }
        for (uint64_t i = 0; i < vertex_count; i++)
        {
            out_plan->scratch.query_identity[i].id = out_plan->scratch.query_ids[i];
            out_plan->scratch.query_identity[i].alpha = out_plan->scratch.query_alpha[i];
        }
    }

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    if (!_mesh_query_target_extent(ctx->figure, ctx->panel, &target_width, &target_height))
    {
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    bool clipped = !textured && _scene_visual_has_dense_attr(ctx->visual, "fragment_clip");
    uint64_t clip_bytes = clipped ? vertex_count * sizeof(vec2) : 0;
    uint64_t position_bytes = 0;
    uint64_t id_bytes = 0;
    size_t id_stride = textured ? sizeof(uint32_t) : sizeof(DvzSceneQueryIdPayload);
    if (_dvz_mul_u64_overflows(vertex_count, sizeof(vec3), &position_bytes) ||
        _dvz_mul_u64_overflows(vertex_count, id_stride, &id_bytes))
    {
        log_error("mesh query request buffer size overflow");
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    char position_id[DVZ_SCENE_LABEL_SIZE];
    char id_id[DVZ_SCENE_LABEL_SIZE];
    char clip_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(ctx, "position", position_id, sizeof(position_id));
    _dvz_scene_query_resource_id(ctx, "id", id_id, sizeof(id_id));
    _dvz_scene_query_resource_id(ctx, "fragment_clip", clip_id, sizeof(clip_id));

    DvzFramePlan* plan = _dvz_scene_query_plan_open(ctx, "figure.query.mesh");
    out_plan->scratch.plan = owned ? plan : NULL;
    // Nonlinear axes: the query draws the attachment's scaled geometry, like the render.
    bool ok = plan != NULL &&
              _scene_query_scale_inplace(
                  ctx->panel, ctx->visual, ctx->attach, (float*)out_plan->scratch.query_positions,
                  position_bytes / sizeof(vec3), 3);
    if (include_static_uploads)
    {
        DvzFramePlanUploadDesc position_upload = dvz_frame_plan_upload_desc();
        position_upload.resource_id = position_id;
        position_upload.byte_size = position_bytes;
        position_upload.data_tag = "position";
        position_upload.data = out_plan->scratch.query_positions;
        position_upload.topology = topology;
        ok = ok && dvz_frame_plan_upload_ex(plan, &position_upload);
        if (textured)
            ok = ok && dvz_frame_plan_upload_bytes(
                           plan, id_id, 0, id_bytes, "query_id", out_plan->scratch.query_ids);
        else
            ok = ok && dvz_frame_plan_upload_bytes(
                           plan, id_id, 0, id_bytes, "query_id", out_plan->scratch.query_identity);
        if (clipped)
            ok = ok && dvz_frame_plan_upload_bytes(
                           plan, clip_id, 0, clip_bytes, "fragment_clip",
                           out_plan->scratch.query_fragment_clip);
        if (owned && !textured && scaled)
        {
            // The retained resources now hold scaled rows: invalidate the unscaled entry.
            out_plan->mark_static_cache_uploaded = true;
            out_plan->static_cache_family = DVZ_SCENE_VISUAL_FAMILY_NONE;
            out_plan->static_cache_visual = ctx->visual;
            out_plan->static_cache_key_count = 0;
        }
        else if (owned && !textured)
        {
            out_plan->mark_static_cache_uploaded = true;
            out_plan->static_cache_family = DVZ_SCENE_VISUAL_FAMILY_MESH;
            out_plan->static_cache_visual = ctx->visual;
            out_plan->static_cache_key_count = DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT;
            for (uint32_t i = 0; i < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; i++)
                out_plan->static_cache_keys[i] = versions[i];
        }
    }

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    metadata.visual_type = (uint32_t)DVZ_VISUAL_TYPE_MESH;
    metadata.renderable_kind = (uint32_t)DVZ_RENDERABLE_INDEXED_MESH;
    metadata.desc_kind = (uint32_t)_scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PRIMITIVE);
    metadata.topology = topology;
    metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
    metadata.query_explicit_ids = true;
    metadata.depth_test_enabled = ctx->visual->depth_test_enabled;
    metadata.depth_compare_op = ctx->visual->depth_compare_op;
    metadata.vertex_count = (uint32_t)vertex_count;
    dvz_strlcpy(metadata.position_id, position_id, sizeof(metadata.position_id));
    dvz_strlcpy(metadata.color_id, id_id, sizeof(metadata.color_id));
    if (clipped)
        dvz_strlcpy(metadata.fragment_clip_id, clip_id, sizeof(metadata.fragment_clip_id));
    if (textured)
    {
        metadata.query_explicit_ids = false;
        ok = ok && _mesh_query_textured_uploads(
                       ctx, plan, &textured_inputs, &out_plan->scratch, vertex_count, topology,
                       &metadata);
    }

    ok = ok && _dvz_scene_query_plan_close_format(
                   ctx, plan, &metadata, target_width, target_height, payload_format);
    if (!ok)
    {
        log_error(
            "mesh query request %" PRIu64 " failed to assemble the GPU readback plan",
            ctx->pending->request.request_id);
        _scene_query_scratch_destroy(&out_plan->scratch);
        return false;
    }

    out_plan->target_width = target_width;
    out_plan->target_height = target_height;
    out_plan->format = payload_format;
    out_plan->byte_size = payload_size;
    out_plan->derived_vertex_count = vertex_count;
    out_plan->static_upload_bytes = include_static_uploads ? position_bytes + id_bytes + clip_bytes : 0;
    out_plan->retained_resource_bytes = position_bytes + id_bytes + clip_bytes;
    return true;
}



/**
 * Decode a mesh-family r32uint item or face query payload.
 *
 * @param ctx decode context
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
static bool _mesh_query_decode(
    const DvzSceneQueryDecodeContext* ctx, DvzQueryResult* out_result)
{
    ANN(ctx);
    ANN(ctx->build);
    ANN(ctx->bytes);
    ANN(out_result);
    DvzSceneTargetKind target = ctx->build->pending->request.target;
    if (target == DVZ_SCENE_TARGET_NONE || target == DVZ_SCENE_TARGET_OBJECT)
        target = DVZ_SCENE_TARGET_ITEM;

    /* The build drew the geometry of a textured mesh whose coverage it could not evaluate. A
     * frontmost fragment may lie over a transparent texel, so it fails closed (D03/D04). */
    DvzMeshQueryTextured inputs = {0};
    const char* reason = NULL;
    uint32_t token = 0;
    if (ctx->byte_size >= sizeof(token))
        dvz_memcpy(&token, sizeof(token), ctx->bytes, sizeof(token));
    if (token != 0 && _mesh_query_textured_inputs(ctx->build->visual, &inputs, &reason) ==
                          DVZ_MESH_QUERY_COVERAGE_UNAVAILABLE)
    {
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        out_result->hit = false;
        out_result->visual_id =
            _scene_visual_public_id(ctx->build->figure->scene, ctx->build->visual);
        out_result->visual_family = DVZ_SCENE_VISUAL_FAMILY_MESH;
        log_warn(
            "mesh query request %" PRIu64 " on visual %" PRIu64
            " cannot evaluate textured coverage: %s; returning an unsupported result instead of a "
            "geometry-only hit",
            ctx->build->pending->request.request_id, out_result->visual_id,
            reason != NULL ? reason : "unknown reason");
        return true;
    }
    bool terminal = _dvz_scene_query_decode_target_id(
        ctx, DVZ_SCENE_VISUAL_FAMILY_MESH, target, out_result);
    if (!terminal || !out_result->hit || ctx->build->profile != DVZ_QUERY_PROFILE_U64_RG32)
        return terminal;
    if (ctx->byte_size < 2 * sizeof(uint32_t))
    {
        out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        return true;
    }
    float depth = 0;
    dvz_memcpy(&depth, sizeof(depth), ctx->bytes + sizeof(uint32_t), sizeof(depth));
    if (!isfinite(depth) || depth < 0.0f || depth > 1.0f)
    {
        out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        return true;
    }
    // The second GPU word is normalized fragment depth, not eye-space distance.
    out_result->has_depth = true;
    out_result->depth = depth;
    return true;
}



/**
 * Complete mesh-family readout fields after decode.
 *
 * @param ctx readout context
 * @param result query result
 * @return true when readout succeeded
 */
static bool _mesh_query_readout(
    const DvzSceneQueryReadoutContext* ctx, DvzQueryResult* result)
{
    ANN(ctx);
    ANN(result);
    result->value_kind = DVZ_QUERY_VALUE_NONE;
    return true;
}



/**
 * Return whether mesh fragments are scaled by the material alpha.
 *
 * Untextured meshes evaluate the material only in their lit stage, selected by normals; unlit
 * item-state decoration uploads material parameters without applying material alpha.
 *
 * @param visual retained mesh visual
 * @return false when material opacity cannot hide the mesh fragments
 */
static bool _mesh_query_material_alpha_applies(const DvzVisual* visual)
{
    return _visual_family_state(visual)->field != NULL ||
           _scene_visual_has_dense_attr(visual, "normal");
}



/**
 * Diagnose mesh queries whose coverage or geometry inputs are unsupported.
 *
 * @param visual retained visual
 * @param request query request
 * @param out_status explicit failure status
 * @return whether the request is unsupported
 */
static bool _mesh_query_reject_sampled(
    const DvzVisual* visual, const DvzQueryRequest* request, DvzQueryStatus* out_status)
{
    (void)request;
    if (_mesh_query_inputs_supported(visual))
        return false;
    *out_status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the number of identities exposed by a mesh query target.
 *
 * @param visual retained mesh visual
 * @param target query target
 * @param out_count output identity count
 * @return true when the target and mesh topology define a valid count
 */
bool _scene_mesh_visual_query_target_count(
    const DvzVisual* visual, DvzSceneTargetKind target, uint32_t* out_count)
{
    ANN(visual);
    ANN(out_count);
    if (target != DVZ_SCENE_TARGET_FACE || _visual_family_state(visual) == NULL ||
        _visual_family_state(visual)->topology != DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
    {
        return false;
    }

    uint64_t element_count = 0;
    const DvzSceneBuffer* buffer = _visual_family_state(visual)->buffer;
    if (buffer != NULL && buffer->desc.byte_size == 0)
    {
        /* A bound index buffer whose logical payload is empty has no faces. */
        *out_count = 0;
        return true;
    }
    if (buffer != NULL && buffer->data != NULL && buffer->desc.byte_size > 0)
    {
        uint32_t stride = buffer->desc.stride;
        if ((stride != sizeof(uint16_t) && stride != sizeof(uint32_t)) ||
            buffer->desc.byte_size % stride != 0)
        {
            return false;
        }
        element_count = buffer->desc.byte_size / stride;
    }
    else
    {
        const DvzVisualAttr* position = NULL;
        if (!_dvz_scene_query_dense_attr(visual, "position", sizeof(vec3), &position))
        {
            *out_count = 0;
            return true;
        }
        element_count = position->item_count;
    }
    if (element_count % 3 != 0 || element_count / 3 > UINT32_MAX)
        return false;
    *out_count = (uint32_t)(element_count / 3);
    return true;
}

/**
 * Return mesh visual query operations.
 *
 * @return query operation table
 */
const DvzSceneQueryFamilyOps* _dvz_scene_query_mesh_ops(void)
{
    static const DvzSceneQueryFamilyOps ops = {
        .name = "mesh",
        .family = DVZ_SCENE_VISUAL_FAMILY_MESH,
        .eligible = _mesh_query_eligible,
        .navigation_depth_eligible = _mesh_query_navigation_depth_eligible,
        .supports_profile = _mesh_query_supports_profile,
        .build = _mesh_query_build,
        .decode = _mesh_query_decode,
        .reject_unsupported = _mesh_query_reject_sampled,
        .readout = _mesh_query_readout,
        /* Textured meshes contribute their rendered coverage: the textured query shader
         * evaluates texture x vertex x material alpha and the mask cutoff, in both standalone
         * and identity plans. Unevaluable textured coverage fails closed at decode. */
        .identity_supported = _mesh_query_inputs_supported,
        .material_alpha_applies = _mesh_query_material_alpha_applies,
    };
    return &ops;
}
