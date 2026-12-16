/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing aligned grid reserves                                                                */
/*************************************************************************************************/

/* Aligned grids (dvz_grid_set_align) share measured guide bands across rows and columns. Each
 * positive check has a control: the same scene in DVZ_GRID_ALIGN_NONE, or a twin figure that was
 * never aligned. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "datoviz/scene.h"
#include "datoviz/scene/annotation.h"
#include "datoviz/scene/plot.h"
#include "datoviz/scene/scale.h"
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

#define GA_EPS 1e-3f



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Run the layout part of one frame: grid resolution, axes (aligned solve), titles.
 *
 * @param figure the figure
 */
static void _ga_frame(DvzFigure* figure)
{
    ANN(figure);
    (void)_scene_figure_resolve_layouts(figure);
    _scene_prepare_axis_visuals(figure);
    _scene_prepare_text_visuals(figure);
}



/**
 * Return one panel's plot rectangle in figure logical pixels.
 *
 * @param panel the panel
 * @return plot rectangle
 */
static DvzRect _ga_plot(const DvzPanel* panel)
{
    DvzRect rect = {0};
    (void)dvz_panel_plot_rect_px(panel, &rect);
    return rect;
}



/**
 * Return one panel's outer rectangle in figure logical pixels.
 *
 * @param panel the panel
 * @return outer rectangle
 */
static DvzRect _ga_outer(const DvzPanel* panel)
{
    DvzRect rect = {0};
    _scene_panel_pixel_rect(panel, &rect.x, &rect.y, &rect.width, &rect.height);
    return rect;
}



/**
 * Return whether two floats match within the layout tolerance.
 *
 * @param a first value
 * @param b second value
 * @return whether they match
 */
static bool _ga_eq(float a, float b) { return fabsf(a - b) <= GA_EPS; }



/**
 * Return whether two rectangles match within the layout tolerance.
 *
 * @param a first rectangle
 * @param b second rectangle
 * @return whether they match
 */
static bool _ga_rect_eq(DvzRect a, DvzRect b)
{
    return _ga_eq(a.x, b.x) && _ga_eq(a.y, b.y) && _ga_eq(a.width, b.width) &&
           _ga_eq(a.height, b.height);
}



/**
 * Create a grid panel with default 2D axes and a data domain.
 *
 * @param grid the grid
 * @param row row index
 * @param col column index
 * @param ymin y domain minimum
 * @param ymax y domain maximum
 * @param xlabel x axis label, or NULL
 * @param ylabel y axis label, or NULL
 * @return the panel
 */
static DvzPanel* _ga_panel(
    DvzGrid* grid, uint32_t row, uint32_t col, double ymin, double ymax, const char* xlabel,
    const char* ylabel)
{
    DvzPanel* panel = dvz_grid_panel(grid, row, col);
    ANN(panel);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, ymin, ymax);
    DvzPanelAxes2DDesc desc = dvz_panel_axes_2d_desc();
    desc.x_label = xlabel;
    desc.y_label = ylabel;
    (void)dvz_panel_set_axes_2d(panel, &desc);
    return panel;
}



/**
 * Give one axis explicit ticks with the given labels.
 *
 * @param axis the axis
 * @param values tick values
 * @param labels tick labels
 * @param count tick count
 * @return whether the ticks were accepted
 */
static bool
_ga_ticks(DvzAxis* axis, const double* values, const char* const* labels, uint32_t count)
{
    DvzAxisTicks ticks = {
        .struct_size = sizeof(DvzAxisTicks), .count = count, .values = values, .labels = labels};
    return dvz_axis_set_ticks(axis, &ticks) == DVZ_OK;
}



/**
 * Show or hide one axis's tick labels.
 *
 * @param axis the axis
 * @param show whether tick labels are shown
 * @return whether the style was accepted
 */
static bool _ga_tick_labels(DvzAxis* axis, bool show)
{
    DvzAxisStyle style = axis->style;
    style.show_tick_labels = show;
    return dvz_axis_set_style(axis, &style) == DVZ_OK;
}



/**
 * Set the tick direction of both roles and the tick-label visibility on one panel's axes.
 *
 * @param panel the panel
 * @param direction the tick direction for major and minor ticks
 * @param tick_labels whether tick labels are shown
 * @return whether both styles were accepted
 */
