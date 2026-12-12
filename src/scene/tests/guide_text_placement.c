/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing guide text placement: aligned Y labels, title scale and title placement             */
/*************************************************************************************************/

/*
 * Regressions for the aligned Y-label band contract (the label's inner edge sits label_gap
 * outside the measured tick-label column) and for panel titles (glyphs scaled once by device x
 * user scale; centred on the plot; bottom just above the plot; inside the panel when its reserve
 * collapses; title-only strips centred on their own cells).
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "test_scene.h"
#include "testing.h"

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#endif



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define GT_EPS 0.6f

static const double GT_WIDE_VALUES[3] = {0.0, 0.5, 1.0};
static const char* const GT_WIDE_LABELS[3] = {"-123456789.25", "-123456789.50", "-123456789.75"};
static const char* const GT_SHORT_LABELS[3] = {"0", "1", "2"};
static const double GT_MID_VALUES[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
static const char* const GT_MID_LABELS[5] = {"0", "5000", "10000", "15000", "20000"};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Run the layout part of one frame twice: grid solve, axes (measured bands), text.
 *
 * @param figure the figure
 */
static void _gt_frame(DvzFigure* figure)
{
    for (uint32_t i = 0; i < 2; i++)
    {
        (void)_scene_figure_resolve_layouts(figure);
        _scene_prepare_axis_visuals(figure);
        _scene_prepare_text_visuals(figure);
    }
}



/**
 * Return one panel's plot rectangle in figure logical pixels.
 *
 * @param panel the panel
 * @return plot rectangle
 */
static DvzRect _gt_plot(DvzPanel* panel)
{
    DvzRect rect = {0};
    (void)dvz_panel_plot_rect_px(panel, &rect);
    return rect;
}



/**
 * Return one panel's outer rectangle in figure logical pixels.
 *
 * @param panel the panel
 * @return panel rectangle
 */
static DvzRect _gt_outer(const DvzPanel* panel)
{
    DvzRect rect = {0};
    _scene_panel_pixel_rect(panel, &rect.x, &rect.y, &rect.width, &rect.height);
    return rect;
}



/**
 * Return the drawn box of one axis text item in figure logical pixels.
 *
 * Mirrors the glyph shader: local y-down offsets (lx, ly) map to pixels by
 * (cos a * lx + sin a * ly, -sin a * lx + cos a * ly).
 *
 * @param axis the axis
 * @param index text item index
 * @param out_box output box as x0, y0, x1, y1
 * @return whether the item could be measured
 */
static bool _gt_item_box(DvzAxis* axis, uint32_t index, float out_box[4])
{
    if (index >= axis->text_count)
        return false;
    DvzFigure* figure = axis->panel->figure;
    float sizes_max = 0.0f;
    for (uint32_t i = 0; i < axis->text_count; i++)
        sizes_max = fmaxf(sizes_max, axis->text_sizes[i]);
    float w = 0.0f, h = 0.0f;
    if (!_text_visual_measure(
            figure, axis->text_visual, axis->text_labels[index], axis->text_sizes[index],
            sizes_max, &w, &h))
        return false;
    float user = _scene_scale_or_one(figure->user_scale);
    w *= user;
    h *= user;
    DvzRect outer = _gt_outer(axis->panel);
    float a = axis->text_angles[index];
    float c = cosf(a), s = sinf(a);
    float ax = axis->text_anchors[index][0], ay = axis->text_anchors[index][1];
    float lx[2] = {-ax * w, (1.0f - ax) * w};
    float ly[2] = {-ay * h, (1.0f - ay) * h};
    out_box[0] = out_box[1] = +INFINITY;
    out_box[2] = out_box[3] = -INFINITY;
    for (uint32_t i = 0; i < 2; i++)
        for (uint32_t j = 0; j < 2; j++)
        {
            float x = outer.x + axis->text_positions[index][0] + c * lx[i] + s * ly[j];
            float y = outer.y + axis->text_positions[index][1] - s * lx[i] + c * ly[j];
            out_box[0] = fminf(out_box[0], x);
            out_box[1] = fminf(out_box[1], y);
            out_box[2] = fmaxf(out_box[2], x);
            out_box[3] = fmaxf(out_box[3], y);
        }
    return true;
}



/**
 * Check that a rotated Y-axis text item sits outside the tick-label column and inside the band.
 *
 * @param panel the panel
 * @param text the Y label or offset text string
 * @return 0 on success
 */
static int _gt_check_y_text(DvzPanel* panel, const char* text)
{
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    ANN(axis);
    AT(axis->measure_valid);
    float user = _scene_scale_or_one(panel->figure->user_scale);
    float tick_min_x = +INFINITY;
    float box[4] = {0};
    bool found = false;
    for (uint32_t i = 0; i < axis->text_count; i++)
    {
        float b[4] = {0};
        AT(_gt_item_box(axis, i, b));
        if (strcmp(axis->text_labels[i], text) == 0)
        {
            dvz_memcpy(box, sizeof(box), b, sizeof(b));
            found = true;
        }
        else if (axis->text_angles[i] == 0.0f)
            tick_min_x = fminf(tick_min_x, b[0]);
    }
    AT(found);
    AT(isfinite(tick_min_x));
    DvzRect plot = _gt_plot(panel);
    DvzRect outer = _gt_outer(panel);
    DvzPanelReserve band = {0};
    AT(dvz_panel_natural_reserve(panel, &band, NULL));
    float gap = axis->style.label_gap_px * user;
    float band_x = plot.x - band.left_px * user;
    log_info(
        "y text '%s' (user %.1f): box x [%.2f, %.2f], tick column from %.2f, label gap %.2f, "
        "band from %.2f, panel from %.2f",
        text, user, box[0], box[2], tick_min_x, gap, band_x, outer.x);
    // Near (inner) edge: exactly label_gap outside the measured tick-label column.
    AC(box[2], tick_min_x - gap, GT_EPS);
    AT(box[2] < tick_min_x - 0.5f * gap);
    // Far edge: inside the solved band and the panel.
    AT(box[0] >= band_x - GT_EPS);
    AT(box[0] >= outer.x - GT_EPS);
    return 0;
}


/**
 * Make one panel's Y axis show wide explicit tick labels.
 *
 * @param panel the panel
 * @return whether the ticks were accepted
 */
static bool _gt_wide_ticks(DvzPanel* panel)
{
    DvzAxisTicks ticks = {
        .struct_size = sizeof(DvzAxisTicks),
        .count = 3,
        .values = GT_WIDE_VALUES,
        .labels = GT_WIDE_LABELS};
    return dvz_axis_set_ticks(dvz_panel_axis(panel, DVZ_DIM_Y), &ticks) == DVZ_OK;
}



/**
 * Create one aligned-grid panel with 2D axes.
 *
 * @param grid the grid
 * @param row row
 * @param col column
 * @param ylabel Y label, or NULL
 * @return the panel
 */
static DvzPanel* _gt_panel(DvzGrid* grid, uint32_t row, uint32_t col, const char* ylabel)
{
    DvzPanel* panel = dvz_grid_panel(grid, row, col);
    ANN(panel);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0);
    DvzPanelAxes2DDesc desc = dvz_panel_axes_2d_desc();
    desc.y_label = ylabel;
    (void)dvz_panel_set_axes_2d(panel, &desc);
    return panel;
}



/**
 * Measure the clearance between one Y axis label and its tick-label column.
 *
 * @param axis the Y axis, laid out
 * @param out_clear output gap between the label's inner edge and the tick-label column
 * @param out_box output label box in figure logical pixels
 * @param out_column output outer edge of the tick-label column
 * @return 0 on success
 */
static int
_gt_y_clearance(DvzAxis* axis, float* out_clear, float out_box[4], float* out_column)
{
    float tick_lo = +INFINITY, tick_hi = -INFINITY;
    bool found = false;
    for (uint32_t i = 0; i < axis->text_count; i++)
    {
        float b[4] = {0};
        AT(_gt_item_box(axis, i, b));
        if (axis->text_angles[i] != 0.0f && strcmp(axis->text_labels[i], axis->label) == 0)
        {
            dvz_memcpy(out_box, 4 * sizeof(float), b, sizeof(b));
            found = true;
        }
        else if (axis->text_angles[i] == 0.0f)
        {
            tick_lo = fminf(tick_lo, b[0]);
            tick_hi = fmaxf(tick_hi, b[2]);
        }
    }
    AT(found);
    AT(isfinite(tick_lo) && isfinite(tick_hi));
    DvzRect plot = _gt_plot(axis->panel);
    // A label left of the plot faces the left edge of the column, a right label its right edge.
    bool right = 0.5f * (out_box[0] + out_box[2]) > plot.x + 0.5f * plot.width;
    *out_clear = right ? out_box[0] - tick_hi : tick_lo - out_box[2];
    *out_column = right ? tick_hi : tick_lo;
    return 0;
}



/**
 * Run the layout part of one frame twice, colour bars included.
 *
 * @param figure the figure
 */
