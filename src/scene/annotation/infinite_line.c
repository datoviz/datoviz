/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Infinite lines (Matplotlib's AxLine)                                                         */
/*************************************************************************************************/

/*
 * Matplotlib 3.11 AxLine.get_transform: the anchor (and second point) are mapped by
 * transform - transData + transScale into scaled space; the slope is in scaled data units. With
 * the view limits (vxlo, vylo), (vxhi, vyhi) in viewLim order:
 *   slope == 0:  start (vxlo, y1), stop (vxhi, y1)
 *   slope inf:   start (x1, vylo), stop (x1, vyhi)
 *   otherwise:   sort the four (x, y) intersections with the view lines, keep the middle two.
 * The same expressions and order are used here in float64. Only start and stop must be finite;
 * the two outer intersections may be infinite. A line that misses the view yields a segment
 * outside it, clipped to nothing, which is a normal OK state.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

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

static DvzPanelAttach* _line_attach(DvzPanel* panel, const DvzVisual* visual)
{
    if (panel == NULL || visual == NULL)
        return NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual && panel->visuals[i].infinite_line)
            return &panel->visuals[i];
    return NULL;
}



static bool _line_desc_valid(const DvzInfiniteLineDesc* line)
{
    if (line == NULL || line->struct_size != sizeof(DvzInfiniteLineDesc) || line->flags != 0)
        return false;
    if (line->mode != DVZ_INFINITE_LINE_THROUGH && line->mode != DVZ_INFINITE_LINE_SLOPE)
        return false;
    if (line->anchor_space != DVZ_INFINITE_LINE_SPACE_DATA &&
        line->anchor_space != DVZ_INFINITE_LINE_SPACE_PLOT_FRACTION)
        return false;
    if (!isfinite(line->anchor[0]) || !isfinite(line->anchor[1]))
        return false;
    if (line->mode == DVZ_INFINITE_LINE_THROUGH)
        return isfinite(line->through[0]) && isfinite(line->through[1]);
    return !isnan(line->slope);
}



/* Python tuple order: compare x, then y. */
static bool _line_tuple_less(const double a[2], const double b[2])
{
    if (a[0] != b[0])
        return a[0] < b[0];
    return a[1] < b[1];
}



/**
 * The view limits in the panel's domain order: the resolved source view while the panel is not
 * navigated (bit-exact producer limits), the visible domain otherwise.
 */
static bool _line_view(DvzPanel* panel, double vx[2], double vy[2])
{
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved) || resolved.projected)
        return false;
    float extent[4] = {0};
    if (_scene_panel_panzoom_extent(panel, extent) &&
        memcmp(extent, resolved.view_extent, sizeof(extent)) == 0)
    {
        vx[0] = resolved.scaled_x[0];
        vx[1] = resolved.scaled_x[1];
        vy[0] = resolved.scaled_y[0];
        vy[1] = resolved.scaled_y[1];
        return true;
    }
    return dvz_panel_visible_domain(panel, DVZ_DIM_X, &vx[0], &vx[1]) &&
           dvz_panel_visible_domain(panel, DVZ_DIM_Y, &vy[0], &vy[1]);
}



/**
 * Compute the segment of one line for given view limits, Matplotlib's AxLine rule.
 *
 * @param line the definition
 * @param vx view x limits (viewLim order)
 * @param vy view y limits (viewLim order)
 * @param out the state to fill (status, reason, case, start, stop)
 */
