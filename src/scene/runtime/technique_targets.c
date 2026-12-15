/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene FramePlan runtime technique targets */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <vulkan/vulkan_core.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_frame_plan_runtime_internal.h"
#include "_frame_plan_runtime_upload.h"
#include "_render_pass.h"
#include "_scene.h"
#include "_scene_common_bindings.h"
#include "_scene_resource_key.h"
#include "_scene_shader_abi.h"
#include "_shader_registry.h"
#include "_technique.h"
#include "_visual_pipeline.h"
#include "_vk_utils.h"
#include "datoviz/drp2.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "frame_plan/internal.h"
#include "render_contract/render_contract.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

static const char PRESENTATION_VERTEX_GLSL[] =
    "#version 450\n"
    "void main()\n"
    "{\n"
    "    vec2 p[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));\n"
    "    vec2 position = p[gl_VertexIndex];\n"
    "    gl_Position = vec4(position, 0, 1);\n"
    "}\n";

static const char PRESENTATION_FRAGMENT_GLSL[] =
    "#version 450\n"
    "layout(set = 0, binding = 0) uniform texture2D sourceTex;\n"
    "layout(set = 0, binding = 1) uniform sampler samp;\n"
    "layout(set = 0, binding = 2) uniform PresentationMapping { vec4 sourceRect; vec4 targetRect; "
    "};\n"
    "layout(location = 0) out vec4 outColor;\n"
    "void main()\n"
    "{\n"
    "    ivec2 extent = textureSize(sampler2D(sourceTex, samp), 0);\n"
    "    vec2 localPixel = sourceRect.xy + (gl_FragCoord.xy - targetRect.xy) * "
    "(sourceRect.zw / targetRect.zw);\n"
    "    ivec2 lo = clamp(ivec2(floor(sourceRect.xy)), ivec2(0), extent - ivec2(1));\n"
    "    ivec2 hi = clamp(ivec2(ceil(sourceRect.xy + sourceRect.zw)) - ivec2(1), lo, "
    "extent - ivec2(1));\n"
    "    ivec2 p = clamp(ivec2(floor(localPixel)), lo, hi);\n"
    "    outColor = texelFetch(sampler2D(sourceTex, samp), p, 0);\n"
    "}\n";

static const char PRESENTATION_ENCODE_FRAGMENT_GLSL[] =
    "#version 450\n"
    "layout(set = 0, binding = 0) uniform texture2D sourceTex;\n"
    "layout(set = 0, binding = 1) uniform sampler samp;\n"
    "layout(set = 0, binding = 2) uniform PresentationMapping { vec4 sourceRect; vec4 targetRect; "
    "};\n"
    "layout(location = 0) out vec4 outColor;\n"
    "vec3 linearToSrgb(vec3 value)\n"
    "{\n"
    "    vec3 clipped = clamp(value, 0.0, 1.0);\n"
    "    vec3 lo = 12.92 * clipped;\n"
    "    vec3 hi = 1.055 * pow(clipped, vec3(1.0 / 2.4)) - 0.055;\n"
    "    return mix(hi, lo, lessThanEqual(clipped, vec3(0.0031308)));\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    ivec2 extent = textureSize(sampler2D(sourceTex, samp), 0);\n"
    "    vec2 localPixel = sourceRect.xy + (gl_FragCoord.xy - targetRect.xy) * "
    "(sourceRect.zw / targetRect.zw);\n"
    "    ivec2 lo = clamp(ivec2(floor(sourceRect.xy)), ivec2(0), extent - ivec2(1));\n"
    "    ivec2 hi = clamp(ivec2(ceil(sourceRect.xy + sourceRect.zw)) - ivec2(1), lo, "
    "extent - ivec2(1));\n"
    "    ivec2 p = clamp(ivec2(floor(localPixel)), lo, hi);\n"
    "    vec4 color = texelFetch(sampler2D(sourceTex, samp), p, 0);\n"
    "    outColor = vec4(linearToSrgb(color.rgb), clamp(color.a, 0.0, 1.0));\n"
    "}\n";

static const char PRESENTATION_VERTEX_WGSL[] =
    "struct VertexOutput {\n"
    "    @builtin(position) position: vec4f,\n"
    "};\n"
    "@vertex fn main(@builtin(vertex_index) index: u32) -> VertexOutput {\n"
    "    var p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), "
    "vec2f(-1.0, 3.0));\n"
    "    var out: VertexOutput;\n"
    "    out.position = vec4f(p[index], 0.0, 1.0);\n"
    "    return out;\n"
    "}\n";

static const char PRESENTATION_FRAGMENT_WGSL[] =
    "@group(0) @binding(0) var source_tex: texture_2d<f32>;\n"
    "@group(0) @binding(1) var samp: sampler;\n"
    "struct PresentationMapping { source_rect: vec4f, target_rect: vec4f };\n"
    "@group(0) @binding(2) var<uniform> presentation: PresentationMapping;\n"
    "@fragment fn main(@builtin(position) frag_coord: vec4f) -> @location(0) vec4f {\n"
    "    let extent = vec2i(textureDimensions(source_tex));\n"
    "    let source_rect = presentation.source_rect;\n"
    "    let target_rect = presentation.target_rect;\n"
    "    let local_pixel = source_rect.xy + (frag_coord.xy - target_rect.xy) * "
    "(source_rect.zw / target_rect.zw);\n"
    "    let lo = clamp(vec2i(floor(source_rect.xy)), vec2i(0), extent - vec2i(1));\n"
    "    let hi = clamp(vec2i(ceil(source_rect.xy + source_rect.zw)) - vec2i(1), lo, "
    "extent - vec2i(1));\n"
    "    let p = clamp(vec2i(floor(local_pixel)), lo, hi);\n"
    "    return textureLoad(source_tex, p, 0);\n"
    "}\n";

static const char PRESENTATION_ENCODE_FRAGMENT_WGSL[] =
    "@group(0) @binding(0) var source_tex: texture_2d<f32>;\n"
    "@group(0) @binding(1) var samp: sampler;\n"
    "struct PresentationMapping { source_rect: vec4f, target_rect: vec4f };\n"
    "@group(0) @binding(2) var<uniform> presentation: PresentationMapping;\n"
    "fn linear_to_srgb(value: vec3f) -> vec3f {\n"
    "    let clipped = clamp(value, vec3f(0.0), vec3f(1.0));\n"
    "    let lo = vec3f(12.92) * clipped;\n"
    "    let hi = vec3f(1.055) * pow(clipped, vec3f(1.0 / 2.4)) - vec3f(0.055);\n"
    "    return select(hi, lo, clipped <= vec3f(0.0031308));\n"
    "}\n"
    "@fragment fn main(@builtin(position) frag_coord: vec4f) -> @location(0) vec4f {\n"
    "    let extent = vec2i(textureDimensions(source_tex));\n"
    "    let source_rect = presentation.source_rect;\n"
    "    let target_rect = presentation.target_rect;\n"
    "    let local_pixel = source_rect.xy + (frag_coord.xy - target_rect.xy) * "
    "(source_rect.zw / target_rect.zw);\n"
    "    let lo = clamp(vec2i(floor(source_rect.xy)), vec2i(0), extent - vec2i(1));\n"
    "    let hi = clamp(vec2i(ceil(source_rect.xy + source_rect.zw)) - vec2i(1), lo, "
    "extent - vec2i(1));\n"
    "    let p = clamp(vec2i(floor(local_pixel)), lo, hi);\n"
    "    let color = textureLoad(source_tex, p, 0);\n"
    "    return vec4f(linear_to_srgb(color.rgb), clamp(color.a, 0.0, 1.0));\n"
    "}\n";

/**
 * Emit a builtin technique shader: WGSL source for WebGPU, precompiled SPIR-V or GLSL otherwise.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param spirv_key the embedded SPIR-V resource key
 * @param wgsl the WGSL source
 * @param glsl the GLSL fallback source
 * @param cfg the emission config
 * @return whether the command was appended
 */
static bool _emit_shader_spirv_wgsl(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* wgsl, const char* glsl, const DvzFramePlanEmitConfig* cfg)
{
    if (cfg == NULL || cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL)
        return _emit_shader_spirv(stream, id, stage, spirv_key, glsl, cfg);
    return _emit_shader(stream, id, stage, wgsl, glsl, cfg);
}

