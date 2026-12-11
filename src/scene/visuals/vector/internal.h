/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Vector visual internals                                                                      */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_emit/visual_lowering.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_vector_visual_lowering(const DvzVisual* visual, DvzVisualLowering* out);

/** Return pending derived uploads for the active vector representation. */
bool _scene_vector_visual_derived_upload_pending(const DvzVisual* visual);

bool _scene_vector_visual_source_usable(
    const DvzVisual* visual, const DvzVisualLowering* lowering);

bool _scene_vector_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error);

bool _scene_vector_visual_bounds(
    const DvzVisual* visual, DvzBounds* out, bool* out_force_3d);

bool _scene_vector_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out);

bool _scene_vector_visual_pipeline_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneShaderFormat shader_format, DvzSceneVisualPipelineDesc* out);

bool _scene_vector_visual_shader_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

bool _scene_vector_visual_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);



/* Scaled geometry on nonlinear 2D axes (scaled.c); see scene_emit/scale_build.h. */
typedef struct DvzScaledBuild DvzScaledBuild;
bool _scene_vector_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering);
uint64_t _scene_vector_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h);
bool _scene_vector_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build);
void _scene_vector_scaled_free(void* family_data);
