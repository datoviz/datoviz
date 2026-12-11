/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D extra axes: twin domains and secondary guides (ARCH-AXES-2)                         */
/*************************************************************************************************/

/*
 * A panel has its two primary axes (panel->axes, domain 0 of X and Y) and at most one extra axis
 * per dimension (panel->extra_axes, panel-owned). A TWIN extra axis is domain 1 of its dimension:
 * attachments bind to it and it has its own endpoints and scale (panel->twin_scales). A SECONDARY
 * extra axis has no data; its ticks come from a parent domain through a converter. Each domain is
 * fitted to the same VIEW box (_scene_panel_view2d_resolve_at), so the shared panzoom moves every
 * domain by the same pixels.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Internal functions                                                                           */
/*************************************************************************************************/

/**
 * Return the twin axis of one panel dimension, or NULL.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the twin axis
 */
DvzAxis* _scene_panel_twin_axis(const DvzPanel* panel, DvzDim dim)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return NULL;
    DvzAxis* axis = panel->extra_axes[(uint32_t)dim];
    return axis != NULL && axis->role == DVZ_AXIS_ROLE_TWIN ? axis : NULL;
}



/**
 * Return whether a domain index exists on one panel dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param index domain index
 * @return true for 0, and for 1 while the dimension has a twin axis
 */
bool _scene_panel_domain_exists(const DvzPanel* panel, DvzDim dim, uint32_t index)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return false;
    if (index == 0)
        return true;
    return index == 1 && _scene_panel_twin_axis(panel, dim) != NULL;
}



/**
 * Free the extra axes of one panel.
 *
 * @param panel the panel
 */
void _scene_panel_extra_axes_release(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    for (uint32_t d = 0; d < 2; d++)
    {
        if (panel->extra_axes[d] != NULL)
            dvz_free(panel->extra_axes[d]);
        panel->extra_axes[d] = NULL;
        panel->twin_scales[d] = (DvzAxisScaleDesc){0};
    }
}



/**
 * List the initialized 2D axes of one panel: primary X, primary Y, then extra X and extra Y.
 *
 * @param panel the panel
 * @param out output axes, capacity 4
 * @return the axis count
 */
uint32_t _scene_panel_axis_list(DvzPanel* panel, DvzAxis** out)
{
    ANN(out);
    uint32_t count = 0;
    if (panel == NULL)
        return 0;
    for (uint32_t d = 0; d < 2; d++)
        if (panel->axes[d].panel == panel)
            out[count++] = &panel->axes[d];
    for (uint32_t d = 0; d < 2; d++)
        if (panel->extra_axes[d] != NULL && panel->extra_axes[d]->panel == panel)
            out[count++] = panel->extra_axes[d];
    return count;
}



/**
 * Return the resolved side of one axis: DEFAULT is the bottom (X) or left (Y).
 *
 * @param axis the axis
 * @return the side
 */
DvzAxisSide _axis_resolved_side(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->side != DVZ_AXIS_SIDE_DEFAULT)
        return axis->side;
    return axis->dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT;
}



/**
 * Return whether a side belongs to a dimension (BOTTOM/TOP for X, LEFT/RIGHT for Y).
 *
 * @param dim the dimension
 * @param side the side
 * @return whether the side can carry a guide of that dimension
 */
bool _axis_side_valid(DvzDim dim, DvzAxisSide side)
{
    if (dim == DVZ_DIM_X)
        return side == DVZ_AXIS_SIDE_BOTTOM || side == DVZ_AXIS_SIDE_TOP;
    if (dim == DVZ_DIM_Y)
        return side == DVZ_AXIS_SIDE_LEFT || side == DVZ_AXIS_SIDE_RIGHT;
    return false;
}



/**
 * Return the other side of a dimension.
 *
 * @param side a side
 * @return the opposite side
 */
static DvzAxisSide _axis_side_opposite(DvzAxisSide side)
{
    switch (side)
    {
    case DVZ_AXIS_SIDE_BOTTOM:
        return DVZ_AXIS_SIDE_TOP;
    case DVZ_AXIS_SIDE_TOP:
        return DVZ_AXIS_SIDE_BOTTOM;
    case DVZ_AXIS_SIDE_LEFT:
        return DVZ_AXIS_SIDE_RIGHT;
    case DVZ_AXIS_SIDE_RIGHT:
        return DVZ_AXIS_SIDE_LEFT;
    default:
        return DVZ_AXIS_SIDE_DEFAULT;
    }
}



