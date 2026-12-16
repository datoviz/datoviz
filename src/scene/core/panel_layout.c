/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene panel layout                                                                           */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_assertions.h"
#include "_scene.h"
#include "core/scene_notify_internal.h"
#include "core/panel_layout_internal.h"
#include "scene_emit/visual_lowering.h"
#include "_visual_family.h"
#include "_visual_internal.h"
#include "path/envelope.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

static bool _panel_reserve_valid_for_padding(
    const DvzPanel* panel, const DvzPanelReserve* reserve, const DvzPanelReserve* padding);

/**
 * Return whether a panel pixel reservation is finite and leaves non-empty plot space.
 *
 * @param panel the panel
 * @param reserve the pixel reservation descriptor
 * @return whether the reservation is valid
 */
bool _panel_reserve_valid(const DvzPanel* panel, const DvzPanelReserve* reserve)
{
    ANN(panel);
    ANN(reserve);
    return _panel_reserve_valid_for_padding(panel, reserve, &panel->padding);
}



/**
 * Return a positive finite scale, falling back to one.
 *
 * @param scale input scale
 * @return valid scale
 */
float _scene_scale_or_one(float scale)
{
    return isfinite(scale) && scale > 0.0f ? scale : 1.0f;
}



/**
 * Resolve the scalar screen-space style scale for a figure.
 *
 * @param figure parent figure
 * @return device scale multiplied by user scale
 */
float _scene_screen_scale(const DvzFigure* figure)
{
    if (figure == NULL)
        return 1.0f;
    float sx = _scene_scale_or_one(figure->device_scale_x);
    float sy = _scene_scale_or_one(figure->device_scale_y);
    float user = _scene_scale_or_one(figure->user_scale);
    return 0.5f * (sx + sy) * user;
}



/**
 * Return whether one attribute stores screen-space style pixels.
 *
 * @param visual retained visual
 * @param attr_name attribute name
 * @return whether the attribute should be regenerated after screen scale changes
 */
static bool _scene_attr_is_screen_space(const DvzVisual* visual, const char* attr_name)
{
    ANN(visual);
    return attr_name != NULL && _visual_family_attr_is_screen_space(visual->type, attr_name);
}



/**
 * Return whether one visual has CPU-side data for an attribute.
 *
 * @param visual the visual
 * @param attr_name the attribute name
 * @return whether the attribute exists and has data
 */
static bool _panel_visual_has_attr_data(const DvzVisual* visual, const char* attr_name)
{
    ANN(visual);
    ANN(attr_name);
    int attr_idx = _attr_index(visual, attr_name);
    return attr_idx >= 0 && visual->attrs[attr_idx].data != NULL &&
           visual->attrs[attr_idx].item_count > 0;
}



/**
 * Return whether payload field descriptors depend on screen-scale lowering.
 *
 * @param fields field descriptors
 * @param field_count field descriptor count
 * @return whether at least one field is authored in logical pixels and uploaded in physical pixels
 */
static bool _scene_payload_fields_depend_on_screen_scale(
    const DvzScenePayloadFieldDesc* fields, uint32_t field_count)
{
    if (fields == NULL)
        return false;
    for (uint32_t i = 0; i < field_count; i++)
    {
        if (fields[i].authored_unit == DVZ_SCENE_PAYLOAD_UNIT_LOGICAL_PX &&
            fields[i].runtime_unit == DVZ_SCENE_PAYLOAD_UNIT_PHYSICAL_PX)
        {
            return true;
        }
    }
    return false;
}



/**
 * Return whether a visual's material params need reuploading after screen scale changes.
 *
 * @param visual the visual
 * @return whether material params contain screen-scale-lowered fields
 */
static bool _scene_visual_material_depends_on_screen_scale(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    return _scene_visual_lowering_resolve(visual, &lowering) && lowering.needs_material_params &&
           _scene_payload_fields_depend_on_screen_scale(
               lowering.material_param_fields, lowering.material_param_field_count);
}



/**
 * Mark screen-space visual resources dirty after a DPI or user-scale change.
 *
 * @param figure the figure whose visible visuals should be marked
 */
