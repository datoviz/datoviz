/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D tests: point WBOIT (T02)                                                   */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Emit one WBOIT-capable GLSL stream for a figure.
 *
 * @param figure figure
 * @return whether emission succeeded without diagnostics
 */
static bool _pt_emit_ok(DvzFigure* figure)
{
    ANN(figure);
    /* WBOIT needs two blendable float color targets. */
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_color_attachments = 2;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    caps.supports_color_blending = true;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 64;
    cfg.target_height = 64;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    bool ok = stream != NULL && dvz_diagnostic_report_count(&report) == 0;
    if (stream != NULL)
        _test_scene_stream_destroy(stream);
    return ok;
}



/**
 * Return whether any diagnostic of a report contains a substring.
 *
 * @param report diagnostic report
 * @param needle substring
 * @return whether a diagnostic matches
 */
static bool _pt_report_has(const DvzDiagnosticReport* report, const char* needle)
{
    ANN(report);
    ANN(needle);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(report); i++)
    {
        const char* message = dvz_diagnostic_report_get(report, i);
        if (message != NULL && strstr(message, needle) != NULL)
            return true;
    }
    return false;
}



/**
 * WBOIT points (with and without item state) validate and emit through empty and restored
 * active ranges.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_empty_range_emits(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    vec3 positions[2] = {{-0.5f, 0.0f, 0.2f}, {0.5f, 0.0f, 0.2f}};
    DvzColor colors[2] = {{255, 0, 0, 128}, {0, 0, 255, 128}};
    float sizes[2] = {10.0f, 20.0f};
    AT(dvz_visual_set_data(point, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(point, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(point, "diameter_px", sizes, 2) == 0);
    AT(dvz_visual_set_alpha_mode(point, DVZ_ALPHA_WBOIT) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    AT(dvz_visual_validate(point, &report));
    AT(_pt_emit_ok(figure));

    AT(dvz_visual_set_item_range(point, 0, 0) == DVZ_OK);
    AT(_pt_emit_ok(figure));
    AT(dvz_visual_clear_item_range(point) == DVZ_OK);
    AT(_pt_emit_ok(figure));

    /* Item state keeps WBOIT points valid, including point style and depth cue. */
    DvzHover* hover = dvz_hover(scene, NULL);
    ANN(hover);
    DvzQueryResult query = {0};
    query.scene_id = dvz_scene_id(scene);
    query.visual_id = dvz_visual_id(point);
    query.visual_family = DVZ_SCENE_VISUAL_FAMILY_POINT;
    query.status = DVZ_QUERY_STATUS_HIT;
    query.hit = true;
    query.resolved_target = DVZ_SCENE_TARGET_ITEM;
    query.resolved_id = 0;
    query.item_id = 0;
    AT(dvz_hover_apply_query(hover, &query) == DVZ_OK);
    dvz_diagnostic_report_init(&report);
    AT(dvz_visual_validate(point, &report));
    AT(_pt_emit_ok(figure));
    DvzPointStyleDesc style = dvz_point_style_desc();
    style.aspect = DVZ_SHAPE_ASPECT_OUTLINE;
    style.stroke_width_px = 2.0f;
    AT(dvz_point_set_style(point, &style) == DVZ_OK);
    DvzDepthCueDesc cue = dvz_depth_cue_desc();
    AT(dvz_visual_set_depth_cue(point, &cue) == DVZ_OK);
    AT(_pt_emit_ok(figure));

    /* Pixel and marker visuals stay excluded from WBOIT. */
    DvzVisual* pixel = dvz_pixel(scene, 0);
    ANN(pixel);
    AT(dvz_visual_set_alpha_mode(pixel, DVZ_ALPHA_WBOIT) == DVZ_OK);
    dvz_diagnostic_report_init(&report);
    AT(!dvz_visual_validate(pixel, &report));
    AT(_pt_report_has(&report, "accumulation shaders"));
    DvzVisual* marker = dvz_marker(scene, 0);
    ANN(marker);
    AT(dvz_visual_set_alpha_mode(marker, DVZ_ALPHA_WBOIT) == DVZ_OK);
    dvz_diagnostic_report_init(&report);
    AT(!dvz_visual_validate(marker, &report));
    AT(_pt_report_has(&report, "accumulation shaders"));

    dvz_scene_destroy(scene);
    return 0;
}



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PT_SIZE 64u
#define PT_ROW  32u



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef struct PtScene PtScene;

