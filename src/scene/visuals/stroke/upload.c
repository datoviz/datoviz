/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Stroke visual upload payloads                                                                */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_assertions.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

#define PATH_STROKE_UPLOAD_PAYLOAD_COUNT 9u
_Static_assert(
    DVZ_VISUAL_UPLOAD_PAYLOAD_MAX >= PATH_STROKE_UPLOAD_PAYLOAD_COUNT,
    "path stroke upload payload capacity is too small");



// The dash scan reads segment endpoints and flags as storage buffers; vertex buffers keep
// storage usage whether or not the path is dashed, so toggling dashes never recreates them.
#define PATH_STROKE_SCAN_USAGE                                                                    \
    ((uint32_t)(DVZ_DRP2_BUFFER_USAGE_VERTEX | DVZ_DRP2_BUFFER_USAGE_STORAGE))



/**
 * Fill stroked-path derived upload payload descriptors.
 *
 * @param visual the path or vector visual
 * @param out_payloads output payload descriptors
 * @param out_count output payload count
 * @return whether payload descriptors were written
 */
bool _path_stroke_upload_payloads(
    DvzVisual* visual, DvzVisualUploadPayload* out_payloads, uint32_t* out_count)
{
    ANN(visual);
    ANN(out_payloads);
    ANN(out_count);
    *out_count = 0;
    const DvzPathGpuCache* cache =
        visual->type == DVZ_VISUAL_TYPE_VECTOR ? &_visual_family_state(visual)->vector.path_gpu : &_visual_family_state(visual)->path.gpu;
    return _path_stroke_bundle_payloads(cache, out_payloads, out_count);
}



/** Describe the packed endpoint and neighbour widths of one stroke bundle. */
static DvzVisualUploadPayload _path_stroke_width_payload(const DvzPathGpuCache* cache)
{
    return (DvzVisualUploadPayload){
        .name = "line_width",
        .data = cache->line_width,
        .item_size = DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float),
        .item_count = cache->vertex_count,
    };
}



/**
 * Fill the upload payload descriptors of one path-stroke bundle cache.
 *
 * @param cache the bundle cache
 * @param out_payloads output payload descriptors, at least PATH_STROKE_UPLOAD_PAYLOAD_COUNT
 * @param out_count output payload count
 * @return whether payload descriptors were written
 */
bool _path_stroke_bundle_payloads(
    const DvzPathGpuCache* cache, DvzVisualUploadPayload* out_payloads, uint32_t* out_count)
{
    ANN(cache);
    ANN(out_payloads);
    ANN(out_count);

    out_payloads[0] = (DvzVisualUploadPayload){
        .name = "position_start",
        .data = cache->position_prev,
        .item_size = 3 * sizeof(float),
        .item_count = cache->vertex_count,
    };
    out_payloads[1] = (DvzVisualUploadPayload){
        .name = "position",
        .data = cache->position_start,
        .item_size = 3 * sizeof(float),
        .item_count = cache->vertex_count,
        .buffer_usage = PATH_STROKE_SCAN_USAGE,
    };
    out_payloads[2] = (DvzVisualUploadPayload){
        .name = "position_end",
        .data = cache->position_end,
        .item_size = 3 * sizeof(float),
        .item_count = cache->vertex_count,
        .buffer_usage = PATH_STROKE_SCAN_USAGE,
    };
    out_payloads[3] = (DvzVisualUploadPayload){
        .name = "position_next",
        .data = cache->position_next,
        .item_size = 3 * sizeof(float),
        .item_count = cache->vertex_count,
    };
    out_payloads[4] = (DvzVisualUploadPayload){
        .name = "color",
        .data = cache->color,
        .item_size = sizeof(DvzColor),
        .item_count = cache->vertex_count,
    };
    out_payloads[5] = _path_stroke_width_payload(cache);
    out_payloads[6] = (DvzVisualUploadPayload){
        .name = "path_flags",
        .data = cache->path_flags,
        .item_size = sizeof(uint32_t),
        .item_count = cache->vertex_count,
        .buffer_usage = PATH_STROKE_SCAN_USAGE,
    };
    out_payloads[7] = (DvzVisualUploadPayload){
        .name = "path_distance",
        .data = cache->path_distance,
        .item_size = DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float),
        .screen_space_offset_count = 2,
        .screen_space_offsets = {4 * sizeof(float), 8 * sizeof(float)},
        .item_count = cache->vertex_count,
    };
    out_payloads[8] = (DvzVisualUploadPayload){
        .name = "index",
        .data = cache->indices,
        .item_size = sizeof(uint32_t),
        .item_count = cache->index_count,
        .index = true,
    };
    *out_count = PATH_STROKE_UPLOAD_PAYLOAD_COUNT;
    return true;
}



