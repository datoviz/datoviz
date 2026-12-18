/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene shader registry                                                                        */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/drp2/types.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_SCENE_BUILTIN_SHADER_FIXTURE,
    DVZ_SCENE_BUILTIN_SHADER_TEXTURE,
    DVZ_SCENE_BUILTIN_SHADER_COMPUTE_COPY,
    DVZ_SCENE_BUILTIN_SHADER_POINT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE,
    DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE,
    DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE,
    DVZ_SCENE_BUILTIN_SHADER_POINT_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PIXEL,
    DVZ_SCENE_BUILTIN_SHADER_PIXEL_DEPTH_CUE,
    DVZ_SCENE_BUILTIN_SHADER_PIXEL_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_SPLAT,
    DVZ_SCENE_BUILTIN_SHADER_SPLAT_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_POINT_PICK,
    DVZ_SCENE_BUILTIN_SHADER_PIXEL_PICK,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_PICK,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_LEGACY_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_POINT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_PIXEL_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_MARKER,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_BITMAP,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_DISTANCE,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_SEGMENT,
    DVZ_SCENE_BUILTIN_SHADER_SEGMENT_PICK,
    DVZ_SCENE_BUILTIN_SHADER_SEGMENT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_PATH,
    DVZ_SCENE_BUILTIN_SHADER_PATH_PICK,
    DVZ_SCENE_BUILTIN_SHADER_PATH_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE_PICK,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE_A2C,
    DVZ_SCENE_BUILTIN_SHADER_SPHERE_GBUFFER,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_PICK,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_VALID_U32,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED_ITEM_STATE,
    DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED,
    DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED_WBOIT,
    DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_GBUFFER_NORMAL,
    DVZ_SCENE_BUILTIN_SHADER_SURFACE_RESOLVE,
    DVZ_SCENE_BUILTIN_SHADER_IMAGE,
    DVZ_SCENE_BUILTIN_SHADER_IMAGE_PIXEL,
    DVZ_SCENE_BUILTIN_SHADER_LABELS_SINT,
    DVZ_SCENE_BUILTIN_SHADER_LABELS_UINT,
    DVZ_SCENE_BUILTIN_SHADER_LABELS_SINT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_LABELS_UINT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_GLYPH,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_SLICE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_SLICE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_SLICE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_COMPOSITE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_COMPOSITE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_MIP,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_COMPOSITE,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_QUERY_RG32,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_VOLUME_OCCLUSION_DEPTH,
    DVZ_SCENE_BUILTIN_SHADER_SCENE_OCCLUSION_DEPTH,
    DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM,
    DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_LIT,
    DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE,
    DVZ_SCENE_BUILTIN_SHADER_GTAO,
    DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE,
    DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION,
    DVZ_SCENE_BUILTIN_SHADER_EDL_RESOLVE,
    DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_FRONT,
    DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_BACK,
    DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_FRONT_LIT,
    DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_BACK_LIT,
    DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_COMPOSITE,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_LIT_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_VALID_U32_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_DEPTH_RG32,
    DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_DEPTH_RG32_CLIP,
    DVZ_SCENE_BUILTIN_SHADER_PATH_ENVELOPE,
    DVZ_SCENE_BUILTIN_SHADER_PATH_DASH,
    DVZ_SCENE_BUILTIN_SHADER_IMAGE_SCALED,
    DVZ_SCENE_BUILTIN_SHADER_IMAGE_PROJECTED,
    DVZ_SCENE_BUILTIN_SHADER_SURFACE_QUAD,
    DVZ_SCENE_BUILTIN_SHADER_STOCK_MARKER,
    DVZ_SCENE_BUILTIN_SHADER_MARKER_QUERY_U32,
    DVZ_SCENE_BUILTIN_SHADER_COUNT,
} DvzSceneBuiltinShader;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

const char* _shader_format_tag(const DvzFramePlanEmitConfig* cfg);

const char* _shader_format_token(const DvzFramePlanEmitConfig* cfg);

const char* _shader_source(const DvzFramePlanEmitConfig* cfg, const char* wgsl, const char* glsl);

void _render_vertex_shader_source(
    const DvzFramePlanEmitConfig* cfg, const char** wgsl, const char** glsl);

bool _emit_shader(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg);

bool _emit_shader_spirv(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg);

bool _emit_shader_variant(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one);

bool _scene_builtin_shader_alpha_coverage_contract(DvzSceneBuiltinShader shader);

bool _emit_shader_spirv_variant(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one);

bool _emit_shader_variant_polar(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one, bool polar_clip);

bool _emit_shader_spirv_variant_polar(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one, bool polar_clip);

bool _scene_builtin_shader_polar_clip(DvzSceneBuiltinShader shader);

char* _shader_glsl_variant(const char* glsl, const char* defines);

void _shader_glsl_variant_destroy(char* glsl);

char* _shader_wgsl_variant(
    const char* wgsl, bool legacy_srgb_blend, bool opaque_alpha_one, bool polar_clip);

char* _shader_wgsl_source_variant(const char* wgsl, const char* prefix);

char* _shader_wgsl_ambient_visibility_variant(const char* wgsl, bool* out_applied);

const char* _builtin_shader_resource_key(DvzSceneBuiltinShader shader, bool fragment);

/**
 * Look up an embedded GLSL fallback.
 * @param key shader resource key
 * @return source text or NULL when unavailable
 */
const char* _scene_resource_glsl(const char* key);

const char* _builtin_shader_glsl(DvzSceneBuiltinShader shader, bool fragment);

const char* _builtin_shader_wgsl(DvzSceneBuiltinShader shader, bool fragment);

const char* _fixture_vertex_wgsl(void);

const char* _fullscreen_vertex_wgsl(void);

const char* _fixture_fragment_wgsl(void);

const char* _texture_vertex_wgsl(void);

const char* _texture_fragment_wgsl(void);

const char* _compute_copy_wgsl(void);

/* Path envelope compute passes P0 to P4, in dispatch-role order. */
typedef enum
{
    DVZ_PATH_ENVELOPE_PASS_CLEAR = 0,
    DVZ_PATH_ENVELOPE_PASS_REDUCE,
    DVZ_PATH_ENVELOPE_PASS_ARG,
    DVZ_PATH_ENVELOPE_PASS_EMIT,
    DVZ_PATH_ENVELOPE_PASS_RESOLVE,
    DVZ_PATH_ENVELOPE_PASS_COUNT,
} DvzPathEnvelopePass;

const char* _path_envelope_compute_key(DvzPathEnvelopePass pass);

const char* _path_envelope_compute_glsl(DvzPathEnvelopePass pass);

const char* _path_envelope_compute_wgsl(DvzPathEnvelopePass pass);


/* Dash scan passes of stroked paths: segment lengths and tile scan, tile carries, resolve. */
typedef enum
{
    DVZ_PATH_DASH_PASS_SCAN = 0,
    DVZ_PATH_DASH_PASS_CARRY,
    DVZ_PATH_DASH_PASS_RESOLVE,
    DVZ_PATH_DASH_PASS_COUNT,
} DvzPathDashPass;

const char* _path_dash_compute_key(DvzPathDashPass pass);

const char* _path_dash_compute_glsl(DvzPathDashPass pass);

const char* _path_dash_compute_wgsl(DvzPathDashPass pass);
