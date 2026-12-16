/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene visual pipeline helpers                                                                */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_storage_window.h"
#include "datoviz/render_types.h"
#include "frame_plan/emit.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

typedef enum
{
    DVZ_SCENE_VISUAL_DESC_NONE = 0,
    DVZ_SCENE_VISUAL_DESC_POINT,
    DVZ_SCENE_VISUAL_DESC_PIXEL,
    DVZ_SCENE_VISUAL_DESC_SPLAT,
    DVZ_SCENE_VISUAL_DESC_MARKER,
    DVZ_SCENE_VISUAL_DESC_SPHERE,
    DVZ_SCENE_VISUAL_DESC_SEGMENT,
    DVZ_SCENE_VISUAL_DESC_PATH,
    DVZ_SCENE_VISUAL_DESC_PRIMITIVE,
    DVZ_SCENE_VISUAL_DESC_TEXTURED_MESH,
    DVZ_SCENE_VISUAL_DESC_IMAGE,
    DVZ_SCENE_VISUAL_DESC_LABELS_SINT,
    DVZ_SCENE_VISUAL_DESC_LABELS_UINT,
    DVZ_SCENE_VISUAL_DESC_GLYPH,
    DVZ_SCENE_VISUAL_DESC_VOLUME,
    DVZ_SCENE_VISUAL_DESC_VOLUME_LABELS_SINT,
    DVZ_SCENE_VISUAL_DESC_VOLUME_LABELS_UINT,
    DVZ_SCENE_VISUAL_DESC_STOCK_MARKER,
} DvzSceneVisualDescKind;



typedef enum
{
    DVZ_SCENE_POINT_LIKE_POINT = 0,
    DVZ_SCENE_POINT_LIKE_PIXEL,
    DVZ_SCENE_POINT_LIKE_MARKER,
    DVZ_SCENE_POINT_LIKE_SPHERE,
} DvzScenePointLikeKind;



typedef enum
{
    DVZ_SCENE_POINT_LIKE_LOWERING_NATIVE_POINTS = 0,
    DVZ_SCENE_POINT_LIKE_LOWERING_INSTANCED_QUADS,
} DvzScenePointLikeLowering;



typedef enum
{
    DVZ_SCENE_VISUAL_LAYER_NONE = 0,
    DVZ_SCENE_VISUAL_LAYER_SURFACE_OPAQUE,
    DVZ_SCENE_VISUAL_LAYER_SURFACE_MASKED,
    DVZ_SCENE_VISUAL_LAYER_TRANSPARENT,
    DVZ_SCENE_VISUAL_LAYER_VOLUME,
    DVZ_SCENE_VISUAL_LAYER_PAINT,
    DVZ_SCENE_VISUAL_LAYER_OVERLAY,
    DVZ_SCENE_VISUAL_LAYER_QUERY,
} DvzSceneVisualLayer;



typedef enum
{
    DVZ_SCENE_VISUAL_PRODUCT_CAP_NONE = 0x0000,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_SCENE_COLOR = 0x0001,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_SURFACE_DEPTH = 0x0002,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_SURFACE_NORMAL = 0x0004,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_SURFACE_COVERAGE = 0x0008,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_CONSUME_AMBIENT_VISIBILITY = 0x0010,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_CONSUME_SCENE_OCCLUSION_DEPTH = 0x0020,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_VOLUME_FIRST_HIT_DEPTH = 0x0040,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_TRANSPARENT_ACCUMULATION = 0x0080,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_TRANSPARENT_TRANSMITTANCE = 0x0100,
    DVZ_SCENE_VISUAL_PRODUCT_CAP_PRODUCE_TRANSPARENT_PEEL_DEPTH = 0x0200,
} DvzSceneVisualProductCaps;



typedef enum
{
    DVZ_SCENE_VISUAL_PHASE_NONE = 0x00,
    DVZ_SCENE_VISUAL_PHASE_SURFACE_CAPTURE = 0x01,
    DVZ_SCENE_VISUAL_PHASE_OPAQUE_SHADING = 0x02,
    DVZ_SCENE_VISUAL_PHASE_TRANSPARENT_SHADING = 0x04,
    DVZ_SCENE_VISUAL_PHASE_VOLUME_SHADING = 0x08,
    DVZ_SCENE_VISUAL_PHASE_OVERLAY = 0x10,
    DVZ_SCENE_VISUAL_PHASE_QUERY = 0x20,
    DVZ_SCENE_VISUAL_PHASE_PAINT = 0x40,
} DvzSceneVisualPhaseParticipation;



