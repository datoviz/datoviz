/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene axis text realization                                                                  */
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
#include "_scene.h"
#include "annotation/axes3d_internal.h"
#include "annotation/text_internal.h"
#include "annotation/text_visual_bridge.h"
#include "axis_internal.h"
#include "axis_labels_internal.h"
#include "core/generated_visual_policy.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static float _axis_text_plot_clip_to_fixed(float value, float plot_min, float plot_max)
{
    return plot_min + 0.5f * (value + 1.0f) * (plot_max - plot_min);
}


static float _axis_text_tick_visual_position(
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
        return _axis_text_plot_clip_to_fixed(plot_clip, plot_min, plot_max);
    }
    return _axis_scaled_data_to_visual(
        axis, value, visible_min, visible_max, plot_min, plot_max);
}


static void _axis_text_visual_to_pixels(
    const DvzPanelFrameResolved* snapshot, float visual_x, float visual_y, float* out_x,
    float* out_y)
{
    ANN(snapshot);
    ANN(out_x);
    ANN(out_y);
    *out_x = 0.5f * (visual_x + 1.0f) * snapshot->panel_px.width;
    *out_y = 0.5f * (1.0f - visual_y) * snapshot->panel_px.height;
}


/**
 * Apply the axis text renderer to the derived text visual.
 *
 * @param axis the axis
 * @return whether the renderer was applied
 */
static bool _axis_apply_text_renderer(DvzAxis* axis)
{
    ANN(axis);
    if (axis->text_visual == NULL)
        return true;
    return _scene_adornment_text_visual_set_renderer(
               axis->text_visual, axis->style.text_renderer) == 0;
}


/**
 * Return whether two axis text layouts are byte-identical.
 *
 * @param axis the axis
 * @param count text item count
 * @param labels text labels
 * @param positions text positions
 * @param anchors text anchors
 * @param sizes text sizes
 * @param colors text colors
 * @param angles text angles
 * @return whether the cached layout matches
 */
static bool _axis_text_cache_matches(
    const DvzAxis* axis, uint32_t count, char labels[][DVZ_SCENE_LABEL_SIZE],
    float positions[][3], float anchors[][2], float* sizes, uint8_t colors[][4],
    float* angles)
{
    ANN(axis);
    if (axis->text_count != count)
        return false;
    for (uint32_t i = 0; i < count; i++)
    {
        if (strcmp(axis->text_labels[i], labels[i]) != 0)
            return false;
        for (uint32_t j = 0; j < 3; j++)
        {
            if (fabsf(axis->text_positions[i][j] - positions[i][j]) > 1e-5f)
                return false;
        }
        for (uint32_t j = 0; j < 2; j++)
        {
            if (fabsf(axis->text_anchors[i][j] - anchors[i][j]) > 1e-5f)
                return false;
        }
        if (fabsf(axis->text_sizes[i] - sizes[i]) > 1e-5f)
            return false;
        if (memcmp(axis->text_colors[i], colors[i], 4) != 0)
            return false;
        if (fabsf(axis->text_angles[i] - angles[i]) > 1e-5f)
            return false;
    }
    return true;
}


/**
 * Store a successfully emitted axis text layout in the axis cache.
 *
 * @param axis the axis
 * @param count text item count
 * @param labels text labels
 * @param positions text positions
 * @param anchors text anchors
 * @param sizes text sizes
 * @param colors text colors
 * @param angles text angles
 */
static void _axis_text_cache_store(
    DvzAxis* axis, uint32_t count, char labels[][DVZ_SCENE_LABEL_SIZE],
    float positions[][3], float anchors[][2], float* sizes, uint8_t colors[][4],
    float* angles)
{
    ANN(axis);
    axis->text_count = count;
    for (uint32_t i = 0; i < count; i++)
    {
        dvz_strlcpy(axis->text_labels[i], labels[i], sizeof(axis->text_labels[i]));
        for (uint32_t j = 0; j < 3; j++)
            axis->text_positions[i][j] = positions[i][j];
        for (uint32_t j = 0; j < 2; j++)
            axis->text_anchors[i][j] = anchors[i][j];
        axis->text_sizes[i] = sizes[i];
        for (uint32_t j = 0; j < 4; j++)
            axis->text_colors[i][j] = colors[i][j];
        axis->text_angles[i] = angles[i];
    }
}


/**
 * Hide the derived text visual for an axis.
 *
 * @param axis the axis
 */
void _axis_hide_text(DvzAxis* axis)
{
    ANN(axis);
    axis->text_count = 0;
    memset(axis->text_box_valid, 0, sizeof(axis->text_box_valid));
    memset(axis->text_tick_valid, 0, sizeof(axis->text_tick_valid));
    axis->rotated_extent_valid = false;
    axis->measure_valid = false;
    axis->measure_overhang_lo_px = axis->measure_overhang_hi_px = 0.0f;
    axis->column_valid = false;
    if (axis->text_visual != NULL)
    {
        if (axis->text_visual->visible)
            dvz_visual_set_visible(axis->text_visual, false);
        _text_visual_hide_glyphs(axis->text_visual);
    }
}


/**
 * Ensure one derived screen-space text visual exists for an axis.
 *
 * @param axis the axis
 * @return whether the text visual exists
 */
static bool _axis_ensure_text_visual(DvzAxis* axis)
{
    ANN(axis);
    if (axis->text_visual != NULL)
        return true;
    if (axis->panel == NULL || axis->panel->figure == NULL || axis->panel->figure->scene == NULL)
        return false;
    axis->text_visual =
        _scene_adornment_text_visual(axis->panel->figure->scene, axis->style.text_renderer);
    if (axis->text_visual == NULL)
        return false;
    axis->text_visual->visible = false;
    DvzGeneratedVisualPolicy policy =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_TEXT);
    if (_scene_generated_visual_apply_defaults(axis->text_visual, &policy, 255) != 0)
        return false;
    if (_scene_panel_add_generated_visual(
            axis->panel, axis->text_visual, DVZ_GENERATED_VISUAL_AXIS_TEXT, 0) != 0)
    {
        axis->text_visual = NULL;
        return false;
    }
    return true;
}


/**
 * Append one text item to axis text layout arrays.
 *
 * @param count current text item count
 * @param labels text labels
 * @param strings string pointer table
 * @param positions text positions
 * @param anchors text anchors
 * @param sizes text sizes
 * @param colors text colors
 * @param angles text angles
 * @param label item label
 * @param x item x coordinate in pixels
 * @param y item y coordinate in pixels
 * @param anchor_x text anchor x
 * @param anchor_y text anchor y
 * @param size text size in pixels
 * @param color text color
 * @param angle text angle in radians
 */
