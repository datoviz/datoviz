/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>

#include "_scene.h"
#include "_visual_internal.h"
#include "path/internal.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Create a solid, centered, single-paint rectangle stroke.
 *
 * @param scene owner
 * @param corners four cyclic 2D corners
 * @param color straight RGBA8 stroke
 * @param width_px full width in logical pixels
 * @param corner_count number of corners, exactly four
 * @return the new visual or NULL on invalid input or allocation failure
 */
DvzVisual* dvz_path_rectangle(
    DvzScene* scene, const vec2* corners, DvzColor color, float width_px, uint32_t corner_count)
{
    if (!scene || !corners || corner_count != 4 || !isfinite(width_px) || width_px <= 0 ||
        width_px > 4096)
        return NULL;

    // Alternating nonzero horizontal and vertical steps close exactly once.
    bool horizontal = corners[0][1] == corners[1][1];
    vec3 positions[5] = {0};
    DvzColor colors[5] = {0};
    float widths[5] = {0};
    for (uint32_t i = 0; i < 5; i++)
    {
        const float* p = corners[i % 4];
        const float* q = corners[(i + 1) % 4];
        if (!isfinite(p[0]) || !isfinite(p[1]) || (p[1] == q[1]) != horizontal ||
            (p[0] == q[0]) == horizontal)
            return NULL;
        positions[i][0] = p[0];
        positions[i][1] = p[1];
        colors[i] = color;
        widths[i] = width_px;
        horizontal = !horizontal;
    }

    if (!_scene_visual_mutation_allowed(scene, "create rectangle stroke"))
        return NULL;
    DvzVisual* path = dvz_path(scene, 0);
    if (!path)
        return NULL;
    if (dvz_visual_set_data(path, "position", positions, 5) != DVZ_OK ||
        dvz_visual_set_data(path, "color", colors, 5) != DVZ_OK ||
        dvz_visual_set_data(path, "stroke_width_px", widths, 5) != DVZ_OK ||
        dvz_path_set_join(path, DVZ_PATH_JOIN_MITER, 4) != DVZ_OK ||
        dvz_visual_set_depth_test(path, false) != DVZ_OK ||
        dvz_visual_set_alpha_mode(path, DVZ_ALPHA_BLENDED) != DVZ_OK)
    {
        // This last scene slot was never attached or returned to the caller.
        _scene_visual_reset(path, true);
        scene->visual_count--;
        return NULL;
    }
    _visual_family_state(path)->path.rectangle_paint = true;
    return path;
}



/**
 * Check whether this path owns a fixed rectangle stroke profile.
 *
 * @param visual retained path
 * @return true for a completed rectangle paint
 */
bool _path_is_rectangle(const DvzVisual* visual)
{
    return _visual_family_state(visual)->path.rectangle_paint;
}



/**
 * Prevent a rectangle paint from silently becoming a different kind of path.
 *
 * @param visual retained path
 * @return reason for rejection, or NULL if the visual can render
 */
const char* _path_rectangle_error(const DvzVisual* visual)
{
    const DvzPathState* path = &_visual_family_state(visual)->path;
    if (!path->rectangle_paint)
        return NULL;
    if (path->line.mode != DVZ_PATH_LINE_STROKED || path->join != DVZ_PATH_JOIN_MITER ||
        path->miter_limit < 1.414214f || path->dash.count || path->subpath_count ||
        path->gap_start_px || path->gap_end_px || visual->attr_count != 3 ||
        visual->alpha_mode != DVZ_ALPHA_BLENDED || visual->depth_test_enabled ||
        visual->blend_mode != DVZ_BLEND_SOURCE_OVER || visual->has_local_transform ||
        visual->transform_desc.kind != DVZ_VISUAL_TRANSFORM_NONE ||
        visual->shader_desc.kind != DVZ_VISUAL_SHADER_NONE || visual->scene_occluded ||
        visual->scene_occluder || _visual_family_state(visual)->volume_occluded)
        return "rectangle paint requires a solid 2D miter stroke";
    for (uint32_t i = 0; i < visual->attr_count; i++)
    {
        const DvzVisualAttr* attr = &visual->attrs[i];
        if (!attr->data || attr->buffer || attr->version != 1 || attr->item_count != 5 ||
            attr->source != DVZ_VISUAL_ATTR_SOURCE_PER_ITEM)
            return "replace the complete rectangle paint to change its geometry or style";
    }
    return NULL;
}
