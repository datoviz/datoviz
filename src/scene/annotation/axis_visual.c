/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D axis generated visuals                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/generated_visual_policy.h"
#include "datoviz/scene.h"
#include "polar_axes_internal.h"
#include "prepare_internal.h"
#include "stroke/dash.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return a major tick length in visual units, with the style length interpreted as pixels.
 *
 * @param axis the axis
 * @param length_px length in pixels
 * @return major tick length in visual units
 */
static float _axis_tick_length(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, float length_px)
{
    ANN(axis);
    ANN(snapshot);
    if (!(length_px > 0.0f) || !isfinite(length_px))
        return 0.0f;
    float span = axis->dim == DVZ_DIM_X ? snapshot->panel_px.height : snapshot->panel_px.width;
    if (!(span > 0.0f) || !isfinite(span))
        return 0.0f;
    return 2.0f * length_px / span;
}



/**
 * Return the user-controlled scale for one axis' panel.
 *
 * @param axis the axis
 * @return positive finite user scale
 */
static float _axis_user_scale(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->panel == NULL || axis->panel->figure == NULL)
        return 1.0f;
    return _scene_scale_or_one(axis->panel->figure->user_scale);
}



/**
 * Return the visual-space size of one pixel for one screen axis.
 *
 * @param axis the axis
 * @param dim the visual dimension
 * @return visual-space pixel size
 */
static float _axis_visual_pixel_size(const DvzPanelFrameResolved* snapshot, DvzDim dim)
{
    ANN(snapshot);
    float span = dim == DVZ_DIM_X ? snapshot->panel_px.width : snapshot->panel_px.height;
    if (!(span > 0.0f) || !isfinite(span))
        return 0.0f;
    return 2.0f / span;
}


/**
 * Return the pixel phase that centers a line with stable coverage.
 *
 * @param width_px line width in pixels
 * @return 0 for even-width lines, 0.5 for odd-width lines
 */
static float _axis_line_pixel_phase(float width_px)
{
    if (!(width_px > 0.0f) || !isfinite(width_px))
        return 0.5f;
    uint32_t rounded = (uint32_t)fmaxf(1.0f, floorf(width_px + 0.5f));
    return (rounded % 2u) == 0u ? 0.0f : 0.5f;
}


/**
 * Snap one displayed visual coordinate to a width-aware pixel center.
 *
 * @param axis the axis
 * @param value displayed visual coordinate
 * @param dim the visual dimension
 * @param width_px line width in pixels
 * @return snapped displayed visual coordinate
 */
static float
_axis_snap_visual_pixel_center_basis(
    const DvzPanelFrameResolved* snapshot, float value, DvzDim dim, float width_px,
    bool plot_pixels)
{
    ANN(snapshot);
    float width = plot_pixels ? snapshot->plot_px.width : snapshot->panel_px.width;
    float height = plot_pixels ? snapshot->plot_px.height : snapshot->panel_px.height;
    float span = dim == DVZ_DIM_X ? width : height;
    if (!(span > 0.0f) || !isfinite(span))
        return value;
    float pixel = (value + 1.0f) * 0.5f * span;
    float phase = _axis_line_pixel_phase(width_px);
    float snapped = floorf(pixel - phase + 0.5f) + phase;
    return 2.0f * snapped / span - 1.0f;
}


/**
 * Snap one displayed visual coordinate to a panel-pixel center.
 *
 * @param axis the axis
 * @param value displayed visual coordinate
 * @param dim the visual dimension
 * @param width_px line width in pixels
 * @return snapped displayed visual coordinate
 */
static float
_axis_snap_visual_pixel_center(
    const DvzPanelFrameResolved* snapshot, float value, DvzDim dim, float width_px)
{
    return _axis_snap_visual_pixel_center_basis(snapshot, value, dim, width_px, false);
}


/**
 * Snap one source visual coordinate after panzoom projection.
 *
 * @param axis the axis
 * @param extent full-panel inverse panzoom extent as xmin, xmax, ymin, ymax
 * @param dim the visual dimension
 * @param value source visual coordinate
 * @param width_px line width in pixels
 * @return snapped source visual coordinate
 */
static float _axis_snap_source_panzoom_pixel_center(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, const float extent[4], DvzDim dim,
    float value, float width_px)
{
    ANN(axis);
    ANN(snapshot);
    ANN(extent);
    uint32_t lo_idx = dim == DVZ_DIM_X ? 0 : 2;
    uint32_t hi_idx = dim == DVZ_DIM_X ? 1 : 3;
    float displayed = _axis_forward_panzoom_coord(extent, lo_idx, hi_idx, value);
    float snapped =
        _axis_snap_visual_pixel_center_basis(snapshot, displayed, dim, width_px, true);
    return _axis_inverse_panzoom_coord(extent, lo_idx, hi_idx, snapped);
}



/**
 * Return the clamped minor tick count for one major interval.
 *
 * @param axis the axis
 * @return minor tick count per major interval
 */
static uint32_t _axis_minor_count(const DvzAxis* axis)
{
    ANN(axis);
    uint32_t count = axis->tick_policy.minor_per_interval;
    if (count > DVZ_SCENE_MAX_AXIS_MINOR_TICKS)
        count = DVZ_SCENE_MAX_AXIS_MINOR_TICKS;
    return count;
}



/**
 * Map one data coordinate to the axis' source visual coordinate.
 *
 * @param axis the axis
 * @param value data value
 * @return pre-controller visual coordinate
 */
static float _axis_data_to_axis_visual(const DvzAxis* axis, double value)
{
    return _axis_data_to_source_visual(axis, value);
}


static float _axis_plot_clip_to_fixed(float value, float plot_min, float plot_max)
{
    return plot_min + 0.5f * (value + 1.0f) * (plot_max - plot_min);
}


static uint8_t _axis_marks_style_min_alpha(const DvzAxisStyle* style)
{
    ANN(style);
    uint8_t alpha = 255;
    if (_scene_generated_visual_rgba_is_translucent(style->spine_color) &&
        style->spine_color[3] < alpha)
    {
        alpha = style->spine_color[3];
    }
    if (_scene_generated_visual_rgba_is_translucent(style->major_tick_color) &&
        style->major_tick_color[3] < alpha)
    {
        alpha = style->major_tick_color[3];
    }
    if (_scene_generated_visual_rgba_is_translucent(style->minor_tick_color) &&
        style->minor_tick_color[3] < alpha)
    {
        alpha = style->minor_tick_color[3];
    }
    return alpha;
}


