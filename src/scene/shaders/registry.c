/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene shader registry                                                                        */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_shader_registry.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/fileio/fileio.h"



/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/

#ifndef DVZ_HAS_GLSL_SHADERS
#define DVZ_HAS_GLSL_SHADERS 0
#endif

#ifndef DVZ_HAS_PRECOMPILED_SHADERS
#define DVZ_HAS_PRECOMPILED_SHADERS 0
#endif

#ifndef DVZ_HAS_WGSL_SHADERS
#define DVZ_HAS_WGSL_SHADERS 0
#endif



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return an embedded GLSL shader source by registry key.
 *
 * @param key the generated shader resource key
 * @return the shader source, or NULL when unavailable
 */
const char* _scene_resource_glsl(const char* key)
{
#if DVZ_HAS_GLSL_SHADERS
    DvzSize size = 0;
    const char* source = dvz_resource_glsl(key, &size);
    if (source != NULL && size > 0)
        return source;
#else
    (void)key;
#endif
    return NULL;
}



/**
 * Return an embedded WGSL shader source by registry key.
 *
 * @param key the generated shader resource key
 * @return the shader source, or NULL when unavailable
 */
static const char* _resource_wgsl(const char* key)
{
#if DVZ_HAS_WGSL_SHADERS
    DvzSize size = 0;
    const char* source = dvz_resource_wgsl(key, &size);
    if (source != NULL && size > 0)
        return source;
#else
    (void)key;
#endif
    return NULL;
}



/**
 * Return the embedded shader resource key for a built-in shader stage.
 *
 * @param shader the built-in shader key
 * @param fragment whether to return the fragment-stage variant
 * @return the generated shader resource key, or NULL when unsupported
 */
