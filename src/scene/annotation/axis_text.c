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
    axis->rotated_extent_valid = false;
    axis->measure_valid = false;
    if (axis->text_visual != NULL)
    {
        if (axis->text_visual->visible)
            dvz_visual_set_visible(axis->text_visual, false);
        if (_visual_family_state(axis->text_visual)->text.glyph_visual != NULL &&
            _visual_family_state(axis->text_visual)->text.glyph_visual->visible)
            dvz_visual_set_visible(_visual_family_state(axis->text_visual)->text.glyph_visual, false);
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
 * Tick labels sit the tick gap past the end of outward ticks, as in Matplotlib.
 *
 * @param axis the axis
 * @return tick-label offset in pixels
 */
static float _axis_text_tick_offset(const DvzAxis* axis)
{
    ANN(axis);
    return _axis_text_tick_gap(axis) + _axis_tick_outward_px(axis) * _axis_text_user_scale(axis);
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
    return axis->measure_valid ? 1.0f : 0.5f;
}



static float _axis_text_label_offset(const DvzAxis* axis)
{
    ANN(axis);
    float label_gap = _axis_text_label_gap(axis);
    // Without tick labels, the axis label follows the outward ticks and spine directly.
    if (!axis->style.show_tick_labels)
        return _axis_tick_outward_px(axis) * _axis_text_user_scale(axis) + label_gap;
    float tick_gap = _axis_text_tick_offset(axis);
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
            tick_size = axis->rotated_label_height_px;
        return tick_gap + tick_size + label_gap;
    }
    return tick_gap + 2.25f * tick_size + label_gap;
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
    return _text_visual_measure(
        axis->panel->figure, axis->text_visual, text, size, spec_size, out_w, out_h);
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
 * Place one rotated X tick label the way Matplotlib does.
 *
 * The label rotates about its layout-box centre. Its rotated axis-aligned bounding box has its
 * top edge on the tick-label line and its anchor edge (left, centre or right) on the tick.
 *
 * @param width unrotated layout width in logical pixels
 * @param height unrotated layout height in logical pixels
 * @param angle rotation in radians, counter-clockwise positive
 * @param anchor horizontal anchor of the rotated box
 * @param tick_x tick position in panel pixels
 * @param line_y tick-label line in panel pixels (y down)
 * @param out_center output layout-box centre in panel pixels
 * @param out_box output rotated bounding box as x, y, width, height in panel pixels
 */
static void _axis_text_rotated_place(
    float width, float height, float angle, DvzAxisTickLabelAnchor anchor, float tick_x,
    float line_y, float out_center[2], float out_box[4])
{
    ANN(out_center);
    ANN(out_box);
    float c = fabsf(cosf(angle));
    float s = fabsf(sinf(angle));
    float box_w = width * c + height * s;
    float box_h = width * s + height * c;
    float left = tick_x - _axis_text_anchor_fraction(anchor) * box_w;
    out_box[0] = left;
    out_box[1] = line_y;
    out_box[2] = box_w;
    out_box[3] = box_h;
    out_center[0] = left + 0.5f * box_w;
    out_center[1] = line_y + 0.5f * box_h;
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
        !axis->enabled || axis->tick_count == 0 ||
        !isfinite(visible_min) || !isfinite(visible_max) ||
        fabs(visible_max - visible_min) <= AXIS_EPS)
    {
        _axis_hide_text(axis);
        return;
    }

    uint32_t count = 0;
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
        if (p < plot_min - 0.0001f || p > plot_max + 0.0001f)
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
    const bool rotated = _axis_text_rotated(axis) && visible_tick_count > 0;
    const float tick_size = _axis_text_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE);
    float rotated_height = 0.0f;
    float overhang_lo = 0.0f;
    float overhang_hi = 0.0f;
    bool rotated_measured = false;
    float plot_lo_px = 0.0f;
    float plot_hi_px = 0.0f;
    float spec_size = tick_size;
    // Aligned grids size their bands from the measured guide text of every axis.
    const bool measure = _scene_panel_is_aligned(axis->panel);
    const float text_scale = _axis_text_user_scale(axis);
    bool measure_ok = measure;
    float measure_extent = 0.0f;
    float measure_lo = 0.0f;
    float measure_hi = 0.0f;
    float plot_top_px = 0.0f;
    float plot_bottom_px = 0.0f;
    axis->measure_valid = false;
    if (measure)
    {
        if (label_plan.has_offset_label || axis->label[0] != '\0')
            spec_size =
                fmaxf(spec_size, _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE));
        _axis_text_visual_to_pixels(snapshot, x0, y0, &plot_lo_px, &plot_bottom_px);
        _axis_text_visual_to_pixels(snapshot, x1, y1, &plot_hi_px, &plot_top_px);
        if (!_axis_ensure_text_visual(axis) || !_axis_apply_text_renderer(axis))
            measure_ok = false;
    }
    if (rotated)
    {
        // Measure with the atlas the text visual will select (largest item size).
        if (label_plan.has_offset_label || axis->label[0] != '\0')
            spec_size =
                fmaxf(spec_size, _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE));
        float unused = 0.0f;
        _axis_text_visual_to_pixels(snapshot, x0, y0, &plot_lo_px, &unused);
        _axis_text_visual_to_pixels(snapshot, x1, y0, &plot_hi_px, &unused);
        if (!_axis_ensure_text_visual(axis) || !_axis_apply_text_renderer(axis))
            goto cleanup;
    }

    for (uint32_t i = 0; i < visible_tick_count; i++)
    {
        float px = 0.0f;
        float py = 0.0f;
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, tick_positions[i], y0, &px, &py);
            py += _axis_text_tick_offset(axis);
            float label_w = 0.0f;
            float label_h = 0.0f;
            if (rotated && count < DVZ_SCENE_MAX_AXIS_TEXTS &&
                _text_visual_measure(
                    axis->panel->figure, axis->text_visual, label_plan.tick_labels[i], tick_size,
                    spec_size, &label_w, &label_h))
            {
                float center[2] = {0};
                float box[4] = {0};
                _axis_text_rotated_place(
                    label_w, label_h, axis->style.tick_label_angle, axis->style.tick_label_anchor,
                    px, py, center, box);
                box_valid[count] = true;
                memcpy(boxes[count], box, sizeof(box));
                rotated_measured = true;
                rotated_height = fmaxf(rotated_height, box[3]);
                overhang_lo = fmaxf(overhang_lo, plot_lo_px - box[0]);
                overhang_hi = fmaxf(overhang_hi, box[0] + box[2] - plot_hi_px);
                _axis_append_text_item(
                    &count, labels, strings, positions, anchors, sizes, colors, angles,
                    label_plan.tick_labels[i], center[0], center[1], 0.5f, 0.5f, tick_size,
                    axis->style.major_tick_color, axis->style.tick_label_angle);
                continue;
            }
            if (measure_ok)
            {
                float w = 0.0f;
                float h = 0.0f;
                if (_axis_text_measure(
                        axis, label_plan.tick_labels[i], tick_size, spec_size, &w, &h))
                {
                    float frac = _axis_text_anchor_fraction(axis->style.tick_label_anchor);
                    float left = px - frac * w * text_scale;
                    measure_extent = fmaxf(measure_extent, h);
                    measure_lo = fmaxf(measure_lo, (plot_lo_px - left) / text_scale);
                    measure_hi =
                        fmaxf(measure_hi, (left + w * text_scale - plot_hi_px) / text_scale);
                }
                else
                    measure_ok = false;
            }
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.tick_labels[i], px, py,
                _axis_text_anchor_fraction(axis->style.tick_label_anchor), 0.0f, tick_size,
                axis->style.major_tick_color, 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, x0, tick_positions[i], &px, &py);
            px -= _axis_text_tick_offset(axis);
            if (measure_ok)
            {
                float w = 0.0f;
                float h = 0.0f;
                if (_axis_text_measure(
                        axis, label_plan.tick_labels[i], tick_size, spec_size, &w, &h))
                {
                    // Y tick labels are right-aligned on the column and centred on the tick.
                    float half = 0.5f * h * text_scale;
                    measure_extent = fmaxf(measure_extent, w);
                    measure_hi = fmaxf(measure_hi, (plot_top_px - (py - half)) / text_scale);
                    measure_lo = fmaxf(measure_lo, ((py + half) - plot_bottom_px) / text_scale);
                }
                else
                    measure_ok = false;
            }
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.tick_labels[i], px, py, 1.0f, 0.5f,
                _axis_text_size(axis->style.tick_size_px, AXIS_TEXT_TICK_SIZE),
                axis->style.major_tick_color, 0.0f);
        }
    }

    // Record the rotated extents before placing the axis label below them.
    axis->rotated_extent_valid = rotated_measured;
    axis->rotated_label_height_px = rotated_measured ? rotated_height : 0.0f;
    axis->rotated_overhang_lo_px = rotated_measured ? overhang_lo : 0.0f;
    axis->rotated_overhang_hi_px = rotated_measured ? overhang_hi : 0.0f;

    if (measure_ok)
    {
        // Rotated X labels use their rotated boxes; the label thickness covers the axis label
        // and the offset text, which share one row or column outside the tick labels.
        if (rotated)
        {
            measure_extent = rotated_measured ? rotated_height : measure_extent;
            measure_lo = fmaxf(measure_lo, overhang_lo);
            measure_hi = fmaxf(measure_hi, overhang_hi);
        }
        float label_size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
        float thickness = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        if (axis->label[0] != '\0')
            thickness = _axis_text_measure(axis, axis->label, label_size, spec_size, &w, &h)
                            ? h
                            : label_size;
        if (label_plan.has_offset_label)
            thickness = fmaxf(
                thickness,
                _axis_text_measure(axis, label_plan.offset_label, label_size, spec_size, &w, &h)
                    ? h
                    : label_size);
        axis->measure_valid = true;
        axis->measure_tick_label_px = measure_extent;
        axis->measure_label_px = thickness;
        axis->measure_overhang_lo_px = fmaxf(0.0f, measure_lo);
        axis->measure_overhang_hi_px = fmaxf(0.0f, measure_hi);
    }

    if (label_plan.has_offset_label)
    {
        float px = 0.0f;
        float py = 0.0f;
        float offset_size = _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE);
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, x1, y0, &px, &py);
            py += _axis_text_label_offset(axis);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.offset_label, px, py, 1.0f, 0.0f, offset_size,
                axis->style.spine_color, 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, x0, y1, &px, &py);
            px -= _axis_text_label_offset(axis);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles,
                label_plan.offset_label, px, py, 1.0f, _axis_text_y_label_anchor(axis),
                offset_size, axis->style.spine_color, AXIS_TEXT_Y_LABEL_ANGLE);
        }
    }

    if (axis->label[0] != '\0')
    {
        float px = 0.0f;
        float py = 0.0f;
        if (axis->dim == DVZ_DIM_X)
        {
            _axis_text_visual_to_pixels(snapshot, 0.5f * (x0 + x1), y0, &px, &py);
            py += _axis_text_label_offset(axis);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, axis->label,
                px, py, 0.5f, 0.0f,
                _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE),
                axis->style.spine_color, 0.0f);
        }
        else
        {
            _axis_text_visual_to_pixels(snapshot, x0, 0.5f * (y0 + y1), &px, &py);
            px -= _axis_text_label_offset(axis);
            _axis_append_text_item(
                &count, labels, strings, positions, anchors, sizes, colors, angles, axis->label,
                px, py, 0.5f, _axis_text_y_label_anchor(axis),
                _axis_text_size(axis->style.label_size_px, AXIS_TEXT_LABEL_SIZE),
                axis->style.spine_color, AXIS_TEXT_Y_LABEL_ANGLE);
        }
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
    memcpy(axis->text_box_valid, box_valid, sizeof(box_valid));
    memcpy(axis->text_boxes, boxes, sizeof(boxes));
    if (_axis_text_cache_matches(axis, count, labels, positions, anchors, sizes, colors, angles))
    {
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
    }
    else
    {
        _axis_hide_text(axis);
    }

cleanup:
    dvz_free(labels);
}