static void _axis_append_text_item(
    uint32_t* count, char labels[][DVZ_SCENE_LABEL_SIZE], const char** strings,
    float positions[][3], float anchors[][2], float* sizes, uint8_t colors[][4], float* angles,
    const char* label, float x, float y, float anchor_x, float anchor_y, float size,
    const uint8_t color[4], float angle)
{
    ANN(count);
    ANN(labels);
    ANN(strings);
    ANN(positions);
    ANN(anchors);
    ANN(sizes);
    ANN(colors);
    ANN(angles);
    ANN(label);
    ANN(color);
    if (*count >= DVZ_SCENE_MAX_AXIS_TEXTS)
        return;
    uint32_t i = (*count)++;
    dvz_strlcpy(labels[i], label, DVZ_SCENE_LABEL_SIZE);
    strings[i] = labels[i];
    positions[i][0] = x;
    positions[i][1] = y;
    positions[i][2] = 0.0f;
    anchors[i][0] = anchor_x;
    anchors[i][1] = anchor_y;
    sizes[i] = size;
    for (uint32_t j = 0; j < 4; j++)
        colors[i][j] = color[j];
    angles[i] = angle;
}


/**
 * Return a positive axis text size, falling back to the built-in default.
 *
 * @param value configured size in logical pixels
 * @param fallback fallback size in logical pixels
 * @return resolved size in logical pixels
 */
/**
 * Return the color of the tick labels of one axis.
 *
 * @param axis the axis
 * @return the explicit tick-label color, or the major tick color by default
 */
static const uint8_t* _axis_text_tick_label_color(const DvzAxis* axis)
{
    ANN(axis);
    return axis->style.has_tick_label_color ? axis->style.tick_label_color
                                            : axis->style.major_tick_color;
}



/**
 * Return the color of the offset text of one axis.
 *
 * Like Matplotlib's offset text, it follows an explicit tick-label color; by default it keeps
 * the spine color.
 *
 * @param axis the axis
 * @return the explicit tick-label color, or the spine color by default
 */
static const uint8_t* _axis_text_offset_color(const DvzAxis* axis)
{
    ANN(axis);
    return axis->style.has_tick_label_color ? axis->style.tick_label_color
                                            : axis->style.spine_color;
}



/**
 * Return the color of the axis label of one axis.
 *
 * @param axis the axis
 * @return the explicit axis-label color, or the spine color by default
 */
static const uint8_t* _axis_text_axis_label_color(const DvzAxis* axis)
{
    ANN(axis);
    return axis->style.has_axis_label_color ? axis->style.axis_label_color
                                            : axis->style.spine_color;
}



static float _axis_text_size(float value, float fallback)
{
    return value > 0.0f && isfinite(value) ? value : fallback;
}


static float _axis_text_user_scale(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->panel == NULL || axis->panel->figure == NULL)
        return 1.0f;
    return _scene_scale_or_one(axis->panel->figure->user_scale);
}


static float _axis_text_tick_gap(const DvzAxis* axis)
{
    ANN(axis);
    float gap = axis->style.tick_gap_px > 0.0f && isfinite(axis->style.tick_gap_px) ?
                    axis->style.tick_gap_px :
                    AXIS_TEXT_TICK_GAP;
    return gap * _axis_text_user_scale(axis);
}


/**
 * Return the distance from the plot edge to the tick-label line, in scaled pixels.
 *
 * Tick labels sit the tick gap past the drawn spine and outward ticks, as in Matplotlib.
 *
 * @param axis the axis
 * @param marks drawn outward mark extent in scaled pixels (_axis_mark_outward_drawn_px())
 * @return tick-label offset in pixels
 */
static float _axis_text_tick_offset(const DvzAxis* axis, float marks)
{
    ANN(axis);
    return _axis_text_tick_gap(axis) + marks;
}


static float _axis_text_label_gap(const DvzAxis* axis)
{
    ANN(axis);
    float gap = axis->style.label_gap_px > 0.0f && isfinite(axis->style.label_gap_px) ?
                    axis->style.label_gap_px :
                    AXIS_TEXT_LABEL_GAP;
    return gap * _axis_text_user_scale(axis);
}


/**
 * Return whether one axis lays out rotated tick labels.
 *
 * @param axis the axis
 * @return whether the X axis has a nonzero tick-label angle
 */
static bool _axis_text_rotated(const DvzAxis* axis)
{
    ANN(axis);
    return axis->dim == DVZ_DIM_X && axis->style.tick_label_angle != 0.0f &&
           isfinite(axis->style.tick_label_angle);
}


/**
 * Return the across-axis anchor fraction of the rotated Y label and offset text.
 *
 * Measured (aligned) panels put the text's inner edge on the label offset, so it starts
 * label_gap outside the measured tick-label column and ends inside the measured band. The
 * estimated layout keeps the text centred on the offset.
 *
 * @param axis the Y axis
 * @return 1 for the inner edge, 0.5 for the centre
 */
static float _axis_text_y_label_anchor(const DvzAxis* axis)
{
    ANN(axis);
    // The rotated text reads upwards: its bottom faces right, its top faces left.
    if (!axis->measure_valid)
        return 0.5f;
    return _axis_far_side(axis) ? 0.0f : 1.0f;
}



/**
 * Return the distance from the plot edge to the axis label and offset text, in scaled pixels.
 *
 * @param axis the axis
 * @param marks drawn outward mark extent in scaled pixels (_axis_mark_outward_drawn_px())
 * @return label offset in pixels
 */
static float _axis_text_label_offset(const DvzAxis* axis, float marks)
{
    ANN(axis);
    float label_gap = _axis_text_label_gap(axis);
    // Without tick labels, the axis label follows the outward ticks and spine directly.
    if (!axis->style.show_tick_labels || axis->tick_count == 0)
        return marks + label_gap;
    float tick_gap = _axis_text_tick_offset(axis, marks);
    float tick_size =
        _axis_text_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE) *
        _axis_text_user_scale(axis);
    // Aligned grids place the axis label just outside the measured tick-label column or row.
    if (axis->measure_valid)
        return tick_gap + axis->measure_tick_label_px * _axis_text_user_scale(axis) + label_gap;
    if (axis->dim == DVZ_DIM_X)
    {
        // Rotated tick labels push the axis label below their tallest rotated box.
        if (_axis_text_rotated(axis) && axis->rotated_extent_valid)
            tick_size = axis->rotated_label_height_px * _axis_text_user_scale(axis);
        return tick_gap + tick_size + label_gap;
    }
    // Other Y labels are centred on the estimate, moved out when the measured tick-label column
    // is wider so the label's inner edge stays label_gap outside the column.
    float offset = tick_gap + 2.25f * tick_size + label_gap;
    if (axis->column_valid)
        offset = fmaxf(
            offset, tick_gap +
                        (axis->column_tick_label_px + 0.5f * axis->column_label_px) *
                            _axis_text_user_scale(axis) +
                        label_gap);
    return offset;
}



