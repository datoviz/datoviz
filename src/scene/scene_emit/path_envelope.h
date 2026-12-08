/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene path envelope representation planning                                                  */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_scene.h"
#include "frame_plan/frame_plan.h"
#include "path/envelope_core.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

// Whether a visual's derived uploads build the expanded stroke bundle now.
typedef enum
{
    DVZ_PATH_STROKE_NEED_BUILD = 0, // STROKED, or an ENVELOPE path no attachment can envelope
    DVZ_PATH_STROKE_NEED_DEFER,     // eligible ENVELOPE: built after planning only on fallback
    DVZ_PATH_STROKE_NEED_FAILED,    // the series index could not be built
} DvzPathStrokeNeed;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzPathStrokeNeed _scene_path_envelope_stroke_need(const DvzFigure* figure, DvzVisual* visual);

bool _scene_path_envelope_finish_plan(DvzFigure* figure, DvzFramePlan* plan);

bool _scene_path_envelope_auto_collect(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    const DvzPathLineAttachStatus* entry, const DvzPathEnvelopePlan* vplan,
    const DvzPathEnvelopeView* view, const DvzPathAutoRenderFacts* render, float screen_scale,
    bool in_attempt,
    DvzPathAutoInput* out);

DvzPathEnvelopePlan _scene_path_envelope_empty_plan(
    const DvzPathEnvelopeProjection* projection, uint64_t committed_capacity);

bool _scene_path_envelope_auto_decide(
    const DvzFigure* figure, const DvzPanel* panel, DvzVisual* visual,
    const DvzPathLineAttachStatus* entry, const DvzPathEnvelopePlan* vplan,
    const DvzPathEnvelopeView* view, const DvzSceneExecKey* exec,
    const DvzPathAutoRenderFacts* render, float screen_scale,
    DvzPathAutoDecision* out);
