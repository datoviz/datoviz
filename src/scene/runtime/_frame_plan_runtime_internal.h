/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene FramePlan runtime shared internals                                                     */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "core/raster_rect.h"

#include "_scene.h"
#include "_shader_registry.h"
#include "_technique.h"
#include "_visual_pipeline.h"
#include "datoviz/drp2.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "render_contract/render_contract.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct SceneDrawVertexBuffer SceneDrawVertexBuffer;
typedef struct SceneDrawPacket SceneDrawPacket;
typedef struct SceneRenderBatch SceneRenderBatch;
typedef struct SceneWorkRuntime SceneWorkRuntime;
typedef struct SceneGraphRuntimeTarget SceneGraphRuntimeTarget;
typedef struct SceneGraphRuntimeTargets SceneGraphRuntimeTargets;
typedef struct DvzSceneResolvedShaderStage DvzSceneResolvedShaderStage;
typedef struct DvzSceneResolvedShader DvzSceneResolvedShader;

typedef struct DvzSceneOcclusionUniform
{
    float params[4];
    float viewport[4];
} DvzSceneOcclusionUniform;


typedef struct DvzSceneGlyphUniform
{
    float params[4];
    float edge[4];
} DvzSceneGlyphUniform;


typedef struct DvzSceneTextureUniform
{
    float params[4];
} DvzSceneTextureUniform;


struct SceneDrawVertexBuffer
{
    uint32_t slot;
    uint64_t buffer_id;
    uint32_t stride;
    uint32_t step_mode;
    uint64_t logical_count;
    const char* role;
    bool validates_draw;
};


struct SceneDrawPacket
{
    uint32_t visual_slot;
    DvzSceneVisualDescKind kind;
    uint64_t pipeline_id;
    uint64_t bg_set0; /* MVP bg; 0 = none */
    uint64_t bg_set1; /* image texture or material bg; 0 = none */
    uint64_t bg_set2; /* scene occlusion bg; 0 = none */
    uint64_t bg_set3; /* depth-peel sampled bg; 0 = none */
    DvzFramePlanClipRect clip_rect;
    DvzFramePlanViewportRect viewport_rect;
    SceneDrawVertexBuffer vertex_buffers[DVZ_SCENE_MAX_NODE_RESOURCES];
    uint32_t vertex_buffer_count;
    uint32_t validation_binding_count;
    uint64_t index_buffer_id;
    const char* index_format;
    uint32_t index_stride;
    uint64_t index_logical_count;
    uint32_t first_vertex;
    uint32_t vertex_count;
    uint32_t first_instance;
    uint32_t instance_count;
    uint32_t first_index;
    int32_t base_vertex;
    uint32_t index_count;
    bool indexed;
    /* Storage-pulled draws bind no vertex buffer; the draw repeats once per storage window with
     * that window's set-1 bind group. storage_window_bgs points into the emission scratch. */
    uint32_t storage_input_count;
    uint32_t storage_window_count;
    uint64_t storage_item_count;
    uint64_t storage_window_items;
    const uint64_t* storage_window_bgs;
};


/* Sampled-texture origins O - C, from producer texture placement and consumer attachment. */
typedef struct SceneSampledOrigins
{
    float depth[2];           /* scene or volume depth sampled by volume shaders        */
    float scene_occlusion[2]; /* scene-occlusion depth sampled by occluded visuals      */
    uint64_t consumer_key;    /* stable owned consumer attachment identity, zero if global */
} SceneSampledOrigins;


struct SceneRenderBatch
{
    const DvzFramePlanNode* render;
    SceneDrawPacket draws[DVZ_SCENE_MAX_RENDER_VISUALS];
    uint32_t draw_count;
};