static void _gt_frame_colorbar(DvzFigure* figure)
{
    for (uint32_t i = 0; i < 2; i++)
    {
        (void)_scene_figure_resolve_layouts(figure);
        _scene_prepare_axis_visuals(figure);
        _scene_prepare_colorbar_visuals(figure, NULL);
        _scene_prepare_text_visuals(figure);
    }
}



/**
 * Return the drawn box of one colour-bar text item in figure logical pixels.
 *
 * @param colorbar the colour bar, laid out
 * @param index text item index
 * @param out_box output box as x0, y0, x1, y1
 * @return whether the item could be measured
 */
static bool _gt_colorbar_box(DvzColorbar* colorbar, uint32_t index, float out_box[4])
{
    if (index >= colorbar->text_count || colorbar->text_angles[index] != 0.0f)
        return false;
    DvzFigure* figure = colorbar->panel->figure;
    float sizes_max = 0.0f;
    for (uint32_t i = 0; i < colorbar->text_count; i++)
        sizes_max = fmaxf(sizes_max, colorbar->text_sizes[i]);
    float w = 0.0f, h = 0.0f;
    if (!_text_visual_measure(
            figure, colorbar->text_visual, colorbar->text_labels[index],
            colorbar->text_sizes[index], sizes_max, &w, &h))
        return false;
    DvzRect outer = _gt_outer(colorbar->panel);
    float x = outer.x + colorbar->text_positions[index][0];
    float y = outer.y + colorbar->text_positions[index][1];
    out_box[0] = x - colorbar->text_anchors[index][0] * w;
    out_box[1] = y - colorbar->text_anchors[index][1] * h;
    out_box[2] = out_box[0] + w;
    out_box[3] = out_box[1] + h;
    return true;
}



/**
 * Create one panel with a right colour bar over the scale 1..2 (ticks 1.0 to 2.0 by default).
 *
 * @param grid the grid
 * @param axes whether the panel shows 2D axes
 * @param interior whether to use explicit ticks away from the ramp ends
 * @param out_colorbar output colour bar
 * @return the panel
 */
static DvzPanel*
_gt_colorbar_panel(DvzGrid* grid, bool axes, bool interior, DvzColorbar** out_colorbar)
{
    static const double values[2] = {1.25, 1.75};
    static const char* const labels[2] = {"1.25", "1.75"};
    DvzPanel* panel = NULL;
    if (axes)
        panel = _gt_panel(grid, 0, 0, "YLabel");
    else
    {
        panel = dvz_grid_panel(grid, 0, 0);
        ANN(panel);
        (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    }
    // Y end labels stay inside the plot: only the colour bar reaches the plot ends.
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, -0.05, 1.05);
    DvzScene* scene = panel->figure->scene;
    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    ANN(scale);
    (void)dvz_scale_set_domain(scale, 1.0, 2.0);
    DvzColorbar* colorbar = dvz_colorbar(panel, scale, NULL);
    ANN(colorbar);
    (void)dvz_colorbar_set_title(colorbar, "ZLabel");
    if (interior)
    {
        DvzColorbarTicks ticks = dvz_colorbar_ticks();
        ticks.count = 2;
        ticks.values = values;
        ticks.labels = labels;
        (void)dvz_colorbar_set_ticks(colorbar, &ticks);
    }
    *out_colorbar = colorbar;
    return panel;
}




/**
 * Return the guide layout of one panel's title in its frame snapshot.
 *
 * @param panel the panel
 * @param out output guide layout
 * @return whether the snapshot has a title guide
 */
static bool _gt_title_guide(DvzPanel* panel, DvzGuideLayout* out)
{
    DvzPanelFrameSnapshot* snapshot = dvz_panel_resolve_frame(panel);
    if (snapshot == NULL)
        return false;
    bool found = false;
    uint32_t count = dvz_panel_frame_guide_count(snapshot);
    for (uint32_t i = 0; i < count; i++)
    {
        DvzGuideLayout guide = {0};
        if (dvz_panel_frame_guide_layout(snapshot, i, &guide) &&
            guide.role == DVZ_GUIDE_ROLE_PANEL_TITLE)
        {
            *out = guide;
            found = true;
        }
    }
    dvz_panel_frame_unref(snapshot);
    return found;
}



/**
 * Check that one centred title is centred on the plot and ends the gap above it.
 *
 * @param panel the panel
 * @param title the title
 * @param what case name for the log
 * @return 0 on success
 */