/**
 * Return whether a panel has a 3D view, a DATA box or 3D axes (projected for ARCH-AXES-2 v1).
 *
 * @param panel the panel
 * @return whether extra 2D axes are refused
 */
static bool _axis_panel_projected(const DvzPanel* panel)
{
    ANN(panel);
    return panel->camera != NULL || panel->axes3d != NULL || panel->has_data_box3d ||
           panel->arcball != NULL || panel->turntable != NULL || panel->fly != NULL ||
           panel->active_view_kind == DVZ_PANEL_VIEW_KIND_3D;
}



/**
 * Return the resolved side of the primary axis of one dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the side
 */
static DvzAxisSide _axis_primary_side(const DvzPanel* panel, DvzDim dim)
{
    const DvzAxis* primary = &panel->axes[(uint32_t)dim];
    if (primary->side != DVZ_AXIS_SIDE_DEFAULT)
        return primary->side;
    return dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT;
}



/**
 * Validate the SECONDARY part of an extra-axis descriptor.
 *
 * @param panel the panel
 * @param desc the descriptor
 * @return whether a secondary axis can be created
 */
static bool _axis_secondary_desc_valid(const DvzPanel* panel, const DvzAxisDesc* desc)
{
    ANN(panel);
    ANN(desc);
    log_error("axis.secondary_unavailable: secondary axes are not available yet");
    return false;
}



/**
 * Create the guide visuals of a new extra axis.
 *
 * @param axis the extra axis
 * @return whether the guides exist
 */
static bool _axis_extra_create_guides(DvzAxis* axis)
{
    ANN(axis);
    ANN(axis->panel);
    // Same guide visuals as a primary axis (dvz_panel_axis()). Twin grids are off by default,
    // as in Matplotlib; the caller can turn them on with dvz_axis_set_grid().
    axis->style.show_grid = false;
    axis->visual = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_MARKS);
    if (axis->visual != NULL)
        axis->grid_visual = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_GRID);
    if (axis->visual == NULL || axis->grid_visual == NULL || !_axis_ensure_mark_visuals(axis))
    {
        // Visuals created so far are scene-owned; they stay attached and hidden.
        _axis_hide_guides(axis);
        return false;
    }
    axis->enabled = true;
    return true;
}



/**
 * Return whether an axis draws on the far side of its dimension (top for X, right for Y).
 *
 * @param axis the axis
 * @return whether the guide mirrors the default bottom/left placement
 */
bool _axis_far_side(const DvzAxis* axis)
{
    ANN(axis);
    DvzAxisSide side = _axis_resolved_side(axis);
    return side == DVZ_AXIS_SIDE_TOP || side == DVZ_AXIS_SIDE_RIGHT;
}



/**
 * Return the initialized, enabled axis of a panel drawn on one side, if any.
 *
 * @param panel the panel
 * @param side a resolved side
 * @return the axis, or NULL
 */
const DvzAxis* _scene_panel_axis_on_side(const DvzPanel* panel, DvzAxisSide side)
{
    if (panel == NULL)
        return NULL;
    const DvzAxis* axes[4] = {&panel->axes[DVZ_DIM_X], &panel->axes[DVZ_DIM_Y],
                              panel->extra_axes[DVZ_DIM_X], panel->extra_axes[DVZ_DIM_Y]};
    for (uint32_t i = 0; i < 4; i++)
        if (axes[i] != NULL && axes[i]->panel == panel && axes[i]->enabled &&
            _axis_resolved_side(axes[i]) == side)
            return axes[i];
    return NULL;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzAxisConvertDesc dvz_axis_convert_desc(void)
{
    return (DvzAxisConvertDesc){DVZ_STRUCT_INIT_FIELDS(DvzAxisConvertDesc), .step_count = 0};
}



DvzAxisDesc dvz_axis_desc(void)
{
    return (DvzAxisDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisDesc),
        .dim = DVZ_DIM_X,
        .role = DVZ_AXIS_ROLE_TWIN,
        .side = DVZ_AXIS_SIDE_DEFAULT,
        .parent_domain = 0,
        .convert = dvz_axis_convert_desc(),
    };
}