void _infinite_line_segment(
    const DvzInfiniteLineDesc* line, const double vx[2], const double vy[2],
    DvzInfiniteLineState* out)
{
    ANN(line);
    ANN(out);
    out->status = DVZ_INFINITE_LINE_REFUSED;
    out->line_case = DVZ_INFINITE_LINE_CASE_NONE;
    memset(out->start, 0, sizeof(out->start));
    memset(out->stop, 0, sizeof(out->stop));
    out->view_x[0] = vx[0];
    out->view_x[1] = vx[1];
    out->view_y[0] = vy[0];
    out->view_y[1] = vy[1];
    if (!isfinite(vx[0]) || !isfinite(vx[1]) || !isfinite(vy[0]) || !isfinite(vy[1]))
    {
        out->reason = DVZ_INFINITE_LINE_REASON_NONFINITE;
        return;
    }

    // Anchor (and second point) in scaled data space. DATA maps through the identity of a
    // linear scale; PLOT_FRACTION through the current view, as transAxes - transData does.
    double p[2][2] = {{line->anchor[0], line->anchor[1]}, {line->through[0], line->through[1]}};
    const uint32_t npts = line->mode == DVZ_INFINITE_LINE_THROUGH ? 2u : 1u;
    if (line->anchor_space == DVZ_INFINITE_LINE_SPACE_PLOT_FRACTION)
    {
        for (uint32_t i = 0; i < npts; i++)
        {
            p[i][0] = vx[0] + p[i][0] * (vx[1] - vx[0]);
            p[i][1] = vy[0] + p[i][1] * (vy[1] - vy[0]);
        }
    }
    const double x1 = p[0][0], y1 = p[0][1];
    double slope = line->slope;
    if (line->mode == DVZ_INFINITE_LINE_THROUGH)
    {
        const double dx = p[1][0] - x1;
        const double dy = p[1][1] - y1;
        if (dx == 0)
        {
            if (dy == 0)
            {
                out->reason = DVZ_INFINITE_LINE_REASON_IDENTICAL;
                return;
            }
            slope = INFINITY;
        }
        else
        {
            slope = dy / dx;
        }
    }
    if (!isfinite(x1) || !isfinite(y1) || isnan(slope))
    {
        out->reason = DVZ_INFINITE_LINE_REASON_NONFINITE;
        return;
    }

    double start[2] = {0}, stop[2] = {0};
    if (slope == 0)
    {
        out->line_case = DVZ_INFINITE_LINE_CASE_HORIZONTAL;
        start[0] = vx[0], start[1] = y1;
        stop[0] = vx[1], stop[1] = y1;
    }
    else if (isinf(slope))
    {
        out->line_case = DVZ_INFINITE_LINE_CASE_VERTICAL;
        start[0] = x1, start[1] = vy[0];
        stop[0] = x1, stop[1] = vy[1];
    }
    else
    {
        out->line_case = DVZ_INFINITE_LINE_CASE_GENERAL;
        double pts[4][2] = {
            {vx[0], y1 + (vx[0] - x1) * slope},
            {vx[1], y1 + (vx[1] - x1) * slope},
            {x1 + (vy[0] - y1) / slope, vy[0]},
            {x1 + (vy[1] - y1) / slope, vy[1]},
        };
        // Stable insertion sort, as Python's sorted() on tuples.
        for (uint32_t i = 1; i < 4; i++)
        {
            double key[2] = {pts[i][0], pts[i][1]};
            int32_t j = (int32_t)i - 1;
            while (j >= 0 && _line_tuple_less(key, pts[j]))
            {
                pts[j + 1][0] = pts[j][0];
                pts[j + 1][1] = pts[j][1];
                j--;
            }
            pts[j + 1][0] = key[0];
            pts[j + 1][1] = key[1];
        }
        start[0] = pts[1][0], start[1] = pts[1][1];
        stop[0] = pts[2][0], stop[1] = pts[2][1];
    }
    if (!isfinite(start[0]) || !isfinite(start[1]) || !isfinite(stop[0]) || !isfinite(stop[1]))
    {
        out->reason = DVZ_INFINITE_LINE_REASON_NONFINITE;
        out->line_case = DVZ_INFINITE_LINE_CASE_NONE;
        return;
    }
    out->status = DVZ_INFINITE_LINE_OK;
    out->reason = DVZ_INFINITE_LINE_REASON_NONE;
    memcpy(out->start, start, sizeof(start));
    memcpy(out->stop, stop, sizeof(stop));
}



/* Match the producer's quarter-pixel bound at the current view and plot size. Check the
 * magnitude before narrowing, including finite endpoints of lines that miss the view. */
static bool _line_axis_precise(const double view[2], double start, double stop, double pixels)
{
    const double span = fabs(view[1] - view[0]);
    const double magnitude =
        fmax(fmax(fabs(view[0]), fabs(view[1])), fmax(fabs(start), fabs(stop)));
    if (!(span > 0 && pixels > 0 && magnitude < (double)FLT_MAX))
        return false;
    const float value = (float)magnitude;
    if (value == FLT_MAX)
        return false;
    const double spacing = (double)nextafterf(value, INFINITY) - (double)value;
    return spacing * pixels <= 0.25 * span;
}



/* Compute one attachment's state for the current view; true when it changed. */
static bool _line_resolve(DvzPanel* panel, DvzPanelAttach* attach)
{
    ANN(panel);
    ANN(attach);
    DvzInfiniteLineState next = {.struct_size = sizeof(DvzInfiniteLineState)};
    double vx[2] = {0}, vy[2] = {0};
    if (panel->axes3d != NULL || attach->domain_x != 0 || attach->domain_y != 0)
    {
        next.status = DVZ_INFINITE_LINE_REFUSED;
        next.reason = DVZ_INFINITE_LINE_REASON_PANEL;
    }
    else if (
        panel->axis_scales[0].kind != DVZ_AXIS_SCALE_LINEAR ||
        panel->axis_scales[1].kind != DVZ_AXIS_SCALE_LINEAR)
    {
        next.status = DVZ_INFINITE_LINE_REFUSED;
        next.reason = DVZ_INFINITE_LINE_REASON_SCALE;
    }
    else if (!_line_view(panel, vx, vy))
    {
        next.status = DVZ_INFINITE_LINE_REFUSED;
        next.reason = DVZ_INFINITE_LINE_REASON_PANEL;
    }
    else
    {
        _infinite_line_segment(&attach->line, vx, vy, &next);
        DvzRect plot = {0};
        if (next.status == DVZ_INFINITE_LINE_OK &&
            (!dvz_panel_plot_rect_px(panel, &plot) ||
             !_line_axis_precise(vx, next.start[0], next.stop[0], plot.width) ||
             !_line_axis_precise(vy, next.start[1], next.stop[1], plot.height)))
        {
            next.status = DVZ_INFINITE_LINE_REFUSED;
            next.reason = DVZ_INFINITE_LINE_REASON_PRECISION;
            next.line_case = DVZ_INFINITE_LINE_CASE_NONE;
            memset(next.start, 0, sizeof(next.start));
            memset(next.stop, 0, sizeof(next.stop));
        }
    }
    DvzInfiniteLineState* cur = &attach->line_state;
    next.generation = cur->generation;
    const bool same = cur->generation != 0 && cur->status == next.status &&
                      cur->reason == next.reason && cur->line_case == next.line_case &&
                      memcmp(cur->start, next.start, sizeof(next.start)) == 0 &&
                      memcmp(cur->stop, next.stop, sizeof(next.stop)) == 0 &&
                      memcmp(cur->view_x, next.view_x, sizeof(next.view_x)) == 0 &&
                      memcmp(cur->view_y, next.view_y, sizeof(next.view_y)) == 0;
    if (same)
        return false;
    next.generation = cur->generation + 1;
    *cur = next;
    return true;
}