struct SceneWorkRuntime
{
    const DvzFramePlanNode* render;
    DvzSceneWorkProviderKey provider;
    uint64_t color_id;
    uint64_t depth_id;
    uint64_t normal_id;
    uint64_t coverage_id;
    uint64_t object_id;
    uint64_t accum_id;
    uint64_t transmittance_id;
    uint64_t raw_visibility_id;
    uint64_t denoise_intermediate_id;
    uint64_t denoised_visibility_id;
    uint64_t visibility_present_input_id;
    uint64_t params_id;
    uint64_t sampler_id;
    uint64_t pipeline_id;
    uint64_t bind_group_layout_id;
    uint64_t bind_group_id;
    uint64_t ao_bgl_id;
    uint64_t ao_bg_id;
    uint64_t ao_pipeline_id;
    uint64_t denoise_bgl_id;
    uint64_t denoise_bg_ids[2];
    uint64_t denoise_pipeline_ids[2];
    uint64_t ambient_bgl_id;
    uint64_t ambient_bg_id; /* unused: ambient visibility groups are resolved per consumer */
    const DvzFrameGraphResource* visibility_resource; /* presented ambient visibility product */
    uint64_t composite_bgl_id;
    uint64_t composite_bg_id;
    uint64_t composite_pipeline_id;
    uint64_t resolve_bgl_id;
    uint64_t resolve_bg_id;
    uint64_t resolve_pipeline_id;
    uint64_t iter_bgl_id;
    uint64_t iter_bg_ids[DVZ_SCENE_DEPTH_PEEL_ITERATIONS];
    uint64_t dummy_bg_id;
    uint64_t sampled_depth_id;
    uint64_t fallback_bind_group_id;
    /* Presentation destination rectangle in attachment pixels, valid when present_draw is set. */
    float present_rect[4];
    bool present_draw;
};


struct SceneGraphRuntimeTarget
{
    char resource_id[DVZ_SCENE_LABEL_SIZE];
    uint64_t texture_id;
};


struct SceneGraphRuntimeTargets
{
    SceneGraphRuntimeTarget* targets;
    uint32_t count;
    uint32_t capacity;
};


struct DvzSceneResolvedShaderStage
{
    char key[64];
    const char* stage;
    const char* stage_label;
    const char* format;
    const char* source;
    const char* wgsl;
    const char* glsl;
    const char* spirv_key;
    bool use_spirv;
    // Fragment stage of an ASSOCIATED_OPAQUE draw: emit the DVZ_OPAQUE_ALPHA_ONE variant.
    bool opaque_alpha_one;
    // Fragment stage of a polar-clipped DATA draw: emit the DVZ_POLAR_CLIP variant.
    bool polar_clip;
};


struct DvzSceneResolvedShader
{
    DvzSceneResolvedShaderStage vertex;
    DvzSceneResolvedShaderStage fragment;
    const char* builtin_family;
    const char* builtin_variant;
    uint32_t builtin_version;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzSceneBuiltinShader _depth_peel_fragment_shader(bool lit, bool back_pass);
const char* _depth_peel_fragment_spirv_key(DvzSceneBuiltinShader shader);
const char* _scene_runtime_work_provider_name(DvzSceneWorkProviderKey provider);
bool _scene_runtime_shader_resolve(
    const DvzSceneVisualShaderDesc* shader, const DvzSceneVisualDesc* desc,
    DvzSceneWorkProviderKey provider, DvzSceneShaderFormat format, DvzSceneResolvedShader* out,
    DvzDiagnosticReport* report);
bool _scene_runtime_shader_emit(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream,
    const DvzSceneResolvedShader* shader, const DvzFramePlanEmitConfig* cfg, uint64_t* out_vs_id,
    uint64_t* out_fs_id);
void _pipeline_bind_group_layouts(
    const DvzSceneVisualPipelineDesc* pipeline, uint64_t common_bgl_id, uint64_t image_bgl_id,
    uint64_t labels_bgl_id, uint64_t glyph_bgl_id, uint64_t volume_bgl_id,
    uint64_t material_bgl_id, uint64_t item_state_style_bgl_id, uint64_t scene_occlusion_bgl_id,
    bool scene_occlusion_uses_set2, uint64_t ambient_visibility_bgl_id, uint64_t dummy_bgl_id,
    uint64_t* out_layouts, uint32_t* out_count);
bool _resolve_material_bind_group_layout(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t* out_id);
bool _resolve_material_storage_bind_group_layout(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint32_t storage_input_count,
    uint64_t* out_id);
bool _resolve_material_storage_bind_groups(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t layout_id,
    uint64_t material_buffer_id, uint64_t panel_light_buffer_id, const DvzSceneVisualDesc* desc,
    const uint64_t** out_window_bgs, uint32_t* out_window_count, const char** out_error);
bool _resolve_item_state_style_bind_group_layout(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, bool indexed, uint64_t* out_id);
bool _resolve_textured_mesh_bind_group_layout(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t* out_id);
bool _create_image_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
bool _resolve_item_state_style_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bind_group_layout_id,
    uint64_t material_buffer_id, uint64_t panel_light_buffer_id,
    uint64_t item_state_style_buffer_id, uint64_t item_state_words_buffer_id, uint64_t* out_id);
