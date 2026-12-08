/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene storage-pulled stroke-quad caches                                                      */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_visual_internal.h"
#include "_visual_pipeline_internal.h"
#include "registry/registry.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define STROKE_PULL_ROW_COUNT 4u

/* Row byte sizes of the four pulled inputs: start, end, color or query ID, width. */
static const uint32_t STROKE_PULL_ROW_SIZE[STROKE_PULL_ROW_COUNT] = {
    3 * sizeof(float), 3 * sizeof(float), sizeof(DvzColor), sizeof(float)};

/* Retained attributes feeding each row array. */
static const char* const SEGMENT_ATTR_NAMES[STROKE_PULL_ROW_COUNT] = {
    "position_start", "position_end", "color", "line_width"};
static const char* const VECTOR_ATTR_NAMES[STROKE_PULL_ROW_COUNT] = {
    "position", "vector", "color", "line_width"};

_Static_assert(
    STROKE_PULL_ROW_COUNT == DVZ_STROKE_PULL_INPUT_COUNT,
    "pulled stroke row arrays must match the storage inputs");
_Static_assert(
    DVZ_STROKE_PULL_PAYLOAD_INDEX == STROKE_PULL_ROW_COUNT,
    "the index payload follows the row payloads");



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Resolve the four retained attributes feeding one stroke-quad visual.
 *
 * Every attribute must be dense, hold the registry row size and share one item count.
 *
 * @param visual the segment or vector visual
 * @param vector_mode whether the visual is a straight vector
 * @param out_attrs output attributes, in row order
 * @param out_count output item count
 * @return whether all attributes are present and consistent
 */
static bool _stroke_pull_attrs(
    const DvzVisual* visual, bool vector_mode, const DvzVisualAttr* out_attrs[4],
    uint64_t* out_count)
{
    ANN(visual);
    ANN(out_attrs);
    ANN(out_count);
    *out_count = 0;
    const char* const* names = vector_mode ? VECTOR_ATTR_NAMES : SEGMENT_ATTR_NAMES;
    uint64_t count = 0;
    for (uint32_t i = 0; i < STROKE_PULL_ROW_COUNT; i++)
    {
        int idx = _attr_index(visual, names[i]);
        if (idx < 0)
            return false;
        const DvzVisualAttr* attr = &visual->attrs[idx];
        if (attr->data == NULL || attr->item_count == 0 ||
            attr->item_size != STROKE_PULL_ROW_SIZE[i])
            return false;
        if (i == 0)
            count = attr->item_count;
        else if (attr->item_count != count)
            return false;
        out_attrs[i] = attr;
    }
    *out_count = count;
    return true;
}



/**
 * Return whether the retained attributes of a stroke-quad visual can be lowered now.
 *
 * Reads the current retained source only: no logging, cache or ownership change. This is the
 * fresh truth that the cache's `invalid_skip` records only as of the last upload decision.
 *
 * @param visual the segment or vector visual
 * @param vector_mode whether the visual is a straight vector
 * @return whether every pulled attribute is present, consistent and within the item limit
 */
bool _stroke_quad_source_usable(const DvzVisual* visual, bool vector_mode)
{
    ANN(visual);
    const DvzVisualAttr* attrs[STROKE_PULL_ROW_COUNT] = {0};
    uint64_t item_count = 0;
    return _stroke_pull_attrs(visual, vector_mode, attrs, &item_count) &&
           item_count <= DVZ_SCENE_STORAGE_ITEM_MAX;
}



/**
 * Return the pulled stroke-quad cache of a segment or straight-vector visual.
 *
 * @param visual the visual
 * @param vector_mode whether the visual is a straight vector
 * @return the cache
 */
static DvzStrokeQuadGpuCache* _stroke_pull_cache(DvzVisual* visual, bool vector_mode)
{
    ANN(visual);
    return vector_mode ? &_visual_family_state(visual)->vector.stroke_gpu
                       : &_visual_family_state(visual)->segment.gpu;
}



/**
 * Derive vector endpoints from an anchor point and displacement.
 *
 * @param visual the vector visual
 * @param position anchor position
 * @param vector displacement vector
 * @param out_start output start endpoint
 * @param out_end output end endpoint
 */
static void _stroke_quad_vector_endpoints(
    const DvzVisual* visual, const float* position, const float* vector, float* out_start,
    float* out_end)
{
    ANN(visual);
    ANN(position);
    ANN(vector);
    ANN(out_start);
    ANN(out_end);
    float scale = _visual_family_state(visual)->vector.scale;
    float head_factor = 1.0f;
    float tail_factor = 0.0f;
    if (_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_CENTER)
    {
        tail_factor = -0.5f;
        head_factor = 0.5f;
    }
    else if (_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_HEAD)
    {
        tail_factor = -1.0f;
        head_factor = 0.0f;
    }

    for (uint32_t k = 0; k < 3; k++)
    {
        float delta = vector[k] * scale;
        out_start[k] = position[k] + tail_factor * delta;
        out_end[k] = position[k] + head_factor * delta;
    }
}



