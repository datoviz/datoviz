/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Visual upload payload descriptors                                                            */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_VISUAL_UPLOAD_PAYLOAD_MAX 9



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct DvzVisualUploadPayload
{
    const char* name;
    const void* data;
    uint32_t item_size;
    uint64_t item_count;
    bool index;
    // Optional float fields, repeated at item_size stride, authored in logical pixels.
    uint32_t screen_space_offset_count;
    uint32_t screen_space_offsets[2];
    // Optional DRP2 buffer usage, 0 for the vertex (or index) default.
    uint32_t buffer_usage;
    // Optional allocated rows (at least item_count) so appends reuse the buffer, 0 for exact.
    uint64_t capacity_items;
} DvzVisualUploadPayload;