/**
 * Return whether the other vector representation wrote the shared resources since a commit.
 *
 * Straight and curved vectors upload under the same resource labels. Every successful commit of
 * either bundle advances the vector's resource generation and records it in the committing
 * cache, so a cache whose recorded generation differs no longer owns those resources.
 *
 * @param visual the visual; other types than vector never share their resources
 * @param resident_generation generation recorded by the cache's last commit
 * @return whether the cache's GPU copy and its consumed source changes are stale
 */
static bool _vector_resources_foreign(const DvzVisual* visual, uint64_t resident_generation)
{
    ANN(visual);
    return visual->type == DVZ_VISUAL_TYPE_VECTOR &&
           _visual_family_state(visual)->vector.resource_generation != resident_generation;
}



/**
 * Record that a vector representation's commit now owns the shared resources.
 *
 * Called only after a successful emission committed the bundle, so a failed attempt never
 * claims the resources from the other representation.
 *
 * @param visual the visual; other types than vector are ignored
 * @param resident_generation the committing cache's recorded generation
 */
static void _vector_resources_claim(DvzVisual* visual, uint64_t* resident_generation)
{
    ANN(visual);
    ANN(resident_generation);
    if (visual->type != DVZ_VISUAL_TYPE_VECTOR)
        return;
    DvzVectorState* vector = &_visual_family_state(visual)->vector;
    *resident_generation = ++vector->resource_generation;
}



/**
 * Return the pulled stroke-quad cache of a segment or straight-vector visual.
 *
 * @param visual the segment or vector visual
 * @return the cache
 */
static DvzStrokeQuadGpuCache* _stroke_quad_cache(DvzVisual* visual)
{
    ANN(visual);
    return visual->type == DVZ_VISUAL_TYPE_VECTOR ? &_visual_family_state(visual)->vector.stroke_gpu
                                                  : &_visual_family_state(visual)->segment.gpu;
}



/**
 * Return whether every pulled stroke-quad payload is staged by one emission attempt.
 *
 * @param cache the cache
 * @param attempt the emission attempt serial
 * @return whether the attempt already appended the current payloads
 */
static bool _stroke_quad_staged_by(const DvzStrokeQuadGpuCache* cache, uint64_t attempt)
{
    ANN(cache);
    if (attempt == 0 || cache->dirty || cache->staged_attempt != attempt)
        return false;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
    {
        if (cache->staged_serial[i] != cache->content_serial[i])
            return false;
    }
    return true;
}



/**
 * Resolve pending pulled stroke-quad upload payloads for a segment or straight vector.
 *
 * The CPU cache is brought up to date first: dirty retained attributes rebuild only their row
 * arrays. Every payload whose content serial differs from the committed one is then emitted from
 * the retained CPU cache, so a failed attempt cannot consume it, and a vector scale or anchor
 * change keeps uploading until an emission commits it. Row payloads carry storage usage and the
 * bucketed capacity. A bundle this attempt already staged for another attachment is neither
 * rebuilt nor emitted again. The caller stages the bundle only after appending every payload.
 *
 * @param visual the segment or vector visual
 * @param vector_params_sync whether vector-owned stroke params must be synchronized first
 * @param out_payloads output payload descriptors
 * @param out_count output payload count, zero when no upload is needed
 * @return whether the payload decision succeeded
 */
bool _stroke_quad_segment_derived_upload_payloads(
    DvzVisual* visual, bool vector_params_sync, DvzVisualUploadPayload* out_payloads,
    uint32_t* out_count)
{
    ANN(visual);
    ANN(out_payloads);
    ANN(out_count);
    *out_count = 0;

    if (vector_params_sync)
        _vector_sync_params(visual);
    DvzStrokeQuadGpuCache* cache = _stroke_quad_cache(visual);
    // Retained data cannot change during an attempt, and rebuilding would move the arrays that
    // the plan's earlier upload nodes point to.
    uint64_t attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
    if (_stroke_quad_staged_by(cache, attempt))
        return true;
    // The curved-vector path bundle writes the same resources. Once it committed after this
    // bundle, nothing of this bundle is on the GPU any more, and the source changes it consumed
    // never reached this CPU cache: rebuild every row and upload every payload. Unusable
    // attributes clear `dirty` again below, and the generation stays foreign, so the next usable
    // update repeats this.
    if (_vector_resources_foreign(visual, cache->resident_generation))
    {
        cache->dirty = true;
        for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
            cache->committed_serial[i] = 0;
    }
    if (!_stroke_quad_cache_update(visual, visual->type == DVZ_VISUAL_TYPE_VECTOR))
        return false;

    static const char* const names[DVZ_STROKE_PULL_PAYLOAD_COUNT] = {
        "position_start", "position_end", "color", "line_width", "index"};
    static const uint32_t sizes[DVZ_STROKE_PULL_PAYLOAD_COUNT] = {
        3 * sizeof(float), 3 * sizeof(float), sizeof(DvzColor), sizeof(float), sizeof(uint32_t)};
    const void* data[DVZ_STROKE_PULL_PAYLOAD_COUNT] = {
        cache->position_start, cache->position_end, cache->color, cache->line_width,
        cache->indices};
    uint32_t count = 0;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
    {
        if (cache->content_serial[i] == cache->committed_serial[i])
            continue;
        bool index = i == DVZ_STROKE_PULL_PAYLOAD_INDEX;
        out_payloads[count++] = (DvzVisualUploadPayload){
            .name = names[i],
            .data = data[i],
            .item_size = sizes[i],
            .item_count = index ? cache->index_count : cache->item_count,
            .index = index,
            .buffer_usage = index ? 0u : (uint32_t)DVZ_DRP2_BUFFER_USAGE_STORAGE,
            .capacity_items = index ? cache->index_capacity : cache->item_capacity,
        };
    }
    *out_count = count;
    return true;
}