/**
 * Measure one axis text string with the font and atlas of the axis text visual.
 *
 * @param axis the axis, with its text visual and renderer ready
 * @param text the string
 * @param size text size in logical pixels
 * @param spec_size atlas size the text visual selects
 * @param out_w output width in unscaled logical pixels
 * @param out_h output height in unscaled logical pixels
 * @return whether the string was measured
 */
static bool _axis_text_measure(
    const DvzAxis* axis, const char* text, float size, float spec_size, float* out_w, float* out_h)
{
    ANN(axis);
    ANN(out_w);
    ANN(out_h);
    *out_w = 0.0f;
    *out_h = 0.0f;
    if (text == NULL || text[0] == '\0' || axis->text_visual == NULL)
        return false;
    // Only the axis label itself carries the label markup; tick and offset labels stay plain.
    uint32_t markup = text == axis->label ? axis->label_markup : DVZ_TEXT_MARKUP_PLAIN;
    return _text_visual_measure_markup(
        axis->panel->figure, axis->text_visual, text, markup, size, spec_size, out_w, out_h);
}


/**
 * Reserve a separate lane when an endpoint label could cover an offset or exponent.
 *
 * @param axis owning axis
 * @param offset_label formatted offset, or NULL
 * @param spec_size atlas size
 * @return displacement in logical pixels
 */
static float _axis_offset_lane(const DvzAxis* axis, const char* offset_label, float spec_size)
{
    if (axis->label_position == DVZ_GUIDE_LABEL_POSITION_CENTRE || axis->label[0] == '\0' ||
        offset_label == NULL || offset_label[0] == '\0')
        return 0.0f;
    float size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
    float w = 0.0f, h = 0.0f;
    float height = _axis_text_measure(axis, offset_label, size, spec_size, &w, &h) ? h : size;
    return height + _axis_text_label_gap(axis) / _axis_text_user_scale(axis);
}



/**
 * Return the combined thickness of the axis label and offset text.
 *
 * @param axis the axis, with its text visual and renderer ready
 * @param offset_label offset text, or NULL
 * @param spec_size atlas size the text visual selects
 * @return thickness in unscaled logical pixels, 0 without label or offset text
 */
static float
_axis_text_label_thickness(const DvzAxis* axis, const char* offset_label, float spec_size)
{
    ANN(axis);
    float label_size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
    float thickness = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    if (axis->label[0] != '\0')
    {
        thickness =
            _axis_text_measure(axis, axis->label, label_size, spec_size, &w, &h) ? h : label_size;
        if (axis->label_position != DVZ_GUIDE_LABEL_POSITION_CENTRE)
        {
            DvzTextLineBox box = {0};
            if (_text_visual_measure_line_box_markup(
                    axis->panel->figure, axis->text_visual, axis->label, axis->label_markup,
                    label_size, spec_size, &box))
                thickness = fmaxf(thickness, box.ascent + box.descent);
        }
    }
    float lane = _axis_offset_lane(axis, offset_label, spec_size);
    if (lane > 0.0f)
        return thickness + lane;
    if (offset_label != NULL && offset_label[0] != '\0')
        thickness = fmaxf(
            thickness, _axis_text_measure(axis, offset_label, label_size, spec_size, &w, &h)
                           ? h
                           : label_size);
    return thickness;
}



/**
 * Measure one tick label's text box, as Matplotlib lays out tick labels.
 *
 * The box has the advance width and spans the ink of the label and of "lp" vertically, so tick
 * labels align on their glyphs rather than on the font's typographic box, which can sit well
 * above the glyphs (Source Sans 3 has a 1 em ascender for 0.65 em digits). Without font
 * metrics (bitmap text), the layout box stands in for the text box, with its bottom on the
 * baseline.
 *
 * @param axis the axis, with its text visual and renderer ready
 * @param text the label
 * @param size text size in logical pixels
 * @param spec_size atlas size the text visual selects
 * @param out_box output box in unscaled logical pixels
 * @return whether the label was measured
 */
static bool _axis_text_label_box(
    const DvzAxis* axis, const char* text, float size, float spec_size, DvzTextLineBox* out_box)
{
    ANN(axis);
    ANN(out_box);
    *out_box = (DvzTextLineBox){0};
    if (text == NULL || text[0] == '\0' || axis->text_visual == NULL)
        return false;
    if (_text_visual_measure_line_box(
            axis->panel->figure, axis->text_visual, text, size, spec_size, out_box))
        return true;
    float w = 0.0f;
    float h = 0.0f;
    if (!_axis_text_measure(axis, text, size, spec_size, &w, &h))
        return false;
    out_box->layout_width = w;
    out_box->layout_height = h;
    out_box->baseline = h;
    out_box->ascent = h;
    return true;
}



/**
 * Return the text anchor, relative to the layout box, of one point of a tick label's text box.
 *
 * @param box the measured text box
 * @param fraction_x horizontal fraction of the box (0 left, 0.5 centre, 1 right)
 * @param below_baseline point offset below the baseline in unscaled logical pixels
 * @param out_anchor output anchor as fractions of the layout box (0, 0 is its top-left)
 */
static void _axis_text_box_anchor(
    const DvzTextLineBox* box, float fraction_x, float below_baseline, float out_anchor[2])
{
    ANN(box);
    ANN(out_anchor);
    out_anchor[0] = fraction_x;
    out_anchor[1] = (box->baseline + below_baseline) / box->layout_height;
}



/**
 * Return the horizontal fraction of the tick-label box placed on the tick.
 *
 * @param anchor the tick-label anchor
 * @return 0 for left, 0.5 for centre, 1 for right
 */
static float _axis_text_anchor_fraction(DvzAxisTickLabelAnchor anchor)
{
    switch (anchor)
    {
    case DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT:
        return 0.0f;
    case DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT:
        return 1.0f;
    default:
        return 0.5f;
    }
}


/**
 * Return whether any tick label of one axis may become an end label during navigation.
 *
 * @param axis the axis
 * @return whether the panel has a panzoom or an externally navigated aligned grid
 */
static bool _axis_text_navigating(const DvzAxis* axis)
{
    ANN(axis);
    return axis->panel->panzoom != NULL ||
           (axis->panel->navigation_reserve && _scene_panel_is_aligned(axis->panel));
}