typedef struct DvzSceneVisualDesc
{
    DvzSceneVisualDescKind kind;
    uint32_t visual_type;
    DvzScenePointLikeKind point_like_kind;
    bool has_normal;
    bool depth_test_enabled;
    DvzCompareOp depth_compare_op;
    DvzPrimitiveTopology topology;
    uint64_t vbuf_ids[DVZ_SCENE_MAX_NODE_RESOURCES];
    uint32_t vbuf_count;
    uint64_t index_buffer_id;
    uint64_t material_buffer_id;
    uint64_t panel_light_buffer_id;
    uint64_t item_state_style_buffer_id;
    uint64_t item_state_words_buffer_id;
    uint64_t image_texture_id;
    bool image_pixel_space;
    // Nonlinear-axis image: a third vertex buffer carries the inverse-sampling rows.
    bool image_scaled;
    // Projected-panel image: the inverse-sampling rows invert the panel projection.
    bool image_projected;
    bool image_nearest_sampler;
    bool image_hanning_sampler;
    DvzColorRole image_color_role;
    uint32_t labels_visual_index;
    DvzLabelsState labels_state;
    uint32_t labels_lookup_count;
    uint32_t labels_lookup[DVZ_SCENE_LABELS_LOOKUP_CAPACITY][4];
    uint32_t glyph_atlas_encoding;
    float glyph_distance_range_px;
    DvzFramePlanSymbolPaint symbol_paint;
    uint64_t volume_texture_id;
    uint64_t volume_transfer_texture_id;
    uint64_t volume_label_lookup_buffer_id;
    uint64_t volume_label_lookup_buffer_size;
    uint32_t volume_visual_index;
    bool depth_cue_enabled;
    bool point_style_enabled;
    bool has_item_state;
    bool has_indexed_item_state;
    bool has_surface_quad;
    bool has_fragment_clip;
    bool volume_transfer_rgba;
    DvzColorRole volume_color_role;
    bool scene_occluded;
    DvzSceneOcclusionDesc scene_occlusion;
    bool volume_occluded;
    DvzVolumeOcclusionDesc volume_occlusion;
    DvzVolumeState volume_state;
    // Query-only RG32 input: integer token and float alpha bits.
    bool query_explicit_ids;
    bool has_item_range;
    uint32_t item_range_first;
    uint32_t item_range_count;
    /* Storage-pulled quads: read-only vertex-stage row arrays bound per window in set 1, with
     * no vertex buffer. storage_item_count is the logical item count N, kept apart from the
     * window-local index count. */
    uint32_t storage_input_count;
    uint64_t storage_buffer_ids[DVZ_SCENE_STORAGE_INPUT_MAX];
    uint32_t storage_strides[DVZ_SCENE_STORAGE_INPUT_MAX];
    uint32_t storage_item_count;
    uint32_t storage_window_items;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t instance_count;
    bool has_instance_transform;
    const char* index_format;
    /* Path series envelope: instanced segment quads produced by the envelope compute passes. */
    bool path_envelope;
    /* Dashed stroked path: one extra per-vertex arc buffer produced by the dash scan passes. */
    bool path_dash;
} DvzSceneVisualDesc;


typedef struct DvzSceneVisualPassCaps
{
    DvzSceneVisualDescKind kind;
    DvzAlphaMode alpha_mode;
    DvzControllerMode controller_mode;
    DvzSceneVisualLayer layer;
    uint32_t product_caps;
    uint32_t phase_participation;
    bool fixed_controller;
    bool has_normals;
    bool depth_test_enabled;
    bool draws_in_opaque_pass;
    bool draws_in_wboit_pass;
    bool draws_in_depth_peel_pass;
    bool draws_in_transparent_blend_pass;
    bool uses_source_over_blend;
    bool writes_color;
    bool writes_depth;
    bool can_write_depth;
    bool can_depth_test;
    bool samples_depth;
    bool needs_depth_attachment;
    bool eligible_for_depth_postprocess;
    bool eligible_for_gbuffer;
    bool uses_common_set;
    bool needs_material_layout;
    bool uses_material_set;
    bool uses_image_set;
    bool uses_labels_set;
    bool uses_glyph_set;
    bool uses_volume_set;
    bool supports_depth_cue;
    bool depth_cue_enabled;
} DvzSceneVisualPassCaps;