/**
 * Allocate one new cache array.
 *
 * @param out output array, NULL on failure
 * @param count item count
 * @param item_size byte size of one item
 * @return whether the allocation succeeded
 */
static bool _stroke_pull_alloc_array(void** out, uint64_t count, uint64_t item_size)
{
    ANN(out);
    *out = NULL;
    uint64_t bytes = 0;
    if (count == 0 || _dvz_mul_u64_overflows(count, item_size, &bytes) || bytes > SIZE_MAX)
        return false;
    *out = dvz_malloc((size_t)bytes);
    return *out != NULL;
}



/**
 * Return the row array of one pulled input.
 *
 * @param cache the cache
 * @param row the row payload
 * @return the array pointer slot
 */
static void** _stroke_pull_row_slot(DvzStrokeQuadGpuCache* cache, uint32_t row)
{
    ANN(cache);
    switch (row)
    {
    case DVZ_STROKE_PULL_PAYLOAD_POSITION_START:
        return (void**)&cache->position_start;
    case DVZ_STROKE_PULL_PAYLOAD_POSITION_END:
        return (void**)&cache->position_end;
    case DVZ_STROKE_PULL_PAYLOAD_COLOR:
        return (void**)&cache->color;
    default:
        return (void**)&cache->line_width;
    }
}



/**
 * Ensure the row arrays and the window-local index array hold the capacity of one item count.
 *
 * Row capacity grows by quarter-octave buckets and shrinks only when the count drops below a
 * quarter of it, so repeated appends reallocate (and resize the GPU buffers and their storage
 * windows) a bounded number of times. The index array holds 6 * min(capacity, window_items)
 * indices, all filled, so the index payload for any item count up to the capacity is a prefix of
 * it.
 *
 * The change is one transaction: every new array is allocated before any old one is released,
 * and a failed allocation frees the new arrays and leaves the cache, its arrays, capacities and
 * contents, exactly as they were. The caller rebuilds every row after a resize.
 *
 * @param cache the cache
 * @param item_count the logical item count
 * @param window_items items per storage window
 * @param out_resized whether the row arrays moved to a new capacity
 * @return whether every array holds the capacity
 */
static bool _stroke_pull_ensure_storage(
    DvzStrokeQuadGpuCache* cache, uint64_t item_count, uint64_t window_items, bool* out_resized)
{
    ANN(cache);
    ANN(out_resized);
    *out_resized = false;
    uint64_t capacity = _scene_storage_capacity_items(item_count);
    if (capacity == 0)
        return false;
    bool rows_ready = cache->position_start != NULL && cache->position_end != NULL &&
                      cache->color != NULL && cache->line_width != NULL &&
                      capacity <= cache->item_capacity && cache->item_capacity / 4 <= capacity;
    uint64_t item_capacity = rows_ready ? cache->item_capacity : capacity;
    uint64_t index_capacity = _scene_storage_index_count(item_capacity, window_items);
    if (index_capacity == 0)
        return false;
    bool indices_ready = cache->indices != NULL && cache->index_capacity == index_capacity &&
                         cache->window_items == window_items;
    if (rows_ready && indices_ready)
        return true;

    void* rows[STROKE_PULL_ROW_COUNT] = {0};
    void* indices = NULL;
    bool ok = true;
    for (uint32_t row = 0; ok && !rows_ready && row < STROKE_PULL_ROW_COUNT; row++)
        ok = _stroke_pull_alloc_array(&rows[row], item_capacity, STROKE_PULL_ROW_SIZE[row]);
    if (ok && !indices_ready)
        ok = _stroke_pull_alloc_array(&indices, index_capacity, sizeof(uint32_t));
    if (!ok)
    {
        for (uint32_t row = 0; row < STROKE_PULL_ROW_COUNT; row++)
            dvz_free(rows[row]);
        dvz_free(indices);
        return false;
    }

    if (!rows_ready)
    {
        for (uint32_t row = 0; row < STROKE_PULL_ROW_COUNT; row++)
        {
            void** slot = _stroke_pull_row_slot(cache, row);
            dvz_free(*slot);
            *slot = rows[row];
        }
        cache->item_capacity = item_capacity;
        *out_resized = true;
    }
    if (!indices_ready)
    {
        _scene_storage_fill_window_indices(
            (uint32_t*)indices, index_capacity / DVZ_SCENE_STORAGE_QUAD_INDICES);
        dvz_free(cache->indices);
        cache->indices = (uint32_t*)indices;
        cache->index_capacity = index_capacity;
        cache->window_items = window_items;
    }
    return true;
}