bool _resolve_textured_mesh_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bind_group_layout_id,
    uint64_t material_buffer_id, uint64_t panel_light_buffer_id, uint64_t texture_id,
    uint64_t sampler_id, DvzColorRole color_role, uint64_t* out_id);
bool _resolve_image_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bind_group_layout_id,
    uint64_t texture_id, uint64_t sampler_id, bool nearest, bool hanning, DvzColorRole color_role,
    uint64_t* out_id);
bool _create_glyph_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
bool _create_labels_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
bool _create_volume_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
bool _create_scene_occlusion_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
bool _create_dummy_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id);
void _scene_occlusion_uniform_from_desc(
    const DvzSceneOcclusionDesc* desc, DvzSceneOcclusionUniform* out);
bool _resolve_glyph_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bgl_id,
    uint64_t sampler_id, const DvzSceneVisualBindDesc* bind, uint64_t* out_bg_id);
void _labels_uniform_from_state(const DvzLabelsState* state, DvzSceneLabelsUniform* out);
bool _resolve_labels_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bgl_id,
    uint64_t sampler_id, const DvzSceneVisualBindDesc* bind, uint64_t* out_bg_id);
bool _resolve_scene_occlusion_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bgl_id,
    uint64_t sampler_id, const DvzSceneVisualBindDesc* bind, uint64_t* out_bg_id);
bool _resolve_volume_dummy_depth(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t* out_id);
bool _resolve_volume_dummy_transfer(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t* out_id);
void _volume_uniform_from_state(
    const DvzVolumeState* state, bool transfer_rgba, DvzColorRole color_role,
    const DvzVolumeOcclusionDesc* occlusion, DvzSceneVolumeUniform* out);
bool _resolve_volume_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t bgl_id,
    uint64_t sampler_id, const DvzSceneVisualBindDesc* bind, uint64_t* out_bg_id);
void _emitter_label_stream_ids(
    const DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream,
    const DvzFramePlanEmitConfig* cfg);
void _label_render_pass_contract(
    DvzDrp2CommandStream* stream, uint64_t pass_id, const DvzFramePlanNode* render);
bool _runtime_key_append(char* key, size_t size, const char* suffix, DvzDiagnosticReport* report);
bool _runtime_key_appendf(
    char* key, size_t size, DvzDiagnosticReport* report, const char* format, ...);
bool _scene_draw_packet_init(
    const ConverterState* state, const DvzSceneVisualDesc* visual,
    const DvzSceneVisualPipelineDesc* pipeline, uint64_t pipeline_id, uint64_t bg_set0,
    uint64_t bg_set1, uint64_t bg_set2, uint64_t bg_set3, DvzFramePlanClipRect clip_rect,
    DvzFramePlanViewportRect viewport_rect, DvzSceneShaderFormat shader_format,
    DvzDiagnosticReport* report, SceneDrawPacket* out);
bool _scene_draw_packet_emit(
    DvzDrp2CommandStream* stream, uint64_t render_pass_id, const SceneDrawPacket* packet);
bool _scene_draw_packet_set_storage_windows(
    SceneDrawPacket* packet, const uint64_t* window_bgs, uint32_t window_count,
    DvzDiagnosticReport* report);
bool _scene_draw_packet_emit_windows(
    DvzDrp2CommandStream* stream, uint64_t render_pass_id, const SceneDrawPacket* packet,
    uint64_t* last_bg_set1);
bool _runtime_associated_shader_validate(
    const DvzSceneVisualShaderDesc* shader, DvzSceneBlendPolicy policy,
    DvzDiagnosticReport* report);
bool _emitter_prepare_render_multi(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    DvzSceneWorkProviderKey provider, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget raster_target, bool pass_has_depth_attachment, bool force_point_depth,
    const uint32_t* color_target_formats, uint32_t color_target_count, uint64_t sampled_depth_id,
    bool sampled_depth_is_volume_occlusion, uint64_t scene_occlusion_depth_id,
    uint64_t ambient_visibility_bgl_id, uint64_t ambient_visibility_bg_id,
    uint64_t depth_peel_sampled_bgl_id, uint64_t depth_peel_sampled_bg_id,
    uint64_t depth_peel_dummy_bg_id, uint32_t pass_sample_count, bool pass_alpha_to_coverage,
    const SceneSampledOrigins* sampled_origins, DvzDiagnosticReport* report,
    SceneDrawPacket* draws, uint32_t* draw_count_out);