static bool _create_pipeline_with_layout(
    DvzDrp2CommandStream* stream, uint64_t id, uint64_t vertex_shader_module_id,
    uint64_t fragment_shader_module_id, uint64_t bind_group_layout_id)
{
    uint64_t layouts[1] = {bind_group_layout_id};
    DvzDrp2RenderPipelineDesc desc = dvz_drp2_render_pipeline_desc();
    desc.id = id;
    desc.vertex_shader_module_id = vertex_shader_module_id;
    desc.fragment_shader_module_id = fragment_shader_module_id;
    desc.bind_group_layout_count = 1;
    desc.bind_group_layout_ids = layouts;
    return dvz_drp2_stream_create_render_pipeline(stream, &desc);
}



/**
 * Resolve a typed auxiliary upload binding to its live runtime buffer.
 *
 * @param emitter persistent emitter resource registry
 * @param plan source FramePlan
 * @param pass typed graph pass
 * @param cfg optional scoped emission configuration
 * @param kind auxiliary resource kind
 * @return live buffer resource, or NULL when unavailable
 */
static ResourceId* _auxiliary_buffer_resource(
    DvzFramePlanEmitter* emitter, const DvzFramePlan* plan, const DvzFrameGraphPass* pass,
    const DvzFramePlanEmitConfig* cfg, DvzSceneAuxiliaryKind kind)
{
    ANN(emitter);
    ANN(plan);
    const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, pass);
    if (resolved == NULL)
        return NULL;
    for (uint32_t i = 0; i < resolved->auxiliary_binding_count; i++)
    {
        const DvzSceneAuxiliaryBinding* binding = &resolved->auxiliary_bindings[i];
        if (binding->kind != kind || binding->upload_node_index >= plan->count)
            continue;
        const DvzFramePlanNode* upload = &plan->nodes[binding->upload_node_index];
        if (upload->type != DVZ_FRAME_PLAN_NODE_UPLOAD)
            return NULL;
        char scoped_key[DVZ_SCENE_LABEL_SIZE];
        _runtime_scope_key(cfg, upload->u.upload.resource_id, scoped_key, sizeof(scoped_key));
        ResourceId* resource = _resource_find(&emitter->resources, scoped_key);
        return resource != NULL
                   ? resource
                   : _resource_find(&emitter->resources, upload->u.upload.resource_id);
    }
    return NULL;
}



/**
 * Return whether product presentation must encode linear color to sRGB itself.
 *
 * Transparent output defers encoding to the single final normalization pass.
 *
 * @param cfg the emission configuration
 * @return whether the presentation shader encodes
 */
static bool _presentation_needs_encode(const DvzFramePlanEmitConfig* cfg)
{
    return cfg != NULL && (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) == 0 &&
           cfg->external_color_target &&
           cfg->color_pipeline != DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND &&
           dvz_format_requires_final_srgb_encode((VkFormat)cfg->color_target_format);
}



/**
 * Prepare the product-specific multisample surface-record resolve.
 *
 * @param emitter persistent emitter
 * @param stream destination DRP2 command stream
 * @param plan source FramePlan
 * @param render surface-resolve render node
 * @param cfg optional frame-plan emit configuration
 * @param graph_targets live graph resource mappings
 * @param out output surface-resolve runtime
 * @return whether all sampled inputs, outputs, and pipeline state were prepared
 */
bool _emitter_prepare_surface_resolve_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    const DvzFrameGraphPass* pass = _graph_pass_for_render(plan, render);
    if (pass == NULL || pass->read_count != 3 || pass->color_attachment_count != 3)
        return false;

    const uint32_t fallback_formats[3] = {
        DVZ_FORMAT_R32_SFLOAT,
        DVZ_FORMAT_R16G16B16A16_SFLOAT,
        DVZ_FORMAT_R8_UNORM,
    };
    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);

    uint64_t sampled_ids[3] = {0};
    bool ok = true;
    for (uint32_t i = 0; ok && i < 3; i++)
    {
        const DvzFrameGraphResource* resource =
            _graph_resource_by_id(plan, pass->reads[i].resource_id);
        if (resource == NULL || _graph_resource_lowered_sample_count(emitter, resource) <= 1)
            return false;
        ok = _graph_resolve_texture_2d(
            emitter, stream, plan, cfg, resource, width, height, fallback_formats[i],
            &sampled_ids[i]);
        ok = ok && _graph_runtime_targets_add(graph_targets, resource->id, sampled_ids[i]);
    }
    ok =
        ok && _graph_prepare_render_color_targets(emitter, stream, plan, pass, cfg, graph_targets);
    if (!ok)
        return false;

    bool is_new = false;
    uint64_t bgl_id = _obj_id(emitter, "_bgl_surface_resolve", &is_new);
    if (bgl_id == 0)
        return false;
    if (is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            entries[i].binding = i;
            entries[i].binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE;
            entries[i].visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT;
            entries[i].access = DVZ_DRP2_BINDING_ACCESS_READ;
        }
        ok = dvz_drp2_stream_create_bind_group_layout_entries(stream, bgl_id, 3, entries);
    }

    char bg_key[128] = {0};
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_surface_resolve_%" PRIu64 "_%" PRIu64 "_%" PRIu64,
        sampled_ids[0], sampled_ids[1], sampled_ids[2]);
    uint64_t bg_id = _emitter_bind_group_id(
        emitter, bg_key, _emitter_bind_group_fingerprint(emitter, sampled_ids, 3), &is_new);
    if (bg_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupEntry entries[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            entries[i].binding = i;
            entries[i].binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE;
            entries[i].resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE;
            entries[i].resource_id = sampled_ids[i];
        }
        ok = dvz_drp2_stream_create_bind_group_entries(stream, bg_id, bgl_id, 3, entries);
    }

    const char* fmt = _shader_format_tag(cfg);
    char vs_key[40] = {0};
    char fs_key[40] = {0};
    char pipe_key[56] = {0};
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_surface_resolve%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_surface_resolve%s", fmt);
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_surface_resolve%s", fmt);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = _emit_shader_spirv(
            stream, vs_id, "VERTEX", "fullscreen_vert",
            _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_SURFACE_RESOLVE, false), cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = _emit_shader_spirv(
            stream, fs_id, "FRAGMENT", "surface_resolve_frag",
            _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_SURFACE_RESOLVE, true), cfg);

    uint64_t pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (pipeline_id == 0)
        return false;
    if (ok && is_new)
    {
        ok = _create_pipeline_with_layout(stream, pipeline_id, vs_id, fs_id, bgl_id);
        for (uint32_t i = 0; ok && i < 3; i++)
            ok = dvz_drp2_stream_pipeline_set_color_target(stream, i, fallback_formats[i]);
    }

    *out = (SceneWorkRuntime){
        .render = render,
        .provider = DVZ_SCENE_WORK_PROVIDER_SURFACE_RESOLVE,
        .depth_id = sampled_ids[0],
        .normal_id = sampled_ids[1],
        .coverage_id = sampled_ids[2],
        .pipeline_id = pipeline_id,
        .bind_group_layout_id = bgl_id,
        .bind_group_id = bg_id,
    };
    return ok;
}



/**
 * Prepare the explicit panel-local scene-color presentation boundary.
 *
 * @param emitter persistent emitter
 * @param stream destination DRP2 command stream
 * @param plan source FramePlan
 * @param render presentation render node
 * @param cfg optional frame-plan emit configuration
 * @param graph_targets live graph resource mappings
 * @param out output presentation runtime
 * @return whether the local source and fullscreen pipeline were prepared
 */
