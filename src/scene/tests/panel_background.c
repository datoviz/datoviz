/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing panel background order                                                               */
/*************************************************************************************************/

/* An opaque panel background is the panel's backdrop: 2D grids, guide fills, the plot face and
 * data with a negative z layer all paint over it, in both paint orders, with and without MSAA.
 * The grid-versus-data order (GRID-ORDER-1) is not changed: data still paints over the grid. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "core/generated_visual_policy.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PB_W 320
#define PB_H 240

static const uint8_t PB_BG[4] = {80, 80, 80, 255};
static const uint8_t PB_GRID[4] = {0, 0, 255, 255};
static const uint8_t PB_FACE[4] = {240, 220, 130, 255};
static const uint8_t PB_SPAN[4] = {0, 160, 0, 255};
static const uint8_t PB_DATA[4] = {255, 0, 0, 255};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/* Whether the order list of a panel puts the background below every other attachment. */
static bool _pb_background_lowest(const DvzPanel* panel)
{
    int32_t bg = INT32_MAX;
    int32_t lowest_other = INT32_MAX;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* slot = &panel->visuals[i];
        if (slot->visual == panel->background_visual)
            bg = slot->z_layer;
        else if (slot->z_layer < lowest_other)
            lowest_other = slot->z_layer;
    }
    return panel->background_visual != NULL && bg < lowest_other;
}


/* Background at the policy z, below the plot face, guide fills, 2D and 3D grids and panes. */
static int test_panel_background_policy(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const int32_t bg =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_PANEL_BACKGROUND).z_layer;
    const DvzGeneratedVisualRole above[] = {
        DVZ_GENERATED_VISUAL_PLOT_FACE,   DVZ_GENERATED_VISUAL_GUIDE_FILL,
        DVZ_GENERATED_VISUAL_AXIS_GRID,   DVZ_GENERATED_VISUAL_AXES3D_PANE,
        DVZ_GENERATED_VISUAL_AXES3D_GRID, DVZ_GENERATED_VISUAL_DATA_DEFAULT,
    };
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(above); i++)
        AT(bg < _scene_generated_visual_policy(above[i]).z_layer);

    // The attached slot keeps the policy z whether the face comes before or after.
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, PB_W, PB_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_plot_background_color(panel, dvz_color_rgba(1, 2, 3, 255)) == DVZ_OK);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(4, 5, 6, 255)) == DVZ_OK);
    AT(dvz_panel_axis(panel, DVZ_DIM_X) != NULL);
    AT(_pb_background_lowest(panel));
    DvzPanel* other = dvz_panel_full(dvz_figure(scene, PB_W, PB_H, 0));
    AT(dvz_panel_set_background_color(other, dvz_color_rgba(4, 5, 6, 255)) == DVZ_OK);
    AT(dvz_panel_axis(other, DVZ_DIM_Y) != NULL);
    AT(_pb_background_lowest(other));
    dvz_scene_destroy(scene);
    return 0;
}



/* A guide span fill joins a SOURCE panel's ordered paint pass, so it must be unlit and emit. */
static int test_panel_background_source_span(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 320, 240, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(80, 80, 80, 255)) == DVZ_OK);
    AT(dvz_panel_axis(panel, DVZ_DIM_X) != NULL);
    DvzGuideSpanDesc desc = dvz_guide_span_desc();
    desc.min_value = 0.25;
    desc.max_value = 0.5;
    DvzGuideSpan* span = dvz_guide_span(panel, &desc);
    AT(span != NULL);
    DvzVisual* fill = dvz_guide_span_visual(span, DVZ_PLOT_ROLE_FILL);
    AT(fill != NULL && fill->material.model == DVZ_MATERIAL_MODEL_UNLIT);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &config);
    for (uint32_t i = 0; i < report.count; i++)
        log_info("source span diagnostic: %s", report.messages[i]);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

static bool _pb_px_is(const uint8_t* rgba, uint32_t w, uint32_t x, uint32_t y, const uint8_t c[4])
{
    const uint8_t* p = &rgba[4 * ((size_t)y * w + x)];
    return abs(p[0] - c[0]) <= 8 && abs(p[1] - c[1]) <= 8 && abs(p[2] - c[2]) <= 8;
}