DvzPanelDesc
_render_desc_framebuffer_rect(const DvzPanelDesc* desc, const DvzFramePlanEmitConfig* cfg);
bool _emitter_emit_render_multi_draws(
    DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    const DvzFramePlanEmitConfig* cfg, uint64_t render_pass_id, const SceneDrawPacket* draws,
    uint32_t draw_count, DvzSceneRasterTarget raster_target, SceneRenderStateCache* cache);
void _emit_target_extent(const DvzFramePlanEmitConfig* cfg, uint32_t* width, uint32_t* height);
const DvzFrameGraphResource*
_graph_resource_by_id(const DvzFramePlan* plan, const char* resource_id);
const DvzFrameGraphPass* _graph_pass_by_composition_provider(
    const DvzFramePlan* plan, const char* panel_id, DvzSceneWorkProviderKey provider,
    uint32_t occurrence);
const DvzSceneResolvedPass*
_graph_composition_pass(const DvzFramePlan* plan, const DvzFrameGraphPass* pass);
bool _graph_composition_pass_reads_product_kind(
    const DvzFramePlan* plan, const DvzFrameGraphPass* pass, DvzRenderProductKind kind);
const DvzFrameGraphResource* _graph_composition_scratch_resource(
    const DvzFramePlan* plan, const DvzFrameGraphPass* pass, DvzSceneScratchKind kind,
    DvzSceneWorkBindingUsage usage);
const DvzFrameGraphPass*
_graph_pass_for_render(const DvzFramePlan* plan, const DvzFramePlanNode* render);
const DvzFramePlanNode*
_graph_render_for_pass(const DvzFramePlan* plan, const DvzFrameGraphPass* pass);
uint32_t _graph_texture_usage_to_drp2(uint32_t usage_flags);
uint32_t _graph_access_usage_to_drp2(DvzFrameGraphAccessUsage usage);
DvzFrameGraphAccessUsage _graph_depth_attachment_usage(const DvzFrameGraphAttachment* attachment);
uint32_t _graph_declared_texture_usage_to_drp2(const DvzFramePlan* plan, const char* resource_id);
DvzDrp2AttachmentLoadOp _graph_load_op_to_drp2(DvzFrameGraphAttachmentLoadOp op);
DvzDrp2AttachmentStoreOp _graph_store_op_to_drp2(DvzFrameGraphAttachmentStoreOp op);
DvzDrp2AttachmentAccess _graph_attachment_access_to_drp2(DvzFrameGraphAttachmentAccess access);
uint32_t _graph_resource_sample_count(const DvzFrameGraphResource* resource);
uint32_t _sample_count_lowered(uint32_t sample_count, uint32_t max_sample_count);
uint32_t _graph_resource_lowered_sample_count(
    const DvzFramePlanEmitter* emitter, const DvzFrameGraphResource* resource);
uint32_t _graph_render_pass_sample_count(
    const DvzFramePlanEmitter* emitter, const DvzFramePlan* plan, const DvzFrameGraphPass* pass);
bool _stream_apply_graph_color_ops(
    DvzDrp2CommandStream* stream, const DvzFrameGraphPass* pass, uint64_t final_color_id,
    const SceneGraphRuntimeTargets* targets);
bool _stream_apply_graph_depth(
    DvzDrp2CommandStream* stream, const DvzFrameGraphPass* pass, uint64_t depth_id);
bool _graph_runtime_targets_add(
    SceneGraphRuntimeTargets* targets, const char* resource_id, uint64_t texture_id);
void _graph_runtime_targets_destroy(SceneGraphRuntimeTargets* targets);
uint64_t
_graph_runtime_targets_get(const SceneGraphRuntimeTargets* targets, const char* resource_id);
uint64_t _graph_runtime_texture_id_for_resource(
    const char* resource_id, uint64_t final_color_id, const SceneGraphRuntimeTargets* targets,
    uint64_t fallback_id);
uint64_t _graph_color_attachment_texture_id(
    const DvzFrameGraphPass* pass, uint32_t attachment_index, uint64_t final_color_id,
    const SceneGraphRuntimeTargets* targets, uint64_t fallback_id);
uint64_t _graph_sampled_read_texture_id(
    const DvzFrameGraphPass* pass, uint32_t read_index, uint64_t final_color_id,
    const SceneGraphRuntimeTargets* targets, uint64_t fallback_id);