bool _emitter_prepare_presentation_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    const DvzFrameGraphPass* pass = _graph_pass_for_render(plan, render);
    if (pass == NULL || pass->read_count != 1 || pass->color_attachment_count != 1)
        return false;
    const DvzFrameGraphResource* source = _graph_resource_by_id(plan, pass->reads[0].resource_id);
    if (source == NULL || source->kind != DVZ_FRAME_GRAPH_RESOURCE_TEXTURE)
        return false;

    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);
    uint64_t source_id = 0;
    bool ok = _graph_resolve_texture_2d(
        emitter, stream, plan, cfg, source, width, height,
        _render_pass_scene_color_target_format(cfg), &source_id);
    ok = ok && source_id != 0 && _graph_runtime_targets_add(graph_targets, source->id, source_id);
    if (!ok)
        return false;

    bool is_new = false;
    uint64_t sampler_id = _obj_id(emitter, "_sampler_presentation", &is_new);
    if (sampler_id == 0)
        return false;
    if (is_new)
        ok = dvz_drp2_stream_create_sampler(stream, sampler_id);

    // The source content is the global PANEL expressed through the source product placement;
    // the destination is the same PANEL in the presentation attachment. Allocation padding is
    // outside both rectangles.
    DvzSceneRasterPlacement source_placement = {0};
    if (!_graph_resource_placement(plan, source, render, cfg, &source_placement))
        return false;
    const DvzSceneRasterTarget destination =
        _scene_frame_plan_raster_target(plan, pass, render, cfg);
    float mapping[8] = {0};
    const bool present_draw = _scene_raster_presentation_mapping(
        _render_desc_framebuffer_rect(&render->u.render.desc, cfg), source_placement, destination,
        &mapping[0], &mapping[4]);
    char params_key[96];
    dvz_snprintf(
        params_key, sizeof(params_key), "_buf_presentation_mapping_%s", render->u.render.panel_id);
    uint64_t params_id = _obj_id(emitter, params_key, &is_new);
    if (params_id == 0)
        return false;
    uint32_t params_usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
                            DVZ_DRP2_BUFFER_USAGE_COPY_DST;
    if (ok && is_new)
        ok = dvz_drp2_stream_create_buffer(stream, params_id, sizeof(mapping), params_usage);
    if (ok)
        ok = dvz_drp2_stream_write_buffer_bytes(
            stream, params_id, 0, sizeof(mapping), mapping);

    uint64_t bgl_id = _obj_id(emitter, "_bgl_presentation", &is_new);
    if (bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[3] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = dvz_drp2_stream_create_bind_group_layout_entries(stream, bgl_id, 3, entries);
    }

    char bg_key[144];
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_presentation_%" PRIu64 "_%" PRIu64 "_%" PRIu64, source_id,
        sampler_id, params_id);
    // A resize recreates the source texture under the same id, which drops dependent bind groups.
    const uint64_t bound_ids[3] = {source_id, sampler_id, params_id};
    uint64_t bg_id = _emitter_bind_group_id(
        emitter, bg_key, _emitter_bind_group_fingerprint(emitter, bound_ids, 3), &is_new);
    if (bg_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupEntry entries[3] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = source_id,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                .resource_id = sampler_id,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                .resource_id = params_id,
                .offset = 0,
                .size = sizeof(mapping),
            },
        };
        ok = dvz_drp2_stream_create_bind_group_entries(stream, bg_id, bgl_id, 3, entries);
    }

    const bool encode = _presentation_needs_encode(cfg);
    const char* fmt = _shader_format_tag(cfg);
    // Transparent presentation writes the associated working target, not the destination.
    uint32_t target_format = cfg != NULL && cfg->color_target_format != 0
                                 ? cfg->color_target_format
                                 : DVZ_FORMAT_R8G8B8A8_UNORM;
    if (cfg != NULL && (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0)
        target_format = _render_pass_scene_color_target_format(cfg);
    char vs_key[40];
    char fs_key[48];
    char pipe_key[80];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_presentation%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_presentation_%s%s", encode ? "encode" : "copy", fmt);
    dvz_snprintf(
        pipe_key, sizeof(pipe_key), "_pipe_presentation_%s%s_%u", encode ? "encode" : "copy", fmt,
        target_format);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = _emit_shader(
            stream, vs_id, "VERTEX", PRESENTATION_VERTEX_WGSL, PRESENTATION_VERTEX_GLSL, cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = _emit_shader(
            stream, fs_id, "FRAGMENT",
            encode ? PRESENTATION_ENCODE_FRAGMENT_WGSL : PRESENTATION_FRAGMENT_WGSL,
            encode ? PRESENTATION_ENCODE_FRAGMENT_GLSL : PRESENTATION_FRAGMENT_GLSL, cfg);

    uint64_t pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (pipeline_id == 0)
        return false;
    if (ok && is_new)
        ok = _create_pipeline_with_layout(stream, pipeline_id, vs_id, fs_id, bgl_id) &&
             dvz_drp2_stream_pipeline_set_color_target(stream, 0, target_format);

    *out = (SceneWorkRuntime){
        .render = render,
        .provider = DVZ_SCENE_WORK_PROVIDER_PRESENTATION,
        .color_id = source_id,
        .params_id = params_id,
        .sampler_id = sampler_id,
        .pipeline_id = pipeline_id,
        .bind_group_layout_id = bgl_id,
        .bind_group_id = bg_id,
        .present_rect = {mapping[4], mapping[5], mapping[6], mapping[7]},
        .present_draw = present_draw,
    };
    return ok;
}



/**
 * Prepare graph-declared EDL targets and resolve resources for one panel.
 *
 * @param emitter the persistent emitter
 * @param stream destination DRP2 command stream
 * @param plan the FramePlan
 * @param render the EDL resolve render node
 * @param cfg optional frame-plan emit configuration
 * @param out output EDL target ids
 * @return whether all declared targets and resolve resources were prepared
 */
bool _emitter_prepare_edl_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    const DvzFrameGraphPass* pass = _graph_pass_for_render(plan, render);
    if (pass == NULL || pass->read_count < 2)
        return false;

    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);

    const DvzFrameGraphResource* color_resource =
        _graph_resource_by_id(plan, pass->reads[0].resource_id);
    const DvzFrameGraphResource* depth_resource =
        _graph_resource_by_id(plan, pass->reads[1].resource_id);
    if (color_resource == NULL || depth_resource == NULL)
        return false;

    uint64_t color_id = 0;
    uint64_t depth_id = 0;
    bool ok = _graph_resolve_texture_2d(
        emitter, stream, plan, cfg, color_resource, width, height,
        _render_pass_scene_color_target_format(cfg), &color_id);
    ok = ok && _graph_resolve_texture_2d(
                   emitter, stream, plan, cfg, depth_resource, width, height,
                   DVZ_FORMAT_R32_SFLOAT, &depth_id);
    ok = ok && _graph_runtime_targets_add(graph_targets, color_resource->id, color_id);
    ok = ok && _graph_runtime_targets_add(graph_targets, depth_resource->id, depth_id);
    ok =
        ok && _graph_prepare_render_color_targets(emitter, stream, plan, pass, cfg, graph_targets);
    if (!ok)
        return false;

    ResourceId* params =
        _auxiliary_buffer_resource(emitter, plan, pass, cfg, DVZ_SCENE_AUXILIARY_EDL_PARAMS);
    if (params == NULL || params->id == 0 || params->byte_size < sizeof(DvzSceneEdlUniform))
        return false;
    uint64_t params_id = params->id;

    bool is_new = false;
    uint64_t sampler_id = _obj_id(emitter, "_sampler_edl", &is_new);
    if (sampler_id == 0)
        return false;
    if (is_new)
        ok = ok && dvz_drp2_stream_create_sampler(stream, sampler_id);

    uint64_t bgl_id = _obj_id(emitter, "_bgl_edl_resolve", &is_new);
    if (bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[4] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 3,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_layout_entries(stream, bgl_id, 4, entries);
    }

    char bg_key[96];
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_edl_%" PRIu64 "_%" PRIu64 "_%" PRIu64, color_id, depth_id,
        params_id);
    const uint64_t bound_ids[4] = {color_id, depth_id, sampler_id, params_id};
    uint64_t bg_id = _emitter_bind_group_id(
        emitter, bg_key, _emitter_bind_group_fingerprint(emitter, bound_ids, 4), &is_new);
    if (bg_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupEntry entries[4] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = color_id,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = depth_id,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                .resource_id = sampler_id,
            },
            {
                .binding = 3,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                .resource_id = params_id,
                .offset = 0,
                .size = sizeof(DvzSceneEdlUniform),
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_entries(stream, bg_id, bgl_id, 4, entries);
    }

    const char* fmt = _shader_format_tag(cfg);
    uint32_t final_format = _render_pass_scene_color_target_format(cfg);
    char vs_key[32];
    char fs_key[32];
    char pipe_key[64];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_edl_resolve%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_edl_resolve%s", fmt);
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_edl_resolve%s_%u", fmt, final_format);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader_spirv(
                       stream, vs_id, "VERTEX", "fullscreen_vert",
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_EDL_RESOLVE, false), cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader_spirv(
                       stream, fs_id, "FRAGMENT", "edl_resolve_frag",
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_EDL_RESOLVE, true), cfg);

    uint64_t pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (pipeline_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _create_pipeline_with_layout(stream, pipeline_id, vs_id, fs_id, bgl_id) &&
             dvz_drp2_stream_pipeline_set_color_target(stream, 0, final_format);
    out->render = render;
    out->provider = DVZ_SCENE_WORK_PROVIDER_EDL;
    out->pipeline_id = pipeline_id;
    out->bind_group_layout_id = bgl_id;
    out->bind_group_id = bg_id;
    return ok;
}



