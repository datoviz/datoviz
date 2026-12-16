/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene axis tests                                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/axis_labels_internal.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "controller_internal.h"
#include "core/figure_emit_internal.h"
#include "core/generated_visual_policy.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "scene_emit/scene_emit.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create and bind a scene-owned panzoom for axis tests.
 *
 * @param scene the scene
 * @param panel the panel
 * @return the panzoom payload, or NULL
 */
static DvzPanzoom* _axis_test_bind_panzoom(DvzScene* scene, DvzPanel* panel)
{
    ANN(scene);
    ANN(panel);
    DvzController* controller = dvz_panzoom(scene, NULL);
    if (controller == NULL)
        return NULL;
    if (dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) != 0)
        return NULL;
    return dvz_controller_panzoom(controller);
}


/**
 * Map data positions through the panel's current DATA -> VIEW model for axis tests.
 *
 * @param panel the panel
 * @param data tightly packed input positions
 * @param view tightly packed output positions
 * @param count position count
 * @return whether the conversion succeeded
 */
static bool _axis_test_panel_data_model_positions(
    DvzPanel* panel, const float* data, float* view, uint32_t count)
{
    if (panel == NULL || data == NULL || view == NULL)
        return false;

    mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
    DvzAxis* x_axis = _panel_axis_slot(panel, DVZ_DIM_X);
    DvzAxis* y_axis = _panel_axis_slot(panel, DVZ_DIM_Y);
    bool has_x = x_axis != NULL && x_axis->panel != NULL && x_axis->domain_set;
    bool has_y = y_axis != NULL && y_axis->panel != NULL && y_axis->domain_set;
    if (panel->view2d_enabled && !_scene_panel_data_model(panel, data_to_view))
        return false;

    for (uint32_t i = 0; i < count; i++)
    {
        const float x = data[3 * i + 0];
        const float y = data[3 * i + 1];
        const float z = data[3 * i + 2];
        if (!isfinite(x) || !isfinite(y) || !isfinite(z))
            return false;

        if (panel->view2d_enabled)
        {
            view[3 * i + 0] = data_to_view[0][0] * x + data_to_view[3][0];
            view[3 * i + 1] = data_to_view[1][1] * y + data_to_view[3][1];
        }
        else
        {
            if (has_x)
            {
                float x0 = -1.0f;
                float x1 = +1.0f;
                _axis_plot_interval(x_axis, &x0, &x1);
                view[3 * i + 0] =
                    _axis_data_to_visual((double)x, x_axis->domain.min, x_axis->domain.max, x0, x1);
            }
            else
            {
                view[3 * i + 0] = x;
            }
            if (has_y)
            {
                float y0 = -1.0f;
                float y1 = +1.0f;
                _axis_plot_interval(y_axis, &y0, &y1);
                view[3 * i + 1] =
                    _axis_data_to_visual((double)y, y_axis->domain.min, y_axis->domain.max, y0, y1);
            }
            else
            {
                view[3 * i + 1] = y;
            }
        }
        view[3 * i + 2] = z;
    }
    return true;
}


/**
 * Return the first draw vertex count in a command stream.
 *
 * @param stream the command stream
 * @return the draw vertex count, or 0
 */
static uint32_t _axis_test_draw_vertex_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW)
            return cmd->u.draw.vertex_count;
    }
    return 0;
}


/**
 * Return one retained visual attribute dirty item count.
 *
 * @param visual the visual
 * @param attr_name the attribute name
 * @return dirty item count, or UINT64_MAX when the attribute is absent
 */
static uint64_t _axis_test_attr_dirty_item_count(const DvzVisual* visual, const char* attr_name)
{
    ANN(visual);
    ANN(attr_name);
    for (uint32_t i = 0; i < visual->attr_count; i++)
    {
        if (strcmp(visual->attrs[i].name, attr_name) == 0)
            return visual->attrs[i].dirty_item_count;
    }
    return UINT64_MAX;
}


/**
 * Return the number of axis decoration rectangles with one color.
 *
 * @param axis the axis
 * @param color the rectangle color
 * @return rectangle count
 */
static uint32_t _axis_test_rect_color_count(DvzAxis* axis, const uint8_t color[4])
{
    ANN(axis);
    ANN(axis->visual);
    ANN(color);
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->visual, "color", &colors_view);
    ASSERT(res == 0);
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    uint32_t count = 0;
    for (uint32_t i = 0; i + 1 < colors_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], color, 4) == 0)
            count++;
    }
    return count;
}


/**
 * Return whether one decoration rectangle has the expected color.
 *
 * @param axis the axis
 * @param rect_idx rectangle index in append order
 * @param color expected rectangle color
 * @return whether the rectangle exists and starts with the expected color
 */
static bool _axis_test_rect_color_matches(DvzAxis* axis, uint32_t rect_idx, const uint8_t color[4])
{
    ANN(axis);
    ANN(axis->visual);
    ANN(color);
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->visual, "color", &colors_view);
    ASSERT(res == 0);
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    uint64_t vertex_idx = 2ull * rect_idx;
    if (colors == NULL || vertex_idx >= colors_view.item_count)
        return false;
    return memcmp(&colors[4 * vertex_idx], color, 4) == 0;
}


/**
 * Return whether the last decoration rectangle has the expected color.
 *
 * @param axis the axis
 * @param color expected rectangle color
 * @return whether the last rectangle starts with the expected color
 */
static bool _axis_test_last_rect_color_matches(DvzAxis* axis, const uint8_t color[4])
{
    ANN(axis);
    ANN(axis->visual);
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->visual, "color", &colors_view);
    ASSERT(res == 0);
    if (colors_view.item_count < 2)
        return false;
    return _axis_test_rect_color_matches(axis, (uint32_t)(colors_view.item_count / 2 - 1), color);
}


/**
 * Return the number of inward major tick rectangles emitted by one axis visual.
 *
 * @param axis the axis
 * @return inward tick line count
 */
static uint32_t _axis_test_inward_tick_line_count(DvzAxis* axis)
{
    ANN(axis);
    return _axis_test_rect_color_count(axis, axis->style.major_tick_color);
}


/**
 * Return the number of inward minor tick lines emitted by one axis visual.
 *
 * @param axis the axis
 * @return inward minor tick line count
 */
static uint32_t _axis_test_inward_minor_tick_line_count(DvzAxis* axis)
{
    ANN(axis);
    return _axis_test_rect_color_count(axis, axis->style.minor_tick_color);
}


/**
 * Measure the tick segments of one color across the low plot edge of one axis.
 *
 * Offsets are signed panel pixels from the plot edge, positive inside the plot. Every segment
 * of the color must span the same offsets.
 *
 * @param axis the axis
 * @param color the tick color
 * @param out_lo output offset of the outer tick end
 * @param out_hi output offset of the inner tick end
 * @return matching segment count, or UINT32_MAX when segments differ
 */
static uint32_t
_axis_test_tick_span_px(DvzAxis* axis, const uint8_t color[4], float* out_lo, float* out_hi)
{
    ANN(axis);
    ANN(axis->visual);
    ANN(out_lo);
    ANN(out_hi);
    DvzPanelFrameResolved snapshot = {0};
    if (!_scene_panel_frame_snapshot(axis->panel, &snapshot))
        return 0;
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    bool x_axis = axis->dim == DVZ_DIM_X;
    uint32_t across = x_axis ? 1u : 0u;
    float edge = x_axis ? snapshot.plot_view[2] : snapshot.plot_view[0];
    float half_span = 0.5f * (x_axis ? snapshot.panel_px.height : snapshot.panel_px.width);
    uint32_t count = 0;
    for (uint32_t i = 0; i + 1 < colors_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], color, 4) != 0)
            continue;
        float a = (positions[3 * i + across] - edge) * half_span;
        float b = (positions[3 * (i + 1) + across] - edge) * half_span;
        float lo = fminf(a, b);
        float hi = fmaxf(a, b);
        if (count > 0 && (fabsf(lo - *out_lo) > 1e-3f || fabsf(hi - *out_hi) > 1e-3f))
            return UINT32_MAX;
        *out_lo = lo;
        *out_hi = hi;
        count++;
    }
    return count;
}



/**
 * Return the number of vertical grid lines emitted by one X axis visual.
 *
 * @param axis the X axis
 * @return vertical grid line count
 */
static uint32_t _axis_test_vertical_grid_line_count(DvzAxis* axis)
{
    ANN(axis);
    ANN(axis->grid_visual);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    uint32_t count = 0;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_x <= span_y && span_y > 1e-6f)
            count++;
    }
    return count;
}


/**
 * Return the number of horizontal grid lines emitted by one Y axis visual.
 *
 * @param axis the Y axis
 * @return horizontal grid line count
 */
static uint32_t _axis_test_horizontal_grid_line_count(DvzAxis* axis)
{
    ANN(axis);
    ANN(axis->grid_visual);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    uint32_t count = 0;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
        }
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_y <= span_x && span_x > 1e-6f)
            count++;
    }
    return count;
}


/**
 * Return whether a vertical grid line exists near one expected center.
 *
 * @param axis the X axis
 * @param expected_x expected source visual x coordinate
 * @param tolerance accepted absolute visual-coordinate distance
 * @param out_x closest matching grid-line center, or NULL
 * @return whether a matching vertical grid line was found
 */
static bool _axis_test_find_vertical_grid_center(
    DvzAxis* axis, float expected_x, float tolerance, float* out_x)
{
    ANN(axis);
    ANN(axis->grid_visual);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    float best_x = 0.0f;
    float best_distance = 1e9f;
    bool found = false;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_x > span_y || span_y <= 1e-6f)
            continue;
        float center_x = 0.5f * (min_x + max_x);
        float distance = fabsf(center_x - expected_x);
        if (distance < best_distance)
        {
            best_distance = distance;
            best_x = center_x;
            found = true;
        }
    }
    if (out_x != NULL)
        *out_x = best_x;
    return found && best_distance <= tolerance;
}


/**
 * Return whether a horizontal grid line exists near one expected center.
 *
 * @param axis the Y axis
 * @param expected_y expected source visual y coordinate
 * @param tolerance accepted absolute visual-coordinate distance
 * @param out_y closest matching grid-line center, or NULL
 * @return whether a matching horizontal grid line was found
 */
static bool _axis_test_find_horizontal_grid_center(
    DvzAxis* axis, float expected_y, float tolerance, float* out_y)
{
    ANN(axis);
    ANN(axis->grid_visual);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    float best_y = 0.0f;
    float best_distance = 1e9f;
    bool found = false;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_y > span_x || span_x <= 1e-6f)
            continue;
        float center_y = 0.5f * (min_y + max_y);
        float distance = fabsf(center_y - expected_y);
        if (distance < best_distance)
        {
            best_distance = distance;
            best_y = center_y;
            found = true;
        }
    }
    if (out_y != NULL)
        *out_y = best_y;
    return found && best_distance <= tolerance;
}


/**
 * Return the source-coordinate bounds for a vertical grid line.
 *
 * @param axis the X axis
 * @param expected_x expected grid center
 * @param tolerance accepted center tolerance
 * @param out_min_y output minimum y
 * @param out_max_y output maximum y
 * @return whether a matching grid line was found
 */
static bool _axis_test_vertical_grid_bounds(
    DvzAxis* axis, float expected_x, float tolerance, float* out_min_y, float* out_max_y)
{
    ANN(axis);
    ANN(axis->grid_visual);
    ANN(out_min_y);
    ANN(out_max_y);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    float best_distance = 1e9f;
    bool found = false;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_x > span_y || span_y <= 1e-6f)
            continue;
        float distance = fabsf(0.5f * (min_x + max_x) - expected_x);
        if (distance < best_distance)
        {
            best_distance = distance;
            *out_min_y = min_y;
            *out_max_y = max_y;
            found = true;
        }
    }
    return found && best_distance <= tolerance;
}


/**
 * Return the source-coordinate bounds for a horizontal grid line.
 *
 * @param axis the Y axis
 * @param expected_y expected grid center
 * @param tolerance accepted center tolerance
 * @param out_min_x output minimum x
 * @param out_max_x output maximum x
 * @return whether a matching grid line was found
 */
static bool _axis_test_horizontal_grid_bounds(
    DvzAxis* axis, float expected_y, float tolerance, float* out_min_x, float* out_max_x)
{
    ANN(axis);
    ANN(axis->grid_visual);
    ANN(out_min_x);
    ANN(out_max_x);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    float best_distance = 1e9f;
    bool found = false;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_x = positions[3 * i + 0];
        float max_x = positions[3 * i + 0];
        float min_y = positions[3 * i + 1];
        float max_y = positions[3 * i + 1];
        for (uint32_t j = 1; j < 2; j++)
        {
            min_x = fminf(min_x, positions[3 * (i + j) + 0]);
            max_x = fmaxf(max_x, positions[3 * (i + j) + 0]);
            min_y = fminf(min_y, positions[3 * (i + j) + 1]);
            max_y = fmaxf(max_y, positions[3 * (i + j) + 1]);
        }
        float span_x = max_x - min_x;
        float span_y = max_y - min_y;
        if (span_y > span_x || span_x <= 1e-6f)
            continue;
        float distance = fabsf(0.5f * (min_y + max_y) - expected_y);
        if (distance < best_distance)
        {
            best_distance = distance;
            *out_min_x = min_x;
            *out_max_x = max_x;
            found = true;
        }
    }
    return found && best_distance <= tolerance;
}


/**
 * Return the expected pixel phase for a line width.
 *
 * @param width_px line width in pixels
 * @return zero for even-width lines, 0.5 for odd-width lines
 */
static float _axis_test_line_pixel_phase(float width_px)
{
    if (!(width_px > 0.0f) || !isfinite(width_px))
        return 0.5f;
    uint32_t rounded = (uint32_t)fmaxf(1.0f, floorf(width_px + 0.5f));
    return (rounded % 2u) == 0u ? 0.0f : 0.5f;
}


/**
 * Return whether one pixel coordinate lies on the expected line phase.
 *
 * @param pixel pixel-space center
 * @param phase expected pixel phase
 * @param tolerance accepted pixel-space distance
 * @return whether the center is snapped
 */
static bool _axis_test_pixel_phase_snapped(float pixel, float phase, float tolerance)
{
    float snapped = floorf(pixel - phase + 0.5f) + phase;
    return fabsf(pixel - snapped) <= tolerance;
}


/**
 * Check that grid quad centers project to stable pixel phases after panzoom.
 *
 * @param axis the axis owning the grid visual
 * @param dim grid-line varying dimension
 * @param extent full-panel inverse panzoom extent
 * @return whether every grid line center is pixel-phase snapped
 */
static bool
_axis_test_grid_centers_pixel_snapped(DvzAxis* axis, DvzDim dim, const float extent[4])
{
    ANN(axis);
    ANN(axis->panel);
    ANN(axis->grid_visual);
    ANN(extent);

    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->grid_visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->grid_visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;

    DvzRect plot_px = {0};
    if (!dvz_panel_plot_rect_px(axis->panel, &plot_px))
        return false;
    float pixel_span = dim == DVZ_DIM_X ? plot_px.width : plot_px.height;
    if (!(pixel_span > 0.0f) || !isfinite(pixel_span))
        return false;

    uint32_t lo_idx = dim == DVZ_DIM_X ? 0 : 2;
    uint32_t hi_idx = dim == DVZ_DIM_X ? 1 : 3;
    float range = extent[hi_idx] - extent[lo_idx];
    if (fabsf(range) <= 1e-12f || !isfinite(range))
        return false;

    float phase = _axis_test_line_pixel_phase(axis->style.grid_width);
    uint32_t coord_idx = dim == DVZ_DIM_X ? 0u : 1u;
    uint32_t checked = 0;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.grid_color, 4) != 0)
            continue;
        float min_coord = positions[3 * i + coord_idx];
        float max_coord = min_coord;
        for (uint32_t j = 1; j < 2; j++)
        {
            float coord = positions[3 * (i + j) + coord_idx];
            min_coord = fminf(min_coord, coord);
            max_coord = fmaxf(max_coord, coord);
        }
        float center = 0.5f * (min_coord + max_coord);
        float displayed = 2.0f * (center - 0.5f * (extent[lo_idx] + extent[hi_idx])) / range;
        float pixel = 0.5f * (displayed + 1.0f) * pixel_span;
        if (!_axis_test_pixel_phase_snapped(pixel, phase, 1e-3f))
            return false;
        checked++;
    }
    return checked > 0;
}


/**
 * Return a one-pixel source-coordinate tolerance for snapped grid centers.
 *
 * @param axis the axis
 * @param dim visual dimension
 * @param extent full-panel inverse panzoom extent
 * @return source-coordinate tolerance
 */
static float _axis_test_grid_snap_source_tolerance(
    DvzAxis* axis, DvzDim dim, const float extent[4])
{
    ANN(axis);
    ANN(axis->panel);
    ANN(extent);
    DvzRect plot_px = {0};
    if (!dvz_panel_plot_rect_px(axis->panel, &plot_px))
        return 1e-3f;
    float pixel_span = dim == DVZ_DIM_X ? plot_px.width : plot_px.height;
    uint32_t lo_idx = dim == DVZ_DIM_X ? 0 : 2;
    uint32_t hi_idx = dim == DVZ_DIM_X ? 1 : 3;
    float range = fabsf(extent[hi_idx] - extent[lo_idx]);
    if (!(pixel_span > 0.0f) || !isfinite(pixel_span) || !(range > 0.0f) || !isfinite(range))
        return 1e-3f;
    return 1.1f * range / pixel_span;
}


/**
 * Return whether a fixed major tick exists near one expected center.
 *
 * @param axis the axis
 * @param expected expected fixed visual coordinate
 * @param tolerance accepted absolute visual-coordinate distance
 * @param out_coord closest matching tick center, or NULL
 * @return whether a matching fixed tick was found
 */