bool _graph_typed_product_read_resource(
    const DvzFramePlan* plan, const DvzFrameGraphPass* pass, DvzRenderProductKind kind,
    const DvzFrameGraphResource** out);
bool _graph_resource_placement(
    const DvzFramePlan* plan, const DvzFrameGraphResource* resource,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterPlacement* out);
bool _graph_resolve_volume_occlusion_read(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanEmitConfig* cfg, const DvzFrameGraphPass* pass, uint64_t* out_id);
bool _graph_resolve_scene_occlusion_read(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanEmitConfig* cfg, const DvzFrameGraphPass* pass, uint64_t* out_id);
bool _graph_prepare_render_color_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFrameGraphPass* pass, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* out);
bool _runtime_resolve_texture_2d(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const char* key, uint32_t width,
    uint32_t height, uint32_t format, uint32_t usage, uint32_t sample_count, uint64_t* out_id);
void _runtime_scope_key(
    const DvzFramePlanEmitConfig* cfg, const char* base_key, char* out_key, size_t out_size);
bool _graph_resolve_texture_2d(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanEmitConfig* cfg, const DvzFrameGraphResource* resource, uint32_t width,
    uint32_t height, uint32_t fallback_format, uint64_t* out_id);
bool _graph_resolve_render_depth(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    const DvzFrameGraphPass** graph_pass, uint64_t* out_depth_id);
bool _emitter_prepare_presentation_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
bool _emitter_prepare_surface_resolve_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
bool _emitter_prepare_edl_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
bool _emitter_resolve_ambient_visibility_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const SceneWorkRuntime* ambient,
    const float origin[2], uint64_t consumer_key, uint64_t* out_bg_id);
bool _emitter_prepare_gtao_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
bool _emitter_prepare_wboit_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, uint64_t color_id, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
bool _depth_peel_resolve_sampled_bind_group(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFrameGraphPass* pass, const SceneGraphRuntimeTargets* targets, uint32_t binding_set,
    const char* key, uint64_t bgl_id, uint64_t sampler_id, uint64_t* out_bg_id);
bool _emitter_prepare_depth_peel_targets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, uint64_t color_id, const DvzFramePlanEmitConfig* cfg,
    SceneGraphRuntimeTargets* graph_targets, SceneWorkRuntime* out);
const SceneWorkRuntime* _work_runtime_for_render(
    const SceneWorkRuntime* runtimes, uint32_t count, const DvzFramePlanNode* render);
const SceneWorkRuntime* _work_runtime_for_provider_panel(
    const SceneWorkRuntime* runtimes, uint32_t count, DvzSceneWorkProviderKey provider,
    const char* panel_id);
const SceneRenderBatch* _render_batch_for_node(
    const SceneRenderBatch* batches, uint32_t count, const DvzFramePlanNode* render);
bool _emitter_emit_wboit_resolve(
    DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    const DvzPanelDesc* viewport, uint64_t render_pass_id, const SceneWorkRuntime* runtime);
bool _emitter_emit_render_multi(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanNode* readback, bool clear,
    const DvzFramePlanEmitConfig* cfg, SceneRenderStateCache* cache, DvzDiagnosticReport* report);
bool _emitter_emit_scene_figure_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg, bool needs_depth,
    DvzDiagnosticReport* report);
bool _plan_has_graph_render_passes(const DvzFramePlan* plan);
bool _emitter_emit_scene_graph_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg,
    DvzDiagnosticReport* report);
bool _emitter_emit_render_compat(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const uint64_t* vertex_buffer_ids,
    uint32_t vertex_buffer_count, const DvzFramePlanNode* readback, bool clear,
    const DvzFramePlanEmitConfig* cfg, SceneRenderStateCache* cache, DvzDiagnosticReport* report);
bool _emitter_emit_plain_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const uint64_t* fallback_vertex_buffer_ids, uint32_t fallback_vertex_buffer_count,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg,
    DvzDiagnosticReport* report);
bool _emitter_emit_compute_passes(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanEmitConfig* cfg, DvzDiagnosticReport* report);
bool _emitter_emit_clear_only(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* clear_node,
    const DvzFramePlanNode* readback, bool clear, const DvzFramePlanEmitConfig* cfg);
bool _emitter_emit_texture_render(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, uint64_t texture_id,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg);
bool _emitter_emit_compute_assisted_render(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* compute,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg);