/**
 * Resolve the ambient-visibility bind group sampled by one consumer attachment.
 *
 * The visibility product is an owned panel allocation. A consumer fragment at attachment pixel p
 * reads product texel p - (O - C), so the mapping uniform carries O - C. Parameters are keyed by
 * the consumer attachment, never by an origin value, and the group follows the product's
 * concrete texture generation across same-id resize.
 *
 * @param emitter the persistent emitter
 * @param stream destination DRP2 command stream
 * @param ambient prepared GTAO runtime of the panel
 * @param origin sampled origin O - C in consumer attachment pixels
 * @param consumer_key owned consumer attachment identity, zero for the global grid
 * @param out_bg_id output bind group id
 * @return whether the bind group is available
 */
bool _emitter_resolve_ambient_visibility_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const SceneWorkRuntime* ambient,
    const float origin[2], uint64_t consumer_key, uint64_t* out_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(ambient);
    ANN(origin);
    ANN(out_bg_id);
    *out_bg_id = 0;
    const uint64_t texture_id = ambient->visibility_present_input_id;
    if (texture_id == 0 || ambient->sampler_id == 0 || ambient->ambient_bgl_id == 0)
        return false;
    const double limit = 2.0 * DVZ_SCENE_RASTER_MAX_EXTENT;
    if (!(fabs((double)origin[0]) <= limit) || !(fabs((double)origin[1]) <= limit) ||
        origin[0] != floorf(origin[0]) || origin[1] != floorf(origin[1]))
        return false;

    char suffix[24] = {0};
    if (consumer_key != 0)
        dvz_snprintf(suffix, sizeof(suffix), "_c%016" PRIx64, consumer_key);
    char params_key[DVZ_SCENE_LABEL_SIZE];
    char bg_key[DVZ_SCENE_LABEL_SIZE];
    dvz_snprintf(
        params_key, sizeof(params_key), "_buf_ambient_visibility_%" PRIu64 "%s", texture_id,
        suffix);
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_ambient_visibility_%" PRIu64 "%s", texture_id, suffix);

    bool is_new = false;
    const uint32_t usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
                           DVZ_DRP2_BUFFER_USAGE_COPY_DST;
    const uint64_t params_id = _obj_id(emitter, params_key, &is_new);
    if (params_id == 0)
        return false;
    if (is_new && !dvz_drp2_stream_create_buffer(stream, params_id, 4 * sizeof(float), usage))
        return false;

    const uint64_t bound_ids[3] = {texture_id, ambient->sampler_id, params_id};
    const uint64_t bg_id = _emitter_bind_group_id(
        emitter, bg_key, _emitter_bind_group_fingerprint(emitter, bound_ids, 3), &is_new);
    if (bg_id == 0)
        return false;
    if (is_new)
    {
        DvzDrp2BindGroupEntry entries[3] = {
            {.binding = 0,
             .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
             .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
             .resource_id = texture_id},
            {.binding = 1,
             .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
             .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
             .resource_id = ambient->sampler_id},
            {.binding = 2,
             .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
             .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
             .resource_id = params_id,
             .offset = 0,
             .size = 4 * sizeof(float)},
        };
        if (!dvz_drp2_stream_create_bind_group_entries(
                stream, bg_id, ambient->ambient_bgl_id, 3, entries))
            return false;
    }
    const float mapping[4] = {origin[0], origin[1], 0.0f, 0.0f};
    if (!dvz_drp2_stream_write_buffer_bytes(stream, params_id, 0, sizeof(mapping), mapping))
        return false;
    *out_bg_id = bg_id;
    return true;
}



/**
 * Prepare graph-declared GTAO targets and fullscreen resources for one panel.
 *
 * @param emitter the persistent emitter
 * @param stream destination DRP2 command stream
 * @param plan the FramePlan
 * @param render the GTAO render node
 * @param cfg optional frame-plan emit configuration
 * @param out output GTAO target ids
 * @return whether all declared targets and fullscreen resources were prepared
 */