static int _gt_check_title(DvzPanel* panel, DvzPanelTitle* title, const char* what)
{
    float user = _scene_scale_or_one(panel->figure->user_scale);
    DvzRect plot = _gt_plot(panel);
    DvzRect outer = _gt_outer(panel);
    DvzGuideLayout guide = {0};
    AT(_gt_title_guide(panel, &guide));
    float cx = guide.box_px.x + 0.5f * guide.box_px.width;
    float bottom = guide.box_px.y + guide.box_px.height;
    float gap = title->title_gap_px * user;
    log_info(
        "title %s: box %.2f %.2f %.2f %.2f, plot %.2f %.2f %.2f %.2f, panel x %.2f w %.2f", what,
        guide.box_px.x, guide.box_px.y, guide.box_px.width, guide.box_px.height, plot.x, plot.y,
        plot.width, plot.height, outer.x, outer.width);
    AC(cx, plot.x + 0.5f * plot.width, 0.01f);
    AC(bottom, plot.y - gap, 0.01f);
    // The drawn anchor matches the snapshot.
    AC((float)title->placement.position[1], plot.y - gap - outer.y, 0.01f);
    AT(guide.box_px.y >= outer.y - 0.01f);
    return 0;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Aligned 1x2 and 2x1 grids with asymmetric tick-label widths: each Y label starts label_gap
 * outside its own tick-label column and ends inside the band, at user scale 1 and 2.
 */
static int test_guide_text_aligned_ylabel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t layout = 0; layout < 2; layout++)
    {
        for (uint32_t si = 0; si < 2; si++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, layout == 0 ? 900 : 500, 500, 0);
            figure->user_scale = si == 0 ? 1.0f : 2.0f;
            DvzGrid* grid = dvz_figure_grid(figure, layout == 0 ? 1 : 2, layout == 0 ? 2 : 1);
            AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
            DvzPanel* wide = _gt_panel(grid, 0, 0, "amplitude (mV)");
            DvzPanel* narrow =
                _gt_panel(grid, layout == 0 ? 0 : 1, layout == 0 ? 1 : 0, "power (dB)");
            AT(_gt_wide_ticks(wide));
            _gt_frame(figure);
            AT(_gt_check_y_text(wide, "amplitude (mV)") == 0);
            AT(_gt_check_y_text(narrow, "power (dB)") == 0);
            if (layout == 1)
            {
                // Column alignment: both plots share their left edge.
                AC(_gt_plot(wide).x, _gt_plot(narrow).x, 1e-3f);
            }
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * The Y offset text and the Y label share the measured column outside the tick labels.
 */
static int test_guide_text_aligned_offset_text(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 500, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _gt_panel(grid, 0, 0, "signal");
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1000000.0, 1000000.00001) == DVZ_OK);
    _gt_frame(figure);
    AT(_gt_check_y_text(panel, "+1000000") == 0);
    AT(_gt_check_y_text(panel, "signal") == 0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Titles are centred on the plot and end the gap above it: asymmetric bands, user scale 2,
 * fixed plot aspect, explicit size, aligned rows and a viewless figure title.
 */
static int test_guide_text_title_placement(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t si = 0; si < 2; si++)
    {
        // The figure grows with the user scale so every plot keeps its logical room.
        float u = si == 0 ? 1.0f : 2.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, (uint32_t)(900 * u), (uint32_t)(600 * u), 0);
        figure->user_scale = u;
        DvzGrid* grid = dvz_figure_grid(figure, 3, 2);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        // Row 0: a viewless figure-title strip spanning both columns.
        DvzPanel* strip = dvz_grid_panel_span(grid, 0, 0, 1, 2);
        ANN(strip);
        DvzPanelTitleDesc desc = dvz_panel_title_desc();
        desc.text = "Figure title";
        DvzPanelTitle* suptitle = dvz_panel_title(strip, &desc);
        ANN(suptitle);
        // Row 1: asymmetric bands (Y label only on the left panel), explicit title size.
        DvzPanel* a = _gt_panel(grid, 1, 0, "observed values");
        DvzPanel* b = _gt_panel(grid, 1, 1, NULL);
        desc.text = "Violin plot";
        DvzPanelTitle* ta = dvz_panel_title(a, &desc);
        desc.text = "Box plot\nsecond line";
        DvzPanelTitle* tb = dvz_panel_title(b, &desc);
        ANN(ta);
        ANN(tb);
        DvzTextStyle big = dvz_text_style();
        big.size_px = 30.0f;
        AT(dvz_panel_title_set_style(tb, &big) == DVZ_OK);
        // Row 2: a fixed plot aspect shrinks the plot inside its cell.
        DvzPanel* c = _gt_panel(grid, 2, 0, "y");
        AT(dvz_panel_set_plot_aspect(c, 6.0f, 0.5f, 1.0f) == DVZ_OK);
        desc.text = "Square";
        DvzPanelTitle* tc = dvz_panel_title(c, &desc);
        ANN(tc);
        // Row 2: an axis-off data panel is still a plot panel, not a title strip.
        DvzPanel* e = dvz_grid_panel(grid, 2, 1);
        ANN(e);
        DvzVisual* points = dvz_point(scene, 0);
        ANN(points);
        AT(dvz_panel_add_visual(e, points, NULL) == DVZ_OK);
        desc.text = "Axis off";
        DvzPanelTitle* te = dvz_panel_title(e, &desc);
        ANN(te);
        _gt_frame(figure);

        // The left plot is not centred in its panel, so panel- and plot-centring differ.
        DvzRect pa = _gt_plot(a), oa = _gt_outer(a);
        AT(fabsf((pa.x + 0.5f * pa.width) - (oa.x + 0.5f * oa.width)) > 8.0f);
        AT(_gt_check_title(strip, suptitle, "figure") == 0);
        // The title-only strip does not take the column bands of the plots below: its plot is
        // its whole cell, so the figure title is centred on the figure.
        AT(_scene_panel_title_only(strip));
        DvzRect sp = _gt_plot(strip), so = _gt_outer(strip);
        AC(sp.x, so.x, 0.01f);
        AC(sp.width, so.width, 0.01f);
        AC(sp.x + 0.5f * sp.width, 450.0f * u, 0.01f);
        AT(fabsf(sp.x - pa.x) > 8.0f);
        // The axis-off data panel keeps its column band and plot-centred title.
        AT(!_scene_panel_title_only(e));
        AT(!_scene_panel_title_only(a));
        AT((e->layout_flags & DVZ_PANEL_LAYOUT_ALIGNED) != 0);
        AT((strip->layout_flags & DVZ_PANEL_LAYOUT_ALIGNED) != 0);
        AC(_gt_plot(e).x, _gt_plot(b).x, 0.01f);
        AT(_gt_check_title(e, te, "axis-off") == 0);
        AT(_gt_check_title(a, ta, "violin") == 0);
        AT(_gt_check_title(b, tb, "box") == 0);
        AT(_gt_check_title(c, tc, "aspect") == 0);
        // The fixed aspect moved the plot down: the title follows it.
        AT(_gt_plot(c).y - _gt_outer(c).y > 40.0f * u);

        dvz_scene_destroy(scene);
    }

    // Without an aligned grid, the Y axis end-label overhang reserve is not left between the
    // title and the plot either.
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0);
    DvzPanelAxes2DDesc axes = dvz_panel_axes_2d_desc();
    axes.y_label = "y";
    (void)dvz_panel_set_axes_2d(panel, &axes);
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "Single";
    DvzPanelTitle* title = dvz_panel_title(panel, &desc);
    ANN(title);
    _gt_frame(figure);
    AT(_gt_check_title(panel, title, "single") == 0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Plain and mixed-math titles share a font line box; multi-line advance and ordinary text
 * retain their contracts through resize, device scale and user scale.
 */
static int test_guide_text_title_font_line_box(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const char* strings[4] = {"Plain gyp", "Power $x$", "Plain gyp\nSecond", "$\\frac{1}{x}$"};
    for (uint32_t k = 0; k < 8; k++)
    {
        float user = (k & 1u) ? 2.0f : 1.0f;
        float device = (k & 2u) ? 2.0f : 1.0f;
        float size = (k & 4u) ? 36.0f : 18.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 1800, 900, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 4);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanelTitle* titles[4] = {0};
        DvzPanel* panels[4] = {0};
        DvzTextStyle style = dvz_text_style();
        style.size_px = size;
        style.renderer = DVZ_TEXT_RENDERER_MSDF_ATLAS;
        for (uint32_t j = 0; j < 4; j++)
        {
            panels[j] = _gt_panel(grid, 0, j, NULL);
            DvzPanelTitleDesc desc = dvz_panel_title_desc();
            desc.text = strings[j];
            titles[j] = dvz_panel_title(panels[j], &desc);
            ANN(titles[j]);
            style.markup = (j == 1 || j == 3) ? DVZ_TEXT_MARKUP_MATHTEXT : DVZ_TEXT_MARKUP_PLAIN;
            AT(dvz_panel_title_set_style(titles[j], &style) == DVZ_OK);
        }
        // Ordinary text keeps its historical one-em box.
        DvzLabelDesc label = dvz_label_desc();
        label.text = "Plain gyp";
        DvzAnnotation* ordinary = dvz_annotation_label(panels[0], &label);
        ANN(ordinary);
        style.markup = DVZ_TEXT_MARKUP_PLAIN;
        AT(dvz_annotation_set_style(ordinary, &style) == DVZ_OK);
        for (uint32_t pass = 0; pass < 2; pass++)
        {
            if (pass == 1)
                AT(dvz_figure_resize(figure, 1600, 800) == DVZ_OK);
            DvzCapabilitySnapshot caps = dvz_capability_snapshot();
            caps.shader_format_glsl = true;
            caps.supports_color_blending = true;
            DvzDiagnosticReport report;
            dvz_diagnostic_report_init(&report);
            DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
            cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
            cfg.device_scale_x = device;
            cfg.device_scale_y = device;
            cfg.user_scale = user;
            DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            ANN(stream);
            AT(dvz_diagnostic_report_count(&report) == 0);
            float baseline[2] = {0};
            for (uint32_t j = 0; j < 4; j++)
            {
                DvzPanelTitle* title = titles[j];
                float height = title->metrics.layout_bounds[3] - title->metrics.layout_bounds[1];
                DvzRect outer = _gt_outer(panels[j]), plot = _gt_plot(panels[j]);
                float bottom = outer.y + (float)title->placement.position[1];
                AT(bottom - height >= outer.y - 0.01f);
                AC(bottom, plot.y - title->title_gap_px * user, 0.01f);
                if (j < 2)
                    baseline[j] = bottom - height + title->metrics.baseline;
            }
            AC(baseline[0], baseline[1], 0.01f);
            float plain_h = titles[0]->metrics.layout_bounds[3];
            float multiline_h = titles[2]->metrics.layout_bounds[3];
            AC(multiline_h - plain_h, DVZ_PANEL_TITLE_LINE_SPACING * size * user, 0.01f);
            AC(ordinary->metrics.layout_bounds[3], size * user, 0.01f);
            _test_scene_stream_destroy(stream);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Create a title band panel like the GSP figure title: reserve = band height - 1 px.
 *
 * @param figure the figure (400 x 300)
 * @param rgba title color
 * @param out_gap output title gap
 * @return the band panel
 */
static DvzPanel* _gt_band(DvzFigure* figure, const uint8_t rgba[4], float* out_gap)
{
    DvzPanelDesc pd = {.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 0.1f};
    DvzPanel* panel = dvz_panel(figure, &pd);
    ANN(panel);
    float gap = (30.0f - 1.2f * 14.0f - 1.0f) / 2.0f;
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "Figure title";
    desc.gap_px = 0.0f;
    DvzPanelTitle* title = dvz_panel_title(panel, &desc);
    ANN(title);
    DvzTextStyle style = dvz_text_style();
    style.size_px = 14.0f;
    dvz_memcpy(style.color, 4, rgba, 4);
    if (dvz_panel_title_set_style(title, &style) != DVZ_OK ||
        dvz_panel_title_set_layout(title, 0.0f, gap) != DVZ_OK)
        return NULL;
    *out_gap = gap;
    return panel;
}



/**
 * A title whose scaled band no longer fits (window 20 px shorter, or user scale 2) stays inside
 * its panel, in the slot its band gives it from the top; a fitting band keeps the plot rule.
 */
static int test_guide_text_title_band_collapse(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const uint8_t green[4] = {0, 255, 0, 255};
    for (uint32_t k = 0; k < 3; k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        float gap = 0.0f;
        DvzPanel* panel = _gt_band(figure, green, &gap);
        ANN(panel);
        if (k == 1)
            AT(dvz_figure_resize(figure, 400, 280) == DVZ_OK);
        if (k == 2)
            figure->user_scale = 2.0f;
        float u = k == 2 ? 2.0f : 1.0f;
        _gt_frame(figure);
        DvzPanelTitle* title = panel->titles[DVZ_PANEL_TITLE_SLOT_CENTER];
        DvzRect plot = _gt_plot(panel), outer = _gt_outer(panel);
        DvzGuideLayout guide = {0};
        AT(_gt_title_guide(panel, &guide));
        float bottom = (float)title->placement.position[1];
        log_info(
            "band %u: panel h %.2f, plot y %.2f h %.2f, title bottom %.2f, snapshot box y %.2f "
            "h %.2f",
            k, outer.height, plot.y - outer.y, plot.height, bottom, guide.box_px.y - outer.y,
            guide.box_px.height);
        // The snapshot box is clipped to the panel: a title outside it has no height.
        AT(guide.box_px.height >= 0.9f * 14.0f * u);
        AT(bottom <= outer.height + 0.01f);
        AT(bottom - 14.0f * u >= -0.01f);
        if (k == 0)
        {
            // The band fits: the title ends the gap above its 1 px plot.
            AC(plot.height, 1.0f, 0.01f);
            AC(bottom, plot.y - outer.y - gap, 0.01f);
        }
        else
        {
            // The reserve collapsed: the plot fills the panel and the title keeps its slot.
            AC(plot.y, outer.y, 0.01f);
            AC(bottom, fminf((1.2f * 14.0f + gap) * u, outer.height), 0.01f);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Return the largest glyph extent of one glyph visual's local bounds, in physical pixels.
 *
 * @param visual glyph visual
 * @return largest bound height
 */
static float _gt_glyph_height(DvzVisual* visual)
{
    DvzVisualDataView view = {0};
    if (visual == NULL || dvz_visual_data(visual, "bounds", &view) != 0 || view.data == NULL)
        return 0.0f;
    const float* b = (const float*)view.data;
    float lo = +INFINITY, hi = -INFINITY;
    for (uint64_t i = 0; i < view.item_count; i++)
    {
        lo = fminf(lo, b[4 * i + 1]);
        hi = fmaxf(hi, b[4 * i + 3]);
    }
    return hi > lo ? hi - lo : 0.0f;
}



/**
 * Title glyphs scale once by device x user scale, like axis text; title metrics stay figure
 * logical pixels.
 */
static int test_guide_text_title_glyph_scale(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const float device[3] = {1.0f, 2.0f, 1.0f};
    const float user[3] = {1.0f, 1.0f, 2.0f};
    float title_h[3] = {0}, label_h[3] = {0}, metric_h[3] = {0};
    for (uint32_t k = 0; k < 3; k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
        DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
        AT(dvz_axis_set_label(axis, "Title") == DVZ_OK);
        DvzPanelTitleDesc desc = dvz_panel_title_desc();
        desc.text = "Title";
        DvzPanelTitle* title = dvz_panel_title(panel, &desc);
        ANN(title);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = true;
        caps.supports_color_blending = true;
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
        cfg.device_scale_x = device[k];
        cfg.device_scale_y = device[k];
        cfg.user_scale = user[k];
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        ANN(stream);
        title_h[k] = _gt_glyph_height(title->visual);
        label_h[k] = _gt_glyph_height(_visual_family_state(axis->text_visual)->text.glyph_visual);
        metric_h[k] = title->metrics.layout_bounds[3] - title->metrics.layout_bounds[1];
        log_info(
            "title glyphs (device %.0f, user %.0f): title %.2f, axis label %.2f, metric %.2f",
            device[k], user[k], title_h[k], label_h[k], metric_h[k]);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    AT(title_h[0] > 5.0f && label_h[0] > 5.0f);
    for (uint32_t k = 1; k < 3; k++)
    {
        // Glyphs double once, exactly like axis text.
        AC(title_h[k] / title_h[0], 2.0f, 0.05f);
        AC(label_h[k] / label_h[0], 2.0f, 0.05f);
    }
    // Metrics are figure logical pixels: unchanged by the device scale, doubled by user scale.
    AC(metric_h[1], metric_h[0], 0.05f * metric_h[0]);
    AC(metric_h[2], 2.0f * metric_h[0], 0.05f * metric_h[0]);
    return 0;
}


/**
 * Outside aligned grids, a Y label (primary left and twin right) keeps label_gap from a tick-label
 * column wider than the estimate and stays inside the panel; short columns keep the estimate.
 * Wide, 5-digit and short labels, two figure widths, user scale 1 and 2.
 */
static int test_guide_text_nonaligned_ylabel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double* values[3] = {GT_WIDE_VALUES, GT_MID_VALUES, GT_WIDE_VALUES};
    const char* const* labels[3] = {GT_WIDE_LABELS, GT_MID_LABELS, GT_SHORT_LABELS};
    const uint32_t counts[3] = {3, 5, 3};
    const uint32_t widths[2] = {640, 900};
    for (uint32_t set = 0; set < 3; set++)
        for (uint32_t wi = 0; wi < 2; wi++)
            for (uint32_t si = 0; si < 2; si++)
            {
                DvzScene* scene = dvz_scene();
                DvzFigure* figure = dvz_figure(scene, widths[wi], 480, 0);
                figure->user_scale = si == 0 ? 1.0f : 2.0f;
                DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
                AT(dvz_grid_get_align(grid) == DVZ_GRID_ALIGN_NONE);
                DvzPanel* panel = _gt_panel(grid, 0, 0, "exp");
                DvzAxisTicks ticks = {
                    .struct_size = sizeof(DvzAxisTicks),
                    .count = counts[set],
                    .values = values[set],
                    .labels = labels[set]};
                AT(dvz_axis_set_ticks(dvz_panel_axis(panel, DVZ_DIM_Y), &ticks) == DVZ_OK);
                DvzAxisDesc desc = dvz_axis_desc();
                desc.dim = DVZ_DIM_Y;
                desc.role = DVZ_AXIS_ROLE_TWIN;
                desc.side = DVZ_AXIS_SIDE_RIGHT;
                DvzAxis* twin = dvz_panel_add_axis(panel, &desc);
                AT(twin != NULL && dvz_axis_set_label(twin, "sin") == DVZ_OK);
                AT(dvz_panel_set_domain_at(panel, DVZ_DIM_Y, 1, -1.0, 1.0) == DVZ_OK);
                _gt_frame(figure);

                DvzRect outer = _gt_outer(panel);
                float user = figure->user_scale;
                DvzAxis* axes[2] = {dvz_panel_axis(panel, DVZ_DIM_Y), twin};
                float clear[2] = {0};
                for (uint32_t a = 0; a < 2; a++)
                {
                    float box[4] = {0}, column = 0.0f;
                    AT(!axes[a]->measure_valid);
                    AT(_gt_y_clearance(axes[a], &clear[a], box, &column) == 0);
                    float gap = axes[a]->style.label_gap_px * user;
                    log_info(
                        "non-aligned y label set %u width %u user %.0f axis %u: clearance %.2f "
                        "(gap %.2f), label x [%.2f, %.2f], panel x [%.2f, %.2f]",
                        set, widths[wi], user, a, clear[a], gap, box[0], box[2], outer.x,
                        outer.x + outer.width);
                    AT(clear[a] >= gap - GT_EPS);
                    AT(box[0] >= outer.x - GT_EPS);
                    AT(box[2] <= outer.x + outer.width + GT_EPS);
                    AT(column >= outer.x - GT_EPS && column <= outer.x + outer.width + GT_EPS);
                }
                float gap = axes[0]->style.label_gap_px * user;
                if (set == 2)
                {
                    // Control: a short column keeps the estimated, wider placement.
                    AT(clear[0] > gap + 1.0f);
                }
                else
                {
                    AC(clear[0], gap, GT_EPS);
                }
                dvz_scene_destroy(scene);
            }
    return 0;
}



/**
 * Colour-bar end tick labels centred on the ramp ends stay inside the panel, aligned or not,
 * with or without axes. Control: interior ticks add no overhang.
 */
static int test_guide_text_colorbar_end_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t align = 0; align < 2; align++)
        for (uint32_t axes = 0; axes < 2; axes++)
            for (uint32_t interior = 0; interior < 2; interior++)
            {
                DvzScene* scene = dvz_scene();
                DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
                DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
                if (align)
                    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
                DvzColorbar* colorbar = NULL;
                DvzPanel* panel = _gt_colorbar_panel(grid, axes != 0, interior != 0, &colorbar);
                _gt_frame_colorbar(figure);

                DvzRect plot = _gt_plot(panel);
                DvzRect outer = _gt_outer(panel);
                DvzPanelReserve overhang = {0};
                _scene_panel_colorbar_overhang(panel, &overhang);
                float top = +INFINITY, bottom = -INFINITY;
                uint32_t labels = 0;
                for (uint32_t i = 0; i < colorbar->text_count; i++)
                {
                    float b[4] = {0};
                    if (!_gt_colorbar_box(colorbar, i, b))
                        continue;
                    labels++;
                    top = fminf(top, b[1]);
                    bottom = fmaxf(bottom, b[3]);
                }
                log_info(
                    "colorbar end labels align %u axes %u interior %u: label y [%.2f, %.2f], "
                    "plot y [%.2f, %.2f], panel y [%.2f, %.2f], overhang top %.2f bottom %.2f",
                    align, axes, interior, top, bottom, plot.y, plot.y + plot.height, outer.y,
                    outer.y + outer.height, overhang.top_px, overhang.bottom_px);
                AT(labels >= 2);
                // Independent oracle: every tick-label box is inside the panel.
                AT(top >= outer.y - GT_EPS);
                AT(bottom <= outer.y + outer.height + GT_EPS);
                if (interior)
                {
                    AT(overhang.top_px == 0.0f);
                    AT(overhang.bottom_px == 0.0f);
                }
                else
                {
                    // End labels pass the plot ends by half their height.
                    AT(top < plot.y - 2.0f);
                    AC(overhang.top_px, plot.y - top, GT_EPS);
                    AT(overhang.bottom_px > 2.0f);
                }
                if (align)
                {
                    DvzPanelReserve band = {0}, natural = {0};
                    AT(dvz_panel_natural_reserve(panel, &band, &natural));
                    AT(natural.top_px >= overhang.top_px - GT_EPS);
                    AT(natural.bottom_px >= overhang.bottom_px - GT_EPS);
                }
                dvz_scene_destroy(scene);
            }
    return 0;
}




/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

/**
 * Render one figure offscreen at one device and user scale and capture the framebuffer.
 *
 * @param suite test context
 * @param scene the scene
 * @param figure the figure
 * @param width logical width
 * @param height logical height
 * @param device device scale
 * @param user user scale
 * @param name PNG name for inspection
 * @param rgba output pixels, framebuffer sized
 * @return 1 on success, 0 when skipped, -1 on failure
 */
static int _gt_render(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, uint32_t width, uint32_t height,
    float device, float user, const char* name, uint8_t* rgba)
{
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, width, height);
    uint32_t fw = (uint32_t)lroundf((float)width * device);
    uint32_t fh = (uint32_t)lroundf((float)height * device);
    int rc = -1;
    if (view != NULL && (device == 1.0f || dvz_view_resize_scaled(view, width, height, device) == 0) &&
        (user == 1.0f || dvz_view_set_user_scale(view, user) == DVZ_OK) &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(dvz_view_canvas(view), fw, fh, rgba, (DvzSize)fw * fh * 4) == 0)
    {
        rc = 1;
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
            log_info("guide text capture: %s", path);
    }
    dvz_app_destroy(app);
    return rc;
}



/**
 * Return whether one pixel is mostly one primary color.
 *
 * @param p the pixel
 * @param channel 0 red, 1 green, 2 blue
 * @return whether the channel dominates
 */
static bool _gt_primary(const uint8_t* p, uint32_t channel)
{
    for (uint32_t c = 0; c < 3; c++)
        if (c == channel ? p[c] < 140 : p[c] > 110)
            return false;
    return true;
}



/**
 * Return the ink box of one primary color in a pixel region.
 *
 * @param rgba pixels
 * @param width image width
 * @param x0 region left
 * @param y0 region top
 * @param x1 region right (exclusive)
 * @param y1 region bottom (exclusive)
 * @param channel 0 red, 1 green, 2 blue
 * @param out_box output ink box x0, y0, x1, y1 (exclusive ends)
 * @return whether any ink was found
 */
static bool _gt_ink(
    const uint8_t* rgba, uint32_t width, int x0, int y0, int x1, int y1, uint32_t channel,
    int out_box[4])
{
    out_box[0] = out_box[1] = INT32_MAX;
    out_box[2] = out_box[3] = INT32_MIN;
    for (int y = y0 > 0 ? y0 : 0; y < y1; y++)
        for (int x = x0 > 0 ? x0 : 0; x < x1 && x < (int)width; x++)
            if (_gt_primary(&rgba[4 * ((size_t)y * width + (size_t)x)], channel))
            {
                out_box[0] = x < out_box[0] ? x : out_box[0];
                out_box[1] = y < out_box[1] ? y : out_box[1];
                out_box[2] = x + 1 > out_box[2] ? x + 1 : out_box[2];
                out_box[3] = y + 1 > out_box[3] ? y + 1 : out_box[3];
            }
    return out_box[0] != INT32_MAX;
}



#define GT_YL_W 900
#define GT_YL_H 360

/**
 * Rendered aligned Y labels (blue) stay clear of their tick labels (red), inside the panel.
 */
static int test_guide_text_gpu_aligned_ylabel(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_YL_W * GT_YL_H * 4];
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GT_YL_W, GT_YL_H, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[2] = {_gt_panel(grid, 0, 0, "Coherence"), _gt_panel(grid, 0, 1, "s1 and s2")};
    AT(_gt_wide_ticks(panels[0]));
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzAxis* axis = dvz_panel_axis(panels[i], DVZ_DIM_Y);
        DvzAxisStyle style = axis->style;
        const uint8_t red[4] = {255, 0, 0, 255};
        const uint8_t blue[4] = {0, 0, 255, 255};
        dvz_memcpy(style.major_tick_color, 4, red, 4);
        dvz_memcpy(style.spine_color, 4, blue, 4);
        style.show_grid = false;
        style.label_size_px = 18.0f;
        AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    }
    int rc = _gt_render(
        suite, scene, figure, GT_YL_W, GT_YL_H, 1.0f, 1.0f, "guide_text_aligned_ylabel.png",
        rgba);
    DvzRect plot[2] = {_gt_plot(panels[0]), _gt_plot(panels[1])};
    DvzRect outer[2] = {_gt_outer(panels[0]), _gt_outer(panels[1])};
    float gap = dvz_panel_axis(panels[0], DVZ_DIM_Y)->style.label_gap_px;
    float out = dvz_panel_axis(panels[0], DVZ_DIM_Y)->style.major_tick_length;
    dvz_scene_destroy(scene);
    if (rc == 0)
        return 0;
    AT(rc == 1);
    for (uint32_t i = 0; i < 2; i++)
    {
        // Left of the outward ticks and spine: only tick labels (red) and the label (blue).
        int x0 = (int)floorf(outer[i].x), x1 = (int)floorf(plot[i].x - out) - 2;
        int y0 = (int)ceilf(plot[i].y), y1 = (int)floorf(plot[i].y + plot[i].height);
        int label[4] = {0}, ticks[4] = {0};
        AT(_gt_ink(rgba, GT_YL_W, x0, y0, x1, y1, 2, label));
        AT(_gt_ink(rgba, GT_YL_W, x0, y0, x1, y1, 0, ticks));
        log_info(
            "panel %u: label ink x [%d, %d), tick-label ink x [%d, %d), panel x %.1f, plot x %.1f",
            i, label[0], label[2], ticks[0], ticks[2], outer[i].x, plot[i].x);
        // The label's near edge is about label_gap left of the tick labels (antialiasing and
        // side bearings take a few pixels), and the label is inside the panel.
        AT((float)(ticks[0] - label[2]) >= gap - 4.0f);
        AT((float)(ticks[0] - label[2]) <= gap + 6.0f);
        AT((float)label[0] >= outer[i].x);
    }
    return 0;
}



#define GT_TI_W 480
#define GT_TI_H 320

/**
 * The common plain-text prefix of plain and mixed-math titles has the same rendered vertical
 * position, at DPR 1/2 and user scale 2, using the ordinary native offscreen path.
 */
static int test_guide_text_gpu_title_font_line_box(TstContext* suite, const TstCase* item)
{
    (void)item;
    const float devices[3] = {1, 2, 1};
    const float users[3] = {1, 1, 2};
    const char* names[3] = {"guide_text_title_font_box_dpr1.png",
                            "guide_text_title_font_box_dpr2.png",
                            "guide_text_title_font_box_user2.png"};
    for (uint32_t k = 0; k < 3; k++)
    {
        float d = devices[k], u = users[k];
        uint32_t width = (uint32_t)(900 * d), height = (uint32_t)(400 * d);
        uint8_t* rgba = (uint8_t*)dvz_calloc((size_t)width * height, 4);
        ANN(rgba);
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 900, 400, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[2] = {0};
        for (uint32_t j = 0; j < 2; j++)
        {
            panels[j] = _gt_panel(grid, 0, j, NULL);
            DvzPanelTitleDesc desc = dvz_panel_title_desc();
            desc.text = j == 0 ? "Plain gyp" : "Plain gyp $x$";
            desc.title_flags = DVZ_PANEL_TITLE_ALIGN_LEFT;
            DvzPanelTitle* title = dvz_panel_title(panels[j], &desc);
            ANN(title);
            DvzTextStyle style = dvz_text_style();
            style.size_px = 18;
            style.renderer = DVZ_TEXT_RENDERER_MSDF_ATLAS;
            style.markup = j == 0 ? DVZ_TEXT_MARKUP_PLAIN : DVZ_TEXT_MARKUP_MATHTEXT;
            const uint8_t color[4] = {j == 0 ? 255 : 0, 0, j == 1 ? 255 : 0, 255};
            dvz_memcpy(style.color, 4, color, 4);
            AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
        }
        int rc = _gt_render(suite, scene, figure, 900, 400, d, u, names[k], rgba);
        int boxes[2][4] = {{0}};
        bool found[2] = {false};
        for (uint32_t j = 0; rc == 1 && j < 2; j++)
        {
            DvzRect plot = _gt_plot(panels[j]);
            // Inspect the same initial letters only, before the extra math glyph.
            found[j] = _gt_ink(rgba, width, (int)ceilf(plot.x * d), 0,
                               (int)floorf((plot.x + 3 * 18 * u) * d),
                               (int)floorf(plot.y * d), j == 0 ? 0 : 2, boxes[j]);
        }
        dvz_free(rgba);
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        AT(found[0] && found[1]);
        AC(boxes[0][1], boxes[1][1], 1);
        AC(boxes[0][3], boxes[1][3], 1);
    }
    return 0;
}



/**
 * Rendered titles (red) scale once with device and user scale, stay centred on the plot and end
 * just above it.
 */
static int test_guide_text_gpu_title(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_TI_W * GT_TI_H * 4 * 4];
    const float device[3] = {1.0f, 2.0f, 1.0f};
    const float user[3] = {1.0f, 1.0f, 2.0f};
    const char* names[3] = {
        "guide_text_title_dpr1.png", "guide_text_title_dpr2.png", "guide_text_title_user2.png"};
    float title_h[3] = {0}, label_h[3] = {0};
    for (uint32_t k = 0; k < 3; k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, GT_TI_W, GT_TI_H, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
        (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0);
        DvzPanelAxes2DDesc axes = dvz_panel_axes_2d_desc();
        axes.x_label = "x label";
        axes.y_label = "observed values";
        (void)dvz_panel_set_axes_2d(panel, &axes);
        for (uint32_t d = 0; d < 2; d++)
        {
            DvzAxis* axis = dvz_panel_axis(panel, d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
            DvzAxisStyle style = axis->style;
            const uint8_t blue[4] = {0, 0, 255, 255};
            dvz_memcpy(style.spine_color, 4, blue, 4);
            style.show_grid = false;
            AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
        }
        DvzPanelTitleDesc desc = dvz_panel_title_desc();
        desc.text = "Violin plot";
        DvzPanelTitle* title = dvz_panel_title(panel, &desc);
        ANN(title);
        DvzTextStyle style = dvz_text_style();
        style.size_px = 18.0f;
        const uint8_t red[4] = {255, 0, 0, 255};
        dvz_memcpy(style.color, 4, red, 4);
        AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
        int rc = _gt_render(
            suite, scene, figure, GT_TI_W, GT_TI_H, device[k], user[k], names[k], rgba);
        DvzRect plot = _gt_plot(panel);
        DvzRect outer = _gt_outer(panel);
        float gap = title->title_gap_px;
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);

        float d = device[k], u = user[k];
        uint32_t fw = (uint32_t)lroundf(GT_TI_W * d), fh = (uint32_t)lroundf(GT_TI_H * d);
        int t[4] = {0}, xl[4] = {0};
        AT(_gt_ink(rgba, fw, 0, 0, (int)fw, (int)(plot.y * d), 0, t));
        // The x label (blue) below the plot, centred on it.
        AT(_gt_ink(
            rgba, fw, (int)(plot.x * d), (int)((plot.y + plot.height) * d) + 4, (int)fw, (int)fh,
            2, xl));
        title_h[k] = (float)(t[3] - t[1]);
        label_h[k] = (float)(xl[3] - xl[1]);
        float plot_cx = (plot.x + 0.5f * plot.width) * d;
        float panel_cx = (outer.x + 0.5f * outer.width) * d;
        float ink_cx = 0.5f * (float)(t[0] + t[2]);
        float clearance = plot.y * d - (float)t[3];
        log_info(
            "title (device %.0f, user %.0f): ink x [%d, %d) y [%d, %d), centre %.1f, plot centre "
            "%.1f, panel centre %.1f, clearance %.1f, x-label ink h %.0f",
            d, u, t[0], t[2], t[1], t[3], ink_cx, plot_cx, panel_cx, clearance, label_h[k]);
        AT(fabsf(plot_cx - panel_cx) > 8.0f * d);
        AT(fabsf(ink_cx - plot_cx) <= 2.0f * d * u);
        // Just above the plot: the gap plus at most the descent of the line box.
        AT(clearance >= gap * d * u - 1.0f);
        AT(clearance <= (gap + 0.4f * style.size_px) * d * u + 1.0f);
    }
    for (uint32_t k = 1; k < 3; k++)
    {
        AC(title_h[k] / title_h[0], 2.0f, 0.2f);
        AC(label_h[k] / label_h[0], 2.0f, 0.2f);
    }
    return 0;
}



