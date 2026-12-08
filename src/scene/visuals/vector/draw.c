/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Vector visual draw descriptors                                                               */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "vector/internal.h"

#include "_assertions.h"
#include "_visual_pipeline_internal.h"
#include "registry/registry.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve vector visual draw-count metadata.
 *
 * Straight vectors share the storage-pulled segment quads; curved vectors keep the path draw.
 *
 * @param visual the visual descriptor
 * @param shader_format the target shader format
 * @param out the output draw descriptor
 * @return whether draw metadata was resolved
 */
bool _scene_vector_visual_draw_desc(
    const DvzSceneVisualDesc* visual, DvzSceneShaderFormat shader_format,
    DvzSceneVisualDrawDesc* out)
{
    ANN(visual);
    ANN(out);
    if (_scene_visual_desc_is_segment(visual->kind))
        return _stroke_pull_draw_desc(visual, shader_format, out);
    return _scene_visual_default_draw_desc(visual, shader_format, out);
}