bool _emitter_prepare_gtao_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    const DvzFrameGraphPass* pass = _graph_pass_for_render(plan, render);
    const DvzFrameGraphPass* denoise_x_pass = _graph_pass_by_composition_provider(
        plan, render->u.render.panel_id, DVZ_SCENE_WORK_PROVIDER_GTAO_DENOISE, 0);
    const DvzFrameGraphPass* denoise_y_pass = _graph_pass_by_composition_provider(
        plan, render->u.render.panel_id, DVZ_SCENE_WORK_PROVIDER_GTAO_DENOISE, 1);
    const DvzFrameGraphPass* composite_pass = _graph_pass_by_composition_provider(
        plan, render->u.render.panel_id, DVZ_SCENE_WORK_PROVIDER_GTAO_VISIBILITY_PRESENTATION, 0);
    if (pass == NULL || pass->read_count != 3 || pass->color_attachment_count != 1 ||
        ((denoise_x_pass == NULL) != (denoise_y_pass == NULL)) ||
        (composite_pass != NULL && composite_pass->read_count != 1))
        return false;

    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);

    const DvzFrameGraphResource* normal_resource =
        _graph_resource_by_id(plan, pass->reads[0].resource_id);
    const DvzFrameGraphResource* depth_resource =
        _graph_resource_by_id(plan, pass->reads[1].resource_id);
    const DvzFrameGraphResource* coverage_resource =
        _graph_resource_by_id(plan, pass->reads[2].resource_id);
    const DvzFrameGraphResource* raw_visibility_resource =
        _graph_resource_by_id(plan, pass->color_attachments[0].resource_id);
    if (normal_resource == NULL || depth_resource == NULL || coverage_resource == NULL ||
        raw_visibility_resource == NULL)
        return false;
    const DvzFrameGraphResource* denoise_resource =
        denoise_x_pass != NULL && denoise_x_pass->color_attachment_count == 1
            ? _graph_resource_by_id(plan, denoise_x_pass->color_attachments[0].resource_id)
            : NULL;
    const DvzFrameGraphResource* denoised_visibility_resource =
        denoise_y_pass != NULL && denoise_y_pass->color_attachment_count == 1
            ? _graph_resource_by_id(plan, denoise_y_pass->color_attachments[0].resource_id)
            : NULL;
    if (denoise_x_pass != NULL &&
        (denoise_x_pass->read_count != 4 || denoise_y_pass->read_count != 4 ||
         denoise_resource == NULL || denoised_visibility_resource == NULL))
        return false;

    bool ok = _graph_resolve_texture_2d(
        emitter, stream, plan, cfg, normal_resource, width, height, DVZ_FORMAT_R16G16B16A16_SFLOAT,
        &out->normal_id);
    ok = ok && _graph_resolve_texture_2d(
                   emitter, stream, plan, cfg, depth_resource, width, height,
                   DVZ_FORMAT_R32_SFLOAT, &out->depth_id);
    ok = ok && _graph_resolve_texture_2d(
                   emitter, stream, plan, cfg, coverage_resource, width, height,
                   DVZ_FORMAT_R8_UNORM, &out->coverage_id);
    ok = ok && _graph_resolve_texture_2d(
                   emitter, stream, plan, cfg, raw_visibility_resource, width, height,
                   DVZ_FORMAT_R32_SFLOAT, &out->raw_visibility_id);
    ok = ok && _graph_runtime_targets_add(graph_targets, normal_resource->id, out->normal_id);
    ok = ok && _graph_runtime_targets_add(graph_targets, depth_resource->id, out->depth_id);
    ok = ok && _graph_runtime_targets_add(graph_targets, coverage_resource->id, out->coverage_id);
    ok = ok && _graph_runtime_targets_add(
                   graph_targets, raw_visibility_resource->id, out->raw_visibility_id);
    if (denoise_resource != NULL)
    {
        ok = ok && _graph_resolve_texture_2d(
                       emitter, stream, plan, cfg, denoise_resource, width, height,
                       DVZ_FORMAT_R32_SFLOAT, &out->denoise_intermediate_id);
        ok = ok && _graph_runtime_targets_add(
                       graph_targets, denoise_resource->id, out->denoise_intermediate_id);
    }
    if (denoised_visibility_resource != NULL)
    {
        ok = ok && _graph_resolve_texture_2d(
                       emitter, stream, plan, cfg, denoised_visibility_resource, width, height,
                       DVZ_FORMAT_R32_SFLOAT, &out->denoised_visibility_id);
        ok = ok &&
             _graph_runtime_targets_add(
                 graph_targets, denoised_visibility_resource->id, out->denoised_visibility_id);
    }
    if (!ok)
        return false;
    out->visibility_present_input_id = denoised_visibility_resource != NULL
                                           ? out->denoised_visibility_id
                                           : out->raw_visibility_id;

    ResourceId* params =
        _auxiliary_buffer_resource(emitter, plan, pass, cfg, DVZ_SCENE_AUXILIARY_GTAO_PARAMS);
    if (params == NULL || params->id == 0 || params->byte_size < sizeof(DvzSceneAoUniform))
        return false;
    out->params_id = params->id;

    bool is_new = false;
    out->sampler_id = _obj_id(emitter, "_sampler_gtao", &is_new);
    if (out->sampler_id == 0)
        return false;
    if (is_new)
        ok = ok && dvz_drp2_stream_create_sampler(stream, out->sampler_id);

    uint64_t dummy_bgl_id = _obj_id(emitter, "_bgl_unused_set", &is_new);
    if (dummy_bgl_id == 0)
        return false;
    if (ok && is_new)
        ok = _create_dummy_bind_group_layout(stream, dummy_bgl_id);
    out->dummy_bg_id = _obj_id(emitter, "_bg_unused_set", &is_new);
    if (out->dummy_bg_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupEntry entry = {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = out->sampler_id,
        };
        ok = dvz_drp2_stream_create_bind_group_entries(
            stream, out->dummy_bg_id, dummy_bgl_id, 1, &entry);
    }

    out->ao_bgl_id = _obj_id(emitter, "_bgl_gtao", &is_new);
    if (out->ao_bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[5] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 3,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 4,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = ok &&
             dvz_drp2_stream_create_bind_group_layout_entries(stream, out->ao_bgl_id, 5, entries);
    }

    char bg_key[160];
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_gtao_%" PRIu64 "_%" PRIu64 "_%" PRIu64 "_%" PRIu64,
        out->normal_id, out->depth_id, out->coverage_id, out->params_id);
    {
        const uint64_t bound_ids[5] = {
            _graph_sampled_read_texture_id(pass, 0, 0, graph_targets, out->normal_id),
            _graph_sampled_read_texture_id(pass, 1, 0, graph_targets, out->depth_id),
            _graph_sampled_read_texture_id(pass, 2, 0, graph_targets, out->coverage_id),
            out->sampler_id,
            out->params_id,
        };
        out->ao_bg_id = _emitter_bind_group_id(
            emitter, bg_key, _emitter_bind_group_fingerprint(emitter, bound_ids, 5), &is_new);
        if (out->ao_bg_id == 0)
            return false;
    }
    if (ok && is_new)
    {
        uint64_t normal_id =
            _graph_sampled_read_texture_id(pass, 0, 0, graph_targets, out->normal_id);
        uint64_t depth_id =
            _graph_sampled_read_texture_id(pass, 1, 0, graph_targets, out->depth_id);
        uint64_t coverage_id =
            _graph_sampled_read_texture_id(pass, 2, 0, graph_targets, out->coverage_id);
        DvzDrp2BindGroupEntry entries[5] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = normal_id,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = depth_id,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = coverage_id,
            },
            {
                .binding = 3,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                .resource_id = out->sampler_id,
            },
            {
                .binding = 4,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                .resource_id = out->params_id,
                .offset = 0,
                .size = sizeof(DvzSceneAoUniform),
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_entries(
                       stream, out->ao_bg_id, out->ao_bgl_id, 5, entries);
    }

    if (denoise_x_pass != NULL)
    {
        out->denoise_bgl_id = _obj_id(emitter, "_bgl_gtao_denoise", &is_new);
        if (out->denoise_bgl_id == 0)
            return false;
        if (ok && is_new)
        {
            DvzDrp2BindGroupLayoutEntry entries[6] = {
                {
                    .binding = 0,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
                {
                    .binding = 1,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
                {
                    .binding = 2,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
                {
                    .binding = 3,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
                {
                    .binding = 4,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
                {
                    .binding = 5,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                    .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                    .access = DVZ_DRP2_BINDING_ACCESS_READ,
                },
            };
            ok = ok && dvz_drp2_stream_create_bind_group_layout_entries(
                           stream, out->denoise_bgl_id, 6, entries);
        }

        dvz_snprintf(
            bg_key, sizeof(bg_key),
            "_bg_gtao_denoise_%" PRIu64 "_%" PRIu64 "_%" PRIu64 "_%" PRIu64 "_%" PRIu64,
            out->raw_visibility_id, out->normal_id, out->depth_id, out->coverage_id,
            out->params_id);
        const uint64_t blur_ids[6] = {
            _graph_sampled_read_texture_id(
                denoise_x_pass, 0, 0, graph_targets, out->raw_visibility_id),
            _graph_sampled_read_texture_id(denoise_x_pass, 1, 0, graph_targets, out->normal_id),
            _graph_sampled_read_texture_id(denoise_x_pass, 2, 0, graph_targets, out->depth_id),
            _graph_sampled_read_texture_id(denoise_x_pass, 3, 0, graph_targets, out->coverage_id),
            out->sampler_id,
            out->params_id,
        };
        out->denoise_bg_ids[0] = _emitter_bind_group_id(
            emitter, bg_key, _emitter_bind_group_fingerprint(emitter, blur_ids, 6), &is_new);
        if (out->denoise_bg_ids[0] == 0)
            return false;
        if (ok && is_new)
        {
            uint64_t raw_visibility_id = _graph_sampled_read_texture_id(
                denoise_x_pass, 0, 0, graph_targets, out->raw_visibility_id);
            uint64_t normal_id = _graph_sampled_read_texture_id(
                denoise_x_pass, 1, 0, graph_targets, out->normal_id);
            uint64_t depth_id =
                _graph_sampled_read_texture_id(denoise_x_pass, 2, 0, graph_targets, out->depth_id);
            uint64_t coverage_id = _graph_sampled_read_texture_id(
                denoise_x_pass, 3, 0, graph_targets, out->coverage_id);
            DvzDrp2BindGroupEntry entries[6] = {
                {
                    .binding = 0,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                    .resource_id = raw_visibility_id,
                },
                {
                    .binding = 1,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                    .resource_id = normal_id,
                },
                {
                    .binding = 2,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                    .resource_id = depth_id,
                },
                {
                    .binding = 3,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                    .resource_id = coverage_id,
                },
                {
                    .binding = 4,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                    .resource_id = out->sampler_id,
                },
                {
                    .binding = 5,
                    .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                    .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                    .resource_id = out->params_id,
                    .offset = 0,
                    .size = sizeof(DvzSceneAoUniform),
                },
            };
            ok = ok && dvz_drp2_stream_create_bind_group_entries(
                           stream, out->denoise_bg_ids[0], out->denoise_bgl_id, 6, entries);
        }

        dvz_snprintf(
            bg_key, sizeof(bg_key),
            "_bg_gtao_denoise_y_%" PRIu64 "_%" PRIu64 "_%" PRIu64 "_%" PRIu64 "_%" PRIu64,
            out->denoise_intermediate_id, out->normal_id, out->depth_id, out->coverage_id,
            out->params_id);
        const uint64_t blur_y_ids[6] = {
            _graph_sampled_read_texture_id(
                denoise_y_pass, 0, 0, graph_targets, out->denoise_intermediate_id),
            _graph_sampled_read_texture_id(denoise_y_pass, 1, 0, graph_targets, out->normal_id),
            _graph_sampled_read_texture_id(denoise_y_pass, 2, 0, graph_targets, out->depth_id),
            _graph_sampled_read_texture_id(denoise_y_pass, 3, 0, graph_targets, out->coverage_id),
            out->sampler_id,
            out->params_id,
        };
        out->denoise_bg_ids[1] = _emitter_bind_group_id(
            emitter, bg_key, _emitter_bind_group_fingerprint(emitter, blur_y_ids, 6), &is_new);
        if (out->denoise_bg_ids[1] == 0)
            return false;
        if (ok && is_new)
        {
            const uint64_t sampled_ids[4] = {
                _graph_sampled_read_texture_id(
                    denoise_y_pass, 0, 0, graph_targets, out->denoise_intermediate_id),
                _graph_sampled_read_texture_id(
                    denoise_y_pass, 1, 0, graph_targets, out->normal_id),
                _graph_sampled_read_texture_id(denoise_y_pass, 2, 0, graph_targets, out->depth_id),
                _graph_sampled_read_texture_id(
                    denoise_y_pass, 3, 0, graph_targets, out->coverage_id),
            };
            DvzDrp2BindGroupEntry entries[6] = {
                {.binding = 0,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                 .resource_id = sampled_ids[0]},
                {.binding = 1,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                 .resource_id = sampled_ids[1]},
                {.binding = 2,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                 .resource_id = sampled_ids[2]},
                {.binding = 3,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                 .resource_id = sampled_ids[3]},
                {.binding = 4,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                 .resource_id = out->sampler_id},
                {.binding = 5,
                 .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                 .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                 .resource_id = out->params_id,
                 .offset = 0,
                 .size = sizeof(DvzSceneAoUniform)},
            };
            ok = ok && dvz_drp2_stream_create_bind_group_entries(
                           stream, out->denoise_bg_ids[1], out->denoise_bgl_id, 6, entries);
        }
    }

    out->ambient_bgl_id = _obj_id(emitter, "_bgl_ambient_visibility", &is_new);
    if (out->ambient_bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[3] = {
            {.binding = 0,
             .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
             .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
             .access = DVZ_DRP2_BINDING_ACCESS_READ},
            {.binding = 1,
             .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
             .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
             .access = DVZ_DRP2_BINDING_ACCESS_READ},
            {.binding = 2,
             .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
             .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
             .access = DVZ_DRP2_BINDING_ACCESS_READ},
        };
        ok = dvz_drp2_stream_create_bind_group_layout_entries(
            stream, out->ambient_bgl_id, 3, entries);
    }
    // Each consumer samples the visibility product through its own origin O - C, so the bind
    // groups are resolved per consumer by _emitter_resolve_ambient_visibility_bind_group().
    out->visibility_resource = denoised_visibility_resource != NULL
                                   ? denoised_visibility_resource
                                   : raw_visibility_resource;
    out->ambient_bg_id = 0;
    if (composite_pass != NULL)
        out->composite_bgl_id = out->ambient_bgl_id;

    const char* fmt = _shader_format_tag(cfg);
    char vs_key[32];
    char fs_key[32];
    char pipe_key[40];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_gtao%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_gtao%s", fmt);
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_gtao%s", fmt);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader_spirv_wgsl(
                       stream, vs_id, "VERTEX", "fullscreen_vert",
                       _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_GTAO, false),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_GTAO, false), cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader_spirv_wgsl(
                       stream, fs_id, "FRAGMENT", "gtao_frag",
                       _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_GTAO, true),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_GTAO, true), cfg);

    out->ao_pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (out->ao_pipeline_id == 0)
        return false;
    if (ok && is_new)
        ok = ok &&
             _create_pipeline_with_layout(
                 stream, out->ao_pipeline_id, vs_id, fs_id, out->ao_bgl_id) &&
             dvz_drp2_stream_pipeline_set_color_target(stream, 0, DVZ_FORMAT_R32_SFLOAT);

    if (denoise_x_pass != NULL)
    {
        dvz_snprintf(vs_key, sizeof(vs_key), "_vs_gtao_denoise%s", fmt);
        vs_id = _obj_id(emitter, vs_key, &is_new);
        if (vs_id == 0)
            return false;
        if (ok && is_new)
            ok =
                ok && _emit_shader_spirv_wgsl(
                          stream, vs_id, "VERTEX", "fullscreen_vert",
                          _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE, false),
                          _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE, false), cfg);
        for (uint32_t axis = 0; ok && axis < 2; axis++)
        {
            dvz_snprintf(fs_key, sizeof(fs_key), "_fs_gtao_denoise_%u%s", axis, fmt);
            dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_gtao_denoise_%u%s", axis, fmt);
            fs_id = _obj_id(emitter, fs_key, &is_new);
            if (fs_id == 0)
                return false;
            if (is_new)
            {
                const char* define = axis == 0 ? "#define DVZ_GTAO_DENOISE_AXIS 1\n"
                                               : "#define DVZ_GTAO_DENOISE_AXIS 2\n";
                const char* wgsl_const = axis == 0 ? "const DVZ_GTAO_DENOISE_AXIS: i32 = 1;\n"
                                                   : "const DVZ_GTAO_DENOISE_AXIS: i32 = 2;\n";
                // Each build may embed only one shader language: build the selected variant.
                const bool wgsl_format =
                    cfg != NULL && cfg->shader_format != DVZ_SCENE_SHADER_FORMAT_GLSL;
                char* variant =
                    wgsl_format
                        ? NULL
                        : _shader_glsl_variant(
                              _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE, true),
                              define);
                char* wgsl_variant =
                    wgsl_format
                        ? _shader_wgsl_source_variant(
                              _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE, true),
                              wgsl_const)
                        : NULL;
                if (wgsl_format ? wgsl_variant == NULL : variant == NULL)
                {
                    _shader_glsl_variant_destroy(variant);
                    _shader_glsl_variant_destroy(wgsl_variant);
                    return false;
                }
                ok = _emit_shader_spirv_wgsl(
                    stream, fs_id, "FRAGMENT",
                    axis == 0 ? "gtao_denoise_x_frag" : "gtao_denoise_y_frag", wgsl_variant,
                    variant, cfg);
                _shader_glsl_variant_destroy(variant);
                _shader_glsl_variant_destroy(wgsl_variant);
            }
            out->denoise_pipeline_ids[axis] = _obj_id(emitter, pipe_key, &is_new);
            if (out->denoise_pipeline_ids[axis] == 0)
                return false;
            if (ok && is_new)
                ok = _create_pipeline_with_layout(
                         stream, out->denoise_pipeline_ids[axis], vs_id, fs_id,
                         out->denoise_bgl_id) &&
                     dvz_drp2_stream_pipeline_set_color_target(stream, 0, DVZ_FORMAT_R32_SFLOAT);
        }
    }

    if (composite_pass != NULL)
    {
        dvz_snprintf(vs_key, sizeof(vs_key), "_vs_gtao_visibility_present%s", fmt);
        dvz_snprintf(fs_key, sizeof(fs_key), "_fs_gtao_visibility_present%s", fmt);
        uint32_t final_format = _render_pass_scene_color_target_format(cfg);
        dvz_snprintf(
            pipe_key, sizeof(pipe_key), "_pipe_gtao_visibility_present%s_%u", fmt, final_format);
        vs_id = _obj_id(emitter, vs_key, &is_new);
        if (vs_id == 0)
            return false;
        if (ok && is_new)
            ok = ok && _emit_shader_spirv_wgsl(
                           stream, vs_id, "VERTEX", "fullscreen_vert",
                           _builtin_shader_wgsl(
                               DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION, false),
                           _builtin_shader_glsl(
                               DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION, false),
                           cfg);

        fs_id = _obj_id(emitter, fs_key, &is_new);
        if (fs_id == 0)
            return false;
        if (ok && is_new)
            ok = ok && _emit_shader_spirv_wgsl(
                           stream, fs_id, "FRAGMENT", "gtao_visibility_present_frag",
                           _builtin_shader_wgsl(
                               DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION, true),
                           _builtin_shader_glsl(
                               DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION, true),
                           cfg);

        out->composite_pipeline_id = _obj_id(emitter, pipe_key, &is_new);
        if (out->composite_pipeline_id == 0)
            return false;
        if (ok && is_new)
        {
            ok = ok &&
                 _create_pipeline_with_layout(
                     stream, out->composite_pipeline_id, vs_id, fs_id, out->composite_bgl_id) &&
                 dvz_drp2_stream_pipeline_set_color_target(stream, 0, final_format);
        }
    }
    out->render = render;
    out->provider = DVZ_SCENE_WORK_PROVIDER_GTAO;
    return ok;
}