/**
 * Map one data coordinate to the fixed visual coordinate used by axis ticks and labels.
 *
 * @param axis the axis
 * @param value data value
 * @param extent visible source extent
 * @param plot_min fixed plot interval minimum
 * @param plot_max fixed plot interval maximum
 * @param visible_min visible data minimum
 * @param visible_max visible data maximum
 * @return fixed visual coordinate
 */
static float _axis_tick_visual_position(
    const DvzAxis* axis, double value, const float extent[4], float plot_min, float plot_max,
    double visible_min, double visible_max)
{
    ANN(axis);
    if (axis->panel != NULL && axis->panel->view2d_enabled)
    {
        uint32_t lo_idx = axis->dim == DVZ_DIM_X ? 0 : 2;
        uint32_t hi_idx = axis->dim == DVZ_DIM_X ? 1 : 3;
        float source = _axis_data_to_source_visual(axis, value);
        float plot_clip = _axis_forward_panzoom_coord(extent, lo_idx, hi_idx, source);
        return _axis_plot_clip_to_fixed(plot_clip, plot_min, plot_max);
    }
    return _axis_scaled_data_to_visual(
        axis, value, visible_min, visible_max, plot_min, plot_max);
}



/**
 * Guide lines of one path visual: two points per line, one subpath each.
 */
typedef struct
{
    uint32_t count; /* points, two per line */
    float (*positions)[3];
    uint8_t (*colors)[4];
    float* widths;
    // Stored widths are divided by the user scale: guide widths are computed in user-scaled
    // logical pixels (for snapping and spine geometry), and the path renderer scales stroke
    // widths by the figure's screen scale (device x user) again.
    float width_scale;
} AxisLines;



/**
 * Allocate the point arrays of one guide line batch.
 *
 * @param lines the batch
 * @param user_scale the figure user scale, divided out of the stored widths
 * @return whether the arrays were allocated
 */
static bool _axis_lines_alloc(AxisLines* lines, float user_scale)
{
    ANN(lines);
    const uint32_t max_points = 2 * DVZ_SCENE_MAX_AXIS_LINES;
    lines->count = 0;
    lines->width_scale = 1.0f / _scene_scale_or_one(user_scale);
    lines->positions = (float(*)[3])dvz_calloc(max_points, sizeof(float[3]));
    lines->colors = (uint8_t(*)[4])dvz_calloc(max_points, sizeof(uint8_t[4]));
    lines->widths = (float*)dvz_calloc(max_points, sizeof(float));
    return lines->positions != NULL && lines->colors != NULL && lines->widths != NULL;
}



/**
 * Release the point arrays of one guide line batch.
 *
 * @param lines the batch
 */
static void _axis_lines_free(AxisLines* lines)
{
    ANN(lines);
    dvz_free(lines->positions);
    dvz_free(lines->colors);
    dvz_free(lines->widths);
    lines->positions = NULL;
    lines->colors = NULL;
    lines->widths = NULL;
    lines->count = 0;
}



/**
 * Append one guide line to a batch.
 *
 * @param lines the batch
 * @param x0 start x
 * @param y0 start y
 * @param x1 end x
 * @param y1 end y
 * @param z visual z coordinate
 * @param width_px stroke width in logical pixels
 * @param color stroke color
 */
static void _axis_lines_append(
    AxisLines* lines, float x0, float y0, float x1, float y1, float z, float width_px,
    const uint8_t color[4])
{
    ANN(lines);
    if (lines->count + 2 > 2 * DVZ_SCENE_MAX_AXIS_LINES)
        return;
    const float points[2][2] = {{x0, y0}, {x1, y1}};
    for (uint32_t i = 0; i < 2; i++)
    {
        uint32_t k = lines->count++;
        lines->positions[k][0] = points[i][0];
        lines->positions[k][1] = points[i][1];
        lines->positions[k][2] = z;
        for (uint32_t j = 0; j < 4; j++)
            lines->colors[k][j] = color[j];
        lines->widths[k] = width_px * lines->width_scale;
    }
}



/**
 * Append one axis-aligned guide line, snapping its centre to a pixel centre when asked.
 *
 * The stroke width is in screen pixels, so no controller scale compensation is needed.
 *
 * @param snapshot the panel frame snapshot
 * @param lines the batch
 * @param a0 line start x
 * @param b0 line start y
 * @param a1 line end x
 * @param b1 line end y
 * @param z visual z coordinate
 * @param width_px line thickness in logical pixels
 * @param color line color
 * @param snap whether to snap the line centre to a panel-pixel centre
 */
static void _axis_append_line(
    const DvzPanelFrameResolved* snapshot, AxisLines* lines, float a0, float b0, float a1,
    float b1, float z, float width_px, const uint8_t color[4], bool snap)
{
    ANN(snapshot);
    if (!(width_px > 0.0f) || !isfinite(width_px))
        return;
    if (fabsf(a1 - a0) < fabsf(b1 - b0))
    {
        float x = snap ? _axis_snap_visual_pixel_center(snapshot, a0, DVZ_DIM_X, width_px) : a0;
        _axis_lines_append(lines, x, b0, x, b1, z, width_px, color);
    }
    else
    {
        float y = snap ? _axis_snap_visual_pixel_center(snapshot, b0, DVZ_DIM_Y, width_px) : b0;
        _axis_lines_append(lines, a0, y, a1, y, z, width_px, color);
    }
}



/**
 * Place a spine against the rasterized plot boundary. Snapping the stroke first and
 * then pushing it outside the continuous rectangle can leave a blank row or column.
 * Account for the panel origin and the inverted visual Y axis before rounding.
 *
 * @param snapshot the panel frame snapshot
 * @param dim visual dimension across the spine
 * @param edge plot edge in visual coordinates
 * @param width_px spine width in pixels
 * @param high whether this is the top or right edge
 * @return spine centre in visual coordinates
 */
static float _axis_spine_center(
    const DvzPanelFrameResolved* snapshot, DvzDim dim, float edge, float width_px, bool high)
{
    ANN(snapshot);
    float pixel = _axis_visual_pixel_size(snapshot, dim);
    if (!(pixel > 0.0f))
        return edge;
    float sign = dim == DVZ_DIM_X ? 1.0f : -1.0f;
    // Use the layout coordinates directly so exact half-pixel edges do not drift
    // across the rounding threshold during a round trip through visual coordinates.
    DvzRect plot = snapshot->plot_px;
    float boundary = dim == DVZ_DIM_X ? plot.x + (high ? plot.width : 0.0f)
                                      : plot.y + (high ? 0.0f : plot.height);
    float base = snapshot->plot_view[(dim == DVZ_DIM_X ? 0 : 2) + (high ? 1 : 0)];
    boundary += sign * (edge - base) / pixel;
    float snapped = edge + sign * (roundf(boundary) - boundary) * pixel;
    float width = fmaxf(1.0f, roundf(width_px));
    return snapped + (high ? 0.5f : -0.5f) * width * pixel;
}