static bool _ga_tick_direction(DvzPanel* panel, DvzAxisTickDirection direction, bool tick_labels)
{
    bool ok = true;
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = dvz_panel_axis(panel, d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
        DvzAxisStyle style = axis->style;
        style.major_tick_direction = direction;
        style.minor_tick_direction = direction;
        style.show_tick_labels = tick_labels;
        ok = dvz_axis_set_style(axis, &style) == DVZ_OK && ok;
    }
    return ok;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

static const double GA_WIDE_VALUES[3] = {0.0, 0.5, 1.0};
static const char* const GA_WIDE_LABELS[3] = {
    "-123456789.250", "-123456789.500", "-123456789.750"};

/**
 * Panels with very different tick-label widths share their data edges.
 */
static int test_grid_align_label_widths(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
    AT(dvz_grid_get_align(grid) == DVZ_GRID_ALIGN_NONE);
    DvzPanel* p00 = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    DvzPanel* p01 = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzPanel* p10 = _ga_panel(grid, 1, 0, 0.0, 1.0, "time (s)", NULL);
    DvzPanel* p11 = _ga_panel(grid, 1, 1, 0.0, 1.0, "time (s)", NULL);
    AT(_ga_ticks(dvz_panel_axis(p10, DVZ_DIM_Y), GA_WIDE_VALUES, GA_WIDE_LABELS, 3));

    // Control: the non-aligned grid keeps per-panel reserves, widened to the measured wide
    // tick-label column, and measures no aligned band.
    _ga_frame(figure);
    DvzPanelReserve legacy = {0};
    AT(dvz_panel_get_reserve(p10, &legacy));
    AT(!dvz_panel_natural_reserve(p10, NULL, NULL));
    AT(dvz_panel_layout_flags(p10) == 0);
    DvzAxis* y10_legacy = dvz_panel_axis(p10, DVZ_DIM_Y);
    AT(!y10_legacy->measure_valid);
    AT(y10_legacy->column_valid);
    AT(legacy.left_px > y10_legacy->column_tick_label_px);

    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    AT(dvz_grid_get_align(grid) == DVZ_GRID_ALIGN_RESERVES);
    _ga_frame(figure);

    DvzPanelReserve narrow = {0}, wide = {0};
    AT(dvz_panel_natural_reserve(p00, &narrow, NULL));
    AT(dvz_panel_natural_reserve(p10, &wide, NULL));
    // The wide labels need much more than the narrow ones.
    AT(wide.left_px > narrow.left_px + 30.0f);

    DvzRect r00 = _ga_plot(p00), r01 = _ga_plot(p01), r10 = _ga_plot(p10), r11 = _ga_plot(p11);
    // Columns share left and right data edges; rows share top and bottom data edges.
    AT(_ga_eq(r00.x, r10.x));
    AT(_ga_eq(r01.x, r11.x));
    AT(_ga_eq(r00.x + r00.width, r10.x + r10.width));
    AT(_ga_eq(r00.y, r01.y));
    AT(_ga_eq(r10.y + r10.height, r11.y + r11.height));
    // Equal weights give equal plot sizes whatever the label content.
    AT(_ga_eq(r00.width, r01.width));
    AT(_ga_eq(r10.width, r11.width));
    AT(_ga_eq(r00.height, r10.height));
    AT(_ga_eq(r01.height, r11.height));
    // The shared band fits the widest labels of the column.
    AT(r10.x - _ga_outer(p10).x >= wide.left_px - GA_EPS);
    AT(_ga_eq(r00.x - _ga_outer(p00).x, r10.x - _ga_outer(p10).x));
    // The bottom row's x labels widen the bottom band of the whole row only.
    AT(r10.y + r10.height < _ga_outer(p10).y + _ga_outer(p10).height - 20.0f);
    uint32_t flags = dvz_panel_layout_flags(p00);
    AT((flags & DVZ_PANEL_LAYOUT_ALIGNED) != 0);
    AT((flags & DVZ_PANEL_LAYOUT_MEASURED) != 0);
    AT((flags & (DVZ_PANEL_LAYOUT_BAND_COMPRESSED | DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW |
                 DVZ_PANEL_LAYOUT_ASPECT_SHRUNK)) == 0);

    // Y labels are measured: the y axis label sits next to the measured tick-label column.
    DvzAxis* y10 = dvz_panel_axis(p10, DVZ_DIM_Y);
    AT(y10->measure_valid);
    AT(y10->measure_tick_label_px > 50.0f);

    // Back to NONE: the per-panel layout returns exactly.
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_NONE) == DVZ_OK);
    _ga_frame(figure);
    DvzPanelReserve again = {0};
    AT(dvz_panel_get_reserve(p10, &again));
    AT(_ga_eq(again.left_px, legacy.left_px));
    AT(dvz_panel_layout_flags(p10) == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Return the snapshot anchor of one panel's title, or NAN when the snapshot has none.
 *
 * @param panel the panel
 * @return title anchor y in figure logical pixels
 */
static float _ga_snapshot_title_y(DvzPanel* panel)
{
    DvzPanelFrameSnapshot* snapshot = dvz_panel_resolve_frame(panel);
    if (snapshot == NULL)
        return NAN;
    float y = NAN;
    uint32_t count = dvz_panel_frame_guide_count(snapshot);
    for (uint32_t i = 0; i < count; i++)
    {
        DvzGuideLayout guide = {0};
        if (dvz_panel_frame_guide_layout(snapshot, i, &guide) &&
            guide.role == DVZ_GUIDE_ROLE_PANEL_TITLE)
            y = guide.anchor_px[1];
    }
    dvz_panel_frame_unref(snapshot);
    return y;
}



/**
 * Check shared title and x-label bands, title slack and the snapshot title anchor.
 *
 * @param user_scale figure user scale
 * @return 0 on success
 */
static int _ga_title_xlabel_bands(float user_scale)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 900, 400, 0);
    figure->user_scale = user_scale;
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_gutter(grid, 10.0f, 10.0f) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* a = _ga_panel(grid, 0, 0, 0.0, 1.0, "frequency (Hz)", "power");
    DvzPanel* b = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzPanelTitleDesc title_desc = dvz_panel_title_desc();
    title_desc.text = "one line";
    DvzPanelTitle* ta = dvz_panel_title(a, &title_desc);
    title_desc.text = "first line\nsecond line";
    DvzPanelTitle* tb = dvz_panel_title(b, &title_desc);
    ANN(ta);
    ANN(tb);
    _ga_frame(figure);

    DvzRect ra = _ga_plot(a), rb = _ga_plot(b);
    AT(_ga_eq(ra.y, rb.y));
    AT(_ga_eq(ra.y + ra.height, rb.y + rb.height));
    AT(_ga_eq(ra.height, rb.height));
    AT(_ga_eq(ra.width, rb.width));

    DvzPanelReserve na = {0}, nb = {0};
    AT(dvz_panel_natural_reserve(a, &na, NULL));
    AT(dvz_panel_natural_reserve(b, &nb, NULL));
    // The two-line title sets the row's top band; the x label sets its bottom band.
    AT(nb.top_px > na.top_px + 10.0f);
    AT(na.bottom_px > nb.bottom_px + 10.0f);
    AT(ra.y - _ga_outer(a).y >= nb.top_px * user_scale - GA_EPS);
    // The one-line title has slack in the shared band; both titles still end the user-scaled
    // gap above their plots (multi-line titles grow upward).
    float slack = (ra.y - _ga_outer(a).y) - na.top_px * user_scale;
    AT(slack > 10.0f * user_scale);
    double bottom_a = (double)(ra.y - _ga_outer(a).y) - ta->title_gap_px * user_scale;
    double bottom_b = (double)(rb.y - _ga_outer(b).y) - tb->title_gap_px * user_scale;
    AT(fabs(ta->placement.position[1] - bottom_a) < 0.01);
    AT(fabs(tb->placement.position[1] - bottom_b) < 0.01);

    // The layout snapshot reports the titles where they are drawn.
    AT(fabsf(_ga_snapshot_title_y(a) - (ra.y - ta->title_gap_px * user_scale)) < 0.01f);
    AT(fabsf(_ga_snapshot_title_y(b) - (rb.y - tb->title_gap_px * user_scale)) < 0.01f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A long title above an asymmetric plot in a 600 x 250 two-column grid.
 * Use fixed cell advances and explicit left bands to isolate the horizontal solve
 * from local fonts, tick density and vertical title measurements.
 *
 * @return zero on success
 */
static int _ga_center_title_clearance(void)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 250, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_gutter(grid, 8.0f, 0.0f) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* a = dvz_grid_panel(grid, 0, 0);
    DvzPanel* b = dvz_grid_panel(grid, 0, 1);
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    AT(dvz_panel_set_view2d(a, &view) == DVZ_OK);
    AT(dvz_panel_set_view2d(b, &view) == DVZ_OK);
    DvzPanelReserve minimum = {.left_px = 32.0f};
    AT(dvz_panel_set_min_reserve(a, &minimum) == DVZ_OK);
    AT(dvz_panel_set_min_reserve(b, &minimum) == DVZ_OK);
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "Short";
    DvzPanelTitle* title = dvz_panel_title(a, &desc);
    ANN(title);
    DvzTextStyle style = dvz_text_style();
    style.size_px = 32.0f / 3.0f; // 8 logical pixels per bitmap cell.
    AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
    _ga_frame(figure);
    DvzRect ordinary = _ga_plot(a);
    AC(ordinary.width, 264.0f, GA_EPS);
    AC(_ga_plot(b).width, ordinary.width, GA_EPS);

    const char* text = "Ticks seem out of order / misplaced";
    AT(dvz_panel_title_set_text(title, text) == DVZ_OK);
    // The title needs 280 px. Its right band is (280 - p)/2, so the two
    // equal plots share 528 px minus that band. DPR must not alter the solve.
    const uint32_t widths[] = {600, 800, 600, 600};
    const float dpr[] = {1.0f, 2.0f, 2.0f, 1.0f};
    for (uint32_t k = 0; k < 4; k++)
    {
        figure->device_scale_x = figure->device_scale_y = dpr[k];
        AT(dvz_figure_resize(figure, widths[k], 250) == DVZ_OK);
        _ga_frame(figure);
        DvzRect plot = _ga_plot(a), outer = _ga_outer(a);
        float center = plot.x + 0.5f * plot.width;
        float expected = widths[k] == 600 ? 388.0f / 1.5f : 364.0f;
        AC(_scene_panel_center_title_width(a), 280.0f, GA_EPS);
        AC(plot.width, expected, GA_EPS);
        AC(_ga_plot(b).width, expected, GA_EPS);
        AC(_ga_outer(b).x - outer.x - outer.width, 8.0f, GA_EPS);
        AT(center - 140.0f >= outer.x - GA_EPS);
        AT(center + 140.0f <= outer.x + outer.width + GA_EPS);
        AC(outer.x + 0.5f * outer.width + (float)title->placement.position[0], center, GA_EPS);
        AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) == 0);
        AC(grid->bands.col_hi[0], 0.0f, GA_EPS);
        _ga_frame(figure);
        AT(_ga_rect_eq(_ga_plot(a), plot));
        AT(_ga_rect_eq(_ga_outer(a), outer));
    }

    // A fixed column keeps its outer width. A fixed-aspect plot keeps its own
    // alignment, without imposing its title on the other column.
    AT(dvz_grid_set_col_size(grid, 0, DVZ_GRID_SIZE_FIXED_PX, 296.0f) == DVZ_OK);
    _ga_frame(figure);
    AC(_ga_outer(a).width, 296.0f, GA_EPS);
    AC(_ga_plot(a).width, ordinary.width, GA_EPS);
    AT(dvz_grid_set_col_size(grid, 0, DVZ_GRID_SIZE_WEIGHT, 1.0f) == DVZ_OK);
    AT(dvz_panel_set_plot_aspect(a, 1.0f, 0.5f, 0.5f) == DVZ_OK);
    _ga_frame(figure);
    AC(_ga_plot(b).width, ordinary.width, GA_EPS);
    AT(dvz_panel_set_plot_aspect(a, 0.0f, 0.5f, 0.5f) == DVZ_OK);

    // With no guide bands the feasibility boundary is 280 + 40 = 320 pixels.
    AT(dvz_panel_set_min_reserve(a, NULL) == DVZ_OK);
    AT(dvz_panel_set_min_reserve(b, NULL) == DVZ_OK);
    AT(dvz_grid_set_gutter(grid, 0.0f, 0.0f) == DVZ_OK);
    const uint32_t crossing[] = {320, 319, 320};
    for (uint32_t j = 0; j < 3; j++)
    {
        AT(dvz_figure_resize(figure, crossing[j], 250) == DVZ_OK);
        _ga_frame(figure);
        AC(_ga_plot(a).width, _ga_plot(b).width, GA_EPS);
        AC(_ga_plot(a).width, 40.0f, 2.0f);
        AT(((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) != 0) == (j == 1));
    }
    AT(dvz_figure_resize(figure, 600, 250) == DVZ_OK);
    AT(dvz_grid_set_gutter(grid, 8.0f, 0.0f) == DVZ_OK);
    AT(dvz_panel_set_min_reserve(a, &minimum) == DVZ_OK);
    AT(dvz_panel_set_min_reserve(b, &minimum) == DVZ_OK);
    // An impossible title leaves the ordinary tracks alone and reports overflow.
    style.size_px = 32.0f;
    AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
    _ga_frame(figure);
    AC(_ga_plot(a).width, ordinary.width, GA_EPS);
    AC(_ga_plot(b).width, ordinary.width, GA_EPS);
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) != 0);
    AT(!_scene_grid_align_check(grid));
    AT(dvz_figure_resize(figure, 80, 250) == DVZ_OK);
    _ga_frame(figure);
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) != 0);
    AC(_ga_plot(a).width, 9.0f, GA_EPS);
    AC(_ga_plot(b).width, 9.0f, GA_EPS);

    AT(dvz_figure_resize(figure, 600, 250) == DVZ_OK);
    AT(dvz_panel_title_set_text(title, "Short") == DVZ_OK);
    scene->font_defaults.text_size_px = 32.0f;
    style.size_px = 0;
    AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);
    _ga_frame(figure);
    AT(a->title_reserve.top_px >= 32.0f + 2 * title->title_gap_px);

    figure->user_scale = 0.5f;
    minimum.left_px = 144;
    AT(dvz_panel_set_min_reserve(a, &minimum) == DVZ_OK);
    AT(dvz_panel_set_min_reserve(b, &minimum) == DVZ_OK);
    const uint32_t scaled[] = {408, 248, 408};
    for (uint32_t j = 0; j < 3; j++)
    {
        AT(dvz_figure_resize(figure, scaled[j], 250) == DVZ_OK);
        _ga_frame(figure);
        AC(_ga_plot(a).x - _ga_outer(a).x, 72.0f, GA_EPS);
        AC(_ga_plot(b).width, _ga_plot(a).width, GA_EPS);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A title in one panel and an x label in another give the whole row the same bands,
 * at user scale 1 and 2.
 */
static int test_grid_align_title_xlabel_bands(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT(_ga_title_xlabel_bands(1.0f) == 0);
    AT(_ga_title_xlabel_bands(2.0f) == 0);
    AT(_ga_center_title_clearance() == 0);
    return 0;
}



/**
 * Zero gutters with hidden inner labels give touching panels; shown labels give one band.
 */
static int test_grid_align_zero_gap_shared_edges(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 600, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 1);
    AT(dvz_grid_set_gutter(grid, 0.0f, 0.0f) == DVZ_OK);
    DvzPanel* top = _ga_panel(grid, 0, 0, -1.0, 1.0, NULL, "upper");
    DvzPanel* bottom = _ga_panel(grid, 1, 0, -1.0, 1.0, "shared x", "lower");
    AT(_ga_tick_labels(dvz_panel_axis(top, DVZ_DIM_X), false));
    // Inner y ticks, as ganged plots use, so no y label crosses the shared edge.
    static const double inner[3] = {-0.5, 0.0, 0.5};
    static const char* const inner_labels[3] = {"-0.5", "0", "0.5"};
    AT(_ga_ticks(dvz_panel_axis(top, DVZ_DIM_Y), inner, inner_labels, 3));
    AT(_ga_ticks(dvz_panel_axis(bottom, DVZ_DIM_Y), inner, inner_labels, 3));

    // Control: per-panel reserves leave a double band between the panels.
    _ga_frame(figure);
    float legacy_gap = _ga_plot(bottom).y - (_ga_plot(top).y + _ga_plot(top).height);
    AT(legacy_gap > 15.0f);

    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    _ga_frame(figure);
    DvzRect rt = _ga_plot(top), rb = _ga_plot(bottom);
    // Default outward x ticks on the shared edge start on the spine centre: the band is half
    // the spine width plus the tick length.
    DvzAxis* top_x = dvz_panel_axis(top, DVZ_DIM_X);
    float spine_w = top_x->style.spine_width;
    float tick_out = top_x->style.major_tick_length;
    AT(spine_w > 0.0f);
    AT(tick_out > spine_w);
    AT(_ga_eq(rb.y - (rt.y + rt.height), 0.5f * spine_w + tick_out));

    // Inward ticks, as ganged plots use: the upper panel's x spine sits just outside its plot,
    // so the plots are exactly one spine width apart, with no other inner band.
    DvzAxisStyle in_style = top_x->style;
    in_style.major_tick_direction = DVZ_AXIS_TICK_DIRECTION_IN;
    in_style.minor_tick_direction = DVZ_AXIS_TICK_DIRECTION_IN;
    AT(dvz_axis_set_style(top_x, &in_style) == DVZ_OK);
    _ga_frame(figure);
    rt = _ga_plot(top);
    rb = _ga_plot(bottom);
    AT(_ga_eq(rb.y - (rt.y + rt.height), spine_w));
    AT(_ga_eq(rt.x, rb.x));
    AT(_ga_eq(rt.width, rb.width));
    AT(_ga_eq(rt.height, rb.height));

    // Without a spine on the shared edge the plots touch.
    DvzAxisStyle top_x_style = dvz_panel_axis(top, DVZ_DIM_X)->style;
    top_x_style.show_spine = false;
    AT(dvz_axis_set_style(dvz_panel_axis(top, DVZ_DIM_X), &top_x_style) == DVZ_OK);
    _ga_frame(figure);
    rt = _ga_plot(top);
    rb = _ga_plot(bottom);
    AT(_ga_eq(rt.y + rt.height, rb.y));
    AT(_ga_eq(rt.height, rb.height));
    top_x_style.show_spine = true;
    AT(dvz_axis_set_style(dvz_panel_axis(top, DVZ_DIM_X), &top_x_style) == DVZ_OK);

    // Showing the inner tick labels adds exactly their own band, once.
    AT(_ga_tick_labels(dvz_panel_axis(top, DVZ_DIM_X), true));
    _ga_frame(figure);
    rt = _ga_plot(top);
    rb = _ga_plot(bottom);
    DvzPanelReserve nt = {0};
    AT(dvz_panel_natural_reserve(top, &nt, NULL));
    AT(nt.bottom_px > 5.0f);
    AT(_ga_eq(rb.y - (rt.y + rt.height), nt.bottom_px));
    AT(rb.y - (rt.y + rt.height) < legacy_gap);

    // An end label at the shared edge is not cut: the gap is the upper spine plus the lower
    // panel's measured end-label overhang, nothing else.
    AT(_ga_tick_labels(dvz_panel_axis(top, DVZ_DIM_X), false));
    static const double ends[3] = {-1.0, 0.0, 1.0};
    static const char* const end_labels[3] = {"-1", "0", "1"};
    AT(_ga_ticks(dvz_panel_axis(bottom, DVZ_DIM_Y), ends, end_labels, 3));
    _ga_frame(figure);
    rt = _ga_plot(top);
    rb = _ga_plot(bottom);
    DvzPanelReserve nb = {0}, ob = {0};
    AT(dvz_panel_natural_reserve(bottom, &nb, &ob));
    AT(dvz_panel_natural_reserve(top, &nt, NULL));
    AT(_ga_eq(nt.bottom_px, spine_w));
    AT(ob.top_px > 2.0f);
    AT(ob.top_px < 15.0f);
    AT(_ga_eq(rb.y - (rt.y + rt.height), spine_w + ob.top_px));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Outward ticks take real room in the measured band; inward ticks take none. Outward ticks start
 * on the spine centre, so the marks reach half a spine width plus the outward tick length past
 * the plot, and at least the spine width. Text starts past the marks.
 */
static int test_grid_align_tick_direction_bands(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const DvzAxisTickDirection dirs[3] = {
        DVZ_AXIS_TICK_DIRECTION_OUT, DVZ_AXIS_TICK_DIRECTION_IN, DVZ_AXIS_TICK_DIRECTION_INOUT};
    for (uint32_t text = 0; text < 2; text++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 900, 300, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 3);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            panels[i] = _ga_panel(grid, 0, i, 0.0, 1.0, text ? "x" : NULL, text ? "y" : NULL);
            AT(_ga_tick_direction(panels[i], dirs[i], text != 0));
        }
        _ga_frame(figure);
        _ga_frame(figure);
        DvzPanelReserve band[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
            AT(dvz_panel_natural_reserve(panels[i], &band[i], NULL));
        DvzAxisStyle style = dvz_panel_axis(panels[0], DVZ_DIM_X)->style;
        float tick = style.major_tick_length;
        float spine = style.spine_width;
        AT(tick > 2.0f * spine);
        log_info(
            "tick direction bands (text %u): out %.2f/%.2f in %.2f/%.2f inout %.2f/%.2f", text,
            band[0].bottom_px, band[0].left_px, band[1].bottom_px, band[1].left_px,
            band[2].bottom_px, band[2].left_px);
        const float out_marks = 0.5f * spine + tick;
        const float inout_marks = 0.5f * spine + 0.5f * tick;
        if (!text)
        {
            AT(_ga_eq(band[0].bottom_px, out_marks));
            AT(_ga_eq(band[0].left_px, out_marks));
            AT(_ga_eq(band[1].bottom_px, spine));
            AT(_ga_eq(band[1].left_px, spine));
            AT(_ga_eq(band[2].bottom_px, inout_marks));
            AT(_ga_eq(band[2].left_px, inout_marks));
        }
        else
        {
            AT(_ga_eq(band[0].bottom_px - band[1].bottom_px, out_marks - spine));
            AT(_ga_eq(band[0].left_px - band[1].left_px, out_marks - spine));
            AT(_ga_eq(band[2].bottom_px - band[1].bottom_px, inout_marks - spine));
            AT(_ga_eq(band[2].left_px - band[1].left_px, inout_marks - spine));
        }
        // The aligned row shares the largest band: every plot bottom clears the outward ticks.
        DvzRect plot = _ga_plot(panels[1]);
        DvzRect outer = _ga_outer(panels[1]);
        AT(outer.y + outer.height - (plot.y + plot.height) >= band[0].bottom_px - GA_EPS);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Explicit axis reserves, minimum reserves and free panels are honoured, never overridden.
 */
static int test_grid_align_explicit_reserves(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* a = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    DvzPanel* b = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzAxis* ya = dvz_panel_axis(a, DVZ_DIM_Y);
    DvzAxisStyle style = ya->style;
    style.reserve_px = 80.0f;
    AT(dvz_axis_set_style(ya, &style) == DVZ_OK);
    DvzPanelReserve min_b = {.left_px = 120.0f, .bottom_px = 70.0f};
    AT(dvz_panel_set_min_reserve(b, &min_b) == DVZ_OK);
    DvzPanelReserve got = {0};
    AT(dvz_panel_get_min_reserve(b, &got));
    AT(_ga_eq(got.left_px, 120.0f));
    AT(dvz_panel_set_min_reserve(b, &(DvzPanelReserve){.left_px = -1.0f}) == DVZ_ERROR);

    // A free panel and a full-bleed grid panel in the same figure.
    DvzPanel* free_panel = dvz_panel(figure, &(DvzPanelDesc){0.7f, 0.7f, 0.25f, 0.25f});
    (void)dvz_panel_set_domain(free_panel, DVZ_DIM_X, 0.0, 1.0);
    (void)dvz_panel_axis(free_panel, DVZ_DIM_X);
    DvzGrid* bleed_grid = dvz_figure_grid(figure, 1, 1);
    AT(dvz_grid_set_align(bleed_grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* bleed = dvz_grid_panel(bleed_grid, 0, 0);
    _ga_frame(figure);

    DvzPanelReserve na = {0};
    AT(dvz_panel_natural_reserve(a, &na, NULL));
    AT(_ga_eq(na.left_px, 80.0f));
    AT(_ga_eq(_ga_plot(a).x - _ga_outer(a).x, 80.0f));
    AT(_ga_eq(_ga_plot(b).x - _ga_outer(b).x, 120.0f));
    // The minimum bottom of b is shared by its row.
    AT(_ga_eq(_ga_outer(a).y + _ga_outer(a).height - (_ga_plot(a).y + _ga_plot(a).height), 70.0f));
    AT(_ga_eq(_ga_plot(a).width, _ga_plot(b).width));

    // The free panel keeps exactly the reserve of a never-aligned twin.
    DvzScene* twin_scene = dvz_scene();
    DvzFigure* twin = dvz_figure(twin_scene, 800, 400, 0);
    DvzPanel* twin_panel = dvz_panel(twin, &(DvzPanelDesc){0.7f, 0.7f, 0.25f, 0.25f});
    (void)dvz_panel_set_domain(twin_panel, DVZ_DIM_X, 0.0, 1.0);
    (void)dvz_panel_axis(twin_panel, DVZ_DIM_X);
    _ga_frame(twin);
    AT(_ga_rect_eq(_ga_plot(free_panel), _ga_plot(twin_panel)));
    AT(dvz_panel_layout_flags(free_panel) == 0);

    // A panel without guides stays full-bleed inside an aligned grid.
    AT(_ga_rect_eq(_ga_plot(bleed), _ga_outer(bleed)));
    AT(_ga_eq(_ga_outer(bleed).width, 800.0f));

    // Minimum reserves also bound non-aligned panels.
    AT(dvz_panel_set_min_reserve(twin_panel, &(DvzPanelReserve){.top_px = 33.0f}) == DVZ_OK);
    _ga_frame(twin);
    AT(_ga_eq(_ga_plot(twin_panel).y - _ga_outer(twin_panel).y, 33.0f));

    dvz_scene_destroy(twin_scene);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A fixed plot aspect shrinks and anchors the plot box inside its aligned cell, honestly flagged.
 */
static int test_grid_align_plot_aspect(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 900, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* a = _ga_panel(grid, 0, 0, 0.0, 1.0, "x", "y");
    DvzPanel* b = _ga_panel(grid, 0, 1, 0.0, 1.0, "x", NULL);
    AT(dvz_panel_set_plot_aspect(b, -1.0f, 0.5f, 0.5f) == DVZ_ERROR);
    AT(dvz_panel_set_plot_aspect(b, 1.0f, 1.5f, 0.5f) == DVZ_ERROR);
    AT(dvz_panel_set_plot_aspect(b, NAN, 0.5f, 0.5f) == DVZ_ERROR);
    _ga_frame(figure);
    DvzRect before = _ga_plot(b);
    AT(before.width > before.height + 50.0f);

    AT(dvz_panel_set_plot_aspect(b, 1.0f, 0.0f, 0.5f) == DVZ_OK);
    _ga_frame(figure);
    DvzRect ra = _ga_plot(a), rb = _ga_plot(b);
    AT(_ga_eq(rb.width, rb.height));
    // West anchor: the left edge stays, the shrink is on the right.
    AT(_ga_eq(rb.x, before.x));
    AT(_ga_eq(rb.y, ra.y));
    AT(_ga_eq(rb.height, ra.height));
    AT((dvz_panel_layout_flags(b) & DVZ_PANEL_LAYOUT_ASPECT_SHRUNK) != 0);
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_ASPECT_SHRUNK) == 0);

    // Centre anchor: the box is centred in the space the bands leave.
    AT(dvz_panel_set_plot_aspect(b, 1.0f, 0.5f, 0.5f) == DVZ_OK);
    _ga_frame(figure);
    rb = _ga_plot(b);
    AT(_ga_eq(rb.x + 0.5f * rb.width, before.x + 0.5f * before.width));

    // The inverse mapping follows the shrunk box: plot corners map to the data corners. Sum in
    // double like the containment check, so float rounding cannot put a corner outside.
    double corner[2] = {rb.x, (double)rb.y + (double)rb.height};
    double data[2] = {0};
    AT(dvz_panel_transform_point(
        b, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA, corner, data));
    AT(fabs(data[0] - 0.0) < 1e-3);
    AT(fabs(data[1] - 0.0) < 1e-3);
    corner[0] = (double)rb.x + (double)rb.width;
    corner[1] = rb.y;
    AT(dvz_panel_transform_point(
        b, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA, corner, data));
    AT(fabs(data[0] - 10.0) < 1e-3);
    AT(fabs(data[1] - 1.0) < 1e-3);

    AT(dvz_panel_set_plot_aspect(b, 0.0f, 0.5f, 0.5f) == DVZ_OK);
    _ga_frame(figure);
    AT(_ga_rect_eq(_ga_plot(b), before));
    AT((dvz_panel_layout_flags(b) & DVZ_PANEL_LAYOUT_ASPECT_SHRUNK) == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A short plot can still leave full-size labels visible in a dense row.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_grid_dense_row_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 3, 3);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[9] = {0};
    for (uint32_t i = 0; i < 9; i++)
        panels[i] = dvz_grid_panel(grid, i / 3, i % 3);
    const DvzPanelReserve labels = {.top_px = 48.0f, .bottom_px = 80.0f};
    for (uint32_t i = 0; i < 9; i++)
        AT(dvz_panel_set_min_reserve(panels[i], &labels) == DVZ_OK);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
    {
        AC(_ga_plot(panels[i]).height, 32.0f, GA_EPS);
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Very small cells compress the bands but keep valid, non-empty plots.
 */
static int test_grid_align_small_panels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 150, 120, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 3, 3);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[9] = {0};
    for (uint32_t i = 0; i < 9; i++)
        panels[i] = _ga_panel(grid, i / 3, i % 3, -1000.0, 1000.0, "x label", "y label");
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
    {
        DvzRect plot = _ga_plot(panels[i]);
        DvzRect outer = _ga_outer(panels[i]);
        AT(plot.width > 1.0f);
        AT(plot.height > 1.0f);
        AT(plot.x >= outer.x - GA_EPS);
        AT(plot.y >= outer.y - GA_EPS);
        AT(plot.x + plot.width <= outer.x + outer.width + GA_EPS);
        AT(plot.y + plot.height <= outer.y + outer.height + GA_EPS);
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) != 0);
    }
    // Still aligned: compression scales bands per track, so edges keep lining up.
    AT(_ga_eq(_ga_plot(panels[0]).x, _ga_plot(panels[6]).x));
    AT(_ga_eq(_ga_plot(panels[0]).y, _ga_plot(panels[2]).y));

    // Growing the figure releases the compression.
    AT(dvz_figure_resize(figure, 1500, 1200) == DVZ_OK);
    _ga_frame(figure);
    AT((dvz_panel_layout_flags(panels[4]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Build a 3x3 grid of labelled panels and title each one after its axes are measured.
 *
 * @param align grid alignment mode
 * @param panels output panels
 * @param titles output titles, NULL where Datoviz refused the title
 * @return the scene
 */
static DvzScene* _ga_dense_titles(DvzGridAlign align, DvzPanel** panels, DvzPanelTitle** titles)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 330, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 3, 3);
    (void)dvz_grid_set_align(grid, align);
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "Title";
    for (uint32_t i = 0; i < 9; i++)
        panels[i] = _ga_panel(grid, i / 3, i % 3, -1000.0, 1000.0, "x label", "y label");
    // Axes measure their reserves in a frame before the titles arrive, as in a built scene.
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
        titles[i] = dvz_panel_title(panels[i], &desc);
    return scene;
}



/**
 * A title in the first of several equal weighted rows needs more than a provisional row.
 *
 * @param rows number of panels without axes
 * @return zero on success
 */
static int _ga_weighted_title_rows(uint32_t rows)
{
    DvzScene* scene = dvz_scene();
    const uint32_t height = 22 * rows + 16;
    DvzFigure* figure = dvz_figure(scene, 600, height, 0);
    DvzGrid* grid = dvz_figure_grid(figure, rows, 1);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[18] = {0};
    AT(rows >= 2 && rows <= 18);
    for (uint32_t i = 0; i < rows; i++)
    {
        AT(dvz_grid_set_row_size(grid, i, DVZ_GRID_SIZE_WEIGHT, 1.0f) == DVZ_OK);
        panels[i] = dvz_grid_panel(grid, i, 0);
        ANN(panels[i]);
    }
    _ga_frame(figure);
    DvzPanel* first = panels[0];
    const DvzPanelReserve minimum = {.top_px = 35.0f};
    AT(_ga_outer(first).height < minimum.top_px);
    AT(dvz_panel_set_min_reserve(first, &minimum) == DVZ_OK);
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "First row";
    DvzPanelTitle* title = dvz_panel_title(first, &desc);
    AT(title != NULL);
    DvzTextStyle style = dvz_text_style();
    style.size_px = 19.44f;
    AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);

    // Even the whole grid cannot accommodate this band. Keep the accepted minimum and style.
    const DvzPanelReserve impossible = {.top_px = (float)height + 1.0f};
    AT(dvz_panel_set_min_reserve(first, &impossible) == DVZ_ERROR);
    const DvzPanelReserve too_wide = {.left_px = 601.0f};
    AT(dvz_panel_set_min_reserve(first, &too_wide) == DVZ_ERROR);
    DvzPanelReserve got = {0};
    AT(dvz_panel_get_min_reserve(first, &got));
    AC(got.top_px, minimum.top_px, GA_EPS);
    style.size_px = (float)height + 1.0f;
    AT(dvz_panel_title_set_style(title, &style) == DVZ_ERROR);
    AC(title->style.size_px, 19.44f, GA_EPS);

    // Scale up, resize independently, then return to the original compact figure.
    const uint32_t scales[] = {1, 2, 2, 1};
    const uint32_t heights[] = {height, 2 * height, 3 * height, height};
    for (uint32_t k = 0; k < 4; k++)
    {
        const float scale = (float)scales[k];
        figure->user_scale = scale;
        if (k > 0)
            AT(dvz_figure_resize(figure, 600 * scales[k], heights[k]) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        DvzRect plot = _ga_plot(first);
        float top = plot.y - _ga_outer(first).y;
        AT(top >= minimum.top_px * scale - GA_EPS);
        AT(title->visual != NULL);
        double bottom = title->placement.position[1];
        AT(bottom >= title->style.size_px * scale);
        AT(fabs(bottom - (double)(top - title->title_gap_px * scale)) < 0.01);
        float previous_end = 0.0f;
        for (uint32_t i = 0; i < rows; i++)
        {
            DvzRect rect = _ga_plot(panels[i]);
            uint32_t flags = dvz_panel_layout_flags(panels[i]);
            AT((flags & DVZ_PANEL_LAYOUT_ALIGNED) != 0);
            AT((flags & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);
            AT(rect.width > 1.0f && rect.height > 1.0f);
            AT(_ga_eq(rect.height, plot.height));
            AT(rect.y >= previous_end - GA_EPS);
            previous_end = rect.y + rect.height;
        }
        AT(previous_end <= (float)heights[k] + GA_EPS);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Titles in a dense aligned grid are accepted although the summed per-panel guide reserves
 * overflow the provisional cell: the grid owns the bands and compresses them as for axes.
 */
static int test_grid_align_dense_titles(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzPanel* panels[9] = {0};
    DvzPanelTitle* titles[9] = {0};

    // Control: without alignment the summed reserves leave no plot, so the title is refused.
    DvzScene* scene = _ga_dense_titles(DVZ_GRID_ALIGN_NONE, panels, titles);
    for (uint32_t i = 0; i < 9; i++)
    {
        float w = 0, h = 0;
        _scene_panel_pixel_size(panels[i], &w, &h);
        const DvzPanelReserve* axis = &panels[i]->axis_reserve;
        AT(axis->top_px + axis->bottom_px + 33.6f >= h);
        AT(titles[i] == NULL);
    }
    dvz_scene_destroy(scene);

    scene = _ga_dense_titles(DVZ_GRID_ALIGN_RESERVES, panels, titles);
    DvzFigure* figure = panels[0]->figure;
    for (uint32_t i = 0; i < 9; i++)
    {
        // The same summed reserves overflow the provisional aligned cell.
        float w = 0, h = 0;
        _scene_panel_pixel_size(panels[i], &w, &h);
        const DvzPanelReserve* axis = &panels[i]->axis_reserve;
        AT(axis->top_px + axis->bottom_px + 33.6f >= h);
        AT(titles[i] != NULL);
        AT(strcmp(titles[i]->text, "Title") == 0);
        // The title keeps its own font size, and a title that cannot fit is still refused.
        DvzTextStyle style = dvz_text_style();
        style.size_px = 1000.0f;
        AT(dvz_panel_title_set_style(titles[i], &style) == DVZ_ERROR);
        style.size_px = 8.0f + 4.0f * (float)(i % 4);
        AT(dvz_panel_title_set_style(titles[i], &style) == DVZ_OK);
        AC(titles[i]->style.size_px, style.size_px, GA_EPS);
    }
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
    {
        AT(_ga_plot(panels[i]).height >= 16.0f - GA_EPS);
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);
    }

    // Below the plot floor, compress the bands and keep every plot usable.
    AT(dvz_figure_resize(figure, 600, 240) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
    {
        DvzRect plot = _ga_plot(panels[i]);
        DvzRect outer = _ga_outer(panels[i]);
        AT(plot.width > 1.0f);
        AT(plot.height > 1.0f);
        AT(plot.y >= outer.y - GA_EPS);
        AT(plot.y + plot.height <= outer.y + outer.height + GA_EPS);
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_ALIGNED) != 0);
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) != 0);
        // The title bottom stays inside its panel, at or above the plot top.
        double bottom = titles[i]->placement.position[1];
        AT(isfinite(bottom));
        AT(bottom > 0.0);
        AT(bottom <= (double)outer.height + GA_EPS);
        AT(titles[i]->visual != NULL);
    }
    // Compression scales bands per track, so plot edges still line up.
    AT(_ga_eq(_ga_plot(panels[0]).y, _ga_plot(panels[2]).y));
    AT(_ga_eq(_ga_plot(panels[0]).x, _ga_plot(panels[6]).x));

    // A larger figure releases the compression and every title sits its gap above its plot.
    AT(dvz_figure_resize(figure, 1280, 960) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 9; i++)
    {
        AT((dvz_panel_layout_flags(panels[i]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);
        DvzRect plot = _ga_plot(panels[i]);
        DvzRect outer = _ga_outer(panels[i]);
        double expected = (double)(plot.y - outer.y) - titles[i]->title_gap_px;
        AT(fabs(titles[i]->placement.position[1] - expected) < 0.01);
    }
    dvz_scene_destroy(scene);

    AT(_ga_weighted_title_rows(2) == 0);
    AT(_ga_weighted_title_rows(3) == 0);
    AT(_ga_weighted_title_rows(5) == 0);
    AT(_ga_weighted_title_rows(18) == 0);

    // A span cannot use the fixed last row to enlarge a compressed leading band.
    scene = dvz_scene();
    figure = dvz_figure(scene, 600, 100, 0);
    DvzGrid* mixed = dvz_figure_grid(figure, 5, 1);
    AT(dvz_grid_set_align(mixed, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    AT(dvz_grid_set_row_size(mixed, 4, DVZ_GRID_SIZE_FIXED_PX, 20.0f) == DVZ_OK);
    DvzPanel* span = dvz_grid_panel_span(mixed, 3, 0, 2, 1);
    ANN(span);
    const DvzPanelReserve compressed = {.top_px = 70.0f};
    AT(dvz_panel_set_min_reserve(span, &compressed) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Exercise first-pan geometry and return to the authored view.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_grid_pan_layout(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t aligned = 0; aligned < 2; aligned++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 900, 450, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
        if (aligned)
            AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* a = _ga_panel(grid, 0, 0, -6.35, 6.35, NULL, "value");
        DvzPanel* b = _ga_panel(grid, 0, 1, 0, 6, NULL, NULL);
        DvzController* controller = dvz_panzoom(scene, NULL);
        AT(dvz_panel_bind_controller(a, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
        DvzPanzoom* pz = dvz_controller_panzoom(controller);
        for (uint32_t i = 0; i < 3; i++)
            _ga_frame(figure);
        DvzRect home = _ga_plot(a);
        DvzRect sibling = _ga_plot(b);
        const float pans[] = {0.02f, 0.1f, 0.35f, 0.7f, 1, 2, 10};
        for (uint32_t i = 0; i < sizeof(pans) / sizeof(pans[0]); i++)
        {
            AT(dvz_panzoom_pan(pz, (vec2){pans[i], pans[i]}) == DVZ_OK);
            for (uint32_t frame = 0; frame < 2; frame++)
            {
                _ga_frame(figure);
                AT(_ga_rect_eq(_ga_plot(a), home));
                AT(_ga_rect_eq(_ga_plot(b), sibling));
            }
        }

        // Grow for four-digit labels on the first frame and keep the new space
        // through a smaller pan, including when a client inspects the axis.
        AT(dvz_panzoom_pan(pz, (vec2){1000, 1000}) == DVZ_OK);
        _ga_frame(figure);
        DvzRect wide = _ga_plot(a);
        AT(wide.x > home.x && wide.width < home.width);
        DvzAxis* y = dvz_panel_axis(a, DVZ_DIM_Y);
        DvzAxis* x = dvz_panel_axis(a, DVZ_DIM_X);
        DvzRect outer = _ga_outer(a);
        AT(wide.x - outer.x >= y->measure_tick_label_px - GA_EPS);
        AT(wide.x - outer.x >= y->column_tick_label_px - GA_EPS);
        AT(outer.x + outer.width - wide.x - wide.width >= x->measure_overhang_hi_px - GA_EPS);
        AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) == 0);
        AT(dvz_panzoom_pan(pz, (vec2){0.02f, 0.02f}) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        AT(_ga_rect_eq(_ga_plot(a), wide));

        AT(dvz_panzoom_zoom(pz, (vec2){2, 2}) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        AT(_ga_rect_eq(_ga_plot(a), wide));

        // Reset, an authored domain and a new viewport each release the extra space.
        AT(dvz_panzoom_reset(pz) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        AT(_ga_rect_eq(_ga_plot(a), home));
        AT(_ga_rect_eq(_ga_plot(b), sibling));
        for (uint32_t resize = 0; resize < 2; resize++)
        {
            AT(dvz_panzoom_pan(pz, (vec2){1000, 1000}) == DVZ_OK);
            _ga_frame(figure);
            AT(_ga_rect_eq(_ga_plot(a), wide));
            AT(dvz_panzoom_pan(pz, (vec2){0.02f, 0.02f}) == DVZ_OK);
            if (resize)
            {
                AT(dvz_figure_resize(figure, 1100, 500) == DVZ_OK);
            }
            else
            {
                AT(dvz_panel_set_domain(a, DVZ_DIM_Y, -6.35, 6.35) == DVZ_OK);
            }
            _ga_frame(figure);
            _ga_frame(figure);
            AT(_ga_eq(_ga_plot(a).x, home.x));
            if (resize)
                AT(_ga_plot(a).width > home.width);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Rotated date labels on a linked panel can reach either edge during a drag.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_grid_rotated_navigation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 360, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* left = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    DvzPanel* right = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzAxis* axis = dvz_panel_axis(right, DVZ_DIM_X);
    DvzAxisStyle style = axis->style;
    style.tick_label_angle = 0.5235988f;
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    const double values[] = {3.0, 7.0};
    const char* labels[] = {"2006-01-01", "2006-07-01"};
    AT(_ga_ticks(axis, values, labels, 2));
    AT(dvz_panel_set_navigation_reserve(right, true) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    DvzRect before = _ga_plot(left);
    AT(dvz_panel_set_domain(right, DVZ_DIM_X, 3.0, 13.0) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(_ga_rect_eq(before, _ga_plot(left)));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Fixed X labels of different widths cross both edges without moving the aligned panels.
 * Without external navigation, the reserve still follows the labels that pass the plot end.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_grid_fixed_label_navigation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double values[] = {1.0, 2.0, 3.0, 4.0};
    const char* labels[] = {"1", "label 2", "3", "lab 4"};
    for (uint32_t navigated = 0; navigated < 2; navigated++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 900, 300, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 3);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[3] = {0};
        DvzRect home[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            panels[i] = _ga_panel(grid, 0, i, 0.0, 1.0, NULL, NULL);
            AT(dvz_panel_set_domain(panels[i], DVZ_DIM_X, 0.5, 4.5) == DVZ_OK);
            AT(_ga_ticks(dvz_panel_axis(panels[i], DVZ_DIM_X), values, labels, 4));
            AT(dvz_panel_set_navigation_reserve(panels[i], navigated != 0) == DVZ_OK);
        }
        _ga_frame(figure);
        _ga_frame(figure);
        for (uint32_t i = 0; i < 3; i++)
            home[i] = _ga_plot(panels[i]);
        DvzAxis* axis = dvz_panel_axis(panels[0], DVZ_DIM_X);

        if (navigated)
        {
            // The reserve is half the widest centred label, with no numeric sample.
            float width = 0.0f, height = 0.0f;
            const float size = axis->style.tick_size_px;
            AT(_text_visual_measure(
                figure, axis->text_visual, labels[1], size, size, &width, &height));
            AC(axis->measure_overhang_lo_px, 0.5f * width, GA_EPS);
            AC(axis->measure_overhang_hi_px, 0.5f * width, GA_EPS);
            // At least one label stays visible. The second frame lets an idle band shrink.
            for (int32_t step = -29; step <= 29; step++)
            {
                const double delta = 0.1 * step;
                AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, 0.5 + delta, 4.5 + delta) == DVZ_OK);
                for (uint32_t frame = 0; frame < 2; frame++)
                {
                    _ga_frame(figure);
                    for (uint32_t i = 0; i < 3; i++)
                        AT(_ga_rect_eq(_ga_plot(panels[i]), home[i]));
                }
            }
        }
        else
        {
            // Inner labels need no side room; a label at the plot end does.
            AC(axis->measure_overhang_hi_px, 0.0f, GA_EPS);
            AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, 0.01, 4.01) == DVZ_OK);
            _ga_frame(figure);
            _ga_frame(figure);
            AT(axis->measure_overhang_hi_px > 1.0f);
            AT(_ga_plot(panels[0]).width < home[0].width);
            AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, 0.5, 4.5) == DVZ_OK);
            _ga_frame(figure);
            _ga_frame(figure);
            for (uint32_t i = 0; i < 3; i++)
                AT(_ga_rect_eq(_ga_plot(panels[i]), home[i]));
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * External navigation updates the domains directly, without a panzoom controller.
 * Moving ticks across either end of a shared cell must leave its neighbours in place.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_grid_external_navigation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 900, 300, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 3);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[3] = {0};
    DvzRect home[3] = {0};
    AT(dvz_panel_set_navigation_reserve(NULL, true) == DVZ_ERROR);
    for (uint32_t i = 0; i < 3; i++)
    {
        panels[i] = _ga_panel(grid, 0, i, -6.35, 6.35, NULL, NULL);
        AT(dvz_panel_set_domain(panels[i], DVZ_DIM_X, -5.5, 5.5) == DVZ_OK);
        AT(dvz_panel_set_navigation_reserve(panels[i], true) == DVZ_OK);
    }
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 3; i++)
        home[i] = _ga_plot(panels[i]);
    for (uint32_t i = 1; i <= 40; i++)
    {
        const double delta = 0.6 * i;
        AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, -5.5 - delta, 5.5 - delta) == DVZ_OK);
        AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, -6.35 + delta, 6.35 + delta) == DVZ_OK);
        _ga_frame(figure);
        for (uint32_t j = 0; j < 3; j++)
            AT(_ga_rect_eq(_ga_plot(panels[j]), home[j]));
    }
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 1000, 1012) == DVZ_OK);
    _ga_frame(figure);
    AT(_ga_plot(panels[0]).width < home[0].width);
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, -5.5, 5.5) == DVZ_OK);
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, -6.35, 6.35) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(_ga_rect_eq(_ga_plot(panels[0]), home[0]));
    AT(dvz_figure_resize(figure, 1200, 400) == DVZ_OK);
    _ga_frame(figure);
    AT(_ga_plot(panels[0]).width > home[0].width);
    // A unit interval gains a signed fractional tick during an ordinary drag.
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, 0.0, 1.0) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    home[0] = _ga_plot(panels[0]);
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_X, -0.5, 0.5) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(_ga_rect_eq(_ga_plot(panels[0]), home[0]));
    AT(dvz_panel_set_navigation_reserve(panels[0], false) == DVZ_OK);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Parse one complete numeric label.
 *
 * @param label the label
 * @param out output value
 * @return whether the whole label is a number
 */
