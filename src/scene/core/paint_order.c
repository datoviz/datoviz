/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene panel paint order                                                                      */
/*************************************************************************************************/

/* A SOURCE panel routes its data attachments into the existing ordered paint pass, so opaque
 * and blended visuals composite in one (z_layer, insertion) source-over order without depth.
 * The policy is resolved per attachment: visuals are never mutated, and one visual attached to
 * PHASED and SOURCE panels follows each panel's policy there.
 *
 * An axis grid placement (dvz_axis_set_grid_paint()) moves that axis's grid slots into the same
 * pass: at equal z_layer they draw after every other participant, primary X, primary Y, then
 * extra axes in add order, each major grid before its minor grid. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "core/generated_visual_policy.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether a panel's SOURCE paint order admits one attachment.
 *
 * Plain attachments, generated data defaults and annotation guides carry an authored z_layer and
 * join the ordered pass. Panel background and plot face keep drawing below it, and so does the
 * grid unless its axis has an effective ORDERED grid placement (grid_ordered); axis marks and
 * text, borders, colorbars, legends, scalebars, overlay cards and bounds keep drawing above it.
 *
 * @param panel the panel owning the attachment
 * @param attach the attachment
 * @return whether the attachment draws in the panel's ordered paint pass
 */
bool _scene_panel_attach_joins_source_order(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (panel == NULL || attach == NULL || panel->paint_order != DVZ_PANEL_PAINT_ORDER_SOURCE)
        return false;
    if (!attach->has_generated_role)
        return true;
    switch (attach->generated_role)
    {
    case DVZ_GENERATED_VISUAL_DATA_DEFAULT:
    case DVZ_GENERATED_VISUAL_GUIDE_LINE:
    case DVZ_GENERATED_VISUAL_GUIDE_FILL:
    case DVZ_GENERATED_VISUAL_GUIDE_OUTLINE:
        return true;
    case DVZ_GENERATED_VISUAL_AXIS_GRID:
        return attach->grid_ordered && panel->axes3d == NULL;
    default:
        return false;
    }
}



/**
 * Assign the generated role of an attachment and resolve its SOURCE participation again.
 *
 * Every role assignment after attachment must go through this helper: participation depends on
 * the role, so caching it from the role-less slot would leave overlay text in the paint pass.
 *
 * @param panel the panel owning the attachment
 * @param attach the attachment
 * @param has_role whether the attachment carries a generated role
 * @param role the generated role, ignored when has_role is false
 * @return whether the role or the participation changed
 */
bool _scene_panel_attach_set_role(
    DvzPanel* panel, DvzPanelAttach* attach, bool has_role, DvzGeneratedVisualRole role)
{
    ANN(attach);
    if (has_role && attach->fraction_axis != DVZ_PLOT_FRACTION_AXIS_NONE)
        return false;
    bool changed = attach->has_generated_role != has_role ||
                   (has_role && attach->generated_role != role);
    attach->has_generated_role = has_role;
    attach->generated_role = has_role ? role : DVZ_GENERATED_VISUAL_DATA_DEFAULT;
    const bool paint = _scene_panel_attach_joins_source_order(panel, attach);
    changed = changed || attach->source_paint != paint;
    attach->source_paint = paint;
    return changed;
}



/**
 * Remove one attachment slot and keep the remaining draw order total and stable.
 *
 * Later slots shift down and take dense insertion indexes. Composite children order by their
 * parent's first insertion index, so parent indexes after the removed slot shift with them;
 * otherwise a later attachment could tie with, or sort below, an earlier composite.
 *
 * @param panel the panel
 * @param index the slot to remove
 */
void _scene_panel_remove_attach(DvzPanel* panel, uint32_t index)
{
    ANN(panel);
    if (index >= panel->visual_count)
        return;
    for (uint32_t j = index + 1; j < panel->visual_count; j++)
        panel->visuals[j - 1] = panel->visuals[j];
    panel->visual_count--;
    dvz_memset(
        &panel->visuals[panel->visual_count], sizeof(DvzPanelAttach), 0, sizeof(DvzPanelAttach));
    for (uint32_t j = 0; j < panel->visual_count; j++)
    {
        DvzPanelAttach* attach = &panel->visuals[j];
        attach->insertion_index = j;
        if (attach->has_parent_order && attach->parent_insertion_index > index)
            attach->parent_insertion_index--;
    }
}



/**
 * Return the position of one axis among its panel's axes for grid ordering.
 *
 * @param axis the axis
 * @return 0 for the primary X axis, 1 for the primary Y axis, 1 + add order for extra axes
 */
static uint32_t _scene_axis_grid_order(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->add_order > 0)
        return 1u + axis->add_order;
    return axis->dim == DVZ_DIM_Y ? 1u : 0u;
}