/* Count pixels of one color in a box of framebuffer pixels: [x0, x1) x [y0, y1), rounded to whole
 * pixels so a box of extent 4 always holds 16 pixels. Mismatches are logged. */
static uint32_t _pb_count(
    const uint8_t* rgba, uint32_t w, uint32_t h, double x0, double y0, double x1, double y1,
    const uint8_t c[4])
{
    uint32_t n = 0;
    const int64_t ix0 = (int64_t)floor(x0), iy0 = (int64_t)floor(y0);
    const int64_t ix1 = ix0 + (int64_t)llround(x1 - x0), iy1 = iy0 + (int64_t)llround(y1 - y0);
    for (int64_t y = iy0; y < iy1; y++)
        for (int64_t x = ix0; x < ix1; x++)
        {
            if (x < 0 || y < 0 || x >= (int64_t)w || y >= (int64_t)h)
                continue;
            if (_pb_px_is(rgba, w, (uint32_t)x, (uint32_t)y, c))
                n++;
            else
            {
                const uint8_t* p = &rgba[4 * ((size_t)y * w + (size_t)x)];
                log_debug("pixel (%d, %d) = %u %u %u", (int)x, (int)y, p[0], p[1], p[2]);
            }
        }
    return n;
}


/* Render one configuration and check the backdrop order at oracle pixels.
 * Returns 0 on success, 1 on an assertion failure and 2 when the GPU is unavailable (skip). */