static bool _axis_test_find_major_tick_center(
    DvzAxis* axis, float expected, float tolerance, float* out_coord)
{
    ANN(axis);
    ANN(axis->visual);
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    int res = dvz_visual_data(axis->visual, "position", &positions_view);
    ASSERT(res == 0);
    res = dvz_visual_data(axis->visual, "color", &colors_view);
    ASSERT(res == 0);
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    float best = 0.0f;
    float best_distance = 1e9f;
    bool found = false;
    for (uint32_t i = 0; i + 1 < positions_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.major_tick_color, 4) != 0)
            continue;
        float min_coord = positions[3 * i + (uint32_t)axis->dim];
        float max_coord = min_coord;
        for (uint32_t j = 1; j < 2; j++)
        {
            float coord = positions[3 * (i + j) + (uint32_t)axis->dim];
            min_coord = fminf(min_coord, coord);
            max_coord = fmaxf(max_coord, coord);
        }
        float center = 0.5f * (min_coord + max_coord);
        float distance = fabsf(center - expected);
        if (distance < best_distance)
        {
            best_distance = distance;
            best = center;
            found = true;
        }
    }
    if (out_coord != NULL)
        *out_coord = best;
    return found && best_distance <= tolerance;
}


/**
 * Project one visual-space position with the same MVP uploaded for APPLY visuals.
 *
 * @param mvp panel MVP
 * @param position visual-space position
 * @param dim output coordinate dimension
 * @param out_coord projected coordinate before Vulkan Y/depth correction
 * @return whether the coordinate was written
 */
static bool _axis_test_apply_mvp_coord(
    DvzMVP* mvp, const vec3 position, DvzDim dim, float* out_coord)
{
    ANN(mvp);
    ANN(out_coord);
    uint32_t coord = (uint32_t)dim;
    if (coord > (uint32_t)DVZ_DIM_Z)
        return false;

    vec4 p = {position[0], position[1], position[2], 1.0f};
    vec4 tmp0 = {0};
    vec4 tmp1 = {0};
    vec4 clip = {0};
    glm_mat4_mulv(mvp->model, p, tmp0);
    glm_mat4_mulv(mvp->view, tmp0, tmp1);
    glm_mat4_mulv(mvp->proj, tmp1, clip);
    if (!isfinite(clip[coord]) || !isfinite(clip[3]) || fabsf(clip[3]) <= 1e-12f)
        return false;
    *out_coord = clip[coord] / clip[3];
    return isfinite(*out_coord);
}


/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

int test_axis_domain_and_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);
    AT(axis->enabled);
    AT(axis->visual != NULL);
    AT(axis->visual->type == DVZ_VISUAL_TYPE_PATH);
    AT(axis->grid_visual != NULL);
    AT(axis->grid_visual->type == DVZ_VISUAL_TYPE_PATH);
    AT(panel->visual_count == 2);
    DvzGeneratedVisualPolicy marks_policy =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_MARKS);
    DvzGeneratedVisualPolicy grid_policy =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_AXIS_GRID);
    AT(panel->visuals[0].z_layer == marks_policy.z_layer);
    AT(panel->visuals[1].z_layer == grid_policy.z_layer);
    AT(panel->visuals[0].has_generated_role);
    AT(panel->visuals[1].has_generated_role);
    AT(panel->visuals[0].generated_role == DVZ_GENERATED_VISUAL_AXIS_MARKS);
    AT(panel->visuals[1].generated_role == DVZ_GENERATED_VISUAL_AXIS_GRID);
    AT(panel->visuals[0].controller_mode == DVZ_CONTROLLER_FIXED);
    AT(panel->visuals[1].controller_mode == DVZ_CONTROLLER_APPLY);
    AT(panel->visuals[0].coord_space == DVZ_VISUAL_COORD_VIEW);
    AT(panel->visuals[1].coord_space == DVZ_VISUAL_COORD_VIEW);
    AT(marks_policy.clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PANEL);
    AT(marks_policy.viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_PANEL);
    AT(grid_policy.clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PLOT);
    AT(grid_policy.viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_PLOT);

    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count >= 5);
    AT(axis->visual->visible);
    AT(dvz_visual_alpha_mode(axis->visual) == DVZ_ALPHA_BLENDED);
    AT(axis->visual->attrs[0].item_count > 0);
    AT(_axis_test_inward_tick_line_count(axis) >= 8);
    AT(_axis_test_inward_minor_tick_line_count(axis) > 0);

    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->grid_visual->visible);
    AT(dvz_visual_alpha_mode(axis->grid_visual) == DVZ_ALPHA_BLENDED);
    AT(axis->grid_visual->attrs[0].item_count > 0);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_minor_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);

    _scene_prepare_axis_visuals(figure);
    uint32_t minor_count = _axis_test_inward_minor_tick_line_count(axis);
    AT(minor_count > 0);

    DvzAxisStyle style = axis->style;
    style.show_minor_ticks = false;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_axis_test_inward_minor_tick_line_count(axis) == 0);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Return the expected outer and inner tick offsets from the plot edge, positive inside.
 *
 * The outward part starts on the tick origin (the spine centre, or the plot edge without a
 * spine); the inward part starts on the plot edge.
 *
 * @param direction the tick direction
 * @param length tick length in pixels
 * @param origin distance from the plot edge to the tick origin, outside, in pixels
 * @param out_lo output outer offset
 * @param out_hi output inner offset
 */
static void _axis_test_expected_span(
    DvzAxisTickDirection direction, float length, float origin, float* out_lo, float* out_hi)
{
    switch (direction)
    {
    case DVZ_AXIS_TICK_DIRECTION_IN:
        *out_lo = 0.0f;
        *out_hi = length;
        break;
    case DVZ_AXIS_TICK_DIRECTION_INOUT:
        *out_lo = -origin - 0.5f * length;
        *out_hi = 0.5f * length;
        break;
    default:
        *out_lo = -origin - length;
        *out_hi = -origin;
        break;
    }
}



/**
 * Return the distance from the low plot edge to the drawn spine centre of one axis.
 *
 * @param axis the axis
 * @return spine centre offset outside the plot in panel pixels, or -1 without a spine segment
 */
static float _axis_test_spine_offset_px(DvzAxis* axis)
{
    ANN(axis);
    DvzPanelFrameResolved snapshot = {0};
    if (!_scene_panel_frame_snapshot(axis->panel, &snapshot))
        return -1.0f;
    DvzVisualDataView positions_view = {0};
    DvzVisualDataView colors_view = {0};
    if (dvz_visual_data(axis->visual, "position", &positions_view) != 0 ||
        dvz_visual_data(axis->visual, "color", &colors_view) != 0)
        return -1.0f;
    const float* positions = (const float*)positions_view.data;
    const uint8_t* colors = (const uint8_t*)colors_view.data;
    bool x_axis = axis->dim == DVZ_DIM_X;
    uint32_t across = x_axis ? 1u : 0u;
    float edge = x_axis ? snapshot.plot_view[2] : snapshot.plot_view[0];
    float half_span = 0.5f * (x_axis ? snapshot.panel_px.height : snapshot.panel_px.width);
    // The spine runs along the axis: both ends share the across coordinate (ticks do not).
    for (uint32_t i = 0; i + 1 < colors_view.item_count; i += 2)
    {
        if (memcmp(&colors[4 * i], axis->style.spine_color, 4) != 0 ||
            positions[3 * i + across] != positions[3 * (i + 1) + across])
            continue;
        return (edge - positions[3 * i + across]) * half_span;
    }
    return -1.0f;
}



/**
 * Return how far the drawn spine and outward ticks of one low-side axis reach past the plot.
 *
 * @param axis the bottom or left axis
 * @return outward mark extent in scaled panel pixels
 */
static float _axis_test_marks_px(DvzAxis* axis)
{
    ANN(axis);
    float scale = axis->panel != NULL && axis->panel->figure != NULL
                      ? _scene_scale_or_one(axis->panel->figure->user_scale)
                      : 1.0f;
    float ticks = _axis_tick_outward_px(axis) * scale;
    float origin = axis->style.show_spine ? _axis_test_spine_offset_px(axis) : -1.0f;
    if (origin < 0.0f)
        return ticks;
    return origin + fmaxf(0.5f * axis->style.spine_width * scale, ticks);
}



/**
 * Tick directions place major and minor ticks across the plot edge, on both axes and at user
 * scale 1 and 2, and move the tick labels past the outward part.
 *
 * @param suite the test suite
 * @param item the test item
 * @return zero on success
 */
