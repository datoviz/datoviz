/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene visual lowering                                                                        */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_assertions.h"
#include "scene_emit/visual_lowering.h"
#include "image/internal.h"
#include "registry/registry.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve retained visual family state into reusable renderable lowering facts.
 *
 * @param visual the retained visual
 * @param out the output lowering facts
 * @return whether lowering facts were resolved
 */
bool _scene_visual_lowering_resolve(const DvzVisual* visual, DvzVisualLowering* out)
{
    ANN(visual);
    ANN(out);
    const DvzVisualFamilyOps* ops = _scene_visual_family_ops(visual->type);
    if (ops == NULL || ops->resolve_lowering == NULL)
        return false;
    return ops->resolve_lowering(visual, out);
}



/**
 * Return whether the retained source of one visual can be lowered to its drawn representation now.
 *
 * Only derived representations that may skip an unusable source are checked: pulled stroke
 * quads, stroked paths and generated image quads. Other visuals report true. This reads the
 * current retained source only and never logs, uploads or changes caches and resource ownership,
 * so draw planning, queries and frame-demand checks can call it before the next emission. Cached
 * `invalid_skip` flags only describe the last upload decision and go stale after a retained edit.
 *
 * @param visual the retained visual
 * @return whether the current source of the drawn representation is usable
 */
bool _scene_visual_source_usable(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return true;
    if (lowering.renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
        lowering.stroke_quad_cache != NULL)
        return _stroke_quad_source_usable(visual, visual->type == DVZ_VISUAL_TYPE_VECTOR);
    if (lowering.renderable_kind == DVZ_RENDERABLE_PATH_STROKE &&
        lowering.path_stroke_cache != NULL)
        return _path_stroke_source_usable(visual);
    // A thin path has no skip route: its rebuild failure leaves an empty index that fails
    // the emission's draw metadata, whatever the cause.
    if (lowering.path_thin_cache != NULL)
        return true;
    if (_image_uses_generated_quads(visual))
        return _image_generated_quad_source_usable(visual);
    return true;
}



/**
 * Return the reusable renderable primitive kind emitted by one retained visual.
 *
 * @param visual the retained visual
 * @return renderable primitive kind
 */
DvzRenderableKind _scene_visual_lowering_renderable_kind(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return DVZ_RENDERABLE_NONE;
    return lowering.renderable_kind;
}



/**
 * Return the descriptor kind emitted by one retained visual.
 *
 * @param visual the retained visual
 * @return descriptor kind
 */
DvzSceneVisualDescKind _scene_visual_lowering_desc_kind(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return DVZ_SCENE_VISUAL_DESC_NONE;
    return lowering.desc_kind;
}



/**
 * Fill family-owned FramePlan metadata fields from one retained visual.
 *
 * @param visual the retained visual
 * @param metadata the metadata being built
 * @return whether the family-owned metadata was valid
 */
bool _scene_visual_lowering_fill_metadata(
    const DvzVisual* visual, DvzFramePlanVisualMeta* metadata)
{
    ANN(visual);
    ANN(metadata);
    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return false;
    const DvzVisualFamilyOps* ops = _scene_visual_family_ops(visual->type);
    if (ops == NULL)
        return false;
    if (ops->fill_metadata == NULL)
        return true;
    return ops->fill_metadata(visual, &lowering, metadata);
}



/**
 * Return whether one visual samples the panel volume-occlusion target.
 *
 * @param visual the retained visual
 * @return whether volume occlusion is enabled for the visual
 */
bool _scene_visual_lowering_volume_occluded(const DvzVisual* visual)
{
    ANN(visual);
    return _visual_family_state(visual)->volume_occluded;
}



/**
 * Return the topology stamped on one visual's dense position uploads.
 *
 * @param visual the retained visual
 * @return the lowering override when present, otherwise the family topology
 */
uint32_t _scene_visual_lowering_position_topology(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    if (_scene_visual_lowering_resolve(visual, &lowering) && lowering.has_position_topology)
        return lowering.position_topology;
    return (uint32_t)_visual_family_state(visual)->topology;
}