/*************************************************************************************************/
/*  GPU figure titles                                                                             */
/*************************************************************************************************/

#define GT_FT_W 900
#define GT_FT_H 300

/**
 * Rendered figure titles: a title-only strip over an aligned row with asymmetric Y bands is
 * centred on the figure while the subplot titles are centred on their plots (DPR 1 and 2), and a
 * GSP-style title band whose reserve collapses (shorter window, user scale 2) still draws its
 * title inside the band.
 */
static int test_guide_text_gpu_figure_title(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_FT_W * GT_FT_H * 4 * 4];
    const uint8_t red[4] = {255, 0, 0, 255};
    const uint8_t green[4] = {0, 255, 0, 255};
    for (uint32_t k = 0; k < 2; k++)
    {
        float d = k == 0 ? 1.0f : 2.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, GT_FT_W, GT_FT_H, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* strip = dvz_grid_panel_span(grid, 0, 0, 1, 2);
        ANN(strip);
        DvzPanel* panels[2] = {
            _gt_panel(grid, 1, 0, "observed values"), _gt_panel(grid, 1, 1, NULL)};
        AT(_gt_wide_ticks(panels[0]));
        DvzPanel* owners[3] = {strip, panels[0], panels[1]};
        const char* texts[3] = {"Figure title", "Violin plot", "Box plot"};
        for (uint32_t i = 0; i < 3; i++)
        {
            DvzPanelTitleDesc desc = dvz_panel_title_desc();
            desc.text = texts[i];
            DvzPanelTitle* title = dvz_panel_title(owners[i], &desc);
            ANN(title);
            DvzTextStyle style = dvz_text_style();
            style.size_px = 18.0f;
            dvz_memcpy(style.color, 4, i == 0 ? green : red, 4);
            AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
        }
        int rc = _gt_render(
            suite, scene, figure, GT_FT_W, GT_FT_H, d, 1.0f,
            k == 0 ? "guide_text_figure_title_dpr1.png" : "guide_text_figure_title_dpr2.png",
            rgba);
        DvzRect plot[2] = {_gt_plot(panels[0]), _gt_plot(panels[1])};
        DvzRect strip_plot = _gt_plot(strip);
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        uint32_t fw = (uint32_t)lroundf(GT_FT_W * d);
        int g[4] = {0};
        AT(_gt_ink(rgba, fw, 0, 0, (int)fw, (int)((strip_plot.y + strip_plot.height) * d), 1, g));
        float gcx = 0.5f * (float)(g[0] + g[2]);
        log_info(
            "figure title (device %.0f): ink x [%d, %d) y [%d, %d), centre %.1f, figure centre "
            "%.1f",
            d, g[0], g[2], g[1], g[3], gcx, 0.5f * GT_FT_W * d);
        AT(fabsf(gcx - 0.5f * GT_FT_W * d) <= 1.5f * d);
        for (uint32_t i = 0; i < 2; i++)
        {
            int t[4] = {0};
            int x0 = i == 0 ? 0 : (int)(0.5f * fw);
            int x1 = i == 0 ? (int)(0.5f * fw) : (int)fw;
            AT(_gt_ink(
                rgba, fw, x0, (int)((strip_plot.y + strip_plot.height) * d), x1,
                (int)(plot[i].y * d), 0, t));
            float cx = 0.5f * (float)(t[0] + t[2]);
            float pcx = (plot[i].x + 0.5f * plot[i].width) * d;
            log_info(
                "subplot title %u (device %.0f): ink centre %.1f, plot centre %.1f", i, d, cx,
                pcx);
            AT(fabsf(cx - pcx) <= 2.0f * d);
        }
    }

    // GSP-style band whose reserve collapses: the title still draws inside the band.
    const char* names[3] = {
        "guide_text_band_fits.png", "guide_text_band_shorter.png", "guide_text_band_user2.png"};
    const uint32_t heights[3] = {300, 280, 300};
    for (uint32_t k = 0; k < 3; k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        float gap = 0.0f;
        DvzPanel* panel = _gt_band(figure, green, &gap);
        ANN(panel);
        int rc = _gt_render(
            suite, scene, figure, 400, heights[k], 1.0f, k == 2 ? 2.0f : 1.0f, names[k], rgba);
        DvzRect outer = _gt_outer(panel);
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        int g[4] = {0};
        bool found = _gt_ink(rgba, 400, 0, 0, 400, (int)heights[k], 1, g);
        log_info(
            "band %u: ink %s x [%d, %d) y [%d, %d), band height %.1f", k, found ? "yes" : "no",
            g[0], g[2], g[1], g[3], outer.height);
        AT(found);
        AT((float)g[1] >= outer.y - 0.5f && (float)g[3] <= outer.y + outer.height + 0.5f);
        AT(fabsf(0.5f * (float)(g[0] + g[2]) - 200.0f) <= 1.5f);
    }
    return 0;
}