/**
 * Prepare WBOIT intermediate targets and resolve pipeline resources for one panel.
 *
 * @param emitter the persistent emitter.
 * @param stream destination DRP2 command stream.
 * @param render transparent accumulation render node.
 * @param color_id final color target id.
 * @param cfg optional frame-plan emit configuration.
 * @param out output WBOIT target ids.
 * @return whether all resources were prepared.
 */
bool _emitter_prepare_wboit_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, uint64_t color_id, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);

    bool ok = true;
    bool is_new = false;
    out->color_id = color_id;

    const DvzFrameGraphPass* graph_pass = _graph_pass_for_render(plan, render);
    const DvzSceneResolvedPass* resolved_accum = _graph_composition_pass(plan, graph_pass);
    if (resolved_accum == NULL ||
        resolved_accum->provider != DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION)
        return false;
    const DvzFrameGraphPass* resolve_graph_pass = _graph_pass_by_composition_provider(
        plan, render->u.render.panel_id, DVZ_SCENE_WORK_PROVIDER_WBOIT_RESOLVE,
        resolved_accum->ordinal);
    if (graph_pass == NULL || graph_pass->color_attachment_count != 2 ||
        resolve_graph_pass == NULL || resolve_graph_pass->read_count != 2)
        return false;

    const DvzFrameGraphResource* accum_resource =
        _graph_resource_by_id(plan, graph_pass->color_attachments[0].resource_id);
    const DvzFrameGraphResource* transmittance_resource =
        _graph_resource_by_id(plan, graph_pass->color_attachments[1].resource_id);
    const DvzFrameGraphResource* depth_resource = NULL;
    if (graph_pass->has_depth_attachment)
        depth_resource = _graph_resource_by_id(plan, graph_pass->depth_attachment.resource_id);
    if (accum_resource == NULL || transmittance_resource == NULL ||
        strcmp(resolve_graph_pass->reads[0].resource_id, accum_resource->id) != 0 ||
        strcmp(resolve_graph_pass->reads[1].resource_id, transmittance_resource->id) != 0)
        return false;

    ok = _graph_resolve_texture_2d(
        emitter, stream, plan, cfg, accum_resource, width, height, DVZ_FORMAT_R16G16B16A16_SFLOAT,
        &out->accum_id);
    ok = ok && _graph_resolve_texture_2d(
                   emitter, stream, plan, cfg, transmittance_resource, width, height,
                   DVZ_FORMAT_R16_SFLOAT, &out->transmittance_id);
    if (!ok)
        return false;
    if (depth_resource != NULL)
    {
        ok = _graph_resolve_texture_2d(
            emitter, stream, plan, cfg, depth_resource, width, height, DVZ_FORMAT_D32_SFLOAT,
            &out->depth_id);
    }
    if (!ok)
        return false;
    ok = ok && _graph_runtime_targets_add(graph_targets, accum_resource->id, out->accum_id);
    ok = ok && _graph_runtime_targets_add(
                   graph_targets, transmittance_resource->id, out->transmittance_id);
    ok = ok && (depth_resource == NULL ||
                _graph_runtime_targets_add(graph_targets, depth_resource->id, out->depth_id));
    if (!ok)
        return false;

    out->sampler_id = _obj_id(emitter, "_sampler_wboit", &is_new);
    if (out->sampler_id == 0)
        return false;
    if (is_new)
        ok = ok && dvz_drp2_stream_create_sampler(stream, out->sampler_id);

    out->resolve_bgl_id = _obj_id(emitter, "_bgl_wboit_resolve", &is_new);
    if (out->resolve_bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[3] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_layout_entries(
                       stream, out->resolve_bgl_id, 3, entries);
    }

    char bg_key[96];
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_bg_wboit_%" PRIu64 "_%" PRIu64, out->accum_id,
        out->transmittance_id);
    const uint64_t bound_ids[3] = {
        _graph_sampled_read_texture_id(resolve_graph_pass, 0, out->color_id, graph_targets, 0),
        _graph_sampled_read_texture_id(resolve_graph_pass, 1, out->color_id, graph_targets, 0),
        out->sampler_id,
    };
    out->resolve_bg_id = _emitter_bind_group_id(
        emitter, bg_key, _emitter_bind_group_fingerprint(emitter, bound_ids, 3), &is_new);
    if (out->resolve_bg_id == 0)
        return false;
    if (ok && is_new)
    {
        uint64_t accum_id =
            _graph_sampled_read_texture_id(resolve_graph_pass, 0, out->color_id, graph_targets, 0);
        uint64_t transmittance_id =
            _graph_sampled_read_texture_id(resolve_graph_pass, 1, out->color_id, graph_targets, 0);
        if (accum_id == 0 || transmittance_id == 0)
            return false;
        DvzDrp2BindGroupEntry entries[3] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = accum_id,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
                .resource_id = transmittance_id,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
                .resource_id = out->sampler_id,
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_entries(
                       stream, out->resolve_bg_id, out->resolve_bgl_id, 3, entries);
    }

    const char* fmt = _shader_format_tag(cfg);
    uint32_t final_format = _render_pass_scene_color_target_format(cfg);
    char vs_key[32];
    char fs_key[32];
    char pipe_key[64];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_wboit_resolve%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_wboit_resolve%s", fmt);
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_wboit_resolve%s_%u", fmt, final_format);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader(
                       stream, vs_id, "VERTEX",
                       _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE, false),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE, false), cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader(
                       stream, fs_id, "FRAGMENT",
                       _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE, true),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE, true), cfg);

    out->resolve_pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (out->resolve_pipeline_id == 0)
        return false;
    if (ok && is_new)
    {
        ok = ok &&
             _create_pipeline_with_layout(
                 stream, out->resolve_pipeline_id, vs_id, fs_id, out->resolve_bgl_id) &&
             dvz_drp2_stream_pipeline_set_color_target(stream, 0, final_format) &&
             dvz_drp2_stream_pipeline_set_color_blend(
                 stream, 0, DVZ_BLEND_FACTOR_SRC_ALPHA, DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                 DVZ_BLEND_OP_ADD, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                 DVZ_BLEND_OP_ADD,
                 DVZ_MASK_COLOR_R | DVZ_MASK_COLOR_G | DVZ_MASK_COLOR_B | DVZ_MASK_COLOR_A);
    }
    out->render = render;
    out->provider = DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION;
    return ok;
}



