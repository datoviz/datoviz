/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Mesh visual internals                                                                        */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_emit/visual_lowering.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/* The first four vertex attributes pack four cyclic xyz corners and stroke parameters. */
typedef struct DvzSurfaceQuadVertex
{
    float corners[4][4];
    DvzColor edge;
} DvzSurfaceQuadVertex;



bool _scene_mesh_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering);

bool _scene_mesh_visual_lowering(const DvzVisual* visual, DvzVisualLowering* out);

bool _scene_mesh_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error);

bool _scene_mesh_visual_bounds(const DvzVisual* visual, DvzBounds* out, bool* out_force_3d);

bool _scene_mesh_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out);

bool _scene_mesh_visual_pipeline_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneShaderFormat shader_format, DvzSceneVisualPipelineDesc* out);

bool _scene_mesh_visual_shader_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

bool _scene_mesh_visual_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);

bool _scene_mesh_visual_query_target_count(
    const DvzVisual* visual, DvzSceneTargetKind target, uint32_t* out_count);

const char* _scene_mesh_profile_error(const DvzVisual* visual);

const char* _scene_mesh_fragment_clip_error(const DvzVisual* visual);
