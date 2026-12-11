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
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/prepare_internal.h"
#include "datoviz/scene.h"
#include "datoviz/scene/annotation.h"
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

    // Control: the non-aligned grid keeps the per-panel estimate, too narrow for the wide labels.
    _ga_frame(figure);
    DvzPanelReserve legacy = {0};
    AT(dvz_panel_get_reserve(p10, &legacy));
    AT(!dvz_panel_natural_reserve(p10, NULL, NULL));
    AT(dvz_panel_layout_flags(p10) == 0);

    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    AT(dvz_grid_get_align(grid) == DVZ_GRID_ALIGN_RESERVES);
    _ga_frame(figure);

    DvzPanelReserve narrow = {0}, wide = {0};
    AT(dvz_panel_natural_reserve(p00, &narrow, NULL));
    AT(dvz_panel_natural_reserve(p10, &wide, NULL));
    // The wide labels need much more than the narrow ones, and more than the old estimate.
    AT(wide.left_px > narrow.left_px + 30.0f);
    AT(wide.left_px > legacy.left_px);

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
    // The one-line title moves down by the slack, in figure pixels, and stays just above its
    // plot: the gap between the title's own top content and the plot equals the other panel's.
    float slack = (ra.y - _ga_outer(a).y) - na.top_px * user_scale;
    AT(slack > 10.0f * user_scale);
    AT(fabs(ta->placement.position[1] - (ta->title_gap_px + slack)) < 0.01);
    AT(fabs(tb->placement.position[1] - tb->title_gap_px) < 0.01);

    // The layout snapshot reports the titles where they are drawn.
    AT(fabsf(_ga_snapshot_title_y(a) - (_ga_outer(a).y + (float)ta->placement.position[1])) <
       0.01f);
    AT(fabsf(_ga_snapshot_title_y(b) - (_ga_outer(b).y + (float)tb->placement.position[1])) <
       0.01f);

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
    AT(_ga_eq(rt.y + rt.height, rb.y));
    AT(_ga_eq(rt.x, rb.x));
    AT(_ga_eq(rt.width, rb.width));
    AT(_ga_eq(rt.height, rb.height));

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

    // An end label at the shared edge is not cut: its overhang alone separates the plots.
    AT(_ga_tick_labels(dvz_panel_axis(top, DVZ_DIM_X), false));
    static const double ends[3] = {-1.0, 0.0, 1.0};
    static const char* const end_labels[3] = {"-1", "0", "1"};
    AT(_ga_ticks(dvz_panel_axis(bottom, DVZ_DIM_Y), ends, end_labels, 3));
    _ga_frame(figure);
    rt = _ga_plot(top);
    rb = _ga_plot(bottom);
    DvzPanelReserve nb = {0}, ob = {0};
    AT(dvz_panel_natural_reserve(bottom, &nb, &ob));
    AT(ob.top_px > 2.0f);
    AT(ob.top_px < 15.0f);
    AT(_ga_eq(rb.y - (rt.y + rt.height), ob.top_px));

    dvz_scene_destroy(scene);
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

    // The inverse mapping follows the shrunk box: plot corners map to the data corners.
    double corner[2] = {rb.x, rb.y + rb.height};
    double data[2] = {0};
    AT(dvz_panel_transform_point(
        b, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_DATA, corner, data));
    AT(fabs(data[0] - 0.0) < 1e-3);
    AT(fabs(data[1] - 0.0) < 1e-3);
    corner[0] = rb.x + rb.width;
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



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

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
    AT(fabsf((float)top_x - pa[0].x) <= 1.5f);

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

    // Wide labels are clipped by their panel: the non-aligned panel cuts them at its left edge,
    // the aligned band keeps a clear pad between the panel edge and the labels.
    const uint8_t* bg = &aligned[4 * (2 * GA_W + GA_W / 2)];
    uint32_t ax = (uint32_t)ceilf(oa[2].x), lx = (uint32_t)ceilf(ol[2].x);
    uint32_t y0 = (uint32_t)pa[2].y, y1 = (uint32_t)(pa[2].y + pa[2].height);
    AT(!_ga_has_ink(aligned, ax, ax + 3, y0, y1, bg));
    AT(_ga_has_ink(aligned, ax + 3, (uint32_t)pa[2].x, y0, y1, bg));
    AT(_ga_has_ink(legacy, lx, lx + 2, (uint32_t)pl[2].y, (uint32_t)(pl[2].y + pl[2].height), bg));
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
    TST_CASE(test_grid_align_zero_gap_shared_edges);
    TST_CASE(test_grid_align_explicit_reserves);
    TST_CASE(test_grid_align_plot_aspect);
    TST_CASE(test_grid_align_small_panels);
    TST_CASE(test_grid_align_log_ticks);
    TST_CASE(test_grid_align_resize_stable);
    TST_CASE(test_grid_align_emit_consistency);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TstCaseDesc desc = tst_case_desc(
        "test_grid_align_gpu_spines", "test_grid_align_gpu_spines", test_grid_align_gpu_spines);
    desc.tags = "scene";
    desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
    desc.isolation = TST_ISOLATION_PROCESS;
    desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
    tst_suite_add_case(suite, desc);
#endif
    return 0;
}
