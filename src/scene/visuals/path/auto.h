/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path AUTO line mode: calibration lookup for one emission scope                              */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_scene.h"
#include "auto_core.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _path_line_uses_envelope(DvzPathLineMode mode);

const DvzPathAutoProfile*
_path_auto_profile_for(
    const DvzScene* scene, const DvzSceneExecKey* key, const DvzPathAutoRenderFacts* render);

bool _path_auto_warning_enabled(const DvzScene* scene, const DvzSceneExecKey* key);

uint32_t _path_auto_production_row_count(void);