typedef struct DvzSceneVisualShaderDesc
{
    char vertex_key[64];
    char fragment_key[64];
    char pipeline_key[96];
    const char* vertex_glsl;
    const char* fragment_glsl;
    const char* vertex_wgsl;
    const char* fragment_wgsl;
    const char* vertex_spirv_key;
    const char* fragment_spirv_key;
    const char* builtin_family;
    const char* builtin_variant;
    uint32_t builtin_version;
    const char* builtin_pipeline;
    uint32_t builtin_pipeline_version;
    // Transparent output: the fragment stage writes alpha 1 for surviving OPAQUE/MASK fragments.
    bool opaque_alpha_one;
    // DATA draw on a POLAR panel: the fragment stage discards outside the drawn sector.
    bool polar_clip;
    // Typed built-in identity of the fragment source (a DvzSceneBuiltinShader value). Derived
    // define variants keep it; a replacement by another built-in updates it; anything else
    // leaves has_fragment_builtin false.
    bool has_fragment_builtin;
    uint32_t fragment_builtin;
} DvzSceneVisualShaderDesc;



// Several vertex attributes may share one resource binding. Match the runtime attribute limit.
#define DVZ_SCENE_MAX_VERTEX_ATTRS 16

typedef struct DvzSceneVisualPipelineDesc
{
    uint32_t vertex_buffer_count;
    // Read-only vertex-stage storage inputs appended to the set-1 material layout; non-zero
    // requires zero vertex buffers, bindings and attributes.
    uint32_t storage_input_count;
    DvzPrimitiveTopology topology;
    uint32_t binding_count;
    uint32_t attr_count;
    uint32_t strides[DVZ_SCENE_MAX_VERTEX_ATTRS];
    uint32_t step_modes[DVZ_SCENE_MAX_VERTEX_ATTRS];
    uint32_t bindings[DVZ_SCENE_MAX_VERTEX_ATTRS];
    uint32_t locations[DVZ_SCENE_MAX_VERTEX_ATTRS];
    DvzFormat formats[DVZ_SCENE_MAX_VERTEX_ATTRS];
    uint32_t offsets[DVZ_SCENE_MAX_VERTEX_ATTRS];
    bool needs_common_layout;
    bool needs_image_layout;
    bool uses_textured_mesh_layout;
    bool needs_labels_layout;
    bool needs_glyph_layout;
    // A pass can expand point items into quads while picking still draws points.
    bool expand_points_to_quads;
    bool needs_volume_layout;
    bool needs_material_layout;
    bool needs_item_state_style_layout;
    bool needs_indexed_item_state_layout;
    bool needs_scene_occlusion_layout;
    bool needs_ambient_visibility_layout;
    bool has_depth_state;
    bool depth_write_enabled;
    DvzCompareOp depth_compare_op;
    bool has_raster_state;
    DvzCullMode cull_mode;
    DvzFrontFace front_face;
    bool alpha_to_coverage;
} DvzSceneVisualPipelineDesc;