#define GT_TL_W 720
#define GT_TL_H 420

static const double GT_TL_Y_VALUES[5] = {0.0, 1.0, 2.0, 3.0, 4.0};
static const char* const GT_TL_Y_LABELS[5] = {"0", "0.25", "12", "1400", "3.5"};
static const double GT_TL_X_VALUES[4] = {0.5, 1.5, 2.5, 3.5};
static const char* const GT_TL_X_LABELS[4] = {"India", "Philippines", "Egypt", "Vietnam"};
#define GT_TL_TICK 5.0f



/**
 * Return the coverage of one red-on-white pixel, 0 for anything that is not red ink.
 *
 * @param p the pixel
 * @return ink coverage in [0, 1]
 */
static float _gt_red_coverage(const uint8_t* p)
{
    if (p[0] < 160 || (int)p[2] > (int)p[0] - 40)
        return 0.0f;
    return 1.0f - (float)p[1] / 255.0f;
}



/**
 * Return the coverage of one blue-on-white pixel, 0 for anything that is not blue ink.
 *
 * @param p the pixel
 * @return ink coverage in [0, 1]
 */
static float _gt_blue_coverage(const uint8_t* p)
{
    if (p[2] < 160 || (int)p[0] > (int)p[2] - 40)
        return 0.0f;
    return 1.0f - (float)p[0] / 255.0f;
}