/* One 64x64 figure with a black full panel. */
struct PtScene
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create a 64x64 scene with one black full-figure panel.
 *
 * @return scene description
 */
static PtScene _pt_scene(void)
{
    PtScene out = {0};
    out.scene = dvz_scene();
    ANN(out.scene);
    out.figure = dvz_figure(out.scene, PT_SIZE, PT_SIZE, 0);
    ANN(out.figure);
    out.panel = dvz_panel_full(out.figure);
    ANN(out.panel);
    dvz_panel_set_background_color(out.panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    return out;
}



/**
 * Add one WBOIT point visual to a panel.
 *
 * @param s scene description
 * @param count number of points
 * @param positions point positions (vec3 array)
 * @param colors point colors
 * @param sizes point diameters in pixels
 * @return point visual
 */
static DvzVisual* _pt_points(
    PtScene* s, uint32_t count, const void* positions, const DvzColor* colors, const float* sizes)
{
    ANN(s);
    DvzVisual* point = dvz_point(s->scene, 0);
    ANN(point);
    int rc = dvz_visual_set_data(point, "position", positions, count);
    ASSERT(rc == 0);
    rc = dvz_visual_set_data(point, "color", colors, count);
    ASSERT(rc == 0);
    rc = dvz_visual_set_data(point, "diameter_px", sizes, count);
    ASSERT(rc == 0);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    rc = dvz_visual_set_alpha_mode(point, DVZ_ALPHA_WBOIT);
    ASSERT(rc == 0);
    rc = dvz_panel_add_visual(s->panel, point, NULL);
    ASSERT(rc == 0);
    return point;
}



/**
 * Return the pixel column of a normalized x coordinate.
 *
 * @param x normalized device x in [-1, 1]
 * @return pixel column
 */
static uint32_t _pt_col(float x) { return (uint32_t)((x + 1.0f) * 0.5f * (float)PT_SIZE); }



/**
 * Copy one RGB pixel of a capture.
 *
 * @param capture capture
 * @param x column
 * @param out output RGB
 */
static void _pt_rgb(const TstScientificCapture* capture, uint32_t x, uint8_t out[3])
{
    const uint8_t* p = _test_scientific_pixel(capture, x, PT_ROW);
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
}



/**
 * Return the summed absolute RGB difference between two pixels.
 *
 * @param a first pixel
 * @param b second pixel
 * @return summed absolute difference
 */
static uint32_t _pt_diff(const uint8_t a[3], const uint8_t b[3])
{
    uint32_t diff = 0;
    for (uint32_t i = 0; i < 3; i++)
        diff += (uint32_t)abs((int)a[i] - (int)b[i]);
    return diff;
}



/**
 * Return whether an RGB pixel is the black background.
 *
 * @param rgb pixel
 * @return whether every channel is at most 4
 */
static bool _pt_black(const uint8_t rgb[3]) { return rgb[0] <= 4 && rgb[1] <= 4 && rgb[2] <= 4; }



/**
 * Run frames on a live app and capture the probe row.
 *
 * @param app app
 * @param canvas offscreen canvas
 * @param cols pixel columns to sample
 * @param count number of columns
 * @param out output RGB per column
 * @return whether the capture succeeded
 */
static bool
_pt_frame(DvzApp* app, DvzCanvas* canvas, const uint32_t* cols, uint32_t count, uint8_t (*out)[3])
{
    ANN(app);
    ANN(canvas);
    dvz_app_run(app, 3);
    TstScientificCapture capture = {0};
    if (dvz_canvas_capture_rgba(canvas, &capture.width, &capture.height, &capture.rgba) != 0 ||
        capture.rgba == NULL || capture.width != PT_SIZE || capture.height != PT_SIZE)
    {
        _test_scientific_capture_release(&capture);
        return false;
    }
    for (uint32_t i = 0; i < count; i++)
        _pt_rgb(&capture, cols[i], out[i]);
    _test_scientific_capture_release(&capture);
    return true;
}



/**
 * Render two overlapping WBOIT points (red nearer, blue farther) and sample the center.
 *
 * @param suite test context
 * @param reverse whether the blue visual is added first
 * @param out output center RGB
 * @return the capture skip state
 */
static bool _pt_pair_capture(TstContext* suite, bool reverse, uint8_t out[3])
{
    PtScene s = _pt_scene();
    vec3 near_pos = {0.0f, 0.0f, 0.2f};
    vec3 far_pos = {0.0f, 0.0f, 0.3f};
    DvzColor red = {255, 0, 0, 128};
    DvzColor blue = {0, 0, 255, 128};
    float size = 40.0f;
    if (reverse)
    {
        _pt_points(&s, 1, &far_pos, &blue, &size);
        _pt_points(&s, 1, &near_pos, &red, &size);
    }
    else
    {
        _pt_points(&s, 1, &near_pos, &red, &size);
        _pt_points(&s, 1, &far_pos, &blue, &size);
    }
    TstScientificCapture capture =
        _test_scientific_capture(suite, s.scene, s.figure, PT_SIZE, PT_SIZE, 3);
    bool skipped = capture.skipped;
    if (!skipped && capture.rgba != NULL)
        _pt_rgb(&capture, PT_SIZE / 2, out);
    _test_scientific_capture_release(&capture);
    dvz_scene_destroy(s.scene);
    return skipped;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Overlapping WBOIT points resolve independently of draw order, and both contribute because the
 * accumulation pass tests but does not write depth.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_order_independent(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    uint8_t forward[3] = {0}, reverse[3] = {0};
    if (_pt_pair_capture(suite, false, forward))
        return 0;
    if (_pt_pair_capture(suite, true, reverse))
        return 0;
    AT(_pt_diff(forward, reverse) <= 6);
    AT(forward[0] > 20 && forward[2] > 20);
    AT(reverse[0] > 20 && reverse[2] > 20);
    return 0;
}



/**
 * Alpha 0 contributes nothing, alpha 1 covers the background, and per-point size is honored.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_alpha_and_size(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    PtScene s = _pt_scene();
    vec3 positions[3] = {{-0.6f, 0.0f, 0.2f}, {0.0f, 0.0f, 0.2f}, {0.6f, 0.0f, 0.2f}};
    DvzColor colors[3] = {{0, 255, 0, 0}, {255, 0, 0, 255}, {0, 0, 255, 255}};
    float sizes[3] = {30.0f, 30.0f, 6.0f};
    _pt_points(&s, 3, positions, colors, sizes);
    TstScientificCapture capture =
        _test_scientific_capture(suite, s.scene, s.figure, PT_SIZE, PT_SIZE, 3);
    if (capture.skipped)
    {
        dvz_scene_destroy(s.scene);
        return 0;
    }
    ANN(capture.rgba);
    uint8_t zero[3] = {0}, opaque[3] = {0}, opaque_edge[3] = {0}, small_center[3] = {0};
    uint8_t small_outside[3] = {0};
    _pt_rgb(&capture, _pt_col(-0.6f), zero);
    _pt_rgb(&capture, _pt_col(0.0f), opaque);
    _pt_rgb(&capture, _pt_col(0.0f) + 8, opaque_edge);
    _pt_rgb(&capture, _pt_col(0.6f), small_center);
    _pt_rgb(&capture, _pt_col(0.6f) + 8, small_outside);
    _test_scientific_capture_release(&capture);
    dvz_scene_destroy(s.scene);

    /* Alpha 0: no color. */
    AT(_pt_black(zero));
    /* Alpha 1: the point fully covers the background. */
    AT(opaque[0] > 200 && opaque[1] < 30 && opaque[2] < 30);
    /* Per-point size: 8 px from the center is inside the 30 px point, outside the 6 px point. */
    AT(opaque_edge[0] > 200);
    AT(small_center[2] > 150);
    AT(_pt_black(small_outside));
    return 0;
}



/**
 * WBOIT points honor item-state hover tint, scale, hidden state, selection and reset.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_item_state(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    PtScene s = _pt_scene();
    vec3 positions[2] = {{-0.5f, 0.0f, 0.2f}, {0.5f, 0.0f, 0.2f}};
    DvzColor colors[2] = {{255, 32, 32, 160}, {255, 32, 32, 160}};
    float sizes[2] = {24.0f, 24.0f};
    DvzVisual* point = _pt_points(&s, 2, positions, colors, sizes);
    DvzApp* app = _test_scientific_app(suite, s.scene);
    if (app == NULL)
    {
        dvz_scene_destroy(s.scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, s.figure, PT_SIZE, PT_SIZE);
    AT(view != NULL);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);

    /* Columns: left center, right center, and the midpoint between them. */
    const uint32_t cols[3] = {_pt_col(-0.5f), _pt_col(0.5f), PT_SIZE / 2};
    uint8_t base[3][3] = {{0}}, px[3][3] = {{0}};
    AT(_pt_frame(app, canvas, cols, 3, base));
    AT(base[0][0] > 20 && base[1][0] > 20);
    AT(_pt_black(base[2]));

    /* Hover the right point with a green tint; the left point is unchanged. */
    DvzHover* hover = dvz_hover(s.scene, NULL);
    ANN(hover);
    DvzItemStateVisualStyle style = dvz_item_state_visual_style();
    style.visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    style.tint = (DvzColor){0, 255, 0, 255};
    style.tint_mix = 1.0f;
    AT(dvz_hover_set_visual_style(hover, &style) == DVZ_OK);
    DvzQueryResult query = {0};
    query.scene_id = dvz_scene_id(s.scene);
    query.visual_id = dvz_visual_id(point);
    query.visual_family = DVZ_SCENE_VISUAL_FAMILY_POINT;
    query.status = DVZ_QUERY_STATUS_HIT;
    query.hit = true;
    query.resolved_target = DVZ_SCENE_TARGET_ITEM;
    query.resolved_id = 1;
    query.item_id = 1;
    AT(dvz_hover_apply_query(hover, &query) == DVZ_OK);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    AT(dvz_visual_validate(point, &report));
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(px[1][1] > base[1][1] + 20 && px[1][1] > px[1][0]);

    /* Hover scale doubles the right point, which now reaches the midpoint. */
    style.visual_flags = DVZ_ITEM_STATE_VISUAL_SCALE;
    style.scale = 2.0f;
    AT(dvz_hover_set_visual_style(hover, &style) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(px[2][0] > 20);

    /* Hidden by state (hover alpha 0): no color. */
    style.visual_flags = DVZ_ITEM_STATE_VISUAL_ALPHA;
    style.alpha = 0.0f;
    AT(dvz_hover_set_visual_style(hover, &style) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(_pt_black(px[1]));

    /* Clearing hover restores the baseline. */
    AT(dvz_hover_clear(hover) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(_pt_diff(px[1], base[1]) <= 6);

    /* Selection with a blue tint on the left point; unselected points keep their style. */
    DvzSelection* selection = dvz_selection(s.scene, NULL);
    ANN(selection);
    DvzSelectionVisualStyle sel_style = dvz_selection_visual_style();
    sel_style.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    sel_style.selected_tint = (DvzColor){0, 0, 255, 255};
    sel_style.selected_tint_mix = 1.0f;
    sel_style.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
    AT(dvz_selection_set_visual_style(selection, &sel_style) == DVZ_OK);
    query.resolved_id = 0;
    query.item_id = 0;
    AT(dvz_selection_apply_query(selection, &query) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(px[0][2] > base[0][2] + 20 && px[0][2] > px[0][0]);
    AT(_pt_diff(px[1], base[1]) <= 6);

    AT(dvz_selection_clear(selection) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 3, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(_pt_diff(px[1], base[1]) <= 6);

    dvz_app_destroy(app);
    dvz_scene_destroy(s.scene);
    return 0;
}



/**
 * A WBOIT point behind an opaque mesh is hidden; one in front stays visible.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_depth_vs_opaque_mesh(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    PtScene s = _pt_scene();

    /* Opaque green quad at z = 0.5 across the probe row. */
    DvzVisual* mesh = dvz_mesh(s.scene, 0);
    ANN(mesh);
    const float w = 0.8f, h = 0.3f, z = 0.5f;
    vec3 quad[6] = {
        {-w, -h, z}, {+w, -h, z}, {+w, +h, z}, {-w, -h, z}, {+w, +h, z}, {-w, +h, z},
    };
    DvzColor green[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
        green[i] = (DvzColor){0, 160, 0, 255};
    AT(dvz_visual_set_data(mesh, "position", quad, 6) == 0);
    AT(dvz_visual_set_data(mesh, "color", green, 6) == 0);
    AT(dvz_panel_add_visual(s.panel, mesh, NULL) == 0);

    /* Left point behind the mesh, right point in front of it. */
    vec3 positions[2] = {{-0.4f, 0.0f, 0.9f}, {0.4f, 0.0f, 0.1f}};
    DvzColor colors[2] = {{255, 0, 0, 200}, {255, 0, 0, 200}};
    float sizes[2] = {20.0f, 20.0f};
    _pt_points(&s, 2, positions, colors, sizes);

    TstScientificCapture capture =
        _test_scientific_capture(suite, s.scene, s.figure, PT_SIZE, PT_SIZE, 3);
    if (capture.skipped)
    {
        dvz_scene_destroy(s.scene);
        return 0;
    }
    ANN(capture.rgba);
    uint8_t behind[3] = {0}, front[3] = {0}, mesh_only[3] = {0};
    _pt_rgb(&capture, _pt_col(-0.4f), behind);
    _pt_rgb(&capture, _pt_col(0.4f), front);
    _pt_rgb(&capture, PT_SIZE / 2, mesh_only);
    _test_scientific_capture_release(&capture);
    dvz_scene_destroy(s.scene);

    AT(mesh_only[1] > 100 && mesh_only[0] < 20);
    AT(_pt_diff(behind, mesh_only) <= 6);
    AT(front[0] > mesh_only[0] + 100);
    return 0;
}



/**
 * A WBOIT point visual survives reduced and empty active ranges and renders again once restored.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_point_wboit_range_restore(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    PtScene s = _pt_scene();
    vec3 positions[2] = {{-0.5f, 0.0f, 0.2f}, {0.5f, 0.0f, 0.2f}};
    DvzColor colors[2] = {{255, 0, 0, 200}, {255, 0, 0, 200}};
    float sizes[2] = {24.0f, 24.0f};
    DvzVisual* point = _pt_points(&s, 2, positions, colors, sizes);
    DvzApp* app = _test_scientific_app(suite, s.scene);
    if (app == NULL)
    {
        dvz_scene_destroy(s.scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, s.figure, PT_SIZE, PT_SIZE);
    AT(view != NULL);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);

    const uint32_t cols[2] = {_pt_col(-0.5f), _pt_col(0.5f)};
    uint8_t base[2][3] = {{0}}, px[2][3] = {{0}};
    AT(_pt_frame(app, canvas, cols, 2, base));
    AT(base[0][0] > 100 && base[1][0] > 100);

    /* Only the right point stays active: the left one contributes nothing. */
    AT(dvz_visual_set_item_range(point, 1, 1) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 2, px));
    AT(_pt_black(px[0]));
    AT(_pt_diff(px[1], base[1]) <= 6);

    /* An empty active range draws nothing (the zero-count draw is skipped, not recorded). */
    AT(dvz_visual_set_item_range(point, 0, 0) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 2, px));
    AT(_pt_black(px[0]));
    AT(_pt_black(px[1]));

    AT(dvz_visual_clear_item_range(point) == DVZ_OK);
    AT(_pt_frame(app, canvas, cols, 2, px));
    AT(_pt_diff(px[0], base[0]) <= 6);
    AT(_pt_diff(px[1], base[1]) <= 6);

    dvz_app_destroy(app);
    dvz_scene_destroy(s.scene);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the T02 point WBOIT tests.
 *
 * @param suite test suite
 * @param tags case tags
 */
void _test_scientific_points_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc desc = tst_case_desc(
        "scientific_point_wboit_empty_range_emits",
        "test_scientific_point_wboit_empty_range_emits",
        test_scientific_point_wboit_empty_range_emits);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "scientific_point_wboit_order_independent",
        test_scientific_point_wboit_order_independent, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_point_wboit_alpha_and_size", test_scientific_point_wboit_alpha_and_size,
        tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_point_wboit_item_state", test_scientific_point_wboit_item_state, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_point_wboit_depth_vs_opaque_mesh",
        test_scientific_point_wboit_depth_vs_opaque_mesh, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_point_wboit_range_restore", test_scientific_point_wboit_range_restore,
        tags);
#endif
}