/**
 * Return the snapped centre of the spine of one axis, when that spine shows.
 *
 * @param axis the axis
 * @param snapshot the panel frame snapshot
 * @param plot plot rectangle in visual coordinates as x0, x1, y0, y1
 * @param user_scale figure user scale
 * @param out_edge output plot edge of the axis side in visual coordinates
 * @param out_center output spine centre in visual coordinates
 * @return whether a visible spine is drawn
 */
static bool _axis_spine_geometry_side(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, const float plot[4],
    float user_scale, bool far, float* out_edge, float* out_center)
{
    ANN(axis);
    ANN(snapshot);
    ANN(plot);
    ANN(out_edge);
    ANN(out_center);
    const DvzDim across = axis->dim == DVZ_DIM_X ? DVZ_DIM_Y : DVZ_DIM_X;
    if (axis->dim == DVZ_DIM_X)
        *out_edge = far ? plot[3] : plot[2];
    else
        *out_edge = far ? plot[1] : plot[0];
    *out_center = *out_edge;
    if (!axis->style.show_spine)
        return false;
    float width = axis->style.spine_width * user_scale;
    if (!(width > 0.0f) || !isfinite(width))
        return false;
    *out_center = _axis_spine_center(snapshot, across, *out_edge, width, far);
    return true;
}



static bool _axis_spine_geometry(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, const float plot[4],
    float user_scale, float* out_edge, float* out_center)
{
    return _axis_spine_geometry_side(
        axis, snapshot, plot, user_scale, _axis_far_side(axis), out_edge, out_center);
}



/**
 * Return how far the drawn spine and outward ticks of one axis reach past its plot edge.
 *
 * Outward ticks start on the snapped spine centre (see _axis_append_tick()), so this is the
 * distance guide text keeps from the plot edge before its own gap.
 *
 * @param axis the axis
 * @param snapshot the panel frame snapshot
 * @param x0 plot left in visual coordinates
 * @param x1 plot right in visual coordinates
 * @param y0 plot bottom in visual coordinates
 * @param y1 plot top in visual coordinates
 * @return outward mark extent in scaled logical pixels
 */
float _axis_mark_outward_drawn_px(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, float x0, float x1, float y0,
    float y1)
{
    ANN(axis);
    ANN(snapshot);
    const float user_scale = _axis_user_scale(axis);
    const float ticks = _axis_tick_outward_px(axis) * user_scale;
    const float plot[4] = {x0, x1, y0, y1};
    float edge = 0.0f;
    float center = 0.0f;
    if (!_axis_spine_geometry(axis, snapshot, plot, user_scale, &edge, &center))
        return ticks;
    const DvzDim across = axis->dim == DVZ_DIM_X ? DVZ_DIM_Y : DVZ_DIM_X;
    const float pixel = _axis_visual_pixel_size(snapshot, across);
    const float offset = pixel > 0.0f ? fabsf(center - edge) / pixel : 0.0f;
    const float width = axis->style.spine_width * user_scale;
    return offset + fmaxf(0.5f * width, ticks);
}



/**
 * Return the outer edge of the spine of the Y axis drawn on one side, for the X spine corner.
 *
 * @param axis the X axis
 * @param snapshot the panel frame snapshot
 * @param side LEFT or RIGHT
 * @param edge plot edge of that side in visual coordinates
 * @param user_scale figure user scale
 * @param out_edge output outer spine edge in visual coordinates
 * @return whether a visible Y spine is drawn on that side
 */
static bool _axis_side_spine_outer(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, DvzAxisSide side, float edge,
    float user_scale, float* out_edge)
{
    ANN(axis);
    ANN(out_edge);
    const DvzAxis* y_axis = _scene_panel_axis_on_side(axis->panel, side);
    if (y_axis == NULL || !y_axis->style.show_spine)
        return false;
    float width = y_axis->style.spine_width * user_scale;
    if (!(width > 0.0f) || !isfinite(width))
        return false;
    float pixel = _axis_visual_pixel_size(snapshot, DVZ_DIM_X);
    if (side == DVZ_AXIS_SIDE_LEFT)
        *out_edge = _axis_spine_center(snapshot, DVZ_DIM_X, edge, width, false) - 0.5f * width * pixel;
    else
        *out_edge = _axis_spine_center(snapshot, DVZ_DIM_X, edge, width, true) + 0.5f * width * pixel;
    return true;
}



/**
 * Append one tick mark as a guide line.
 *
 * The outward part starts on the tick origin, the snapped spine centre when the spine shows, so
 * it never reaches into the plot and keeps its whole length past the spine centre, as
 * Matplotlib's ticks start on the axis line. The inward part starts on the plot edge. Without a
 * spine the origin is the plot edge.
 *
 * @param axis the axis
 * @param snapshot the panel frame snapshot
 * @param lines the batch
 * @param p tick anchor in visual coordinates
 * @param edge plot edge of the axis side in visual coordinates
 * @param origin start of the outward part in visual coordinates
 * @param z visual z coordinate
 * @param length tick length in visual units
 * @param direction tick direction relative to the plot edge
 * @param color tick color
 * @param width tick width in pixels
 */
static void _axis_append_tick_side(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, AxisLines* lines, float p,
    float edge, float origin, float z, float length, DvzAxisTickDirection direction,
    const uint8_t color[4], float width, bool far)
{
    ANN(axis);
    ANN(snapshot);
    if (!(length > 0.0f))
        return;
    float outward = 0.0f;
    float inward = 0.0f;
    _axis_tick_span(direction, length, &outward, &inward);
    // Bottom and left guides go outward towards -1; top and right guides towards +1.
    const float sign = far ? -1.0f : +1.0f;
    const float outer = outward > 0.0f ? origin - sign * outward : edge;
    const float inner = inward > 0.0f ? edge + sign * inward : origin;
    if (axis->dim == DVZ_DIM_X)
        _axis_append_line(snapshot, lines, p, outer, p, inner, z, width, color, true);
    else
        _axis_append_line(snapshot, lines, outer, p, inner, p, z, width, color, true);
}



static void _axis_append_tick(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, AxisLines* lines, float p,
    float edge, float origin, float z, float length, DvzAxisTickDirection direction,
    const uint8_t color[4], float width)
{
    _axis_append_tick_side(
        axis, snapshot, lines, p, edge, origin, z, length, direction, color, width,
        _axis_far_side(axis));
}



/**
 * Return whether a guide path already stores one batch.
 *
 * @param visual the guide path visual
 * @param lines the batch
 * @return whether positions, colors and widths are unchanged
 */