/**
 * Return the drawn X spine centre below one plot from captured pixels.
 *
 * Measured between the first two ticks, away from tick marks and labels.
 *
 * @param rgba the capture
 * @param fw framebuffer width
 * @param fh framebuffer height
 * @param dev device scale
 * @param plot plot rectangle in logical pixels
 * @return spine centre in logical pixels, or the plot bottom without spine ink
 */
static float
_gt_x_spine_center(const uint8_t* rgba, uint32_t fw, uint32_t fh, float dev, DvzRect plot)
{
    float bottom = plot.y + plot.height;
    int x0 = (int)floorf((plot.x + 0.08f * plot.width) * dev);
    int x1 = (int)ceilf((plot.x + 0.17f * plot.width) * dev);
    int y0 = (int)floorf((bottom - 3.0f) * dev);
    int y1 = (int)ceilf((bottom + 5.0f) * dev);
    double sw = 0.0, sy = 0.0;
    for (int y = y0 > 0 ? y0 : 0; y < y1 && y < (int)fh; y++)
        for (int x = x0 > 0 ? x0 : 0; x < x1 && x < (int)fw; x++)
        {
            float c = _gt_blue_coverage(&rgba[4 * ((size_t)y * fw + (size_t)x)]);
            sw += c;
            sy += c * ((double)y + 0.5);
        }
    return sw > 0.0 ? (float)(sy / sw) / dev : bottom;
}