/**
 * Stage the pulled stroke-quad bundle after the current attempt appended all its payloads.
 *
 * @param visual the segment or vector visual
 */
void _stroke_quad_upload_stage(DvzVisual* visual)
{
    ANN(visual);
    DvzStrokeQuadGpuCache* cache = _stroke_quad_cache(visual);
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
        cache->staged_serial[i] = cache->content_serial[i];
    cache->staged_attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
}



/**
 * Commit the pulled stroke-quad bundle staged by the emission attempt that just succeeded.
 *
 * A bundle staged by an earlier, failed attempt is not committed: that attempt's resources were
 * discarded, so its payloads stay pending.
 *
 * @param visual the visual; other types than segment and vector are ignored
 */
void _stroke_quad_upload_commit(DvzVisual* visual)
{
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_SEGMENT && visual->type != DVZ_VISUAL_TYPE_VECTOR)
        return;
    DvzStrokeQuadGpuCache* cache = _stroke_quad_cache(visual);
    if (visual->scene == NULL || cache->staged_attempt == 0 ||
        cache->staged_attempt != visual->scene->emit_attempt_serial)
        return;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
        cache->committed_serial[i] = cache->staged_serial[i];
    cache->staged_attempt = 0;
    _vector_resources_claim(visual, &cache->resident_generation);
}



/**
 * Return whether a pulled stroke-quad payload has not been uploaded by a successful emission.
 *
 * A dirty CPU cache is reported separately by the caller.
 *
 * @param visual the segment or vector visual
 * @return whether any current payload is uncommitted
 */
bool _stroke_quad_upload_uncommitted(const DvzVisual* visual)
{
    ANN(visual);
    const DvzStrokeQuadGpuCache* cache = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                             ? &_visual_family_state(visual)->vector.stroke_gpu
                                             : &_visual_family_state(visual)->segment.gpu;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_PAYLOAD_COUNT; i++)
    {
        if (cache->committed_serial[i] != cache->content_serial[i])
            return true;
    }
    return false;
}



/**
 * Return the stroked-path cache of a path or curved-vector visual.
 *
 * @param visual the path or vector visual
 * @return the cache
 */
static DvzPathGpuCache* _path_stroke_cache(DvzVisual* visual)
{
    ANN(visual);
    return visual->type == DVZ_VISUAL_TYPE_VECTOR ? &_visual_family_state(visual)->vector.path_gpu
                                                  : &_visual_family_state(visual)->path.gpu;
}



/**
 * Refresh just the packed widths of a committed path when no other attribute changed.
 * An interrupted emission leaves an uncommitted serial and retries the full bundle.
 *
 * @param visual retained visual
 * @param cache unscaled stroke bundle
 * @return whether the width stream alone changed
 */
static bool _path_stroke_update_width(DvzVisual* visual, DvzPathGpuCache* cache)
{
    if (visual->type != DVZ_VISUAL_TYPE_PATH ||
        _visual_family_state(visual)->path.rectangle_paint ||
        _visual_family_state(visual)->path.line.mode != DVZ_PATH_LINE_STROKED || cache->dirty ||
        cache->invalid_skip || cache->segment_count == 0 ||
        cache->committed_serial != cache->content_serial || cache->committed_serial == 0)
        return false;
    int index = _attr_index(visual, "line_width");
    if (index < 0 || !visual->attrs[index].dirty_item_count)
        return false;
    for (uint32_t i = 0; i < visual->attr_count; i++)
        if (i != (uint32_t)index && visual->attrs[i].dirty_item_count)
            return false;
    float width = 0;
    if (!_path_stroke_uniform_width(&visual->attrs[index], cache->point_count, &width))
        return false;
    for (uint64_t i = 0; i < cache->vertex_count * DVZ_PATH_VERTEX_WIDTH_FLOATS; i++)
        cache->line_width[i] = width;
    cache->content_serial++;
    return true;
}