const char* _builtin_shader_resource_key(DvzSceneBuiltinShader shader, bool fragment)
{
    switch (shader)
    {
    case DVZ_SCENE_BUILTIN_SHADER_FIXTURE:
        return fragment ? "fixture_frag" : "fixture_vert";
    case DVZ_SCENE_BUILTIN_SHADER_TEXTURE:
        return fragment ? "texture_frag" : "texture_vert";
    case DVZ_SCENE_BUILTIN_SHADER_COMPUTE_COPY:
        return fragment ? NULL : "compute_copy";
    case DVZ_SCENE_BUILTIN_SHADER_POINT:
        return fragment ? "point_frag" : "point_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE:
        return fragment ? "point_cue_frag" : "point_cue_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE:
        return fragment ? "point_style_frag" : "point_style_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE:
        return fragment ? "point_cue_style_frag" : "point_cue_style_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_WBOIT:
        return fragment ? "point_wboit_frag" : "point_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE_WBOIT:
        return fragment ? "point_cue_wboit_frag" : "point_cue_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_WBOIT:
        return fragment ? "point_style_wboit_frag" : "point_style_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE_WBOIT:
        return fragment ? "point_cue_style_wboit_frag" : "point_cue_style_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE:
        return fragment ? "point_item_state_frag" : "point_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL:
        return fragment ? "pixel_frag" : "pixel_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_DEPTH_CUE:
        return fragment ? "pixel_cue_frag" : "pixel_cue_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_ITEM_STATE:
        return fragment ? "pixel_item_state_frag" : "pixel_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPLAT:
        return fragment ? "splat_frag" : "splat_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPLAT_WBOIT:
        return fragment ? "splat_wboit_frag" : "splat_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_PICK:
        return fragment ? "point_pick_frag" : "point_pick_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_PICK:
        return fragment ? "pixel_pick_frag" : "marker_pick_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_LEGACY_QUERY_U32:
        return fragment ? "pixel_query_u32_frag" : "marker_legacy_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_PICK:
        return fragment ? "pixel_pick_frag" : "pixel_pick_vert";
    case DVZ_SCENE_BUILTIN_SHADER_POINT_QUERY_U32:
        return fragment ? "point_query_u32_frag" : "point_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_QUERY_U32:
        return fragment ? "pixel_query_u32_frag" : "pixel_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_QUERY_U32:
        return fragment ? "marker_query_u32_frag" : "marker_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER:
        return fragment ? "marker_frag" : "marker_vert";
    case DVZ_SCENE_BUILTIN_SHADER_STOCK_MARKER:
        return fragment ? "marker_stock_frag" : "marker_stock_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_BITMAP:
        return fragment ? "marker_bitmap_frag" : "marker_bitmap_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_DISTANCE:
        return fragment ? "marker_distance_frag" : "marker_distance_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_ITEM_STATE:
        return fragment ? "marker_frag" : "marker_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SEGMENT:
        return fragment ? "segment_frag" : "segment_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SEGMENT_PICK:
        return fragment ? "segment_pick_frag" : "segment_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SEGMENT_QUERY_U32:
        return fragment ? "segment_query_u32_frag" : "segment_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PATH:
        return fragment ? "path_frag" : "path_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PATH_PICK:
        return fragment ? "path_pick_frag" : "path_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PATH_QUERY_U32:
        return fragment ? "path_query_u32_frag" : "path_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PATH_ENVELOPE:
        return fragment ? "path_envelope_frag" : "path_envelope_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PATH_DASH:
        return fragment ? "path_dash_frag" : "path_dash_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE:
        return fragment ? "sphere_frag" : "sphere_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_ITEM_STATE:
        return fragment ? "sphere_frag" : "sphere_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_PICK:
        return fragment ? "sphere_pick_frag" : "sphere_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_QUERY_U32:
        return fragment ? "sphere_query_u32_frag" : "sphere_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_A2C:
        return fragment ? "sphere_a2c_frag" : "sphere_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_GBUFFER:
        return fragment ? "sphere_gbuffer_frag" : "sphere_gbuffer_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SURFACE_QUAD:
        return fragment ? "surface_quad_frag" : "surface_quad_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_CLIP:
        return fragment ? "primitive_clip_frag" : "primitive_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_CLIP:
        return fragment ? "primitive_lit_clip_frag" : "primitive_lit_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE_CLIP:
        return fragment ? "primitive_clip_frag" : "primitive_indexed_item_state_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE_CLIP:
        return fragment ? "primitive_lit_clip_frag" : "primitive_lit_indexed_item_state_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_CLIP:
        return fragment ? "wboit_accum_clip_frag" : "primitive_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_LIT_CLIP:
        return fragment ? "wboit_accum_lit_clip_frag" : "primitive_lit_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_VALID_U32_CLIP:
        return fragment ? "primitive_query_valid_u32_clip_frag"
                        : "primitive_query_valid_u32_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_DEPTH_RG32_CLIP:
        return fragment ? "primitive_query_depth_rg32_clip_frag"
                        : "primitive_query_valid_u32_clip_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE:
        return fragment ? "primitive_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE:
        return fragment ? "primitive_frag" : "primitive_indexed_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE:
        return fragment ? "primitive_lit_frag" : "primitive_lit_indexed_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_ITEM_STATE:
        return fragment ? "primitive_frag" : "primitive_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED:
        return fragment ? "primitive_frag" : "primitive_instanced_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED_ITEM_STATE:
        return fragment ? "primitive_frag" : "primitive_instanced_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_PICK:
        return fragment ? "primitive_pick_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_U32:
        return fragment ? "primitive_query_u32_frag" : "primitive_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_VALID_U32:
        return fragment ? "primitive_query_valid_u32_frag" : "primitive_query_valid_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_QUERY_DEPTH_RG32:
        return fragment ? "primitive_query_depth_rg32_frag" : "primitive_query_valid_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT:
        return fragment ? "primitive_lit_frag" : "primitive_lit_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_ITEM_STATE:
        return fragment ? "primitive_lit_frag" : "primitive_lit_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED:
        return fragment ? "primitive_lit_frag" : "primitive_lit_instanced_vert";
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED_ITEM_STATE:
        return fragment ? "primitive_lit_frag" : "primitive_lit_instanced_item_state_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED:
        return fragment ? "mesh_textured_frag" : "mesh_textured_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED_WBOIT:
        return fragment ? "mesh_textured_wboit_frag" : "mesh_textured_vert";
    case DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED_QUERY_U32:
        return fragment ? "mesh_textured_query_u32_frag" : "mesh_textured_query_u32_vert";
    case DVZ_SCENE_BUILTIN_SHADER_GBUFFER_NORMAL:
        return fragment ? "gbuffer_normal_frag" : "primitive_lit_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SURFACE_RESOLVE:
        return fragment ? "surface_resolve_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE:
        return fragment ? "image_frag" : "image_vert";
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_PIXEL:
        return fragment ? "image_frag" : "image_pixel_vert";
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_SCALED:
        return fragment ? "image_scaled_frag" : "image_scaled_vert";
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_PROJECTED:
        return fragment ? "image_projected_frag" : "image_scaled_vert";
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_SINT:
        return fragment ? "labels_sint_frag" : "image_vert";
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_UINT:
        return fragment ? "labels_uint_frag" : "image_vert";
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_SINT_QUERY_U32:
        return fragment ? "labels_sint_query_u32_frag" : "image_vert";
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_UINT_QUERY_U32:
        return fragment ? "labels_uint_query_u32_frag" : "image_vert";
    case DVZ_SCENE_BUILTIN_SHADER_GLYPH:
        return fragment ? "glyph_frag" : "glyph_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_SLICE:
        return fragment ? "volume_slice_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_SLICE:
        return fragment ? "volume_labels_sint_slice_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_SLICE:
        return fragment ? "volume_labels_uint_slice_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_COMPOSITE:
        return fragment ? "volume_labels_sint_composite_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_COMPOSITE:
        return fragment ? "volume_labels_uint_composite_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_MIP:
        return fragment ? "volume_mip_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_COMPOSITE:
        return fragment ? "volume_composite_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_QUERY_U32:
        return fragment ? "volume_query_u32_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_QUERY_RG32:
        return fragment ? "volume_query_rg32_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_QUERY_U32:
        return fragment ? "volume_labels_sint_query_u32_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_QUERY_U32:
        return fragment ? "volume_labels_uint_query_u32_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_OCCLUSION_DEPTH:
        return fragment ? "volume_occlusion_depth_frag" : "volume_slice_vert";
    case DVZ_SCENE_BUILTIN_SHADER_SCENE_OCCLUSION_DEPTH:
        return fragment ? "scene_occlusion_depth_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM:
        return fragment ? "wboit_accum_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_LIT:
        return fragment ? "wboit_accum_lit_frag" : "primitive_lit_vert";
    case DVZ_SCENE_BUILTIN_SHADER_WBOIT_RESOLVE:
        return fragment ? "wboit_resolve_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_GTAO:
        return fragment ? "gtao_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_GTAO_DENOISE:
        return fragment ? "gtao_denoise_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_GTAO_VISIBILITY_PRESENTATION:
        return fragment ? "gtao_visibility_present_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_EDL_RESOLVE:
        return fragment ? "edl_resolve_frag" : "fullscreen_vert";
    case DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_FRONT:
        return fragment ? "depth_peel_front_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_BACK:
        return fragment ? "depth_peel_back_frag" : "primitive_vert";
    case DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_FRONT_LIT:
        return fragment ? "depth_peel_front_lit_frag" : "primitive_lit_vert";
    case DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_BACK_LIT:
        return fragment ? "depth_peel_back_lit_frag" : "primitive_lit_vert";
    case DVZ_SCENE_BUILTIN_SHADER_DEPTH_PEEL_COMPOSITE:
        return fragment ? "depth_peel_composite_frag" : "fullscreen_vert";
    default:
        return NULL;
    }
}