/**
 * Copy one retained attribute, or derive the vector endpoints, into one row array.
 *
 * @param visual the visual
 * @param vector_mode whether the visual is a straight vector
 * @param attrs the four retained attributes
 * @param cache the cache
 * @param row the row payload
 * @param item_count the logical item count
 */
static void _stroke_pull_fill_row(
    const DvzVisual* visual, bool vector_mode, const DvzVisualAttr* attrs[4],
    DvzStrokeQuadGpuCache* cache, uint32_t row, uint64_t item_count)
{
    ANN(visual);
    ANN(attrs);
    ANN(cache);
    if (vector_mode && row <= DVZ_STROKE_PULL_PAYLOAD_POSITION_END)
    {
        // Both endpoints derive from the anchor, the displacement and the vector params.
        const float* position = (const float*)attrs[0]->data;
        const float* vector = (const float*)attrs[1]->data;
        for (uint64_t i = 0; i < item_count; i++)
        {
            _stroke_quad_vector_endpoints(
                visual, &position[3 * i], &vector[3 * i], &cache->position_start[3 * i],
                &cache->position_end[3 * i]);
        }
        return;
    }
    // The cache keeps its own copy so retained attributes may change before the upload is
    // consumed.
    size_t bytes = (size_t)item_count * STROKE_PULL_ROW_SIZE[row];
    dvz_memcpy(*_stroke_pull_row_slot(cache, row), bytes, attrs[row]->data, bytes);
}



/**
 * Give one payload a new content serial so it uploads again.
 *
 * @param cache the cache
 * @param payload the payload
 */
static void _stroke_pull_bump(DvzStrokeQuadGpuCache* cache, uint32_t payload)
{
    ANN(cache);
    ASSERT(payload < DVZ_STROKE_PULL_PAYLOAD_COUNT);
    cache->content_serial[payload] = ++cache->next_serial;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Set the storage-pulled stroke-quad pipeline layout shared by segments and straight vectors.
 *
 * The pipeline has no vertex buffer, binding or attribute: the vertex stages read the four row
 * arrays from set-1 storage bindings.
 *
 * @param out pipeline descriptor to update
 */
void _stroke_pull_pipeline_layout(DvzSceneVisualPipelineDesc* out)
{
    ANN(out);
    out->vertex_buffer_count = 0;
    out->binding_count = 0;
    out->attr_count = 0;
    out->storage_input_count = DVZ_STROKE_PULL_INPUT_COUNT;
}



/**
 * Resolve the draw of one storage-pulled stroke-quad descriptor.
 *
 * The draw describes one storage window: four corners per window item and the window-local
 * index list. The runtime repeats it once per window, rebinding set 1 at the window offsets.
 * Item ranges are refused: no public route issues one for straight strokes, and a range would
 * need per-window clipping.
 *
 * @param visual the stroke-quad visual descriptor
 * @param shader_format the target shader format
 * @param out the output draw descriptor
 * @return whether the descriptor carries a valid pulled quad draw
 */
bool _stroke_pull_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out)
{
    ANN(visual);
    ANN(out);
    if (visual->has_item_range || visual->vbuf_count != 0 ||
        visual->storage_input_count != DVZ_STROKE_PULL_INPUT_COUNT ||
        visual->storage_item_count == 0 ||
        visual->storage_item_count > DVZ_SCENE_STORAGE_ITEM_MAX ||
        !_scene_storage_window_items_valid(visual->storage_window_items))
        return false;
    if (!_scene_visual_default_draw_desc(visual, shader_format, out))
        return false;
    uint64_t window_items = visual->storage_item_count < visual->storage_window_items
                                ? visual->storage_item_count
                                : visual->storage_window_items;
    if (!out->indexed ||
        out->index_count !=
            _scene_storage_index_count(visual->storage_item_count, visual->storage_window_items))
        return false;
    out->vertex_count = (uint32_t)(window_items * DVZ_SCENE_STORAGE_QUAD_CORNERS);
    out->first_vertex = 0;
    out->first_index = 0;
    out->base_vertex = 0;
    out->first_instance = 0;
    out->instance_count = 1;
    return true;
}



/**
 * Return the storage window size of one pulled stroke-quad visual.
 *
 * Tests may lower it through the scene test hook to exercise window seams with small inputs.
 *
 * @param visual the visual
 * @return items per storage window
 */
uint64_t _stroke_pull_window_items(const DvzVisual* visual)
{
    ANN(visual);
    if (visual->scene != NULL &&
        _scene_storage_window_items_valid(visual->scene->test.storage_window_items))
        return visual->scene->test.storage_window_items;
    return DVZ_SCENE_STORAGE_WINDOW_ITEMS;
}