static bool _axis_visual_cache_matches(DvzVisual* visual, const AxisLines* lines)
{
    ANN(visual);
    ANN(lines);
    if (lines->count == 0)
        return false;
    const char* names[3] = {"position", "color", "line_width"};
    const void* data[3] = {lines->positions, lines->colors, lines->widths};
    const size_t sizes[3] = {sizeof(float[3]), sizeof(uint8_t[4]), sizeof(float)};
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzVisualDataView view = {0};
        if (dvz_visual_data(visual, names[i], &view) != 0 || view.data == NULL ||
            view.item_count != lines->count || view.item_size != sizes[i] ||
            memcmp(view.data, data[i], (size_t)lines->count * sizes[i]) != 0)
            return false;
    }
    return true;
}



/**
 * Upload one guide batch to its path visual: one two-point subpath per line.
 *
 * @param visual the guide path visual
 * @param lines the batch
 * @param dash the guide dash of the batch
 */
static void
_axis_lines_upload(DvzVisual* visual, const AxisLines* lines, const DvzStrokeDash* dash)
{
    ANN(visual);
    ANN(lines);
    (void)dvz_path_set_dash(visual, dash);
    if (lines->count == 0 || _axis_visual_cache_matches(visual, lines))
        return;
    uint32_t line_count = lines->count / 2;
    uint32_t* lengths = (uint32_t*)dvz_calloc(line_count, sizeof(uint32_t));
    if (lengths == NULL)
        return;
    for (uint32_t i = 0; i < line_count; i++)
        lengths[i] = 2;
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = lines->positions, .item_count = lines->count},
        {.attr_name = "color", .data = lines->colors, .item_count = lines->count},
        {.attr_name = "line_width", .data = lines->widths, .item_count = lines->count},
    };
    if (dvz_visual_set_data_many(visual, updates, 3) == 0)
        (void)dvz_path_set_subpaths(visual, line_count, lengths);
    dvz_free(lengths);
}



/**
 * Group the mark roles (major ticks, minor ticks, spine) by dash.
 *
 * Roles with equal resolved dashes share one path visual. The spine's group is always the last
 * one, so the spine keeps drawing after the ticks.
 *
 * @param style the axis style
 * @param out_group output group of each role, indexed by AxisMarkRole
 * @return the group count, 1 to 3
 */
uint32_t _axis_mark_groups(const DvzAxisStyle* style, uint32_t out_group[AXIS_MARK_ROLE_COUNT])
{
    ANN(style);
    const DvzStrokeDash* dashes[AXIS_MARK_ROLE_COUNT] = {
        &style->major_tick_dash, &style->minor_tick_dash, &style->spine_dash};
    DvzStrokeDashResolved resolved[AXIS_MARK_ROLE_COUNT];
    for (uint32_t r = 0; r < AXIS_MARK_ROLE_COUNT; r++)
    {
        dvz_memset(&resolved[r], sizeof(resolved[r]), 0, sizeof(resolved[r]));
        (void)_stroke_dash_resolve(dashes[r], "axis mark dash", &resolved[r]);
    }
    // Ticks first, in role order; the spine joins a tick group only when it is the last one.
    uint32_t count = 0;
    for (uint32_t r = 0; r < AXIS_MARK_ROLE_SPINE; r++)
    {
        uint32_t g = count;
        for (uint32_t q = 0; q < r; q++)
            if (_stroke_dash_equal(&resolved[q], &resolved[r]))
                g = out_group[q];
        out_group[r] = g;
        if (g == count)
            count++;
    }
    uint32_t last = count - 1;
    bool joins_last = false;
    for (uint32_t q = 0; q < AXIS_MARK_ROLE_SPINE; q++)
        if (out_group[q] == last &&
            _stroke_dash_equal(&resolved[q], &resolved[AXIS_MARK_ROLE_SPINE]))
            joins_last = true;
    out_group[AXIS_MARK_ROLE_SPINE] = joins_last ? last : count++;
    return count;
}



/**
 * Return the mark path visual of one group.
 *
 * @param axis the axis
 * @param group the group, 0 to 2
 * @return the visual, or NULL when it was never created
 */
static DvzVisual* _axis_mark_visual(DvzAxis* axis, uint32_t group)
{
    ANN(axis);
    return group == 0 ? axis->visual : group <= 2 ? axis->mark_extra[group - 1] : NULL;
}



/**
 * Hide every guide path visual of one axis.
 *
 * @param axis the axis
 */
