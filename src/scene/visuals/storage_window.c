/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Storage-window facts for vertex-pulled quads                                                 */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>

#include "_assertions.h"
#include "_compat.h"
#include "_overflow.h"
#include "_storage_window.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether one window size keeps every pulled draw within the portable limits.
 *
 * The size must be a non-zero multiple of the alignment granule and at most 2^22 items, so the
 * largest window-local index is at most 0xFFFFFF and a 12-byte row window stays below 2^27 bytes.
 *
 * @param window_items items per window
 * @return whether the window size is valid
 */
bool _scene_storage_window_items_valid(uint64_t window_items)
{
    return window_items > 0 && window_items % DVZ_SCENE_STORAGE_ITEM_GRANULE == 0 &&
           window_items <= DVZ_SCENE_STORAGE_WINDOW_ITEMS;
}



/**
 * Return the number of windows that cover one item count.
 *
 * @param item_count logical item count
 * @param window_items items per window
 * @return the window count, or zero for an empty or invalid input
 */
uint32_t _scene_storage_window_count(uint64_t item_count, uint64_t window_items)
{
    if (item_count == 0 || item_count > DVZ_SCENE_STORAGE_ITEM_MAX ||
        !_scene_storage_window_items_valid(window_items))
        return 0;
    return (uint32_t)((item_count + window_items - 1) / window_items);
}



/**
 * Return the item range drawn by one window.
 *
 * @param item_count logical item count
 * @param window_items items per window
 * @param window window index
 * @param out_first output first global item of the window
 * @param out_count output item count of the window
 * @return whether the window exists
 */
bool _scene_storage_window_range(
    uint64_t item_count, uint64_t window_items, uint32_t window, uint64_t* out_first,
    uint64_t* out_count)
{
    ANN(out_first);
    ANN(out_count);
    *out_first = 0;
    *out_count = 0;
    uint32_t window_count = _scene_storage_window_count(item_count, window_items);
    if (window >= window_count)
        return false;
    uint64_t first = (uint64_t)window * window_items;
    uint64_t count = item_count - first;
    *out_first = first;
    *out_count = count < window_items ? count : window_items;
    return true;
}



/**
 * Return the rows one window binds from a buffer holding `capacity_items` rows.
 *
 * The bound range follows the allocated capacity, not the live item count, so shrinking and
 * regrowing within one capacity keeps the same binding.
 *
 * @param capacity_items allocated rows of the smallest source buffer
 * @param first_item first global item of the window
 * @param window_items items per window
 * @return bound rows, or zero when the window starts beyond the capacity
 */
uint64_t _scene_storage_window_bound_items(
    uint64_t capacity_items, uint64_t first_item, uint64_t window_items)
{
    if (first_item >= capacity_items)
        return 0;
    uint64_t rest = capacity_items - first_item;
    return rest < window_items ? rest : window_items;
}



/**
 * Resolve the byte range of one window binding and check it against the portable limits.
 *
 * @param first_item first global item of the window
 * @param bound_items rows bound by the window
 * @param stride row stride in bytes
 * @param buffer_bytes allocated buffer size
 * @param out_offset output binding offset
 * @param out_size output binding size
 * @return whether the binding is aligned, in range and within the binding limit
 */
bool _scene_storage_window_binding(
    uint64_t first_item, uint64_t bound_items, uint32_t stride, uint64_t buffer_bytes,
    uint64_t* out_offset, uint64_t* out_size)
{
    ANN(out_offset);
    ANN(out_size);
    *out_offset = 0;
    *out_size = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint64_t end = 0;
    if (stride == 0 || stride % 4 != 0 || bound_items == 0 ||
        _dvz_mul_u64_overflows(first_item, stride, &offset) ||
        _dvz_mul_u64_overflows(bound_items, stride, &size) ||
        _dvz_add_u64_overflows(offset, size, &end))
        return false;
    if (offset % DVZ_SCENE_STORAGE_OFFSET_ALIGNMENT != 0 ||
        size > DVZ_SCENE_STORAGE_BINDING_MAX_BYTES || end > buffer_bytes)
        return false;
    *out_offset = offset;
    *out_size = size;
    return true;
}