static int _pb_run(TstContext* suite, DvzPanelPaintOrder order, bool msaa, bool face)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, PB_W, PB_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_paint_order(panel, order) == DVZ_OK);
    if (msaa)
    {
        DvzMsaaDesc desc = dvz_msaa_desc();
        desc.alpha_to_coverage = false;
        AT(dvz_panel_set_msaa(panel, &desc) == DVZ_OK);
    }
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(PB_BG[0], PB_BG[1], PB_BG[2], 255)) ==
       DVZ_OK);
    if (face)
        AT(dvz_panel_set_plot_background_color(
               panel, dvz_color_rgba(PB_FACE[0], PB_FACE[1], PB_FACE[2], 255)) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0) == 0);
    DvzAxis* ax = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* ay = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(ax != NULL && ay != NULL);
    DvzAxisStyle sx = dvz_axis_style();
    sx.show_grid = true;
    sx.grid_width = 2.0f;
    memcpy(sx.grid_color, PB_GRID, 4);
    DvzAxisStyle sy = dvz_axis_style();
    sy.show_grid = false;
    AT(dvz_axis_set_style(ax, &sx) == DVZ_OK && dvz_axis_set_style(ay, &sy) == DVZ_OK);

    // A green horizontal span over y in [7, 8].
    DvzGuideSpanDesc span = dvz_guide_span_desc();
    span.orientation = DVZ_GUIDE_ORIENTATION_HORIZONTAL;
    span.min_value = 7.0;
    span.max_value = 8.0;
    span.fill_color = dvz_color_rgba(PB_SPAN[0], PB_SPAN[1], PB_SPAN[2], 255);
    span.outline_width_px = 0.0f;
    AT(dvz_guide_span(panel, &span) != NULL);

    // A red marker with a negative z layer at (5, 3), off the grid lines.
    DvzVisual* point = dvz_point(scene, 0);
    vec3 pos[1] = {{5.0f, 3.0f, 0.0f}};
    DvzColor col[1] = {dvz_color_rgba(PB_DATA[0], PB_DATA[1], PB_DATA[2], 255)};
    float size[1] = {16.0f};
    AT(dvz_visual_set_data(point, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(point, "color", col, 1) == DVZ_OK);
    AT(dvz_visual_set_data(point, "size", size, 1) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = -5;
    AT(dvz_panel_add_visual(panel, point, &attach) == DVZ_OK);

    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        dvz_scene_destroy(scene);
        return 2;
    }
    DvzView* view = dvz_view_offscreen(app, figure, PB_W, PB_H);
    AT(view != NULL);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    uint8_t* rgba = NULL;
    uint32_t w = 0, h = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &w, &h, &rgba) == DVZ_OK);
    AT(w == PB_W && h == PB_H && rgba != NULL);
    char name[64] = {0};
    dvz_snprintf(
        name, sizeof(name), "panel_background_o%u_m%d_f%d.png", (uint32_t)order, msaa, face);
    char path[TST_PATH_MAX] = {0};
    if (tst_tmp_path(name, path, sizeof(path)) == 0 && dvz_view_capture_png(view, path) == 0)
        log_info("panel background capture: %s", path);

    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    const double y_mid = plot.y + plot.height * 0.5; // y = 5, between the span and the marker
    // Interior X ticks carry grid lines (the plot edges are covered by the spines).
    uint32_t grid_lines = 0, grid_hits = 0;
    for (uint32_t i = 0; i < ax->tick_count; i++)
    {
        const double t = ax->ticks[i];
        if (!(t > 0.5 && t < 9.5))
            continue;
        const double x = plot.x + plot.width * t / 10.0;
        grid_lines++;
        grid_hits += _pb_count(rgba, w, h, x - 2, y_mid - 3, x + 2, y_mid + 3, PB_GRID) > 0;
    }
    // Inside the plot between grid lines: the face, or the background without one.
    double xs_lo = 2.0, xs_hi = 4.0;
    for (uint32_t i = 0; i + 1 < ax->tick_count; i++)
        if (ax->ticks[i] > 0.5)
        {
            xs_lo = ax->ticks[i];
            xs_hi = ax->ticks[i + 1];
            break;
        }
    const double xg = plot.x + plot.width * 0.5 * (xs_lo + xs_hi) / 10.0;
    const uint32_t gap =
        _pb_count(rgba, w, h, xg - 2, y_mid - 2, xg + 2, y_mid + 2, face ? PB_FACE : PB_BG);
    // The span band at y = 7.5, away from the grid lines.
    const double ys = plot.y + plot.height * 0.25;
    const uint32_t span_px = _pb_count(rgba, w, h, xg - 2, ys - 2, xg + 2, ys + 2, PB_SPAN);
    // The marker center at (5, 3).
    const double xm = plot.x + plot.width * 0.5, ym = plot.y + plot.height * 0.7;
    const uint32_t data_px = _pb_count(rgba, w, h, xm - 2, ym - 2, xm + 2, ym + 2, PB_DATA);
    // Outside the plot rect, the panel background.
    const uint32_t outside = _pb_count(rgba, w, h, 1, 1, 5, 5, PB_BG);
    log_info(
        "panel background order %u msaa %d face %d: grid %u/%u gap %u span %u data %u outside %u",
        (uint32_t)order, msaa, face, grid_hits, grid_lines, gap, span_px, data_px, outside);
    AT(grid_lines >= 3 && grid_hits == grid_lines);
    AT(gap == 16 && span_px == 16 && data_px == 16 && outside == 16);
    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/* An RGBA 255 grid, a guide span and a negative-z marker paint over an opaque background. */
static int test_panel_background_gpu_order(TstContext* suite, const TstCase* item)
{
    (void)item;
    const DvzPanelPaintOrder orders[2] = {
        DVZ_PANEL_PAINT_ORDER_PHASED, DVZ_PANEL_PAINT_ORDER_SOURCE};
    for (uint32_t o = 0; o < 2; o++)
        for (uint32_t m = 0; m < 2; m++)
            for (uint32_t f = 0; f < 2; f++)
            {
                // 0: pass, 1: assertion failure, 2: GPU unavailable (skipped).
                int r = _pb_run(suite, orders[o], m == 1, f == 1);
                if (r == 2)
                    return 0;
                AT(r == 0);
            }
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

int test_scene_panel_background(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("panel-background");
    const char* tags = "scene";
    TST_CASE(test_panel_background_policy);
    TST_CASE(test_panel_background_source_span);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TstCaseDesc desc = tst_case_desc(
        "test_panel_background_gpu_order", "test_panel_background_gpu_order",
        test_panel_background_gpu_order);
    desc.tags = "scene";
    desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
    desc.isolation = TST_ISOLATION_PROCESS;
    desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
    tst_suite_add_case(suite, desc);
#endif
    return 0;
}