/**
 * Append bytes to an owned shader source buffer.
 *
 * @param dst the source buffer pointer
 * @param len current byte length
 * @param cap current buffer capacity
 * @param src bytes to append
 * @param src_len number of bytes to append
 * @return whether the append succeeded
 */
static bool
_shader_builder_append(char** dst, size_t* len, size_t* cap, const char* src, size_t src_len)
{
    ANN(dst);
    ANN(len);
    ANN(cap);
    ANN(src);
    if (src_len == 0)
        return true;
    if (src_len > SIZE_MAX - *len - 1)
        return false;
    size_t need = *len + src_len + 1;
    if (need > *cap)
    {
        size_t next = *cap == 0 ? 4096 : *cap;
        while (next < need)
        {
            if (next > SIZE_MAX / 2)
                return false;
            next *= 2;
        }
        char* grown = (char*)dvz_realloc(*dst, next);
        if (grown == NULL)
            return false;
        *dst = grown;
        *cap = next;
    }
    dvz_memcpy(*dst + *len, *cap - *len, src, src_len);
    *len += src_len;
    (*dst)[*len] = '\0';
    return true;
}


/**
 * Return an embedded GLSL include source from an include filename.
 *
 * @param include_name include filename such as scene_material.glsl
 * @return embedded source, or NULL when unavailable
 */
static const char* _shader_include_source(const char* include_name)
{
    ANN(include_name);
    char key[128] = {0};
    dvz_strlcpy(key, include_name, sizeof(key));
    char* dot = strrchr(key, '.');
    if (dot != NULL)
        *dot = '\0';
    return _scene_resource_glsl(key);
}



/**
 * Return an embedded WGSL include source from an include filename.
 *
 * @param include_name include filename such as scene_material.wgsl
 * @return embedded source, or NULL when unavailable
 */
static const char* _shader_wgsl_include_source(const char* include_name)
{
    ANN(include_name);
    char key[128] = {0};
    dvz_strlcpy(key, include_name, sizeof(key));
    char* dot = strrchr(key, '.');
    if (dot != NULL)
        *dot = '\0';
    return _resource_wgsl(key);
}


/**
 * Recursively append a GLSL source with local includes resolved.
 *
 * @param dst the source buffer pointer
 * @param len current byte length
 * @param cap current buffer capacity
 * @param glsl input GLSL source
 * @param defines optional top-level defines inserted after #version
 * @param top_level whether this source is the top-level shader
 * @param depth include recursion depth
 * @return whether preprocessing succeeded
 */
static bool _shader_preprocess_into(
    char** dst, size_t* len, size_t* cap, const char* glsl, const char* defines, bool top_level,
    uint32_t depth)
{
    ANN(dst);
    ANN(len);
    ANN(cap);
    ANN(glsl);
    if (depth > 8)
        return false;

    const char* cursor = glsl;
    bool inserted_defines = !top_level || defines == NULL || defines[0] == '\0';
    while (*cursor != '\0')
    {
        const char* line_end = strchr(cursor, '\n');
        size_t line_len = line_end != NULL ? (size_t)(line_end - cursor + 1) : strlen(cursor);

        if (strncmp(cursor, "#include \"", 10) == 0)
        {
            const char* name_start = cursor + 10;
            const char* name_end = strchr(name_start, '"');
            if (name_end == NULL || (line_end != NULL && name_end > line_end))
                return false;
            char include_name[128] = {0};
            size_t name_len = (size_t)(name_end - name_start);
            if (name_len >= sizeof(include_name))
                return false;
            dvz_memcpy(include_name, sizeof(include_name), name_start, name_len);
            const char* include_source = _shader_include_source(include_name);
            if (include_source == NULL)
                return false;
            if (!_shader_preprocess_into(dst, len, cap, include_source, NULL, false, depth + 1))
                return false;
        }
        else
        {
            if (!_shader_builder_append(dst, len, cap, cursor, line_len))
                return false;
            if (!inserted_defines && strncmp(cursor, "#version", 8) == 0)
            {
                if (!_shader_builder_append(dst, len, cap, defines, strlen(defines)))
                    return false;
                inserted_defines = true;
            }
        }
        cursor += line_len;
    }
    if (!inserted_defines)
        return _shader_builder_append(dst, len, cap, defines, strlen(defines));
    return true;
}



/**
 * Recursively append a WGSL source with local includes resolved.
 *
 * @param dst the source buffer pointer
 * @param len current byte length
 * @param cap current buffer capacity
 * @param wgsl input WGSL source
 * @param depth include recursion depth
 * @return whether preprocessing succeeded
 */
/* Polar clip WGSL lines (polar_clip.wgsl): `//#polar ` lines are code in polar fragment variants,
 * `//#polar-decl ` lines also need a shader without common.wgsl; both are removed otherwise. */
#define DVZ_WGSL_POLAR_PREFIX      "//#polar "
#define DVZ_WGSL_POLAR_DECL_PREFIX "//#polar-decl "
/* `//#polar-include "name"` includes a file in polar variants only. The build-time embedding
 * expands `#include "..."` tokens anywhere in a line, so the polar form avoids that token. */
#define DVZ_WGSL_POLAR_INCLUDE_PREFIX "//#polar-include \""

typedef struct
{
    bool polar_clip;
    bool common_included;
    bool defer_polar;
} DvzWgslPreprocess;


