/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  3D axes real-GPU qualification (ARCH-3D-1 stage 3D-3)                                        */
/*************************************************************************************************/

/*
 * Offscreen renders of a 3D panel with native 3D axes:
 *
 * - the 14 prototype orientations in perspective and orthographic projection (panes and overlay
 *   drawn, selection status ok);
 * - intersecting opaque planes drawn with real depth whatever their attachment order;
 * - a translucent WBOIT plane over the box with the overlay pixels unchanged on top;
 * - a scripted camera movement where every frame prepares the axes from its own camera;
 * - picking: data stays queryable, guides are not.
 *
 * Set DVZ_TEST_AXES3D_SHOTS to a directory to write the captures as PNG files.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axes3d_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/fileio/fileio.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "datoviz/scene/interaction.h"
#include "scientific.h"
#include "test_scene.h"
#include "testing.h"

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE



/*************************************************************************************************/
/*  Constants and fixture                                                                        */
/*************************************************************************************************/

#define AXG_W    1000u
#define AXG_H    750u
#define AXG_DIST 5.2
#define AXG_GRID 40u

static const double AXG_LIMITS[3][2] = {{-3.0, 3.0}, {-2.0, 2.0}, {-1.0, 1.5}};
static const double AXG_ASPECT[3] = {2.0, 2.0, 1.4};

static const struct
{
    const char* name;
    double az, el;
} AXG_VIEWS[14] = {
    {"default", -60, 28},      {"front_right", 30, 20},  {"back_left", 140, 25},
    {"back_right", 220, 35},   {"below", -50, -30},      {"below_back", 160, -45},
    {"edge_on", -45, 0},       {"face_on_x", 0, 8},      {"steep_top", -30, 80},
    {"steep_below", 120, -78}, {"horizon_above", 30, 3}, {"horizon_below", 30, -3},
    {"cardinal_a", 89.5, 25},  {"cardinal_b", 90.5, 25},
};

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzAxes3D* axes;
    DvzApp* app;
    DvzView* view;
    uint8_t* rgba;
} AxgFixture;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static int axg_set_camera(DvzPanel* panel, double az_deg, double el_deg, double dist, bool ortho)
{
    double az = az_deg * GLM_PI / 180.0, el = el_deg * GLM_PI / 180.0;
    DvzPanelView3DDesc desc = dvz_panel_view3d_desc();
    for (uint32_t k = 0; k < 3; k++)
    {
        desc.view.target[k] = (float)(0.5 * AXG_ASPECT[k]);
        desc.view.up[k] = k == 2 ? 1.0f : 0.0f;
    }
    desc.view.eye[0] = desc.view.target[0] + (float)(dist * cos(el) * cos(az));
    desc.view.eye[1] = desc.view.target[1] + (float)(dist * cos(el) * sin(az));
    desc.view.eye[2] = desc.view.target[2] + (float)(dist * sin(el));
    desc.projection.type = ortho ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
    desc.projection.fov_y = 0.62f;
    desc.projection.ortho_height = (float)(0.62 * dist);
    desc.projection.near_clip = 0.05f;
    desc.projection.far_clip = 100.0f;
    return dvz_panel_set_view3d_desc(panel, &desc);
}


static void axg_colormap(double t, uint8_t out[4])
{
    t = fmin(fmax(t, 0.0), 1.0);
    out[0] = (uint8_t)(255.0 * fmin(1.0, 1.5 * t));
    out[1] = (uint8_t)(255.0 * (0.25 + 0.6 * sin(GLM_PI * t)));
    out[2] = (uint8_t)(255.0 * (1.0 - t));
    out[3] = 255;
}


/** An opaque depth-tested surface z = f(x, y) in DATA units. */
static DvzVisual* axg_surface(DvzScene* scene)
{
    const uint32_t n = AXG_GRID;
    uint32_t count = 6 * (n - 1) * (n - 1);
    vec3* pos = (vec3*)dvz_calloc(count, sizeof(vec3));
    DvzColor* col = (DvzColor*)dvz_calloc(count, sizeof(DvzColor));
    uint32_t k = 0;
    for (uint32_t i = 0; i + 1 < n; i++)
    {
        for (uint32_t j = 0; j + 1 < n; j++)
        {
            const uint32_t quad[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
            for (uint32_t v = 0; v < 6; v++)
            {
                double x = AXG_LIMITS[0][0] + (AXG_LIMITS[0][1] - AXG_LIMITS[0][0]) *
                                                  (double)(i + quad[v][0]) / (n - 1);
                double y = AXG_LIMITS[1][0] + (AXG_LIMITS[1][1] - AXG_LIMITS[1][0]) *
                                                  (double)(j + quad[v][1]) / (n - 1);
                double z = 0.9 * sin(1.1 * x) * cos(1.3 * y) + 0.15 * x;
                pos[k][0] = (float)x;
                pos[k][1] = (float)y;
                pos[k][2] = (float)z;
                uint8_t c[4];
                axg_colormap((z + 1.0) / 2.5, c);
                col[k] = (DvzColor){c[0], c[1], c[2], c[3]};
                k++;
            }
        }
    }
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = pos, .item_count = count},
        {.attr_name = "color", .data = col, .item_count = count},
    };
    (void)dvz_visual_set_data_many(visual, updates, 2);
    (void)dvz_visual_set_depth_test(visual, true);
    dvz_free(pos);
    dvz_free(col);
    return visual;
}