void _scene_figure_mark_screen_space_dirty(DvzFigure* figure)
{
    ANN(figure);
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        DvzPanel* panel = &figure->panels[pi];
        _panel_mark_layout_changed(panel);
        for (uint32_t vi = 0; vi < panel->visual_count; vi++)
        {
            DvzVisual* visual = panel->visuals[vi].visual;
            if (visual == NULL)
                continue;
            for (uint32_t ai = 0; ai < visual->attr_count; ai++)
            {
                DvzVisualAttr* attr = &visual->attrs[ai];
                if (!_scene_attr_is_screen_space(visual, attr->name) || attr->item_count == 0)
                    continue;
                attr->dirty_first_item = 0;
                attr->dirty_item_count = attr->item_count;
            }
            if (_scene_visual_material_depends_on_screen_scale(visual))
                _visual_family_state(visual)->material_params_dirty = true;
            if (visual->type == DVZ_VISUAL_TYPE_SEGMENT)
                _visual_family_state(visual)->segment.gpu.dirty = true;
            if (visual->type == DVZ_VISUAL_TYPE_IMAGE &&
                _panel_visual_has_attr_data(visual, "position_px") &&
                _panel_visual_has_attr_data(visual, "extent_px"))
            {
                _visual_family_state(visual)->image_gpu.dirty = true;
            }
            if (visual->type == DVZ_VISUAL_TYPE_PATH)
            {
                _visual_family_state(visual)->path.gpu.dirty = true;
                // The envelope's physical width and reach follow the screen scale too.
                _path_envelope_source_changed(visual);
            }
        }
    }
}



/**
 * Return whether a panel pixel reservation leaves non-empty plot space with explicit padding.
 *
 * @param panel the panel
 * @param reserve the pixel reservation descriptor
 * @param padding the pixel padding descriptor
 * @return whether the reservation is valid
 */
static bool _panel_reserve_valid_for_padding(
    const DvzPanel* panel, const DvzPanelReserve* reserve, const DvzPanelReserve* padding)
{
    ANN(panel);
    ANN(reserve);
    ANN(padding);
    if (!isfinite(reserve->left_px) || !isfinite(reserve->right_px) ||
        !isfinite(reserve->top_px) || !isfinite(reserve->bottom_px))
        return false;
    if (reserve->left_px < 0.0f || reserve->right_px < 0.0f ||
        reserve->top_px < 0.0f || reserve->bottom_px < 0.0f)
        return false;

    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    if (!_panel_padding_valid(panel, padding))
        return false;
    width -= padding->left_px + padding->right_px;
    height -= padding->top_px + padding->bottom_px;
    return reserve->left_px + reserve->right_px < width &&
           reserve->top_px + reserve->bottom_px < height;
}


/**
 * Return whether two panel reservations are equivalent.
 *
 * @param a first reservation
 * @param b second reservation
 * @return whether all sides match within layout tolerance
 */
static bool _panel_reserve_equal(const DvzPanelReserve* a, const DvzPanelReserve* b)
{
    ANN(a);
    ANN(b);
    return fabsf(a->left_px - b->left_px) <= 1e-4f &&
           fabsf(a->right_px - b->right_px) <= 1e-4f &&
           fabsf(a->top_px - b->top_px) <= 1e-4f &&
           fabsf(a->bottom_px - b->bottom_px) <= 1e-4f;
}


/**
 * Add one reserve contribution into another one.
 *
 * @param reserve destination reservation
 * @param contribution contribution to add
 */
static void _panel_reserve_add(DvzPanelReserve* reserve, const DvzPanelReserve* contribution)
{
    ANN(reserve);
    ANN(contribution);
    reserve->left_px += contribution->left_px;
    reserve->right_px += contribution->right_px;
    reserve->top_px += contribution->top_px;
    reserve->bottom_px += contribution->bottom_px;
}


/**
 * Raise each side of a reservation to at least the matching side of a lower bound.
 *
 * @param reserve reservation to raise in place
 * @param lower per-edge lower bound
 */
