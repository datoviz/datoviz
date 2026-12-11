/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Vector scaled geometry on nonlinear 2D axes                                                  */
/*************************************************************************************************/

/*
 * Vectors are an anchor family: their DATA points go through the attachment's coordinate chain,
 * while stroke widths and arrow caps stay in logical pixels. A straight vector derives its tail
 * and head in DATA (position, vector, style scale and anchor), then both endpoints are mapped,
 * so the arrow joins the mapped endpoints. A curved vector maps its path points and rebuilds the
 * stroke bundle from them, like a path.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "vector/internal.h"

#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/panel_layout_internal.h"
#include "datoviz/drp2/enums.h"
#include "scene_emit/scale_build.h"
#include "scene_emit/visual_lowering.h"
#include "stroke/cache.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Straight vectors                                                                             */
/*************************************************************************************************/

/**
 * Build the scaled endpoints of a straight vector visual from its derived DATA endpoints.
 *
 * @param visual the vector visual
 * @param build the scaled build
 * @return false on allocation failure
 */
static bool _vector_scaled_straight(DvzVisual* visual, DvzScaledBuild* build)
{
    const DvzStrokeQuadGpuCache* cache = &_visual_family_state(visual)->vector.stroke_gpu;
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



/*************************************************************************************************/
/*  Curved vectors                                                                               */
/*************************************************************************************************/

/**
 * Build the scaled stroke bundle of a curved vector visual from its mapped path points.
 *
 * @param visual the vector visual
 * @param build the scaled build
 * @return false on allocation failure; unusable sources mark the build unusable
 */
static bool _vector_scaled_curved(DvzVisual* visual, DvzScaledBuild* build)
{
    int idx = _attr_index(visual, "position");
    if (idx < 0 || visual->attrs[idx].data == NULL || visual->attrs[idx].item_count == 0 ||
        visual->attrs[idx].item_size != 3 * sizeof(float) ||
        !_path_stroke_source_usable(visual))
    {
        _scaled_build_unusable(build);
        return true;
    }
    const float* position = (const float*)visual->attrs[idx].data;
    uint64_t count = visual->attrs[idx].item_count;
    void** slot = _scaled_build_family_data(build);
    if (*slot == NULL)
    {
        *slot = dvz_calloc(1, sizeof(DvzPathGpuCache));
        if (*slot == NULL)
            return false;
    }
    DvzPathGpuCache* cache = (DvzPathGpuCache*)*slot;
    float* scaled = (float*)dvz_calloc(count * 3, sizeof(float));
    if (scaled == NULL)
        return false;
    _scaled_build_apply_chain(visual, _scaled_build_chain(build), position, scaled, count, 3);
    bool ok = _path_stroke_cache_build(visual, cache, scaled);
    dvz_free(scaled);
    if (!ok)
    {
        if (cache->invalid_skip)
            _scaled_build_unusable(build);
        return cache->invalid_skip;
    }
    uint32_t payload_count = 0;
    DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
    if (!_path_stroke_bundle_payloads(cache, payloads, &payload_count))
        return false;
    for (uint32_t i = 0; i < payload_count; i++)
    {
        DvzVisualUploadPayload* out = _scaled_build_add(
            build, payloads[i].name, NULL, payloads[i].data, payloads[i].item_size,
            payloads[i].item_count);
        if (out == NULL)
            return false;
        *out = payloads[i];
    }
    _scaled_build_set_vertex_count(build, cache->vertex_count);
    _scaled_build_set_index_count(build, cache->index_count);
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether a vector visual has a scaled form for its current lowering.
 *
 * @param visual the vector visual
 * @param lowering the resolved lowering
 * @return whether the lowering is a straight stroke quad or a curved path stroke
 */
bool _scene_vector_scaled_supported(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    (void)visual;
    ANN(lowering);
    return (lowering->renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
            lowering->stroke_quad_cache != NULL) ||
           (lowering->renderable_kind == DVZ_RENDERABLE_PATH_STROKE &&
            lowering->path_stroke_cache != NULL);
}



/**
 * Mix the vector-specific sources of the scaled geometry into a stamp.
 *
 * @param figure the figure
 * @param visual the vector visual
 * @param lowering the resolved lowering
 * @param h running stamp
 * @return the stamp
 */
uint64_t _scene_vector_scaled_stamp(
    const DvzFigure* figure, const DvzVisual* visual, const DvzVisualLowering* lowering,
    uint64_t h)
{
    ANN(lowering);
    const DvzVectorState* vector = &_visual_family_state(visual)->vector;
    const uint32_t kind = (uint32_t)lowering->renderable_kind;
    h = _scaled_build_hash(h, &kind, sizeof(kind));
    h = _scaled_build_hash(h, &vector->scale, sizeof(vector->scale));
    h = _scaled_build_hash(h, &vector->anchor, sizeof(vector->anchor));
    h = _scaled_build_hash(h, &vector->start_cap, sizeof(vector->start_cap));
    h = _scaled_build_hash(h, &vector->end_cap, sizeof(vector->end_cap));
    h = _scaled_build_hash(h, &vector->join, sizeof(vector->join));
    h = _scaled_build_hash(h, &vector->miter_limit, sizeof(vector->miter_limit));
    if (lowering->renderable_kind == DVZ_RENDERABLE_STROKE_QUAD)
    {
        const DvzStrokeQuadGpuCache* cache = &vector->stroke_gpu;
        const uint64_t values[4] = {
            cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_POSITION_START],
            cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_POSITION_END],
            cache->item_count,
            cache->item_capacity,
        };
        return _scaled_build_hash(h, values, sizeof(values));
    }
    h = _scaled_build_hash(h, &vector->subpath_count, sizeof(vector->subpath_count));
    if (vector->subpath_lengths != NULL)
        h = _scaled_build_hash(h, vector->subpath_lengths, vector->subpath_count * sizeof(uint32_t));
    float screen = _scene_screen_scale(figure);
    return _scaled_build_hash(h, &screen, sizeof(screen));
}



/**
 * Build the scaled form of a vector visual.
 *
 * @param visual the vector visual
 * @param lowering the resolved lowering
 * @param build the scaled build
 * @return false on allocation failure
 */
bool _scene_vector_scaled_build(
    DvzVisual* visual, const DvzVisualLowering* lowering, DvzScaledBuild* build)
{
    ANN(visual);
    ANN(lowering);
    if (lowering->renderable_kind == DVZ_RENDERABLE_STROKE_QUAD)
        return _vector_scaled_straight(visual, build);
    return _vector_scaled_curved(visual, build);
}



/**
 * Free the family data of a curved vector's scaled variant.
 *
 * @param family_data the owned stroke bundle cache
 */
void _scene_vector_scaled_free(void* family_data)
{
    if (family_data == NULL)
        return;
    _path_stroke_gpu_cache_free((DvzPathGpuCache*)family_data);
    dvz_free(family_data);
}