static bool _shader_wgsl_preprocess_into(
    char** dst, size_t* len, size_t* cap, const char* wgsl, uint32_t depth, DvzWgslPreprocess* pp)
{
    ANN(dst);
    ANN(len);
    ANN(cap);
    ANN(wgsl);
    ANN(pp);
    if (depth > 8)
        return false;
    const size_t polar_len = strlen(DVZ_WGSL_POLAR_PREFIX);
    const size_t decl_len = strlen(DVZ_WGSL_POLAR_DECL_PREFIX);
    const size_t include_len = strlen(DVZ_WGSL_POLAR_INCLUDE_PREFIX);

    const char* cursor = wgsl;
    while (*cursor != '\0')
    {
        const char* line_end = strchr(cursor, '\n');
        size_t line_len = line_end != NULL ? (size_t)(line_end - cursor + 1) : strlen(cursor);
        const char* line = cursor;
        size_t length = line_len;
        cursor += line_len;

        // Polar lines: removed from the other variants, so their source is unchanged.
        // Ambient visibility resolves material includes before the final draw selects clipping.
        // Leave the polar directives intact for that second pass.
        if (pp->defer_polar && strncmp(line, "//#polar", 8) == 0)
        {
            if (!_shader_builder_append(dst, len, cap, line, length))
                return false;
            continue;
        }
        bool polar_include = false;
        if (length >= include_len &&
            strncmp(line, DVZ_WGSL_POLAR_INCLUDE_PREFIX, include_len) == 0)
        {
            if (!pp->polar_clip)
                continue;
            polar_include = true;
        }
        if (length >= decl_len && strncmp(line, DVZ_WGSL_POLAR_DECL_PREFIX, decl_len) == 0)
        {
            if (pp->polar_clip && !pp->common_included &&
                !_shader_builder_append(dst, len, cap, line + decl_len, length - decl_len))
                return false;
            continue;
        }
        if (length >= polar_len && strncmp(line, DVZ_WGSL_POLAR_PREFIX, polar_len) == 0)
        {
            if (!pp->polar_clip)
                continue;
            line += polar_len;
            length -= polar_len;
        }

        if (polar_include || strncmp(line, "#include \"", 10) == 0)
        {
            const char* name_start = polar_include ? line + include_len : line + 10;
            const char* name_end = strchr(name_start, '"');
            if (name_end == NULL || name_end >= line + length)
                return false;
            char include_name[128] = {0};
            size_t name_len = (size_t)(name_end - name_start);
            if (name_len >= sizeof(include_name))
                return false;
            dvz_memcpy(include_name, sizeof(include_name), name_start, name_len);
            const char* include_source = _shader_wgsl_include_source(include_name);
            if (include_source == NULL)
                return false;
            if (strcmp(include_name, "common.wgsl") == 0)
                pp->common_included = true;
            if (!_shader_wgsl_preprocess_into(dst, len, cap, include_source, depth + 1, pp))
                return false;
        }
        else if (!_shader_builder_append(dst, len, cap, line, length))
            return false;
    }
    return true;
}


/**
 * Create an owned GLSL variant with local includes resolved and optional defines inserted.
 *
 * @param glsl input GLSL source
 * @param defines defines to insert after #version, or NULL
 * @return owned preprocessed source, or NULL on failure
 */
char* _shader_glsl_variant(const char* glsl, const char* defines)
{
    if (glsl == NULL)
        return NULL;
    char* out = NULL;
    size_t len = 0;
    size_t cap = 0;
    if (!_shader_preprocess_into(&out, &len, &cap, glsl, defines, true, 0))
    {
        dvz_free(out);
        return NULL;
    }
    return out;
}



/**
 * Create an owned WGSL variant with local includes resolved.
 *
 * Every variant declares both color-pipeline constants, so shared includes can test them.
 *
 * @param wgsl input WGSL source
 * @param legacy_srgb_blend whether the legacy encoded-RGB pipeline is selected
 * @param opaque_alpha_one whether OPAQUE/MASK authored alpha is written as 1 (transparent output)
 * @param polar_clip whether the polar clip lines are kept (POLAR DATA fragment variants)
 * @return owned preprocessed source, free with dvz_free(), or NULL on failure
 */
char* _shader_wgsl_variant(
    const char* wgsl, bool legacy_srgb_blend, bool opaque_alpha_one, bool polar_clip)
{
    if (wgsl == NULL)
        return NULL;
    char* out = NULL;
    size_t len = 0;
    size_t cap = 0;
    const char* prefix = legacy_srgb_blend ? "const DVZ_LEGACY_SRGB_BLEND: bool = true;\n"
                                           : "const DVZ_LEGACY_SRGB_BLEND: bool = false;\n";
    const char* alpha_prefix = opaque_alpha_one ? "const DVZ_OPAQUE_ALPHA_ONE: bool = true;\n"
                                                : "const DVZ_OPAQUE_ALPHA_ONE: bool = false;\n";
    if (!_shader_builder_append(&out, &len, &cap, prefix, strlen(prefix)) ||
        !_shader_builder_append(&out, &len, &cap, alpha_prefix, strlen(alpha_prefix)))
    {
        dvz_free(out);
        return NULL;
    }
    // The build already inlines a resource's own includes, so common.wgsl (and its Viewport)
    // can be in the source without an `#include` line left for the preprocessor to see.
    DvzWgslPreprocess pp = {
        .polar_clip = polar_clip,
        .common_included = strncmp(wgsl, "struct Viewport {", 17) == 0 ||
                           strstr(wgsl, "\nstruct Viewport {") != NULL,
    };
    if (!_shader_wgsl_preprocess_into(&out, &len, &cap, wgsl, 0, &pp))
    {
        dvz_free(out);
        return NULL;
    }
    return out;
}


/**
 * Create an owned WGSL source with local includes resolved and an optional prefix prepended.
 *
 * WGSL has no preprocessor defines; module-scope constants are order-independent, so a variant
 * prepends declarations such as `const DVZ_GTAO_DENOISE_AXIS: i32 = 1;`.
 *
 * @param wgsl input WGSL source
 * @param prefix WGSL text prepended to the resolved source, or NULL
 * @return owned resolved source, or NULL on failure
 */
