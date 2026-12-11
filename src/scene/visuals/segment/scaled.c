/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Segment scaled geometry on nonlinear 2D axes                                                 */
/*************************************************************************************************/

/*
 * Segments scale their pulled endpoint rows. The scaled rows keep the storage usage and capacity
 * of the source rows, so the stroke-quad draw reads them like the source.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "segment/internal.h"

#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "datoviz/drp2/enums.h"
#include "scene_emit/scale_build.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/cache.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether the current segment lowering has a scaled form.
 *
 * @param visual the segment visual
 * @param lowering the resolved lowering
 * @return whether the segments can draw on a nonlinear axis
 */
bool _scene_segment_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    (void)visual;
    ANN(lowering);
    return lowering->renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
           lowering->stroke_quad_cache != NULL;
}


/**
 * Fold the pulled endpoint rows into a variant stamp.
 *
 * @param figure the figure
 * @param visual the segment visual
 * @param lowering the resolved lowering
 * @param h the current stamp
 * @return the new stamp
 */
uint64_t _scene_segment_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    (void)figure;
    (void)lowering;
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;
    const uint64_t values[4] = {
        cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_POSITION_START],
        cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_POSITION_END],
        cache->item_count,
        cache->item_capacity,
    };
    return _scaled_build_hash(h, values, sizeof(values));
}


/**
 * Build the scaled endpoint rows of a segment visual.
 *
 * @param visual the segment visual
 * @param lowering the resolved lowering
 * @param build the build handle
 * @return false on allocation failure
 */
bool _scene_segment_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    (void)lowering;
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->segment.gpu;
    if (cache->position_start == NULL || cache->position_end == NULL || cache->item_count == 0)
    {
        _scaled_build_unusable(build);
        return true;
    }
    uint64_t capacity =
        cache->item_capacity >= cache->item_count ? cache->item_capacity : cache->item_count;
    const float* rows[2] = {cache->position_start, cache->position_end};
    const char* names[2] = {"position_start", "position_end"};
    for (uint32_t k = 0; k < 2; k++)
    {
        float* scaled = (float*)dvz_calloc(capacity * 3, sizeof(float));
        if (scaled == NULL)
            return false;
        _scaled_build_apply_chain(
            visual, _scaled_build_chain(build), rows[k], scaled, cache->item_count, 3);
        DvzVisualUploadPayload* payload = _scaled_build_add(
            build, names[k], scaled, NULL, 3 * sizeof(float), cache->item_count);
        if (payload == NULL)
            return false;
        payload->buffer_usage = (uint32_t)DVZ_DRP2_BUFFER_USAGE_STORAGE;
        payload->capacity_items = capacity;
    }
    return true;
}