/** One axis-aligned rectangle in DATA units: `fixed` dimension at `value`, spanning the others. */
static DvzVisual* axg_plane(
    DvzScene* scene, uint32_t fixed, double value, const double span[3][2], DvzColor color,
    DvzAlphaMode alpha)
{
    uint32_t b = fixed == 0 ? 1 : 0;
    uint32_t c = fixed == 2 ? 1 : 2;
    vec3 pos[6];
    DvzColor col[6];
    const uint32_t quad[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    for (uint32_t v = 0; v < 6; v++)
    {
        pos[v][fixed] = (float)value;
        pos[v][b] = (float)span[b][quad[v][0]];
        pos[v][c] = (float)span[c][quad[v][1]];
        col[v] = color;
    }
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = pos, .item_count = 6},
        {.attr_name = "color", .data = col, .item_count = 6},
    };
    (void)dvz_visual_set_data_many(visual, updates, 2);
    if (alpha == DVZ_ALPHA_OPAQUE)
        (void)dvz_visual_set_depth_test(visual, true);
    (void)dvz_visual_set_alpha_mode(visual, alpha);
    return visual;
}


static int axg_fixture(TstContext* suite, AxgFixture* fx, bool ortho, bool* skipped)
{
    memset(fx, 0, sizeof(*fx));
    fx->scene = dvz_scene();
    fx->figure = dvz_figure(fx->scene, AXG_W, AXG_H, 0);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_background_color(fx->panel, dvz_color_rgba(250, 250, 250, 255)) == DVZ_OK);
    AT(axg_set_camera(fx->panel, -60.0, 28.0, AXG_DIST, ortho) == 0);
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    for (uint32_t d = 0; d < 3; d++)
    {
        box.limits[d][0] = AXG_LIMITS[d][0];
        box.limits[d][1] = AXG_LIMITS[d][1];
        box.box_aspect[d] = AXG_ASPECT[d];
    }
    AT(dvz_panel_set_data_box3d(fx->panel, &box) == DVZ_OK);
    fx->axes = dvz_panel_axes3d(fx->panel);
    AT(fx->axes != NULL);
    AT(dvz_axes3d_set_label(fx->axes, DVZ_DIM_X, "X axis") == DVZ_OK);
    AT(dvz_axes3d_set_label(fx->axes, DVZ_DIM_Y, "Y axis") == DVZ_OK);
    AT(dvz_axes3d_set_label(fx->axes, DVZ_DIM_Z, "Z value") == DVZ_OK);
    fx->app = _test_scientific_app(suite, fx->scene);
    if (fx->app == NULL)
    {
        *skipped = true;
        return 0;
    }
    fx->view = dvz_view_offscreen(fx->app, fx->figure, AXG_W, AXG_H);
    AT(fx->view != NULL);
    return 0;
}


static void axg_release(AxgFixture* fx)
{
    dvz_free(fx->rgba);
    fx->rgba = NULL;
    if (fx->app != NULL)
        dvz_app_destroy(fx->app);
    if (fx->scene != NULL)
        dvz_scene_destroy(fx->scene);
    memset(fx, 0, sizeof(*fx));
}


/** Render one frame and capture it; optionally write it as a PNG. */
static int axg_frame(AxgFixture* fx, const char* shot)
{
    AT(dvz_view_request_frame(fx->view) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    dvz_free(fx->rgba);
    fx->rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(fx->view), &width, &height, &fx->rgba) == DVZ_OK);
    AT(fx->rgba != NULL && width == AXG_W && height == AXG_H);
    const char* dir = getenv("DVZ_TEST_AXES3D_SHOTS");
    if (shot != NULL && dir != NULL && dir[0] != '\0')
    {
        char path[1024];
        dvz_snprintf(path, sizeof(path), "%s/%s.png", dir, shot);
        if (dvz_write_png(path, AXG_W, AXG_H, fx->rgba) != 0)
            log_warn("cannot write %s", path);
    }
    return 0;
}