/**
 * Resolve one sampled bind group for a depth-peeling graph pass.
 *
 * @param emitter the persistent emitter.
 * @param stream destination DRP2 command stream.
 * @param pass graph pass whose reads are sampled.
 * @param targets runtime graph target map.
 * @param key bind group cache key.
 * @param bgl_id sampled bind group layout id.
 * @param sampler_id sampler id.
 * @param out_bg_id output bind group id.
 * @return whether the bind group is available.
 */
bool _depth_peel_resolve_sampled_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFrameGraphPass* pass, const SceneGraphRuntimeTargets* targets, uint32_t binding_set,
    const char* key, uint64_t bgl_id, uint64_t sampler_id, uint64_t* out_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(pass);
    ANN(targets);
    ANN(key);
    ANN(out_bg_id);
    if (!pass->has_composition_pass)
        return false;

    const DvzPanelCompositionSnapshot* snapshot =
        _frame_plan_composition_get(plan, pass->panel_id);
    if (snapshot == NULL)
        return false;
    const DvzSceneResolvedPass* resolved = NULL;
    for (uint32_t i = 0; i < snapshot->pass_count; i++)
    {
        if (snapshot->passes[i].id.value == pass->composition_pass_id.value)
        {
            resolved = &snapshot->passes[i];
            break;
        }
    }
    if (resolved == NULL)
        return false;

    uint64_t texture_ids[DVZ_DRP2_MAX_BINDINGS] = {0};
    uint32_t texture_count = 0;
    for (uint32_t i = 0; i < resolved->binding_count; i++)
    {
        const DvzSceneWorkBinding* binding = &resolved->bindings[i];
        if (binding->usage != DVZ_SCENE_WORK_BINDING_SAMPLED || binding->set != binding_set)
            continue;
        if (binding->binding >= DVZ_DRP2_MAX_BINDINGS - 1 || texture_ids[binding->binding] != 0)
            return false;
        const DvzSceneGraphRealization* realization = _frame_plan_realization_get(
            plan, pass->panel_id, binding->ref_kind, binding->product_id, binding->scratch_id);
        if (realization == NULL || realization->graph_resource_index >= plan->graph_resource_count)
            return false;
        const DvzFrameGraphResource* resource =
            &plan->graph_resources[realization->graph_resource_index];
        texture_ids[binding->binding] = _graph_runtime_targets_get(targets, resource->id);
        if (texture_ids[binding->binding] == 0)
            return false;
        if (binding->binding + 1 > texture_count)
            texture_count = binding->binding + 1;
    }
    if (texture_count == 0 || texture_count + 1 > DVZ_DRP2_MAX_BINDINGS)
        return false;
    for (uint32_t i = 0; i < texture_count; i++)
        if (texture_ids[i] == 0)
            return false;

    bool is_new = false;
    uint64_t bound_ids[DVZ_DRP2_MAX_BINDINGS] = {0};
    for (uint32_t i = 0; i < texture_count; i++)
        bound_ids[i] = texture_ids[i];
    bound_ids[texture_count] = sampler_id;
    uint64_t bg_id = _emitter_bind_group_id(
        emitter, key, _emitter_bind_group_fingerprint(emitter, bound_ids, texture_count + 1),
        &is_new);
    if (bg_id == 0)
        return false;
    if (is_new)
    {
        DvzDrp2BindGroupEntry entries[DVZ_DRP2_MAX_BINDINGS] = {0};
        for (uint32_t i = 0; i < texture_count; i++)
        {
            entries[i].binding = i;
            entries[i].binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE;
            entries[i].resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE;
            entries[i].resource_id = texture_ids[i];
        }
        entries[texture_count].binding = texture_count;
        entries[texture_count].binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER;
        entries[texture_count].resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER;
        entries[texture_count].resource_id = sampler_id;
        if (!dvz_drp2_stream_create_bind_group_entries(
                stream, bg_id, bgl_id, texture_count + 1, entries))
            return false;
    }

    *out_bg_id = bg_id;
    return true;
}



