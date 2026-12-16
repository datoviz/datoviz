/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D axis layout reserve                                                                 */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include "_assertions.h"
#include "axis_internal.h"
#include "polar_axes_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define AXIS_EDGE_RESERVE_PX 18.0f



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Resolve one axis style size with a default fallback.
 *
 * @param value configured size
 * @param fallback fallback size
 * @return resolved size in logical pixels
 */
static float _axis_style_size(float value, float fallback)
{
    return value > 0.0f && isfinite(value) ? value : fallback;
}



/**
 * Return whether one axis emits tick-label or axis-label text.
 *
 * @param axis the axis
 * @return whether tick labels are shown or an axis label is set
 */
static bool _axis_has_text(const DvzAxis* axis)
{
    ANN(axis);
    return axis->style.show_tick_labels || axis->label[0] != '\0';
}



/**
 * Return whether one X axis has measured rotated tick-label extents.
 *
 * @param axis the axis
 * @return whether the rotated extents from the last text layout apply
 */
static bool _axis_rotated_extent(const DvzAxis* axis)
{
    ANN(axis);
    return axis->dim == DVZ_DIM_X && axis->style.show_tick_labels &&
           axis->style.tick_label_angle != 0.0f && axis->rotated_extent_valid;
}



/**
 * Return one axis reserve contribution in logical pixels.
 *
 * @param axis the axis
 * @return reserve contribution in pixels
 */
static float _axis_reserve_px(const DvzAxis* axis)
{
    ANN(axis);
    if (!axis->enabled)
        return 0.0f;
    if (axis->style.reserve_px > 0.0f && isfinite(axis->style.reserve_px))
        return axis->style.reserve_px;

    float tick_gap = _axis_style_size(axis->style.tick_gap_px, AXIS_TEXT_TICK_GAP);
    float label_gap = _axis_style_size(axis->style.label_gap_px, AXIS_TEXT_LABEL_GAP);
    float tick_size = _axis_style_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE);
    float label_size = _axis_style_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
    if (axis->calendar_enabled && axis->measure_valid)
    {
        float tick = axis->style.show_tick_labels ? tick_gap + axis->measure_tick_label_px : 0;
        float label = axis->measure_label_px > 0 ? label_gap + axis->measure_label_px : 0;
        return _axis_mark_outward_px(axis) + tick + label + 4;
    }
    float major_tick_length = _axis_style_size(axis->style.major_tick_length, 0.0f);
    float minor_tick_length = _axis_style_size(axis->style.minor_tick_length, 0.0f);
    float tick_length = fmaxf(major_tick_length, minor_tick_length);

    // Text starts past the spine and the outward part of the ticks.
    float outward = _axis_mark_outward_px(axis);
    float tick_extent = 0.0f;
    if (axis->style.show_major_ticks || axis->style.show_minor_ticks)
        tick_extent = tick_length;
    if (axis->style.show_tick_labels)
    {
        if (axis->dim == DVZ_DIM_X)
        {
            // Rotated tick labels reserve their tallest measured rotated bounding box.
            float label_height = tick_size;
            if (_axis_rotated_extent(axis))
                label_height = axis->rotated_label_height_px;
            tick_extent = fmaxf(tick_extent, outward + tick_gap + label_height);
        }
        else
        {
            // A measured tick-label column wider than the estimate widens the reserve.
            float column = 2.25f * tick_size;
            if (axis->column_valid)
                column = fmaxf(column, axis->column_tick_label_px);
            tick_extent = fmaxf(tick_extent, outward + tick_gap + column);
        }
    }

    float label_extent = 0.0f;
    if (axis->label[0] != '\0')
    {
        label_extent = label_gap + label_size;
        // Without tick labels, the axis label starts past the outward ticks.
        if (!axis->style.show_tick_labels)
            tick_extent = fmaxf(tick_extent, outward);
    }

    // An axis without any text reserves only its spine and tick length.
    if (!_axis_has_text(axis))
    {
        float spine = axis->style.show_spine ? _axis_style_size(axis->style.spine_width, 0.0f) :
                                               0.0f;
        return tick_extent + spine;
    }
    return tick_extent + label_extent + 4.0f;
}



/**
 * Return whether one axis uses an explicit style reserve.
 *
 * @param axis the axis
 * @return whether the style sets a positive finite reserve
 */
static bool _axis_has_explicit_reserve(const DvzAxis* axis)
{
    ANN(axis);
    return axis->style.reserve_px > 0.0f && isfinite(axis->style.reserve_px);
}



/**
 * Return the outer edge reserve beyond one axis' own reserve.
 *
 * @param axis the axis
 * @return outer edge reserve in logical pixels
 */
