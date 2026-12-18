/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Point visual shader descriptors                                                              */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "point/internal.h"

#include "_assertions.h"
#include "_compat.h"
#include "registry/registry.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve point-like visual shader metadata.
 *
 * @param visual_name visual key stem
 * @param visual the visual descriptor
 * @param picking whether the render pass is a picking pass
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param format_tag shader-format cache-key suffix
 * @param out the output shader descriptor
 * @return whether a shader descriptor was resolved
 */
bool _scene_point_like_visual_shader_desc(
    const char* visual_name, const DvzSceneVisualDesc* visual, bool picking,
    bool wboit_accumulation, const char* format_tag, DvzSceneVisualShaderDesc* out)
{
    ANN(visual_name);
    ANN(visual);
    ANN(format_tag);
    ANN(out);

    bool point = visual->point_like_kind == DVZ_SCENE_POINT_LIKE_POINT;
    bool pixel = visual->point_like_kind == DVZ_SCENE_POINT_LIKE_PIXEL;
    bool marker = visual->point_like_kind == DVZ_SCENE_POINT_LIKE_MARKER;
    bool scaled_marker_pick = marker && visual->material_buffer_id != 0;
    bool point_like = point || pixel || marker;
    if (!point_like || (wboit_accumulation && (!point || picking)))
        return false;

    bool depth_cue = visual->depth_cue_enabled && (point || pixel);
    bool point_style = visual->point_style_enabled && point;
    bool item_state = visual->has_item_state && !picking && point_like;

    /* Item-state WBOIT keeps the item-state vertex stage, whose (color, cue, size) outputs match
     * the cue+style WBOIT fragment. Like the opaque item-state path, that one variant subsumes
     * style and depth cue: point material params always carry the (default filled) style and
     * a disabled cue has zero strength. */
    bool item_state_wboit = item_state && wboit_accumulation;
    const char* suffix = picking                    ? "_pick"
                         : item_state               ? "_item_state"
                         : point_style && depth_cue ? "_cue_style"
                         : point_style              ? "_style"
                         : depth_cue                ? "_cue"
                                                    : "";
    dvz_snprintf(
        out->vertex_key, sizeof(out->vertex_key), "_vs_%s%s%s", visual_name, suffix, format_tag);
    dvz_snprintf(
        out->fragment_key, sizeof(out->fragment_key), "_fs_%s%s%s%s", visual_name, suffix,
        wboit_accumulation ? "_wboit" : "", format_tag);
    dvz_snprintf(
        out->pipeline_key, sizeof(out->pipeline_key), "_pipe_%s%s%s%s", visual_name, suffix,
        wboit_accumulation ? "_wboit" : "", format_tag);

    DvzSceneBuiltinShader shader = DVZ_SCENE_BUILTIN_SHADER_POINT;
    if (marker)
        shader = picking     ? (scaled_marker_pick ? DVZ_SCENE_BUILTIN_SHADER_MARKER_PICK
                                           : DVZ_SCENE_BUILTIN_SHADER_PIXEL_PICK)
                 : item_state ? DVZ_SCENE_BUILTIN_SHADER_MARKER_ITEM_STATE
                             : DVZ_SCENE_BUILTIN_SHADER_MARKER;
    else if (pixel)
        shader = picking     ? DVZ_SCENE_BUILTIN_SHADER_PIXEL_PICK
                 : item_state ? DVZ_SCENE_BUILTIN_SHADER_PIXEL_ITEM_STATE
                 : depth_cue ? DVZ_SCENE_BUILTIN_SHADER_PIXEL_DEPTH_CUE
                             : DVZ_SCENE_BUILTIN_SHADER_PIXEL;
    else if (picking)
        shader = DVZ_SCENE_BUILTIN_SHADER_POINT_PICK;
    else if (item_state)
        shader = DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE;
    else if (point_style)
        shader = depth_cue ? DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE
                           : DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE;
    else
        shader =
            depth_cue ? DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE : DVZ_SCENE_BUILTIN_SHADER_POINT;

    if (item_state_wboit)
    {
        shader = DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE_WBOIT;
    }
    else if (wboit_accumulation)
    {
        shader = point_style && depth_cue ? DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE_WBOIT
                 : point_style           ? DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_WBOIT
                 : depth_cue             ? DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE_WBOIT
                                         : DVZ_SCENE_BUILTIN_SHADER_POINT_WBOIT;
    }
    _scene_shader_desc_set_builtin(out, shader);
    if (item_state_wboit)
    {
        out->vertex_glsl = _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE, false);
        out->vertex_wgsl = _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE, false);
    }
    _scene_shader_desc_set_identity(
        out, pixel ? "scene.pixel" : marker ? "scene.marker" : "scene.point",
        item_state_wboit           ? "item_state_wboit"
        : wboit_accumulation       ? (point_style && depth_cue ? "style_depth_cue_wboit"
                                     : point_style            ? "style_wboit"
                                     : depth_cue              ? "depth_cue_wboit"
                                                              : "wboit")
        : picking                  ? "pick"
        : item_state               ? "item_state"
        : point_style && depth_cue ? "style_depth_cue"
        : point_style              ? "style"
        : depth_cue                ? "depth_cue"
                                   : "default");
    if (!picking)
    {
        if (marker)
        {
            out->vertex_spirv_key = item_state ? "marker_item_state_vert" : "marker_vert";
            out->fragment_spirv_key = item_state ? "marker_item_state_frag" : "marker_frag";
        }
        else if (pixel)
        {
            out->vertex_spirv_key = item_state  ? "pixel_item_state_vert"
                                    : depth_cue ? "pixel_cue_vert"
                                                : "pixel_vert";
            out->fragment_spirv_key = item_state  ? "pixel_item_state_frag"
                                      : depth_cue ? "pixel_cue_frag"
                                                  : "pixel_frag";
        }
        else if (item_state)
        {
            out->vertex_spirv_key = "point_item_state_vert";
            out->fragment_spirv_key = "point_item_state_frag";
        }
        else if (point_style)
        {
            out->vertex_spirv_key = depth_cue ? "point_cue_style_vert" : "point_style_vert";
            out->fragment_spirv_key = depth_cue ? "point_cue_style_frag" : "point_style_frag";
        }
        else
        {
            out->vertex_spirv_key = depth_cue ? "point_cue_vert" : "point_vert";
            out->fragment_spirv_key = depth_cue ? "point_cue_frag" : "point_frag";
        }
    }
    else
    {
        out->vertex_spirv_key = scaled_marker_pick ? "marker_pick_vert" : pixel || marker ? "pixel_pick_vert" : "point_pick_vert";
        out->fragment_spirv_key = pixel || marker ? "pixel_pick_frag" : "point_pick_frag";
    }
    if (item_state_wboit)
        out->fragment_spirv_key = "point_cue_style_wboit_frag";
    else if (wboit_accumulation)
        out->fragment_spirv_key = point_style && depth_cue ? "point_cue_style_wboit_frag"
                                  : point_style           ? "point_style_wboit_frag"
                                  : depth_cue             ? "point_cue_wboit_frag"
                                                          : "point_wboit_frag";
    return true;
}



/**
 * Resolve point visual shader metadata.
 *
 * @param visual the visual descriptor
 * @param picking whether the render pass is a picking pass
 * @param wboit_accumulation whether the pass is an order-independent transparency pass
 * @param format_tag shader-format cache-key suffix
 * @param out the output shader descriptor
 * @return whether a shader descriptor was resolved
 */
bool _scene_point_visual_shader_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out)
{
    return _scene_point_like_visual_shader_desc(
        "point", visual, picking, wboit_accumulation, format_tag, out);
}