static bool _ga_label_value(const char* label, double* out)
{
    ANN(label);
    ANN(out);
    char* end = NULL;
    *out = strtod(label, &end);
    return end != label && *end == '\0';
}



/**
 * Return whether one axis shows at least two numeric tick labels that state their tick values,
 * once the offset text is added.
 *
 * @param axis the axis, with its text laid out
 * @return whether the labels are readable and truthful
 */
static bool _ga_labels_true(const DvzAxis* axis)
{
    ANN(axis);
    double offset = 0.0;
    for (uint32_t i = 0; i < axis->text_count; i++)
        if (!axis->text_tick_valid[i] && strcmp(axis->text_labels[i], axis->label) != 0 &&
            !_ga_label_value(axis->text_labels[i], &offset))
            return false;
    uint32_t count = 0;
    for (uint32_t i = 0; i < axis->text_count; i++)
    {
        if (!axis->text_tick_valid[i])
            continue;
        double value = 0.0;
        if (!_ga_label_value(axis->text_labels[i], &value) ||
            fabs(offset + value - axis->text_tick_values[i]) > 1e-6)
            return false;
        count++;
    }
    return count >= 2;
}



/**
 * Return whether every plot rectangle equals its home rectangle.
 *
 * @param panels the panels
 * @param home the home plot rectangles
 * @param count number of panels
 * @return whether no plot moved
 */