typedef struct DvzSceneVisualBindDesc
{
    bool uses_common_set0;
    bool uses_fixed_common;
    DvzControllerMode controller_mode;
    bool uses_image_set1;
    bool uses_textured_mesh_set1;
    bool image_nearest_sampler;
    bool image_hanning_sampler;
    uint64_t image_texture_id;
    DvzColorRole image_color_role;
    bool uses_labels_set1;
    uint64_t labels_texture_id;
    uint32_t labels_visual_index;
    DvzLabelsState labels_state;
    uint32_t labels_lookup_count;
    uint32_t labels_lookup[DVZ_SCENE_LABELS_LOOKUP_CAPACITY][4];
    bool uses_glyph_set1;
    uint64_t glyph_texture_id;
    uint32_t glyph_atlas_encoding;
    float glyph_distance_range_px;
    DvzFramePlanSymbolPaint symbol_paint;
    bool uses_volume_set1;
    uint64_t volume_texture_id;
    uint64_t volume_transfer_texture_id;
    uint64_t volume_label_lookup_buffer_id;
    uint64_t volume_label_lookup_buffer_size;
    uint64_t volume_depth_texture_id;
    uint32_t volume_visual_index;
    uint32_t volume_bind_variant;
    bool volume_transfer_rgba;
    DvzColorRole volume_color_role;
    bool volume_occluded;
    DvzVolumeOcclusionDesc volume_occlusion;
    DvzVolumeState volume_state;
    bool uses_material_set1;
    uint64_t material_buffer_id;
    uint64_t panel_light_buffer_id;
    bool uses_item_state_style_set1;
    uint64_t item_state_style_buffer_id;
    uint64_t item_state_words_buffer_id;
    bool uses_scene_occlusion_set2;
    uint64_t scene_occlusion_depth_texture_id;
    DvzSceneOcclusionDesc scene_occlusion;
    float sampled_panel_origin[2];   /* sampled depth origin O - C in consumer pixels       */
    float scene_occlusion_origin[2]; /* scene-occlusion origin O - C in consumer pixels     */
    uint64_t sampled_consumer_key;   /* owned consumer attachment identity, zero if global   */
} DvzSceneVisualBindDesc;


typedef struct DvzSceneVisualDrawDesc
{
    uint32_t first_vertex;
    uint32_t vertex_count;
    uint32_t first_instance;
    uint32_t instance_count;
    bool indexed;
    uint64_t index_buffer_id;
    uint32_t first_index;
    uint32_t index_count;
    int32_t base_vertex;
    const char* index_format;
} DvzSceneVisualDrawDesc;



typedef struct DvzScenePointLoweringDesc
{
    DvzScenePointLikeKind kind;
    DvzScenePointLikeLowering lowering;
    DvzPrimitiveTopology topology;
    uint32_t vertex_step_mode;
    uint32_t draw_vertex_count;
    uint32_t draw_instance_count;
} DvzScenePointLikeLoweringDesc;



uint64_t _scene_visual_resource_by_role(
    const ConverterState* state, const uint64_t* ids, uint32_t n, DvzFramePlanResourceRole role);

bool _emitter_resolve_render_vertex_buffers(
    DvzFramePlanEmitter* emitter, const DvzFramePlanNode* render, uint64_t* out_ids,
    uint32_t* out_count);

bool _scene_render_visual_has_position_resource(
    DvzFramePlanEmitter* emitter, const DvzFramePlanNode* render, uint32_t visual_index);

bool _scene_visual_desc_from_render(
    DvzFramePlanEmitter* emitter, const DvzFramePlanNode* render, uint32_t visual_index,
    DvzSceneVisualDesc* out, const char** error);

bool _scene_visual_pass_caps_from_visual(
    const DvzVisual* visual, const DvzPanelAttach* attach, DvzSceneVisualPassCaps* out);

bool _scene_visual_pass_caps_from_desc(
    const DvzSceneVisualDesc* visual, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneVisualPassCaps* out);

void _scene_visual_pass_caps_resolve(
    DvzSceneVisualDescKind kind, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    bool has_normals, bool has_material_resource, bool depth_cue_enabled, bool depth_test_enabled,
    DvzSceneVisualLayer baseline_layer, uint32_t baseline_product_caps,
    uint32_t baseline_phase_participation, DvzSceneVisualPassCaps* out);

bool _scene_visual_shader_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

bool _scene_visual_pipeline_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth, bool wboit_accumulation,
    DvzAlphaMode alpha_mode, DvzControllerMode controller_mode, DvzSceneShaderFormat shader_format,
    DvzSceneVisualPipelineDesc* out);

bool _scene_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out);

bool _scene_visual_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);

bool _scene_point_like_lowering_desc(
    DvzScenePointLikeKind kind, DvzSceneShaderFormat shader_format, uint32_t item_count,
    DvzScenePointLikeLoweringDesc* out);

bool _scene_render_needs_depth(DvzFramePlanEmitter* emitter, const DvzFramePlanNode* render);
