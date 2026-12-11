/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path visual lowering                                                                         */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "path/internal.h"

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"

#include <stddef.h>
#include "_visual_pipeline_internal.h"
#include "registry/registry.h"
#include "stroke/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve path visual lowering facts.
 *
 * @param visual the retained visual
 * @param out output lowering facts
 * @return whether lowering facts were resolved
 */
bool _scene_path_visual_lowering(const DvzVisual* visual, DvzVisualLowering* out)
{
    ANN(visual);
    ANN(out);

    dvz_memset(out, sizeof(DvzVisualLowering), 0, sizeof(DvzVisualLowering));
    out->draw_position_attr = "position";
    if (_visual_family_state(visual)->path.line.mode == DVZ_PATH_LINE_THIN)
    {
        // Thin: the retained positions drawn through a derived LINE_LIST index, whatever the
        // stroke attributes are.
        out->renderable_kind = DVZ_RENDERABLE_INDEXED_MESH;
        out->desc_kind = _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PRIMITIVE);
        out->path_thin_cache = &_visual_family_state(visual)->path.line.thin;
        out->has_position_topology = true;
        out->position_topology = DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST;
        return true;
    }
    out->renderable_kind = _scene_visual_has_dense_attr(visual, "line_width")
                               ? DVZ_RENDERABLE_PATH_STROKE
                               : DVZ_RENDERABLE_INDEXED_MESH;
    out->desc_kind = out->renderable_kind == DVZ_RENDERABLE_PATH_STROKE
                         ? _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PATH)
                         : _scene_visual_family_desc_kind(DVZ_VISUAL_TYPE_PRIMITIVE);
    out->needs_material_params = out->renderable_kind == DVZ_RENDERABLE_PATH_STROKE;
    out->path_stroke_cache = &_visual_family_state(visual)->path.gpu;
    const DvzPathState* path = &_visual_family_state(visual)->path;
    if (path->dash.count > 0)
    {
        if (out->renderable_kind != DVZ_RENDERABLE_PATH_STROKE)
        {
            // Dashes exist only in the stroked lane: refuse rather than draw a solid strip.
            log_error("a dashed path needs the stroked lane: set stroke_width_px");
            return false;
        }
        // Dash period, offset and entries are logical pixels, scaled like stroke widths.
        out->material_param_fields[out->material_param_field_count++] =
            (DvzScenePayloadFieldDesc){
                .name = "path_dash.period_offset_px",
                .offset = offsetof(DvzSceneMaterialParams, path_dash) + sizeof(float),
                .count = 2,
                .authored_unit = DVZ_SCENE_PAYLOAD_UNIT_LOGICAL_PX,
                .runtime_unit = DVZ_SCENE_PAYLOAD_UNIT_PHYSICAL_PX,
            };
        out->material_param_fields[out->material_param_field_count++] =
            (DvzScenePayloadFieldDesc){
                .name = "path_dash.pattern_px",
                .offset = offsetof(DvzSceneMaterialParams, path_dash) + 4 * sizeof(float),
                .count = DVZ_STROKE_DASH_MAX_ENTRIES,
                .authored_unit = DVZ_SCENE_PAYLOAD_UNIT_LOGICAL_PX,
                .runtime_unit = DVZ_SCENE_PAYLOAD_UNIT_PHYSICAL_PX,
            };
    }
    return true;
}



/**
 * Return whether the retained source of a path visual can be lowered to its drawn lane.
 *
 * Only the stroked lane may skip an unusable source. A thin path has no skip route: its rebuild
 * failure leaves an empty index that fails the emission's draw metadata, whatever the cause.
 *
 * @param visual the path visual
 * @param lowering the resolved lowering facts
 * @return whether the current source is usable
 */
bool _scene_path_visual_source_usable(const DvzVisual* visual, const DvzVisualLowering* lowering)
{
    ANN(visual);
    ANN(lowering);
    if (lowering->renderable_kind == DVZ_RENDERABLE_PATH_STROKE &&
        lowering->path_stroke_cache != NULL)
        return _path_stroke_source_usable(visual);
    return true;
}



/**
 * Resolve path visual bind-group role metadata.
 *
 * @param visual the visual descriptor
 * @param controller_mode the visual's panel controller attachment mode
 * @param out the output bind descriptor
 * @return whether a bind descriptor was resolved
 */
bool _scene_path_visual_bind_desc(
    const DvzSceneVisualDesc* visual, DvzControllerMode controller_mode,
    DvzSceneVisualBindDesc* out)
{
    ANN(visual);
    ANN(out);
    dvz_memset(out, sizeof(DvzSceneVisualBindDesc), 0, sizeof(DvzSceneVisualBindDesc));
    out->uses_scene_occlusion_set2 = visual->scene_occluded;
    out->scene_occlusion = visual->scene_occlusion;
    out->controller_mode = controller_mode;

    DvzSceneVisualPassCaps caps = {0};
    if (!_scene_visual_pass_caps_from_desc(visual, DVZ_ALPHA_OPAQUE, controller_mode, &caps))
        return false;
    out->uses_common_set0 = caps.uses_common_set;
    out->uses_fixed_common = caps.fixed_controller;
    out->uses_material_set1 = caps.uses_material_set;
    out->material_buffer_id = visual->material_buffer_id;
    return true;
}