static bool _ga_all_home(DvzPanel* const* panels, const DvzRect* home, uint32_t count)
{
    ANN(panels);
    ANN(home);
    for (uint32_t i = 0; i < count; i++)
        if (!_ga_rect_eq(_ga_plot(panels[i]), home[i]))
            return false;
    return true;
}



/**
 * Set one domain of a panel to its home interval scaled about the centre.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param home home minimum and maximum
 * @param scale visible fraction of the home interval, 1 for exactly home
 * @return whether the domain was accepted
 */
static bool _ga_zoom_domain(DvzPanel* panel, DvzDim dim, const double home[2], double scale)
{
    const double mid = 0.5 * (home[0] + home[1]);
    const double half = 0.5 * scale * (home[1] - home[0]);
    const double lo = scale == 1.0 ? home[0] : mid - half;
    const double hi = scale == 1.0 ? home[1] : mid + half;
    return dvz_panel_set_domain(panel, dim, lo, hi) == DVZ_OK;
}



/**
 * Linked external zoom over shared siblings moves no plot and keeps readable labels, although the
 * host applies the same tick settings again on each step.
 */
static int test_grid_hold_shared_zoom(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xs[2] = {0.1169, 1.0188};
    const double ys[2] = {0.2222, 1.0043};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 3);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[6] = {0};
    DvzRect home[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        panels[i] = _ga_panel(grid, i / 3, i % 3, ys[0], ys[1], NULL, NULL);
        AT(_ga_zoom_domain(panels[i], DVZ_DIM_X, xs, 1.0));
        AT(dvz_panel_set_navigation_reserve(panels[i], true) == DVZ_OK);
    }
    _ga_frame(figure);
    _ga_frame(figure);
    for (uint32_t i = 0; i < 6; i++)
        home[i] = _ga_plot(panels[i]);

    const DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    for (int32_t step = 1; step <= 24; step++)
    {
        const int32_t depth = step <= 12 ? step : 24 - step;
        const double scale = depth == 0 ? 1.0 : pow(0.887, depth);
        for (uint32_t i = 0; i < 6; i++)
        {
            AT(_ga_zoom_domain(panels[i], DVZ_DIM_X, xs, scale));
            AT(_ga_zoom_domain(panels[i], DVZ_DIM_Y, ys, scale));
            for (uint32_t d = 0; d < 2; d++)
            {
                DvzAxis* axis = dvz_panel_axis(panels[i], d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
                AT(dvz_axis_clear_ticks(axis) == DVZ_OK);
                AT(dvz_axis_set_tick_policy(axis, &policy) == DVZ_OK);
            }
        }
        // The second frame would let an idle band shrink.
        for (uint32_t frame = 0; frame < 2; frame++)
        {
            _ga_frame(figure);
            AT(_ga_all_home(panels, home, 6));
            for (uint32_t i = 0; i < 6; i++)
            {
                AT(_ga_labels_true(dvz_panel_axis(panels[i], DVZ_DIM_X)));
                AT(_ga_labels_true(dvz_panel_axis(panels[i], DVZ_DIM_Y)));
            }
        }
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Zooming across zero brings signed fractions without moving the panel or its still sibling,
 * with a native panzoom and with external domains.
 */
static int test_grid_hold_signed_fractions(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xs[2] = {-3.0, 4.0};
    const double ys[2] = {-4.0, 3.0};
    for (uint32_t native = 0; native < 2; native++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[2] = {
            _ga_panel(grid, 0, 0, ys[0], ys[1], NULL, NULL),
            _ga_panel(grid, 0, 1, 0.0, 6.0, NULL, NULL)};
        AT(_ga_zoom_domain(panels[0], DVZ_DIM_X, xs, 1.0));
        DvzPanzoom* pz = NULL;
        if (native)
        {
            DvzController* controller = dvz_panzoom(scene, NULL);
            AT(dvz_panel_bind_controller(panels[0], controller, DVZ_DIM_MASK_XY) == DVZ_OK);
            pz = dvz_controller_panzoom(controller);
        }
        else
            AT(dvz_panel_set_navigation_reserve(panels[0], true) == DVZ_OK);
        for (uint32_t i = 0; i < 3; i++)
            _ga_frame(figure);
        const DvzRect home[2] = {_ga_plot(panels[0]), _ga_plot(panels[1])};

        for (int32_t step = 1; step <= 24; step++)
        {
            const int32_t depth = step <= 12 ? step : 24 - step;
            const double scale = depth == 0 ? 1.0 : pow(0.887, depth);
            if (native)
            {
                const float zoom = (float)(1.0 / scale);
                AT(dvz_panzoom_zoom(pz, (vec2){zoom, zoom}) == DVZ_OK);
            }
            else
            {
                AT(_ga_zoom_domain(panels[0], DVZ_DIM_X, xs, scale));
                AT(_ga_zoom_domain(panels[0], DVZ_DIM_Y, ys, scale));
            }
            for (uint32_t frame = 0; frame < 2; frame++)
            {
                _ga_frame(figure);
                AT(_ga_all_home(panels, home, 2));
                AT(_ga_labels_true(dvz_panel_axis(panels[0], DVZ_DIM_X)));
                AT(_ga_labels_true(dvz_panel_axis(panels[0], DVZ_DIM_Y)));
            }
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Labels that no step can fit grow the bands at once. The space stays until a layout edit, a
 * resize or the home view releases it.
 */
static int test_grid_hold_overflow_release(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[2] = {
        _ga_panel(grid, 0, 0, 0.0, 60.0, NULL, NULL),
        _ga_panel(grid, 0, 1, 0.0, 60.0, NULL, NULL)};
    for (uint32_t i = 0; i < 2; i++)
        AT(dvz_panel_set_navigation_reserve(panels[i], true) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    const DvzRect home[2] = {_ga_plot(panels[0]), _ga_plot(panels[1])};
    const float band = home[0].x - _ga_outer(panels[0]).x;

    for (uint32_t release = 0; release < 3; release++)
    {
        // Every step with two visible ticks needs four-decimal labels.
        AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 0.6118, 0.6128) == DVZ_OK);
        _ga_frame(figure);
        const DvzRect wide = _ga_plot(panels[0]);
        AT(wide.x > home[0].x + 5.0f);
        AT(wide.width < home[0].width);
        AT((dvz_panel_layout_flags(panels[0]) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) == 0);
        AT(_ga_labels_true(dvz_panel_axis(panels[0], DVZ_DIM_Y)));

        // Narrow labels away from home keep the space, also once the view is idle.
        AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 10.0, 60.0) == DVZ_OK);
        for (uint32_t frame = 0; frame < 4; frame++)
        {
            _ga_frame(figure);
            AT(_ga_rect_eq(_ga_plot(panels[0]), wide));
            AT((dvz_panel_layout_flags(panels[0]) & DVZ_PANEL_LAYOUT_SHRINK_PENDING) == 0);
        }

        if (release == 1)
            AT(dvz_grid_set_gutter(grid, 10.0f, 10.0f) == DVZ_OK);
        if (release == 2)
            AT(dvz_figure_resize(figure, 900, 450) == DVZ_OK);
        if (release > 0)
        {
            _ga_frame(figure);
            _ga_frame(figure);
            AT(_ga_eq(_ga_plot(panels[0]).x - _ga_outer(panels[0]).x, band));
            AT(dvz_grid_set_gutter(grid, 0.0f, 0.0f) == DVZ_OK);
            AT(dvz_figure_resize(figure, 800, 400) == DVZ_OK);
        }
        AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 0.0, 60.0) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        AT(_ga_all_home(panels, home, 2));
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Zooming between explicit ticks, so that none is visible, moves no plot.
 */
static int test_grid_hold_no_visible_tick(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double values[] = {1.0, 2.0, 3.0, 4.0};
    const char* labels[] = {"1", "2", "3", "4"};
    const double xs[2] = {0.5, 4.5};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[2] = {0};
    for (uint32_t i = 0; i < 2; i++)
    {
        panels[i] = _ga_panel(grid, 0, i, 0.0, 6.0, NULL, NULL);
        AT(_ga_zoom_domain(panels[i], DVZ_DIM_X, xs, 1.0));
        AT(_ga_ticks(dvz_panel_axis(panels[i], DVZ_DIM_X), values, labels, 4));
        AT(dvz_panel_set_navigation_reserve(panels[i], true) == DVZ_OK);
    }
    _ga_frame(figure);
    _ga_frame(figure);
    const DvzRect home[2] = {_ga_plot(panels[0]), _ga_plot(panels[1])};
    // The deepest zoom shows 2.04 to 2.96.
    const double scales[] = {0.6, 0.23, 0.6, 1.0};
    for (uint32_t step = 0; step < 4; step++)
    {
        for (uint32_t i = 0; i < 2; i++)
        {
            AT(_ga_zoom_domain(panels[i], DVZ_DIM_X, xs, scales[step]));
            AT(_ga_ticks(dvz_panel_axis(panels[i], DVZ_DIM_X), values, labels, 4));
        }
        for (uint32_t frame = 0; frame < 2; frame++)
        {
            _ga_frame(figure);
            AT(_ga_all_home(panels, home, 2));
        }
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Log tick labels feed the bands: wider labels grow at once, narrower ones shrink when idle.
 */
static int test_grid_align_log_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* a = _ga_panel(grid, 0, 0, 1.0, 10.0, NULL, NULL);
    DvzPanel* b = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzAxisScaleDesc scale = dvz_axis_scale_desc();
    scale.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_scale(a, DVZ_DIM_Y, &scale) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    DvzPanelReserve narrow = {0};
    AT(dvz_panel_natural_reserve(a, &narrow, NULL));
    float band_narrow = _ga_plot(a).x - _ga_outer(a).x;
    DvzRect b_narrow = _ga_plot(b);
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_SHRINK_PENDING) == 0);

    // A wide log range has wider labels (10⁻⁷ instead of 10): the band grows in the same frame,
    // while the view moves.
    AT(dvz_panel_set_domain(a, DVZ_DIM_Y, 1e-7, 1e7) == DVZ_OK);
    _ga_frame(figure);
    DvzPanelReserve wide = {0};
    AT(dvz_panel_natural_reserve(a, &wide, NULL));
    AT(wide.left_px > narrow.left_px + 2.0f);
    float band_wide = _ga_plot(a).x - _ga_outer(a).x;
    AT(band_wide >= wide.left_px - GA_EPS);
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW) == 0);
    // The plots stay equal: the other column gives up the same width.
    AT(_ga_eq(_ga_plot(a).width, _ga_plot(b).width));
    AT(_ga_plot(b).width < b_narrow.width);

    // Back to the narrow range while the view moves: the band waits.
    AT(dvz_panel_set_domain(a, DVZ_DIM_Y, 1.0, 10.0) == DVZ_OK);
    _ga_frame(figure);
    AT(_ga_eq(_ga_plot(a).x - _ga_outer(a).x, band_wide));
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_SHRINK_PENDING) != 0);
    // The next frame with an unchanged view shrinks it to the content.
    _ga_frame(figure);
    AT(_ga_eq(_ga_plot(a).x - _ga_outer(a).x, band_narrow));
    AT((dvz_panel_layout_flags(a) & DVZ_PANEL_LAYOUT_SHRINK_PENDING) == 0);
    AT(_ga_rect_eq(_ga_plot(b), b_narrow));

    // Symlog labels are measured too.
    scale.kind = DVZ_AXIS_SCALE_SYMLOG;
    AT(dvz_panel_set_scale(a, DVZ_DIM_Y, &scale) == DVZ_OK);
    AT(dvz_panel_set_domain(a, DVZ_DIM_Y, -1e6, 1e6) == DVZ_OK);
    _ga_frame(figure);
    DvzPanelReserve sym = {0};
    AT(dvz_panel_natural_reserve(a, &sym, NULL));
    AT(sym.left_px > narrow.left_px);
    AT(_ga_plot(a).x - _ga_outer(a).x >= sym.left_px - GA_EPS);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Repeated frames are stable and a 1 px resize sweep settles without oscillation.
 */