/**
 * Return the CPU bytes one pulled stroke-quad cache holds, at its allocated capacity.
 *
 * @param cache the cache
 * @return the allocated byte size
 */
uint64_t _stroke_quad_cache_bytes(const DvzStrokeQuadGpuCache* cache)
{
    ANN(cache);
    uint64_t row_bytes = 0;
    for (uint32_t row = 0; row < STROKE_PULL_ROW_COUNT; row++)
        row_bytes += STROKE_PULL_ROW_SIZE[row];
    return cache->item_capacity * row_bytes + cache->index_capacity * sizeof(uint32_t);
}



/**
 * Bring one pulled stroke-quad CPU cache up to date with the retained attributes.
 *
 * A dirty cache, a new item count, a new window size or a new capacity rebuilds every row
 * array. Otherwise only the row arrays whose retained attributes have a dirty range are copied
 * again; both vector endpoints follow a dirty anchor or displacement. Each rebuilt payload gets a
 * new content serial, so it uploads until a successful emission commits it. The index payload
 * depends only on the index count, so it gets a new serial only when that count changes; a GPU
 * copy lost to an emitter reset or to another representation is handled by the committed
 * serials. Clearing `dirty` here is safe: the uncommitted serials keep the visual pending while
 * the upload is not committed.
 *
 * A failed allocation leaves the previous cache intact and marks it dirty, so the visual stays
 * pending and the next emission retries a full rebuild. Unusable attributes (missing,
 * inconsistent or too many rows) mark the rows stale and set `invalid_skip`, and clear `dirty`:
 * retrying cannot succeed until a source edit, which makes the visual pending by itself. The next
 * usable update rebuilds every row even if the count returns to its old value.
 *
 * @param visual the segment or vector visual
 * @param vector_mode whether the visual is a straight vector
 * @return whether the cache is ready for upload
 */
bool _stroke_quad_cache_update(DvzVisual* visual, bool vector_mode)
{
    ANN(visual);
    DvzStrokeQuadGpuCache* cache = _stroke_pull_cache(visual, vector_mode);
    const DvzVisualAttr* attrs[STROKE_PULL_ROW_COUNT] = {0};
    uint64_t item_count = 0;
    const char* label = vector_mode ? "vector" : "segment";
    bool usable = _stroke_pull_attrs(visual, vector_mode, attrs, &item_count);
    if (usable && item_count > DVZ_SCENE_STORAGE_ITEM_MAX)
    {
        log_error("%s visual item count %" PRIu64 " is too large", label, item_count);
        usable = false;
    }
    if (!usable)
    {
        // Attribute dirty ranges consumed while the visual is skipped are not seen again.
        cache->stale_rows = true;
        cache->invalid_skip = true;
        cache->dirty = false;
        return false;
    }
    cache->invalid_skip = false;

    uint64_t window_items = _stroke_pull_window_items(visual);
    bool full = cache->dirty || cache->stale_rows || cache->item_count != item_count ||
                cache->window_items != window_items;
    bool resized = false;
    if (!_stroke_pull_ensure_storage(cache, item_count, window_items, &resized))
    {
        log_error("failed to allocate %s visual derived GPU cache", label);
        cache->dirty = true;
        return false;
    }
    full = full || resized;

    bool rebuilt[STROKE_PULL_ROW_COUNT] = {0};
    for (uint32_t row = 0; row < STROKE_PULL_ROW_COUNT; row++)
    {
        bool row_dirty = full || attrs[row]->dirty_item_count > 0;
        // A vector endpoint row depends on both the anchor and the displacement.
        if (vector_mode && row <= DVZ_STROKE_PULL_PAYLOAD_POSITION_END)
            row_dirty = full || attrs[0]->dirty_item_count > 0 || attrs[1]->dirty_item_count > 0;
        rebuilt[row] = row_dirty;
    }
    for (uint32_t row = 0; row < STROKE_PULL_ROW_COUNT; row++)
    {
        if (!rebuilt[row])
            continue;
        // One vector pass fills both endpoint rows.
        if (vector_mode && row == DVZ_STROKE_PULL_PAYLOAD_POSITION_END)
        {
            _stroke_pull_bump(cache, row);
            continue;
        }
        _stroke_pull_fill_row(visual, vector_mode, attrs, cache, row, item_count);
        _stroke_pull_bump(cache, row);
    }

    uint64_t index_count = _scene_storage_index_count(item_count, window_items);
    if (index_count != cache->index_count ||
        cache->content_serial[DVZ_STROKE_PULL_PAYLOAD_INDEX] == 0)
        _stroke_pull_bump(cache, DVZ_STROKE_PULL_PAYLOAD_INDEX);
    cache->item_count = item_count;
    cache->vertex_count = item_count;
    cache->index_count = index_count;
    cache->dirty = false;
    cache->stale_rows = false;
    return true;
}
