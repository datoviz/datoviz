/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#pragma once

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene/types.h"

/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

/* The actual attachment extent, independent of the logical panel and its product placement. */
typedef struct DvzSceneRasterTarget
{
    uint32_t width;
    uint32_t height;
    bool panel_local;
} DvzSceneRasterTarget;



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Normalize one finite positive interval to attachment-bounded nearest integer edges.
 *
 * @param start interval origin
 * @param size positive interval length
 * @param extent attachment extent
 * @param out_start output first pixel edge
 * @param out_end output exclusive final pixel edge
 * @return whether the interval covers a drawable pixel extent
 */
static inline bool _scene_raster_interval(
    double start, double size, uint32_t extent, uint32_t* out_start, uint32_t* out_end)
{
    *out_start = *out_end = 0;
    if (!isfinite(start) || !isfinite(size) || !(size > 0) || extent == 0)
        return false;
    double end = start + size;
    if (!isfinite(end) || !(end > 0) || !(start < (double)extent))
        return false;
    start = fmax(0, start);
    end = fmin((double)extent, end);
    if (!(end > start))
        return false;
    uint32_t lo = (uint32_t)floor(start + .5);
    uint32_t hi = (uint32_t)floor(end + .5);
    // Preserve native Scene's one-pixel treatment of a positive subpixel interval.
    // Empty and fully outside intervals have already returned; never invent their coverage.
    if (hi <= lo && lo < extent)
        hi = lo + 1;
    if (hi <= lo)
        return false;
    *out_start = lo;
    *out_end = hi;
    return true;
}



/**
 * Resolve a framebuffer rectangle to the integer domain consumed by Scene rasterization.
 *
 * @param input rectangle before snapping, already in attachment coordinates
 * @param target actual attachment dimensions and coordinate convention
 * @return snapped rectangle, or a zero rectangle when empty or invalid
 */
static inline DvzPanelDesc _scene_raster_rect(DvzPanelDesc input, DvzSceneRasterTarget target)
{
    uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    if (!_scene_raster_interval(input.x, input.width, target.width, &x0, &x1) ||
        !_scene_raster_interval(input.y, input.height, target.height, &y0, &y1))
        return (DvzPanelDesc){0};
    return (DvzPanelDesc){
        .x = (float)x0, .y = (float)y0, .width = (float)(x1 - x0),
        .height = (float)(y1 - y0)};
}



/**
 * Count columns in the intersection of separately normalized viewport and scissor rectangles.
 *
 * @param viewport effective snapped viewport
 * @param scissor effective snapped scissor
 * @return covered physical columns, or zero when either axis is empty
 */
static inline uint64_t _scene_raster_columns(DvzPanelDesc viewport, DvzPanelDesc scissor)
{
    double x0 = fmax(viewport.x, scissor.x), y0 = fmax(viewport.y, scissor.y);
    double x1 = fmin((double)viewport.x + viewport.width, (double)scissor.x + scissor.width);
    double y1 = fmin((double)viewport.y + viewport.height, (double)scissor.y + scissor.height);
    return x1 > x0 && y1 > y0 ? (uint64_t)(x1 - x0) : 0;
}