static int test_grid_align_resize_stable(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 600, 450, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
    AT(dvz_grid_set_gutter(grid, 8.0f, 8.0f) == DVZ_OK);
    AT(dvz_grid_set_margins(grid, &(DvzPanelReserve){6.0f, 6.0f, 6.0f, 6.0f}) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[4] = {
        _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, "a"),
        _ga_panel(grid, 0, 1, -50000.0, 50000.0, NULL, NULL),
        _ga_panel(grid, 1, 0, 0.0, 123.0, "x", "c"),
        _ga_panel(grid, 1, 1, 0.0, 1.0, "x", NULL),
    };

    _ga_frame(figure);
    DvzRect first[4] = {0};
    for (uint32_t i = 0; i < 4; i++)
        first[i] = _ga_plot(panels[i]);
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        _ga_frame(figure);
        for (uint32_t i = 0; i < 4; i++)
            AT(_ga_rect_eq(_ga_plot(panels[i]), first[i]));
    }

    for (uint32_t w = 560; w <= 640; w++)
    {
        AT(dvz_figure_resize(figure, w, 450) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        DvzRect settled[4] = {0};
        for (uint32_t i = 0; i < 4; i++)
            settled[i] = _ga_plot(panels[i]);
        // A further frame at the same size changes nothing.
        _ga_frame(figure);
        for (uint32_t i = 0; i < 4; i++)
            AT(_ga_rect_eq(_ga_plot(panels[i]), settled[i]));
        AT(_ga_eq(settled[0].x, settled[2].x));
        AT(_ga_eq(settled[1].x, settled[3].x));
        AT(_ga_eq(settled[0].y, settled[1].y));
        AT(_ga_eq(settled[0].width, settled[1].width));
        for (uint32_t i = 0; i < 4; i++)
            AT((dvz_panel_layout_flags(panels[i]) &
                (DVZ_PANEL_LAYOUT_SHRINK_PENDING | DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW)) == 0);
    }

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Full emission, queries and the inverse mapping all see the final aligned plot rectangles.
 */
static int test_grid_align_emit_consistency(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[4] = {
        _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL),
        _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL),
        _ga_panel(grid, 1, 0, 0.0, 1.0, "x", NULL),
        _ga_panel(grid, 1, 1, 0.0, 1.0, "x", NULL),
    };
    AT(_ga_ticks(dvz_panel_axis(panels[2], DVZ_DIM_Y), GA_WIDE_VALUES, GA_WIDE_LABELS, 3));

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report_storage = {0};
    dvz_diagnostic_report_init(&report_storage);
    DvzDiagnosticReport* report = &report_storage;
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.target_width = 640;
    config.target_height = 480;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, report, &config);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);

    DvzRect plots[4] = {0};
    for (uint32_t i = 0; i < 4; i++)
        plots[i] = _ga_plot(panels[i]);
    AT(_ga_eq(plots[0].x, plots[2].x));
    AT((dvz_panel_layout_flags(panels[2]) & DVZ_PANEL_LAYOUT_ALIGNED) != 0);

    // The query path re-resolves layouts without a frame: it must keep the aligned rectangles.
    AT(_scene_figure_resolve_layouts(figure));
    for (uint32_t i = 0; i < 4; i++)
        AT(_ga_rect_eq(_ga_plot(panels[i]), plots[i]));

    // A second emission is a stable repeat frame.
    stream = _test_scene_emit_stream_ex(figure, &caps, report, &config);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    for (uint32_t i = 0; i < 4; i++)
        AT(_ga_rect_eq(_ga_plot(panels[i]), plots[i]));

    // Inverse mapping and data mapping use the same rectangle.
    for (uint32_t i = 0; i < 4; i++)
    {
        double px[2] = {plots[i].x + 0.25 * plots[i].width, plots[i].y + 0.5 * plots[i].height};
        double data[2] = {0};
        AT(dvz_panel_transform_point(
            panels[i], DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA, px, data));
        AT(fabs(data[0] - 2.5) < 1e-3);
        AT(fabs(data[1] - 0.5) < 1e-3);
        double back[2] = {0};
        AT(dvz_panel_data_to_position(panels[i], DVZ_PANEL_COORD_FIGURE_PX, data, back));
        AT(fabs(back[0] - px[0]) < 1e-3);
        AT(fabs(back[1] - px[1]) < 1e-3);
    }

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Return one axis spine segment in figure pixels, found by its unique colour.
 *
 * @param axis the axis
 * @param out output segment as x0, y0, x1, y1 in figure pixels
 * @return whether exactly one spine segment was found
 */
static bool _ga_spine_segment(DvzAxis* axis, float out[4])
{
    DvzVisualDataView positions = {0}, colors = {0};
    if (axis->visual == NULL || dvz_visual_data(axis->visual, "position", &positions) != 0 ||
        dvz_visual_data(axis->visual, "color", &colors) != 0)
        return false;
    const float* pos = (const float*)positions.data;
    const uint8_t* col = (const uint8_t*)colors.data;
    DvzRect outer = _ga_outer(axis->panel);
    uint32_t found = 0;
    for (uint32_t i = 0; i + 1 < positions.item_count; i += 2)
    {
        if (memcmp(&col[4 * i], axis->style.spine_color, 4) != 0)
            continue;
        for (uint32_t j = 0; j < 2; j++)
        {
            out[2 * j + 0] = outer.x + 0.5f * (pos[3 * (i + j) + 0] + 1.0f) * outer.width;
            out[2 * j + 1] = outer.y + 0.5f * (1.0f - pos[3 * (i + j) + 1]) * outer.height;
        }
        found++;
    }
    return found == 1;
}



/**
 * Check the spine geometry of one panel at one user scale.
 *
 * @param user_scale figure user scale
 * @param align whether the panel sits in an aligned grid
 * @return 0 on success
 */
static int _ga_spine_outside(float user_scale, bool align)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    figure->user_scale = user_scale;
    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    AT(dvz_grid_set_align(grid, align ? DVZ_GRID_ALIGN_RESERVES : DVZ_GRID_ALIGN_NONE) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 0.3, "x", "y");
    DvzAxis* axes[2] = {dvz_panel_axis(panel, DVZ_DIM_X), dvz_panel_axis(panel, DVZ_DIM_Y)};
    const float widths[2] = {1.1f, 3.0f};
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzAxisStyle style = axes[i]->style;
        style.spine_width = widths[i];
        style.spine_color[0] = (uint8_t)(11 + i);
        style.spine_color[1] = 22;
        style.spine_color[2] = 33;
        style.spine_color[3] = 255;
        AT(dvz_axis_set_style(axes[i], &style) == DVZ_OK);
    }
    _ga_frame(figure);
    DvzRect plot = _ga_plot(panel);
    float wx = widths[0] * user_scale, wy = widths[1] * user_scale;
    float xs[4] = {0}, ys[4] = {0};
    AT(_ga_spine_segment(axes[0], xs));
    AT(_ga_spine_segment(axes[1], ys));

    // The first covered spine pixel must border the last plot pixel, even for
    // fractional stroke widths. Check both orientations in framebuffer coordinates.
    float bottom = plot.y + plot.height;
    float xc = xs[1];
    float yc = ys[0];
    AT(_ga_eq(xs[1], xs[3]));
    AT(_ga_eq(ys[0], ys[2]));
    AT(_ga_eq(xc - 0.5f * roundf(wx), roundf(bottom)));
    AT(_ga_eq(yc + 0.5f * roundf(wy), roundf(plot.x)));
    // The y spine spans the plot height; the x spine runs from the y spine's outer edge to the
    // plot's right edge, closing the corner.
    AT(_ga_eq(fminf(ys[1], ys[3]), plot.y));
    AT(_ga_eq(fmaxf(ys[1], ys[3]), bottom));
    AT(_ga_eq(fminf(xs[0], xs[2]), yc - 0.5f * wy));
    AT(_ga_eq(fmaxf(xs[0], xs[2]), plot.x + plot.width));
    // The spines stay inside the panel, so the panel clip keeps them.
    DvzRect outer = _ga_outer(panel);
    AT(yc - 0.5f * wy >= outer.x - 1e-3f);
    AT(xc + 0.5f * wx <= outer.y + outer.height + 1e-3f);

    AT(dvz_figure_resize(figure, 513, 347) == DVZ_OK);
    _ga_frame(figure);
    plot = _ga_plot(panel);
    AT(_ga_spine_segment(axes[0], xs));
    AT(_ga_spine_segment(axes[1], ys));
    AT(_ga_eq(xs[1] - 0.5f * roundf(wx), roundf(plot.y + plot.height)));
    AT(_ga_eq(ys[0] + 0.5f * roundf(wy), roundf(plot.x)));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Spines sit just outside the plot with a closed corner, at user scale 1 and 2 (D26a T1).
 */
static int test_grid_align_spine_outside(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT(_ga_spine_outside(1.0f, false) == 0);
    AT(_ga_spine_outside(2.0f, false) == 0);
    AT(_ga_spine_outside(1.0f, true) == 0);
    AT(_ga_spine_outside(2.0f, true) == 0);
    return 0;
}



/**
 * Emit one frame of a figure through the frame-plan path.
 *
 * @param figure the figure
 * @param width target width
 * @param height target height
 * @return whether a stream was emitted
 */
static bool _ga_emit(DvzFigure* figure, uint32_t width, uint32_t height)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.target_width = width;
    config.target_height = height;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &config);
    bool ok = stream != NULL;
    _test_scene_stream_destroy(stream);
    return ok;
}



/**
 * A labelled guide line follows the final aligned plot rectangle in the first emitted frame.
 */
static int test_grid_align_guide_label_same_frame(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 1);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* top = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    DvzPanel* bottom = _ga_panel(grid, 1, 0, 0.0, 1.0, "x", NULL);
    AT(_ga_ticks(dvz_panel_axis(top, DVZ_DIM_Y), GA_WIDE_VALUES, GA_WIDE_LABELS, 3));
    DvzGuideLineDesc desc = dvz_guide_line_desc();
    desc.orientation = DVZ_GUIDE_ORIENTATION_HORIZONTAL;
    desc.value = 0.25;
    desc.label = "threshold";
    DvzGuideLine* guide = dvz_guide_line(bottom, &desc);
    ANN(guide);

    // One emission: the wide top labels widen the shared left band in this very frame.
    AT(_ga_emit(figure, 640, 480));
    ANN(guide->label);
    DvzRect plot = _ga_plot(bottom), outer = _ga_outer(bottom);
    AT(plot.x - outer.x > 60.0f);
    double expected_x = (double)(plot.x - outer.x) + 0.5 * (double)plot.width;
    double expected_y = (double)(plot.y - outer.y) + 0.75 * (double)plot.height;
    log_debug(
        "guide label %.2f %.2f, expected %.2f %.2f", guide->label->placement.position[0],
        guide->label->placement.position[1], expected_x, expected_y);
    AT(fabs(guide->label->placement.position[0] - expected_x) < 1e-3);
    AT(fabs(guide->label->placement.position[1] - expected_y) < 1e-3);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * An attached colour bar's band is measured with its font and keeps aligned plots equal.
 */
static int test_grid_align_colorbar_band(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 900, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_gutter(grid, 10.0f, 10.0f) == DVZ_OK);
    DvzPanel* a = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    DvzPanel* b = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    ANN(scale);
    AT(dvz_scale_set_domain(scale, 0.0, 1.0) == DVZ_OK);
    DvzColorbar* colorbar = dvz_colorbar(b, scale, NULL);
    ANN(colorbar);
    // Wide glyphs: the character-count estimate is well below the drawn width.
    static const double values[2] = {0.0, 1.0};
    static const char* const labels[2] = {"WWWWWWWWWWWWWWWWWWWW", "0"};
    DvzColorbarTicks ticks = dvz_colorbar_ticks();
    ticks.count = 2;
    ticks.values = values;
    ticks.labels = labels;
    AT(dvz_colorbar_set_ticks(colorbar, &ticks) == DVZ_OK);

    // Control: the non-aligned reserve uses the estimate.
    _ga_frame(figure);
    float estimate = b->colorbar_reserve.right_px;
    AT(estimate > 0.0f);

    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    _ga_frame(figure);
    AT(colorbar->text_visual != NULL);
    float measured_w = 0.0f, measured_h = 0.0f;
    // 12 px is the colour-bar tick text size used to draw and to reserve.
    AT(_text_visual_measure(
        figure, colorbar->text_visual, labels[0], 12.0f, 12.0f, &measured_w, &measured_h));
    AT(measured_w > 0.60f * 12.0f * 20.0f + 20.0f);
    float measured = b->colorbar_reserve.right_px;
    AT(_ga_eq(measured - estimate, measured_w - 0.60f * 12.0f * 20.0f));

    DvzPanelReserve nb = {0};
    AT(dvz_panel_natural_reserve(b, &nb, NULL));
    AT(nb.right_px >= measured - GA_EPS);
    DvzRect ra = _ga_plot(a), rb = _ga_plot(b), ob = _ga_outer(b);
    AT(_ga_eq(ra.width, rb.width));
    AT(_ga_eq(ra.height, rb.height));
    AT((ob.x + ob.width) - (rb.x + rb.width) >= measured - GA_EPS);

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Return the visible major ticks of one axis and their smallest spacing in plot pixels.
 *
 * @param panel the panel
 * @param axis the axis
 * @param out_values output visible tick values, DVZ_SCENE_MAX_AXIS_TICKS entries, or NULL
 * @param out_min_spacing output smallest spacing between neighbouring visible ticks in pixels
 * @return the visible tick count
 */
static uint32_t
_ga_visible_ticks(DvzPanel* panel, DvzAxis* axis, double* out_values, float* out_min_spacing)
{
    *out_min_spacing = INFINITY;
    double vmin = 0.0, vmax = 0.0;
    if (!dvz_panel_visible_domain(panel, axis->dim, &vmin, &vmax))
        return 0;
    double lo = fmin(vmin, vmax), hi = fmax(vmin, vmax);
    DvzRect plot = _ga_plot(panel);
    float length = axis->dim == DVZ_DIM_X ? plot.width : plot.height;
    double eps = 1e-9 * (hi - lo);
    uint32_t n = 0;
    double prev = NAN;
    for (uint32_t i = 0; i < axis->tick_count; i++)
    {
        double v = axis->ticks[i];
        if (v < lo - eps || v > hi + eps)
            continue;
        if (!isnan(prev))
            *out_min_spacing =
                fminf(*out_min_spacing, (float)(fabs(v - prev) / (hi - lo)) * length);
        prev = v;
        if (out_values != NULL && n < DVZ_SCENE_MAX_AXIS_TICKS)
            out_values[n] = v;
        n++;
    }
    return n;
}



/**
 * Return the visible ticks of the automatic linear rule before the tick-space cap.
 *
 * The target is the larger of `target_count` and the panel length over `min_pixel_spacing` plus
 * one; the step is the nearest 1/2/5 step to the range over the target minus one.
 *
 * @param panel the panel
 * @param axis the axis
 * @param out_values output visible tick values, DVZ_SCENE_MAX_AXIS_TICKS entries
 * @return the visible tick count
 */