DvzAxis* dvz_panel_add_axis(DvzPanel* panel, const DvzAxisDesc* desc)
{
    if (panel == NULL || desc == NULL || panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("dvz_panel_add_axis: invalid panel or descriptor");
        return NULL;
    }
    if (desc->struct_size != DVZ_STRUCT_SIZE(DvzAxisDesc) || desc->flags != 0)
    {
        log_error("dvz_panel_add_axis: descriptor size or flags not supported");
        return NULL;
    }
    if (desc->dim != DVZ_DIM_X && desc->dim != DVZ_DIM_Y)
    {
        log_error("dvz_panel_add_axis: only X and Y axes can be added");
        return NULL;
    }
    if (desc->role != DVZ_AXIS_ROLE_TWIN && desc->role != DVZ_AXIS_ROLE_SECONDARY)
    {
        log_error("dvz_panel_add_axis: unknown axis role %d", (int)desc->role);
        return NULL;
    }
    if (_axis_panel_projected(panel))
    {
        log_error("axis.projected_unsupported: extra 2D axes are refused on a 3D or projected panel");
        return NULL;
    }
    const DvzDim dim = desc->dim;
    const char* dname = dim == DVZ_DIM_X ? "X" : "Y";
    const DvzAxisSide primary_side = _axis_primary_side(panel, dim);
    DvzAxisSide side = desc->side;
    if (side == DVZ_AXIS_SIDE_DEFAULT)
        side = _axis_side_opposite(primary_side);
    if (!_axis_side_valid(dim, side))
    {
        log_error("axis.side_invalid: side %d cannot carry an %s axis", (int)desc->side, dname);
        return NULL;
    }
    if (panel->extra_axes[(uint32_t)dim] != NULL)
    {
        log_error(
            "axis.%s: the panel already has an extra %s axis (one per dimension in v1)",
            desc->role == DVZ_AXIS_ROLE_TWIN &&
                    panel->extra_axes[(uint32_t)dim]->role == DVZ_AXIS_ROLE_TWIN
                ? "twin_limit"
                : "side_duplicate",
            dname);
        return NULL;
    }
    if (side == primary_side)
    {
        log_error("axis.side_duplicate: the primary %s axis already uses that side", dname);
        return NULL;
    }
    if (desc->role == DVZ_AXIS_ROLE_TWIN)
    {
        if (panel->view2d_enabled && panel->view2d.aspect == DVZ_PANEL_VIEW2D_ASPECT_EQUAL)
        {
            log_error("axis.twin_aspect: a twin %s domain is refused under equal aspect", dname);
            return NULL;
        }
    }
    else
    {
        if (!_axis_secondary_desc_valid(panel, desc))
            return NULL;
    }

    DvzAxis* axis = (DvzAxis*)dvz_calloc(1, sizeof(DvzAxis));
    if (axis == NULL)
        return NULL;
    _axis_init(axis, panel, dim);
    axis->role = desc->role;
    axis->domain_index = desc->role == DVZ_AXIS_ROLE_TWIN ? 1u : UINT32_MAX;
    axis->side = side;
    axis->parent_domain = desc->role == DVZ_AXIS_ROLE_SECONDARY ? desc->parent_domain : 0;
    if (desc->role == DVZ_AXIS_ROLE_SECONDARY)
        axis->convert = desc->convert;
    panel->extra_axes[(uint32_t)dim] = axis;
    if (desc->role == DVZ_AXIS_ROLE_TWIN)
        panel->twin_scales[(uint32_t)dim] = dvz_axis_scale_desc();
    if (!_axis_extra_create_guides(axis))
    {
        log_error("dvz_panel_add_axis: guide allocation failed");
        panel->extra_axes[(uint32_t)dim] = NULL;
        panel->twin_scales[(uint32_t)dim] = (DvzAxisScaleDesc){0};
        dvz_free(axis);
        return NULL;
    }
    _scene_panel_view_dirty(panel);
    _scene_notify_query_input_changed(panel->figure);
    _axis_mark_dirty(axis);
    return axis;
}



