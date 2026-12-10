/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene path dash planning: per-view GPU arc length of dashed stroked paths                    */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_scene.h"
#include "frame_plan/frame_plan.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

// Distinct views (matrices, viewport size) one attachment may draw a dashed path with.
#define DVZ_PATH_DASH_MAX_VIEWS 4u

// Byte size of the dash scan parameters: model, view, proj, viewport/period, counts.
#define DVZ_PATH_DASH_PARAMS_BYTES (3u * 64u + 16u + 16u)

// Segments of one scan tile (pass 1 workgroup): 256 threads x 4 segments.
#define DVZ_PATH_DASH_TILE 1024u

// Test-only negative controls (scene->test.path_dash_fault): each must make a dash test fail.
#define DVZ_PATH_DASH_FAULT_SKIP_CARRY 0x1u /* omit pass 2: tiles after the first lose carries */
#define DVZ_PATH_DASH_FAULT_STALE_VIEW 0x2u /* cache key ignores the view: stale arcs reused */
#define DVZ_PATH_DASH_FAULT_SKIP_SCAN  0x4u /* no compute nodes: the draw lacks its stamp */

// Largest storage binding every supported backend accepts (the WebGPU default limit).
#define DVZ_PATH_DASH_MAX_BINDING_BYTES (UINT64_C(128) << 20)



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_path_dash_plan_attach(
    DvzFigure* figure, DvzFramePlan* plan, const DvzPanel* panel, DvzVisual* visual,
    DvzPathLineAttachStatus* entry, uint64_t attach_serial, const DvzFramePlanEmitConfig* cfg);

bool _scene_path_dash_sweep(DvzFigure* figure, DvzFramePlan* plan, bool* out_more);