char* _shader_wgsl_source_variant(const char* wgsl, const char* prefix)
{
    if (wgsl == NULL)
        return NULL;
    char* out = NULL;
    size_t len = 0;
    size_t cap = 0;
    DvzWgslPreprocess pp = {.defer_polar = true};
    if ((prefix != NULL && !_shader_builder_append(&out, &len, &cap, prefix, strlen(prefix))) ||
        !_shader_wgsl_preprocess_into(&out, &len, &cap, wgsl, 0, &pp))
    {
        dvz_free(out);
        return NULL;
    }
    return out;
}



#define DVZ_AMBIENT_VISIBILITY_WGSL_BEGIN "// dvz-ambient-visibility-default-begin\n"
#define DVZ_AMBIENT_VISIBILITY_WGSL_END   "// dvz-ambient-visibility-default-end\n"

/* The WGSL form of the GLSL DVZ_AMBIENT_VISIBILITY block in scene_material.glsl: the r32float
 * product is read through the explicit O - C origin with textureLoad(). */
static const char* DVZ_AMBIENT_VISIBILITY_WGSL =
    "alias dvz_unfilterable_texture_2d = texture_2d<f32>;\n"
    "struct DvzAmbientVisibilityMapping {\n"
    "    origin: vec4f,\n"
    "}\n"
    "@group(3) @binding(0) var dvz_ambient_visibility_tex: dvz_unfilterable_texture_2d;\n"
    "// origin.xy is O - C: the visibility product origin minus this attachment's origin.\n"
    "@group(3) @binding(2) var<uniform> dvz_ambient_visibility_mapping: "
    "DvzAmbientVisibilityMapping;\n"
    "fn scene_ambient_visibility() -> f32 {\n"
    "    let extent = vec2i(textureDimensions(dvz_ambient_visibility_tex));\n"
    "    let texel = clamp(\n"
    "        vec2i(floor(dvz_scene_fragment_position.xy -\n"
    "                    dvz_ambient_visibility_mapping.origin.xy)),\n"
    "        vec2i(0), max(extent - vec2i(1), vec2i(0)));\n"
    "    return clamp(textureLoad(dvz_ambient_visibility_tex, texel, 0).r, 0.0, 1.0);\n"
    "}\n";



/**
 * Create the owned WGSL ambient-visibility variant of a material consumer.
 *
 * Shaders without the scene_material.wgsl default block are returned resolved and unchanged,
 * exactly as the GLSL define has no effect on them. A shader with the block must record
 * @builtin(position) into dvz_scene_fragment_position, otherwise the variant fails closed.
 *
 * @param wgsl input WGSL source
 * @param out_applied set to whether the lookup replaced the default block
 * @return owned resolved source, or NULL on failure
 */
char* _shader_wgsl_ambient_visibility_variant(const char* wgsl, bool* out_applied)
{
    ANN(out_applied);
    *out_applied = false;
    char* resolved = _shader_wgsl_source_variant(wgsl, NULL);
    if (resolved == NULL)
        return NULL;
    char* begin = strstr(resolved, DVZ_AMBIENT_VISIBILITY_WGSL_BEGIN);
    if (begin == NULL)
        return resolved;
    char* end = strstr(begin, DVZ_AMBIENT_VISIBILITY_WGSL_END);
    if (end == NULL || strstr(end, DVZ_AMBIENT_VISIBILITY_WGSL_BEGIN) != NULL ||
        strstr(resolved, "dvz_scene_fragment_position = ") == NULL)
    {
        dvz_free(resolved);
        return NULL;
    }
    end += strlen(DVZ_AMBIENT_VISIBILITY_WGSL_END);

    char* out = NULL;
    size_t len = 0;
    size_t cap = 0;
    bool ok =
        _shader_builder_append(&out, &len, &cap, resolved, (size_t)(begin - resolved)) &&
        _shader_builder_append(
            &out, &len, &cap, DVZ_AMBIENT_VISIBILITY_WGSL, strlen(DVZ_AMBIENT_VISIBILITY_WGSL)) &&
        _shader_builder_append(&out, &len, &cap, end, strlen(end));
    dvz_free(resolved);
    if (!ok)
    {
        dvz_free(out);
        return NULL;
    }
    *out_applied = true;
    return out;
}


/**
 * Destroy an owned GLSL variant returned by _shader_glsl_variant().
 *
 * @param glsl owned GLSL source
 */
void _shader_glsl_variant_destroy(char* glsl) { dvz_free(glsl); }


/**
 * Return the short shader-format tag used in runtime cache keys.
 *
 * @param cfg the emission configuration
 * @return "g" for GLSL, "w" otherwise
 */
const char* _shader_format_tag(const DvzFramePlanEmitConfig* cfg)
{
    bool legacy = cfg != NULL && cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
    if (cfg != NULL && cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL)
        return legacy ? "gl" : "g";
    return legacy ? "wl" : "w";
}



/**
 * Return the DRP2 shader-format token for a scene fixture emission config.
 *
 * @param cfg the emission config
 * @return the shader-format token
 */
const char* _shader_format_token(const DvzFramePlanEmitConfig* cfg)
{
    if (cfg != NULL && cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL)
        return "glsl";
    return "wgsl";
}



/**
 * Select shader source for a scene fixture emission config.
 *
 * @param cfg the emission config
 * @param wgsl the WGSL shader source
 * @param glsl the GLSL shader source
 * @return the selected shader source
 */
const char* _shader_source(const DvzFramePlanEmitConfig* cfg, const char* wgsl, const char* glsl)
{
    if (cfg != NULL && cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL)
        return glsl;
    return wgsl;
}



/**
 * Return the vertex shader source used for simple render emissions.
 *
 * @param cfg the emission config
 * @param wgsl output WGSL shader source
 * @param glsl output GLSL shader source
 */
