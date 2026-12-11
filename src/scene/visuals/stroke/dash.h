/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Stroke dash validation shared by paths and guides                                            */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>

#include "_scene.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Validate and normalize a dash pattern (see dvz_path_set_dash()).
 *
 * @param dash the authored pattern, or NULL for solid
 * @param who the caller named in the error log
 * @param out the normalized pattern
 * @return whether the pattern is valid
 */
bool _stroke_dash_resolve(const DvzStrokeDash* dash, const char* who, DvzStrokeDashResolved* out);

/**
 * Return whether two normalized dash patterns draw the same dashes.
 *
 * @param a first pattern
 * @param b second pattern
 * @return whether they are equal
 */
bool _stroke_dash_equal(const DvzStrokeDashResolved* a, const DvzStrokeDashResolved* b);