/**
 * Return whether two neighbouring tick labels of one axis clear each other.
 *
 * Labels share one angle, so two boxes are apart exactly when they are apart along the text or
 * across it.
 *
 * @param a first label: box centre x, y and unrotated width, height, in pixels (y down)
 * @param b second label
 * @param angle text angle in radians, counter-clockwise positive
 * @param x whether the labels follow an X axis
 * @param gap required clearance measured along the axis
 * @return whether the labels are at least the gap apart
 */
static bool
_axis_text_boxes_clear(const float a[4], const float b[4], float angle, bool x, float gap)
{
    ANN(a);
    ANN(b);
    const float eps = 0.01f;
    const float c = cosf(angle);
    const float s = sinf(angle);
    const float dx = b[0] - a[0];
    const float dy = b[1] - a[1];
    const float along = fabsf(c * dx - s * dy) - 0.5f * (a[2] + b[2]);
    const float across = fabsf(s * dx + c * dy) - 0.5f * (a[3] + b[3]);
    return along + eps >= gap * fabsf(x ? c : s) || across + eps >= gap * fabsf(x ? s : c);
}



/**
 * Check the visible tick labels of one axis against the bands navigation holds.
 *
 * Uses the labels, font, boxes and projected positions of _axis_update_text(). Neighbouring
 * labels must not overlap. A replacement step also needs two visible ticks and a clear gap.
 *
 * @param axis the axis, with its current ticks computed
 * @param replacement whether the ticks come from a replacement step, not the default one
 * @return whether the labels fit, or no held band limits them
 */
bool _axis_tick_labels_fit(DvzAxis* axis, bool replacement)
{
    ANN(axis);
    float room = 0.0f;
    float room_lo = 0.0f;
    float room_hi = 0.0f;
    double min = 0.0;
    double max = 0.0;
    DvzPanelFrameResolved snapshot = {0};
    if (!_axis_label_room(axis, &room, &room_lo, &room_hi) ||
        !_axis_visible_domain(axis, &min, &max) ||
        !_scene_panel_frame_snapshot(axis->panel, &snapshot))
        return true;

    // Positions are measured in unscaled pixels, like the boxes and the bands.
    const bool x = axis->dim == DVZ_DIM_X;
    const float text_scale = _axis_text_user_scale(axis);
    float plot_min = 0.0f;
    float plot_max = 0.0f;
    _axis_plot_interval(&axis->panel->axes[(uint32_t)axis->dim], &plot_min, &plot_max);
    float plot_lo = 0.0f;
    float plot_hi = 0.0f;
    float unused = 0.0f;
    _axis_text_visual_to_pixels(&snapshot, plot_min, 0.0f, &plot_lo, &unused);
    _axis_text_visual_to_pixels(&snapshot, plot_max, 0.0f, &plot_hi, &unused);

    double values[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    float positions[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    uint32_t count = 0;
    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        const float p = _axis_text_tick_visual_position(
            axis, axis->ticks[i], snapshot.controller_extent, plot_min, plot_max, min, max);
        if (!isfinite(p) || p < plot_min - 0.0001f || p > plot_max + 0.0001f)
            continue;
        float px = 0.0f;
        float py = 0.0f;
        _axis_text_visual_to_pixels(&snapshot, p, p, &px, &py);
        values[count] = axis->ticks[i];
        positions[count++] = (x ? px : py) / text_scale;
    }
    if (replacement && count < 2)
        return false;
    DvzAxisLabelPlan plan = {0};
    if (count == 0 || !_axis_label_plan(axis, values, count, min, max, &plan))
        return !replacement;
    if (!_axis_ensure_text_visual(axis) || !_axis_apply_text_renderer(axis))
        return true;

    const bool rotated = _axis_text_rotated(axis);
    const float angle = rotated ? axis->style.tick_label_angle : 0.0f;
    const float c = fabsf(cosf(angle));
    const float s = fabsf(sinf(angle));
    const float size = _axis_text_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE);
    float spec_size = size;
    if (plan.has_offset_label || axis->label[0] != '\0')
        spec_size =
            fmaxf(spec_size, _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE));
    // Home provides a stable allowance at either end. During navigation only the
    // part of a projected box outside the plot consumes that allowance.
    const float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
    const float out_sign = _axis_far_side(axis) ? -1.0f : +1.0f;
    const float gap = replacement ? 0.5f * size : 0.0f;
    const float eps = 0.01f;
    float previous[4] = {0};
    for (uint32_t i = 0; i < count; i++)
    {
        DvzTextLineBox box = {0};
        if (!_axis_text_label_box(axis, plan.tick_labels[i], size, spec_size, &box))
            return true;
        const float height = box.ascent + box.descent;
        const float w = box.layout_width * c + height * s;
        const float h = box.layout_width * s + height * c;
        if ((x ? h : w) > room + eps)
            return false;
        float label[4] = {0.0f, 0.0f, box.layout_width, height};
        if (x)
        {
            const float left = positions[i] - frac * w;
            const float lo = plot_lo / text_scale - left;
            const float hi = left + w - plot_hi / text_scale;
            if (lo > room_lo + eps || hi > room_hi + eps)
                return false;
            label[0] = left + 0.5f * w;
            label[1] = out_sign * 0.5f * h;
        }
        else
        {
            label[0] = -out_sign * 0.5f * w;
            label[1] = positions[i] + 0.5f * box.descent;
        }
        if (i > 0 && !_axis_text_boxes_clear(previous, label, angle, x, gap))
            return false;
        memcpy(previous, label, sizeof(previous));
    }
    return true;
}



/**
 * Place one rotated X tick label the way Matplotlib does.
 *
 * The label rotates about its text-box centre. Its rotated axis-aligned bounding box has its
 * top edge on the tick-label line and its anchor edge (left, centre or right) on the tick.
 *
 * @param width unrotated text-box width in pixels
 * @param height unrotated text-box height in pixels
 * @param angle rotation in radians, counter-clockwise positive
 * @param anchor horizontal anchor of the rotated box
 * @param tick_x tick position in panel pixels
 * @param line_y tick-label line in panel pixels (y down)
 * @param out_center output layout-box centre in panel pixels
 * @param out_box output rotated bounding box as x, y, width, height in panel pixels
 */