void _render_vertex_shader_source(
    const DvzFramePlanEmitConfig* cfg, const char** wgsl, const char** glsl)
{
    if (cfg != NULL && cfg->fullscreen_triangle)
    {
        *wgsl = _resource_wgsl("fullscreen_vert");
        *glsl = _scene_resource_glsl("fullscreen_vert");
    }
    else
    {
        *wgsl = _resource_wgsl("fixture_vert");
        *glsl = _scene_resource_glsl("fixture_vert");
    }
}



/**
 * Emit a shader module command with the configured source format.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param wgsl the WGSL shader source
 * @param glsl the GLSL shader source
 * @param cfg the emission config
 * @return whether the command was appended
 */
bool _emit_shader(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg)
{
    return _emit_shader_variant(stream, id, stage, wgsl, glsl, cfg, false);
}



/**
 * Emit a shader module command with the configured source format and alpha variant.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param wgsl the WGSL shader source
 * @param glsl the GLSL shader source
 * @param cfg the emission config
 * @param opaque_alpha_one whether OPAQUE/MASK authored alpha is written as 1
 * @return whether the command was appended
 */
bool _emit_shader_variant(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one)
{
    return _emit_shader_variant_polar(stream, id, stage, wgsl, glsl, cfg, opaque_alpha_one, false);
}



/**
 * Emit a shader module command with the configured source format, alpha and polar-clip variant.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param wgsl the WGSL shader source
 * @param glsl the GLSL shader source
 * @param cfg the emission config
 * @param opaque_alpha_one whether OPAQUE/MASK authored alpha is written as 1
 * @param polar_clip whether the fragment discards outside the polar drawn sector
 * @return whether the command was appended
 */
bool _emit_shader_variant_polar(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* wgsl,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one, bool polar_clip)
{
    bool legacy = cfg != NULL && cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
    if (cfg != NULL && cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL)
    {
        char defines[160] = {0};
        dvz_snprintf(
            defines, sizeof(defines), "%s%s%s", legacy ? "#define DVZ_LEGACY_SRGB_BLEND 1\n" : "",
            opaque_alpha_one ? "#define DVZ_OPAQUE_ALPHA_ONE 1\n" : "",
            polar_clip ? "#define DVZ_POLAR_CLIP 1\n" : "");
        char* glsl_variant = _shader_glsl_variant(glsl, defines[0] != '\0' ? defines : NULL);
        if (glsl != NULL && glsl_variant == NULL)
            return false;
        bool ok = dvz_drp2_stream_create_shader_module_format(
            stream, id, stage, "glsl", glsl_variant != NULL ? glsl_variant : glsl);
        _shader_glsl_variant_destroy(glsl_variant);
        return ok;
    }

    char* wgsl_variant = _shader_wgsl_variant(wgsl, legacy, opaque_alpha_one, polar_clip);
    if (wgsl != NULL && wgsl_variant == NULL)
        return false;
    bool ok = dvz_drp2_stream_create_shader_module_format(
        stream, id, stage, "wgsl", wgsl_variant != NULL ? wgsl_variant : wgsl);
    dvz_free(wgsl_variant);
    return ok;
}



/**
 * Emit a shader using precompiled SPIR-V when available, or runtime GLSL otherwise.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param spirv_key the embedded SPIR-V resource key
 * @param glsl the GLSL fallback source
 * @param cfg the emission config
 * @return whether the command was appended
 */
bool _emit_shader_spirv(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg)
{
    return _emit_shader_spirv_variant(stream, id, stage, spirv_key, glsl, cfg, false);
}



/**
 * Emit a shader variant using precompiled SPIR-V when available, or runtime GLSL otherwise.
 *
 * Variant resource keys append `_legacy` and then `_alpha1` to the base key, matching the
 * `.legacy` and `.alpha1` SPIR-V files generated at build time.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param spirv_key the embedded SPIR-V resource key
 * @param glsl the GLSL fallback source
 * @param cfg the emission config
 * @param opaque_alpha_one whether OPAQUE/MASK authored alpha is written as 1
 * @return whether the command was appended
 */
bool _emit_shader_spirv_variant(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one)
{
    return _emit_shader_spirv_variant_polar(
        stream, id, stage, spirv_key, glsl, cfg, opaque_alpha_one, false);
}



/**
 * Emit a shader variant using precompiled SPIR-V, with the polar-clip variant.
 *
 * Variant resource keys append `_legacy`, `_polar` and then `_alpha1` to the base key, matching
 * the `.legacy`, `.polar` and `.alpha1` SPIR-V files generated at build time.
 *
 * @param stream the DRP2 stream
 * @param id the shader id
 * @param stage the shader stage
 * @param spirv_key the embedded SPIR-V resource key
 * @param glsl the GLSL fallback source
 * @param cfg the emission config
 * @param opaque_alpha_one whether OPAQUE/MASK authored alpha is written as 1
 * @param polar_clip whether the fragment discards outside the polar drawn sector
 * @return whether the command was appended
 */
