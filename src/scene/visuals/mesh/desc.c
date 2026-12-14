/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Mesh visual descriptor lowering                                                              */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "mesh/internal.h"

#include <stdint.h>

#include "_assertions.h"
#include "_visual_pipeline_internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve mesh descriptor metadata.
 *
 * @param emitter the persistent emitter
 * @param meta the typed visual metadata
 * @param out the output visual descriptor
 * @param error optional diagnostic output
 * @return whether descriptor metadata was resolved
 */
bool _scene_mesh_visual_desc_from_metadata(
    DvzFramePlanEmitter* emitter, const DvzFramePlanVisualMeta* meta, DvzSceneVisualDesc* out,
    const char** error)
{
    ANN(out);
    if (!_scene_visual_desc_set_primary_position(
            emitter, meta, meta->position_id, "typed visual metadata missing position resource",
            out, error))
        return false;

    uint64_t color_id = _scene_visual_desc_resource(emitter, meta->color_id);
    if (color_id == 0)
    {
        if (error != NULL)
            *error = "typed primitive metadata missing color resource";
        return false;
    }

    out->kind = _scene_visual_meta_desc_kind(&emitter->resources, meta);
    out->vbuf_ids[out->vbuf_count++] = color_id;
    uint64_t normal_id = _scene_visual_desc_resource(emitter, meta->normal_id);
    if (normal_id != 0)
    {
        out->vbuf_ids[out->vbuf_count++] = normal_id;
        out->has_normal = true;
    }

    uint64_t texture_id = _scene_visual_desc_resource(emitter, meta->texture_id);
    if (texture_id != 0)
    {
        uint64_t texcoords_id = _scene_visual_desc_resource(emitter, meta->texcoords_id);
        if (normal_id == 0 || texcoords_id == 0)
        {
            if (error != NULL)
                *error = "typed textured mesh metadata missing normal/texcoords resource";
            return false;
        }
        out->kind = DVZ_SCENE_VISUAL_DESC_TEXTURED_MESH;
        out->vbuf_ids[out->vbuf_count++] = texcoords_id;
        out->image_texture_id = texture_id;
        out->image_nearest_sampler = meta->image_nearest_sampler;
        out->image_color_role = _scene_visual_desc_resource_color_role(emitter, texture_id);
        if (out->image_color_role == DVZ_COLOR_ROLE_NONE)
            out->image_color_role = meta->image_color_role;
    }

    uint64_t instance_transform_id =
        _scene_visual_desc_resource(emitter, meta->instance_transform_id);
    if (instance_transform_id != 0)
    {
        if (texture_id != 0)
        {
            if (error != NULL)
                *error = "typed textured mesh instancing is not supported";
            return false;
        }
        out->vbuf_ids[out->vbuf_count++] = instance_transform_id;
        out->has_instance_transform = true;
        uint64_t instance_count =
            _resource_logical_item_count(&emitter->resources, instance_transform_id);
        if (instance_count == 0 || instance_count > UINT32_MAX)
        {
            if (error != NULL)
                *error = "typed mesh instance_transform count is invalid";
            return false;
        }
        out->instance_count = (uint32_t)instance_count;
    }

    if (meta->item_state_words_id[0] != '\0' &&
        (_scene_visual_desc_resource(emitter, meta->item_state_words_id) == 0 ||
         _scene_visual_desc_resource(emitter, meta->selection_id) == 0 ||
         _scene_visual_desc_resource(emitter, meta->item_state_style_id) == 0))
    {
        if (error != NULL)
            *error = "typed indexed state metadata missing words, indices, or style resource";
        return false;
    }
    uint64_t selection_id = _scene_visual_desc_resource(emitter, meta->selection_id);
    uint64_t item_state_style_id =
        _scene_visual_desc_resource(emitter, meta->item_state_style_id);
    if (selection_id != 0)
    {
        if (texture_id != 0)
        {
            if (error != NULL)
                *error = "typed textured mesh item_state styling is not supported";
            return false;
        }
        if (item_state_style_id == 0)
        {
            if (error != NULL)
                *error = "typed mesh metadata missing item-state style resource";
            return false;
        }
        out->vbuf_ids[out->vbuf_count++] = selection_id;
        out->has_item_state = true;
        out->item_state_words_buffer_id =
            _scene_visual_desc_resource(emitter, meta->item_state_words_id);
        out->has_indexed_item_state = out->item_state_words_buffer_id != 0;
        out->item_state_style_buffer_id = item_state_style_id;
    }

    if (meta->surface_quad_id[0] != '\0')
    {
        uint64_t id = _scene_visual_desc_resource(emitter, meta->surface_quad_id);
        if (!id || out->vbuf_count != 2 || meta->fragment_clip_id[0] || meta->index_id[0])
        {
            if (error != NULL)
                *error = "invalid surface quad attributes";
            return false;
        }
        out->has_surface_quad = true;
        out->vbuf_ids[out->vbuf_count++] = id;
    }
    uint64_t clip_id = _scene_visual_desc_resource(emitter, meta->fragment_clip_id);
    if (meta->fragment_clip_id[0] != '\0' && clip_id == 0)
    {
        if (error != NULL)
            *error = "typed mesh metadata missing fragment-clip resource";
        return false;
    }
    if (clip_id != 0)
    {
        out->has_fragment_clip = true;
        out->vbuf_ids[out->vbuf_count++] = clip_id;
    }
    uint64_t pos_buf = out->vbuf_ids[0];
    out->topology = _scene_visual_desc_resource_topology(emitter, pos_buf);
    if (out->topology == UINT32_MAX)
        out->topology = meta->topology;
    if (out->topology == UINT32_MAX)
    {
        if (error != NULL)
            *error = "typed primitive metadata missing topology resource";
        return false;
    }
    out->index_buffer_id = _scene_visual_desc_resource(emitter, meta->index_id);
    out->material_buffer_id = _scene_visual_desc_resource(emitter, meta->material_id);
    return _scene_visual_desc_finish_index(
        emitter, meta, out, "typed index metadata count exceeds uint32", error);
}