static void _axis_text_rotated_place(
    float width, float height, float angle, DvzAxisTickLabelAnchor anchor, float tick_x,
    float line_y, bool above, float out_center[2], float out_box[4])
{
    ANN(out_center);
    ANN(out_box);
    float c = fabsf(cosf(angle));
    float s = fabsf(sinf(angle));
    float box_w = width * c + height * s;
    float box_h = width * s + height * c;
    float left = tick_x - _axis_text_anchor_fraction(anchor) * box_w;
    // A top axis puts the bottom edge of the rotated box on the tick-label line.
    float top = above ? line_y - box_h : line_y;
    out_box[0] = left;
    out_box[1] = top;
    out_box[2] = box_w;
    out_box[3] = box_h;
    out_center[0] = left + 0.5f * box_w;
    out_center[1] = top + 0.5f * box_h;
}


/**
 * Mark the automatic tick labels of a partial secondary axis that overlap a label already kept.
 *
 * Labels are visited from the end where consecutive ticks are farther apart, so the crowded
 * labels next to the singular point are the ones culled. Boxes are the unrotated label boxes along
 * the axis; all labels share the cross-axis row or column.
 *
 * @param axis the secondary axis
 * @param snapshot resolved panel frame
 * @param plan tick label plan
 * @param tick_positions visible tick positions in visual coordinates
 * @param count number of visible ticks
 * @param y_row X guides: visual y of the guide side
 * @param x_col Y guides: visual x of the guide side
 * @param tick_size tick label size
 * @param spec_size atlas size used for measuring
 * @param culled output: whether each visible tick label is culled
 */