bool _emit_shader_spirv_variant_polar(
    DvzDrp2CommandStream* stream, uint64_t id, const char* stage, const char* spirv_key,
    const char* glsl, const DvzFramePlanEmitConfig* cfg, bool opaque_alpha_one, bool polar_clip)
{
    bool legacy = cfg != NULL && cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_GLSL &&
                  cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
    bool variant = legacy || opaque_alpha_one || polar_clip;
#if DVZ_HAS_PRECOMPILED_SHADERS
    char variant_key[128] = {0};
    const char* resource_key = spirv_key;
    if (variant)
    {
        int n = dvz_snprintf(
            variant_key, sizeof(variant_key), "%s%s%s%s", spirv_key, legacy ? "_legacy" : "",
            polar_clip ? "_polar" : "", opaque_alpha_one ? "_alpha1" : "");
        if (n < 0 || (size_t)n >= sizeof(variant_key))
        {
            log_warn("precompiled built-in shader key '%s' (%s, variant) is too long; "
                     "falling back to runtime GLSL compilation", spirv_key, stage);
            return _emit_shader_variant_polar(
                stream, id, stage, NULL, glsl, cfg, opaque_alpha_one, polar_clip);
        }
        resource_key = variant_key;
    }
    DvzSize spv_size = 0;
    const unsigned char* spv = dvz_resource_shader(resource_key, &spv_size);
    if (spv != NULL && spv_size > 0)
        return dvz_drp2_stream_create_shader_module_spirv(
            stream, id, stage, spv, (uint64_t)spv_size);
    // This path is requested only for built-ins. Custom shader compilation uses _emit_shader().
    log_warn("precompiled built-in shader '%s' (%s) is missing; "
             "falling back to runtime GLSL compilation", resource_key, stage);
#else
    (void)spirv_key;
#endif
    if (variant)
        return _emit_shader_variant_polar(
            stream, id, stage, NULL, glsl, cfg, opaque_alpha_one, polar_clip);
    return dvz_drp2_stream_create_shader_module_format(stream, id, stage, "glsl", glsl);
}



/**
 * Return the fallback GLSL source for a built-in scene shader.
 *
 * @param shader the built-in shader key
 * @param fragment whether to return the fragment stage variant
 * @return the GLSL source, or NULL when the key/stage pair is invalid
 */
const char* _builtin_shader_glsl(DvzSceneBuiltinShader shader, bool fragment)
{
    const char* key = _builtin_shader_resource_key(shader, fragment);
    if (key == NULL)
        return NULL;
    return _scene_resource_glsl(key);
}



/**
 * Return whether a built-in fragment carries the polar clip hook (polar_clip.glsl/.wgsl).
 *
 * The 2D color fragments test the drawn annular sector of a POLAR panel in their DVZ_POLAR_CLIP
 * variant, including the lit, fragment-clip, depth-cue and WBOIT variants that 2D DATA draws can
 * select, the surface-capture normal fragment that lit 2D primitives use under ambient
 * occlusion, and the scene-occlusion depth fragment of 2D primitive occluders. Keep this list in sync with DVZ_POLAR_CLIP_FRAGMENTS in CMakeLists.txt. Other
 * built-in fragments (volumes, textured meshes, splats, depth peeling, 3D) have no polar variant:
 * the scale stage refuses their DATA attachments on a POLAR panel before draw planning.
 *
 * @param shader the built-in shader whose fragment stage is drawn
 * @return whether the fragment has a polar clip variant
 */