void _axis_hide_guides(DvzAxis* axis)
{
    ANN(axis);
    DvzVisual* visuals[5] = {
        axis->visual, axis->grid_visual, axis->mark_extra[0], axis->mark_extra[1],
        axis->minor_grid_visual};
    for (uint32_t i = 0; i < 5; i++)
        if (visuals[i] != NULL)
            visuals[i]->visible = false;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Append one grid line through the plot rectangle at a data value of one axis.
 *
 * @param axis the axis
 * @param snapshot the panel frame snapshot
 * @param lines the grid batch
 * @param extent the panel controller extent
 * @param source_box the plot rectangle in source coordinates (x0, x1, y0, y1)
 * @param value the data value
 * @param width the line width in pixels, user scale included
 * @param color the line color
 */
static void _axis_append_grid_line(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, AxisLines* lines,
    const float extent[4], const float source_box[4], double value, float width,
    const uint8_t color[4])
{
    ANN(axis);
    ANN(snapshot);
    ANN(lines);
    float source_p = _axis_data_to_axis_visual(axis, value);
    source_p = _axis_snap_source_panzoom_pixel_center(
        axis, snapshot, extent, axis->dim, source_p, width);
    if (axis->dim == DVZ_DIM_X)
        _axis_append_line(
            snapshot, lines, source_p, source_box[2], source_p, source_box[3], 0.0f, width, color,
            false);
    else
        _axis_append_line(
            snapshot, lines, source_box[0], source_p, source_box[1], source_p, 0.0f, width, color,
            false);
}



/**
 * Append one minor grid line, skipping a plot edge the spine covers.
 *
 * @param axis the axis
 * @param snapshot the panel frame snapshot
 * @param lines the minor grid batch
 * @param extent the panel controller extent
 * @param source_box the plot rectangle in source coordinates (x0, x1, y0, y1)
 * @param value the minor tick data value
 * @param p the minor tick visual position
 * @param plot_min the plot edge at the low end, in visual coordinates
 * @param plot_max the plot edge at the high end, in visual coordinates
 * @param width the line width in pixels, user scale included
 */
static void _axis_append_minor_grid(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, AxisLines* lines,
    const float extent[4], const float source_box[4], double value, float p, float plot_min,
    float plot_max, float width)
{
    ANN(axis);
    bool boundary = fabsf(p - plot_min) <= 0.0001f || fabsf(p - plot_max) <= 0.0001f;
    if (axis->style.show_spine && boundary)
        return;
    _axis_append_grid_line(
        axis, snapshot, lines, extent, source_box, value, width, axis->style.minor_grid_color);
}



/**
 * Drop major and minor ticks outside one value interval, such as the valid piece of a secondary
 * axis whose converter is undefined elsewhere in view: margin ticks past the piece would land
 * next to the singular point.
 *
 * @param axis the axis
 * @param a first interval endpoint
 * @param b second interval endpoint
 */
static void _axis_keep_ticks_within(DvzAxis* axis, double a, double b)
{
    ANN(axis);
    const double lo = fmin(a, b), hi = fmax(a, b);
    const double tol = 1e-9 * fmax(fabs(hi - lo), 1e-300);
    uint32_t n = 0;
    for (uint32_t i = 0; i < axis->tick_count; i++)
        if (axis->ticks[i] >= lo - tol && axis->ticks[i] <= hi + tol)
            axis->ticks[n++] = axis->ticks[i];
    axis->tick_count = n;
    n = 0;
    for (uint32_t i = 0; i < axis->minor_tick_count; i++)
        if (axis->minor_ticks[i] >= lo - tol && axis->minor_ticks[i] <= hi + tol)
            axis->minor_ticks[n++] = axis->minor_ticks[i];
    axis->minor_tick_count = n;
    // The cached tick window no longer matches the arrays.
    axis->tick_cache_valid = false;
}



/**
 * Rebuild the guide path visuals backing one axis.
 *
 * Grid lines, ticks and the spine are two-point subpaths of stroked path visuals, so guides
 * share the data-line stroke, caps and GPU dashes. The grid visual draws in source coordinates
 * under the panel controller; mark visuals draw in fixed panel coordinates, one per dash group
 * (see _axis_mark_groups()).
 *
 * @param axis the axis
 */
void _axis_update_visual(DvzAxis* axis)
{
    ANN(axis);
    if (axis->visual == NULL || axis->grid_visual == NULL)
        return;

    AxisLines grid = {0};
    AxisLines minor_grid = {0};
    AxisLines marks[AXIS_MARK_ROLE_COUNT] = {{0}};
    const float stroke_user_scale = _axis_user_scale(axis);
    bool allocated = _axis_lines_alloc(&grid, stroke_user_scale);
    allocated = _axis_lines_alloc(&minor_grid, stroke_user_scale) && allocated;
    for (uint32_t g = 0; g < AXIS_MARK_ROLE_COUNT; g++)
        allocated = _axis_lines_alloc(&marks[g], stroke_user_scale) && allocated;
    uint32_t group[AXIS_MARK_ROLE_COUNT] = {0};
    uint32_t group_count = _axis_mark_groups(&axis->style, group);
    for (uint32_t g = 0; g < group_count; g++)
        allocated = allocated && _axis_mark_visual(axis, g) != NULL;
    if (!allocated)
    {
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        goto cleanup;
    }

    const float z = 0.0f;
    _axis_init(&axis->panel->axes[DVZ_DIM_X], axis->panel, DVZ_DIM_X);
    _axis_init(&axis->panel->axes[DVZ_DIM_Y], axis->panel, DVZ_DIM_Y);
    DvzPanelFrameResolved snapshot = {0};
    if (!_scene_panel_frame_snapshot(axis->panel, &snapshot))
    {
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        goto cleanup;
    }
    float x0 = snapshot.plot_view[0] + axis->panel->axes[DVZ_DIM_X].style.plot_margin_left;
    float x1 = snapshot.plot_view[1] - axis->panel->axes[DVZ_DIM_X].style.plot_margin_right;
    float y0 = snapshot.plot_view[2] + axis->panel->axes[DVZ_DIM_Y].style.plot_margin_bottom;
    float y1 = snapshot.plot_view[3] - axis->panel->axes[DVZ_DIM_Y].style.plot_margin_top;
    if (x1 <= x0)
    {
        x0 = -1.0f;
        x1 = +1.0f;
    }
    if (y1 <= y0)
    {
        y0 = -1.0f;
        y1 = +1.0f;
    }

    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    memcpy(extent, snapshot.controller_extent, sizeof(extent));
    float source_x0 = _axis_inverse_panzoom_coord(extent, 0, 1, -1.0f);
    float source_x1 = _axis_inverse_panzoom_coord(extent, 0, 1, +1.0f);
    float source_y0 = _axis_inverse_panzoom_coord(extent, 2, 3, -1.0f);
    float source_y1 = _axis_inverse_panzoom_coord(extent, 2, 3, +1.0f);
    float user_scale = _axis_user_scale(axis);

    // The snapshot holds the primary range; twin and secondary guides resolve their own.
    double visible_min = 0.0;
    double visible_max = 0.0;
    bool has_visible_domain = false;
    bool secondary_no_ticks = false;
    if (axis->role == 0)
    {
        const double* visible_domain =
            axis->dim == DVZ_DIM_X ? snapshot.visible_data_x : snapshot.visible_data_y;
        has_visible_domain =
            axis->dim == DVZ_DIM_X ? snapshot.has_valid_visible_x : snapshot.has_valid_visible_y;
        visible_min = visible_domain[0];
        visible_max = visible_domain[1];
    }
    else if (axis->role == DVZ_AXIS_ROLE_SECONDARY)
    {
        // The converter is undefined on part of the parent's visible range (1/x across 0, log
        // of a nonpositive value): ticks cover only the widest valid piece, away from the
        // singular points, and the spine and axis label stay. Say so once per transition.
        bool partial = false;
        const bool any = _axis_secondary_visible_ex(axis, &visible_min, &visible_max, &partial);
        const bool invalid = partial || !any;
        if (invalid && !axis->secondary_invalid)
            log_warn(
                "axis.secondary_invalid_range: the secondary axis converter is undefined on "
                "part of the visible range; ticks cover only its valid part");
        axis->secondary_invalid = invalid;
        // The parent has a range but no valid piece: a spine and axis label without ticks.
        secondary_no_ticks = !any && partial;
        has_visible_domain = any || secondary_no_ticks;
        if (!any)
        {
            visible_min = 0.0;
            visible_max = 1.0;
        }
    }
    else
        has_visible_domain = _axis_visible_domain(axis, &visible_min, &visible_max);
    if (!has_visible_domain)
    {
        if (axis->calendar_enabled)
        {
            axis->calendar_valid = false;
            axis->calendar_status = DVZ_CALENDAR_UNSUPPORTED;
            axis->tick_count = axis->minor_tick_count = 0;
        }
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        goto cleanup;
    }
    axis->measure_visible_valid = true;
    axis->measure_visible[0] = visible_min;
    axis->measure_visible[1] = visible_max;
    _axis_compute_ticks(axis);
    if (axis->calendar_enabled && !axis->calendar_valid)
    {
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        goto cleanup;
    }
    if (secondary_no_ticks)
    {
        axis->tick_count = 0;
        axis->minor_tick_count = 0;
    }
    else if (axis->role == DVZ_AXIS_ROLE_SECONDARY && axis->secondary_invalid)
        _axis_keep_ticks_within(axis, visible_min, visible_max);
    float plot_min = axis->dim == DVZ_DIM_X ? x0 : y0;
    float plot_max = axis->dim == DVZ_DIM_X ? x1 : y1;
    const float plot[4] = {x0, x1, y0, y1};
    const float source_box[4] = {source_x0, source_x1, source_y0, source_y1};
    // Outward ticks start on the snapped spine centre the spine below is drawn on.
    float tick_edge = 0.0f;
    float tick_origin = 0.0f;
    const bool spine_drawn =
        _axis_spine_geometry(axis, &snapshot, plot, user_scale, &tick_edge, &tick_origin);
    const float grid_width = axis->style.grid_width * user_scale;
    const float minor_grid_width = axis->style.minor_grid_width * user_scale;
    // Minor positions are walked for the minor ticks and for the minor grid; each draws only
    // when shown. An overflowing view has no minor positions, so neither draws.
    const bool show_minor_grid = axis->style.show_minor_grid && axis->minor_grid_visual != NULL;
    const bool walk_minors = axis->style.show_minor_ticks || show_minor_grid;

    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        float p = _axis_tick_visual_position(
            axis, axis->ticks[i], extent, plot_min, plot_max, visible_min, visible_max);
        if (!isfinite(p) || p < plot_min - 0.0001f || p > plot_max + 0.0001f)
            continue;
        bool boundary_grid = fabsf(p - plot_min) <= 0.0001f || fabsf(p - plot_max) <= 0.0001f;
        if (axis->style.show_grid && !(axis->style.show_spine && boundary_grid))
            _axis_append_grid_line(
                axis, &snapshot, &grid, extent, source_box, axis->ticks[i], grid_width,
                axis->style.grid_color);
    }

    AxisLines* major = &marks[group[AXIS_MARK_ROLE_MAJOR]];
    AxisLines* minor = &marks[group[AXIS_MARK_ROLE_MINOR]];
    AxisLines* spine = &marks[group[AXIS_MARK_ROLE_SPINE]];
    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        float p = _axis_tick_visual_position(
            axis, axis->ticks[i], extent, plot_min, plot_max, visible_min, visible_max);
        if (!isfinite(p) || p < plot_min - 0.0001f || p > plot_max + 0.0001f)
            continue;
        if (axis->style.show_major_ticks)
        {
            float len =
                _axis_tick_length(axis, &snapshot, axis->style.major_tick_length * user_scale);
            _axis_append_tick(
                axis, &snapshot, major, p, tick_edge, tick_origin, z, len,
                axis->style.major_tick_direction, axis->style.major_tick_color,
                axis->style.major_tick_width * user_scale);
        }
        // Resolved minor ticks are drawn below; otherwise linear axes subdivide.
        if (walk_minors && i + 1 < axis->tick_count &&
            !axis->minor_ticks_resolved && _axis_tick_scale(axis) == NULL)
        {
            uint32_t minor_count = _axis_minor_count(axis);
            float len =
                _axis_tick_length(axis, &snapshot, axis->style.minor_tick_length * user_scale);
            double delta = (axis->ticks[i + 1] - axis->ticks[i]) / (double)(minor_count + 1);
            for (uint32_t j = 1; j <= minor_count; j++)
            {
                double value = axis->ticks[i] + (double)j * delta;
                float mp = _axis_tick_visual_position(
                    axis, value, extent, plot_min, plot_max, visible_min, visible_max);
                if (!isfinite(mp) || mp < plot_min - 0.0001f || mp > plot_max + 0.0001f)
                    continue;
                if (axis->style.show_minor_ticks)
                    _axis_append_tick(
                        axis, &snapshot, minor, mp, tick_edge, tick_origin, z, len,
                        axis->style.minor_tick_direction, axis->style.minor_tick_color,
                        axis->style.minor_tick_width * user_scale);
                if (show_minor_grid)
                    _axis_append_minor_grid(
                        axis, &snapshot, &minor_grid, extent, source_box, value, mp, plot_min,
                        plot_max, minor_grid_width);
            }
        }
    }
    if (walk_minors && axis->minor_ticks_resolved)
    {
        float len =
            _axis_tick_length(axis, &snapshot, axis->style.minor_tick_length * user_scale);
        for (uint32_t i = 0; i < axis->minor_tick_count; i++)
        {
            float mp = _axis_tick_visual_position(
                axis, axis->minor_ticks[i], extent, plot_min, plot_max, visible_min,
                visible_max);
            if (!isfinite(mp) || mp < plot_min - 0.0001f || mp > plot_max + 0.0001f)
                continue;
            if (axis->style.show_minor_ticks)
                _axis_append_tick(
                    axis, &snapshot, minor, mp, tick_edge, tick_origin, z, len,
                    axis->style.minor_tick_direction, axis->style.minor_tick_color,
                    axis->style.minor_tick_width * user_scale);
            if (show_minor_grid)
                _axis_append_minor_grid(
                    axis, &snapshot, &minor_grid, extent, source_box, axis->minor_ticks[i], mp,
                    plot_min, plot_max, minor_grid_width);
        }
    }

    // The spine lies just outside the plot rectangle, so data on an axis limit stays visible.
    // When X and Y spines show, the X spine extends under the Y spine of each side to close the
    // corners.
    if (spine_drawn)
    {
        float width = axis->style.spine_width * user_scale;
        if (axis->dim == DVZ_DIM_X)
        {
            float y = tick_origin;
            float x_start = x0;
            float x_end = x1;
            (void)_axis_side_spine_outer(
                axis, &snapshot, DVZ_AXIS_SIDE_LEFT, x0, user_scale, &x_start);
            (void)_axis_side_spine_outer(
                axis, &snapshot, DVZ_AXIS_SIDE_RIGHT, x1, user_scale, &x_end);
            _axis_append_line(
                &snapshot, spine, x_start, y, x_end, y, z, width, axis->style.spine_color, false);
        }
        else
        {
            _axis_append_line(
                &snapshot, spine, tick_origin, y0, tick_origin, y1, z, width,
                axis->style.spine_color, false);
        }
    }

    // Mirror marks and spine on the opposite side: the same committed tick array, the axis's
    // own major tick and spine styles, no labels, grid or ticks of their own.
    if (axis->mirror_parts != 0 && axis->role == 0 &&
        _scene_panel_axis_on_side(axis->panel, _axis_opposite_side(axis)) == NULL)
    {
        const bool mirror_far = !_axis_far_side(axis);
        float m_edge = 0.0f;
        float m_origin = 0.0f;
        const bool m_spine = _axis_spine_geometry_side(
            axis, &snapshot, plot, user_scale, mirror_far, &m_edge, &m_origin);
        if ((axis->mirror_parts & DVZ_AXIS_MIRROR_MAJOR_MARKS) && axis->style.show_major_ticks)
        {
            float len =
                _axis_tick_length(axis, &snapshot, axis->style.major_tick_length * user_scale);
            for (uint32_t i = 0; i < axis->tick_count; i++)
            {
                float p = _axis_tick_visual_position(
                    axis, axis->ticks[i], extent, plot_min, plot_max, visible_min, visible_max);
                if (!isfinite(p) || p < plot_min - 0.0001f || p > plot_max + 0.0001f)
                    continue;
                _axis_append_tick_side(
                    axis, &snapshot, major, p, m_edge, m_origin, z, len,
                    axis->style.major_tick_direction, axis->style.major_tick_color,
                    axis->style.major_tick_width * user_scale, mirror_far);
            }
        }
        if ((axis->mirror_parts & DVZ_AXIS_MIRROR_SPINE) && m_spine)
        {
            float width = axis->style.spine_width * user_scale;
            if (axis->dim == DVZ_DIM_X)
            {
                float x_start = x0;
                float x_end = x1;
                (void)_axis_side_spine_outer(
                    axis, &snapshot, DVZ_AXIS_SIDE_LEFT, x0, user_scale, &x_start);
                (void)_axis_side_spine_outer(
                    axis, &snapshot, DVZ_AXIS_SIDE_RIGHT, x1, user_scale, &x_end);
                _axis_append_line(
                    &snapshot, spine, x_start, m_origin, x_end, m_origin, z, width,
                    axis->style.spine_color, false);
            }
            else
                _axis_append_line(
                    &snapshot, spine, m_origin, y0, m_origin, y1, z, width,
                    axis->style.spine_color, false);
        }
    }

    // Visibility and alpha policy per guide visual; unused mark visuals stay hidden.
    DvzGeneratedVisualPolicy marks_policy =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_MARKS);
    DvzAlphaMode marks_alpha_mode = _scene_generated_visual_alpha_mode(
        &marks_policy, _axis_marks_style_min_alpha(&axis->style));
    uint32_t mark_points = 0;
    for (uint32_t g = 0; g < AXIS_MARK_ROLE_COUNT; g++)
    {
        DvzVisual* visual = _axis_mark_visual(axis, g);
        if (visual == NULL)
            continue;
        bool used = g < group_count && marks[g].count > 0;
        visual->visible = axis->enabled && used;
        mark_points += used ? marks[g].count : 0;
        if (!used)
            continue;
        if (visual->alpha_mode != marks_alpha_mode)
            (void)dvz_visual_set_alpha_mode(visual, marks_alpha_mode);
        // Every role of a group has the same resolved dash: take the first one's record.
        const DvzStrokeDash* dash = &axis->style.spine_dash;
        if (group[AXIS_MARK_ROLE_MAJOR] == g)
            dash = &axis->style.major_tick_dash;
        else if (group[AXIS_MARK_ROLE_MINOR] == g)
            dash = &axis->style.minor_tick_dash;
        _axis_lines_upload(visual, &marks[g], dash);
    }
    axis->grid_visual->visible = axis->enabled && grid.count > 0;
    DvzGeneratedVisualPolicy grid_policy =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID);
    DvzAlphaMode grid_alpha_mode =
        _scene_generated_visual_alpha_mode(&grid_policy, axis->style.grid_color[3]);
    if (axis->grid_visual->alpha_mode != grid_alpha_mode)
        (void)dvz_visual_set_alpha_mode(axis->grid_visual, grid_alpha_mode);
    if (grid.count > 0)
        _axis_lines_upload(axis->grid_visual, &grid, &axis->style.grid_dash);
    if (axis->minor_grid_visual != NULL)
    {
        DvzVisual* mg = axis->minor_grid_visual;
        mg->visible = axis->enabled && minor_grid.count > 0;
        DvzAlphaMode mg_alpha_mode =
            _scene_generated_visual_alpha_mode(&grid_policy, axis->style.minor_grid_color[3]);
        if (mg->alpha_mode != mg_alpha_mode)
            (void)dvz_visual_set_alpha_mode(mg, mg_alpha_mode);
        if (minor_grid.count > 0)
            _axis_lines_upload(mg, &minor_grid, &axis->style.minor_grid_dash);
    }

    if (mark_points == 0 && grid.count == 0 && minor_grid.count == 0 && axis->label[0] == '\0')
        _axis_hide_text(axis);
    else
        _axis_update_text(axis, &snapshot, x0, x1, y0, y1, visible_min, visible_max);
    axis->dirty = false;

