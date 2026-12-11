/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Primitive visual internals                                                                   */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_emit/visual_lowering.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_primitive_visual_lowering(const DvzVisual* visual, DvzVisualLowering* out);

bool _scene_primitive_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error);

bool _scene_primitive_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out);

bool _scene_primitive_visual_pipeline_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool pass_needs_depth,
    bool wboit_accumulation, DvzAlphaMode alpha_mode, DvzControllerMode controller_mode,
    DvzSceneShaderFormat shader_format, DvzSceneVisualPipelineDesc* out);

bool _scene_primitive_visual_shader_desc(
    const DvzSceneVisualDesc* visual, bool picking, bool wboit_accumulation,
    const char* format_tag, DvzSceneVisualShaderDesc* out);

bool _scene_primitive_visual_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out);



/* Scaled geometry on projected panels (scaled.c); see scene_emit/scale_build.h. */
typedef struct DvzScaledBuild DvzScaledBuild;
typedef struct DvzCoordChain DvzCoordChain;

/**
 * Return why a primitive has no DATA-interpolated fill on a projected panel, or NULL.
 *
 * @param visual the primitive visual
 * @return a warning text, or NULL when its triangles can be filled
 */
const char* _scene_primitive_fill_refusal(const DvzVisual* visual);

/**
 * Fold the primitive inputs of a scaled build (topology, index buffer, budget) into a stamp.
 *
 * @param figure the figure
 * @param visual the primitive visual
 * @param lowering the resolved lowering
 * @param h the current stamp
 * @return the new stamp
 */
uint64_t _scene_primitive_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h);

/**
 * Build the scaled form of a primitive: projected vertices, or a tessellated fill for DATA
 * interpolation on a projected panel.
 *
 * @param visual the primitive visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_primitive_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build);

/**
 * Tessellate de-indexed query triangles of a DATA-interpolated fill like its render variant.
 *
 * @param visual the primitive visual
 * @param chain the tessellating chain of the attachment
 * @param positions de-indexed source rows, three per triangle
 * @param ids query ids per source row
 * @param count source row count
 * @param out_positions output de-indexed projected rows (dvz_free), NULL when nothing is drawn
 * @param out_ids output ids, the source triangle id of each derived row (dvz_free)
 * @param out_count output row count
 * @return false on allocation failure
 */
bool _scene_primitive_query_fill(
    const DvzVisual* visual, const DvzCoordChain* chain, const float* positions,
    const uint32_t* ids, uint64_t count, float** out_positions, uint32_t** out_ids,
    uint64_t* out_count);