void _scene_panel_reserve_max(DvzPanelReserve* reserve, const DvzPanelReserve* lower)
{
    ANN(reserve);
    ANN(lower);
    reserve->left_px = fmaxf(reserve->left_px, lower->left_px);
    reserve->right_px = fmaxf(reserve->right_px, lower->right_px);
    reserve->top_px = fmaxf(reserve->top_px, lower->top_px);
    reserve->bottom_px = fmaxf(reserve->bottom_px, lower->bottom_px);
}



/**
 * Return whether a panel padding is finite and leaves non-empty inner panel space.
 *
 * @param panel the panel
 * @param padding the pixel padding descriptor
 * @return whether the padding is valid
 */
bool _panel_padding_valid(const DvzPanel* panel, const DvzPanelReserve* padding)
{
    ANN(panel);
    ANN(padding);
    if (!isfinite(padding->left_px) || !isfinite(padding->right_px) ||
        !isfinite(padding->top_px) || !isfinite(padding->bottom_px))
        return false;
    if (padding->left_px < 0.0f || padding->right_px < 0.0f ||
        padding->top_px < 0.0f || padding->bottom_px < 0.0f)
        return false;

    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    return padding->left_px + padding->right_px < width &&
           padding->top_px + padding->bottom_px < height;
}



/**
 * Resolve one panel's base and decoration reserve contributions.
 *
 * @param panel the panel
 * @return resolved reservation
 */
static DvzPanelReserve _panel_resolve_reserve(const DvzPanel* panel)
{
    ANN(panel);
    // An aligned grid panel uses the band its grid applied to each edge (minimums included).
    if (panel->align_active)
    {
        // Stored bands are unscaled. Compare the same geometry that the plot will consume.
        DvzPanelReserve applied = _scene_panel_scaled_reserve(panel, &panel->align_reserve);
        if (_panel_reserve_valid(panel, &applied))
            return panel->align_reserve;
    }
    DvzPanelReserve reserve = panel->base_reserve;
    _panel_reserve_add(&reserve, &panel->axis_reserve);
    _panel_reserve_add(&reserve, &panel->colorbar_reserve);
    _panel_reserve_add(&reserve, &panel->legend_reserve);
    _panel_reserve_add(&reserve, &panel->title_reserve);
    _scene_panel_reserve_max(&reserve, &panel->min_reserve);
    if (!_panel_reserve_valid(panel, &reserve))
    {
        if (_panel_reserve_valid(panel, &panel->base_reserve))
            reserve = panel->base_reserve;
        else
            reserve = (DvzPanelReserve){0};
    }
    return reserve;
}


/**
 * Recompute one panel's resolved reservation.
 *
 * @param panel the panel
 */
static bool _panel_update_reserve(DvzPanel* panel)
{
    ANN(panel);
    DvzPanelReserve next = _panel_resolve_reserve(panel);
    if (_panel_reserve_equal(&panel->reserve, &next))
        return false;
    panel->reserve = next;
    _panel_mark_layout_changed(panel);
    _scene_panel_view_dirty(panel);
    return true;
}



/**
 * Mark panel layout-dependent state dirty after a plot rectangle change.
 *
 * @param panel the panel
 */
void _panel_mark_layout_changed(DvzPanel* panel)
{
    ANN(panel);
    DvzAxis* axes[4] = {0};
    const uint32_t axis_count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < axis_count; i++)
    {
        DvzAxis* axis = axes[i];
        axis->tick_cache_valid = false;
        axis->dirty = true;
        axis->version++;
    }
    for (uint32_t i = 0; i < panel->colorbar_count; i++)
    {
        DvzColorbar* colorbar = panel->colorbars[i];
        if (colorbar == NULL)
            continue;
        colorbar->dirty = true;
        colorbar->version = colorbar->version == UINT64_MAX ? 1 : colorbar->version + 1;
    }
    for (uint32_t i = 0; i < panel->legend_count; i++)
    {
        DvzLegend* legend = panel->legends[i];
        if (legend == NULL)
            continue;
        legend->dirty = true;
        legend->version = legend->version == UINT64_MAX ? 1 : legend->version + 1;
    }
    // A 3D camera projects into the plot rectangle, so its aspect follows it.
    _scene_panel_sync_camera_viewport(panel);
    _scene_notify_query_input_changed(panel->figure);
}