cleanup:
    _axis_lines_free(&grid);
    _axis_lines_free(&minor_grid);
    for (uint32_t g = 0; g < AXIS_MARK_ROLE_COUNT; g++)
        _axis_lines_free(&marks[g]);
}



/**
 * Lay out both axes of one panel on its current plot rectangle.
 *
 * While navigation holds the grid bands, an axis whose ticks all leave the view keeps its last
 * measurement instead of the larger estimate used for unmeasured text.
 *
 * @param panel the panel
 */
static void _axis_update_panel_axes(DvzPanel* panel)
{
    ANN(panel);
    DvzAxis* axes[4] = {0};
    uint32_t count = _scene_panel_axis_list(panel, axes);
    for (uint32_t i = 0; i < count; i++)
    {
        DvzAxis* axis = axes[i];
        if (axis->panel == NULL || axis->visual == NULL || axis->grid_visual == NULL)
            continue;
        const bool keep = panel->align_budget_valid && axis->enabled && axis->measure_valid &&
                          axis->style.show_tick_labels;
        const float measured[4] = {
            axis->measure_tick_label_px, axis->measure_label_px, axis->measure_overhang_lo_px,
            axis->measure_overhang_hi_px};
        _axis_update_visual(axis);
        if (keep && !axis->measure_valid)
        {
            axis->measure_valid = true;
            axis->measure_tick_label_px = measured[0];
            axis->measure_label_px = measured[1];
            axis->measure_overhang_lo_px = measured[2];
            axis->measure_overhang_hi_px = measured[3];
        }
    }
}