static uint32_t _ga_reference_ticks(DvzPanel* panel, DvzAxis* axis, double* out_values)
{
    float px = 0, py = 0, pw = 0, ph = 0;
    _scene_panel_pixel_rect(panel, &px, &py, &pw, &ph);
    float span = axis->dim == DVZ_DIM_X ? pw : ph;
    uint32_t target = axis->tick_policy.target_count;
    uint32_t pixel_target = (uint32_t)floorf(span / axis->tick_policy.min_pixel_spacing) + 1;
    target = pixel_target > target ? pixel_target : target;
    double vmin = 0.0, vmax = 0.0;
    if (!dvz_panel_visible_domain(panel, axis->dim, &vmin, &vmax))
        return 0;
    double lo = fmin(vmin, vmax), hi = fmax(vmin, vmax);
    double raw = (hi - lo) / (double)(target - 1);
    double exponent = floor(log10(raw));
    double fraction = raw / pow(10.0, exponent);
    double nice = fraction < 1.5 ? 1.0 : fraction < 3.0 ? 2.0 : fraction < 7.0 ? 5.0 : 10.0;
    double step = nice * pow(10.0, exponent);
    uint32_t n = 0;
    double eps = 1e-9 * (hi - lo);
    for (double k = ceil((lo - eps) / step); k * step <= hi + eps; k += 1.0)
        if (n < DVZ_SCENE_MAX_AXIS_TICKS)
            out_values[n++] = k * step;
    return n;
}



/**
 * Return the Matplotlib tick space of one axis on its current plot.
 *
 * @param panel the panel
 * @param axis the axis
 * @return plot length over three (X) or two (Y) tick-label font sizes, at least one
 */
static uint32_t _ga_tick_space(DvzPanel* panel, DvzAxis* axis)
{
    DvzRect plot = _ga_plot(panel);
    float length = axis->dim == DVZ_DIM_X ? plot.width : plot.height;
    float size = axis->style.tick_size_px * (axis->dim == DVZ_DIM_X ? 3.0f : 2.0f);
    float space = floorf(length / size);
    return space < 1.0f ? 1u : (uint32_t)space;
}



/**
 * Short plots in an aligned column keep legible automatic ticks; normal plots are unchanged.
 *
 * A three-row constrained grid, as in a Matplotlib `subplots(3, 1)` figure: on short plots the
 * automatic ticks span at most the Matplotlib tick space (plot length over two tick-label sizes on
 * Y, three on X), so neighbouring labels have room; on normal plots the ticks equal the rule
 * before the cap. The layout settles in the first frames and stays still; resizing regenerates
 * the ticks both ways.
 */
static int test_grid_align_short_axis_tick_space(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 320, 300, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 3, 1);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        panels[i] = _ga_panel(grid, i, 0, 0.0, 1.0, "x-label", "y-label");
        (void)dvz_panel_set_domain(panels[i], DVZ_DIM_X, 1.0, 2.0);
    }
    const uint32_t heights[5] = {300, 1200, 220, 300, 1200};
    double first_short[3][DVZ_SCENE_MAX_AXIS_TICKS] = {{0}};
    uint32_t first_short_n[3] = {0};
    for (uint32_t h = 0; h < 5; h++)
    {
        AT(dvz_figure_resize(figure, 320, heights[h]) == DVZ_OK);
        DvzRect rects[3] = {{0}};
        double ticks[3][2][DVZ_SCENE_MAX_AXIS_TICKS] = {{{0}}};
        uint32_t counts[3][2] = {{0}};
        for (uint32_t f = 0; f < 8; f++)
        {
            _ga_frame(figure);
            for (uint32_t i = 0; i < 3; i++)
            {
                DvzRect r = _ga_plot(panels[i]);
                for (uint32_t d = 0; d < 2; d++)
                {
                    DvzAxis* axis = dvz_panel_axis(panels[i], d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
                    double values[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
                    float spacing = 0.0f;
                    uint32_t n = _ga_visible_ticks(panels[i], axis, values, &spacing);
                    // From the fourth frame on, the plots and ticks no longer change.
                    if (f >= 3)
                    {
                        AT(_ga_rect_eq(r, rects[i]));
                        AT(n == counts[i][d]);
                        AT(memcmp(values, ticks[i][d], n * sizeof(double)) == 0);
                    }
                    counts[i][d] = n;
                    memcpy(ticks[i][d], values, sizeof(values));
                }
                rects[i] = r;
            }
        }
        for (uint32_t i = 0; i < 3; i++)
        {
            // The plots never collapse: the bands do not grow with fewer ticks.
            AT(rects[i].height > 5.0f && rects[i].width > 100.0f);
            for (uint32_t d = 0; d < 2; d++)
            {
                DvzAxis* axis = dvz_panel_axis(panels[i], d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
                float spacing = 0.0f;
                uint32_t n = _ga_visible_ticks(panels[i], axis, NULL, &spacing);
                uint32_t space = _ga_tick_space(panels[i], axis);
                float label = axis->style.tick_size_px * (d == 0 ? 3.0f : 2.0f);
                double reference[DVZ_SCENE_MAX_AXIS_TICKS] = {0};
                uint32_t ref_n = _ga_reference_ticks(panels[i], axis, reference);
                log_info(
                    "short axes h %u panel %u %s: plot %.1f x %.1f, %u ticks (space %u, before "
                    "the cap %u), spacing %.1f px",
                    heights[h], i, d == 0 ? "x" : "y", rects[i].width, rects[i].height, n, space,
                    ref_n, spacing);
                // At least two ticks, at most the tick space plus one, a label size apart.
                AT(n >= 2);
                AT(n <= space + 1);
                AT(spacing >= label - 1e-3f || n == 2);
                // Where the cap cannot bind, the ticks are those of the rule before it.
                if (space >= 2 * (axis->tick_policy.target_count + 1))
                {
                    AT(n == ref_n);
                    for (uint32_t t = 0; t < n && t < ref_n; t++)
                        AT(fabs(ticks[i][d][t] - reference[t]) <= 1e-9);
                }
            }
        }
        // 300 px tall: the short plots of the defect, with at most three Y ticks.
        if (heights[h] == 300)
        {
            for (uint32_t i = 0; i < 3; i++)
            {
                AT(rects[i].height > 30.0f && rects[i].height < 60.0f);
                AT(counts[i][1] <= 3);
                if (first_short_n[i] == 0)
                {
                    first_short_n[i] = counts[i][1];
                    memcpy(first_short[i], ticks[i][1], sizeof(first_short[i]));
                }
                else
                {
                    // Back to the short size after a large one: the same ticks again.
                    AT(counts[i][1] == first_short_n[i]);
                    AT(memcmp(ticks[i][1], first_short[i], counts[i][1] * sizeof(double)) == 0);
                }
            }
        }
        if (heights[h] == 1200)
            for (uint32_t i = 0; i < 3; i++)
                AT(counts[i][1] >= 5);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Explicit ticks, explicit log tick counts and narrow X axes on short plots.
 *
 * Explicit ticks and labels are kept whatever the length; `log_numticks` keeps its requested
 * count. A 50 px wide X axis keeps its automatic ticks three label sizes apart, and a user scale
 * of 2 halves the tick space.
 */
static int test_grid_align_short_axis_explicit_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 480, 150, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 3);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
        panels[i] = _ga_panel(grid, 0, i, 0.0, 1.0, NULL, NULL);
    AT(dvz_grid_set_col_size(grid, 2, DVZ_GRID_SIZE_WEIGHT, 0.3f) == DVZ_OK);

    // Panel 0: explicit Y ticks and labels.
    static const double values[6] = {0.0, 0.2, 0.4, 0.6, 0.8, 1.0};
    static const char* const labels[6] = {"0", "a", "b", "c", "d", "1"};
    AT(_ga_ticks(dvz_panel_axis(panels[0], DVZ_DIM_Y), values, labels, 6));
    // Panel 1: a log Y axis with an explicit tick count.
    DvzAxisScaleDesc log_scale = dvz_axis_scale_desc();
    log_scale.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_domain(panels[1], DVZ_DIM_Y, 1.0, 1e6) == 0);
    AT(dvz_panel_set_scale(panels[1], DVZ_DIM_Y, &log_scale) == DVZ_OK);
    DvzAxis* log_axis = dvz_panel_axis(panels[1], DVZ_DIM_Y);
    DvzAxisTickPolicy policy = log_axis->tick_policy;
    policy.log_numticks = 7;
    AT(dvz_axis_set_tick_policy(log_axis, &policy) == DVZ_OK);
    for (uint32_t f = 0; f < 4; f++)
        _ga_frame(figure);

    DvzAxis* explicit_axis = dvz_panel_axis(panels[0], DVZ_DIM_Y);
    float spacing = 0.0f;
    AT(_ga_plot(panels[0]).height < 120.0f);
    AT(_ga_visible_ticks(panels[0], explicit_axis, NULL, &spacing) == 6);
    AT(explicit_axis->text_count >= 6);
    AT(strcmp(explicit_axis->text_labels[1], "a") == 0);
    // The seven decades of the requested count all show, as before.
    AT(_ga_visible_ticks(panels[1], log_axis, NULL, &spacing) == 7);

    // Panel 2: a narrow X axis.
    DvzAxis* narrow = dvz_panel_axis(panels[2], DVZ_DIM_X);
    DvzRect plot = _ga_plot(panels[2]);
    uint32_t n = _ga_visible_ticks(panels[2], narrow, NULL, &spacing);
    log_info("narrow x axis: plot width %.1f, %u ticks, spacing %.1f", plot.width, n, spacing);
    AT(plot.width > 33.0f && plot.width < 70.0f);
    AT(n >= 2 && n <= _ga_tick_space(panels[2], narrow) + 1);
    AT(spacing >= 3.0f * narrow->style.tick_size_px - 1e-3f);

    // User scale 2: labels twice as large, half the tick space on the same plot.
    DvzAxis* y0 = dvz_panel_axis(panels[2], DVZ_DIM_Y);
    uint32_t n1 = _ga_visible_ticks(panels[2], y0, NULL, &spacing);
    figure->user_scale = 2.0f;
    for (uint32_t f = 0; f < 4; f++)
        _ga_frame(figure);
    uint32_t n2 = _ga_visible_ticks(panels[2], y0, NULL, &spacing);
    log_info("user scale: y ticks %u at scale 1, %u at scale 2", n1, n2);
    AT(n2 >= 2 && n2 <= n1);
    AT(spacing >= 2.0f * 2.0f * y0->style.tick_size_px - 1e-3f || n2 == 2);
    figure->user_scale = 1.0f;

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Steps chosen to fit held bands keep to the tick space of short signed X axes.
 */
static int test_grid_hold_short_signed_x(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xs[2] = {-3.5, 3.5};
    uint32_t held = 0;
    for (uint32_t width = 340; width <= 480; width += 20)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, width, 240, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 6.0, NULL, NULL);
        (void)_ga_panel(grid, 0, 1, 0.0, 6.0, NULL, NULL);
        AT(_ga_zoom_domain(panel, DVZ_DIM_X, xs, 1.0));
        AT(dvz_panel_set_navigation_reserve(panel, true) == DVZ_OK);
        _ga_frame(figure);
        _ga_frame(figure);
        DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
        for (uint32_t step = 1; step <= 40; step++)
        {
            const double scale = pow(0.95, step);
            AT(_ga_zoom_domain(panel, DVZ_DIM_X, xs, scale));
            _ga_frame(figure);
            AT(_ga_labels_true(axis));
            // From four intervals on, a step within the tick space always shows two ticks.
            const uint32_t space = _ga_tick_space(panel, axis);
            if (space < 4)
                continue;
            AT(scale * (xs[1] - xs[0]) / axis->tick_lstep <= space * (1.0 + 1e-6));
            held += grid->held ? 1 : 0;
        }
        dvz_scene_destroy(scene);
    }
    AT(held > 0);
    return 0;
}



/**
 * Residual labels with a 2.5 step add up to their ticks while navigation holds the bands.
 */
static int test_grid_hold_offset_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 240, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 6.0, NULL, NULL);
    (void)_ga_panel(grid, 0, 1, 0.0, 6.0, NULL, NULL);
    AT(dvz_panel_set_navigation_reserve(panel, true) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 100002.5, 100012.5) == DVZ_OK);
    _ga_frame(figure);
    AT(grid->held);
    AT(_ga_labels_true(dvz_panel_axis(panel, DVZ_DIM_X)));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A panel with a single axis comes back home after an overflow: the slot of the unused dimension
 * is initialized during the first layout and is not navigation.
 */
static int test_grid_hold_single_axis_home(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panels[2] = {0};
    for (uint32_t i = 0; i < 2; i++)
    {
        panels[i] = dvz_grid_panel(grid, 0, i);
        AT(dvz_panel_set_domain(panels[i], DVZ_DIM_Y, 0.0, 60.0) == DVZ_OK);
        AT(dvz_panel_axis(panels[i], DVZ_DIM_Y) != NULL);
        AT(dvz_panel_set_navigation_reserve(panels[i], true) == DVZ_OK);
    }
    _ga_frame(figure);
    const uint64_t key = grid->layout_key;
    _ga_frame(figure);
    AT(!grid->held && grid->layout_key == key);
    const DvzRect home[2] = {_ga_plot(panels[0]), _ga_plot(panels[1])};

    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 0.6118, 0.6128) == DVZ_OK);
    _ga_frame(figure);
    AT(grid->held);
    AT(_ga_plot(panels[0]).x > home[0].x + 5.0f);
    AT(dvz_panel_set_domain(panels[0], DVZ_DIM_Y, 0.0, 60.0) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(!grid->held);
    AT(_ga_all_home(panels, home, 2));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Unit and datetime formatters edited in place from long to short labels release held bands.
 */
static int test_grid_hold_formatter_edits(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 900, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 60.0, NULL, NULL);
    (void)_ga_panel(grid, 0, 1, 0.0, 60.0, NULL, NULL);
    DvzAxis* x = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y = dvz_panel_axis(panel, DVZ_DIM_Y);

    DvzUnitLadder* wordy = dvz_unit_ladder_create(scene, "u");
    AT(dvz_unit_ladder_add(wordy, 1.0, "arbitrary units") == DVZ_OK);
    DvzUnitLadder* terse = dvz_unit_ladder_create(scene, "u");
    AT(dvz_unit_ladder_add(terse, 1.0, "u") == DVZ_OK);
    DvzUnits* units = dvz_units_create(scene);
    AT(dvz_units_set_ladder(units, wordy) == DVZ_OK);
    AT(dvz_axis_set_units(y, units) == DVZ_OK);

    const DvzTimestamp day = (DvzTimestamp)86400 * 1000000;
    const DvzTimestamp start = 19782 * day;
    DvzDateTimeFormat* format = dvz_datetime_format_create(scene);
    AT(dvz_datetime_format_rule(format, DVZ_TIME_INTERVAL_DAY, "%Y-%m-%d %H:%M:%S") == DVZ_OK);
    AT(dvz_axis_set_datetime(x, format) == DVZ_OK);
    AT(dvz_axis_set_datetime_range(x, 0.0, 14.0, start, start + 14 * day) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 14.0) == DVZ_OK);
    AT(dvz_panel_set_navigation_reserve(panel, true) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);

    // Pan away from home: the bands are held.
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 15.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 10.0, 70.0) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);
    AT(grid->held);
    const DvzRect wide = _ga_plot(panel);
    uint64_t key = grid->layout_key;

    AT(dvz_units_set_ladder(units, terse) == DVZ_OK);
    for (uint32_t i = 0; i < 3; i++)
        _ga_frame(figure);
    AT(grid->held && !grid->release && grid->layout_key != key);
    const DvzRect narrow = _ga_plot(panel);
    AT(narrow.x < wide.x - 5.0f);
    key = grid->layout_key;

    AT(dvz_datetime_format_rule(format, DVZ_TIME_INTERVAL_DAY, "%d") == DVZ_OK);
    for (uint32_t i = 0; i < 3; i++)
        _ga_frame(figure);
    AT(grid->held && !grid->release && grid->layout_key != key);
    const DvzRect last = _ga_plot(panel);
    AT(last.x + last.width > narrow.x + narrow.width + 5.0f);

    // Nothing else changed: the key is stable, then follows the fixed label and the mapping.
    key = grid->layout_key;
    _ga_frame(figure);
    AT(grid->layout_key == key);
    AT(dvz_units_set_fixed_label(units, "u") == DVZ_OK);
    _ga_frame(figure);
    AT(grid->layout_key != key);
    key = grid->layout_key;
    AT(dvz_axis_set_datetime_range(x, 0.0, 14.0, start, start + 28 * day) == DVZ_OK);
    _ga_frame(figure);
    AT(grid->layout_key != key);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Calendar settings are layout inputs. The view and revision of a calendar request are not.
 */