/**
 * Set one panel's aggregate axis reserve contribution.
 *
 * @param panel the panel
 * @param reserve axis reserve contribution, or NULL for zero
 */
void _scene_panel_set_axis_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return;
    DvzPanelReserve next = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (!_panel_reserve_valid(panel, &next) && !_panel_reserve_equal(&next, &(DvzPanelReserve){0}))
        next = (DvzPanelReserve){0};
    if (_panel_reserve_equal(&panel->axis_reserve, &next))
        return;
    panel->axis_reserve = next;
    _panel_update_reserve(panel);
}


/**
 * Set one panel's aggregate colorbar reserve contribution.
 *
 * @param panel the panel
 * @param reserve colorbar reserve contribution, or NULL for zero
 */
void _scene_panel_set_colorbar_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return;
    DvzPanelReserve next = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (!_panel_reserve_valid(panel, &next) && !_panel_reserve_equal(&next, &(DvzPanelReserve){0}))
        next = (DvzPanelReserve){0};
    if (_panel_reserve_equal(&panel->colorbar_reserve, &next))
        return;
    panel->colorbar_reserve = next;
    _panel_update_reserve(panel);
}


/**
 * Set a retained panel title's independent reserve contribution.
 *
 * @param panel owning panel
 * @param reserve title reserve, or NULL for zero
 */
void _scene_panel_set_title_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return;
    DvzPanelReserve next = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (!_scene_panel_is_aligned(panel) && !_panel_reserve_valid(panel, &next) &&
        !_panel_reserve_equal(&next, &(DvzPanelReserve){0}))
        next = (DvzPanelReserve){0};
    if (_panel_reserve_equal(&panel->title_reserve, &next))
        return;
    panel->title_reserve = next;
    _panel_update_reserve(panel);
}



/**
 * Set one panel's aggregate legend reserve contribution.
 *
 * @param panel the panel
 * @param reserve legend reserve contribution, or NULL for zero
 */
void _scene_panel_set_legend_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return;
    DvzPanelReserve next = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (!_panel_reserve_valid(panel, &next) && !_panel_reserve_equal(&next, &(DvzPanelReserve){0}))
        next = (DvzPanelReserve){0};
    if (_panel_reserve_equal(&panel->legend_reserve, &next))
        return;
    panel->legend_reserve = next;
    _panel_update_reserve(panel);
}



/**
 * Set a fixed pixel reservation around one panel's plot area.
 *
 * @param panel the panel
 * @param reserve pixel reservation descriptor, or NULL for zero reserve
 * @return whether the reservation was accepted
 */
DvzResult dvz_panel_set_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return DVZ_ERROR;
    DvzPanelReserve next = reserve != NULL ? *reserve : (DvzPanelReserve){0};
    if (!_panel_reserve_valid(panel, &next))
        return DVZ_ERROR;
    if (_panel_reserve_equal(&panel->base_reserve, &next))
        return DVZ_OK;
    panel->base_reserve = next;
    _panel_update_reserve(panel);
    return DVZ_OK;
}


/**
 * Return one panel's fixed pixel reservation.
 *
 * @param panel the panel
 * @param out output pixel reservation
 * @return whether the reservation was written
 */
bool dvz_panel_get_reserve(const DvzPanel* panel, DvzPanelReserve* out)
{
    if (panel == NULL || out == NULL)
        return false;
    *out = panel->reserve;
    return true;
}


/**
 * Apply or clear the aligned-grid reserve of one panel.
 *
 * @param panel the panel
 * @param reserve applied band per edge in unscaled logical pixels, or NULL to return to the
 *     summed per-panel contributions
 */
