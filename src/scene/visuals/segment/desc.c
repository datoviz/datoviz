/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Segment visual descriptor lowering                                                           */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "segment/internal.h"

#include <vulkan/vulkan_core.h>

#include "_assertions.h"
#include "_visual_pipeline_internal.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve storage-pulled stroke-quad descriptor metadata.
 *
 * The four row arrays are storage inputs, not vertex buffers: the descriptor carries no vertex
 * buffer, and its vertex count is the logical item count the storage windows cover.
 *
 * @param emitter the persistent emitter
 * @param meta the typed visual metadata
 * @param out the output visual descriptor
 * @param error optional diagnostic output
 * @return whether descriptor metadata was resolved
 */
bool _scene_stroke_quad_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error)
{
    ANN(emitter);
    ANN(meta);
    ANN(out);
    const char* keys[DVZ_STROKE_PULL_INPUT_COUNT] = {
        meta->position_start_id, meta->position_end_id, meta->color_id, meta->line_width_id};
    static const uint32_t strides[DVZ_STROKE_PULL_INPUT_COUNT] = {
        3 * sizeof(float), 3 * sizeof(float), 4 * sizeof(uint8_t), sizeof(float)};
    uint64_t ids[DVZ_STROKE_PULL_INPUT_COUNT] = {0};
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_INPUT_COUNT; i++)
        ids[i] = _scene_visual_desc_resource(emitter, keys[i]);
    uint64_t index_id = _scene_visual_desc_resource(emitter, meta->index_id);
    uint64_t material_id = _scene_visual_desc_resource(emitter, meta->material_id);
    if (ids[0] == 0 || ids[1] == 0 || ids[2] == 0 || ids[3] == 0 || index_id == 0 ||
        material_id == 0)
    {
        if (error != NULL)
            *error = "typed segment metadata missing endpoint/color/width/index/cap resource";
        return false;
    }
    if (meta->storage_item_count == 0 ||
        !_scene_storage_window_items_valid(meta->storage_window_items))
    {
        if (error != NULL)
            *error = "typed segment metadata missing storage item count or window size";
        return false;
    }

    out->kind = DVZ_SCENE_VISUAL_DESC_SEGMENT;
    out->vbuf_count = 0;
    out->storage_input_count = DVZ_STROKE_PULL_INPUT_COUNT;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_INPUT_COUNT; i++)
    {
        out->storage_buffer_ids[i] = ids[i];
        out->storage_strides[i] = strides[i];
    }
    out->storage_item_count = meta->storage_item_count;
    out->storage_window_items = meta->storage_window_items;
    out->vertex_count = meta->storage_item_count;
    out->topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    out->index_buffer_id = index_id;
    out->material_buffer_id = material_id;
    return _scene_visual_desc_finish_index(
        emitter, meta, out, "typed segment index count exceeds uint32", error);
}



/**
 * Resolve segment descriptor metadata.
 *
 * @param emitter the persistent emitter
 * @param meta the typed visual metadata
 * @param out the output visual descriptor
 * @param error optional diagnostic output
 * @return whether descriptor metadata was resolved
 */
bool _scene_segment_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error)
{
    return _scene_stroke_quad_visual_desc_from_metadata(emitter, meta, out, error);
}