static int test_axis_tick_direction(TstContext* suite, const TstCase* item)
{
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0) == 0);
    DvzAxis* axes[2] = {dvz_panel_axis(panel, DVZ_DIM_X), dvz_panel_axis(panel, DVZ_DIM_Y)};
    ANN(axes[0]);
    ANN(axes[1]);

    // The approved default is outward for both roles.
    DvzAxisStyle defaults = dvz_axis_style();
    AT(defaults.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    AT(defaults.minor_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    AT(axes[0]->style.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    AT(axes[1]->style.minor_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);

    const DvzAxisTickDirection dirs[3] = {
        DVZ_AXIS_TICK_DIRECTION_OUT, DVZ_AXIS_TICK_DIRECTION_IN, DVZ_AXIS_TICK_DIRECTION_INOUT};
    const uint8_t major_color[4] = {200, 10, 10, 255};
    const uint8_t minor_color[4] = {10, 200, 10, 255};
    for (uint32_t si = 0; si < 2; si++)
    {
        float scale = si == 0 ? 1.0f : 2.0f;
        figure->user_scale = scale;
        for (uint32_t a = 0; a < 2; a++)
        {
            DvzAxis* axis = axes[a];
            for (uint32_t d = 0; d < 3; d++)
            {
                DvzAxisStyle style = dvz_axis_style();
                memcpy(style.major_tick_color, major_color, 4);
                memcpy(style.minor_tick_color, minor_color, 4);
                // The roles are independent: minor ticks use the next direction.
                style.major_tick_direction = dirs[d];
                style.minor_tick_direction = dirs[(d + 1) % 3];
                for (uint32_t sp = 0; sp < 2; sp++)
                {
                    // The spine lies just outside the plot; outward ticks start on its snapped
                    // centre. Without a spine they start on the plot edge.
                    style.show_spine = sp == 0;
                    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
                    (void)_scene_figure_resolve_layouts(figure);
                    _scene_prepare_axis_visuals(figure);
                    float origin = 0.0f;
                    if (style.show_spine)
                    {
                        origin = _axis_test_spine_offset_px(axis);
                        // The raster boundary differs from the layout edge by at most half a pixel.
                        float width = fmaxf(1.0f, roundf(style.spine_width * scale));
                        AT(fabsf(origin - 0.5f * width) <= 0.5f + 1e-3f);
                    }
                    else
                        AT(_axis_test_spine_offset_px(axis) < 0.0f);

                    float lo = 0.0f, hi = 0.0f, exp_lo = 0.0f, exp_hi = 0.0f;
                    uint32_t n = _axis_test_tick_span_px(axis, major_color, &lo, &hi);
                    AT(n > 0 && n != UINT32_MAX);
                    _axis_test_expected_span(
                        style.major_tick_direction, style.major_tick_length * scale, origin,
                        &exp_lo, &exp_hi);
                    AC(lo, exp_lo, 1e-2f);
                    AC(hi, exp_hi, 1e-2f);
                    // Outward ticks never reach into the plot with a spine; the old origin (the
                    // plot edge) did.
                    if (style.show_spine &&
                        style.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT)
                    {
                        AT(hi <= 1e-3f);
                        AC(hi, -origin, 1e-3f);
                        AC(hi - lo, style.major_tick_length * scale, 1e-2f);
                    }
                    n = _axis_test_tick_span_px(axis, minor_color, &lo, &hi);
                    AT(n > 0 && n != UINT32_MAX);
                    _axis_test_expected_span(
                        style.minor_tick_direction, style.minor_tick_length * scale, origin,
                        &exp_lo, &exp_hi);
                    AC(lo, exp_lo, 1e-2f);
                    AC(hi, exp_hi, 1e-2f);

                    // Tick labels sit the tick gap past the drawn spine and outward ticks.
                    float major_lo = 0.0f, minor_lo = 0.0f, unused = 0.0f;
                    _axis_test_expected_span(
                        style.major_tick_direction, style.major_tick_length, 0.0f, &major_lo,
                        &unused);
                    _axis_test_expected_span(
                        style.minor_tick_direction, style.minor_tick_length, 0.0f, &minor_lo,
                        &unused);
                    float outward = fmaxf(0.0f, fmaxf(-major_lo, -minor_lo));
                    AC(_axis_tick_outward_px(axis), outward, 1e-6f);
                    float marks = outward * scale;
                    if (style.show_spine)
                        marks = origin + fmaxf(0.5f * style.spine_width * scale, outward * scale);
                    DvzRect plot = {0};
                    AT(dvz_panel_plot_rect_px(panel, &plot));
                    AT(axis->text_count > 0);
                    float offset = a == 0 ? axis->text_positions[0][1] - (plot.y + plot.height)
                                          : plot.x - axis->text_positions[0][0];
                    AC(offset, marks + style.tick_gap_px * scale, 1e-3f);
                }
            }
        }
    }
    figure->user_scale = 1.0f;

    // Log minor ticks follow the minor direction; hiding them removes them on log axes too.
    DvzAxisScaleDesc log_scale = dvz_axis_scale_desc();
    log_scale.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 1000.0) == 0);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log_scale) == DVZ_OK);
    DvzAxisStyle style = dvz_axis_style();
    memcpy(style.major_tick_color, major_color, 4);
    memcpy(style.minor_tick_color, minor_color, 4);
    style.major_tick_direction = DVZ_AXIS_TICK_DIRECTION_OUT;
    style.minor_tick_direction = DVZ_AXIS_TICK_DIRECTION_IN;
    AT(dvz_axis_set_style(axes[0], &style) == DVZ_OK);
    (void)_scene_figure_resolve_layouts(figure);
    _scene_prepare_axis_visuals(figure);
    AT(axes[0]->minor_tick_count > 0);
    float lo = 0.0f, hi = 0.0f;
    uint32_t n = _axis_test_tick_span_px(axes[0], minor_color, &lo, &hi);
    AT(n > 0 && n != UINT32_MAX);
    AC(lo, 0.0f, 1e-2f);
    AC(hi, style.minor_tick_length, 1e-2f);
    n = _axis_test_tick_span_px(axes[0], major_color, &lo, &hi);
    AT(n > 0 && n != UINT32_MAX);
    float origin = _axis_test_spine_offset_px(axes[0]);
    AT(origin >= 0.5f * style.spine_width - 1e-3f);
    AC(lo, -origin - style.major_tick_length, 1e-2f);
    AC(hi, -origin, 1e-2f);
    style.show_minor_ticks = false;
    AT(dvz_axis_set_style(axes[0], &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_axis_test_tick_span_px(axes[0], minor_color, &lo, &hi) == 0);
    AT(_axis_test_tick_span_px(axes[0], major_color, &lo, &hi) > 0);

    // Unknown directions are refused and the previous style is kept.
    DvzAxisStyle bad = style;
    bad.major_tick_direction = (DvzAxisTickDirection)7;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axes[0], &bad) == DVZ_ERROR);
    bad = style;
    bad.minor_tick_direction = (DvzAxisTickDirection)3;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axes[0], &bad) == DVZ_ERROR);
    AT(axes[0]->style.minor_tick_direction == DVZ_AXIS_TICK_DIRECTION_IN);

    // A style built before the direction fields gets outward ticks.
    DvzAxisStyle legacy = style;
    legacy.struct_size = (uint32_t)offsetof(DvzAxisStyle, major_tick_direction);
    legacy.spine_width = 3.0f;
    AT(dvz_axis_set_style(axes[0], &legacy) == DVZ_OK);
    AT(axes[0]->style.struct_size == DVZ_STRUCT_SIZE(DvzAxisStyle));
    AC(axes[0]->style.spine_width, 3.0f, 1e-6f);
    AT(axes[0]->style.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    AT(axes[0]->style.minor_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    // The guide dash era size also gets outward ticks.
    legacy.struct_size = (uint32_t)offsetof(DvzAxisStyle, grid_dash);
    AT(dvz_axis_set_style(axes[0], &legacy) == DVZ_OK);
    AT(axes[0]->style.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);

    dvz_scene_destroy(scene);
    return 0;
}



static int test_axis_spine_draws_after_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);

    DvzAxisStyle style = axis->style;
    style.spine_color[0] = 10;
    style.spine_color[1] = 20;
    style.spine_color[2] = 30;
    style.spine_color[3] = 255;
    style.major_tick_color[0] = 40;
    style.major_tick_color[1] = 50;
    style.major_tick_color[2] = 60;
    style.major_tick_color[3] = 255;
    style.minor_tick_color[0] = 70;
    style.minor_tick_color[1] = 80;
    style.minor_tick_color[2] = 90;
    style.minor_tick_color[3] = 255;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);

    _scene_prepare_axis_visuals(figure);
    AT(axis->visual->visible);
    AT(_axis_test_rect_color_matches(axis, 0, axis->style.major_tick_color));
    AT(_axis_test_inward_minor_tick_line_count(axis) > 0);
    AT(_axis_test_last_rect_color_matches(axis, axis->style.spine_color));

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_tick_density_tracks_panel_size(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* narrow_scene = dvz_scene();
    ANN(narrow_scene);
    DvzFigure* narrow_figure = dvz_figure(narrow_scene, 300, 400, 0);
    ANN(narrow_figure);
    DvzPanel* narrow_panel = dvz_panel(narrow_figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(narrow_panel);
    AT(dvz_panel_set_domain(narrow_panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* narrow_axis = dvz_panel_axis(narrow_panel, DVZ_DIM_X);
    ANN(narrow_axis);
    _scene_prepare_axis_visuals(narrow_figure);
    uint32_t narrow_count = _axis_test_inward_tick_line_count(narrow_axis);

    DvzScene* wide_scene = dvz_scene();
    ANN(wide_scene);
    DvzFigure* wide_figure = dvz_figure(wide_scene, 1300, 400, 0);
    ANN(wide_figure);
    DvzPanel* wide_panel = dvz_panel(wide_figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(wide_panel);
    AT(dvz_panel_set_domain(wide_panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* wide_axis = dvz_panel_axis(wide_panel, DVZ_DIM_X);
    ANN(wide_axis);
    _scene_prepare_axis_visuals(wide_figure);
    uint32_t wide_count = _axis_test_inward_tick_line_count(wide_axis);

    AT(wide_count > narrow_count);
    AT(wide_count >= 8);

    dvz_figure_resize(wide_figure, 300, 400);
    _scene_prepare_axis_visuals(wide_figure);
    uint32_t resized_count = _axis_test_inward_tick_line_count(wide_axis);
    AT(resized_count < wide_count);
    AT(resized_count == narrow_count);

    dvz_scene_destroy(wide_scene);
    dvz_scene_destroy(narrow_scene);
    return 0;
}


static int test_axis_text_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, 1.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(y_axis);
    AT(dvz_axis_set_label(axis, "Time") == DVZ_OK);
    AT(dvz_axis_set_label(y_axis, "Value") == DVZ_OK);

    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);
    ANN(y_axis->text_visual);
    AT(axis->text_visual->type == DVZ_VISUAL_TYPE_TEXT);
    AT(axis->text_visual->visible);
    AT(y_axis->text_visual->visible);
    AT(_visual_family_state(axis->text_visual)->text.string_count == axis->tick_count + 1);
    AT(strcmp(_visual_family_state(axis->text_visual)->text.strings[axis->tick_count], "Time") == 0);
    AT(_visual_family_state(y_axis->text_visual)->text.string_count == y_axis->tick_count + 1);
    AT(strcmp(
           _visual_family_state(y_axis->text_visual)->text.strings[y_axis->tick_count],
           "Value") == 0);
    DvzVisualDataView position_view = {0};
    AT(dvz_visual_data(axis->text_visual, "position", &position_view) == 0);
    AT(position_view.item_count == _visual_family_state(axis->text_visual)->text.string_count);
    const float* positions = (const float*)position_view.data;
    float first_x_tick_y = positions[1];
    float x_label_y = positions[3 * axis->tick_count + 1];
    AT(x_label_y > first_x_tick_y + axis->style.tick_size_px);

    DvzVisualDataView y_position_view = {0};
    AT(dvz_visual_data(y_axis->text_visual, "position", &y_position_view) == 0);
    AT(y_position_view.item_count == _visual_family_state(y_axis->text_visual)->text.string_count);
    const float* y_positions = (const float*)y_position_view.data;
    float first_y_tick_x = y_positions[0];
    float y_label_x = y_positions[3 * y_axis->tick_count + 0];
    AT(y_label_x < first_y_tick_x - y_axis->style.tick_size_px);

    DvzVisualDataView y_angle_view = {0};
    AT(dvz_visual_data(y_axis->text_visual, "angle", &y_angle_view) == 0);
    AT(y_angle_view.item_count == _visual_family_state(y_axis->text_visual)->text.string_count);
    const float* y_angles = (const float*)y_angle_view.data;
    AC(y_angles[y_axis->tick_count], +1.57079632679f, 1e-6f);

    _scene_prepare_text_visuals(figure);
    AT(_visual_family_state(axis->text_visual)->text.glyph_visual != NULL);
    AT(_visual_family_state(axis->text_visual)->text.glyph_visual->visible);

    AT(dvz_axis_set_visible(axis, false) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(!axis->text_visual->visible);
    _scene_prepare_text_visuals(figure);
    AT(!_visual_family_state(axis->text_visual)->text.glyph_visual->visible);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_hidden_tick_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzAxisStyle defaults = dvz_axis_style();
    AT(defaults.show_tick_labels);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, 1.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(x_axis->style.show_tick_labels);

    // Baseline with tick labels: one string per tick plus the axis label.
    AT(dvz_axis_set_label(x_axis, "Time") == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    ANN(x_axis->text_visual);
    AT(x_axis->text_visual->visible);
    AT(_visual_family_state(x_axis->text_visual)->text.string_count == x_axis->tick_count + 1);
    _scene_prepare_text_visuals(figure);
    ANN(_visual_family_state(x_axis->text_visual)->text.glyph_visual);
    AT(_visual_family_state(x_axis->text_visual)->text.glyph_visual->visible);
    uint32_t major_count = _axis_test_inward_tick_line_count(x_axis);
    uint32_t minor_count = _axis_test_inward_minor_tick_line_count(x_axis);
    AT(major_count > 0);
    AT(minor_count > 0);
    DvzPanelReserve shown = {0};
    AT(dvz_panel_get_reserve(panel, &shown));
    uint64_t version = x_axis->version;

    // Hidden tick labels: only the axis label remains, ticks and spine unchanged.
    DvzAxisStyle style = x_axis->style;
    style.show_tick_labels = false;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    AT(x_axis->dirty);
    AT(x_axis->version > version);
    _scene_prepare_axis_visuals(figure);
    AT(x_axis->text_visual->visible);
    AT(_visual_family_state(x_axis->text_visual)->text.string_count == 1);
    AT(strcmp(_visual_family_state(x_axis->text_visual)->text.strings[0], "Time") == 0);
    AT(_axis_test_inward_tick_line_count(x_axis) == major_count);
    AT(_axis_test_inward_minor_tick_line_count(x_axis) == minor_count);
    AT(_axis_test_last_rect_color_matches(x_axis, x_axis->style.spine_color));
    DvzPanelReserve labelled = {0};
    AT(dvz_panel_get_reserve(panel, &labelled));
    AT(labelled.bottom_px < shown.bottom_px - 1.0f);
    AT(labelled.bottom_px >= style.label_gap_px + style.label_size_px);
    AT(fabsf(labelled.left_px - shown.left_px) < 1e-3f);
    // The along-axis end overhang is unchanged so shared-axis panels keep equal plot widths.
    AT(shown.right_px > 0.0f);
    AC(labelled.right_px, shown.right_px, 1e-3f);
    AC(labelled.top_px, shown.top_px, 1e-3f);

    // Neither tick labels nor axis label: no text, reserve is spine plus tick length.
    AT(dvz_axis_set_label(x_axis, "") == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(!x_axis->text_visual->visible);
    AT(_axis_test_inward_tick_line_count(x_axis) == major_count);
    DvzPanelReserve bare = {0};
    AT(dvz_panel_get_reserve(panel, &bare));
    float tick_length = fmaxf(style.major_tick_length, style.minor_tick_length);
    AC(bare.bottom_px, tick_length + style.spine_width, 1e-3f);
    AT(bare.bottom_px < labelled.bottom_px);
    AC(bare.right_px, shown.right_px, 1e-3f);
    _scene_prepare_text_visuals(figure);
    AT(!_visual_family_state(x_axis->text_visual)->text.glyph_visual->visible);

    // Restoring tick labels restores the text and the reserve.
    style.show_tick_labels = true;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    AT(dvz_axis_set_label(x_axis, "Time") == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(x_axis->text_visual->visible);
    AT(_visual_family_state(x_axis->text_visual)->text.string_count == x_axis->tick_count + 1);
    DvzPanelReserve restored = {0};
    AT(dvz_panel_get_reserve(panel, &restored));
    AC(restored.bottom_px, shown.bottom_px, 1e-3f);
    AC(restored.right_px, shown.right_px, 1e-3f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Compute the rendered rotated layout-box bounds of one axis text item.
 *
 * Mirrors the glyph shader: local y-down offsets (lx, ly) map to panel pixels by
 * (cos a * lx + sin a * ly, -sin a * lx + cos a * ly), i.e. positive angles rotate
 * counter-clockwise on screen.
 *
 * @param axis the axis
 * @param index text item index
 * @param out_box output bounding box as x0, y0, x1, y1 in panel pixels
 * @return whether the item could be measured
 */
static bool _axis_test_rotated_item_box(DvzAxis* axis, uint32_t index, float out_box[4])
{
    ANN(axis);
    if (index >= axis->text_count)
        return false;
    float sizes_max = 0.0f;
    for (uint32_t i = 0; i < axis->text_count; i++)
        sizes_max = fmaxf(sizes_max, axis->text_sizes[i]);
    DvzTextLineBox line = {0};
    if (!_text_visual_measure_line_box(
            axis->panel->figure, axis->text_visual, axis->text_labels[index],
            axis->text_sizes[index], sizes_max, &line))
        return false;
    float w = line.layout_width;
    float h = line.layout_height;
    float a = axis->text_angles[index];
    float c = cosf(a);
    float s = sinf(a);
    float ax = axis->text_anchors[index][0];
    float ay = axis->text_anchors[index][1];
    // The rotated box is the text box: the layout width by the ascent and descent of the label.
    float lx[2] = {-ax * w, (1.0f - ax) * w};
    float ly[2] = {line.baseline - line.ascent - ay * h, line.baseline + line.descent - ay * h};
    out_box[0] = out_box[1] = +INFINITY;
    out_box[2] = out_box[3] = -INFINITY;
    for (uint32_t i = 0; i < 2; i++)
    {
        for (uint32_t j = 0; j < 2; j++)
        {
            float x = axis->text_positions[index][0] + c * lx[i] + s * ly[j];
            float y = axis->text_positions[index][1] - s * lx[i] + c * ly[j];
            out_box[0] = fminf(out_box[0], x);
            out_box[1] = fminf(out_box[1], y);
            out_box[2] = fmaxf(out_box[2], x);
            out_box[3] = fmaxf(out_box[3], y);
        }
    }
    return true;
}


/**
 * Check Matplotlib-style rotated X tick-label placement for all tick labels.
 *
 * @param panel the panel
 * @param axis the X axis
 * @param values tick values
 * @param count tick count
 * @param edge horizontal box fraction on the tick (0 left, 0.5 centre, 1 right)
 * @param out_max_height output tallest rotated box height
 * @return whether every label matches within 0.5 px
 */
static bool _axis_test_rotated_labels_match(
    DvzPanel* panel, DvzAxis* axis, const double* values, uint32_t count, float edge,
    float* out_max_height)
{
    DvzRect plot = {0};
    double x_min = 0.0;
    double x_max = 0.0;
    if (!dvz_panel_plot_rect_px(panel, &plot) ||
        !dvz_panel_visible_domain(panel, DVZ_DIM_X, &x_min, &x_max))
        return false;
    // The tick-label line sits the tick gap past the drawn spine and outward ticks.
    float line_y = plot.y + plot.height + axis->style.tick_gap_px + _axis_test_marks_px(axis);
    float max_height = 0.0f;
    if (axis->text_count < count)
        return false;
    for (uint32_t i = 0; i < count; i++)
    {
        float box[4] = {0};
        if (!_axis_test_rotated_item_box(axis, i, box))
            return false;
        float tick_x = plot.x + (float)((values[i] - x_min) / (x_max - x_min)) * plot.width;
        float anchor_x = box[0] + edge * (box[2] - box[0]);
        if (fabsf(anchor_x - tick_x) > 0.5f || fabsf(box[1] - line_y) > 0.5f)
        {
            log_error(
                "rotated label %u: anchor x %.2f tick %.2f top %.2f line %.2f", i, anchor_x,
                tick_x, box[1], line_y);
            return false;
        }
        // The recorded guide box matches the rendered rotated box.
        if (!axis->text_box_valid[i] || fabsf(axis->text_boxes[i][0] - box[0]) > 0.5f ||
            fabsf(axis->text_boxes[i][1] - box[1]) > 0.5f ||
            fabsf(axis->text_boxes[i][0] + axis->text_boxes[i][2] - box[2]) > 0.5f ||
            fabsf(axis->text_boxes[i][1] + axis->text_boxes[i][3] - box[3]) > 0.5f)
            return false;
        max_height = fmaxf(max_height, box[3] - box[1]);
    }
    if (out_max_height != NULL)
        *out_max_height = max_height;
    return true;
}


/**
 * Tick labels lay out on Matplotlib's text box: the advance width by the ink of the label and of
 * "lp", from the font's glyph outline boxes.
 */
static int test_axis_tick_label_text_box(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzTextStyle text_style = {DVZ_STRUCT_INIT_FIELDS(DvzTextStyle)};
    DvzFont* font = _text_sdf_font(scene, &text_style);
    ANN(font);
    // Source Sans 3 outline boxes in font units of 1000, as FreeType reports them (Matplotlib's
    // FT2Font, unscaled): 'l' tops at 712, 'p' bottoms at -205, '(' tops at 732.
    float extent[2] = {0};
    AT(_scene_font_line_extent_em(font, "1400", extent));
    AC(extent[0], 0.712f, 1e-4f);
    AC(extent[1], 0.205f, 1e-4f);
    AT(_scene_font_line_extent_em(font, "(1)", extent));
    AC(extent[0], 0.732f, 1e-4f);
    AC(extent[1], 0.205f, 1e-4f);
    AT(_scene_font_line_extent_em(font, "-", extent));
    AC(extent[0], 0.712f, 1e-4f);
    AT(!_scene_font_line_extent_em(font, "1\n2", extent));

    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 2.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 2.0) == 0);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(y_axis);
    const double values[] = {0.0, 1.0, 2.0};
    const char* labels[] = {"0", "-0.5", "Egypt"};
    AT(dvz_axis_set_ticks(
           y_axis, &(DvzAxisTicks){
                       DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 3, .values = values,
                       .labels = labels}) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_axis_visuals(figure);
    AT(y_axis->text_count == 3);
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzTextLineBox line = {0};
        AT(_text_visual_measure_line_box(
            figure, y_axis->text_visual, labels[i], y_axis->text_sizes[i], y_axis->text_sizes[i],
            &line));
        // The layout box top is the 1 em ascender, so the baseline is 1 em below it.
        AC(line.baseline, y_axis->text_sizes[i], 1e-3f);
        AC(line.layout_height, y_axis->text_sizes[i], 1e-3f);
        // Y labels are centred halfway between the baseline and the text-box top, the same
        // for every label whose ink stays within "lp" (Matplotlib "center_baseline").
        AC(y_axis->text_anchors[i][0], 1.0f, 1e-6f);
        AC(y_axis->text_anchors[i][1], (line.baseline - 0.5f * line.ascent) / line.layout_height,
           1e-5f);
        AC(y_axis->text_anchors[i][1], 1.0f - 0.5f * 0.712f, 1e-3f);
    }

    // Bitmap text has no font outlines: its layout box stands in and placement is unchanged.
    DvzAxisStyle style = y_axis->style;
    style.text_renderer = DVZ_TEXT_RENDERER_SMALL_BITMAP_ATLAS;
    AT(dvz_axis_set_style(y_axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_axis_visuals(figure);
    DvzTextLineBox bitmap = {0};
    AT(!_text_visual_measure_line_box(
        figure, y_axis->text_visual, labels[0], y_axis->text_sizes[0], y_axis->text_sizes[0],
        &bitmap));
    AC(y_axis->text_anchors[0][1], 0.5f, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}



static int test_axis_rotated_tick_labels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzAxisStyle defaults = dvz_axis_style();
    AT(defaults.tick_label_angle == 0.0f);
    AT(defaults.tick_label_anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER);
    AT(DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER == 0);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, 1.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_label(x_axis, "Category") == DVZ_OK);

    const double values[] = {0.0, 2.5, 5.0, 7.5, 10.0};
    const char* labels[] = {"January", "Feb", "March 2026", "Apr", "Sept."};
    const uint32_t n = 5;
    AT(dvz_axis_set_ticks(
           x_axis, &(DvzAxisTicks){
                       DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = n, .values = values,
                       .labels = labels}) == DVZ_OK);

    // Baseline: unrotated, centred labels (unchanged default path).
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_axis_visuals(figure);
    AT(x_axis->text_count == n + 1);
    AT(!x_axis->rotated_extent_valid);
    for (uint32_t i = 0; i < x_axis->text_count; i++)
        AT(!x_axis->text_box_valid[i] && x_axis->text_angles[i] == 0.0f);
    // Unrotated labels hang from the top of their text box, which for Source Sans 3 lies below
    // the top of the em-high layout box (1 em ascender, 0.71 em "l").
    DvzTextLineBox line0 = {0};
    AT(_text_visual_measure_line_box(
        figure, x_axis->text_visual, labels[0], x_axis->text_sizes[0], x_axis->text_sizes[n],
        &line0));
    AC(x_axis->text_anchors[0][0], 0.5f, 1e-6f);
    AC(x_axis->text_anchors[0][1], (line0.baseline - line0.ascent) / line0.layout_height, 1e-5f);
    AT(x_axis->text_anchors[0][1] > 0.2f);
    DvzPanelReserve flat = {0};
    AT(dvz_panel_get_reserve(panel, &flat));
    float flat_label_y = x_axis->text_positions[n][1];
    // Guide text follows the drawn marks, whose spine snaps per layout.
    float flat_marks = _axis_test_marks_px(x_axis);
    DvzRect flat_plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &flat_plot));

    // 45 degrees, right anchor: right edge on the tick, top edge on the label line.
    DvzAxisStyle style = x_axis->style;
    style.tick_label_angle = (float)(M_PI / 4.0);
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    for (uint32_t k = 0; k < 3; k++)
        _scene_prepare_axis_visuals(figure);
    AT(x_axis->rotated_extent_valid);
    float height45 = 0.0f;
    AT(_axis_test_rotated_labels_match(panel, x_axis, values, n, 1.0f, &height45));
    AC(height45, x_axis->rotated_label_height_px, 1e-3f);
    // The axis label is not a rotated tick label.
    AT(!x_axis->text_box_valid[n]);
    AT(x_axis->text_angles[n] == 0.0f);
    DvzPanelReserve r45 = {0};
    AT(dvz_panel_get_reserve(panel, &r45));
    // The reserve grows by exactly (rotated height - unrotated height).
    AC(r45.bottom_px - flat.bottom_px, height45 - style.tick_size_px, 1e-3f);
    AT(r45.bottom_px > flat.bottom_px + 10.0f);
    // The axis label moves down with the reserve.
    DvzRect plot45 = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot45));
    AT(plot45.height < flat_plot.height - 10.0f);
    AC(x_axis->text_positions[n][1] - (plot45.y + plot45.height) - _axis_test_marks_px(x_axis),
       flat_label_y - (flat_plot.y + flat_plot.height) - flat_marks + height45 -
           style.tick_size_px,
       1e-3f);
    // "January" at x = 0 extends left of the plot: the left reserve covers it.
    AT(x_axis->rotated_overhang_lo_px > 0.0f);
    AT(r45.left_px >= x_axis->rotated_overhang_lo_px);
    AT(x_axis->text_boxes[0][0] >= -1e-3f);
    AT(fabsf(x_axis->rotated_overhang_hi_px) < 1e-3f);

    // Guide/hit-test boxes follow the rotated boxes.
    DvzPanelFrameSnapshot* frame = dvz_panel_resolve_frame(panel);
    ANN(frame);
    uint32_t matched = 0;
    for (uint32_t g = 0; g < dvz_panel_frame_guide_count(frame); g++)
    {
        DvzGuideLayout layout = {0};
        AT(dvz_panel_frame_guide_layout(frame, g, &layout));
        if (layout.role != DVZ_GUIDE_ROLE_AXIS_TICK_LABEL || layout.item_index >= n ||
            strcmp(layout.label, labels[layout.item_index]) != 0)
            continue;
        const float* box = x_axis->text_boxes[layout.item_index];
        AC(layout.box_px.x, box[0], 1e-3f);
        AC(layout.box_px.y, box[1], 1e-3f);
        AC(layout.box_px.width, box[2], 1e-3f);
        AC(layout.box_px.height, box[3], 1e-3f);
        matched++;
    }
    AT(matched == n);
    dvz_panel_frame_unref(frame);

    // 90 degrees, centre anchor: the box centre is on the tick.
    style.tick_label_angle = (float)(M_PI / 2.0);
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    for (uint32_t k = 0; k < 3; k++)
        _scene_prepare_axis_visuals(figure);
    float height90 = 0.0f;
    AT(_axis_test_rotated_labels_match(panel, x_axis, values, n, 0.5f, &height90));
    AT(height90 > height45);
    DvzPanelReserve r90 = {0};
    AT(dvz_panel_get_reserve(panel, &r90));
    AC(r90.bottom_px - flat.bottom_px, height90 - style.tick_size_px, 1e-3f);

    // -30 degrees, left anchor: the left edge is on the tick; the last label overhangs right.
    style.tick_label_angle = (float)(-M_PI / 6.0);
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    for (uint32_t k = 0; k < 3; k++)
        _scene_prepare_axis_visuals(figure);
    float height30 = 0.0f;
    AT(_axis_test_rotated_labels_match(panel, x_axis, values, n, 0.0f, &height30));
    DvzPanelReserve r30 = {0};
    AT(dvz_panel_get_reserve(panel, &r30));
    AC(r30.bottom_px - flat.bottom_px, height30 - style.tick_size_px, 1e-3f);
    AT(x_axis->rotated_overhang_hi_px > 0.0f);
    AT(r30.right_px >= x_axis->rotated_overhang_hi_px);
    AT(x_axis->text_boxes[n - 1][0] + x_axis->text_boxes[n - 1][2] <= 800.0f + 1e-3f);

    // Back to 0 degrees: the reserve and the placement return to the baseline.
    style.tick_label_angle = 0.0f;
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_axis_visuals(figure);
    DvzPanelReserve restored = {0};
    AT(dvz_panel_get_reserve(panel, &restored));
    AC(restored.bottom_px, flat.bottom_px, 1e-3f);
    AC(restored.left_px, flat.left_px, 1e-3f);
    AC(restored.right_px, flat.right_px, 1e-3f);
    AT(!x_axis->rotated_extent_valid);
    AC(x_axis->text_positions[n][1], flat_label_y, 1e-3f);

    // Unrotated left/right anchors put the label box edge on the tick.
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AC(x_axis->text_anchors[0][0], 1.0f, 1e-6f);
    AC(x_axis->text_anchors[0][1], (line0.baseline - line0.ascent) / line0.layout_height, 1e-5f);
    AT(x_axis->text_angles[0] == 0.0f);

    // Invalid values and the Y axis are refused; the previous style is kept.
    DvzAxisStyle bad = style;
    bad.tick_label_angle = NAN;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(x_axis, &bad) == DVZ_ERROR);
    bad = style;
    bad.tick_label_anchor = (DvzAxisTickLabelAnchor)7;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(x_axis, &bad) == DVZ_ERROR);
    AT(x_axis->style.tick_label_anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT);
    DvzAxisStyle y_style = y_axis->style;
    y_style.tick_label_angle = 0.5f;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(y_axis, &y_style) == DVZ_ERROR);
    y_style.tick_label_angle = 0.0f;
    y_style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(y_axis, &y_style) == DVZ_ERROR);
    AT(y_axis->style.tick_label_anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER);

    // A style built for the previous ABI (without the rotation fields) gets the defaults.
    DvzAxisStyle legacy = dvz_axis_style();
    legacy.tick_label_angle = 1.0f;
    legacy.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT;
    legacy.struct_size = (uint32_t)offsetof(DvzAxisStyle, tick_label_angle);
    legacy.spine_width = 3.0f;
    AT(dvz_axis_set_style(x_axis, &legacy) == DVZ_OK);
    AT(x_axis->style.struct_size == DVZ_STRUCT_SIZE(DvzAxisStyle));
    AC(x_axis->style.spine_width, 3.0f, 1e-6f);
    AT(x_axis->style.tick_label_angle == 0.0f);
    AT(x_axis->style.tick_label_anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER);
    legacy.struct_size = (uint32_t)offsetof(DvzAxisStyle, tick_label_anchor);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(x_axis, &legacy) == DVZ_ERROR);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_explicit_ticks_and_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);

    char label0[16] = "zero";
    char label1[16] = "five";
    char label2[16] = "ten";
    const double values[] = {0.0, 5.0, 10.0};
    const char* labels[] = {label0, label1, label2};
    DvzAxisTicks ticks = {
        DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks),
        .count = 3,
        .values = values,
        .labels = labels,
    };
    AT(dvz_axis_set_ticks(axis, &ticks) == DVZ_OK);
    dvz_strlcpy(label0, "mutated", sizeof(label0));
    dvz_strlcpy(label1, "changed", sizeof(label1));
    dvz_strlcpy(label2, "edited", sizeof(label2));

    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count == 3);
    AT(fabs(axis->ticks[0] - 0.0) < 1e-9);
    AT(fabs(axis->ticks[1] - 5.0) < 1e-9);
    AT(fabs(axis->ticks[2] - 10.0) < 1e-9);
    ANN(axis->text_visual);
    AT(_visual_family_state(axis->text_visual)->text.string_count == 3);
    AT(strcmp(_visual_family_state(axis->text_visual)->text.strings[0], "zero") == 0);
    AT(strcmp(_visual_family_state(axis->text_visual)->text.strings[1], "five") == 0);
    AT(strcmp(_visual_family_state(axis->text_visual)->text.strings[2], "ten") == 0);

    AT(dvz_axis_set_ticks(
        axis, &(DvzAxisTicks){DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 0}) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count == 0);
    AT(!axis->grid_visual->visible);
    AT(dvz_axis_set_label(axis, "Time") == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count == 0 && axis->text_count == 1);
    AT(strcmp(axis->text_labels[0], "Time") == 0);

    AT(dvz_axis_clear_ticks(axis) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count >= 5);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_explicit_reversed_ticks_grid_alignment(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 10.0, 0.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);

    const double reversed[] = {10.0, 5.0, 0.0};
    AT(dvz_axis_set_ticks(
        axis, &(DvzAxisTicks){
                  DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 3, .values = reversed}) == DVZ_OK);

    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count == 3);
    AT(fabs(axis->ticks[0] - 10.0) < 1e-9);
    AT(fabs(axis->ticks[1] - 5.0) < 1e-9);
    AT(fabs(axis->ticks[2] - 0.0) < 1e-9);

    float grid_x = 0.0f;
    AT(_axis_test_find_vertical_grid_center(axis, 0.0f, 2e-3f, &grid_x));
    AT(fabsf(grid_x) < 2e-3f);

    double too_many[DVZ_SCENE_MAX_AXIS_TICKS + 1] = {0};
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_AXIS_TICKS + 1; i++)
        too_many[i] = (double)i;
    AT(dvz_axis_set_ticks(
        axis,
        &(DvzAxisTicks){DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks),
                        .count = DVZ_SCENE_MAX_AXIS_TICKS + 1,
                        .values = too_many}) == DVZ_ERROR);
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count == 3);
    AT(fabs(axis->ticks[0] - 10.0) < 1e-9);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_numeric_unit_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 5000.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    DvzUnits* length = dvz_units_builtin(scene, DVZ_UNIT_LADDER_METRIC_LENGTH, 1e-6);
    ANN(length);
    AT(dvz_axis_set_units(axis, length) == DVZ_OK);

    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);
    uint32_t string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_mm = false;
    bool saw_um = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "1 mm") == 0)
            saw_mm = true;
        if (strstr(string, "um") != NULL)
            saw_um = true;
    }
    AT(saw_mm);
    AT(!saw_um);

    AT(dvz_axis_set_units(axis, NULL) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_plain = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "1000") == 0)
            saw_plain = true;
    }
    AT(saw_plain);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_numeric_offset_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1000000.0, 1000000.00001) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);

    uint32_t string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_offset = false;
    bool saw_residual = false;
    bool saw_full_tick = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "+1000000") == 0)
            saw_offset = true;
        if (strcmp(string, "0.000002") == 0)
            saw_residual = true;
        if (strcmp(string, "1000000") == 0)
            saw_full_tick = true;
    }
    AT(saw_offset);
    AT(saw_residual);
    AT(!saw_full_tick);

    // The offset stays on its own row even when the axis title occupies the same endpoint.
    AT(dvz_axis_set_label(axis, "Time") == DVZ_OK);
    AT(dvz_axis_set_label_position(axis, DVZ_GUIDE_LABEL_POSITION_END) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(axis->text_count >= 2);
    uint32_t last = axis->text_count - 1;
    AT(strcmp(axis->text_labels[last], "Time") == 0);
    AT(axis->text_positions[last][1] > axis->text_positions[last - 1][1] +
        axis->text_sizes[last - 1]);
    AT(dvz_axis_set_label_position(axis, DVZ_GUIDE_LABEL_POSITION_CENTRE) == DVZ_OK);
    AT(dvz_axis_set_label(axis, "") == DVZ_OK);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    _scene_prepare_axis_visuals(figure);
    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_plain_offset = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (string[0] == '+')
            saw_plain_offset = true;
    }
    AT(!saw_plain_offset);

    // A negative offset reads "-1000000.00001", never "+-1000000.00001" (Matplotlib adds "+"
    // only when the offset is positive).
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1000000.00001, -1000000.0) == 0);
    _scene_prepare_axis_visuals(figure);
    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_negative_offset = false;
    bool saw_plus_minus = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        log_debug("negative offset label %u: '%s'", i, string);
        if (strncmp(string, "+-", 2) == 0)
            saw_plus_minus = true;
        if (strcmp(string, "-1000000.00001") == 0)
            saw_negative_offset = true;
    }
    AT(!saw_plus_minus);
    AT(saw_negative_offset);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Offset, residual and plain labels keep the digits their tick step needs.
 */