static float _axis_edge_reserve_px(const DvzAxis* axis)
{
    ANN(axis);
    if (_axis_has_explicit_reserve(axis) || !_axis_has_text(axis))
        return 0.0f;
    return AXIS_EDGE_RESERVE_PX;
}



/**
 * Return the reserve for end tick labels overhanging the plot along one axis.
 *
 * Kept independent of tick-label visibility so panels with hidden and shown tick labels keep
 * identical plot extents along the axis (shared-axis grids stay aligned).
 *
 * @param axis the axis
 * @return overhang reserve in logical pixels
 */
static float _axis_overhang_reserve_px(const DvzAxis* axis)
{
    ANN(axis);
    return _axis_has_explicit_reserve(axis) ? 0.0f : AXIS_EDGE_RESERVE_PX;
}



/**
 * Return one axis band from its measured guide text, in unscaled logical pixels.
 *
 * Unlike _axis_reserve_px(), this uses the measured tick-label column or row and axis-label
 * thickness, reserves only the spine and the outward part of the ticks (_axis_mark_outward_px()),
 * and adds no outer edge reserve: in an aligned grid, grid margins are the outer padding.
 * Without a measurement the text part falls back to the estimate.
 *
 * @param axis the axis
 * @return band contribution in pixels
 */
static float _axis_measured_reserve_px(const DvzAxis* axis)
{
    ANN(axis);
    if (!axis->enabled)
        return 0.0f;
    if (_axis_has_explicit_reserve(axis))
        return _axis_reserve_px(axis);
    // The spine and the outward part of the ticks, which start on the spine centre, sit just
    // outside the plot.
    float marks = _axis_mark_outward_px(axis);
    if (!_axis_has_text(axis))
        return marks;
    if (!axis->measure_valid)
        return fmaxf(marks, _axis_reserve_px(axis));
    float tick_gap = _axis_style_size(axis->style.tick_gap_px, AXIS_TEXT_TICK_GAP);
    float label_gap = _axis_style_size(axis->style.label_gap_px, AXIS_TEXT_LABEL_GAP);
    // Matches the text placement: text starts past the marks, tick labels tick_gap further out.
    float tick_extent =
        axis->style.show_tick_labels ? tick_gap + axis->measure_tick_label_px : 0.0f;
    float label_extent = axis->measure_label_px > 0.0f ? label_gap + axis->measure_label_px : 0.0f;
    return marks + tick_extent + label_extent + 4.0f;
}



/*************************************************************************************************/
/**
 * Return the outward extent of the parts an axis mirrors on its opposite side.
 *
 * @param axis the axis
 * @return outward extent in unscaled logical pixels, 0 without a mirror
 */
static float _axis_mirror_outward_px(const DvzAxis* axis)
{
    ANN(axis);
    if (!axis->enabled || axis->mirror_parts == 0 || axis->role != 0)
        return 0.0f;
    float ticks = 0.0f;
    if ((axis->mirror_parts & DVZ_AXIS_MIRROR_MAJOR_MARKS) && axis->style.show_major_ticks)
    {
        float inward = 0.0f;
        _axis_tick_span(
            axis->style.major_tick_direction, axis->style.major_tick_length, &ticks, &inward);
    }
    float width = axis->style.spine_width;
    if (!(axis->mirror_parts & DVZ_AXIS_MIRROR_SPINE) || !axis->style.show_spine ||
        !(width > 0.0f) || !isfinite(width))
        return ticks;
    return 0.5f * width + fmaxf(0.5f * width, ticks);
}



/**
 * Return the reserve field of one panel side.
 *
 * @param reserve the reserve
 * @param side a resolved side
 * @return the field
 */
static float* _axis_reserve_side(DvzPanelReserve* reserve, DvzAxisSide side)
{
    ANN(reserve);
    switch (side)
    {
    case DVZ_AXIS_SIDE_TOP:
        return &reserve->top_px;
    case DVZ_AXIS_SIDE_LEFT:
        return &reserve->left_px;
    case DVZ_AXIS_SIDE_RIGHT:
        return &reserve->right_px;
    default:
        return &reserve->bottom_px;
    }
}



/**
 * Return the band one axis guide takes outside the plot, before the user scale.
 *
 * Aligned panels use the measured band; others the estimated reserve without its edge pad.
 *
 * @param axis the axis
 * @return band thickness in logical pixels
 */
float _axis_side_band_px(const DvzAxis* axis)
{
    if (axis == NULL || !axis->enabled)
        return 0.0f;
    return _scene_panel_is_aligned(axis->panel) ? _axis_measured_reserve_px(axis)
                                                : _axis_reserve_px(axis);
}