/**
 * Return whether the panel of one axis honours its ORDERED grid placement.
 *
 * @param axis the axis
 * @return whether the placement is ORDERED, the panel uses SOURCE order and has no 3D axes
 */
bool _scene_axis_grid_paint_effective(const DvzAxis* axis)
{
    if (axis == NULL || axis->panel == NULL)
        return false;
    const DvzPanel* panel = axis->panel;
    return axis->grid_paint.mode == DVZ_GRID_PAINT_ORDERED &&
           panel->paint_order == DVZ_PANEL_PAINT_ORDER_SOURCE && panel->axes3d == NULL;
}



/**
 * Find the axis whose major or minor grid is one visual.
 *
 * @param panel the panel
 * @param visual the attached visual
 * @param[out] out_minor whether the visual is the axis's minor grid
 * @return the owning axis, or NULL
 */
static DvzAxis* _scene_panel_grid_owner(DvzPanel* panel, const DvzVisual* visual, bool* out_minor)
{
    ANN(panel);
    ANN(out_minor);
    DvzAxis* axes[4] = {0};
    const uint32_t count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < count; i++)
    {
        if (axes[i]->grid_visual != NULL && axes[i]->grid_visual == visual)
        {
            *out_minor = false;
            return axes[i];
        }
        if (axes[i]->minor_grid_visual != NULL && axes[i]->minor_grid_visual == visual)
        {
            *out_minor = true;
            return axes[i];
        }
    }
    return NULL;
}



/**
 * Write the z_layer, ordering rank and SOURCE participation of one axis grid slot.
 *
 * Every write of a grid slot's z_layer goes through this helper, so re-attaching a grid with its
 * policy z_layer (style changes, minor grid creation) keeps an effective ORDERED placement.
 *
 * @param panel the panel owning the slot
 * @param slot an attachment with the AXIS_GRID generated role
 * @param policy_z the z_layer the slot has without an effective placement
 * @return whether the slot changed
 */
bool _scene_panel_grid_slot_place(DvzPanel* panel, DvzPanelAttach* slot, int32_t policy_z)
{
    ANN(panel);
    ANN(slot);
    const DvzPanelAttach before = *slot;
    bool minor = false;
    const DvzAxis* axis = _scene_panel_grid_owner(panel, slot->visual, &minor);
    const bool ordered = axis != NULL && _scene_axis_grid_paint_effective(axis);
    slot->grid_ordered = ordered;
    slot->grid_rank = axis != NULL ? 2u * _scene_axis_grid_order(axis) + (minor ? 1u : 0u) : 0u;
    slot->z_layer = ordered ? axis->grid_paint.z_layer : policy_z;
    slot->source_paint = _scene_panel_attach_joins_source_order(panel, slot);
    return before.grid_ordered != slot->grid_ordered || before.grid_rank != slot->grid_rank ||
           before.z_layer != slot->z_layer || before.source_paint != slot->source_paint;
}



/**
 * Return the z_layer an axis grid slot has without an effective placement.
 *
 * @return the AXIS_GRID generated visual policy z_layer
 */
static int32_t _scene_grid_policy_z(void)
{
    return _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID).z_layer;
}



/**
 * Apply the grid placement of one axis to its grid and minor grid slots.
 *
 * @param axis the axis
 * @return whether a slot changed
 */
bool _scene_axis_grid_paint_sync(DvzAxis* axis)
{
    if (axis == NULL || axis->panel == NULL)
        return false;
    DvzPanel* panel = axis->panel;
    bool changed = false;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPanelAttach* slot = &panel->visuals[i];
        if (!slot->has_generated_role || slot->generated_role != DVZ_GENERATED_VISUAL_AXIS_GRID)
            continue;
        if (slot->visual == NULL ||
            (slot->visual != axis->grid_visual && slot->visual != axis->minor_grid_visual))
            continue;
        changed = _scene_panel_grid_slot_place(panel, slot, _scene_grid_policy_z()) || changed;
    }
    if (changed)
        _scene_notify_request_frame(panel->figure);
    return changed;
}



/**
 * Resolve the SOURCE paint participation of every attachment of a panel.
 *
 * Axis grid slots are placed again first, since their placement depends on the panel order.
 *
 * @param panel the panel
 */
void _scene_panel_refresh_paint_order(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPanelAttach* slot = &panel->visuals[i];
        if (slot->has_generated_role && slot->generated_role == DVZ_GENERATED_VISUAL_AXIS_GRID)
            (void)_scene_panel_grid_slot_place(panel, slot, _scene_grid_policy_z());
        slot->source_paint = _scene_panel_attach_joins_source_order(panel, slot);
    }
}