void _scene_panel_set_align_reserve(DvzPanel* panel, const DvzPanelReserve* reserve)
{
    if (panel == NULL)
        return;
    if (reserve == NULL)
    {
        bool was_active = panel->align_active;
        panel->align_active = false;
        panel->align_reserve = (DvzPanelReserve){0};
        panel->align_budget_valid = false;
        panel->natural_valid = false;
        panel->layout_flags = 0;
        if (was_active)
            _panel_update_reserve(panel);
        return;
    }
    if (panel->align_active && _panel_reserve_equal(&panel->align_reserve, reserve))
        return;
    panel->align_active = true;
    panel->align_reserve = *reserve;
    _panel_update_reserve(panel);
}



/**
 * Set a per-edge lower bound for one panel's resolved reserve.
 *
 * @param panel the panel
 * @param min_reserve per-edge minimum reserve, or NULL for zero
 * @return whether the minimum was accepted
 */
DvzResult dvz_panel_set_min_reserve(DvzPanel* panel, const DvzPanelReserve* min_reserve)
{
    if (panel == NULL)
        return DVZ_ERROR;
    DvzPanelReserve next = min_reserve != NULL ? *min_reserve : (DvzPanelReserve){0};
    if (!_panel_reserve_valid(panel, &next) &&
        !_scene_grid_reserve_fits(panel, panel->title_reserve.top_px, &next))
        return DVZ_ERROR;
    if (_panel_reserve_equal(&panel->min_reserve, &next))
        return DVZ_OK;
    // A lower minimum gives space back. A higher one only adds a floor to held bands.
    const DvzPanelReserve last = panel->min_reserve;
    if (next.left_px < last.left_px || next.right_px < last.right_px ||
        next.top_px < last.top_px || next.bottom_px < last.bottom_px)
        _scene_grid_align_release(panel);
    panel->min_reserve = next;
    if (!_panel_update_reserve(panel))
        _panel_mark_layout_changed(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



/**
 * Reserve room for moving numeric tick labels in an externally navigated aligned grid.
 *
 * Enable before the first interactive frame when the host changes axis domains directly.
 * The measured bands allow signed two-digit labels and either end of the current tick set.
 * Wider labels can still grow the bands. Native panzoom controllers do this automatically.
 * The domains of the next frame become the home view. The bands are held while the domains
 * differ from it.
 *
 * @param panel the panel
 * @param enabled whether the host navigates the panel
 * @return DVZ_OK on success, DVZ_ERROR for a null panel
 */
DvzResult dvz_panel_set_navigation_reserve(DvzPanel* panel, bool enabled)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (panel->navigation_reserve != enabled)
    {
        panel->navigation_reserve = enabled;
        panel->navigation_home_valid = false;
        _panel_mark_layout_changed(panel);
        _scene_notify_request_frame(panel->figure);
    }
    return DVZ_OK;
}



/**
 * Return one panel's per-edge minimum reserve.
 *
 * @param panel the panel
 * @param out output minimum reserve
 * @return whether the minimum was written
 */
bool dvz_panel_get_min_reserve(const DvzPanel* panel, DvzPanelReserve* out)
{
    if (panel == NULL || out == NULL)
        return false;
    *out = panel->min_reserve;
    return true;
}



/**
 * Return the measured guide bands of a panel in an aligned grid.
 *
 * @param panel the panel
 * @param out_band output band per edge, or NULL
 * @param out_overhang output end-label overhang per edge, or NULL
 * @return whether a measurement exists
 */
bool dvz_panel_natural_reserve(
    const DvzPanel* panel, DvzPanelReserve* out_band, DvzPanelReserve* out_overhang)
{
    if (panel == NULL || !panel->natural_valid)
        return false;
    if (out_band != NULL)
        *out_band = panel->natural_band;
    if (out_overhang != NULL)
        *out_overhang = panel->natural_overhang;
    return true;
}



/**
 * Give one panel's plot rectangle a fixed width/height ratio.
 *
 * @param panel the panel
 * @param width_over_height plot width divided by plot height, or 0 to disable
 * @param anchor_x horizontal anchor fraction in [0, 1]
 * @param anchor_y vertical anchor fraction in [0, 1], 0 at the top
 * @return whether the aspect was accepted
 */
DvzResult
dvz_panel_set_plot_aspect(DvzPanel* panel, float width_over_height, float anchor_x, float anchor_y)
{
    if (panel == NULL || !isfinite(width_over_height) || width_over_height < 0.0f ||
        !isfinite(anchor_x) || !isfinite(anchor_y) || anchor_x < 0.0f || anchor_x > 1.0f ||
        anchor_y < 0.0f || anchor_y > 1.0f)
    {
        return DVZ_ERROR;
    }
    if (panel->plot_aspect == width_over_height && panel->plot_anchor[0] == anchor_x &&
        panel->plot_anchor[1] == anchor_y)
        return DVZ_OK;
    panel->plot_aspect = width_over_height;
    panel->plot_anchor[0] = anchor_x;
    panel->plot_anchor[1] = anchor_y;
    (void)_scene_panel_refresh_border(panel);
    _panel_mark_layout_changed(panel);
    _scene_panel_view_dirty(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



/**
 * Return the layout status of one panel after the last resolution.
 *
 * @param panel the panel
 * @return a DvzPanelLayoutFlags bitmask
 */
uint32_t dvz_panel_layout_flags(const DvzPanel* panel)
{
    if (panel == NULL)
        return 0;
    uint32_t flags = panel->align_active ? panel->layout_flags : 0;
    if (_scene_panel_aspect_shrinks(panel))
        flags |= DVZ_PANEL_LAYOUT_ASPECT_SHRUNK;
    return flags;
}



/**
 * Set a fixed pixel padding inside one panel's outer rectangle.
 *
 * @param panel the panel
 * @param padding pixel padding descriptor, or NULL for zero padding
 * @return whether the padding was accepted
 */
DvzResult dvz_panel_set_padding(DvzPanel* panel, const DvzPanelReserve* padding)
{
    if (panel == NULL)
        return DVZ_ERROR;
    DvzPanelReserve next = padding != NULL ? *padding : (DvzPanelReserve){0};
    if (!_panel_padding_valid(panel, &next))
        return DVZ_ERROR;
    DvzPanelReserve reserve = panel->base_reserve;
    _panel_reserve_add(&reserve, &panel->axis_reserve);
    _panel_reserve_add(&reserve, &panel->colorbar_reserve);
    _panel_reserve_add(&reserve, &panel->legend_reserve);
    _panel_reserve_add(&reserve, &panel->title_reserve);
    if (!_panel_reserve_valid_for_padding(panel, &reserve, &next))
        return DVZ_ERROR;
    if (_panel_reserve_equal(&panel->padding, &next))
        return DVZ_OK;

    panel->padding = next;
    bool reserve_changed = _panel_update_reserve(panel);
    if (!reserve_changed)
    {
        _panel_mark_layout_changed(panel);
        _scene_panel_view_dirty(panel);
    }
    return DVZ_OK;
}



/**
 * Return one panel's fixed pixel padding.
 *
 * @param panel the panel
 * @param out output pixel padding
 * @return whether the padding was written
 */
bool dvz_panel_get_padding(const DvzPanel* panel, DvzPanelReserve* out)
{
    if (panel == NULL || out == NULL)
        return false;
    *out = panel->padding;
    return true;
}



/**
 * Return one panel's current inner rectangle in figure pixel coordinates.
 *
 * @param panel the panel
 * @param out output inner rectangle in logical pixels
 * @return whether the rectangle was written
 */
bool dvz_panel_inner_rect_px(const DvzPanel* panel, DvzRect* out)
{
    if (panel == NULL || out == NULL)
        return false;
    _scene_panel_inner_pixel_rect(panel, &out->x, &out->y, &out->width, &out->height);
    return true;
}



/**
 * Return one panel's current plot rectangle in figure pixel coordinates.
 *
 * @param panel the panel
 * @param out output plot rectangle in logical pixels
 * @return whether the rectangle was written
 */
bool dvz_panel_plot_rect_px(const DvzPanel* panel, DvzRect* out)
{
    if (panel == NULL || out == NULL)
        return false;
    _scene_panel_plot_pixel_rect(panel, &out->x, &out->y, &out->width, &out->height);
    return true;
}