bool _scene_builtin_shader_polar_clip(DvzSceneBuiltinShader shader)
{
    static const char* const keys[] = {
        "path_frag",       "path_dash_frag",        "path_envelope_frag",
        "segment_frag",    "point_frag",            "point_style_frag",
        "point_item_state_frag", "pixel_frag",      "pixel_item_state_frag",
        "marker_frag",     "marker_bitmap_frag",    "marker_distance_frag",
        "marker_item_state_frag", "glyph_frag",     "image_frag",
        "image_scaled_frag", "image_projected_frag", "primitive_frag",
        "primitive_clip_frag", "primitive_lit_frag", "primitive_lit_clip_frag",
        "wboit_accum_frag", "wboit_accum_clip_frag", "wboit_accum_lit_frag",
        "wboit_accum_lit_clip_frag", "point_cue_frag", "pixel_cue_frag",
        "point_cue_style_frag", "point_wboit_frag", "point_style_wboit_frag",
        "point_cue_wboit_frag", "point_cue_style_wboit_frag", "gbuffer_normal_frag",
        "scene_occlusion_depth_frag",
    };
    const char* key = _builtin_shader_resource_key(shader, true);
    if (key == NULL)
        return false;
    for (uint32_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
    {
        if (strcmp(key, keys[i]) == 0)
            return true;
    }
    return false;
}



/**
 * Return whether a built-in color fragment honors the transparent alpha-one coverage contract.
 *
 * Transparent output draws OPAQUE and MASK colors with DVZ_OPAQUE_ALPHA_ONE. A fragment qualifies
 * when every authored alpha goes through sceneOpaqueAlpha()/sceneAlphaOutput() after rejection,
 * or when its alpha is only coverage or medium opacity (scalar volume slices and MIP). Keep this
 * list in sync with DVZ_OPAQUE_ALPHA_FRAGMENTS in CMakeLists.txt.
 *
 * @param shader the built-in shader whose fragment stage is drawn
 * @return whether the fragment may be drawn with ASSOCIATED_OPAQUE blending
 */
bool _scene_builtin_shader_alpha_coverage_contract(DvzSceneBuiltinShader shader)
{
    switch (shader)
    {
    case DVZ_SCENE_BUILTIN_SHADER_POINT:
    case DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE:
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE:
    case DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE:
    case DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL:
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_DEPTH_CUE:
    case DVZ_SCENE_BUILTIN_SHADER_PIXEL_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_SPLAT:
    case DVZ_SCENE_BUILTIN_SHADER_MARKER:
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_BITMAP:
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_DISTANCE:
    case DVZ_SCENE_BUILTIN_SHADER_MARKER_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_SEGMENT:
    case DVZ_SCENE_BUILTIN_SHADER_PATH:
    case DVZ_SCENE_BUILTIN_SHADER_PATH_ENVELOPE:
    case DVZ_SCENE_BUILTIN_SHADER_PATH_DASH:
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE:
    case DVZ_SCENE_BUILTIN_SHADER_SPHERE_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INSTANCED_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INSTANCED_ITEM_STATE:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_CLIP:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_CLIP:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_INDEXED_ITEM_STATE_CLIP:
    case DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_INDEXED_ITEM_STATE_CLIP:
    case DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED:
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE:
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_PIXEL:
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_SCALED:
    case DVZ_SCENE_BUILTIN_SHADER_IMAGE_PROJECTED:
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_SINT:
    case DVZ_SCENE_BUILTIN_SHADER_LABELS_UINT:
    case DVZ_SCENE_BUILTIN_SHADER_GLYPH:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_SLICE:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_MIP:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_SLICE:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_SLICE:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_SINT_COMPOSITE:
    case DVZ_SCENE_BUILTIN_SHADER_VOLUME_LABELS_UINT_COMPOSITE:
        return true;
    default:
        return false;
    }
}



/**
 * Return the WGSL source for a built-in scene shader.
 *
 * @param shader the built-in shader key
 * @param fragment whether to return the fragment stage variant
 * @return the WGSL source, or NULL when the key/stage pair has no WGSL variant
 */
const char* _builtin_shader_wgsl(DvzSceneBuiltinShader shader, bool fragment)
{
    // WGSL uses the same expanded texture quad for bitmap and distance-field symbols.
    // Only their fragment stages differ. GLSL has a separate distance vertex shader.
    if (!fragment && shader == DVZ_SCENE_BUILTIN_SHADER_MARKER_DISTANCE)
        shader = DVZ_SCENE_BUILTIN_SHADER_MARKER_BITMAP;
    const char* key = _builtin_shader_resource_key(shader, fragment);
    if (key == NULL)
        return NULL;
    return _resource_wgsl(key);
}



/**
 * Return the fixture vertex WGSL source.
 *
 * @return the WGSL source
 */
const char* _fixture_vertex_wgsl(void) { return _resource_wgsl("fixture_vert"); }



/**
 * Return the fullscreen triangle WGSL source.
 *
 * @return the WGSL source
 */
const char* _fullscreen_vertex_wgsl(void) { return _resource_wgsl("fullscreen_vert"); }



/**
 * Return the fixture fragment WGSL source.
 *
 * @return the WGSL source
 */
const char* _fixture_fragment_wgsl(void) { return _resource_wgsl("fixture_frag"); }



/**
 * Return the texture vertex WGSL source.
 *
 * @return the WGSL source
 */
const char* _texture_vertex_wgsl(void) { return _resource_wgsl("texture_vert"); }



/**
 * Return the texture fragment WGSL source.
 *
 * @return the WGSL source
 */
const char* _texture_fragment_wgsl(void) { return _resource_wgsl("texture_frag"); }



/**
 * Return the compute-copy WGSL source.
 *
 * @return the WGSL source
 */
const char* _compute_copy_wgsl(void) { return _resource_wgsl("compute_copy"); }



/**
 * Return the embedded resource key of one path envelope compute pass.
 *
 * The same key names the GLSL text, the precompiled SPIR-V and the WGSL text.
 *
 * @param pass the compute pass
 * @return the resource key, or NULL for an invalid pass
 */
const char* _path_envelope_compute_key(DvzPathEnvelopePass pass)
{
    switch (pass)
    {
    case DVZ_PATH_ENVELOPE_PASS_CLEAR:
        return "path_envelope_clear_comp";
    case DVZ_PATH_ENVELOPE_PASS_REDUCE:
        return "path_envelope_reduce_comp";
    case DVZ_PATH_ENVELOPE_PASS_ARG:
        return "path_envelope_arg_comp";
    case DVZ_PATH_ENVELOPE_PASS_EMIT:
        return "path_envelope_emit_comp";
    case DVZ_PATH_ENVELOPE_PASS_RESOLVE:
        return "path_envelope_resolve_comp";
    default:
        return NULL;
    }
}



/**
 * Return the GLSL source of one path envelope compute pass.
 *
 * @param pass the compute pass
 * @return the GLSL source, or NULL when unavailable
 */
const char* _path_envelope_compute_glsl(DvzPathEnvelopePass pass)
{
    const char* key = _path_envelope_compute_key(pass);
    return key != NULL ? _scene_resource_glsl(key) : NULL;
}



/**
 * Return the WGSL source of one path envelope compute pass.
 *
 * @param pass the compute pass
 * @return the WGSL source, or NULL when unavailable
 */
const char* _path_envelope_compute_wgsl(DvzPathEnvelopePass pass)
{
    const char* key = _path_envelope_compute_key(pass);
    return key != NULL ? _resource_wgsl(key) : NULL;
}



/**
 * Return the embedded resource key of one path dash scan pass.
 *
 * The same key names the GLSL text, the precompiled SPIR-V and the WGSL text.
 *
 * @param pass the compute pass
 * @return the resource key, or NULL for an invalid pass
 */
const char* _path_dash_compute_key(DvzPathDashPass pass)
{
    switch (pass)
    {
    case DVZ_PATH_DASH_PASS_SCAN:
        return "path_dash_scan_comp";
    case DVZ_PATH_DASH_PASS_CARRY:
        return "path_dash_carry_comp";
    case DVZ_PATH_DASH_PASS_RESOLVE:
        return "path_dash_resolve_comp";
    default:
        return NULL;
    }
}



/**
 * Return the GLSL source of one path dash scan pass.
 *
 * @param pass the compute pass
 * @return the GLSL source, or NULL when unavailable
 */
const char* _path_dash_compute_glsl(DvzPathDashPass pass)
{
    const char* key = _path_dash_compute_key(pass);
    return key != NULL ? _scene_resource_glsl(key) : NULL;
}



/**
 * Return the WGSL source of one path dash scan pass.
 *
 * @param pass the compute pass
 * @return the WGSL source, or NULL when unavailable
 */
const char* _path_dash_compute_wgsl(DvzPathDashPass pass)
{
    const char* key = _path_dash_compute_key(pass);
    return key != NULL ? _resource_wgsl(key) : NULL;
}
