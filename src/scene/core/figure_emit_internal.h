/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene figure emission internals                                                              */
/*************************************************************************************************/

#pragma once

#include <stdbool.h>

#include "_scene.h"

bool _scene_figure_has_pending_render_work(const DvzFigure* figure);

DvzDrp2CommandStream* _scene_figure_emit_stream_ex(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg);

DvzSceneFrameArtifact* _scene_figure_emit_frame_exec(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg, const DvzSceneExecKey* exec);

void _scene_figure_emit_timing_enable(DvzFigure* figure, bool enabled);

bool _scene_figure_emit_timing_get(const DvzFigure* figure, DvzSceneEmitTiming* timing);