DvzResult dvz_axis_set_side(DvzAxis* axis, DvzAxisSide side)
{
    if (axis == NULL || axis->panel == NULL)
    {
        log_error("dvz_axis_set_side: invalid axis");
        return DVZ_ERROR;
    }
    DvzPanel* panel = axis->panel;
    const bool primary = axis == &panel->axes[(uint32_t)axis->dim];
    const char* dname = axis->dim == DVZ_DIM_X ? "X" : "Y";
    if (_axis_panel_projected(panel))
    {
        log_error("axis.projected_unsupported: 2D axis sides are refused on a 3D or projected panel");
        return DVZ_ERROR;
    }
    DvzAxisSide resolved = side;
    if (side == DVZ_AXIS_SIDE_DEFAULT)
        resolved = primary ? (axis->dim == DVZ_DIM_X ? DVZ_AXIS_SIDE_BOTTOM : DVZ_AXIS_SIDE_LEFT)
                           : _axis_side_opposite(_axis_primary_side(panel, axis->dim));
    if (!_axis_side_valid(axis->dim, resolved))
    {
        log_error("axis.side_invalid: side %d cannot carry an %s axis", (int)side, dname);
        return DVZ_ERROR;
    }
    // One axis per side: the other axis of this dimension keeps its side.
    const DvzAxis* other = primary ? panel->extra_axes[(uint32_t)axis->dim] : NULL;
    DvzAxisSide other_side = other != NULL ? _axis_resolved_side(other)
                                           : (primary ? DVZ_AXIS_SIDE_DEFAULT
                                                      : _axis_primary_side(panel, axis->dim));
    if (other_side == resolved)
    {
        log_error("axis.side_duplicate: another %s axis of the panel already uses that side", dname);
        return DVZ_ERROR;
    }
    DvzAxisSide stored = primary ? side : resolved;
    if (axis->side == stored)
        return DVZ_OK;
    axis->side = stored;
    // Spine corners and reserves of every guide of the panel depend on the sides.
    DvzAxis* axes[4] = {0};
    uint32_t count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < count; i++)
        _axis_mark_dirty(axes[i]);
    return DVZ_OK;
}



uint32_t dvz_axis_domain_index(const DvzAxis* axis)
{
    if (axis == NULL || axis->role == DVZ_AXIS_ROLE_SECONDARY)
        return UINT32_MAX;
    return axis->role == DVZ_AXIS_ROLE_TWIN ? axis->domain_index : 0u;
}



DvzResult
dvz_panel_set_domain_at(DvzPanel* panel, DvzDim dim, uint32_t index, double min, double max)
{
    if (index == 0)
        return dvz_panel_set_domain(panel, dim, min, max);
    DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
    if (index != 1 || twin == NULL)
    {
        log_error("attach.domain_unavailable: domain %u does not exist on this panel", index);
        return DVZ_ERROR;
    }
    if (!isfinite(min) || !isfinite(max) || fabs(max - min) <= AXIS_EPS)
        return DVZ_ERROR;
    const DvzAxisScaleDesc* scale = _panel_axis_scale_at(panel, dim, 1);
    if (scale != NULL && scale->kind == DVZ_AXIS_SCALE_LOG && !(min > 0.0 && max > 0.0))
    {
        log_error("a log axis domain needs positive endpoints");
        return DVZ_ERROR;
    }
    twin->domain = (DvzDataDomain){.min = min, .max = max};
    twin->domain_set = true;
    twin->tick_lstep = 0.0;
    twin->tick_cache_valid = false;
    twin->dirty = true;
    twin->version++;
    _scene_panel_view_dirty(panel);
    return DVZ_OK;
}



bool dvz_panel_visible_domain_at(
    DvzPanel* panel, DvzDim dim, uint32_t index, double* out_min, double* out_max)
{
    if (index == 0)
        return dvz_panel_visible_domain(panel, dim, out_min, out_max);
    DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
    if (index != 1 || twin == NULL || out_min == NULL || out_max == NULL)
        return false;
    return _axis_visible_domain(twin, out_min, out_max);
}



bool dvz_panel_visual_domains(const DvzPanel* panel, const DvzVisual* visual, uint32_t out[2])
{
    if (panel == NULL || visual == NULL || out == NULL)
        return false;
    const DvzPanelAttach* attach = _panel_visual_attach(panel, visual);
    if (attach == NULL)
        return false;
    out[0] = attach->domain_x;
    out[1] = attach->domain_y;
    return true;
}