/**
 * Return the space held grid bands leave for the tick labels of one axis.
 *
 * Everything else measured on the axis side (marks, gaps, axis label, title) keeps its size.
 *
 * @param axis the axis
 * @param out_across output tick-label column width (Y) or row height (X) in unscaled pixels
 * @param out_lo output space before the low plot end of an X axis
 * @param out_hi output space past the high plot end of an X axis
 * @return whether held bands limit the tick labels
 */
bool _axis_label_room(const DvzAxis* axis, float* out_across, float* out_lo, float* out_hi)
{
    ANN(axis);
    ANN(out_across);
    ANN(out_lo);
    ANN(out_hi);
    const DvzPanel* panel = axis->panel;
    if (panel == NULL || !panel->align_budget_valid || !panel->natural_valid || !axis->enabled ||
        !axis->measure_valid || !axis->style.show_tick_labels || _axis_has_explicit_reserve(axis))
        return false;
    DvzPanelReserve budget = panel->align_budget;
    DvzPanelReserve band = panel->natural_band;
    const DvzAxisSide side = _axis_resolved_side(axis);
    *out_across = *_axis_reserve_side(&budget, side) -
                  (*_axis_reserve_side(&band, side) - axis->measure_tick_label_px);
    const float pad = _axis_rotated_extent(axis) ? AXIS_ROTATED_OVERHANG_PAD_PX : 0.0f;
    *out_lo = budget.left_px - pad;
    *out_hi = budget.right_px - pad;
    return true;
}



/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Measure one aligned panel's natural guide bands and end-label overhang.
 *
 * The band sums the measured axis bands with the manual base, colorbar, legend and title
 * reserves. The overhang records how far end tick labels (axes and colour bars) pass each plot
 * end; the grid solver
 * reserves it on every edge, interior ones included, because guide text is clipped to the panel.
 *
 * @param panel the panel
 */
void _scene_panel_measure_natural(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzPanelReserve band = panel->base_reserve;
    band.left_px += panel->colorbar_reserve.left_px + panel->legend_reserve.left_px +
                    panel->title_reserve.left_px;
    band.right_px += panel->colorbar_reserve.right_px + panel->legend_reserve.right_px +
                     panel->title_reserve.right_px;
    band.top_px += panel->colorbar_reserve.top_px + panel->legend_reserve.top_px +
                   panel->title_reserve.top_px;
    band.bottom_px += panel->colorbar_reserve.bottom_px + panel->legend_reserve.bottom_px +
                      panel->title_reserve.bottom_px;
    DvzPanelReserve overhang = {0};
    bool measured = true;

    // One guide per side: primary X and Y, then twin or secondary guides on the other sides.
    DvzAxis* axes[4] = {0};
    uint32_t axis_count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < axis_count; i++)
    {
        DvzAxis* axis = axes[i];
        if (!axis->enabled)
            continue;
        *_axis_reserve_side(&band, _axis_resolved_side(axis)) += _axis_measured_reserve_px(axis);
        *_axis_reserve_side(&band, _axis_opposite_side(axis)) += _axis_mirror_outward_px(axis);
        measured = measured && (axis->measure_valid || !_axis_has_text(axis) ||
                                _axis_has_explicit_reserve(axis));
        if (!axis->measure_valid || _axis_has_explicit_reserve(axis))
            continue;
        if (axis->dim == DVZ_DIM_X)
        {
            // Rotated end labels keep the same small pad as the non-aligned reserve.
            float pad = _axis_rotated_extent(axis) ? AXIS_ROTATED_OVERHANG_PAD_PX : 0.0f;
            overhang.left_px = fmaxf(overhang.left_px, axis->measure_overhang_lo_px + pad);
            overhang.right_px = fmaxf(overhang.right_px, axis->measure_overhang_hi_px + pad);
        }
        else
        {
            overhang.bottom_px = fmaxf(overhang.bottom_px, axis->measure_overhang_lo_px);
            overhang.top_px = fmaxf(overhang.top_px, axis->measure_overhang_hi_px);
        }
    }
    // Colour-bar end tick labels pass the plot ends too.
    DvzPanelReserve colorbar_overhang = {0};
    _scene_panel_colorbar_overhang(panel, &colorbar_overhang);
    _scene_panel_reserve_max(&overhang, &colorbar_overhang);
    // Polar axes: the measured label bands of the last prepared frame.
    (void)_scene_panel_polar_reserve_add(panel, &band);
    panel->natural_band = band;
    panel->natural_overhang = overhang;
    panel->natural_valid = true;
    if (measured)
        panel->layout_flags |= DVZ_PANEL_LAYOUT_MEASURED;
    else
        panel->layout_flags &= ~(uint32_t)DVZ_PANEL_LAYOUT_MEASURED;
}