/**
 * Build one panel with red tick labels on a white background for tick-label alignment checks.
 *
 * @param figure the figure
 * @param size tick-label size in logical pixels
 * @param angle_deg X tick-label angle in degrees
 * @param anchor X tick-label anchor
 * @return the panel
 */
static DvzPanel* _gt_tick_label_panel(
    DvzFigure* figure, float size, float angle_deg, DvzAxisTickLabelAnchor anchor)
{
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    (void)dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 4.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, -0.5, 4.5);
    const uint8_t red[4] = {255, 0, 0, 255};
    const uint8_t blue[4] = {0, 0, 255, 255};
    for (uint32_t dim = 0; dim < 2; dim++)
    {
        DvzAxis* axis = dvz_panel_axis(panel, (DvzDim)dim);
        DvzAxisStyle style = axis->style;
        style.tick_size_px = size;
        style.major_tick_length = GT_TL_TICK;
        style.tick_gap_px = GT_TL_TICK;
        style.show_grid = false;
        style.show_minor_ticks = false;
        dvz_memcpy(style.major_tick_color, 4, red, 4);
        dvz_memcpy(style.spine_color, 4, blue, 4);
        if (dim == DVZ_DIM_X && angle_deg != 0.0f)
        {
            style.tick_label_angle = angle_deg * (float)M_PI / 180.0f;
            style.tick_label_anchor = anchor;
        }
        (void)dvz_axis_set_style(axis, &style);
        DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks)};
        ticks.count = dim == DVZ_DIM_X ? 4 : 5;
        ticks.values = dim == DVZ_DIM_X ? GT_TL_X_VALUES : GT_TL_Y_VALUES;
        ticks.labels = dim == DVZ_DIM_X ? GT_TL_X_LABELS : GT_TL_Y_LABELS;
        (void)dvz_axis_set_ticks(axis, &ticks);
    }
    return panel;
}



/**
 * Rendered tick labels sit on their ticks like Matplotlib's default text layout.
 *
 * Every number is measured per tick on the captured pixels (red label ink), in em of the
 * rendered size. The bands come from Matplotlib 3.11 with its default font (DejaVu Sans)
 * measured the same way: Y digits centred on the tick (ink centroid 0.00 to 0.06 em below it);
 * rotated X labels with their ink centred on the line through the tick-label point along the
 * text direction (mean offset -0.06 to 0.01 em), 45 degree labels ending 0.54 to 0.71 em before
 * the tick along the text; unrotated X labels with mean ink depth 0.46 to 0.49 em below the
 * tick-label line.
 */
static int test_guide_text_gpu_tick_label_alignment(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_TL_W * GT_TL_H * 4 * 4];
    struct
    {
        float size;
        float angle;
        DvzAxisTickLabelAnchor anchor;
        float device;
        float user;
    } cases[] = {
        {14.0f, 45.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT, 1.0f, 1.0f},
        {14.0f, 45.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT, 2.0f, 1.0f},
        {14.0f, 45.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT, 1.0f, 2.0f},
        {11.0f, -45.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT, 1.0f, 1.0f},
        {20.0f, 90.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER, 1.0f, 1.0f},
        {14.0f, 0.0f, DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER, 1.0f, 1.0f},
    };
    for (uint32_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, GT_TL_W, GT_TL_H, 0);
        DvzPanel* panel =
            _gt_tick_label_panel(figure, cases[k].size, cases[k].angle, cases[k].anchor);
        char name[64] = {0};
        (void)snprintf(name, sizeof(name), "guide_text_tick_labels_%u.png", k);
        float dev = cases[k].device;
        float user = cases[k].user;
        int rc = _gt_render(suite, scene, figure, GT_TL_W, GT_TL_H, dev, user, name, rgba);
        DvzRect plot = _gt_plot(panel);
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        uint32_t fw = (uint32_t)lroundf((float)GT_TL_W * dev);
        uint32_t fh = (uint32_t)lroundf((float)GT_TL_H * dev);
        float em = cases[k].size * user;
        float tick = GT_TL_TICK * user;

        // Y labels: coverage-weighted ink centroid against each tick, within half a tick step.
        float band = fminf(1.2f * em, 0.48f * plot.height / 5.0f);
        for (uint32_t i = 0; i < 5; i++)
        {
            float ty = plot.y + (1.0f - ((float)GT_TL_Y_VALUES[i] + 0.5f) / 5.0f) * plot.height;
            int y0 = (int)floorf((ty - band) * dev), y1 = (int)ceilf((ty + band) * dev);
            int x1 = (int)floorf((plot.x - tick - 1.0f) * dev);
            double sw = 0.0, sy = 0.0;
            for (int y = y0 > 0 ? y0 : 0; y < y1 && y < (int)fh; y++)
                for (int x = 0; x < x1; x++)
                {
                    float c = _gt_red_coverage(&rgba[4 * ((size_t)y * fw + (size_t)x)]);
                    sw += c;
                    sy += c * ((double)y + 0.5);
                }
            AT(sw > 1.0);
            float offset = ((float)(sy / sw) / dev - ty) / em;
            log_info(
                "case %u Y '%s': ink centroid %+.3f em from tick", k, GT_TL_Y_LABELS[i], offset);
            AT(fabsf(offset) <= 0.11f);
        }

        // X labels: ink in the label frame, relative to the tick-label point. Outward ticks
        // start on the drawn spine centre and the tick gap follows them.
        float a = cases[k].angle * (float)M_PI / 180.0f;
        float dx = cosf(a), dy = -sinf(a), nx = sinf(a), ny = cosf(a);
        float spine_y = _gt_x_spine_center(rgba, fw, fh, dev, plot);
        AT(spine_y >= plot.y + plot.height + 0.5f * user - 0.25f);
        AT(spine_y <= plot.y + plot.height + 0.5f * user + 1.0f);
        float line_y = spine_y + 2.0f * tick;
        float spacing = plot.width / 4.0f;
        float side = cases[k].anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT  ? -0.3f :
                     cases[k].anchor == DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT ? 0.3f :
                                                                          0.0f;
        for (uint32_t i = 0; i < 4; i++)
        {
            float tx = plot.x + (float)GT_TL_X_VALUES[i] / 4.0f * plot.width;
            int x0 = (int)floorf((tx + (side - 0.5f) * spacing) * dev);
            int x1 = (int)ceilf((tx + (side + 0.5f) * spacing) * dev);
            int y0 = (int)floorf(line_y * dev);
            double sw = 0.0, sp = 0.0;
            float cmax = 0.0f;
            for (int y = y0; y < (int)fh; y++)
                for (int x = x0 > 0 ? x0 : 0; x < x1 && x < (int)fw; x++)
                {
                    float c = _gt_red_coverage(&rgba[4 * ((size_t)y * fw + (size_t)x)]);
                    float px = ((float)x + 0.5f) / dev - tx, py = ((float)y + 0.5f) / dev - line_y;
                    sw += c;
                    sp += c * (px * nx + py * ny);
                    cmax = fmaxf(cmax, c);
                }
            AT(sw > 1.0);
            float along = -INFINITY;
            for (int y = y0; y < (int)fh; y++)
                for (int x = x0 > 0 ? x0 : 0; x < x1 && x < (int)fw; x++)
                {
                    float c = _gt_red_coverage(&rgba[4 * ((size_t)y * fw + (size_t)x)]);
                    float px = ((float)x + 0.5f) / dev - tx, py = ((float)y + 0.5f) / dev - line_y;
                    if (c >= 0.4f * cmax)
                        along = fmaxf(along, px * dx + py * dy);
                }
            float perp = (float)(sp / sw) / em;
            along /= em;
            log_info(
                "case %u X '%s': mean ink offset %+.3f em, ink end %+.3f em along the text", k,
                GT_TL_X_LABELS[i], perp, along);
            if (cases[k].angle == 0.0f)
            {
                AT(perp >= 0.30f && perp <= 0.60f);
                continue;
            }
            AT(fabsf(perp) <= 0.10f);
            if (cases[k].angle == 45.0f)
                AT(along >= -0.85f && along <= -0.40f);
        }
    }
    return 0;
}