/**
 * Log once per axis when a stored ORDERED grid placement is not effective.
 *
 * Called while the frame is built.
 *
 * @param panel the panel
 */
void _scene_panel_check_grid_paint(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzAxis* axes[4] = {0};
    const uint32_t count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < count; i++)
    {
        DvzAxis* axis = axes[i];
        if (axis->grid_paint.mode != DVZ_GRID_PAINT_ORDERED || axis->grid_paint_warned ||
            _scene_axis_grid_paint_effective(axis))
            continue;
        axis->grid_paint_warned = true;
        log_warn(
            "axis grid placement: the ORDERED placement of a %s axis is stored but not effective; "
            "it needs a panel with DVZ_PANEL_PAINT_ORDER_SOURCE and no 3D axes, so the grid draws "
            "below the data",
            axis->dim == DVZ_DIM_X ? "X" : "Y");
    }
}



/**
 * Return the default grid placement: below every data visual.
 *
 * @return the default descriptor
 */
DvzGridPaintDesc dvz_grid_paint_desc(void)
{
    return (DvzGridPaintDesc){
        .struct_size = DVZ_STRUCT_SIZE(DvzGridPaintDesc),
        .mode = DVZ_GRID_PAINT_BELOW_DATA,
        .z_layer = 0,
        .flags = 0,
    };
}



/**
 * Place the major and minor grid lines of one axis in its panel's paint order.
 *
 * @param axis the axis
 * @param desc the placement, or NULL to restore the default
 * @return DVZ_OK on success, DVZ_ERROR on invalid input (the previous placement is kept)
 */
DvzResult dvz_axis_set_grid_paint(DvzAxis* axis, const DvzGridPaintDesc* desc)
{
    if (axis == NULL || axis->panel == NULL)
    {
        log_error("dvz_axis_set_grid_paint: invalid axis");
        return DVZ_ERROR;
    }
    DvzGridPaintDesc next = dvz_grid_paint_desc();
    if (desc != NULL)
    {
        if (desc->struct_size < DVZ_STRUCT_SIZE(DvzGridPaintDesc))
        {
            log_error("dvz_axis_set_grid_paint: struct_size %u is too small", desc->struct_size);
            return DVZ_ERROR;
        }
        if (desc->mode != DVZ_GRID_PAINT_BELOW_DATA && desc->mode != DVZ_GRID_PAINT_ORDERED)
        {
            log_error("dvz_axis_set_grid_paint: unknown mode %d", (int)desc->mode);
            return DVZ_ERROR;
        }
        if (desc->flags != 0)
        {
            log_error("dvz_axis_set_grid_paint: flags must be 0");
            return DVZ_ERROR;
        }
        next.mode = desc->mode;
        next.z_layer = desc->z_layer;
    }
    axis->grid_paint = next;
    axis->grid_paint_warned = false;
    DvzPanel* panel = axis->panel;
    _scene_panel_refresh_paint_order(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



/**
 * Return the requested grid placement of one axis and whether the panel honours it.
 *
 * @param axis the axis
 * @param[out] out the requested descriptor and the effective flag
 * @return whether out was written
 */
bool dvz_axis_grid_paint_state(const DvzAxis* axis, DvzGridPaintState* out)
{
    if (axis == NULL || out == NULL || axis->panel == NULL)
        return false;
    out->requested = axis->grid_paint;
    out->effective = _scene_axis_grid_paint_effective(axis);
    return true;
}



/**
 * Select how a panel orders the visuals it draws.
 *
 * @param panel the panel
 * @param order the panel paint order
 * @return DVZ_OK on success, DVZ_ERROR on an invalid order
 */
DvzResult dvz_panel_set_paint_order(DvzPanel* panel, DvzPanelPaintOrder order)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (order != DVZ_PANEL_PAINT_ORDER_PHASED && order != DVZ_PANEL_PAINT_ORDER_SOURCE)
    {
        log_error("dvz_panel_set_paint_order: unknown paint order %d", (int)order);
        return DVZ_ERROR;
    }
    if (panel->paint_order == order)
        return DVZ_OK;
    if (order == DVZ_PANEL_PAINT_ORDER_SOURCE && panel->axes3d != NULL)
    {
        log_error("dvz_panel_set_paint_order: SOURCE order is 2D only; this panel has 3D axes");
        return DVZ_ERROR;
    }
    panel->paint_order = order;
    _scene_panel_refresh_paint_order(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



/**
 * Return how a panel orders the visuals it draws.
 *
 * @param panel the panel
 * @return the panel paint order, PHASED when panel is NULL
 */
DvzPanelPaintOrder dvz_panel_paint_order(const DvzPanel* panel)
{
    return panel != NULL ? panel->paint_order : DVZ_PANEL_PAINT_ORDER_PHASED;
}