static const uint8_t* axg_px(const AxgFixture* fx, double x, double y)
{
    int32_t ix = (int32_t)floor(x), iy = (int32_t)floor(y);
    ix = ix < 0 ? 0 : (ix >= (int32_t)AXG_W ? (int32_t)AXG_W - 1 : ix);
    iy = iy < 0 ? 0 : (iy >= (int32_t)AXG_H ? (int32_t)AXG_H - 1 : iy);
    return &fx->rgba[4 * ((uint32_t)iy * AXG_W + (uint32_t)ix)];
}


/** Count pane-colored and dark (overlay) pixels. */
static void axg_count(const AxgFixture* fx, uint32_t* panes, uint32_t* dark)
{
    DvzAxes3DStyle style = dvz_axes3d_style();
    *panes = 0;
    *dark = 0;
    for (uint32_t i = 0; i < AXG_W * AXG_H; i++)
    {
        const uint8_t* p = &fx->rgba[4 * i];
        if (p[0] < 90 && p[1] < 90 && p[2] < 100)
            (*dark)++;
        for (uint32_t k = 0; k < 3; k++)
        {
            const uint8_t* c = style.pane_color[k];
            if (abs((int)p[0] - c[0]) <= 3 && abs((int)p[1] - c[1]) <= 3 &&
                abs((int)p[2] - c[2]) <= 3)
            {
                (*panes)++;
                break;
            }
        }
    }
}


/** Project a DATA point to panel pixels with the axes' last prepared camera. */
static bool axg_project(const AxgFixture* fx, double x, double y, double z, double out[2])
{
    const double p[3] = {x, y, z};
    if (!_axes3d_project_px(&fx->axes->input, p, out))
        return false;
    out[0] += fx->axes->plot_offset_px[0];
    out[1] += fx->axes->plot_offset_px[1];
    return true;
}



/*************************************************************************************************/
/*  Phases                                                                                       */
/*************************************************************************************************/

/** The 14 orientations: panes and overlay drawn, status ok, every frame from its own camera. */
static int axg_orientations(TstContext* suite, bool ortho)
{
    AxgFixture fx = {0};
    bool skipped = false;
    AT(axg_fixture(suite, &fx, ortho, &skipped) == 0);
    if (skipped)
    {
        axg_release(&fx);
        return 0;
    }
    AT(dvz_panel_add_visual(fx.panel, axg_surface(fx.scene), NULL) == 0);
    uint64_t revision = 0;
    for (uint32_t v = 0; v < 14; v++)
    {
        AT(axg_set_camera(fx.panel, AXG_VIEWS[v].az, AXG_VIEWS[v].el, AXG_DIST, ortho) == 0);
        char shot[128];
        dvz_snprintf(shot, sizeof(shot), "%s_%s", ortho ? "ortho" : "persp", AXG_VIEWS[v].name);
        AT(axg_frame(&fx, shot) == 0);
        DvzAxes3DSelection s = {.struct_size = sizeof(s)};
        AT(dvz_axes3d_selection(fx.axes, DVZ_DIM_X, &s));
        AT(s.status == DVZ_AXES3D_STATUS_OK);
        AT(s.camera_revision > revision);
        revision = s.camera_revision;
        uint32_t panes = 0, dark = 0;
        axg_count(&fx, &panes, &dark);
        log_info(
            "axes3d gpu %s: pane px %u, dark px %u, culled %u/%u/%u", shot, panes, dark,
            fx.axes->selection[0].culled_labels, fx.axes->selection[1].culled_labels,
            fx.axes->selection[2].culled_labels);
        AT(dark > 300);
        AT(panes > 2000);
    }
    axg_release(&fx);
    return 0;
}