#define GT_NA_W 640
#define GT_NA_H 480

/**
 * Rendered non-aligned Y label (blue) keeps label_gap from 5-digit tick labels (red) and stays
 * inside the panel, at device scale 1 and 2.
 */
static int test_guide_text_gpu_nonaligned_ylabel(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_NA_W * GT_NA_H * 4 * 4];
    for (uint32_t di = 0; di < 2; di++)
    {
        float device = di == 0 ? 1.0f : 2.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, GT_NA_W, GT_NA_H, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
        DvzPanel* panel = _gt_panel(grid, 0, 0, "exp");
        DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_Y);
        DvzAxisTicks ticks = {
            .struct_size = sizeof(DvzAxisTicks),
            .count = 5,
            .values = GT_MID_VALUES,
            .labels = GT_MID_LABELS};
        AT(dvz_axis_set_ticks(axis, &ticks) == DVZ_OK);
        DvzAxisStyle style = axis->style;
        const uint8_t red[4] = {255, 0, 0, 255};
        const uint8_t blue[4] = {0, 0, 255, 255};
        dvz_memcpy(style.major_tick_color, 4, red, 4);
        dvz_memcpy(style.spine_color, 4, blue, 4);
        style.show_grid = false;
        AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
        int rc = _gt_render(
            suite, scene, figure, GT_NA_W, GT_NA_H, device, 1.0f,
            di == 0 ? "guide_text_nonaligned_ylabel_dpr1.png" :
                      "guide_text_nonaligned_ylabel_dpr2.png",
            rgba);
        DvzRect plot = _gt_plot(panel), outer = _gt_outer(panel);
        float gap = axis->style.label_gap_px;
        float out = axis->style.major_tick_length;
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        uint32_t fw = (uint32_t)lroundf(GT_NA_W * device);
        int x0 = (int)floorf(outer.x * device), x1 = (int)floorf((plot.x - out) * device) - 2;
        int y0 = (int)ceilf(plot.y * device);
        int y1 = (int)floorf((plot.y + plot.height) * device);
        int label[4] = {0}, column[4] = {0};
        AT(_gt_ink(rgba, fw, x0, y0, x1, y1, 2, label));
        AT(_gt_ink(rgba, fw, x0, y0, x1, y1, 0, column));
        float clear = (float)(column[0] - label[2]) / device;
        log_info(
            "non-aligned y label dpr %.0f: label ink x [%d, %d), tick-label ink x [%d, %d), "
            "clearance %.2f logical px (gap %.2f), panel x %.1f",
            device, label[0], label[2], column[0], column[2], clear, gap, outer.x);
        // Ink clearance: about label_gap, less side bearings and antialiasing.
        AT(clear >= gap - 4.0f);
        AT((float)label[0] >= outer.x * device);
    }
    return 0;
}



/**
 * The rendered top colour-bar label "2.0" of an aligned panel keeps its upper half: its ink
 * starts below the panel top edge, at device scale 1 and 2.
 */
static int test_guide_text_gpu_colorbar_end_label(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GT_NA_W * GT_NA_H * 4 * 4];
    for (uint32_t di = 0; di < 2; di++)
    {
        float device = di == 0 ? 1.0f : 2.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, GT_NA_W, GT_NA_H, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzColorbar* colorbar = NULL;
        DvzPanel* panel = _gt_colorbar_panel(grid, true, false, &colorbar);
        int rc = _gt_render(
            suite, scene, figure, GT_NA_W, GT_NA_H, device, 1.0f,
            di == 0 ? "guide_text_colorbar_end_label_dpr1.png" :
                      "guide_text_colorbar_end_label_dpr2.png",
            rgba);
        DvzRect plot = _gt_plot(panel), outer = _gt_outer(panel);
        dvz_scene_destroy(scene);
        if (rc == 0)
            return 0;
        AT(rc == 1);
        uint32_t fw = (uint32_t)lroundf(GT_NA_W * device);
        // Right of the plot and above it: only the upper part of the top tick label.
        int x0 = (int)ceilf((plot.x + plot.width + 4.0f) * device);
        int x1 = (int)floorf((outer.x + outer.width) * device);
        int y_top = (int)floorf(outer.y * device);
        int y_plot = (int)floorf(plot.y * device);
        // Background: the empty gap between the plot and the ramp, at mid-height.
        int y_mid = (int)floorf((plot.y + 0.5f * plot.height) * device);
        const uint8_t* bg = &rgba[4 * ((size_t)y_mid * fw + (size_t)x0)];
        int ink_top = INT32_MAX, rows = 0;
        for (int y = y_top; y < y_plot; y++)
        {
            bool row = false;
            for (int x = x0; x < x1 && !row; x++)
            {
                const uint8_t* p = &rgba[4 * ((size_t)y * fw + (size_t)x)];
                row = abs((int)p[0] - (int)bg[0]) + abs((int)p[1] - (int)bg[1]) +
                          abs((int)p[2] - (int)bg[2]) >
                      48;
            }
            if (row)
            {
                ink_top = y < ink_top ? y : ink_top;
                rows++;
            }
        }
        log_info(
            "colorbar end label dpr %.0f: ink rows above the plot %d, first at %d, panel top "
            "%d, plot top %d",
            device, rows, ink_top, y_top, y_plot);
        AT(rows >= 2);
        AT(ink_top > y_top);
    }
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_guide_text_placement(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("guide-text");
    const char* tags = "scene";
    TST_CASE(test_guide_text_aligned_ylabel);
    TST_CASE(test_guide_text_aligned_offset_text);
    TST_CASE(test_guide_text_title_placement);
    TST_CASE(test_guide_text_title_glyph_scale);
    TST_CASE(test_guide_text_title_font_line_box);
    TST_CASE(test_guide_text_title_band_collapse);
    TST_CASE(test_guide_text_nonaligned_ylabel);
    TST_CASE(test_guide_text_colorbar_end_labels);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[7] = {
        "test_guide_text_gpu_aligned_ylabel",     "test_guide_text_gpu_title",
        "test_guide_text_gpu_figure_title",       "test_guide_text_gpu_tick_label_alignment",
        "test_guide_text_gpu_nonaligned_ylabel", "test_guide_text_gpu_colorbar_end_label",
        "test_guide_text_gpu_title_font_line_box"};
    TstFunction gpu_fns[7] = {
        test_guide_text_gpu_aligned_ylabel,    test_guide_text_gpu_title,
        test_guide_text_gpu_figure_title,      test_guide_text_gpu_tick_label_alignment,
        test_guide_text_gpu_nonaligned_ylabel, test_guide_text_gpu_colorbar_end_label,
        test_guide_text_gpu_title_font_line_box};
    for (uint32_t i = 0; i < 7; i++)
    {
        TstCaseDesc desc = tst_case_desc(gpu_names[i], gpu_names[i], gpu_fns[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