/**
 * Return the bucketed row capacity allocated for one item count.
 *
 * Capacities grow in quarter-octave steps (at most 25% padding) so appends reallocate buffers
 * and create window bind groups a bounded, logarithmic number of times. Every capacity is a
 * multiple of the alignment granule.
 *
 * @param item_count logical item count, at most DVZ_SCENE_STORAGE_ITEM_MAX
 * @return the capacity in rows, at least the item count, or zero for no item
 */
uint64_t _scene_storage_capacity_items(uint64_t item_count)
{
    if (item_count == 0)
        return 0;
    uint64_t count = item_count < 256 ? 256 : item_count;
    uint64_t octave = 256;
    while (octave <= count / 2)
        octave <<= 1;
    uint64_t step = octave / 4;
    return ((count + step - 1) / step) * step;
}



/**
 * Return the window-local index count shared by every window of one item count.
 *
 * @param item_count logical item count
 * @param window_items items per window
 * @return six indices per item of the largest window, or zero when invalid
 */
uint64_t _scene_storage_index_count(uint64_t item_count, uint64_t window_items)
{
    if (_scene_storage_window_count(item_count, window_items) == 0)
        return 0;
    uint64_t items = item_count < window_items ? item_count : window_items;
    return items * DVZ_SCENE_STORAGE_QUAD_INDICES;
}



/**
 * Write the window-local quad indices of `item_count` items.
 *
 * Item j uses the virtual corners 4j..4j+3 in the order {0, 1, 2, 0, 2, 3}: corners 0 and 1 sit
 * at the start endpoint and corners 2 and 3 at the end endpoint, matching `vertex_index & 3`.
 *
 * @param indices output array of 6 * item_count indices
 * @param item_count items in the largest window
 */
void _scene_storage_fill_window_indices(uint32_t* indices, uint64_t item_count)
{
    if (item_count == 0)
        return;
    ANN(indices);
    static const uint32_t quad[DVZ_SCENE_STORAGE_QUAD_INDICES] = {0, 1, 2, 0, 2, 3};
    for (uint64_t j = 0; j < item_count; j++)
    {
        uint32_t base = (uint32_t)(j * DVZ_SCENE_STORAGE_QUAD_CORNERS);
        for (uint32_t k = 0; k < DVZ_SCENE_STORAGE_QUAD_INDICES; k++)
            indices[j * DVZ_SCENE_STORAGE_QUAD_INDICES + k] = base + quad[k];
    }
}



/**
 * Build the persistent key of one window bind group, refusing truncation.
 *
 * The key names every resource and the exact row range the bind group binds, so two windows or
 * two capacities never share a bind group.
 *
 * @param out output key
 * @param out_size output capacity
 * @param layout_id bind group layout id
 * @param material_id material params buffer id
 * @param light_id panel lights buffer id
 * @param buffer_ids storage buffer ids
 * @param buffer_count storage buffer count, at most DVZ_SCENE_STORAGE_INPUT_MAX
 * @param first_item first global item of the window
 * @param bound_items rows bound by the window
 * @return whether the complete key fits
 */
bool _scene_storage_bind_group_key(
    char* out, size_t out_size, uint64_t layout_id, uint64_t material_id, uint64_t light_id,
    const uint64_t* buffer_ids, uint32_t buffer_count, uint64_t first_item, uint64_t bound_items)
{
    ANN(out);
    if (out_size == 0 || buffer_count > DVZ_SCENE_STORAGE_INPUT_MAX ||
        (buffer_count > 0 && buffer_ids == NULL))
        return false;
    out[0] = '\0';
    uint64_t ids[DVZ_SCENE_STORAGE_INPUT_MAX] = {0};
    for (uint32_t i = 0; i < buffer_count; i++)
        ids[i] = buffer_ids[i];
    int written = dvz_snprintf(
        out, out_size,
        "_bgsp_%" PRIx64 "_%" PRIx64 "_%" PRIx64 "_%" PRIx64 "_%" PRIx64 "_%" PRIx64
        "_%" PRIx64 "_b%" PRIx64 "_n%" PRIx64,
        layout_id, material_id, light_id, ids[0], ids[1], ids[2], ids[3], first_item,
        bound_items);
    if (written < 0 || (size_t)written >= out_size)
    {
        out[0] = '\0';
        return false;
    }
    return true;
}