/**
 * Lay out and measure the axes of every panel of an aligned grid.
 *
 * @param grid the aligned grid
 */
static void _axis_align_grid_pass(DvzGrid* grid)
{
    ANN(grid);
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzPanel* panel = grid->panels[pi].panel;
        if (panel == NULL || panel->figure != grid->figure || panel->grid != grid)
            continue;
        _axis_update_panel_axes(panel);
        // Polar axes replace the Cartesian axes of a projected panel: their label bands join
        // the natural measure in this frame, not one frame later.
        _scene_panel_polar_prepare(panel);
        _scene_panel_measure_natural(panel);
    }
}



/**
 * Resolve one aligned grid for this frame.
 *
 * Order: measure guide text on the current rectangles, align the row/column bands and size the
 * cells (fixed plot aspect applies in panel geometry), lay axes out again on the final plot
 * rectangles, then grow once if the new labels no longer fit. At most three axis layouts per
 * panel per frame. During navigation the bands are held and tick labels are fitted to them first
 * (_scene_grid_align_begin(), _axis_compute_ticks()).
 *
 * @param grid the aligned grid
 */
static void _axis_align_grid(DvzGrid* grid)
{
    ANN(grid);
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzPanel* panel = grid->panels[pi].panel;
        if (panel == NULL || panel->figure != grid->figure || panel->grid != grid)
            continue;
        // Colorbar and legend bands are refreshed later in the frame for other panels; an
        // aligned band must include them before it is solved.
        _scene_panel_refresh_colorbar_reserve(panel);
        _scene_panel_refresh_legend_reserve(panel);
        _scene_panel_refresh_axis_reserve(panel);
    }
    _scene_grid_align_begin(grid);
    _axis_align_grid_pass(grid);
    bool moving = _scene_grid_align_moving(grid);
    _scene_grid_align_solve(grid, !moving, false);
    _axis_align_grid_pass(grid);
    if (_scene_grid_align_check(grid))
    {
        _scene_grid_align_solve(grid, false, true);
        _axis_align_grid_pass(grid);
        (void)_scene_grid_align_check(grid);
    }
}



