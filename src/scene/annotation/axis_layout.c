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



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define AXIS_EDGE_RESERVE_PX 18.0f
#define AXIS_ROTATED_OVERHANG_PAD_PX 4.0f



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
    float major_tick_length = _axis_style_size(axis->style.major_tick_length, 0.0f);
    float minor_tick_length = _axis_style_size(axis->style.minor_tick_length, 0.0f);
    float tick_length = fmaxf(major_tick_length, minor_tick_length);

    // Text starts past the outward part of the ticks; inward ticks keep the previous reserve.
    float outward = _axis_tick_outward_px(axis);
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
            tick_extent = fmaxf(tick_extent, outward + tick_gap + 2.25f * tick_size);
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
 * thickness, reserves only the outward part of the ticks, and adds no outer edge reserve: in an
 * aligned grid, grid margins are the outer padding. A shown spine lies just outside the plot, so
 * the band is at least the spine width. Without a measurement the text part falls back to the
 * estimate.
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
    // The spine and the outward part of the ticks sit just outside the plot.
    float spine = axis->style.show_spine ? _axis_style_size(axis->style.spine_width, 0.0f) : 0.0f;
    float outward = _axis_tick_outward_px(axis);
    float marks = fmaxf(spine, outward);
    if (!_axis_has_text(axis))
        return marks;
    if (!axis->measure_valid)
        return fmaxf(marks, _axis_reserve_px(axis));
    float tick_gap = _axis_style_size(axis->style.tick_gap_px, AXIS_TEXT_TICK_GAP);
    float label_gap = _axis_style_size(axis->style.label_gap_px, AXIS_TEXT_LABEL_GAP);
    // Matches the text placement: text starts past the outward ticks, tick labels tick_gap
    // further out.
    float tick_extent =
        axis->style.show_tick_labels ? tick_gap + axis->measure_tick_label_px : 0.0f;
    float label_extent = axis->measure_label_px > 0.0f ? label_gap + axis->measure_label_px : 0.0f;
    return fmaxf(marks, outward + tick_extent + label_extent + 4.0f);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Measure one aligned panel's natural guide bands and end-label overhang.
 *
 * The band sums the measured axis bands with the manual base, colorbar, legend and title
 * reserves. The overhang records how far end tick labels pass each plot end; the grid solver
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

    DvzAxis* x_axis = &panel->axes[DVZ_DIM_X];
    DvzAxis* y_axis = &panel->axes[DVZ_DIM_Y];
    if (x_axis->panel == panel && x_axis->enabled)
    {
        band.bottom_px += _axis_measured_reserve_px(x_axis);
        measured = measured && (x_axis->measure_valid || !_axis_has_text(x_axis) ||
                                _axis_has_explicit_reserve(x_axis));
        if (x_axis->measure_valid && !_axis_has_explicit_reserve(x_axis))
        {
            overhang.left_px = x_axis->measure_overhang_lo_px;
            overhang.right_px = x_axis->measure_overhang_hi_px;
            if (_axis_rotated_extent(x_axis))
            {
                // Rotated end labels keep the same small pad as the non-aligned reserve.
                overhang.left_px += AXIS_ROTATED_OVERHANG_PAD_PX;
                overhang.right_px += AXIS_ROTATED_OVERHANG_PAD_PX;
            }
        }
    }
    if (y_axis->panel == panel && y_axis->enabled)
    {
        band.left_px += _axis_measured_reserve_px(y_axis);
        measured = measured && (y_axis->measure_valid || !_axis_has_text(y_axis) ||
                                _axis_has_explicit_reserve(y_axis));
        if (y_axis->measure_valid && !_axis_has_explicit_reserve(y_axis))
        {
            overhang.bottom_px = y_axis->measure_overhang_lo_px;
            overhang.top_px = y_axis->measure_overhang_hi_px;
        }
    }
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
    DvzAxis* x_axis = &panel->axes[DVZ_DIM_X];
    DvzAxis* y_axis = &panel->axes[DVZ_DIM_Y];
    if (x_axis->panel == panel && x_axis->enabled)
    {
        float edge = _axis_edge_reserve_px(x_axis);
        reserve.bottom_px = _axis_reserve_px(x_axis) + edge;
        reserve.right_px = fmaxf(reserve.right_px, _axis_overhang_reserve_px(x_axis));
    }
    if (y_axis->panel == panel && y_axis->enabled)
    {
        float edge = _axis_edge_reserve_px(y_axis);
        reserve.left_px = _axis_reserve_px(y_axis) + edge;
        reserve.top_px = fmaxf(reserve.top_px, _axis_overhang_reserve_px(y_axis));
    }
    // Rotated X tick labels can overhang the plot ends (e.g. right-anchored labels extend left
    // of the first tick); widen the side reserves to keep them inside the panel.
    if (x_axis->panel == panel && x_axis->enabled && !_axis_has_explicit_reserve(x_axis) &&
        _axis_rotated_extent(x_axis))
    {
        if (x_axis->rotated_overhang_lo_px > 0.0f)
            reserve.left_px = fmaxf(
                reserve.left_px, x_axis->rotated_overhang_lo_px + AXIS_ROTATED_OVERHANG_PAD_PX);
        if (x_axis->rotated_overhang_hi_px > 0.0f)
            reserve.right_px = fmaxf(
                reserve.right_px, x_axis->rotated_overhang_hi_px + AXIS_ROTATED_OVERHANG_PAD_PX);
    }
    _scene_panel_set_axis_reserve(panel, &reserve);
}