static int test_grid_calendar_layout_key(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 8.0) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzCalendarTickSpec spec = dvz_calendar_tick_spec();
    spec.formatter = DVZ_CALENDAR_CONCISE_DATE;
    DvzCalendarResolverInput input = {
        .data_limits = {19782, 19790},
        .view_limits = {19782, 19790},
        .pixel_extent = 700,
        .dpi = 100,
        .revision = 1,
        .coordinate_origin = 19782};
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _ga_frame(figure);
    uint64_t key = grid->layout_key;

    input.revision = 2;
    input.view_limits[1] = 19789;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _ga_frame(figure);
    AT(grid->layout_key == key);

    input.revision = 3;
    spec.show_offset = spec.show_offset ? 0 : 1;
    AT(dvz_axis_set_calendar(axis, &spec, &input) == DVZ_OK);
    _ga_frame(figure);
    AT(grid->layout_key != key);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Rotated numeric labels stay inside their panel during a native zoom and pan.
 */
static int test_grid_hold_native_rotated(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 700, 360, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, -4.0, 3.0, NULL, NULL);
    (void)_ga_panel(grid, 0, 1, 0.0, 6.0, NULL, NULL);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxisStyle style = axis->style;
    style.tick_label_angle = 0.5235988f;
    style.tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_LEFT;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    for (uint32_t i = 0; i < 3; i++)
        _ga_frame(figure);

    for (uint32_t step = 1; step <= 24; step++)
    {
        const float zoom = powf(1.13f, (float)(step <= 12 ? step : 24 - step));
        AT(dvz_panzoom_zoom(pz, (vec2){zoom, zoom}) == DVZ_OK);
        AT(dvz_panzoom_pan(pz, (vec2){0.03f * (float)step, 0.0f}) == DVZ_OK);
        _ga_frame(figure);
        AT(grid->held);
        AT(_ga_labels_true(axis));
        const float width = _ga_outer(panel).width;
        for (uint32_t i = 0; i < axis->text_count; i++)
        {
            if (!axis->text_box_valid[i])
                continue;
            AT(axis->text_boxes[i][0] >= -0.1f);
            AT(axis->text_boxes[i][0] + axis->text_boxes[i][2] <= width + 0.1f);
        }
        // An accepted plan also keeps its end labels inside the held bands.
        if (_axis_tick_labels_fit(axis, false))
        {
            float room = 0.0f, lo = 0.0f, hi = 0.0f;
            AT(_axis_label_room(axis, &room, &lo, &hi));
            AT(axis->rotated_overhang_lo_px <= lo + 0.1f);
            AT(axis->rotated_overhang_hi_px <= hi + 0.1f);
        }
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A reciprocal secondary axis spaces its ticks unevenly: accepted labels do not overlap.
 */
static int test_grid_hold_secondary_spacing(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 360, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 2);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 6.0, NULL, NULL);
    (void)_ga_panel(grid, 0, 1, 0.0, 6.0, NULL, NULL);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 4.0) == DVZ_OK);
    DvzAxisDesc desc = dvz_axis_desc();
    desc.dim = DVZ_DIM_X;
    desc.role = DVZ_AXIS_ROLE_SECONDARY;
    desc.convert.step_count = 1;
    desc.convert.steps[0].kind = DVZ_AXIS_CONVERT_RECIPROCAL;
    desc.convert.steps[0].p[0] = 100.0;
    DvzAxis* axis = dvz_panel_add_axis(panel, &desc);
    AT(axis != NULL);
    AT(dvz_panel_set_navigation_reserve(panel, true) == DVZ_OK);
    _ga_frame(figure);
    _ga_frame(figure);

    uint32_t accepted = 0;
    for (uint32_t step = 1; step <= 30; step++)
    {
        AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 4.0 + step) == DVZ_OK);
        _ga_frame(figure);
        AT(grid->held);
        if (!_axis_tick_labels_fit(axis, false))
            continue;
        accepted++;
        float previous[2] = {0};
        bool first = true;
        for (uint32_t i = 0; i < axis->text_count; i++)
        {
            if (!axis->text_tick_valid[i])
                continue;
            float width = 0.0f, height = 0.0f;
            const float size = axis->text_sizes[i];
            AT(_text_visual_measure(
                figure, axis->text_visual, axis->text_labels[i], size, size, &width, &height));
            const float lo = axis->text_positions[i][0] - axis->text_anchors[i][0] * width;
            // Ticks ascend in the secondary unit, in either direction on screen.
            AT(first || lo >= previous[1] - 1.0f || lo + width <= previous[0] + 1.0f);
            previous[0] = lo;
            previous[1] = lo + width;
            first = false;
        }
    }
    AT(accepted > 0);
    dvz_scene_destroy(scene);
    return 0;
}



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define GA_W 640
#define GA_H 480

/**
 * Build the GPU scene: a 2x2 grid whose bottom-left panel has very wide tick labels and whose
 * top-left panel has a y axis label, with red Y spines.
 *
 * @param scene the scene
 * @param align grid layout mode
 * @param out_panels output panels in row-major order
 * @return the figure
 */
static DvzFigure* _ga_gpu_figure(DvzScene* scene, DvzGridAlign align, DvzPanel* out_panels[4])
{
    DvzFigure* figure = dvz_figure(scene, GA_W, GA_H, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 2);
    (void)dvz_grid_set_gutter(grid, 12.0f, 12.0f);
    (void)dvz_grid_set_margins(grid, &(DvzPanelReserve){8.0f, 8.0f, 8.0f, 8.0f});
    (void)dvz_grid_set_align(grid, align);
    out_panels[0] = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, "amplitude (mV)");
    out_panels[1] = _ga_panel(grid, 0, 1, 0.0, 1.0, NULL, NULL);
    out_panels[2] = _ga_panel(grid, 1, 0, 0.0, 1.0, "time (s)", NULL);
    out_panels[3] = _ga_panel(grid, 1, 1, 0.0, 1.0, "time (s)", NULL);
    (void)_ga_ticks(dvz_panel_axis(out_panels[2], DVZ_DIM_Y), GA_WIDE_VALUES, GA_WIDE_LABELS, 3);
    for (uint32_t i = 0; i < 4; i++)
    {
        DvzAxis* axis = dvz_panel_axis(out_panels[i], DVZ_DIM_Y);
        DvzAxisStyle style = axis->style;
        style.spine_color[0] = 255;
        style.spine_color[1] = 0;
        style.spine_color[2] = 0;
        style.spine_color[3] = 255;
        style.spine_width = 2.0f;
        style.show_grid = false;
        (void)dvz_axis_set_style(axis, &style);
    }
    return figure;
}



/**
 * Return the first column of a red spine pixel on one image row.
 *
 * @param rgba captured pixels
 * @param y image row
 * @param x0 first column to scan
 * @param x1 last column to scan (exclusive)
 * @return column, or -1 when none
 */
static int _ga_red_column(const uint8_t* rgba, uint32_t y, uint32_t x0, uint32_t x1)
{
    for (uint32_t x = x0; x < x1 && x < GA_W; x++)
    {
        const uint8_t* p = &rgba[4 * (y * GA_W + x)];
        if (p[0] > 180 && p[1] < 80 && p[2] < 80)
            return (int)x;
    }
    return -1;
}



/**
 * Return whether a column range of one image band holds any dark text pixel.
 *
 * @param rgba captured pixels
 * @param x0 first column
 * @param x1 last column (exclusive)
 * @param y0 first row
 * @param y1 last row (exclusive)
 * @param background background pixel to compare with
 * @return whether a pixel differs from the background
 */
static bool _ga_has_ink(
    const uint8_t* rgba, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1,
    const uint8_t* background)
{
    for (uint32_t y = y0; y < y1 && y < GA_H; y++)
        for (uint32_t x = x0; x < x1 && x < GA_W; x++)
        {
            const uint8_t* p = &rgba[4 * (y * GA_W + x)];
            int d = abs((int)p[0] - background[0]) + abs((int)p[1] - background[1]) +
                    abs((int)p[2] - background[2]);
            if (d > 60)
                return true;
        }
    return false;
}



/**
 * Render one grid offscreen and capture its pixels.
 *
 * @param suite test context
 * @param align grid layout mode
 * @param name PNG file name for inspection
 * @param rgba output pixels
 * @param out_plots output plot rectangles
 * @param out_outer output panel rectangles
 * @return 1 on success, 0 when skipped, -1 on failure
 */
static int _ga_gpu_capture(
    TstContext* suite, DvzGridAlign align, const char* name, uint8_t* rgba, DvzRect out_plots[4],
    DvzRect out_outer[4])
{
    DvzScene* scene = dvz_scene();
    DvzPanel* panels[4] = {0};
    DvzFigure* figure = _ga_gpu_figure(scene, align, panels);
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, GA_W, GA_H);
    int rc = -1;
    if (view != NULL && dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(
            dvz_view_canvas(view), GA_W, GA_H, rgba, (DvzSize)GA_W * GA_H * 4) == 0)
    {
        rc = 1;
        for (uint32_t i = 0; i < 4; i++)
        {
            out_plots[i] = _ga_plot(panels[i]);
            out_outer[i] = _ga_outer(panels[i]);
        }
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
            log_info("grid align capture: %s", path);
    }
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Rendered Y spines line up per column and wide labels stay inside the canvas only when aligned.
 */
static int test_grid_align_gpu_spines(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t aligned[GA_W * GA_H * 4];
    static uint8_t legacy[GA_W * GA_H * 4];
    DvzRect pa[4] = {0}, pl[4] = {0}, oa[4] = {0}, ol[4] = {0};
    int rc =
        _ga_gpu_capture(suite, DVZ_GRID_ALIGN_RESERVES, "grid_align_aligned.png", aligned, pa, oa);
    if (rc == 0)
        return 0;
    AT(rc == 1);
    rc = _ga_gpu_capture(suite, DVZ_GRID_ALIGN_NONE, "grid_align_none.png", legacy, pl, ol);
    if (rc == 0)
        return 0;
    AT(rc == 1);

    // Pixel rows through the middle of the top and bottom plots of the left column.
    uint32_t top_y = (uint32_t)(pa[0].y + 0.5f * pa[0].height);
    uint32_t bottom_y = (uint32_t)(pa[2].y + 0.5f * pa[2].height);
    int top_x = _ga_red_column(aligned, top_y, 0, GA_W / 2);
    int bottom_x = _ga_red_column(aligned, bottom_y, 0, GA_W / 2);
    log_info("aligned spines: top %d bottom %d (plot x %.2f)", top_x, bottom_x, pa[0].x);
    AT(top_x >= 0);
    AT(bottom_x >= 0);
    AT(abs(top_x - bottom_x) <= 1);
    // The 2 px spine sits just left of the plot: no red column inside the plot.
    uint32_t inside = (uint32_t)roundf(pa[0].x);
    AT((uint32_t)top_x + 2 == inside);
    AT(_ga_red_column(aligned, top_y, inside - 1, inside) == (int)inside - 1);
    AT(_ga_red_column(aligned, top_y, inside, inside + 4) < 0);

    // Control: per-panel reserves put the two spines at different columns (the y label of the
    // top panel only widens its own band).
    uint32_t ltop_y = (uint32_t)(pl[0].y + 0.5f * pl[0].height);
    uint32_t lbottom_y = (uint32_t)(pl[2].y + 0.5f * pl[2].height);
    int ltop_x = _ga_red_column(legacy, ltop_y, 0, GA_W / 2);
    int lbottom_x = _ga_red_column(legacy, lbottom_y, 0, GA_W / 2);
    log_info("non-aligned spines: top %d bottom %d", ltop_x, lbottom_x);
    AT(ltop_x >= 0);
    AT(lbottom_x >= 0);
    AT(abs(ltop_x - lbottom_x) > 4);

    // Both layouts keep wide labels inside their panels: the aligned band keeps a clear pad
    // between the panel edge and the labels, and the non-aligned reserve fits the measured
    // tick-label column.
    const uint8_t* bg = &aligned[4 * (2 * GA_W + GA_W / 2)];
    uint32_t ax = (uint32_t)ceilf(oa[2].x), lx = (uint32_t)ceilf(ol[2].x);
    uint32_t y0 = (uint32_t)pa[2].y, y1 = (uint32_t)(pa[2].y + pa[2].height);
    AT(!_ga_has_ink(aligned, ax, ax + 3, y0, y1, bg));
    AT(_ga_has_ink(aligned, ax + 3, (uint32_t)pa[2].x, y0, y1, bg));
    AT(!_ga_has_ink(legacy, lx, lx + 2, (uint32_t)pl[2].y, (uint32_t)(pl[2].y + pl[2].height), bg));
    return 0;
}

/**
 * Render one figure offscreen twice and capture the settled frame.
 *
 * @param suite test context
 * @param scene the scene
 * @param figure the figure
 * @param width capture width
 * @param height capture height
 * @param name PNG file name for inspection
 * @param rgba output pixels
 * @return 1 on success, 0 when skipped, -1 on failure
 */
static int _ga_gpu_render(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, uint32_t width, uint32_t height,
    const char* name, uint8_t* rgba)
{
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, width, height);
    int rc = -1;
    if (view != NULL && dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(
            dvz_view_canvas(view), width, height, rgba, (DvzSize)width * height * 4) == 0)
    {
        rc = 1;
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
            log_info("grid align capture: %s", path);
    }
    dvz_app_destroy(app);
    return rc;
}



/**
 * Return one captured pixel.
 *
 * @param rgba captured pixels
 * @param width capture width
 * @param x column
 * @param y row
 * @return pixel pointer
 */
static const uint8_t* _ga_px(const uint8_t* rgba, uint32_t width, uint32_t x, uint32_t y)
{
    return &rgba[4 * ((size_t)y * width + x)];
}



#define GA_LINE_W 320
#define GA_LINE_H 240

/**
 * A data line on the y axis limit keeps its inside half visible next to the spine (D26a T2).
 */
static int test_grid_align_gpu_limit_line(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GA_LINE_W * GA_LINE_H * 4];
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GA_LINE_W, GA_LINE_H, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 0.3, NULL, NULL);
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxisStyle style = x_axis->style;
    style.spine_width = 2.0f;
    style.spine_color[0] = 0;
    style.spine_color[1] = 0;
    style.spine_color[2] = 255;
    style.spine_color[3] = 255;
    style.show_grid = false;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);

    // A 2 px orange line at y = 0, the bottom limit.
    vec3 position[2] = {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}};
    DvzColor color[2] = {dvz_color_rgba(255, 128, 0, 255), dvz_color_rgba(255, 128, 0, 255)};
    float width[2] = {2.0f, 2.0f};
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(dvz_visual_set_data(path, "position", position, 2) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", color, 2) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", width, 2) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    AT(dvz_panel_add_visual(panel, path, &attach) == DVZ_OK);

    int rc =
        _ga_gpu_render(suite, scene, figure, GA_LINE_W, GA_LINE_H, "grid_align_limit.png", rgba);
    DvzRect plot = _ga_plot(panel);
    dvz_scene_destroy(scene);
    if (rc == 0)
        return 0;
    AT(rc == 1);

    uint32_t x = (uint32_t)(plot.x + 0.5f * plot.width);
    uint32_t bottom = (uint32_t)floorf(plot.y + plot.height);
    uint32_t orange_rows = 0, blue_rows = 0;
    for (uint32_t y = bottom - 3; y < bottom; y++)
    {
        const uint8_t* p = _ga_px(rgba, GA_LINE_W, x, y);
        if (p[0] > 200 && p[1] > 70 && p[1] < 190 && p[2] < 90)
            orange_rows++;
    }
    for (uint32_t y = bottom; y < bottom + 3 && y < GA_LINE_H; y++)
    {
        const uint8_t* p = _ga_px(rgba, GA_LINE_W, x, y);
        if (p[2] > 180 && p[0] < 80 && p[1] < 80)
            blue_rows++;
    }
    log_info(
        "limit line: plot bottom %.2f, orange rows inside %u, blue spine rows below %u",
        plot.y + plot.height, orange_rows, blue_rows);
    AT(orange_rows >= 1);
    AT(blue_rows >= 1);
    return 0;
}



#define GA_EDGE_W 240
#define GA_EDGE_H 200