/* Upload the committed segment to the path, or hide it. */
static void _line_upload(DvzPanelAttach* attach)
{
    DvzVisual* visual = attach->visual;
    const DvzInfiniteLineState* st = &attach->line_state;
    if (st->status != DVZ_INFINITE_LINE_OK)
    {
        visual->visible = false;
        return;
    }
    float pos[2][3] = {
        {(float)st->start[0], (float)st->start[1], 0.0f},
        {(float)st->stop[0], (float)st->stop[1], 0.0f},
    };
    DvzVisualDataUpdate update = {.attr_name = "position", .data = pos, .item_count = 2};
    if (dvz_visual_set_data_many(visual, &update, 1) != 0)
    {
        visual->visible = false;
        return;
    }
    visual->visible = true;
}



/*************************************************************************************************/
/*  Frame prepare                                                                                */
/*************************************************************************************************/

void _scene_panel_prepare_infinite_lines(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPanelAttach* attach = &panel->visuals[i];
        if (!attach->infinite_line || attach->visual == NULL)
            continue;
        if (_line_resolve(panel, attach))
            _line_upload(attach);
    }
}



/*************************************************************************************************/
/*  Public functions                                                                             */
/*************************************************************************************************/

DvzResult dvz_panel_add_visual_infinite_line(
    DvzPanel* panel, DvzVisual* visual, const DvzVisualAttachDesc* desc,
    const DvzInfiniteLineDesc* line)
{
    if (panel == NULL || visual == NULL || visual->type != DVZ_VISUAL_TYPE_PATH ||
        !_line_desc_valid(line))
        return DVZ_ERROR;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return DVZ_ERROR;
    // Two placeholder vertices so the path is well formed before the first prepared frame.
    float pos[2][3] = {{0}};
    DvzVisualDataUpdate update = {.attr_name = "position", .data = pos, .item_count = 2};
    if (dvz_visual_set_data_many(visual, &update, 1) != 0)
        return DVZ_ERROR;
    if (dvz_panel_add_visual(panel, visual, desc) != DVZ_OK)
        return DVZ_ERROR;
    DvzPanelAttach* attach = &panel->visuals[panel->visual_count - 1];
    ASSERT(attach->visual == visual);
    if (attach->coord_space != DVZ_VISUAL_COORD_DATA)
    {
        _scene_panel_remove_attach(panel, panel->visual_count - 1);
        return DVZ_ERROR;
    }
    attach->infinite_line = true;
    attach->line = *line;
    attach->line_state = (DvzInfiniteLineState){.struct_size = sizeof(DvzInfiniteLineState)};
    // Never a query, pick or bounds participant; hidden until its first committed segment.
    visual->query_capabilities = 0;
    visual->visible = false;
    if (panel->figure != NULL)
        _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



DvzResult dvz_panel_remove_infinite_line(DvzPanel* panel, DvzVisual* visual)
{
    DvzPanelAttach* attach = _line_attach(panel, visual);
    if (attach == NULL)
        return DVZ_ERROR;
    _scene_panel_remove_attach(panel, (uint32_t)(attach - panel->visuals));
    if (panel->figure != NULL)
        _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



DvzResult
dvz_panel_infinite_line_state(DvzPanel* panel, const DvzVisual* visual, DvzInfiniteLineState* out)
{
    if (out == NULL || out->struct_size != sizeof(DvzInfiniteLineState))
        return DVZ_ERROR;
    DvzPanelAttach* attach = _line_attach(panel, visual);
    if (attach == NULL)
        return DVZ_ERROR;
    // Same computation as the next frame; the drawn path is updated with it.
    if (_line_resolve(panel, attach))
        _line_upload(attach);
    *out = attach->line_state;
    return DVZ_OK;
}