static int test_axis_label_precision(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    static const struct
    {
        double min, max;
        uint32_t count;
        double ticks[5];
        const char* offset;
        const char* labels[5];
    } cases[] = {
        {100002.5, 100012.5, 5, {100002.5, 100005, 100007.5, 100010, 100012.5},
         "+100002.5", {"0", "2.5", "5", "7.5", "10"}},
        // Uneven explicit ticks: the smallest gap sets the decimals.
        {1e7, 1e7 + 102.5, 3, {1e7, 1e7 + 100, 1e7 + 102.5}, "+10000000", {"0", "100", "102.5"}},
        // Seven significant digits without an offset.
        {19999, 20001.5, 3, {19999.05, 19999.1, 19999.15}, "", {"19999.05", "19999.1", "19999.15"}},
        // Six digits are enough: unchanged.
        {1000000, 1000200, 2, {1000000, 1000100}, "", {"1e+06", "1.0001e+06"}},
        {0, 1, 3, {0, 0.25, 0.5}, "", {"0", "0.25", "0.5"}},
    };
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        DvzAxisLabelPlan plan = {0};
        AT(_axis_label_plan(
            axis, cases[i].ticks, cases[i].count, cases[i].min, cases[i].max, &plan));
        AT(strcmp(plan.offset_label, cases[i].offset) == 0);
        for (uint32_t j = 0; j < cases[i].count; j++)
            AT(strcmp(plan.tick_labels[j], cases[i].labels[j]) == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_unit_offset_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1000000.0, 1000000.00001) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    DvzUnits* length = dvz_units_builtin(scene, DVZ_UNIT_LADDER_METRIC_LENGTH, 1.0);
    ANN(length);
    AT(dvz_axis_set_units(axis, length) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);

    uint32_t string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_offset = false;
    bool saw_residual = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "+1000 km") == 0)
            saw_offset = true;
        if (strcmp(string, "2 um") == 0)
            saw_residual = true;
    }
    AT(saw_offset);
    AT(saw_residual);

    // Negative offset with units: "-1000 km", never "+-1000 km".
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1000000.00001, -1000000.0) == 0);
    _scene_prepare_axis_visuals(figure);
    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_negative_offset = false;
    bool saw_plus_minus = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        log_debug("negative unit offset label %u: '%s'", i, string);
        if (strncmp(string, "+-", 2) == 0)
            saw_plus_minus = true;
        if (strcmp(string, "-1000 km") == 0)
            saw_negative_offset = true;
    }
    AT(!saw_plus_minus);
    AT(saw_negative_offset);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_datetime_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    DvzDateTimeFormat* format =
        dvz_datetime_format_builtin(scene, DVZ_DATETIME_FORMAT_CONCISE_UTC);
    ANN(format);
    const DvzTimestamp may_1_noon = (DvzTimestamp)1714564800000000LL;

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 3600.0) == 0);
    AT(dvz_axis_set_datetime(axis, format) == DVZ_OK);
    AT(dvz_axis_set_datetime_range(
        axis, 0.0, 3600.0, may_1_noon, may_1_noon + 3600LL * 1000000LL) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);

    uint32_t string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_time = false;
    bool saw_context = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "12:30") == 0)
            saw_time = true;
        if (strcmp(string, "May 01") == 0)
            saw_context = true;
    }
    AT(saw_time);
    AT(saw_context);

    const DvzTimestamp may_1_23h = (DvzTimestamp)1714604400000000LL;
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 7200.0) == 0);
    AT(dvz_axis_set_datetime_range(
        axis, 0.0, 7200.0, may_1_23h, may_1_23h + 7200LL * 1000000LL) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);

    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_crossing_context = false;
    bool saw_single_crossing_date = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "May 01 - May 02") == 0)
            saw_crossing_context = true;
        if (strcmp(string, "May 01") == 0 || strcmp(string, "May 02") == 0)
            saw_single_crossing_date = true;
    }
    AT(saw_crossing_context);
    AT(!saw_single_crossing_date);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 14.0) == 0);
    AT(dvz_axis_set_datetime_range(
        axis, 0.0, 14.0, may_1_noon, may_1_noon + 14LL * 24LL * 3600LL * 1000000LL) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);

    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_date = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "May 05") == 0)
            saw_date = true;
    }
    AT(saw_date);

    AT(dvz_axis_set_datetime(axis, NULL) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    string_count = _visual_family_state(axis->text_visual)->text.string_count;
    bool saw_numeric = false;
    for (uint32_t i = 0; i < string_count; i++)
    {
        const char* string = _visual_family_state(axis->text_visual)->text.strings[i];
        if (strcmp(string, "10") == 0)
            saw_numeric = true;
    }
    AT(saw_numeric);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_text_hidpi_scales_glyph_bounds(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    DvzAxisStyle style = axis->style;
    style.tick_size_px = 18.0f;
    style.label_size_px = 22.0f;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    AT(dvz_axis_set_label(axis, "Time") == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.device_scale_x = 2.0f;
    cfg.device_scale_y = 2.0f;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    ANN(axis->text_visual);
    AT(_visual_family_state(axis->text_visual)->text.glyph_visual != NULL);

    DvzVisualDataView bounds_view = {0};
    AT(dvz_visual_data(_visual_family_state(axis->text_visual)->text.glyph_visual, "bounds", &bounds_view) == 0);
    const float* bounds = (const float*)bounds_view.data;
    ANN(bounds);
    float max_extent = 0.0f;
    for (uint64_t i = 0; i < bounds_view.item_count; i++)
    {
        max_extent = fmaxf(max_extent, fabsf(bounds[4 * i + 0]));
        max_extent = fmaxf(max_extent, fabsf(bounds[4 * i + 1]));
        max_extent = fmaxf(max_extent, fabsf(bounds[4 * i + 2]));
        max_extent = fmaxf(max_extent, fabsf(bounds[4 * i + 3]));
    }
    AT(max_extent > 30.0f);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_text_renderer_style(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);

    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(axis->style.text_renderer == DVZ_TEXT_RENDERER_MSDF_ATLAS);
    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);
    AT(_visual_family_state(axis->text_visual)->text.renderer == DVZ_TEXT_RENDERER_MSDF_ATLAS);

    DvzAxisStyle style = axis->style;
    style.text_renderer = DVZ_TEXT_RENDERER_SMALL_BITMAP_ATLAS;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_visual_family_state(axis->text_visual)->text.renderer == DVZ_TEXT_RENDERER_SMALL_BITMAP_ATLAS);

    style.text_renderer = DVZ_TEXT_RENDERER_VECTOR_GPU;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_visual_family_state(axis->text_visual)->text.renderer == DVZ_TEXT_RENDERER_MSDF_ATLAS);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_text_updates_after_domain_change(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    _scene_prepare_axis_visuals(figure);
    ANN(axis->text_visual);
    AT(_visual_family_state(axis->text_visual)->text.string_count >= 2);
    char second_before[DVZ_SCENE_LABEL_SIZE] = {0};
    dvz_strlcpy(second_before, _visual_family_state(axis->text_visual)->text.strings[1], sizeof(second_before));

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    _scene_prepare_axis_visuals(figure);
    AT(_visual_family_state(axis->text_visual)->text.string_count >= 2);
    AT(strcmp(_visual_family_state(axis->text_visual)->text.strings[1], second_before) != 0);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_text_pixel_reserve(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    _scene_prepare_axis_visuals(figure);
    DvzVisualDataView position_view = {0};
    AT(dvz_visual_data(axis->text_visual, "position", &position_view) == 0);
    const float* positions = (const float*)position_view.data;
    float y_before = positions[1];

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 0.0f, .right_px = 0.0f, .bottom_px = 60.0f,
                                        .top_px = 0.0f}) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(dvz_visual_data(axis->text_visual, "position", &position_view) == 0);
    positions = (const float*)position_view.data;
    float y_after = positions[1];
    AT(y_after < y_before);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure axis text for inset panels uses panel-local pixels and viewport-local clip anchors.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