/**
 * With zero margins and no text, spines at the canvas edge stay drawn, corner closed (D26a T4).
 */
static int test_grid_align_gpu_edge_spines(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GA_EDGE_W * GA_EDGE_H * 4];
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GA_EDGE_W, GA_EDGE_H, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    AT(dvz_grid_set_margins(grid, &(DvzPanelReserve){0}) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* panel = _ga_panel(grid, 0, 0, 0.0, 1.0, NULL, NULL);
    AT(dvz_panel_set_padding(panel, &(DvzPanelReserve){0}) == DVZ_OK);
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = dvz_panel_axis(panel, d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
        DvzAxisStyle style = axis->style;
        style.show_tick_labels = false;
        style.show_grid = false;
        // Inward ticks take no band, so the band is the spine alone.
        style.major_tick_direction = DVZ_AXIS_TICK_DIRECTION_IN;
        style.minor_tick_direction = DVZ_AXIS_TICK_DIRECTION_IN;
        style.spine_width = 2.0f;
        style.spine_color[0] = 255;
        style.spine_color[1] = 0;
        style.spine_color[2] = 0;
        style.spine_color[3] = 255;
        AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
    }
    int rc =
        _ga_gpu_render(suite, scene, figure, GA_EDGE_W, GA_EDGE_H, "grid_align_edge.png", rgba);
    DvzRect plot = _ga_plot(panel);
    uint32_t fig_w = figure->width, fig_h = figure->height;
    dvz_scene_destroy(scene);
    if (rc == 0)
        return 0;
    AT(rc == 1);

    // The band is exactly the spine width, so the spines occupy the first columns and last rows.
    log_info(
        "edge spines: plot %.2f %.2f %.2f %.2f, figure %u x %u", plot.x, plot.y, plot.width,
        plot.height, fig_w, fig_h);
    AT(_ga_eq(plot.x, 2.0f));
    AT(_ga_eq(plot.y + plot.height, (float)GA_EDGE_H - 2.0f));
    uint32_t mid_y = GA_EDGE_H / 2, mid_x = GA_EDGE_W / 2;
    // Nothing red inside the plot: the spines do not cover it.
    const uint8_t* in_left = _ga_px(rgba, GA_EDGE_W, 2, mid_y);
    const uint8_t* in_bottom = _ga_px(rgba, GA_EDGE_W, mid_x, GA_EDGE_H - 3);
    AT(!(in_left[0] > 180 && in_left[1] < 80));
    AT(!(in_bottom[0] > 180 && in_bottom[1] < 80));
    for (uint32_t x = 0; x < 2; x++)
    {
        const uint8_t* p = _ga_px(rgba, GA_EDGE_W, x, mid_y);
        AT(p[0] > 180 && p[1] < 80 && p[2] < 80);
    }
    for (uint32_t y = GA_EDGE_H - 2; y < GA_EDGE_H; y++)
    {
        const uint8_t* p = _ga_px(rgba, GA_EDGE_W, mid_x, y);
        AT(p[0] > 180 && p[1] < 80 && p[2] < 80);
        // Closed corner: the bottom spine reaches under the left spine.
        const uint8_t* c = _ga_px(rgba, GA_EDGE_W, 0, y);
        AT(c[0] > 180 && c[1] < 80 && c[2] < 80);
    }
    return 0;
}


#define GA_TICK_W 600
#define GA_TICK_H 240

/**
 * Return whether one captured pixel is mostly one primary color.
 *
 * @param p the pixel
 * @param channel 0 red, 1 green, 2 blue
 * @return whether the channel dominates
 */
static bool _ga_primary(const uint8_t* p, uint32_t channel)
{
    for (uint32_t c = 0; c < 3; c++)
    {
        if (c == channel ? p[c] < 150 : p[c] > 110)
            return false;
    }
    return true;
}



/**
 * Count pixels of one primary color on one row or column segment.
 *
 * @param rgba captured pixels
 * @param horizontal whether to scan a row (true) or a column
 * @param line row or column index
 * @param from first index along the scan
 * @param to end index along the scan
 * @param channel 0 red, 1 green, 2 blue
 * @return matching pixel count
 */
static uint32_t _ga_count(
    const uint8_t* rgba, bool horizontal, int line, int from, int to, uint32_t channel)
{
    uint32_t count = 0;
    for (int k = from; k < to; k++)
    {
        int x = horizontal ? k : line;
        int y = horizontal ? line : k;
        if (x < 0 || y < 0 || x >= GA_TICK_W || y >= GA_TICK_H)
            continue;
        if (_ga_primary(_ga_px(rgba, GA_TICK_W, (uint32_t)x, (uint32_t)y), channel))
            count++;
    }
    return count;
}



/**
 * Rendered ticks point out, in or both ways on both axes, and outward ticks are not clipped.
 */
static int test_grid_align_gpu_tick_direction(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[GA_TICK_W * GA_TICK_H * 4];
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, GA_TICK_W, GA_TICK_H, 0);
    DvzGrid* grid = dvz_figure_grid(figure, 1, 3);
    // No outer margin: the band alone must make room for outward ticks.
    AT(dvz_grid_set_margins(grid, &(DvzPanelReserve){0}) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    const DvzAxisTickDirection dirs[3] = {
        DVZ_AXIS_TICK_DIRECTION_OUT, DVZ_AXIS_TICK_DIRECTION_IN, DVZ_AXIS_TICK_DIRECTION_INOUT};
    DvzPanel* panels[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        panels[i] = _ga_panel(grid, 0, i, 0.0, 10.0, NULL, NULL);
        AT(dvz_panel_set_padding(panels[i], &(DvzPanelReserve){0}) == DVZ_OK);
        for (uint32_t d = 0; d < 2; d++)
        {
            DvzAxis* axis = dvz_panel_axis(panels[i], d == 0 ? DVZ_DIM_X : DVZ_DIM_Y);
            DvzAxisStyle style = axis->style;
            style.show_tick_labels = false;
            style.show_grid = false;
            style.major_tick_direction = dirs[i];
            style.minor_tick_direction = dirs[i];
            style.major_tick_length = 10.0f;
            style.minor_tick_length = 4.0f;
            style.major_tick_width = 2.0f;
            style.minor_tick_width = 2.0f;
            const uint8_t major[4] = {255, 0, 0, 255};
            const uint8_t minor[4] = {0, 255, 0, 255};
            const uint8_t spine[4] = {0, 0, 255, 255};
            memcpy(style.major_tick_color, major, 4);
            memcpy(style.minor_tick_color, minor, 4);
            memcpy(style.spine_color, spine, 4);
            AT(dvz_axis_set_style(axis, &style) == DVZ_OK);
        }
    }
    int rc = _ga_gpu_render(
        suite, scene, figure, GA_TICK_W, GA_TICK_H, "grid_align_tick_direction.png", rgba);
    DvzRect plots[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
        plots[i] = _ga_plot(panels[i]);
    dvz_scene_destroy(scene);
    if (rc == 0)
        return 0;
    AT(rc == 1);

    // Outward and in-out ticks need the band: the shared bottom edge leaves 10 px below it.
    int bottom = (int)floorf(plots[0].y + plots[0].height + 0.5f);
    AT(GA_TICK_H - bottom >= 10);
    for (uint32_t i = 0; i < 3; i++)
    {
        int x0 = (int)ceilf(plots[i].x) + 3, x1 = (int)floorf(plots[i].x + plots[i].width) - 3;
        int left = (int)floorf(plots[i].x + 0.5f);
        int y0 = (int)ceilf(plots[i].y) + 3, y1 = bottom - 3;
        // Rows below the bottom edge (outside) and above it (inside).
        uint32_t out2 = _ga_count(rgba, true, bottom + 2, x0, x1, 0);
        uint32_t out7 = _ga_count(rgba, true, bottom + 7, x0, x1, 0);
        uint32_t out9 = _ga_count(rgba, true, bottom + 9, x0, x1, 0);
        uint32_t in2 = _ga_count(rgba, true, bottom - 3, x0, x1, 0);
        uint32_t in7 = _ga_count(rgba, true, bottom - 8, x0, x1, 0);
        uint32_t minor_out = _ga_count(rgba, true, bottom + 2, x0, x1, 1);
        uint32_t minor_out_far = _ga_count(rgba, true, bottom + 6, x0, x1, 1);
        uint32_t minor_in = _ga_count(rgba, true, bottom - 3, x0, x1, 1);
        // Columns left of the left edge (outside) and right of it (inside).
        uint32_t yout7 = _ga_count(rgba, false, left - 8, y0, y1, 0);
        uint32_t yin7 = _ga_count(rgba, false, left + 7, y0, y1, 0);
        uint32_t yminor_out = _ga_count(rgba, false, left - 3, y0, y1, 1);
        uint32_t yminor_in = _ga_count(rgba, false, left + 2, y0, y1, 1);
        log_info(
            "tick direction %u: x major out %u/%u/%u in %u/%u minor out %u/%u in %u; "
            "y major out %u in %u minor out %u in %u",
            i, out2, out7, out9, in2, in7, minor_out, minor_out_far, minor_in, yout7, yin7,
            yminor_out, yminor_in);
        if (dirs[i] == DVZ_AXIS_TICK_DIRECTION_OUT)
        {
            AT(out2 > 0 && out7 > 0 && out9 > 0);
            AT(in2 == 0 && in7 == 0);
            AT(minor_out > 0 && minor_out_far == 0 && minor_in == 0);
            AT(yout7 > 0 && yin7 == 0);
            AT(yminor_out > 0 && yminor_in == 0);
        }
        else if (dirs[i] == DVZ_AXIS_TICK_DIRECTION_IN)
        {
            AT(out2 == 0 && out7 == 0 && out9 == 0);
            AT(in2 > 0 && in7 > 0);
            AT(minor_out == 0 && minor_in > 0);
            AT(yout7 == 0 && yin7 > 0);
            AT(yminor_out == 0 && yminor_in > 0);
        }
        else
        {
            // Five pixels each side: 2 px out and 3 px in are covered, 7 and 8 px are not.
            AT(out2 > 0 && out7 == 0 && out9 == 0);
            AT(in2 > 0 && in7 == 0);
            // Two pixels each side for the 4 px minor ticks.
            AT(_ga_count(rgba, true, bottom + 1, x0, x1, 1) > 0);
            AT(_ga_count(rgba, true, bottom - 2, x0, x1, 1) > 0);
            AT(_ga_count(rgba, true, bottom + 3, x0, x1, 1) == 0);
            AT(_ga_count(rgba, true, bottom - 4, x0, x1, 1) == 0);
            AT(yout7 == 0 && yin7 == 0);
        }
    }
    return 0;
}

/**
 * Short plots render the same legible ticks at device scales 1 and 2.
 *
 * The layout and the tick choice are in logical pixels: the 3x1 short grid keeps the same plot
 * rectangles and the same ticks at both device scales. Captures are written for inspection.
 */
static int test_grid_align_gpu_short_axis_dpr(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[320 * 300 * 4 * 4];
    double ticks[2][3][DVZ_SCENE_MAX_AXIS_TICKS] = {{{0}}};
    uint32_t counts[2][3] = {{0}};
    DvzRect rects[2][3] = {{{0}}};
    for (uint32_t k = 0; k < 2; k++)
    {
        float device = k == 0 ? 1.0f : 2.0f;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 320, 300, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 3, 1);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            panels[i] = _ga_panel(grid, i, 0, 0.0, 1.0, "x-label", "y-label");
            (void)dvz_panel_set_domain(panels[i], DVZ_DIM_X, 1.0, 2.0);
        }
        DvzApp* app = dvz_app(scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            tst_skip(suite, "GPU app creation failed");
            return 0;
        }
        DvzView* view = dvz_view_offscreen(app, figure, 320, 300);
        uint32_t fw = (uint32_t)(320.0f * device), fh = (uint32_t)(300.0f * device);
        bool ok = view != NULL &&
                  (device == 1.0f || dvz_view_resize_scaled(view, 320, 300, device) == 0);
        for (uint32_t f = 0; ok && f < 4; f++)
            ok = dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY;
        ok = ok && dvz_canvas_capture_rgba_into(
                       dvz_view_canvas(view), fw, fh, rgba, (DvzSize)fw * fh * 4) == 0;
        char name[64] = {0};
        char path[TST_PATH_MAX] = {0};
        (void)snprintf(name, sizeof(name), "grid_align_short_axis_dpr%u.png", k + 1);
        if (ok && tst_tmp_path(name, path, sizeof(path)) == 0 &&
            dvz_view_capture_png(view, path) == 0)
            log_info("grid align capture: %s", path);
        for (uint32_t i = 0; ok && i < 3; i++)
        {
            float spacing = 0.0f;
            DvzAxis* axis = dvz_panel_axis(panels[i], DVZ_DIM_Y);
            counts[k][i] = _ga_visible_ticks(panels[i], axis, ticks[k][i], &spacing);
            rects[k][i] = _ga_plot(panels[i]);
            AT(spacing >= 2.0f * axis->style.tick_size_px - 1e-3f);
        }
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        AT(ok);
    }
    for (uint32_t i = 0; i < 3; i++)
    {
        log_info(
            "short axis dpr: panel %u plot h %.2f/%.2f, %u/%u y ticks", i, rects[0][i].height,
            rects[1][i].height, counts[0][i], counts[1][i]);
        AT(_ga_rect_eq(rects[0][i], rects[1][i]));
        AT(counts[0][i] == counts[1][i] && counts[0][i] >= 2 && counts[0][i] <= 3);
        AT(memcmp(ticks[0][i], ticks[1][i], counts[0][i] * sizeof(double)) == 0);
    }
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_grid_align(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("grid-align");
    const char* tags = "scene";
    TST_CASE(test_grid_align_label_widths);
    TST_CASE(test_grid_align_title_xlabel_bands);
    TST_CASE(test_grid_align_spine_outside);
    TST_CASE(test_grid_align_guide_label_same_frame);
    TST_CASE(test_grid_align_colorbar_band);
    TST_CASE(test_grid_align_zero_gap_shared_edges);
    TST_CASE(test_grid_align_tick_direction_bands);
    TST_CASE(test_grid_align_explicit_reserves);
    TST_CASE(test_grid_align_plot_aspect);
    TST_CASE(test_grid_dense_row_labels);
    TST_CASE(test_grid_align_small_panels);
    TST_CASE(test_grid_align_dense_titles);
    TST_CASE(test_grid_pan_layout);
    TST_CASE(test_grid_external_navigation);
    TST_CASE(test_grid_rotated_navigation);
    TST_CASE(test_grid_fixed_label_navigation);
    TST_CASE(test_grid_hold_shared_zoom);
    TST_CASE(test_grid_hold_signed_fractions);
    TST_CASE(test_grid_hold_overflow_release);
    TST_CASE(test_grid_hold_no_visible_tick);
    TST_CASE(test_grid_align_log_ticks);
    TST_CASE(test_grid_align_resize_stable);
    TST_CASE(test_grid_align_emit_consistency);
    TST_CASE(test_grid_align_short_axis_tick_space);
    TST_CASE(test_grid_align_short_axis_explicit_ticks);
    TST_CASE(test_grid_hold_short_signed_x);
    TST_CASE(test_grid_hold_offset_labels);
    TST_CASE(test_grid_hold_single_axis_home);
    TST_CASE(test_grid_hold_formatter_edits);
    TST_CASE(test_grid_calendar_layout_key);
    TST_CASE(test_grid_hold_native_rotated);
    TST_CASE(test_grid_hold_secondary_spacing);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TstCaseDesc desc = tst_case_desc(
        "test_grid_align_gpu_spines", "test_grid_align_gpu_spines", test_grid_align_gpu_spines);
    desc.tags = "scene";
    desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
    desc.isolation = TST_ISOLATION_PROCESS;
    desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
    tst_suite_add_case(suite, desc);
    const char* gpu_names[4] = {
        "test_grid_align_gpu_limit_line", "test_grid_align_gpu_edge_spines",
        "test_grid_align_gpu_tick_direction", "test_grid_align_gpu_short_axis_dpr"};
    TstFunction gpu_fns[4] = {
        test_grid_align_gpu_limit_line, test_grid_align_gpu_edge_spines,
        test_grid_align_gpu_tick_direction, test_grid_align_gpu_short_axis_dpr};
    for (uint32_t i = 0; i < 4; i++)
    {
        desc = tst_case_desc(gpu_names[i], gpu_names[i], gpu_fns[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