/**
 * Return one graph pass belonging to a specific typed depth-peeling technique instance.
 *
 * @param plan source FramePlan
 * @param technique_instance_id technique instance identity
 * @param provider requested depth-peeling provider
 * @param work_index requested iteration index, ignored for non-iteration providers
 * @return matching graph pass, or NULL when absent
 */
static const DvzFrameGraphPass* _depth_peel_graph_pass(
    const DvzFramePlan* plan, DvzSceneTechniqueInstanceId technique_instance_id,
    DvzSceneWorkProviderKey provider, uint32_t work_index)
{
    ANN(plan);
    for (uint32_t i = 0; i < dvz_frame_plan_graph_pass_count(plan); i++)
    {
        const DvzFrameGraphPass* pass = dvz_frame_plan_graph_pass_get(plan, i);
        const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, pass);
        if (resolved == NULL || resolved->provider != provider ||
            resolved->technique_instance_id.value != technique_instance_id.value)
            continue;
        if (provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION ||
            resolved->work_index == work_index)
            return pass;
    }
    return NULL;
}


/**
 * Prepare depth-peeling graph resources and composite state for one panel.
 *
 * @param emitter the persistent emitter.
 * @param stream destination DRP2 command stream.
 * @param plan the FramePlan.
 * @param render depth-peel init render node.
 * @param color_id final color target id.
 * @param cfg optional frame-plan emit configuration.
 * @param out output depth-peeling target ids.
 * @return whether all resources were prepared.
 */
bool _emitter_prepare_depth_peel_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, uint64_t color_id, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(graph_targets);
    ANN(out);

    uint32_t width = 0;
    uint32_t height = 0;
    _emit_target_extent(cfg, &width, &height);

    bool ok = true;
    bool is_new = false;
    out->color_id = color_id;

    const DvzFrameGraphPass* init_graph_pass = _graph_pass_for_render(plan, render);
    const DvzSceneResolvedPass* init_resolved = _graph_composition_pass(plan, init_graph_pass);
    if (init_graph_pass == NULL || init_resolved == NULL ||
        init_resolved->provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT)
        return false;
    for (uint32_t i = 0; ok && i < dvz_frame_plan_graph_pass_count(plan); i++)
    {
        const DvzFrameGraphPass* pass = dvz_frame_plan_graph_pass_get(plan, i);
        const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, pass);
        if (pass == NULL || resolved == NULL ||
            resolved->technique_instance_id.value != init_resolved->technique_instance_id.value)
            continue;
        ok = _graph_prepare_render_color_targets(emitter, stream, plan, pass, cfg, graph_targets);
        if (ok && pass->has_depth_attachment)
        {
            const DvzFrameGraphResource* depth_resource =
                _graph_resource_by_id(plan, pass->depth_attachment.resource_id);
            uint64_t depth_id = 0;
            ok = depth_resource != NULL &&
                 _graph_resolve_texture_2d(
                     emitter, stream, plan, cfg, depth_resource, width, height,
                     DVZ_FORMAT_D32_SFLOAT, &depth_id) &&
                 _graph_runtime_targets_add(graph_targets, depth_resource->id, depth_id);
            if (ok && pass == init_graph_pass)
                out->depth_id = depth_id;
        }
    }
    if (!ok)
        return false;

    out->sampler_id = _obj_id(emitter, "_sampler_depth_peel", &is_new);
    if (out->sampler_id == 0)
        return false;
    if (is_new)
        ok = ok && dvz_drp2_stream_create_sampler(stream, out->sampler_id);

    out->composite_bgl_id = _obj_id(emitter, "_bgl_depth_peel_composite", &is_new);
    if (out->composite_bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[3] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 2,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_layout_entries(
                       stream, out->composite_bgl_id, 3, entries);
    }

    out->iter_bgl_id = _obj_id(emitter, "_bgl_depth_peel_iter", &is_new);
    if (out->iter_bgl_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupLayoutEntry entries[2] = {
            {
                .binding = 0,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
            {
                .binding = 1,
                .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
                .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
                .access = DVZ_DRP2_BINDING_ACCESS_READ,
            },
        };
        ok = ok && dvz_drp2_stream_create_bind_group_layout_entries(
                       stream, out->iter_bgl_id, 2, entries);
    }

    uint64_t dummy_bgl_id = _obj_id(emitter, "_bgl_unused_set", &is_new);
    if (dummy_bgl_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _create_dummy_bind_group_layout(stream, dummy_bgl_id);
    out->dummy_bg_id = _obj_id(emitter, "_bg_unused_set", &is_new);
    if (out->dummy_bg_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2BindGroupEntry entry = {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = out->sampler_id,
        };
        ok = ok && dvz_drp2_stream_create_bind_group_entries(
                       stream, out->dummy_bg_id, dummy_bgl_id, 1, &entry);
    }

    const DvzFrameGraphPass* composite_pass = _depth_peel_graph_pass(
        plan, init_resolved->technique_instance_id, DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_COMPOSITE,
        0);
    ok = ok && composite_pass != NULL;
    if (ok)
    {
        char composite_bg_key[DVZ_SCENE_LABEL_SIZE];
        char composite_bg_base_key[DVZ_SCENE_LABEL_SIZE];
        dvz_snprintf(
            composite_bg_base_key, sizeof(composite_bg_base_key),
            "_bg_depth_peel_composite_%" PRIu64, init_resolved->technique_instance_id.value);
        _runtime_scope_key(cfg, composite_bg_base_key, composite_bg_key, sizeof(composite_bg_key));
        ok = ok && _depth_peel_resolve_sampled_bind_group(
                       emitter, stream, plan, composite_pass, graph_targets, 0, composite_bg_key,
                       out->composite_bgl_id, out->sampler_id, &out->composite_bg_id);
    }

    for (uint32_t iter_idx = 0; ok && iter_idx < DVZ_SCENE_DEPTH_PEEL_ITERATIONS; iter_idx++)
    {
        const DvzFrameGraphPass* iter_pass = _depth_peel_graph_pass(
            plan, init_resolved->technique_instance_id,
            DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION, iter_idx);
        ok = ok && iter_pass != NULL;
        if (ok)
        {
            char iter_bg_base_key[DVZ_SCENE_LABEL_SIZE];
            char iter_bg_key[DVZ_SCENE_LABEL_SIZE];
            dvz_snprintf(
                iter_bg_base_key, sizeof(iter_bg_base_key),
                "_bg_depth_peel_iter_%" PRIu64 "_%" PRIu32,
                init_resolved->technique_instance_id.value, iter_idx);
            _runtime_scope_key(cfg, iter_bg_base_key, iter_bg_key, sizeof(iter_bg_key));
            ok = _depth_peel_resolve_sampled_bind_group(
                emitter, stream, plan, iter_pass, graph_targets, DVZ_SCENE_DEPTH_PEEL_BIND_SET,
                iter_bg_key, out->iter_bgl_id, out->sampler_id, &out->iter_bg_ids[iter_idx]);
        }
    }

    const char* fmt = _shader_format_tag(cfg);
    uint32_t final_format = _render_pass_scene_color_target_format(cfg);
    char vs_key[40];
    char fs_key[40];
    char pipe_key[64];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs_depth_peel_comp%s", fmt);
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs_depth_peel_comp%s", fmt);
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe_depth_peel_comp%s_%u", fmt, final_format);

    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok &&
             _emit_shader_spirv(
                 stream, vs_id, "VERTEX", "fullscreen_vert",
                 _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_COMPOSITE, false), cfg);

    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok &&
             _emit_shader_spirv(
                 stream, fs_id, "FRAGMENT", "depth_peel_composite_frag",
                 _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_COMPOSITE, true), cfg);

    out->composite_pipeline_id = _obj_id(emitter, pipe_key, &is_new);
    if (out->composite_pipeline_id == 0)
        return false;
    if (ok && is_new)
    {
        ok = ok &&
             _create_pipeline_with_layout(
                 stream, out->composite_pipeline_id, vs_id, fs_id, out->composite_bgl_id) &&
             dvz_drp2_stream_pipeline_set_color_target(stream, 0, final_format) &&
             dvz_drp2_stream_pipeline_set_color_blend(
                 stream, 0, DVZ_BLEND_FACTOR_SRC_ALPHA, DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                 DVZ_BLEND_OP_ADD, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                 DVZ_BLEND_OP_ADD,
                 DVZ_MASK_COLOR_R | DVZ_MASK_COLOR_G | DVZ_MASK_COLOR_B | DVZ_MASK_COLOR_A);
    }
    out->render = render;
    out->provider = DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT;
    return ok;
}