/**
 * Hold the previous frame's guide space during native panzoom navigation, outside aligned grids.
 * New measurements can grow it. Reset, resize and authored edits release it. Aligned grids hold
 * their shared bands instead (_scene_grid_align_begin()).
 *
 * @param panel panel about to lay out its axes
 */
static void _axis_begin_pan_layout(DvzPanel* panel)
{
    DvzPanReserve* saved = &panel->pan_reserve;
    const DvzFigure* figure = panel->figure;
    const bool aligned = _scene_panel_is_aligned(panel);
    if (aligned || saved->aligned || !_scene_panel_panzoom_active(panel) ||
        saved->width != figure->width || saved->height != figure->height ||
        saved->scale != figure->user_scale)
        saved->floor = (DvzPanelReserve){0};
    else
        saved->floor = panel->axis_reserve;

    saved->aligned = aligned;
    saved->width = figure->width;
    saved->height = figure->height;
    saved->scale = figure->user_scale;
}



/**
 * Rebuild all enabled panel axis visuals before FramePlan emission.
 *
 * Panels of aligned grids are resolved grid by grid after the other panels.
 *
 * @param figure the figure
 */
void _scene_prepare_axis_visuals(DvzFigure* figure)
{
    if (figure == NULL)
        return;
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        DvzPanel* panel = &figure->panels[pi];
        if (panel->figure != figure)
            continue;
        _scene_panel_check_grid_paint(panel);
        _scene_panel_prepare_infinite_lines(panel);
        _axis_begin_pan_layout(panel);
        // Aligned grid panels are laid out with their grid below.
        if (_scene_panel_is_aligned(panel))
            continue;
        _scene_panel_refresh_axis_reserve(panel);
        for (uint32_t pass = 0; pass < 2; pass++)
        {
            _axis_update_panel_axes(panel);
            if (pass == 0)
                _scene_panel_refresh_axis_reserve(panel);
        }
    }
    for (uint32_t gi = 0; gi < figure->grid_count; gi++)
    {
        DvzGrid* grid = &figure->grids[gi];
        if (grid->figure == figure && _scene_grid_is_aligned(grid))
            _axis_align_grid(grid);
    }
}



/**
 * Create one guide path visual and attach it to its panel with a generated role.
 *
 * Guides are exact stroked paths with butt caps: the line mode is pinned to STROKED so a guide
 * never switches representation.
 *
 * @param panel the panel
 * @param role the generated role
 * @return the visual, or NULL
 */
DvzVisual* _axis_guide_path(DvzPanel* panel, DvzGeneratedVisualRole role)
{
    ANN(panel);
    if (panel->figure == NULL || panel->figure->scene == NULL)
        return NULL;
    DvzVisual* visual = dvz_path(panel->figure->scene, 0);
    if (visual == NULL)
        return NULL;
    DvzGeneratedVisualPolicy policy = _scene_generated_visual_policy(role);
    if (_scene_generated_visual_apply_defaults(visual, &policy, 255) != 0 ||
        dvz_path_set_line_mode(visual, DVZ_PATH_LINE_STROKED) != DVZ_OK ||
        dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return NULL;
    visual->visible = false;
    if (_scene_panel_add_generated_visual(panel, visual, role, 0) != 0)
        return NULL;
    return visual;
}



/**
 * Create the mark path visuals the current dash groups need, and the minor grid visual.
 *
 * @param axis the axis, with its first mark visual created
 * @return whether every needed visual exists
 */
bool _axis_ensure_mark_visuals(DvzAxis* axis)
{
    ANN(axis);
    if (axis->panel == NULL || axis->visual == NULL)
        return false;
    uint32_t group[AXIS_MARK_ROLE_COUNT] = {0};
    uint32_t count = _axis_mark_groups(&axis->style, group);
    for (uint32_t g = 1; g < count; g++)
    {
        if (axis->mark_extra[g - 1] != NULL)
            continue;
        axis->mark_extra[g - 1] = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_MARKS);
        if (axis->mark_extra[g - 1] == NULL)
            return false;
    }
    // The minor grid has its own color, width and dash, so it gets its own grid path visual.
    if (axis->style.show_minor_grid && axis->minor_grid_visual == NULL)
    {
        axis->minor_grid_visual = _axis_guide_path(axis->panel, DVZ_GENERATED_VISUAL_AXIS_GRID);
        if (axis->minor_grid_visual == NULL)
            return false;
    }
    // Grid visuals created here or by the caller take the axis grid placement.
    (void)_scene_axis_grid_paint_sync(axis);
    return true;
}