static int test_axis_text_inset_panel_coordinates(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 700, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.08f, .y = 0.06f, .width = 0.86f, .height = 0.86f});
    ANN(panel);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 56.0f, .right_px = 16.0f, .bottom_px = 54.0f,
                                        .top_px = 12.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -5.0, +5.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -5.0, +5.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);

    _scene_prepare_axis_visuals(figure);
    ANN(x_axis->text_visual);
    ANN(y_axis->text_visual);
    char* x_tick_end = NULL;
    double x_tick = strtod(_visual_family_state(x_axis->text_visual)->text.strings[0], &x_tick_end);
    AT(x_tick_end != _visual_family_state(x_axis->text_visual)->text.strings[0]);
    char* y_tick_end = NULL;
    double y_tick = strtod(_visual_family_state(y_axis->text_visual)->text.strings[0], &y_tick_end);
    AT(y_tick_end != _visual_family_state(y_axis->text_visual)->text.strings[0]);

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float panel_width = 0.0f;
    float panel_height = 0.0f;
    _scene_panel_pixel_rect(panel, &panel_x, &panel_y, &panel_width, &panel_height);
    (void)panel_x;
    (void)panel_y;

    DvzVisualDataView x_position_view = {0};
    DvzVisualDataView y_position_view = {0};
    AT(dvz_visual_data(x_axis->text_visual, "position", &x_position_view) == 0);
    AT(dvz_visual_data(y_axis->text_visual, "position", &y_position_view) == 0);
    const float* x_positions = (const float*)x_position_view.data;
    const float* y_positions = (const float*)y_position_view.data;
    const float tick_gap = 6.0f;
    double x_visible_min = 0.0;
    double x_visible_max = 0.0;
    double y_visible_min = 0.0;
    double y_visible_max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &x_visible_min, &x_visible_max));
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &y_visible_min, &y_visible_max));
    float x_plot_min = -1.0f;
    float x_plot_max = +1.0f;
    float y_plot_min = -1.0f;
    float y_plot_max = +1.0f;
    _axis_plot_interval(x_axis, &x_plot_min, &x_plot_max);
    _axis_plot_interval(y_axis, &y_plot_min, &y_plot_max);
    const float x_visual =
        x_plot_min + (float)((x_tick - x_visible_min) / (x_visible_max - x_visible_min)) *
                         (x_plot_max - x_plot_min);
    const float expected_x0 = 0.5f * (x_visual + 1.0f) * panel_width;
    const float expected_left_x = 0.5f * (x_plot_min + 1.0f) * panel_width;
    const float y_visual =
        y_plot_min + (float)((y_tick - y_visible_min) / (y_visible_max - y_visible_min)) *
                         (y_plot_max - y_plot_min);
    const float expected_y0 = 0.5f * (1.0f - y_visual) * panel_height;
    const float expected_x_tick_y = 0.5f * (1.0f - y_plot_min) * panel_height;
    AC(x_positions[0], expected_x0, 1e-3f);
    // Default outward ticks push the tick labels out by the major tick length.
    AT(_axis_tick_outward_px(x_axis) == x_axis->style.major_tick_length);
    // Tick labels start the tick gap past the drawn spine and outward ticks.
    const float x_marks = _axis_test_marks_px(x_axis);
    const float y_marks = _axis_test_marks_px(y_axis);
    AT(x_marks >= x_axis->style.major_tick_length + 0.5f * x_axis->style.spine_width - 1e-3f);
    AC(x_positions[1], expected_x_tick_y + tick_gap + x_marks, 1e-3f);
    AC(y_positions[0], expected_left_x - tick_gap - y_marks, 1e-3f);
    AC(y_positions[1], expected_y0, 1e-3f);

    _scene_prepare_text_visuals(figure);
    AT(_visual_family_state(x_axis->text_visual)->text.glyph_visual != NULL);
    DvzVisualDataView glyph_position_view = {0};
    AT(dvz_visual_data(
           _visual_family_state(x_axis->text_visual)->text.glyph_visual, "position", &glyph_position_view) == 0);
    const float* glyph_positions = (const float*)glyph_position_view.data;
    AC(glyph_positions[0], expected_x0, 1e-3f);
    AC(glyph_positions[1], expected_x_tick_y + tick_gap + x_marks, 1e-3f);

    DvzVisual* y_glyph = _visual_family_state(y_axis->text_visual)->text.glyph_visual;
    ANN(y_glyph);
    DvzVisualDataView y_glyph_position_view = {0};
    AT(dvz_visual_data(y_glyph, "position", &y_glyph_position_view) == 0);
    const float* y_glyph_positions = (const float*)y_glyph_position_view.data;
    ANN(y_glyph_positions);
    const float stable_label_x = y_glyph_positions[0];
    const float stable_label_y = y_glyph_positions[1];
    const uint64_t realized_version = _visual_family_state(y_axis->text_visual)->text.realized_version;
    const DvzPanelAttach* y_glyph_attach = NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual == y_glyph)
        {
            y_glyph_attach = &panel->visuals[i];
            break;
        }
    }
    ANN(y_glyph_attach);
    AT(y_glyph_attach->coord_space == DVZ_VISUAL_COORD_PANEL_PIXEL);

    AT(dvz_panel_set_desc(
           panel,
           &(DvzPanelDesc){.x = 0.08f, .y = 0.06f, .width = 0.55f, .height = 0.86f}) ==
       DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_text_visuals(figure);
    AT(_visual_family_state(y_axis->text_visual)->text.realized_version == realized_version);
    AT(dvz_visual_data(y_glyph, "position", &y_glyph_position_view) == 0);
    y_glyph_positions = (const float*)y_glyph_position_view.data;
    AC(y_glyph_positions[0], stable_label_x, 1e-3f);
    AC(y_glyph_positions[1], stable_label_y, 1e-3f);

    DvzMVP resized_mvp = {0};
    AT(_scene_panel_attachment_mvp(
        panel, y_glyph, y_glyph_attach, NULL, &resized_mvp));
    _scene_panel_pixel_rect(panel, &panel_x, &panel_y, &panel_width, &panel_height);
    const float label_clip_x =
        resized_mvp.model[0][0] * stable_label_x + resized_mvp.model[3][0];
    const float recovered_label_x = 0.5f * (label_clip_x + 1.0f) * panel_width;
    AC(recovered_label_x, stable_label_x, 1e-3f);

    dvz_scene_destroy(scene);
    return 0;
}


int test_panel_data_model_positions(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    float data[] = {0.0f, -5.0f, 2.0f, 5.0f, 5.0f, 3.0f, 10.0f, 0.0f, 4.0f};
    float visual[9] = {0};
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 3));
    AT(fabsf(visual[0] - 0.0f) < 1e-6f);
    AT(fabsf(visual[1] + 5.0f) < 1e-6f);
    AT(fabsf(visual[2] - 2.0f) < 1e-6f);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -5.0, 5.0) == 0);
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 3));
    AT(fabsf(visual[0] + 1.0f) < 1e-6f);
    AT(fabsf(visual[1] + 1.0f) < 1e-6f);
    AT(fabsf(visual[3] - 0.0f) < 1e-6f);
    AT(fabsf(visual[4] - 1.0f) < 1e-6f);
    AT(fabsf(visual[6] - 1.0f) < 1e-6f);
    AT(fabsf(visual[7] - 0.0f) < 1e-6f);
    AT(fabsf(visual[8] - 4.0f) < 1e-6f);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 10.0, 0.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 5.0, -5.0) == 0);
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 3));
    AT(fabsf(visual[0] - 1.0f) < 1e-6f);
    AT(fabsf(visual[1] - 1.0f) < 1e-6f);
    AT(fabsf(visual[3] - 0.0f) < 1e-6f);
    AT(fabsf(visual[4] + 1.0f) < 1e-6f);
    AT(fabsf(visual[6] + 1.0f) < 1e-6f);
    AT(fabsf(visual[7] - 0.0f) < 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


int test_panel_transform_point(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.125f, 0.5f, 0.5f});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -5.0, 5.0) == 0);

    double data[2] = {5.0, 0.0};
    double figure_px[2] = {0};
    double roundtrip[2] = {0};
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_FIGURE_PX, data, figure_px));
    AC(figure_px[0], 400.0, 1e-5);
    AC(figure_px[1], 225.0, 1e-5);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA, figure_px, roundtrip));
    AC(roundtrip[0], data[0], 1e-6);
    AC(roundtrip[1], data[1], 1e-6);

    double panel_px[2] = {0};
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
        (const double[2]){250.0, 125.0}, panel_px));
    AC(panel_px[0], 50.0, 1e-5);
    AC(panel_px[1], 50.0, 1e-5);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_PANEL_PX, DVZ_PANEL_COORD_FIGURE_PX, panel_px, figure_px));
    AC(figure_px[0], 250.0, 1e-5);
    AC(figure_px[1], 125.0, 1e-5);

    AT(dvz_panel_set_padding(
        panel, &(DvzPanelReserve){
                   .left_px = 10.0f,
                   .right_px = 20.0f,
                   .top_px = 30.0f,
                   .bottom_px = 40.0f,
               }) == DVZ_OK);
    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){
                   .left_px = 50.0f,
                   .right_px = 70.0f,
                   .top_px = 20.0f,
                   .bottom_px = 30.0f,
               }) == DVZ_OK);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AC(plot.x, 260.0f, 1e-4f);
    AC(plot.y, 125.0f, 1e-4f);
    AC(plot.width, 250.0f, 1e-4f);
    AC(plot.height, 180.0f, 1e-4f);

    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA,
        (const double[2]){385.0, 215.0}, roundtrip));
    AC(roundtrip[0], 5.0, 1e-6);
    AC(roundtrip[1], 0.0, 1e-6);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_PANEL_PX, data, panel_px));
    AC(panel_px[0], 185.0, 1e-5);
    AC(panel_px[1], 140.0, 1e-5);
    AT(!dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_PANEL_PX, DVZ_PANEL_COORD_DATA,
        (const double[2]){20.0, 20.0}, roundtrip));

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 10.0, 0.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 5.0, -5.0) == 0);
    data[0] = 2.0;
    data[1] = -1.0;
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_PANEL_PX, data, panel_px));
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_PANEL_PX, DVZ_PANEL_COORD_DATA, panel_px, roundtrip));
    AC(roundtrip[0], data[0], 1e-6);
    AC(roundtrip[1], data[1], 1e-6);

    AT(dvz_panel_set_padding(panel, NULL) == DVZ_OK);
    AT(dvz_panel_set_reserve(panel, NULL) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 100.0) == 0);
    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f});
    dvz_panzoom_pan(pz, (vec2){0.5f, 0.0f});
    double x_min = 0.0;
    double x_max = 0.0;
    double y_min = 0.0;
    double y_max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &x_min, &x_max));
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &y_min, &y_max));
    data[0] = 0.5 * (x_min + x_max);
    data[1] = 0.5 * (y_min + y_max);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_PANEL_PX, data, panel_px));
    AC(panel_px[0], 200.0, 1e-5);
    AC(panel_px[1], 150.0, 1e-5);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_PANEL_PX, DVZ_PANEL_COORD_DATA, panel_px, roundtrip));
    AC(roundtrip[0], data[0], 1e-6);
    AC(roundtrip[1], data[1], 1e-6);

    double view[2] = {0};
    float data3[] = {(float)data[0], (float)data[1], 0.0f};
    float visual3[3] = {0};
    AT(_axis_test_panel_data_model_positions(panel, data3, visual3, 1));
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_VIEW, data, view));
    AC(view[0], (double)visual3[0], 1e-6);
    AC(view[1], (double)visual3[1], 1e-6);
    AT(dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_VIEW, DVZ_PANEL_COORD_DATA, view, roundtrip));
    AC(roundtrip[0], data[0], 1e-6);
    AC(roundtrip[1], data[1], 1e-6);

    AT(!dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_PANEL_PX, DVZ_PANEL_COORD_DATA,
        (const double[2]){-1.0, 10.0}, roundtrip));
    AT(!dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
        (const double[2]){10.0, 10.0}, panel_px));
    AT(!dvz_panel_transform_point(
        panel, DVZ_PANEL_COORD_DATA, DVZ_PANEL_COORD_PANEL_PX,
        (const double[2]){NAN, 1.0}, panel_px));

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_plot_margins(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -5.0, 5.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_plot_margins(x_axis, 0.10f, 0.04f, 0.10f, 0.04f) == DVZ_OK);
    AT(dvz_axis_set_plot_margins(y_axis, 0.10f, 0.04f, 0.10f, 0.04f) == DVZ_OK);

    float data[] = {0.0f, -5.0f, 2.0f, 5.0f, 5.0f, 3.0f, 10.0f, 0.0f, 4.0f};
    float visual[9] = {0};
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 3));
    float x0 = -1.0f;
    float x1 = +1.0f;
    float y0 = -1.0f;
    float y1 = +1.0f;
    _axis_plot_interval(x_axis, &x0, &x1);
    _axis_plot_interval(y_axis, &y0, &y1);
    float sx = (x1 - x0) / 10.0f;
    float sy = (y1 - y0) / 10.0f;
    AT(fabsf(visual[0] - x0) < 1e-6f);
    AT(fabsf(visual[1] - y0) < 1e-6f);
    AT(fabsf(visual[3] - (x0 + 5.0f * sx)) < 1e-6f);
    AT(fabsf(visual[4] - y1) < 1e-6f);
    AT(fabsf(visual[6] - x1) < 1e-6f);
    AT(fabsf(visual[7] - (y0 + 5.0f * sy)) < 1e-6f);

    mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
    AT(_scene_panel_data_model(panel, data_to_view));
    AT(fabsf(data_to_view[0][0] - 0.20f) < 1e-6f);
    AT(fabsf(data_to_view[1][1] - 0.20f) < 1e-6f);
    AT(fabsf(data_to_view[3][0] + 1.0f) < 1e-6f);
    AT(fabsf(data_to_view[3][1] - 0.0f) < 1e-6f);

    AT(dvz_axis_set_plot_margins(x_axis, -0.10f, 0.0f, 0.0f, 0.0f) == DVZ_ERROR);
    AT(dvz_axis_set_plot_margins(x_axis, 1.20f, 0.90f, 0.0f, 0.0f) == DVZ_ERROR);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_panel_reserve(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    float plot_visual[4] = {0};
    _scene_panel_plot_visual_rect(panel, plot_visual);
    AT(fabsf(plot_visual[0] + 1.0f) < 1e-6f);
    AT(fabsf(plot_visual[1] - 1.0f) < 1e-6f);
    AT(fabsf(plot_visual[2] + 1.0f) < 1e-6f);
    AT(fabsf(plot_visual[3] - 1.0f) < 1e-6f);

    DvzRect plot_rect = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x) < 1e-4f);
    AT(fabsf(plot_rect.y) < 1e-4f);
    AT(fabsf(plot_rect.width - 800.0f) < 1e-4f);
    AT(fabsf(plot_rect.height - 600.0f) < 1e-4f);

    DvzPanelReserve manual_reserve = {
        .left_px = 80.0f,
        .right_px = 40.0f,
        .top_px = 45.0f,
        .bottom_px = 15.0f,
    };
    AT(dvz_panel_set_reserve(panel, &manual_reserve) == DVZ_OK);
    DvzPanelReserve reserve = {0};
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(fabsf(reserve.left_px - 80.0f) < 1e-6f);
    AT(fabsf(reserve.right_px - 40.0f) < 1e-6f);
    AT(fabsf(reserve.bottom_px - 15.0f) < 1e-6f);
    AT(fabsf(reserve.top_px - 45.0f) < 1e-6f);

    DvzPanelDesc plot_desc = _scene_panel_plot_desc(panel);
    AT(fabsf(plot_desc.x - 0.10f) < 1e-6f);
    AT(fabsf(plot_desc.y - 0.075f) < 1e-6f);
    AT(fabsf(plot_desc.width - 0.85f) < 1e-6f);
    AT(fabsf(plot_desc.height - 0.90f) < 1e-6f);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -5.0, 5.0) == 0);
    float data[] = {0.0f, -5.0f, 0.0f, 10.0f, 5.0f, 0.0f};
    float visual[6] = {0};
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 2));
    AT(fabsf(visual[0] + 0.80f) < 1e-6f);
    AT(fabsf(visual[1] + 0.95f) < 1e-6f);
    AT(fabsf(visual[3] - 0.90f) < 1e-6f);
    AT(fabsf(visual[4] - 0.85f) < 1e-6f);

    dvz_figure_resize(figure, 1200, 900);
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(fabsf(reserve.left_px - 80.0f) < 1e-6f);
    AT(fabsf(reserve.bottom_px - 15.0f) < 1e-6f);
    _scene_panel_plot_visual_rect(panel, plot_visual);
    AT(fabsf(plot_visual[0] + (1.0f - 160.0f / 1200.0f)) < 1e-6f);
    AT(fabsf(plot_visual[1] - (1.0f - 80.0f / 1200.0f)) < 1e-6f);
    AT(fabsf(plot_visual[2] + (1.0f - 30.0f / 900.0f)) < 1e-6f);
    AT(fabsf(plot_visual[3] - (1.0f - 90.0f / 900.0f)) < 1e-6f);
    dvz_figure_resize(figure, 800, 600);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 600.0f, .right_px = 240.0f}) == DVZ_ERROR);
    AT(dvz_panel_set_reserve(panel, NULL) == DVZ_OK);
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(reserve.left_px == 0.0f && reserve.right_px == 0.0f);

    DvzPanelReserve padding = {
        .left_px = 32.0f,
        .right_px = 16.0f,
        .top_px = 24.0f,
        .bottom_px = 8.0f,
    };
    AT(dvz_panel_set_padding(panel, &padding) == DVZ_OK);
    DvzPanelReserve padding_out = {0};
    AT(dvz_panel_get_padding(panel, &padding_out));
    AT(fabsf(padding_out.left_px - 32.0f) < 1e-6f);
    AT(fabsf(padding_out.right_px - 16.0f) < 1e-6f);
    DvzRect inner_rect = {0};
    AT(dvz_panel_inner_rect_px(panel, &inner_rect));
    AT(fabsf(inner_rect.x - 32.0f) < 1e-4f);
    AT(fabsf(inner_rect.y - 24.0f) < 1e-4f);
    AT(fabsf(inner_rect.width - 752.0f) < 1e-4f);
    AT(fabsf(inner_rect.height - 568.0f) < 1e-4f);

    DvzPanelReserve pixel_reserve = {
        .left_px = 80.0f,
        .right_px = 120.0f,
        .top_px = 30.0f,
        .bottom_px = 50.0f,
    };
    AT(dvz_panel_set_reserve(panel, &pixel_reserve) == DVZ_OK);
    DvzPanelReserve pixel_out = {0};
    AT(dvz_panel_get_reserve(panel, &pixel_out));
    AT(fabsf(pixel_out.left_px - 80.0f) < 1e-6f);
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x - 112.0f) < 1e-4f);
    AT(fabsf(plot_rect.y - 54.0f) < 1e-4f);
    AT(fabsf(plot_rect.width - 552.0f) < 1e-4f);
    AT(fabsf(plot_rect.height - 488.0f) < 1e-4f);

    DvzPanelDesc padded_plot_desc = _scene_panel_plot_desc(panel);
    AT(fabsf(padded_plot_desc.x - 0.14f) < 1e-6f);
    AT(fabsf(padded_plot_desc.y - 0.09f) < 1e-6f);
    AT(fabsf(padded_plot_desc.width - 0.69f) < 1e-6f);
    AT(fabsf(padded_plot_desc.height - (488.0f / 600.0f)) < 1e-6f);

    dvz_figure_resize(figure, 1200, 900);
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(dvz_panel_set_reserve(panel, &pixel_reserve) == DVZ_OK);
    AT(dvz_panel_inner_rect_px(panel, &inner_rect));
    AT(fabsf(inner_rect.x - 32.0f) < 1e-4f);
    AT(fabsf(inner_rect.y - 24.0f) < 1e-4f);
    AT(fabsf(inner_rect.width - 1152.0f) < 1e-4f);
    AT(fabsf(inner_rect.height - 868.0f) < 1e-4f);
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x - 112.0f) < 1e-4f);
    AT(fabsf(plot_rect.y - 54.0f) < 1e-4f);
    AT(fabsf(plot_rect.width - 952.0f) < 1e-4f);
    AT(fabsf(plot_rect.height - 788.0f) < 1e-4f);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(x_axis);
    DvzAxisStyle x_style = x_axis->style;
    x_style.reserve_px = 40.0f;
    AT(dvz_axis_set_style(x_axis, &x_style) == DVZ_OK);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(y_axis);
    DvzAxisStyle y_style = y_axis->style;
    y_style.reserve_px = 55.0f;
    AT(dvz_axis_set_style(y_axis, &y_style) == DVZ_OK);

    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(fabsf(reserve.left_px - 135.0f) < 1e-6f);
    AT(fabsf(reserve.bottom_px - 90.0f) < 1e-6f);
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x - 167.0f) < 1e-4f);
    AT(fabsf(plot_rect.y - 54.0f) < 1e-4f);
    AT(fabsf(plot_rect.width - 897.0f) < 1e-4f);
    AT(fabsf(plot_rect.height - 748.0f) < 1e-4f);

    AT(dvz_panel_set_padding(
        panel, &(DvzPanelReserve){
                   .left_px = 1000.0f,
                   .right_px = 100.0f,
               }) == DVZ_ERROR);
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x - 167.0f) < 1e-4f);
    AT(fabsf(plot_rect.width - 897.0f) < 1e-4f);

    AT(dvz_panel_set_padding(panel, NULL) == DVZ_OK);
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(fabsf(plot_rect.x - 135.0f) < 1e-4f);
    AT(fabsf(plot_rect.y - 30.0f) < 1e-4f);
    AT(fabsf(plot_rect.width - 945.0f) < 1e-4f);
    AT(fabsf(plot_rect.height - 780.0f) < 1e-4f);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_auto_reserve_tracks_label_and_resize(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 120.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.5, 2.5) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_label(x_axis, "sample offset (ms)") == DVZ_OK);
    AT(dvz_axis_set_label(y_axis, "normalized response") == DVZ_OK);

    _scene_prepare_axis_visuals(figure);
    DvzPanelReserve reserve = {0};
    AT(dvz_panel_get_reserve(panel, &reserve));
    float wide_left = reserve.left_px;
    float wide_bottom = reserve.bottom_px;
    AT(wide_left > 70.0f);
    AT(wide_left < 100.0f);
    AT(wide_bottom > 60.0f);
    AT(wide_bottom < 85.0f);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){2.75f, 1.80f});
    dvz_panzoom_pan(pz, (vec2){0.45f, -0.25f});
    _scene_prepare_axis_visuals(figure);
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(fabsf(reserve.left_px - wide_left) < 1e-3f);
    AT(fabsf(reserve.bottom_px - wide_bottom) < 1e-3f);

    dvz_figure_resize(figure, 360, 600);
    _scene_prepare_axis_visuals(figure);
    AT(dvz_panel_get_reserve(panel, &reserve));
    AT(reserve.left_px >= wide_left - 1e-3f);
    DvzRect plot_rect = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot_rect));
    AT(plot_rect.x >= reserve.left_px - 1e-3f);
    AT(plot_rect.width > 0.0f);

    dvz_scene_destroy(scene);
    return 0;
}


