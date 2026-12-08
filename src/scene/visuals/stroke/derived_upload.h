/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Stroke visual derived upload payloads                                                        */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "upload.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _stroke_quad_segment_derived_upload_payloads(
    DvzVisual* visual, bool vector_params_sync, DvzVisualUploadPayload* out_payloads,
    uint32_t* out_count);

void _stroke_quad_upload_stage(DvzVisual* visual);

void _stroke_quad_upload_commit(DvzVisual* visual);

bool _stroke_quad_upload_uncommitted(const DvzVisual* visual);

bool _path_stroke_derived_upload_payloads(
    DvzVisual* visual, bool vector_params_sync, bool attrs_dirty,
    DvzVisualUploadPayload* out_payloads, uint32_t* out_count);

void _path_stroke_upload_stage(DvzVisual* visual);

void _path_stroke_upload_commit(DvzVisual* visual);

bool _path_stroke_upload_uncommitted(const DvzVisual* visual);
