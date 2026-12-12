/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene axis-scale stage: per-attachment scaled geometry of nonlinear 2D axes                 */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "core/coord_transform_internal.h"
#include "frame_plan/frame_plan.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzScaleStage DvzScaleStage;



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DVZ_SCALE_STAGE_DRAW_LINEAR = 0, /* source resources, no rewrite */
    DVZ_SCALE_STAGE_DRAW_SCALED,     /* metadata rewritten to the attachment's scaled variant */
    DVZ_SCALE_STAGE_DRAW_SKIP,       /* unsupported on a nonlinear panel: not drawn */
    DVZ_SCALE_STAGE_DRAW_FAILED,     /* the variant is missing: the emission fails */
} DvzScaleStageDraw;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_scale_stage_emit(
    const DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel,
    const DvzPanelAttach* attach, DvzVisual* visual, uint32_t visual_index);

DvzScaleStageDraw _scene_scale_stage_apply_meta(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* attach,
    const DvzVisual* visual, uint32_t visual_index, DvzFramePlanVisualMeta* meta);

bool _scene_scale_stage_sweep(DvzFigure* figure, DvzFramePlan* plan, bool* out_more);

void _scene_scale_stage_free(DvzVisual* visual);

float* _scene_scale_stage_positions(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual,
    const float* position, uint64_t count, uint32_t components);

uint32_t _scene_scale_stage_variant_count(const DvzVisual* visual);

uint64_t _scene_scale_stage_build_count(const DvzVisual* visual);

bool _scene_scale_stage_variant_info(
    const DvzVisual* visual, uint32_t index, uint64_t* out_signature, uint64_t* out_stamp,
    bool* out_unsupported);

bool _scene_scale_stage_tess_report(
    const DvzVisual* visual, uint64_t signature, DvzCoordTessReport* out);

bool _scene_scale_stage_coord_supported(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual);

bool _scene_scale_stage_attach_supported(const DvzVisual* visual);

uint32_t _scene_scale_stage_attach_state(
    const DvzPanel* panel, const DvzPanelAttach* attach, const DvzVisual* visual,
    DvzCoordTessReport* out_report);
