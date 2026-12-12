/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM 3D record layout probe                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_api_layout.h"
#include "scene_api_internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Report the wasm32 layout of one probed public record.
 *
 * Diagnostics only (see `scene_api_layout.h`). The words are the record size, its alignment,
 * its field count, then one (offset, size) pair per field in declaration order. Pass a NULL
 * output to query the word count.
 *
 * @param record_index record index, from zero
 * @param out_words output words, or NULL
 * @param max_words number of words that fit in the output
 * @return the number of words of the record, or -1 past the last record or for a short output
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_layout_probe(uint32_t record_index, uint32_t* out_words, uint32_t max_words)
{
    if (record_index >= DVZ_WASM_LAYOUT_RECORD_COUNT)
        return -1;
    const DvzWasmLayoutRecord* record = &DVZ_WASM_LAYOUT_RECORDS[record_index];
    const uint32_t needed = 3u + 2u * record->field_count;
    if (out_words == NULL)
        return (int)needed;
    if (max_words < needed)
        return -1;
    out_words[0] = record->size;
    out_words[1] = record->align;
    out_words[2] = record->field_count;
    for (uint32_t i = 0; i < record->field_count; i++)
    {
        out_words[3 + 2 * i] = record->fields[i].offset;
        out_words[4 + 2 * i] = record->fields[i].size;
    }
    return (int)needed;
}



/**
 * Return the name of a probed record or of one of its fields.
 *
 * @param record_index record index, from zero
 * @param field_index field index, or -1 for the record name
 * @return a static NUL-terminated name, or NULL for an invalid index
 */
EMSCRIPTEN_KEEPALIVE
const char* dvz_wasm_api_layout_probe_name(uint32_t record_index, int32_t field_index)
{
    if (record_index >= DVZ_WASM_LAYOUT_RECORD_COUNT)
        return NULL;
    const DvzWasmLayoutRecord* record = &DVZ_WASM_LAYOUT_RECORDS[record_index];
    if (field_index < 0)
        return record->name;
    if ((uint32_t)field_index >= record->field_count)
        return NULL;
    return record->fields[field_index].name;
}