int test_panel_visible_domain(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    double min = 0.0;
    double max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min + 1.0) < 1e-9);
    AT(fabs(max - 1.0) < 1e-9);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f});
    dvz_panzoom_pan(pz, (vec2){0.5f, 0.0f});

    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min) < 1e-9);
    AT(fabs(max - 50.0) < 1e-9);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 100.0, 0.0) == 0);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 100.0) < 1e-9);
    AT(fabs(max - 50.0) < 1e-9);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_panel_view2d(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    AT(view.struct_size == DVZ_STRUCT_SIZE(DvzPanelView2DDesc));
    AT(view.mode == DVZ_PANEL_VIEW2D_CONTAIN);
    AT(view.aspect == DVZ_PANEL_VIEW2D_ASPECT_FREE);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 2.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0) == 0);
    view.padding = 0.10;
    AT(dvz_panel_set_view2d(panel, &view) == 0);

    double min = 0.0;
    double max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min + 0.20) < 1e-9);
    AT(fabs(max - 2.20) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min + 0.20) < 1e-9);
    AT(fabs(max - 1.20) < 1e-9);

    view.padding = 0.0;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    AT(dvz_panel_set_view2d(panel, &view) == 0);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 0.0) < 1e-9);
    AT(fabs(max - 2.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min + 0.25) < 1e-9);
    AT(fabs(max - 1.25) < 1e-9);

    AT(dvz_panel_set_reserve(panel, &(DvzPanelReserve){.right_px = 200.0f}) == DVZ_OK);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min + 0.50) < 1e-9);
    AT(fabs(max - 1.50) < 1e-9);

    dvz_figure_resize(figure, 1200, 600);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min + 0.10) < 1e-9);
    AT(fabs(max - 1.10) < 1e-9);
    double x_min = 0.0;
    double x_max = 0.0;
    double y_min = 0.0;
    double y_max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &x_min, &x_max));
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &y_min, &y_max));
    DvzPanelFrameResolved snapshot = {0};
    AT(_scene_panel_frame_snapshot(panel, &snapshot));
    AT(snapshot.has_valid_visible_x);
    AT(snapshot.has_valid_visible_y);
    AT(fabs(snapshot.visible_data_x[0] - x_min) < 1e-9);
    AT(fabs(snapshot.visible_data_x[1] - x_max) < 1e-9);
    AT(fabs(snapshot.visible_data_y[0] - y_min) < 1e-9);
    AT(fabs(snapshot.visible_data_y[1] - y_max) < 1e-9);
    AT(snapshot.plot_px.width > 0.0f);
    AT(snapshot.plot_px.height > 0.0f);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(plot.width > 0.0f);
    AT(plot.height > 0.0f);
    const double x_units_per_px = (x_max - x_min) / (double)plot.width;
    const double y_units_per_px = (y_max - y_min) / (double)plot.height;
    AT(fabs(x_units_per_px - y_units_per_px) < 1e-9);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 10.0, 20.0) == 0);
    AT(dvz_panel_set_reserve(panel, NULL) == DVZ_OK);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 10.0) < 1e-9);
    AT(fabs(max - 20.0) < 1e-9);

    AT(dvz_panel_set_view2d(panel, &view) == 0);
    AT(dvz_panel_clear_view2d(panel) == DVZ_OK);
    AT(dvz_panel_set_reserve(panel, &(DvzPanelReserve){.right_px = 200.0f}) == DVZ_OK);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 10.0) < 1e-9);
    AT(fabs(max - 20.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min - 0.0) < 1e-9);
    AT(fabs(max - 1.0) < 1e-9);

    DvzPanelView2DDesc desc = dvz_panel_view2d_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzPanelView2DDesc));
    desc.domain_x[0] = 20.0;
    desc.domain_x[1] = 10.0;
    desc.domain_y[0] = -2.0;
    desc.domain_y[1] = +2.0;
    desc.has_domain_x = true;
    desc.has_domain_y = true;
    AT(dvz_panel_set_view2d(panel, &desc) == 0);
    DvzPanelView2DState state = {0};
    AT(dvz_panel_view2d_state(panel, &state));
    AT(state.struct_size == DVZ_STRUCT_SIZE(DvzPanelView2DState));
    AT(state.enabled);
    AT(state.view_id != DVZ_ID_NONE);
    AT(state.revision > 0);
    AT(state.has_domain_x);
    AT(state.has_domain_y);
    AT(state.has_valid_source_x);
    AT(state.has_valid_source_y);
    AT(fabs(state.domain_x[0] - 20.0) < 1e-9);
    AT(fabs(state.domain_x[1] - 10.0) < 1e-9);
    AT(fabs(state.domain_y[0] + 2.0) < 1e-9);
    AT(fabs(state.domain_y[1] - 2.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 20.0) < 1e-9);
    AT(fabs(max - 10.0) < 1e-9);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_panel_view2d_reversed_domains(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 10.0, 0.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1.0, -1.0) == 0);
    AT(dvz_panel_set_view2d(panel, &view) == 0);

    double min = 0.0;
    double max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 10.0) < 1e-9);
    AT(fabs(max - 0.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min - 1.0) < 1e-9);
    AT(fabs(max + 1.0) < 1e-9);

    float data[] = {10.0f, 1.0f, 0.0f, 0.0f, -1.0f, 0.0f};
    float visual[6] = {0};
    AT(_axis_test_panel_data_model_positions(panel, data, visual, 2));
    AT(fabsf(visual[0] + 1.0f) < 1e-6f);
    AT(fabsf(visual[1] + 1.0f) < 1e-6f);
    AT(fabsf(visual[3] - 1.0f) < 1e-6f);
    AT(fabsf(visual[4] - 1.0f) < 1e-6f);

    view.padding = 0.10;
    AT(dvz_panel_set_view2d(panel, &view) == 0);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 11.0) < 1e-9);
    AT(fabs(max + 1.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min - 2.0) < 1e-9);
    AT(fabs(max + 2.0) < 1e-9);

    view.padding = 0.0;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    AT(dvz_panel_set_view2d(panel, &view) == 0);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &min, &max));
    AT(fabs(min - 10.0) < 1e-9);
    AT(fabs(max - 0.0) < 1e-9);
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &min, &max));
    AT(fabs(min - 3.75) < 1e-9);
    AT(fabs(max + 3.75) < 1e-9);
    DvzPanelFrameResolved snapshot = {0};
    AT(_scene_panel_frame_snapshot(panel, &snapshot));
    AT(snapshot.has_valid_visible_x);
    AT(snapshot.has_valid_visible_y);
    AT(fabs(snapshot.visible_data_x[0] - 10.0) < 1e-9);
    AT(fabs(snapshot.visible_data_x[1] - 0.0) < 1e-9);
    AT(fabs(snapshot.visible_data_y[0] - 3.75) < 1e-9);
    AT(fabs(snapshot.visible_data_y[1] + 3.75) < 1e-9);

    dvz_scene_destroy(scene);
    return 0;
}