/**
 * Resolve pending path-stroke upload payloads for a path-like visual.
 *
 * A uniform width-only edit can update one stream in a committed bundle. Otherwise the
 * bundle is rebuilt when its CPU cache or a retained attribute is dirty, or when the last
 * rebuild skipped unusable attributes, and re-emitted from the retained CPU cache while no
 * successful emission has committed it, so a failed attempt cannot consume it. A bundle already
 * staged by this attempt, for another attachment, is neither rebuilt nor emitted again. The
 * caller stages the bundle only after appending every payload.
 *
 * @param visual the path or vector visual
 * @param vector_params_sync whether vector-owned stroke params must be synchronized first
 * @param attrs_dirty whether retained visual attributes have a pending dirty range
 * @param out_payloads output payload descriptors
 * @param out_count output payload count, zero when no upload is needed
 * @return whether the payload decision succeeded
 */
bool _path_stroke_derived_upload_payloads(
    DvzVisual* visual, bool vector_params_sync, bool attrs_dirty,
    DvzVisualUploadPayload* out_payloads, uint32_t* out_count)
{
    ANN(visual);
    ANN(out_payloads);
    ANN(out_count);
    *out_count = 0;

    if (vector_params_sync)
        _vector_sync_params(visual);
    DvzPathGpuCache* cache = _path_stroke_cache(visual);
    // Retained data cannot change during an attempt, so a bundle this attempt already appended
    // for another attachment is current. Rebuilding it would also move the arrays that the
    // plan's earlier upload nodes point to.
    uint64_t attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
    if (attempt != 0 && !cache->dirty && cache->staged_attempt == attempt &&
        cache->staged_serial == cache->content_serial)
        return true;
    // The straight-vector bundle writes the same resources. Once it committed after this
    // bundle, rebuild the bundle from the retained attributes and upload it whole. An unusable
    // rebuild leaves the generation foreign, so the next usable one repeats this.
    if (_vector_resources_foreign(visual, cache->resident_generation))
        cache->dirty = true;
    if (attrs_dirty && _path_stroke_update_width(visual, cache))
    {
        out_payloads[0] = _path_stroke_width_payload(cache);
        *out_count = 1;
        return true;
    }
    // An invalid bundle is never re-emitted from its older retained content.
    if (cache->dirty || attrs_dirty || cache->invalid_skip)
    {
        return _path_stroke_cache_rebuild(visual) &&
               _path_stroke_upload_payloads(visual, out_payloads, out_count);
    }
    if (cache->committed_serial == cache->content_serial)
        return true;
    return _path_stroke_upload_payloads(visual, out_payloads, out_count);
}



/**
 * Stage the stroked-path bundle after the current attempt appended all its payloads.
 *
 * @param visual the path or vector visual
 */
void _path_stroke_upload_stage(DvzVisual* visual)
{
    ANN(visual);
    DvzPathGpuCache* cache = _path_stroke_cache(visual);
    cache->staged_serial = cache->content_serial;
    cache->staged_attempt = visual->scene != NULL ? visual->scene->emit_attempt_serial : 0;
}



/**
 * Commit the stroked-path bundle staged by the emission attempt that just succeeded.
 *
 * A bundle staged by an earlier, failed attempt is not committed: that attempt's resources
 * were discarded, so the bundle stays pending.
 *
 * @param visual the visual; other types than path and vector are ignored
 */
void _path_stroke_upload_commit(DvzVisual* visual)
{
    ANN(visual);
    if (visual->type != DVZ_VISUAL_TYPE_PATH && visual->type != DVZ_VISUAL_TYPE_VECTOR)
        return;
    DvzPathGpuCache* cache = _path_stroke_cache(visual);
    if (visual->scene == NULL || cache->staged_attempt == 0 ||
        cache->staged_attempt != visual->scene->emit_attempt_serial)
        return;
    cache->committed_serial = cache->staged_serial;
    cache->staged_attempt = 0;
    _vector_resources_claim(visual, &cache->resident_generation);
}



/**
 * Return whether a rebuilt stroked-path bundle has not been uploaded by a successful emission.
 *
 * A dirty CPU cache is reported separately by the caller.
 *
 * @param visual the path or vector visual
 * @return whether the current bundle is uncommitted
 */
bool _path_stroke_upload_uncommitted(const DvzVisual* visual)
{
    ANN(visual);
    const DvzPathGpuCache* cache = visual->type == DVZ_VISUAL_TYPE_VECTOR
                                       ? &_visual_family_state(visual)->vector.path_gpu
                                       : &_visual_family_state(visual)->path.gpu;
    return cache->committed_serial != cache->content_serial;
}