/** Intersecting opaque planes: real depth, independent of the attachment order. */
static int axg_intersecting_planes(TstContext* suite)
{
    for (uint32_t reverse = 0; reverse < 2; reverse++)
    {
        AxgFixture fx = {0};
        bool skipped = false;
        AT(axg_fixture(suite, &fx, false, &skipped) == 0);
        if (skipped)
        {
            axg_release(&fx);
            return 0;
        }
        DvzVisual* red = axg_plane(
            fx.scene, 1, 0.0, AXG_LIMITS, dvz_color_rgba(220, 30, 30, 255), DVZ_ALPHA_OPAQUE);
        DvzVisual* blue = axg_plane(
            fx.scene, 0, 0.0, AXG_LIMITS, dvz_color_rgba(30, 30, 220, 255), DVZ_ALPHA_OPAQUE);
        AT(dvz_panel_add_visual(fx.panel, reverse ? red : blue, NULL) == 0);
        AT(dvz_panel_add_visual(fx.panel, reverse ? blue : red, NULL) == 0);
        AT(axg_frame(&fx, reverse ? "planes_intersecting_reverse" : "planes_intersecting") == 0);
        // The camera is in the +x, -y quadrant: the red plane (y = 0) is in front of the blue
        // plane (x = 0) for x > 0 and behind it for x < 0.
        double front[2], back[2];
        AT(axg_project(&fx, 1.5, 0.0, 0.25, front));
        AT(axg_project(&fx, -1.5, 0.0, 0.25, back));
        const uint8_t* f = axg_px(&fx, front[0], front[1]);
        const uint8_t* b = axg_px(&fx, back[0], back[1]);
        log_info(
            "axes3d gpu planes (%s): front %u %u %u, back %u %u %u",
            reverse ? "reverse" : "forward", f[0], f[1], f[2], b[0], b[1], b[2]);
        AT(f[0] > 150 && f[2] < 90);
        AT(b[2] > 150 && b[0] < 90);
        axg_release(&fx);
    }
    return 0;
}


/** A translucent WBOIT plane over the whole box: the overlay stays on top, unchanged. */
static int axg_translucent_overlay(TstContext* suite)
{
    AxgFixture fx = {0};
    bool skipped = false;
    AT(axg_fixture(suite, &fx, false, &skipped) == 0);
    if (skipped)
    {
        axg_release(&fx);
        return 0;
    }
    AT(dvz_panel_add_visual(fx.panel, axg_surface(fx.scene), NULL) == 0);
    AT(axg_frame(&fx, "translucent_before") == 0);
    uint8_t* before = (uint8_t*)dvz_calloc(4 * AXG_W * AXG_H, 1);
    memcpy(before, fx.rgba, 4 * AXG_W * AXG_H);

    // A large translucent plane through the box centre, far wider than the limits.
    const double wide[3][2] = {{-40.0, 40.0}, {-40.0, 40.0}, {-40.0, 40.0}};
    DvzVisual* glass =
        axg_plane(fx.scene, 2, 0.25, wide, dvz_color_rgba(40, 200, 60, 110), DVZ_ALPHA_WBOIT);
    AT(dvz_panel_add_visual(fx.panel, glass, NULL) == 0);
    AT(axg_frame(&fx, "translucent_after") == 0);

    uint32_t overlay = 0, kept = 0, tinted = 0, background = 0;
    for (uint32_t i = 0; i < AXG_W * AXG_H; i++)
    {
        const uint8_t* a = &before[4 * i];
        const uint8_t* b = &fx.rgba[4 * i];
        if (a[0] < 60 && a[1] < 60 && a[2] < 70)
        {
            overlay++;
            if (abs((int)a[0] - b[0]) <= 24 && abs((int)a[1] - b[1]) <= 24 &&
                abs((int)a[2] - b[2]) <= 24)
                kept++;
        }
        else if (a[0] >= 245 && a[1] >= 245 && a[2] >= 245)
        {
            background++;
            if (b[1] > b[0] + 30)
                tinted++;
        }
    }
    log_info(
        "axes3d gpu translucent: overlay px %u kept %u; background px %u tinted %u", overlay, kept,
        background, tinted);
    AT(overlay > 300);
    // Overlay pixels keep their color on top of the weighted-blended plane.
    AT(kept >= overlay * 95 / 100);
    // The plane draws translucent green over the background.
    AT(tinted > background / 10);
    dvz_free(before);
    axg_release(&fx);
    return 0;
}