int test_axis_panzoom_visible_domain(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f});
    dvz_panzoom_pan(pz, (vec2){0.5f, 0.0f});

    float extent[4] = {0};
    AT(dvz_panzoom_extent(pz, extent));
    AT(fabsf(extent[0] + 1.0f) < 1e-5f);
    AT(fabsf(extent[1] - 0.0f) < 1e-5f);

    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_count >= 3);
    AT(axis->ticks[0] <= 0.0);
    AT(axis->ticks[axis->tick_count - 1] >= 50.0);
    double step = axis->tick_lstep;

    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    double lmin = axis->tick_lmin;
    double covered_min = axis->tick_covered_min;
    double covered_max = axis->tick_covered_max;
    AT(_axis_test_vertical_grid_line_count(axis) > 0);

    dvz_panzoom_pan(pz, (vec2){0.45f, 0.0f});
    _scene_prepare_axis_visuals(figure);
    AT(fabs(axis->tick_lstep - step) < 1e-9);
    AT(fabs(axis->tick_lmin - lmin) < 1e-9);
    AT(fabs(axis->tick_covered_min - covered_min) < 1e-9);
    AT(fabs(axis->tick_covered_max - covered_max) < 1e-9);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_panzoom_layout_aligns_grid_to_plot(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1280, 960, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 64.0f, .right_px = 20.0f, .bottom_px = 45.0f,
                                        .top_px = 15.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -2.0, 2.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){1.20f, 1.0f});
    dvz_panzoom_pan(pz, (vec2){0.30f, 0.0f});

    float data[] = {0.0f, 0.0f, 0.0f};
    float visual[3] = {0};
    mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
    AT(_scene_panel_data_model(panel, data_to_view));
    visual[0] = data_to_view[0][0] * data[0] + data_to_view[3][0];
    visual[1] = data_to_view[1][1] * data[1] + data_to_view[3][1];
    visual[2] = data[2];
    DvzMVP apply_mvp = {0};
    _scene_panel_apply_mvp(panel, &apply_mvp);
    float expected_x = 0.0f;
    AT(_axis_test_apply_mvp_coord(&apply_mvp, visual, DVZ_DIM_X, &expected_x));

    double visible_min = 0.0;
    double visible_max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_X, &visible_min, &visible_max));
    double expected_min =
        10.0 * (((-1.0 / (double)pz->zoom[0]) - (double)pz->pan[0]) + 1.0) / 2.0;
    double expected_max =
        10.0 * (((+1.0 / (double)pz->zoom[0]) - (double)pz->pan[0]) + 1.0) / 2.0;
    AT(fabs(visible_min - expected_min) < 1e-6);
    AT(fabs(visible_max - expected_max) < 1e-6);

    _scene_prepare_axis_visuals(figure);
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, extent));
    float grid_tolerance = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, extent);
    float grid_x = 0.0f;
    AT(_axis_test_find_vertical_grid_center(x_axis, visual[0], grid_tolerance, &grid_x));
    AT(fabsf(grid_x - visual[0]) < grid_tolerance);
    vec3 grid_pos = {grid_x, visual[1], visual[2]};
    float grid_projected_x = 0.0f;
    AT(_axis_test_apply_mvp_coord(&apply_mvp, grid_pos, DVZ_DIM_X, &grid_projected_x));
    AT(fabsf(grid_projected_x - expected_x) < 2e-3f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure padded panel grid vertices are authored in plot source space, not panel fixed space.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_grid_uses_plot_source_extent(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1600, 1200, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){46.0f / 1600.0f, 46.0f / 1200.0f, 737.0f / 1600.0f,
                               1096.0f / 1200.0f});
    ANN(panel);
    AT(dvz_panel_set_padding(
        panel, &(DvzPanelReserve){.left_px = 82.0f, .right_px = 22.0f, .bottom_px = 78.0f,
                                  .top_px = 30.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, +1.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, +1.0) == 0);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzAxisTickPolicy ticks = dvz_axis_tick_policy();
    ticks.target_count = 5;
    ticks.min_pixel_spacing = 130.0f;
    ticks.minor_per_interval = 0;
    AT(dvz_axis_set_tick_policy(x_axis, &ticks) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &ticks) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    _scene_prepare_axis_visuals(figure);

    float visible_extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, visible_extent));

    float min_y = 0.0f;
    float max_y = 0.0f;
    float tol_x = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, visible_extent);
    float tol_y = _axis_test_grid_snap_source_tolerance(y_axis, DVZ_DIM_Y, visible_extent);

    AT(_axis_test_vertical_grid_bounds(x_axis, 0.0f, tol_x, &min_y, &max_y));
    AT(fabsf(min_y - visible_extent[2]) <= 2.0f * tol_y);
    AT(fabsf(max_y - visible_extent[3]) <= 2.0f * tol_y);

    float min_x = 0.0f;
    float max_x = 0.0f;
    AT(_axis_test_horizontal_grid_bounds(y_axis, 0.0f, tol_y, &min_x, &max_x));
    AT(fabsf(min_x - visible_extent[0]) <= 2.0f * tol_x);
    AT(fabsf(max_x - visible_extent[1]) <= 2.0f * tol_x);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure style plot margins do not double-trim grid geometry inside the plot viewport.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_grid_style_margins_do_not_double_clip(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, +1.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, +1.0) == 0);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);
    AT(dvz_axis_set_plot_margins(x_axis, 0.25f, 0.15f, 0.10f, 0.20f) == DVZ_OK);
    AT(dvz_axis_set_plot_margins(y_axis, 0.25f, 0.15f, 0.10f, 0.20f) == DVZ_OK);

    const double zero[] = {0.0};
    AT(dvz_axis_set_ticks(
        x_axis, &(DvzAxisTicks){DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 1,
                                .values = zero}) == DVZ_OK);
    AT(dvz_axis_set_ticks(
        y_axis, &(DvzAxisTicks){DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks), .count = 1,
                                .values = zero}) == DVZ_OK);

    _scene_prepare_axis_visuals(figure);

    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, extent));
    float tol_x = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, extent);
    float tol_y = _axis_test_grid_snap_source_tolerance(y_axis, DVZ_DIM_Y, extent);

    float min_y = 0.0f;
    float max_y = 0.0f;
    AT(_axis_test_vertical_grid_bounds(x_axis, 0.0f, tol_x, &min_y, &max_y));
    AT(fabsf(min_y - extent[2]) <= 2.0f * tol_y);
    AT(fabsf(max_y - extent[3]) <= 2.0f * tol_y);

    float min_x = 0.0f;
    float max_x = 0.0f;
    AT(_axis_test_horizontal_grid_bounds(y_axis, 0.0f, tol_y, &min_x, &max_x));
    AT(fabsf(min_x - extent[0]) <= 2.0f * tol_x);
    AT(fabsf(max_x - extent[1]) <= 2.0f * tol_x);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panzoomed grid quads land on stable pixel phases to avoid raster shimmer.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_grid_centers_snap_after_panzoom(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 700, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -2.0, 2.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzAxisTickPolicy ticks = dvz_axis_tick_policy();
    ticks.target_count = 6;
    ticks.min_pixel_spacing = 90.0f;
    ticks.minor_per_interval = 0;
    AT(dvz_axis_set_tick_policy(x_axis, &ticks) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &ticks) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){1.35f, 1.20f});
    dvz_panzoom_pan(pz, (vec2){0.017f, -0.023f});

    _scene_prepare_axis_visuals(figure);
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, extent));
    AT(_axis_test_grid_centers_pixel_snapped(x_axis, DVZ_DIM_X, extent));
    AT(_axis_test_grid_centers_pixel_snapped(y_axis, DVZ_DIM_Y, extent));

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure DATA visuals are authored in view space even when their draw is clipped to the plot.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_data_visual_mvp_uses_view_extent_after_resize(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1600, 1200, 0);
    ANN(figure);

    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    ANN(grid);
    AT(dvz_grid_set_margins(
        grid, &(DvzPanelReserve){.left_px = 46.0f, .right_px = 46.0f, .top_px = 46.0f,
                                 .bottom_px = 58.0f}) == DVZ_OK);
    AT(dvz_grid_set_gutter(grid, 34.0f, 0.0f) == DVZ_OK);

    DvzPanel* panel = dvz_grid_panel(grid, 0, 0);
    ANN(panel);
    AT(dvz_panel_set_padding(
        panel, &(DvzPanelReserve){.left_px = 82.0f, .right_px = 22.0f, .bottom_px = 78.0f,
                                  .top_px = 30.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, +1.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, +1.0) == 0);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    vec3 positions[2] = {{-1.0f, 0.0f, 0.0f}, {+1.0f, 0.0f, 0.0f}};
    DvzColor colors[2] = {{0}};
    float sizes[2] = {8.0f, 8.0f};
    colors[0] = dvz_color_rgba(120, 240, 220, 255);
    colors[1] = dvz_color_rgba(120, 240, 220, 255);
    AT(dvz_visual_set_data(point, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(point, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(point, "size", sizes, 2) == 0);

    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(dvz_panel_add_visual(panel, point, &attach) == 0);

    dvz_figure_resize(figure, 1605, 1330);

    float plot[4] = {0};
    _scene_panel_plot_visual_rect(panel, plot);
    AT(plot[0] > -0.95f);
    AT(plot[1] < +0.95f);

    DvzFramePlan* plan = dvz_frame_plan("axis.data_mvp.plot_clip.resize", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    AT(dvz_frame_plan_node_count(plan) == 1);
    const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, 0);
    ANN(render);
    AT(render->u.render.visual_count == 1);
    AT(render->u.render.visual_metadata[0].clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PLOT);
    AT(render->u.render.visual_has_mvp[0]);

    DvzMVP visual_mvp = render->u.render.visual_mvp[0];
    float left_clip = 0.0f;
    float right_clip = 0.0f;
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[0], DVZ_DIM_X, &left_clip));
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[1], DVZ_DIM_X, &right_clip));
    AT(fabsf(left_clip + 1.0f) < 1e-5f);
    AT(fabsf(right_clip - 1.0f) < 1e-5f);

    dvz_frame_plan_destroy(plan);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure the default DATA attachment maps the default domain like legacy view coordinates.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_default_data_attachment_uses_default_domain(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    vec3 positions[2] = {{-1.0f, -1.0f, 0.0f}, {+1.0f, +1.0f, 0.0f}};
    DvzColor colors[2] = {{255, 255, 255, 255}, {255, 255, 255, 255}};
    float sizes[2] = {8.0f, 8.0f};
    AT(dvz_visual_set_data(point, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(point, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(point, "size", sizes, 2) == 0);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);
    AT(panel->visuals[0].coord_space == DVZ_VISUAL_COORD_DATA);

    DvzFramePlan* plan = dvz_frame_plan("axis.default_data_attachment", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    AT(dvz_frame_plan_node_count(plan) == 1);
    const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, 0);
    ANN(render);
    AT(render->u.render.visual_count == 1);
    AT(render->u.render.visual_has_mvp[0]);

    DvzMVP visual_mvp = render->u.render.visual_mvp[0];
    float left = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float top = 0.0f;
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[0], DVZ_DIM_X, &left));
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[1], DVZ_DIM_X, &right));
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[0], DVZ_DIM_Y, &bottom));
    AT(_axis_test_apply_mvp_coord(&visual_mvp, positions[1], DVZ_DIM_Y, &top));
    AT(fabsf(left + 1.0f) < 1e-5f);
    AT(fabsf(right - 1.0f) < 1e-5f);
    AT(fabsf(bottom + 1.0f) < 1e-5f);
    AT(fabsf(top - 1.0f) < 1e-5f);

    dvz_frame_plan_destroy(plan);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Compare DATA default and explicit VIEW mapping for a non-symmetric Y domain.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_default_data_zero_differs_from_explicit_view_zero(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.45, +1.20) == 0);

    vec3 position = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 255, 255};
    float size = 8.0f;

    DvzVisual* data_point = dvz_point(scene, 0);
    ANN(data_point);
    AT(dvz_visual_set_data(data_point, "position", position, 1) == 0);
    AT(dvz_visual_set_data(data_point, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(data_point, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, data_point, NULL) == 0);

    DvzVisual* view_point = dvz_point(scene, 0);
    ANN(view_point);
    AT(dvz_visual_set_data(view_point, "position", position, 1) == 0);
    AT(dvz_visual_set_data(view_point, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(view_point, "size", &size, 1) == 0);
    DvzVisualAttachDesc view_attach = dvz_visual_attach_desc();
    view_attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(dvz_panel_add_visual(panel, view_point, &view_attach) == 0);

    DvzFramePlan* plan = dvz_frame_plan("axis.data_zero_vs_view_zero", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    AT(dvz_frame_plan_node_count(plan) == 1);
    const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, 0);
    ANN(render);
    AT(render->u.render.visual_count == 2);
    AT(render->u.render.visual_has_mvp[0]);

    DvzMVP data_mvp = render->u.render.visual_mvp[0];
    DvzMVP view_mvp = render->u.render.visual_mvp[1];
    float data_y = 0.0f;
    float view_y = 0.0f;
    AT(_axis_test_apply_mvp_coord(&data_mvp, position, DVZ_DIM_Y, &data_y));
    AT(_axis_test_apply_mvp_coord(&view_mvp, position, DVZ_DIM_Y, &view_y));
    float expected_data_y = (float)((0.0 - (-0.125)) / 1.325);
    AT(fabsf(data_y - expected_data_y) < 1e-5f);
    AT(fabsf(view_y) < 1e-5f);
    AT(fabsf(data_y - view_y) > 1e-3f);

    dvz_frame_plan_destroy(plan);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Check that raw visual-space grid lines and points share the same APPLY transform.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_raw_visual_panzoom_alignment(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1280, 960, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 56.0f, .right_px = 16.0f, .bottom_px = 36.0f,
                                        .top_px = 12.0f}) == DVZ_OK);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzAxisTickPolicy ticks = dvz_axis_tick_policy();
    ticks.target_count = 11;
    ticks.min_pixel_spacing = 75.0f;
    ticks.minor_per_interval = 0;
    AT(dvz_axis_set_tick_policy(x_axis, &ticks) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &ticks) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f});
    dvz_panzoom_pan(pz, (vec2){0.20f, -0.10f});

    double visible_min = 0.0;
    double visible_max = 0.0;
    AT(dvz_panel_visible_domain(panel, DVZ_DIM_Y, &visible_min, &visible_max));
    double expected_min = -(double)pz->pan[1] - 1.0 / (double)pz->zoom[1];
    double expected_max = -(double)pz->pan[1] + 1.0 / (double)pz->zoom[1];
    AT(fabs(visible_min - expected_min) < 1e-6);
    AT(fabs(visible_max - expected_max) < 1e-6);

    vec3 visual = {0.0f, 0.0f, 0.0f};
    DvzMVP apply_mvp = {0};
    _scene_panel_apply_mvp(panel, &apply_mvp);
    float expected_x = 0.0f;
    float expected_y = 0.0f;
    AT(_axis_test_apply_mvp_coord(&apply_mvp, visual, DVZ_DIM_X, &expected_x));
    AT(_axis_test_apply_mvp_coord(&apply_mvp, visual, DVZ_DIM_Y, &expected_y));

    _scene_prepare_axis_visuals(figure);
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, extent));
    float grid_tol_x = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, extent);
    float grid_tol_y = _axis_test_grid_snap_source_tolerance(y_axis, DVZ_DIM_Y, extent);
    float grid_x = 0.0f;
    float grid_y = 0.0f;
    AT(_axis_test_find_vertical_grid_center(x_axis, visual[0], grid_tol_x, &grid_x));
    AT(_axis_test_find_horizontal_grid_center(y_axis, visual[1], grid_tol_y, &grid_y));
    AT(fabsf(grid_x - visual[0]) < grid_tol_x);
    AT(fabsf(grid_y - visual[1]) < grid_tol_y);
    vec3 grid_x_pos = {grid_x, visual[1], visual[2]};
    vec3 grid_y_pos = {visual[0], grid_y, visual[2]};
    float grid_projected_x = 0.0f;
    float grid_projected_y = 0.0f;
    AT(_axis_test_apply_mvp_coord(&apply_mvp, grid_x_pos, DVZ_DIM_X, &grid_projected_x));
    AT(_axis_test_apply_mvp_coord(&apply_mvp, grid_y_pos, DVZ_DIM_Y, &grid_projected_y));
    AT(fabsf(grid_projected_x - expected_x) < 2e-3f);
    AT(fabsf(grid_projected_y - expected_y) < 2e-3f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Check integer lattice points against generated grid lines after panzoom.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_integer_lattice_panzoom_alignment(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1280, 960, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    const uint32_t lattice_max = 20;
    const uint32_t side = lattice_max + 1;
    const uint32_t count = side * side;
    vec3* data = (vec3*)dvz_calloc(count, sizeof(vec3));
    vec3* visual = (vec3*)dvz_calloc(count, sizeof(vec3));
    DvzColor* colors = (DvzColor*)dvz_calloc(count, sizeof(DvzColor));
    float* diameters = (float*)dvz_calloc(count, sizeof(float));
    ANN(data);
    ANN(visual);
    ANN(colors);
    ANN(diameters);

    for (uint32_t j = 0; j < side; j++)
    {
        for (uint32_t i = 0; i < side; i++)
        {
            uint32_t idx = j * side + i;
            data[idx][0] = (float)i;
            data[idx][1] = (float)j;
            data[idx][2] = 0.0f;
            colors[idx] = dvz_color_rgba(90, 210, 230, 230);
            diameters[idx] = 7.0f;
        }
    }

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 56.0f, .right_px = 16.0f, .bottom_px = 36.0f,
                                        .top_px = 12.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, (double)lattice_max) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, (double)lattice_max) == 0);
    mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
    AT(_scene_panel_data_model(panel, data_to_view));
    for (uint32_t idx = 0; idx < count; idx++)
    {
        visual[idx][0] = data_to_view[0][0] * data[idx][0] + data_to_view[3][0];
        visual[idx][1] = data_to_view[1][1] * data[idx][1] + data_to_view[3][1];
        visual[idx][2] = data[idx][2];
    }

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = visual, .item_count = count},
        {.attr_name = "color", .data = colors, .item_count = count},
        {.attr_name = "diameter_px", .data = diameters, .item_count = count},
    };
    AT(dvz_visual_set_data_many(point, updates, 3) == 0);
    DvzVisualAttachDesc view_attach = dvz_visual_attach_desc();
    view_attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(dvz_panel_add_visual(panel, point, &view_attach) == 0);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.target_count = 11;
    policy.min_pixel_spacing = 75.0f;
    policy.minor_per_interval = 0;
    AT(dvz_axis_set_tick_policy(x_axis, &policy) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &policy) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);
    dvz_panzoom_zoom(pz, (vec2){1.65f, 1.45f});
    dvz_panzoom_pan(pz, (vec2){-0.22f, 0.18f});

    _scene_prepare_axis_visuals(figure);
    float extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, extent));
    float grid_tol_x = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, extent);
    float grid_tol_y = _axis_test_grid_snap_source_tolerance(y_axis, DVZ_DIM_Y, extent);
    DvzMVP apply_mvp = {0};
    _scene_panel_apply_mvp(panel, &apply_mvp);

    DvzFramePlan* plan = dvz_frame_plan("axis.integer_lattice", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    AT(dvz_frame_plan_node_count(plan) == 3);
    uint32_t apply_count = 0;
    uint32_t fixed_count = 0;
    uint32_t visual_count = 0;
    for (uint32_t ni = 0; ni < dvz_frame_plan_node_count(plan); ni++)
    {
        const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, ni);
        ANN(render);
        AT(render->u.render.has_mvp);
        AT(fabsf(render->u.render.apply_mvp.proj[0][0] - apply_mvp.proj[0][0]) < 1e-6f);
        AT(fabsf(render->u.render.apply_mvp.proj[1][1] - apply_mvp.proj[1][1]) < 1e-6f);
        visual_count += render->u.render.visual_count;
        for (uint32_t i = 0; i < render->u.render.visual_count; i++)
        {
            if (render->u.render.controller_modes[i] == DVZ_CONTROLLER_FIXED)
                fixed_count++;
            else
                apply_count++;
        }
    }
    AT(visual_count == 5);
    AT(apply_count == 3);
    AT(fixed_count == 2);
    dvz_frame_plan_destroy(plan);

    uint32_t x_checks = 0;
    for (uint32_t ti = 0; ti < x_axis->tick_count; ti++)
    {
        double value = x_axis->ticks[ti];
        double rounded = round(value);
        if (fabs(value - rounded) > 1e-9 || rounded < 0.0 || rounded > (double)lattice_max)
            continue;
        uint32_t idx = (lattice_max / 2u) * side + (uint32_t)rounded;
        float expected_x = 0.0f;
        AT(_axis_test_apply_mvp_coord(&apply_mvp, visual[idx], DVZ_DIM_X, &expected_x));
        float plot[4] = {0};
        _scene_panel_plot_visual_rect(panel, plot);
        if (expected_x < plot[0] || expected_x > plot[1])
            continue;
        float grid_x = 0.0f;
        AT(_axis_test_find_vertical_grid_center(x_axis, visual[idx][0], grid_tol_x, &grid_x));
        AT(fabsf(grid_x - visual[idx][0]) < grid_tol_x);
        vec3 grid_pos = {grid_x, visual[idx][1], visual[idx][2]};
        float grid_projected_x = 0.0f;
        AT(_axis_test_apply_mvp_coord(&apply_mvp, grid_pos, DVZ_DIM_X, &grid_projected_x));
        AT(fabsf(grid_projected_x - expected_x) < 2e-3f);
        x_checks++;
    }

    uint32_t y_checks = 0;
    for (uint32_t ti = 0; ti < y_axis->tick_count; ti++)
    {
        double value = y_axis->ticks[ti];
        double rounded = round(value);
        if (fabs(value - rounded) > 1e-9 || rounded < 0.0 || rounded > (double)lattice_max)
            continue;
        uint32_t idx = (uint32_t)rounded * side + (lattice_max / 2u);
        float expected_y = 0.0f;
        AT(_axis_test_apply_mvp_coord(&apply_mvp, visual[idx], DVZ_DIM_Y, &expected_y));
        float plot[4] = {0};
        _scene_panel_plot_visual_rect(panel, plot);
        if (expected_y < plot[2] || expected_y > plot[3])
            continue;
        float grid_y = 0.0f;
        AT(_axis_test_find_horizontal_grid_center(y_axis, visual[idx][1], grid_tol_y, &grid_y));
        AT(fabsf(grid_y - visual[idx][1]) < grid_tol_y);
        vec3 grid_pos = {visual[idx][0], grid_y, visual[idx][2]};
        float grid_projected_y = 0.0f;
        AT(_axis_test_apply_mvp_coord(&apply_mvp, grid_pos, DVZ_DIM_Y, &grid_projected_y));
        AT(fabsf(grid_projected_y - expected_y) < 2e-3f);
        y_checks++;
    }

    AT(x_checks >= 3);
    AT(y_checks >= 3);

    dvz_free(diameters);
    dvz_free(colors);
    dvz_free(visual);
    dvz_free(data);
    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_zoom_out_in_grid_regression(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 900, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);

    dvz_panzoom_zoom(pz, (vec2){0.10f, 1.0f});
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_lstep >= 50.0);
    AT(_axis_test_vertical_grid_line_count(axis) > 0);

    dvz_panzoom_zoom(pz, (vec2){20.0f, 1.0f});
    _scene_prepare_axis_visuals(figure);
    AT(axis->tick_lstep <= 1.0);
    AT(_axis_test_vertical_grid_line_count(axis) >= 4);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_axis_panzoom_resize_visual_smoke(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 700, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -10.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -10.0, 10.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzPanzoom* pz = _axis_test_bind_panzoom(scene, panel);
    ANN(pz);

    const uint32_t widths[] = {1000, 320, 900};
    const float zooms[] = {1.0f, 0.25f, 12.0f, 1.5f};
    for (uint32_t wi = 0; wi < 3; wi++)
    {
        dvz_figure_resize(figure, widths[wi], 700);
        for (uint32_t zi = 0; zi < 4; zi++)
        {
            dvz_panzoom_zoom(pz, (vec2){zooms[zi], zooms[zi]});
            dvz_panzoom_pan(pz, (vec2){0.15f * (float)zi, -0.05f * (float)wi});
            _scene_prepare_axis_visuals(figure);
            AT(x_axis->tick_count >= 2);
            AT(y_axis->tick_count >= 2);
            AT(_axis_test_vertical_grid_line_count(x_axis) > 0);
            AT(_axis_test_horizontal_grid_line_count(y_axis) > 0);
        }
    }

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Check that preparing a static axis twice leaves retained axis data clean.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_static_prepare_idempotent(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 700, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.08f, .y = 0.06f, .width = 0.86f, .height = 0.86f});
    ANN(panel);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 56.0f, .right_px = 0.0f, .bottom_px = 54.0f,
                                        .top_px = 0.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -5.0, +5.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);
    AT(dvz_axis_set_label(axis, "x") == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    AT(!_scene_figure_has_pending_render_work(figure));

    _scene_prepare_axis_visuals(figure);
    _scene_prepare_text_visuals(figure);
    AT(_axis_test_attr_dirty_item_count(axis->visual, "position") == 0);
    AT(_axis_test_attr_dirty_item_count(axis->visual, "color") == 0);
    AT(_axis_test_attr_dirty_item_count(axis->grid_visual, "position") == 0);
    AT(_axis_test_attr_dirty_item_count(axis->grid_visual, "color") == 0);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure axis geometry uses the panel clip so outward ticks survive plot scissoring.
 *
 * @param suite the test suite
 * @param item the test item
 * @return zero on success
 */
static int test_axis_visual_clip_rect_panel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 240, 180, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 100.0f, .right_px = 20.0f, .bottom_px = 75.0f,
                                        .top_px = 15.0f}) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    vec3 pos = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 255, 255};
    float size = 8.0f;
    AT(dvz_visual_set_data(point, "position", pos, 1) == 0);
    AT(dvz_visual_set_data(point, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(point, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    _scene_prepare_axis_visuals(figure);
    AT(axis->visual != NULL);
    AT(axis->visual->visible);

    DvzFramePlan* plan = dvz_frame_plan("axis.clip_rect_panel", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    AT(dvz_frame_plan_node_count(plan) == 3);
    uint32_t visual_count = 0;
    uint32_t panel_clip_count = 0;
    uint32_t plot_clip_count = 0;
    uint32_t panel_viewport_count = 0;
    uint32_t plot_viewport_count = 0;
    for (uint32_t ni = 0; ni < dvz_frame_plan_node_count(plan); ni++)
    {
        const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, ni);
        ANN(render);
        visual_count += render->u.render.visual_count;
        for (uint32_t i = 0; i < render->u.render.visual_count; i++)
        {
            if (render->u.render.visual_metadata[i].clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PANEL)
                panel_clip_count++;
            if (render->u.render.visual_metadata[i].clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PLOT)
                plot_clip_count++;
            if (render->u.render.visual_metadata[i].viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_PANEL)
                panel_viewport_count++;
            if (render->u.render.visual_metadata[i].viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_PLOT)
                plot_viewport_count++;
        }
    }
    AT(visual_count == 3);
    AT(panel_clip_count == 1);
    AT(plot_clip_count == 2);
    AT(panel_viewport_count == 1);
    AT(plot_viewport_count == 2);

    dvz_frame_plan_destroy(plan);
    dvz_scene_destroy(scene);
    return 0;
}


int test_axis_dynamic_segment_draw_count(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 100.0) == 0);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);
    AT(dvz_axis_set_grid(axis, true) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    AT(dvz_axis_set_tick_policy(
        axis, &(DvzAxisTickPolicy){DVZ_STRUCT_INIT_FIELDS(DvzAxisTickPolicy), .target_count = 12, .min_pixel_spacing = 0.0f}) == DVZ_OK);
    DvzDrp2CommandStream* stream0 = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    ANN(stream0);
    uint32_t draw0 = _axis_test_draw_vertex_count(stream0);
    AT(draw0 > 0);
    _test_scene_stream_destroy(stream0);

    dvz_diagnostic_report_init(&report);
    AT(dvz_axis_set_tick_policy(
        axis, &(DvzAxisTickPolicy){DVZ_STRUCT_INIT_FIELDS(DvzAxisTickPolicy), .target_count = 2, .min_pixel_spacing = 0.0f}) == DVZ_OK);
    DvzDrp2CommandStream* stream1 = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    ANN(stream1);
    uint32_t draw1 = _axis_test_draw_vertex_count(stream1);
    AT(draw1 > 0);
    AT(draw1 < draw0);
    _test_scene_stream_destroy(stream1);

    dvz_scene_destroy(scene);
    return 0;
}


