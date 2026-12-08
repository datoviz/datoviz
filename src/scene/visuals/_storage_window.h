/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Storage-window facts for vertex-pulled quads                                                 */
/*************************************************************************************************/

/*
 * A storage-pulled visual draws one virtual quad (4 corners, 6 indices) per logical item and
 * reads its per-item rows from read-only vertex-stage storage buffers. Each draw binds one
 * window of at most `window_items` rows at a static, aligned offset and reuses one window-local
 * index buffer, so the largest index value stays at 4 * window_items - 1.
 *
 * The constants are portable guarantees, not device queries:
 * - 2^22 items keep the largest index at 0xFFFFFF, the Vulkan maxDrawIndexedIndexValue minimum
 *   without fullDrawIndexUint32;
 * - a window base that is a multiple of 64 items keeps 12-byte and 4-byte row offsets aligned
 *   to 256 bytes, the largest minStorageBufferOffsetAlignment Vulkan allows and the WebGPU
 *   default;
 * - every binding stays below 2^27 bytes, the Vulkan maxStorageBufferRange minimum and the
 *   WebGPU default maxStorageBufferBindingSize.
 */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SCENE_STORAGE_WINDOW_ITEMS      (1u << 22)
#define DVZ_SCENE_STORAGE_ITEM_GRANULE      64u
#define DVZ_SCENE_STORAGE_OFFSET_ALIGNMENT  256u
#define DVZ_SCENE_STORAGE_BINDING_MAX_BYTES (1u << 27)
#define DVZ_SCENE_STORAGE_MAX_INDEX_VALUE   0xFFFFFFu
#define DVZ_SCENE_STORAGE_INPUT_MAX         4u
#define DVZ_SCENE_STORAGE_QUAD_CORNERS      4u
#define DVZ_SCENE_STORAGE_QUAD_INDICES      6u
// One-based u32 item identities reserve zero, so the last valid item is UINT32_MAX - 1.
#define DVZ_SCENE_STORAGE_ITEM_MAX (UINT32_MAX - 1u)



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

bool _scene_storage_window_items_valid(uint64_t window_items);

uint32_t _scene_storage_window_count(uint64_t item_count, uint64_t window_items);

bool _scene_storage_window_range(
    uint64_t item_count, uint64_t window_items, uint32_t window, uint64_t* out_first,
    uint64_t* out_count);

uint64_t _scene_storage_window_bound_items(
    uint64_t capacity_items, uint64_t first_item, uint64_t window_items);

bool _scene_storage_window_binding(
    uint64_t first_item, uint64_t bound_items, uint32_t stride, uint64_t buffer_bytes,
    uint64_t* out_offset, uint64_t* out_size);

uint64_t _scene_storage_capacity_items(uint64_t item_count);

uint64_t _scene_storage_index_count(uint64_t item_count, uint64_t window_items);

void _scene_storage_fill_window_indices(uint32_t* indices, uint64_t item_count);

bool _scene_storage_bind_group_key(
    char* out, size_t out_size, uint64_t layout_id, uint64_t material_id, uint64_t light_id,
    const uint64_t* buffer_ids, uint32_t buffer_count, uint64_t first_item, uint64_t bound_items);