/** Scripted camera movement: every frame prepares the axes from its own camera revision. */
static int axg_scripted_drag(TstContext* suite)
{
    AxgFixture fx = {0};
    bool skipped = false;
    AT(axg_fixture(suite, &fx, false, &skipped) == 0);
    if (skipped)
    {
        axg_release(&fx);
        return 0;
    }
    AT(dvz_panel_add_visual(fx.panel, axg_surface(fx.scene), NULL) == 0);
    double az = -60.0, el = 28.0;
    uint64_t revision = 0;
    uint32_t stale = 0;
    const uint32_t frames = 60;
    uint64_t geometry0 = fx.axes->geometry_rebuilds;
    for (uint32_t i = 0; i < frames; i++)
    {
        az -= 9.0 / AXG_W * 180.0 * 3.0;
        el += (i < frames / 2 ? 4.0 : -4.0) / AXG_H * 180.0;
        AT(axg_set_camera(fx.panel, az, el, AXG_DIST, false) == 0);
        char shot[64];
        dvz_snprintf(shot, sizeof(shot), "drag_%03u", i);
        AT(axg_frame(&fx, i % 10 == 0 ? shot : NULL) == 0);
        DvzAxes3DSelection s = {.struct_size = sizeof(s)};
        AT(dvz_axes3d_selection(fx.axes, DVZ_DIM_X, &s));
        if (s.camera_revision <= revision)
            stale++;
        revision = s.camera_revision;
    }
    log_info(
        "axes3d gpu drag: %u frames, %u stale, %" PRIu64 " pane/grid rebuilds", frames, stale,
        fx.axes->geometry_rebuilds - geometry0);
    AT(stale == 0);

    // Resize at device scale 2 (same framebuffer, half the logical size): the next frame
    // prepares the overlay for the new logical viewport, and panes and labels still draw.
    AT(dvz_view_resize_scaled(fx.view, AXG_W / 2, AXG_H / 2, 2.0f) == DVZ_OK);
    AT(axg_frame(&fx, "resize_dpr2") == 0);
    DvzAxes3DSelection s = {.struct_size = sizeof(s)};
    AT(dvz_axes3d_selection(fx.axes, DVZ_DIM_X, &s));
    AT(s.camera_revision > revision);
    AT(fx.axes->input.viewport_px[0] == (double)(AXG_W / 2));
    AT(fx.axes->screen_scale == 2.0f);
    uint32_t panes = 0, dark = 0;
    axg_count(&fx, &panes, &dark);
    log_info("axes3d gpu resize dpr 2: pane px %u, dark px %u", panes, dark);
    AT(panes > 2000 && dark > 300);
    axg_release(&fx);
    return 0;
}


/** Picking: the data stays queryable through the axes; panes, grids and labels are not. */
static int axg_pick(TstContext* suite)
{
    DvzAppResources resources = _test_scientific_resources(suite);
    if (resources.runtime == NULL)
        return 0;
    AxgFixture fx = {0};
    bool skipped = false;
    AT(axg_fixture(suite, &fx, false, &skipped) == 0);
    if (skipped)
    {
        axg_release(&fx);
        return 0;
    }
    const double small[3][2] = {{-1.0, 1.0}, {-1.0, 1.0}, {-0.5, 0.5}};
    DvzVisual* plane =
        axg_plane(fx.scene, 2, 0.0, small, dvz_color_rgba(200, 60, 60, 255), DVZ_ALPHA_OPAQUE);
    AT(dvz_visual_set_query_capabilities(plane, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(fx.panel, plane, NULL) == 0);
    AT(axg_frame(&fx, "pick") == 0);

    double on_data[2], on_pane[2];
    AT(axg_project(&fx, 0.0, 0.0, 0.0, on_data));
    // A point on the far z pane, away from the data plane.
    uint32_t zf = fx.axes->selection[2].far_side;
    AT(axg_project(&fx, 2.6, 1.7, AXG_LIMITS[2][zf], on_pane));
    DvzQueryResult hit = {0}, miss = {0};
    AT(dvz_panel_query_now_px(fx.panel, resources.runtime, on_data[0], on_data[1], NULL, &hit) ==
       DVZ_OK);
    AT(dvz_panel_query_now_px(fx.panel, resources.runtime, on_pane[0], on_pane[1], NULL, &miss) ==
       DVZ_OK);
    log_info(
        "axes3d gpu pick: data hit %d visual %" PRIu64 ", pane hit %d visual %" PRIu64, hit.hit,
        hit.visual_id, miss.hit, miss.visual_id);
    AT(hit.hit && hit.visual_id == dvz_visual_id(plane));
    AT(!miss.hit);
    axg_release(&fx);
    return 0;
}



/*************************************************************************************************/
/*  Case                                                                                         */
/*************************************************************************************************/

static int test_scene_axes3d_gpu(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzAppResources resources = _test_scientific_resources(suite);
    if (resources.runtime == NULL && resources.gpu_ctx == NULL && resources.window_host == NULL)
    {
        tst_skip(suite, "shared native GPU fixture unavailable");
        return 0;
    }
    AT(axg_orientations(suite, false) == 0);
    AT(axg_orientations(suite, true) == 0);
    AT(axg_intersecting_planes(suite) == 0);
    AT(axg_translucent_overlay(suite) == 0);
    AT(axg_scripted_drag(suite) == 0);
    AT(axg_pick(suite) == 0);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

void _test_axes3d_gpu_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE
    _test_scientific_add_gpu_case(suite, "axes3d_gpu", test_scene_axes3d_gpu, tags);
#else
    (void)tags;
#endif
}