static void _axis_text_cull_partial(
    const DvzAxis* axis, const DvzPanelFrameResolved* snapshot, const DvzAxisLabelPlan* plan,
    const float* tick_positions, uint32_t count, float y_row, float x_col, float tick_size,
    float spec_size, bool* culled)
{
    ANN(axis);
    ANN(snapshot);
    ANN(plan);
    ANN(culled);
    if (count < 2 || count > DVZ_SCENE_MAX_AXIS_TICKS)
        return;
    const float text_scale = _axis_text_user_scale(axis);
    const float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
    float lo[DVZ_SCENE_MAX_AXIS_TICKS] = {0}, hi[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    float along[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    for (uint32_t i = 0; i < count; i++)
    {
        DvzTextLineBox box = {0};
        if (!_axis_text_label_box(axis, plan->tick_labels[i], tick_size, spec_size, &box))
            return;
        float px = 0.0f, py = 0.0f;
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, tick_positions[i], y_row, &px, &py);
            lo[i] = px - frac * box.layout_width * text_scale;
            hi[i] = lo[i] + box.layout_width * text_scale;
            along[i] = px;
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, x_col, tick_positions[i], &px, &py);
            lo[i] = py - 0.5f * box.ascent * text_scale;
            hi[i] = py + (0.5f * box.ascent + box.descent) * text_scale;
            along[i] = py;
        }
    }
    // Start from the end whose first gap is wider.
    const bool reverse =
        fabsf(along[count - 1] - along[count - 2]) > fabsf(along[1] - along[0]);
    float boxes[DVZ_SCENE_MAX_AXIS_TICKS][4] = {{0}};
    bool candidate[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    bool kept[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    for (uint32_t k = 0; k < count; k++)
    {
        const uint32_t i = reverse ? count - 1 - k : k;
        const bool x = axis->dim == DVZ_DIM_X;
        boxes[k][0] = x ? lo[i] : 0.0f;
        boxes[k][1] = x ? 0.0f : lo[i];
        boxes[k][2] = x ? hi[i] : 1.0f;
        boxes[k][3] = x ? 1.0f : hi[i];
        candidate[k] = true;
    }
    (void)_axes3d_cull_boxes((const float(*)[4])boxes, candidate, count, kept);
    for (uint32_t k = 0; k < count; k++)
        culled[reverse ? count - 1 - k : k] = !kept[k];
}



/**
 * Rebuild the derived text visual for tick labels and the axis label.
 *
 * @param axis the axis
 * @param x0 plot left in visual coordinates
 * @param x1 plot right in visual coordinates
 * @param y0 plot bottom in visual coordinates
 * @param y1 plot top in visual coordinates
 * @param visible_min visible data minimum
 * @param visible_max visible data maximum
 */
void _axis_update_text(
    DvzAxis* axis, const DvzPanelFrameResolved* snapshot, float x0, float x1, float y0, float y1,
    double visible_min, double visible_max)
{
    ANN(axis);
    ANN(snapshot);
    if (
        !axis->enabled || (axis->tick_count == 0 && axis->label[0] == '\0') ||
        !isfinite(visible_min) || !isfinite(visible_max) ||
        fabs(visible_max - visible_min) <= AXIS_EPS)
    {
        _axis_hide_text(axis);
        return;
    }

    bool calendar_text_committed = false;
    uint32_t count = 0;
    // Guide text starts past the drawn spine and outward ticks.
    const float marks = _axis_mark_outward_drawn_px(axis, snapshot, x0, x1, y0, y1);
    // Top and right guides mirror the bottom and left placement across the plot.
    const bool far = _axis_far_side(axis);
    const float out_sign = far ? -1.0f : +1.0f;
    char(*labels)[DVZ_SCENE_LABEL_SIZE] = dvz_calloc(DVZ_SCENE_MAX_AXIS_TEXTS, sizeof(*labels));
    if (labels == NULL)
    {
        _axis_hide_text(axis);
        return;
    }
    const char* strings[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    float positions[DVZ_SCENE_MAX_AXIS_TEXTS][3] = {{0}};
    float anchors[DVZ_SCENE_MAX_AXIS_TEXTS][2] = {{0}};
    float sizes[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    uint8_t colors[DVZ_SCENE_MAX_AXIS_TEXTS][4] = {{0}};
    float angles[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};

    uint32_t visible_tick_count = 0;
    uint32_t visible_tick_indices[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    double tick_values[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    float tick_positions[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    memcpy(extent, snapshot->controller_extent, sizeof(extent));
    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        float plot_min = axis->dim == DVZ_DIM_X ? x0 : y0;
        float plot_max = axis->dim == DVZ_DIM_X ? x1 : y1;
        float p = _axis_text_tick_visual_position(
            axis, axis->ticks[i], extent, plot_min, plot_max, visible_min, visible_max);
        if (!isfinite(p) || p < plot_min - 0.0001f || p > plot_max + 0.0001f)
            continue;

        tick_values[visible_tick_count] = axis->ticks[i];
        visible_tick_indices[visible_tick_count] = i;
        tick_positions[visible_tick_count++] = p;
        if (visible_tick_count >= DVZ_SCENE_MAX_AXIS_TICKS)
            break;
    }

    DvzAxisLabelPlan label_plan = {0};
    if (!axis->style.show_tick_labels)
    {
        // Hidden tick labels emit no tick text and no tick offset/exponent text.
        visible_tick_count = 0;
    }
    else if (axis->explicit_ticks_enabled && axis->explicit_tick_labels_set)
    {
        label_plan.tick_count = visible_tick_count;
        for (uint32_t i = 0; i < visible_tick_count; i++)
        {
            uint32_t tick_index = visible_tick_indices[i];
            if (tick_index >= axis->explicit_tick_count)
            {
                _axis_hide_text(axis);
                goto cleanup;
            }
            dvz_strlcpy(
                label_plan.tick_labels[i], axis->explicit_tick_labels[tick_index],
                sizeof(label_plan.tick_labels[i]));
        }
    }
    else if (
        !_axis_label_plan(axis, tick_values, visible_tick_count, visible_min, visible_max,
                          &label_plan))
    {
        _axis_hide_text(axis);
        goto cleanup;
    }

    bool box_valid[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    float boxes[DVZ_SCENE_MAX_AXIS_TEXTS][4] = {{0}};
    bool tick_valid[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    double tick_of_text[DVZ_SCENE_MAX_AXIS_TEXTS] = {0};
    const bool rotated = _axis_text_rotated(axis) && visible_tick_count > 0;
    const float tick_size = _axis_text_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE);
    float rotated_height = 0.0f;
    float overhang_lo = 0.0f;
    float overhang_hi = 0.0f;
    bool rotated_measured = false;
    float plot_lo_px = 0.0f;
    float plot_hi_px = 0.0f;
    // Measure with the atlas the text visual will select (largest item size).
    float spec_size = tick_size;
    if (label_plan.has_offset_label || axis->label[0] != '\0')
        spec_size =
            fmaxf(spec_size, _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE));
    // Aligned grids size their bands from the measured guide text of every axis.
    const bool measure = _scene_panel_is_aligned(axis->panel) || axis->calendar_enabled;
    const float text_scale = _axis_text_user_scale(axis);
    bool measure_ok = true;
    float measure_extent = 0.0f;
    float measure_lo = 0.0f;
    float measure_hi = 0.0f;
    float plot_top_px = 0.0f;
    float plot_bottom_px = 0.0f;
    axis->measure_valid = false;
    // Outside aligned grids, the Y tick-label column keeps the axis label clear of wide labels.
    bool column_ok = !measure && axis->dim == DVZ_DIM_Y;
    float column_extent = 0.0f;
    axis->column_valid = false;
    // Tick labels are placed from their measured text boxes.
    const bool text_ready = visible_tick_count > 0 && _axis_ensure_text_visual(axis) &&
                            _axis_apply_text_renderer(axis);
    // Unaligned panels also need end-label widths when a perpendicular guide disappears.
    // Keep their label placement independent of the aligned-grid band measurement.
    if (measure || text_ready)
    {
        _axis_text_visual_to_pixels(snapshot, x0, y0, &plot_lo_px, &plot_bottom_px);
        _axis_text_visual_to_pixels(snapshot, x1, y1, &plot_hi_px, &plot_top_px);
        if (!text_ready && (!_axis_ensure_text_visual(axis) || !_axis_apply_text_renderer(axis)))
            measure_ok = false;
    }
    if (rotated && !text_ready)
        goto cleanup;

    // On interactive grids, leave room for a sign and two digits before the first
    // pan. A tick anywhere in the plot can become an end tick during navigation.
    const bool navigating = _axis_text_navigating(axis);
    const bool interactive = text_ready && navigating &&
                             axis->style.show_tick_labels && !rotated &&
                             !axis->explicit_ticks_enabled && !axis->calendar_enabled;
    if (interactive && measure)
    {
        DvzTextLineBox sample = {0};
        // Linked X axes over a unit interval also need the decimal point when
        // panning across zero, before a negative fractional label appears.
        const char* probe =
            axis->panel->navigation_reserve && axis->dim == DVZ_DIM_X ? "-0.0" : "-00";
        if (_axis_text_label_box(axis, probe, tick_size, spec_size, &sample))
        {
            if (axis->dim == DVZ_DIM_Y)
                measure_extent = sample.layout_width;
            else
            {
                float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
                measure_lo = frac * sample.layout_width;
                measure_hi = (1.0f - frac) * sample.layout_width;
            }
        }
    }

    // Fixed labels enter and leave an externally navigated grid as it pans. Reserve the widest
    // one, on screen or not, so no label crossing an edge moves the neighbouring panels.
    if (measure && measure_ok && axis->panel->navigation_reserve &&
        _scene_panel_is_aligned(axis->panel) &&
        axis->dim == DVZ_DIM_X && axis->style.show_tick_labels && !_axis_text_rotated(axis) &&
        !axis->calendar_enabled && axis->explicit_ticks_enabled && axis->explicit_tick_labels_set)
    {
        const float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
        for (uint32_t i = 0; i < axis->explicit_tick_count; i++)
        {
            DvzTextLineBox box = {0};
            if (!_axis_text_label_box(
                    axis, axis->explicit_tick_labels[i], tick_size, spec_size, &box))
                continue;
            measure_lo = fmaxf(measure_lo, frac * box.layout_width);
            measure_hi = fmaxf(measure_hi, (1.0f - frac) * box.layout_width);
        }
    }

    // A partial secondary axis (converter undefined on part of the parent range, such as 1/x
    // across 0) crowds its automatic ticks toward the singular point. Cull the tick labels whose
    // boxes overlap a label already kept, walking from the widest-spaced end, with the greedy
    // label cull of the 3D axes. Tick marks, the spine, the axis label and explicit ticks stay.
    bool culled[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
    if (text_ready && !rotated && visible_tick_count >= 2 &&
        axis->role == DVZ_AXIS_ROLE_SECONDARY && axis->secondary_invalid &&
        !axis->explicit_ticks_enabled)
        _axis_text_cull_partial(
            axis, snapshot, &label_plan, tick_positions, visible_tick_count, far ? y1 : y0,
            far ? x1 : x0, tick_size, spec_size, culled);

    for (uint32_t i = 0; i < visible_tick_count; i++)
    {
        if (culled[i])
            continue;
        const char* label = label_plan.tick_labels[i];
        // The text item appended below labels this tick (skipped ticks never get one).
        if (count < DVZ_SCENE_MAX_AXIS_TEXTS)
        {
            tick_valid[count] = isfinite(tick_values[i]);
            tick_of_text[count] = axis->calendar_enabled
                                      ? axis->calendar_readings.positions[visible_tick_indices[i]]
                                      : tick_values[i];
        }
        DvzTextLineBox box = {0};
        const bool has_box =
            text_ready && _axis_text_label_box(axis, label, tick_size, spec_size, &box);
        const float box_w = box.layout_width;
        const float box_h = box.ascent + box.descent;
        float anchor[2] = {0};
        float px = 0.0f;
        float py = 0.0f;
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, tick_positions[i], far ? y1 : y0, &px, &py);
            py += out_sign * _axis_text_tick_offset(axis, marks);
            if (rotated && has_box && count < DVZ_SCENE_MAX_AXIS_TEXTS)
            {
                float center[2] = {0};
                float rbox[4] = {0};
                _axis_text_rotated_place(
                    box_w * text_scale, box_h * text_scale, axis->style.tick_label_angle,
                    axis->style.tick_label_anchor, px, py, far, center, rbox);
                box_valid[count] = true;
                memcpy(boxes[count], rbox, sizeof(rbox));
                rotated_measured = true;
                // Rotated extents are recorded in unscaled pixels, like the reserves.
                rotated_height = fmaxf(rotated_height, rbox[3] / text_scale);
                // On an externally navigated grid any label may become the end tick.
                // Measure its rotated box relative to its anchor, independent of pan.
                if (navigating && axis->panel->navigation_reserve && !axis->panel->align_budget_valid)
                {
                    overhang_lo = fmaxf(overhang_lo, (px - rbox[0]) / text_scale);
                    overhang_hi = fmaxf(overhang_hi, (rbox[0] + rbox[2] - px) / text_scale);
                }
                overhang_lo = fmaxf(overhang_lo, (plot_lo_px - rbox[0]) / text_scale);
                overhang_hi = fmaxf(overhang_hi, (rbox[0] + rbox[2] - plot_hi_px) / text_scale);
                // The label rotates about its text-box centre.
                _axis_text_box_anchor(&box, 0.5f, 0.5f * (box.descent - box.ascent), anchor);
                _axis_append_text_item(
                    &count, labels, strings, positions, anchors, sizes, colors, angles, label,
                    center[0], center[1], anchor[0], anchor[1], tick_size,
                    _axis_text_tick_label_color(axis), axis->style.tick_label_angle);
                continue;
            }
            // Unrotated X tick labels hang from the top of their text box (bottom guide) or
            // stand on its bottom (top guide).
            float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
            anchor[0] = frac;
            anchor[1] = far ? 1.0f : 0.0f;
            if (has_box)
                _axis_text_box_anchor(&box, frac, far ? box.descent : -box.ascent, anchor);
            if (measure_ok && has_box)
            {
                if (interactive && !axis->panel->align_budget_valid)
                {
                    measure_lo = fmaxf(measure_lo, frac * box_w);
                    measure_hi = fmaxf(measure_hi, (1.0f - frac) * box_w);
                }
                float left = px - frac * box_w * text_scale;
                measure_extent = fmaxf(measure_extent, box_h);
                measure_lo = fmaxf(measure_lo, (plot_lo_px - left) / text_scale);
                float right = left + box_w * text_scale;
                measure_hi = fmaxf(measure_hi, (right - plot_hi_px) / text_scale);
            }
            else
                measure_ok = false;
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, label, px, py,
                anchor[0], anchor[1], tick_size, _axis_text_tick_label_color(axis), 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, far ? x1 : x0, tick_positions[i], &px, &py);
            px -= out_sign * _axis_text_tick_offset(axis, marks);
            // Y tick labels are aligned on the column side facing the plot (right-aligned on
            // the left, left-aligned on the right) and centred on the tick halfway between the
            // baseline and the text-box top (Matplotlib "center_baseline").
            const float column = far ? 0.0f : 1.0f;
            anchor[0] = column;
            anchor[1] = 0.5f;
            if (has_box)
                _axis_text_box_anchor(&box, column, -0.5f * box.ascent, anchor);
            if (has_box)
                column_extent = fmaxf(column_extent, box_w);
            else
                column_ok = false;
            if (measure_ok && has_box)
            {
                float above = 0.5f * box.ascent * text_scale;
                float below = (0.5f * box.ascent + box.descent) * text_scale;
                if (interactive && axis->panel->navigation_reserve)
                {
                    measure_hi = fmaxf(measure_hi, above / text_scale);
                    measure_lo = fmaxf(measure_lo, below / text_scale);
                }
                measure_extent = fmaxf(measure_extent, box_w);
                measure_hi = fmaxf(measure_hi, (plot_top_px - (py - above)) / text_scale);
                measure_lo = fmaxf(measure_lo, ((py + below) - plot_bottom_px) / text_scale);
            }
            else
                measure_ok = false;
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, label, px, py,
                anchor[0], anchor[1], tick_size, _axis_text_tick_label_color(axis), 0.0f);
        }
    }

    // Record the rotated extents before placing the axis label below them.
    axis->rotated_extent_valid = rotated_measured;
    axis->rotated_label_height_px = rotated_measured ? rotated_height : 0.0f;
    axis->rotated_overhang_lo_px = rotated_measured ? overhang_lo : 0.0f;
    axis->rotated_overhang_hi_px = rotated_measured ? overhang_hi : 0.0f;

    // End overhang is useful independently of the aligned grid's measured label band.
    axis->measure_overhang_lo_px = measure_ok ? fmaxf(measure_lo, overhang_lo) : 0.0f;
    axis->measure_overhang_hi_px = measure_ok ? fmaxf(measure_hi, overhang_hi) : 0.0f;
    if (measure && measure_ok)
    {
        // Rotated X labels use their rotated boxes; the label thickness covers the axis label
        // and the offset text, including any separate endpoint lane.
        if (rotated_measured)
            measure_extent = rotated_height;
        float thickness = _axis_text_label_thickness(
            axis, label_plan.has_offset_label ? label_plan.offset_label : NULL, spec_size);
        axis->measure_valid = true;
        axis->measure_tick_label_px = measure_extent;
        axis->measure_label_px = thickness;
    }

    if (column_ok && column_extent > 0.0f)
    {
        axis->column_valid = true;
        axis->column_tick_label_px = column_extent;
        axis->column_label_px = _axis_text_label_thickness(
            axis, label_plan.has_offset_label ? label_plan.offset_label : NULL, spec_size);
    }

    if (label_plan.has_offset_label)
    {
        float px = 0.0f;
        float py = 0.0f;
        float offset_size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, x1, far ? y1 : y0, &px, &py);
            py += out_sign * _axis_text_label_offset(axis, marks);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.offset_label, px, py, 1.0f, far ? 1.0f : 0.0f, offset_size,
                _axis_text_offset_color(axis), 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, far ? x1 : x0, y1, &px, &py);
            px -= out_sign * _axis_text_label_offset(axis, marks);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.offset_label, px, py, 1.0f, _axis_text_y_label_anchor(axis),
                offset_size, _axis_text_offset_color(axis), AXIS_TEXT_Y_LABEL_ANGLE);
        }
    }

    if (axis->label[0] != '\0')
    {
        float px = 0.0f;
        float py = 0.0f;
        float distance = _axis_text_label_offset(axis, marks) +
                         text_scale * _axis_offset_lane(
                             axis, label_plan.has_offset_label ? label_plan.offset_label : NULL,
                             spec_size);
        float fraction = axis->label_position == DVZ_GUIDE_LABEL_POSITION_START ? 0.0f
                         : axis->label_position == DVZ_GUIDE_LABEL_POSITION_END ? 1.0f
                                                                                : 0.5f;
        DvzTextLineBox label_box = {0};
        bool compressed = axis->measure_valid && fraction == 0.5f &&
                          (axis->panel->layout_flags & DVZ_PANEL_LAYOUT_BAND_COMPRESSED);
        bool has_box =
            (compressed || axis->label_position != DVZ_GUIDE_LABEL_POSITION_CENTRE) &&
            _text_visual_measure_line_box_markup(
                axis->panel->figure, axis->text_visual, axis->label, axis->label_markup,
                _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE), spec_size,
                &label_box);
        bool endpoint_box = has_box && fraction != 0.5f;
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(
                snapshot, fraction == 0.5f ? 0.5f * (x0 + x1) : x0 + fraction * (x1 - x0),
                far ? y1 : y0, &px, &py);
            // Spend the label gap before clipping text. Never move into the tick row.
            if (compressed && has_box && !label_plan.has_offset_label)
            {
                float available = far ? py : snapshot->panel_px.height - py;
                float excess = distance + label_box.layout_height * text_scale - available;
                distance -= fminf(_axis_text_label_gap(axis), fmaxf(0.0f, excess));
            }
            py += out_sign * distance;
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, axis->label,
                px, py, fraction,
                endpoint_box
                    ? (label_box.baseline + (far ? label_box.descent : -label_box.ascent)) /
                          label_box.layout_height
                    : (far ? 1.0f : 0.0f),
                _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE),
                _axis_text_axis_label_color(axis), 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(
                snapshot, far ? x1 : x0,
                fraction == 0.5f ? 0.5f * (y0 + y1) : y0 + fraction * (y1 - y0), &px, &py);
            // Keep a rotated label in its panel when the plot centre is off-centre.
            if (compressed && has_box)
            {
                float half = 0.5f * label_box.layout_width * text_scale;
                if (2.0f * half <= snapshot->panel_px.height)
                    py = fminf(fmaxf(py, half), snapshot->panel_px.height - half);
            }
            px -= out_sign * distance;
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, axis->label,
                px, py, fraction,
                endpoint_box
                    ? (label_box.baseline + (far ? -label_box.ascent : label_box.descent)) /
                          label_box.layout_height
                    : _axis_text_y_label_anchor(axis),
                _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE),
                _axis_text_axis_label_color(axis), AXIS_TEXT_Y_LABEL_ANGLE);
        }
    }

    if (axis->label[0] != '\0' && axis->label_position != DVZ_GUIDE_LABEL_POSITION_CENTRE &&
        axis->measure_valid)
    {
        float label_w = 0.0f;
        float label_h = 0.0f;
        float label_size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
        if (_axis_text_measure(axis, axis->label, label_size, spec_size, &label_w, &label_h))
        {
            float span =
                axis->dim == DVZ_DIM_X ? plot_hi_px - plot_lo_px : plot_bottom_px - plot_top_px;
            float excess = fmaxf(0.0f, label_w - span / text_scale);
            if (axis->label_position == DVZ_GUIDE_LABEL_POSITION_START)
                axis->measure_overhang_hi_px = fmaxf(axis->measure_overhang_hi_px, excess);
            else
                axis->measure_overhang_lo_px = fmaxf(axis->measure_overhang_lo_px, excess);
        }
        else
            axis->measure_valid = false;
    }

    if (count == 0)
    {
        _axis_hide_text(axis);
        goto cleanup;
    }
    if (!_axis_ensure_text_visual(axis))
        goto cleanup;
    if (!_axis_apply_text_renderer(axis))
        goto cleanup;
    {
        // The axis label is the last item when present; every other item is plain.
        uint8_t* markup = (uint8_t*)dvz_calloc(count, sizeof(uint8_t));
        if (markup == NULL)
            goto cleanup;
        if (axis->label[0] != '\0')
            markup[count - 1] = (uint8_t)axis->label_markup;
        int markup_rc = _scene_text_visual_set_markup(
            axis->text_visual, DVZ_TEXT_MARKUP_PLAIN,
            axis->label_markup != DVZ_TEXT_MARKUP_PLAIN ? markup : NULL,
            axis->label_markup != DVZ_TEXT_MARKUP_PLAIN ? count : 0);
        dvz_free(markup);
        if (markup_rc != 0)
            goto cleanup;
    }
    memcpy(axis->text_box_valid, box_valid, sizeof(box_valid));
    memcpy(axis->text_boxes, boxes, sizeof(boxes));
    memcpy(axis->text_tick_valid, tick_valid, sizeof(tick_valid));
    memcpy(axis->text_tick_values, tick_of_text, sizeof(tick_of_text));
    if (_axis_text_cache_matches(axis, count, labels, positions, anchors, sizes, colors, angles))
    {
        calendar_text_committed = true;
        if (!axis->text_visual->visible)
            dvz_visual_set_visible(axis->text_visual, true);
        goto cleanup;
    }

    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = positions, .item_count = count},
        {.attr_name = "anchor", .data = anchors, .item_count = count},
        {.attr_name = "size", .data = sizes, .item_count = count},
        {.attr_name = "color", .data = colors, .item_count = count},
        {.attr_name = "angle", .data = angles, .item_count = count},
    };
    if (dvz_visual_set_strings(axis->text_visual, "text", strings, count) == 0 &&
        dvz_visual_set_data_many(axis->text_visual, updates, 5) == 0)
    {
        if (!axis->text_visual->visible)
            dvz_visual_set_visible(axis->text_visual, true);
        _axis_text_cache_store(axis, count, labels, positions, anchors, sizes, colors, angles);
        calendar_text_committed = true;
    }
    else
    {
        _axis_hide_text(axis);
    }

cleanup:
    if (axis->calendar_enabled && !calendar_text_committed)
        _axis_hide_text(axis);
    dvz_free(labels);
}