int test_axis_descriptor_abi_rejects_invalid_structs(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    ANN(axis);

    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &policy) == DVZ_ERROR);

    policy = dvz_axis_tick_policy();
    policy.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &policy) == DVZ_ERROR);

    DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks)};
    ticks.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_ticks(axis, &ticks) == DVZ_ERROR);

    ticks = (DvzAxisTicks){DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks)};
    ticks.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_ticks(axis, &ticks) == DVZ_ERROR);

    DvzAxisStyle style = dvz_axis_style();
    style.struct_size = DVZ_STRUCT_SIZE(DvzAxisStyle) - 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axis, &style) == DVZ_ERROR);

    style = dvz_axis_style();
    style.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_style(axis, &style) == DVZ_ERROR);

    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_view2d(panel, &view) != 0);

    view = dvz_panel_view2d_desc();
    view.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_view2d(panel, &view) != 0);

    DvzPanelAxes2DDesc axes = dvz_panel_axes_2d_desc();
    axes.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_axes_2d(panel, &axes) == DVZ_ERROR);

    axes = dvz_panel_axes_2d_desc();
    axes.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_axes_2d(panel, &axes) == DVZ_ERROR);

    dvz_scene_destroy(scene);
    return 0;
}


static int test_panel_axes_2d_desc(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanelAxes2DDesc desc = dvz_panel_axes_2d_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzPanelAxes2DDesc));
    AT(desc.flags == 0);
    AT(desc.x_label == NULL);
    AT(desc.y_label == NULL);
    return 0;
}


static int test_panel_set_axes_2d(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(x_axis->enabled);
    AT(y_axis->enabled);
    AT(x_axis->style.show_grid);
    AT(y_axis->style.show_grid);
    AT(strcmp(x_axis->label, "") == 0);
    AT(strcmp(y_axis->label, "") == 0);

    DvzPanelAxes2DDesc axes = dvz_panel_axes_2d_desc();
    axes.x_label = "time";
    axes.y_label = "amplitude";
    AT(dvz_panel_set_axes_2d(panel, &axes) == DVZ_OK);
    DvzAxisTickPolicy tick_policy = dvz_axis_tick_policy();
    tick_policy.target_count = 9;
    tick_policy.min_pixel_spacing = 42.0f;
    tick_policy.minor_per_interval = 3;
    AT(dvz_axis_set_tick_policy(x_axis, &tick_policy) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &tick_policy) == DVZ_OK);
    DvzAxisStyle x_style = dvz_axis_style();
    x_style.show_grid = true;
    x_style.spine_width = 2.0f;
    x_style.tick_size_px = 17.0f;
    x_style.grid_color[0] = 11;
    DvzAxisStyle y_style = dvz_axis_style();
    y_style.show_grid = true;
    y_style.spine_width = 3.0f;
    y_style.tick_size_px = 23.0f;
    y_style.grid_color[0] = 99;
    AT(dvz_axis_set_style(x_axis, &x_style) == DVZ_OK);
    AT(dvz_axis_set_style(y_axis, &y_style) == DVZ_OK);

    AT(strcmp(x_axis->label, "time") == 0);
    AT(strcmp(y_axis->label, "amplitude") == 0);
    AT(x_axis->tick_policy.target_count == 9);
    AT(y_axis->tick_policy.target_count == 9);
    AC(x_axis->tick_policy.min_pixel_spacing, 42.0f, 1e-6f);
    AC(y_axis->tick_policy.min_pixel_spacing, 42.0f, 1e-6f);
    AT(x_axis->tick_policy.minor_per_interval == 3);
    AT(y_axis->tick_policy.minor_per_interval == 3);
    AC(x_axis->style.spine_width, 2.0f, 1e-6f);
    AC(y_axis->style.spine_width, 3.0f, 1e-6f);
    AC(x_axis->style.tick_size_px, 17.0f, 1e-6f);
    AC(y_axis->style.tick_size_px, 23.0f, 1e-6f);
    AT(x_axis->style.grid_color[0] == 11);
    AT(y_axis->style.grid_color[0] == 99);

    axes.struct_size = DVZ_STRUCT_SIZE(DvzPanelAxes2DDesc) - 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_axes_2d(panel, &axes) == DVZ_ERROR);

    axes = dvz_panel_axes_2d_desc();
    axes.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_axes_2d(panel, &axes) == DVZ_ERROR);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Check that equal-aspect data grid lines and fixed ticks use the fitted data-to-view transform.
 *
 * @param suite the test suite
 * @param item the test case
 * @return zero on success
 */
static int test_axis_equal_aspect_axis_alignment(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, +1.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, +1.0) == 0);
    view.padding = 0.0;
    AT(dvz_panel_set_view2d(panel, &view) == 0);

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(x_axis);
    ANN(y_axis);
    AT(dvz_axis_set_grid(x_axis, true) == DVZ_OK);
    AT(dvz_axis_set_grid(y_axis, true) == DVZ_OK);

    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    policy.target_count = 5;
    policy.minor_per_interval = 0;
    AT(dvz_axis_set_tick_policy(x_axis, &policy) == DVZ_OK);
    AT(dvz_axis_set_tick_policy(y_axis, &policy) == DVZ_OK);

    _scene_prepare_axis_visuals(figure);

    mat4 data_to_view = GLM_MAT4_IDENTITY_INIT;
    AT(_scene_panel_data_model(panel, data_to_view));
    DvzMVP apply_mvp = {0};
    _scene_panel_apply_mvp(panel, &apply_mvp);
    float plot[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    _scene_panel_plot_visual_rect(panel, plot);
    float visible_extent[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    AT(_scene_panel_panzoom_extent(panel, visible_extent));
    float grid_tol_x = _axis_test_grid_snap_source_tolerance(x_axis, DVZ_DIM_X, visible_extent);
    float grid_tol_y = _axis_test_grid_snap_source_tolerance(y_axis, DVZ_DIM_Y, visible_extent);

    bool checked_x = false;
    for (uint32_t i = 0; i < x_axis->tick_count; i++)
    {
        double value = x_axis->ticks[i];
        if (fabs(value - 0.5) > 1e-9)
            continue;
        float expected_x = data_to_view[0][0] * (float)value + data_to_view[3][0];
        float grid_x = 0.0f;
        AT(_axis_test_find_vertical_grid_center(x_axis, expected_x, grid_tol_x, &grid_x));
        AT(fabsf(grid_x - expected_x) < grid_tol_x);
        float grid_min_y = 0.0f;
        float grid_max_y = 0.0f;
        AT(_axis_test_vertical_grid_bounds(
            x_axis, expected_x, grid_tol_x, &grid_min_y, &grid_max_y));
        AT(fabsf(grid_min_y - visible_extent[2]) <= 2.0f * grid_tol_y);
        AT(fabsf(grid_max_y - visible_extent[3]) <= 2.0f * grid_tol_y);
        float plot_clip_x = 0.0f;
        AT(_axis_test_apply_mvp_coord(
            &apply_mvp, (vec3){expected_x, 0.0f, 0.0f}, DVZ_DIM_X, &plot_clip_x));
        float fixed_x = plot[0] + 0.5f * (plot_clip_x + 1.0f) * (plot[1] - plot[0]);
        float tick_x = 0.0f;
        AT(_axis_test_find_major_tick_center(x_axis, fixed_x, 2e-3f, &tick_x));
        AT(fabsf(tick_x - fixed_x) < 2e-3f);
        checked_x = true;
    }
    AT(checked_x);

    bool checked_y = false;
    for (uint32_t i = 0; i < y_axis->tick_count; i++)
    {
        double value = y_axis->ticks[i];
        if (fabs(value - 0.5) > 1e-9)
            continue;
        float expected_y = data_to_view[1][1] * (float)value + data_to_view[3][1];
        float grid_y = 0.0f;
        AT(_axis_test_find_horizontal_grid_center(y_axis, expected_y, grid_tol_y, &grid_y));
        AT(fabsf(grid_y - expected_y) < grid_tol_y);
        float grid_min_x = 0.0f;
        float grid_max_x = 0.0f;
        AT(_axis_test_horizontal_grid_bounds(
            y_axis, expected_y, grid_tol_y, &grid_min_x, &grid_max_x));
        AT(fabsf(grid_min_x - visible_extent[0]) <= 2.0f * grid_tol_x);
        AT(fabsf(grid_max_x - visible_extent[1]) <= 2.0f * grid_tol_x);
        float plot_clip_y = 0.0f;
        AT(_axis_test_apply_mvp_coord(
            &apply_mvp, (vec3){0.0f, expected_y, 0.0f}, DVZ_DIM_Y, &plot_clip_y));
        float fixed_y = plot[2] + 0.5f * (plot_clip_y + 1.0f) * (plot[3] - plot[2]);
        float tick_y = 0.0f;
        AT(_axis_test_find_major_tick_center(y_axis, fixed_y, 2e-3f, &tick_y));
        AT(fabsf(tick_y - fixed_y) < 2e-3f);
        checked_y = true;
    }
    AT(checked_y);

    dvz_scene_destroy(scene);
    return 0;
}


int test_scene_axis(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,axis";

    TST_MODULE(suite, "scene");
    TST_GROUP("axis");

    TST_CASE(test_axis_domain_and_ticks);
    TST_CASE(test_axis_minor_ticks);
    TST_CASE(test_axis_tick_direction);
    TST_CASE(test_axis_spine_draws_after_ticks);
    TST_CASE(test_axis_tick_density_tracks_panel_size);
    TST_CASE(test_axis_text_labels);
    TST_CASE(test_axis_hidden_tick_labels);
    TST_CASE(test_axis_tick_label_text_box);
    TST_CASE(test_axis_rotated_tick_labels);
    TST_CASE(test_axis_explicit_ticks_and_labels);
    TST_CASE(test_axis_explicit_reversed_ticks_grid_alignment);
    TST_CASE(test_axis_numeric_unit_labels);
    TST_CASE(test_axis_numeric_offset_labels);
    TST_CASE(test_axis_label_precision);
    TST_CASE(test_axis_unit_offset_labels);
    TST_CASE(test_axis_datetime_labels);
    TST_CASE(test_axis_text_hidpi_scales_glyph_bounds);
    TST_CASE(test_axis_text_renderer_style);
    TST_CASE(test_axis_text_updates_after_domain_change);
    TST_CASE(test_axis_text_pixel_reserve);
    TST_CASE(test_axis_text_inset_panel_coordinates);
    TST_CASE(test_panel_data_model_positions);
    TST_CASE(test_panel_transform_point);
    TST_CASE(test_axis_plot_margins);
    TST_CASE(test_axis_panel_reserve);
    TST_CASE(test_axis_auto_reserve_tracks_label_and_resize);
    TST_CASE(test_panel_visible_domain);
    TST_CASE(test_panel_view2d);
    TST_CASE(test_panel_view2d_reversed_domains);
    TST_CASE(test_axis_equal_aspect_axis_alignment);
    TST_CASE(test_axis_panzoom_visible_domain);
    TST_CASE(test_axis_panzoom_layout_aligns_grid_to_plot);
    TST_CASE(test_axis_grid_uses_plot_source_extent);
    TST_CASE(test_axis_grid_style_margins_do_not_double_clip);
    TST_CASE(test_axis_grid_centers_snap_after_panzoom);
    TST_CASE(test_axis_data_visual_mvp_uses_view_extent_after_resize);
    TST_CASE(test_axis_default_data_attachment_uses_default_domain);
    TST_CASE(test_axis_default_data_zero_differs_from_explicit_view_zero);
    TST_CASE(test_axis_raw_visual_panzoom_alignment);
    TST_CASE(test_axis_integer_lattice_panzoom_alignment);
    TST_CASE(test_axis_zoom_out_in_grid_regression);
    TST_CASE(test_axis_panzoom_resize_visual_smoke);
    TST_CASE(test_axis_static_prepare_idempotent);
    TST_CASE(test_axis_visual_clip_rect_panel);
    TST_CASE(test_axis_dynamic_segment_draw_count);
    TST_CASE(test_panel_axes_2d_desc);
    TST_CASE(test_panel_set_axes_2d);
    TST_CASE(test_axis_descriptor_abi_rejects_invalid_structs);
    return 0;
}