/**
 * Refresh aggregate attached axis reserve for one panel.
 *
 * @param panel the panel
 */
void _scene_panel_refresh_axis_reserve(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzPanelReserve reserve = {0};
    DvzAxis* axes[4] = {0};
    uint32_t axis_count = _scene_panel_axis_list(panel, axes);
    // Each guide reserves its band on its own side.
    for (uint32_t i = 0; i < axis_count; i++)
    {
        DvzAxis* axis = axes[i];
        if (!axis->enabled)
            continue;
        float* side = _axis_reserve_side(&reserve, _axis_resolved_side(axis));
        *side = fmaxf(*side, _axis_reserve_px(axis) + _axis_edge_reserve_px(axis));
        const float mirror = _axis_mirror_outward_px(axis);
        if (mirror > 0.0f)
        {
            float* opposite = _axis_reserve_side(&reserve, _axis_opposite_side(axis));
            *opposite = fmaxf(*opposite, mirror);
        }
    }
    // A hidden or spine-only perpendicular guide leaves the end labels exposed.
    // Keep the opposite outer margin and both measured ends of the remaining guide.
    // Aligned grids solve these from their natural bands and overhang instead.
    const bool aligned = _scene_panel_is_aligned(panel);
    for (uint32_t i = 0; i < axis_count; i++)
    {
        DvzAxis* axis = axes[i];
        if (!axis->enabled)
            continue;
        const bool x = axis->dim == DVZ_DIM_X;
        const DvzAxis* other = &panel->axes[x ? DVZ_DIM_Y : DVZ_DIM_X];
        const DvzAxis* low =
            _scene_panel_axis_on_side(panel, x ? DVZ_AXIS_SIDE_LEFT : DVZ_AXIS_SIDE_BOTTOM);
        const DvzAxis* high =
            _scene_panel_axis_on_side(panel, x ? DVZ_AXIS_SIDE_RIGHT : DVZ_AXIS_SIDE_TOP);
        float* lo = x ? &reserve.left_px : &reserve.bottom_px;
        float* hi = x ? &reserve.right_px : &reserve.top_px;
        float overhang = _axis_overhang_reserve_px(axis);
        *hi = fmaxf(*hi, overhang);
        if (low == NULL && high != NULL)
            *lo = fmaxf(*lo, overhang);
        if (aligned || other->panel != panel || _axis_has_explicit_reserve(axis))
            continue;
        if (panel->panzoom != NULL && x)
        {
            *lo = fmaxf(*lo, axis->measure_overhang_lo_px);
            *hi = fmaxf(*hi, axis->measure_overhang_hi_px);
        }
        if (low == NULL && high == NULL)
        {
            float* opposite = x ? &reserve.top_px : &reserve.right_px;
            *opposite = fmaxf(*opposite, _axis_overhang_reserve_px(other));
            *lo = fmaxf(*lo, overhang);
        }
        else if (
            _axis_has_text(other) || other->style.show_major_ticks ||
            other->style.show_minor_ticks || _axis_has_explicit_reserve(other))
            continue;
        *lo = fmaxf(*lo, axis->measure_overhang_lo_px);
        *hi = fmaxf(*hi, axis->measure_overhang_hi_px);
    }
    // Rotated X tick labels can overhang the plot ends (e.g. right-anchored labels extend left
    // of the first tick); widen the side reserves to keep them inside the panel.
    for (uint32_t i = 0; i < axis_count; i++)
    {
        DvzAxis* x_axis = axes[i];
        if (x_axis->dim != DVZ_DIM_X || !x_axis->enabled || _axis_has_explicit_reserve(x_axis) ||
            !_axis_rotated_extent(x_axis))
            continue;
        if (x_axis->rotated_overhang_lo_px > 0.0f)
            reserve.left_px = fmaxf(
                reserve.left_px, x_axis->rotated_overhang_lo_px + AXIS_ROTATED_OVERHANG_PAD_PX);
        if (x_axis->rotated_overhang_hi_px > 0.0f)
            reserve.right_px = fmaxf(
                reserve.right_px, x_axis->rotated_overhang_hi_px + AXIS_ROTATED_OVERHANG_PAD_PX);
    }
    // Polar axes replace the hidden Cartesian axes of a projected panel: their measured labels.
    (void)_scene_panel_polar_reserve_add(panel, &reserve);
    if (!aligned)
        _scene_panel_reserve_max(&reserve, &panel->pan_reserve.floor);
    _scene_panel_set_axis_reserve(panel, &reserve);
}
