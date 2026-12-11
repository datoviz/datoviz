/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope query tests (CPU)                                                              */
/*************************************************************************************************/

/*
 * CPU checks of the envelope query blocker. Every path is authored in panel-local logical pixels
 * (DVZ_VISUAL_COORD_PANEL_PIXEL, top-left origin, no controller), so the oracle is the authored
 * geometry itself: a query pixel (x, y) and an authored point (x, y) are the same place. Nothing
 * here reads the implementation's projection to place geometry or to judge coverage. The GPU
 * routes (identity pass, per-family, WebGPU) are exercised by path_envelope_query_gpu.c.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/drp2/runtime.h"
#include "datoviz/scene.h"
#include "frame_plan/frame_plan.h"
#include "helpers.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "registry/registry.h"
#include "scene_emit/path_envelope_layout.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Emit one figure with GLSL shaders into an explicit physical target.
 *
 * @param figure the figure
 * @param target_width physical target width
 * @param target_height physical target height
 * @return whether the emission succeeded
 */
static bool _eq_emit_limit(
    DvzFigure* figure, uint32_t target_width, uint32_t target_height, uint64_t max_buffer_size)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    if (max_buffer_size != 0)
        caps.max_buffer_size = max_buffer_size;
    // Owned panel products (AO) need these; they do not change borrowed emission.
    caps.shader_format_glsl = true;
    caps.max_color_attachments = 3;
    caps.max_color_sample_count = caps.max_depth_sample_count = 4;
    caps.supports_render_target_sampling = true;
    caps.render_target_format_rgba16float = caps.render_target_format_r16float = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = target_width;
    cfg.target_height = target_height;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    if (stream == NULL)
    {
        for (uint32_t di = 0; di < dvz_diagnostic_report_count(&report); di++)
            log_warn("path envelope query emission: %s", dvz_diagnostic_report_get(&report, di));
        return false;
    }
    _test_scene_stream_destroy(stream);
    return true;
}



/**
 * Emit into an explicit target and capability, accepting logged producer errors.
 *
 * @param suite the test suite
 * @param figure the figure
 * @param target_width physical target width
 * @param target_height physical target height
 * @param max_buffer_size device buffer limit, zero for the default
 * @return whether the emission succeeded
 */
static bool _eq_emit_logged(
    TstContext* suite, DvzFigure* figure, uint32_t target_width, uint32_t target_height,
    uint64_t max_buffer_size)
{
    tst_expect_error_begin(suite);
    bool emitted = _eq_emit_limit(figure, target_width, target_height, max_buffer_size);
    (void)tst_expect_error_end(suite);
    return emitted;
}



/**
 * Emit at the portable default buffer limit.
 *
 * @param figure the figure
 * @param width physical target width
 * @param height physical target height
 * @return whether the emission succeeded
 */
static bool _eq_emit(DvzFigure* figure, uint32_t width, uint32_t height)
{
    return _eq_emit_limit(figure, width, height, 0);
}



/**
 * Create an opaque uniform path authored in panel-local logical pixels.
 *
 * @param scene the scene
 * @param panel the panel
 * @param xy point coordinates, x then y, panel-local logical pixels
 * @param n point count
 * @param width stroke width
 * @param start start cap
 * @param end end cap
 * @param viewport viewport selection of the attachment
 * @return the path, or NULL on failure
 */
static DvzVisual* _eq_path(
    DvzScene* scene, DvzPanel* panel, const double* xy, uint32_t n, float width,
    DvzSegmentCap start, DvzSegmentCap end, DvzVisualViewportRect viewport)
{
    DvzVisual* path = dvz_path(scene, 0);
    if (path == NULL || n > 64)
        return NULL;
    vec3 position[64] = {0};
    DvzColor color[64] = {0};
    float widths[64] = {0};
    for (uint32_t i = 0; i < n; i++)
    {
        position[i][0] = (float)xy[2 * i];
        position[i][1] = (float)xy[2 * i + 1];
        position[i][2] = 0.0f;
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        widths[i] = width;
    }
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    attach.viewport_rect = viewport;
    bool ok = dvz_visual_set_data(path, "position", position, n) == DVZ_OK &&
              dvz_visual_set_data(path, "color", color, n) == DVZ_OK &&
              dvz_visual_set_data(path, "line_width", widths, n) == DVZ_OK &&
              dvz_path_set_caps(path, start, end) == DVZ_OK &&
              dvz_panel_add_visual(panel, path, &attach) == DVZ_OK;
    return ok ? path : NULL;
}



/**
 * Return the status entry of one attachment.
 *
 * @param panel the panel
 * @param visual the path
 * @return the entry, or NULL
 */
static DvzPathLineAttachStatus* _eq_entry(const DvzPanel* panel, DvzVisual* visual)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return (DvzPathLineAttachStatus*)_path_line_status_find(
                &_visual_family_state(visual)->path.line, panel->visuals[i].attach_serial);
    return NULL;
}



typedef enum
{
    EQ_NONE = 0,  /* geometry built, nothing can block: one inert placeholder */
    EQ_BLOCK,     /* geometry built, a shape covers the request centre */
    EQ_NEAR,      /* geometry built with shapes, none covers the request centre */
    EQ_FAILED,    /* geometry refused */
} EqOutcome;

/* The blocker is conservative near a stroke: away from it, nothing may cover the pixel. */
#define EQ_CLEAR(o) ((o) == EQ_NONE || (o) == EQ_NEAR)



/**
 * Build the blocker near one query pixel and judge it against the authored geometry.
 *
 * Shapes are data-space segments with widths in query pixels; with panel-pixel authoring and the
 * given visual translation, a data point p sits at query pixel p + (tx, ty).
 *
 * @param layouts request scope shared with other calls, or NULL for a scope of this call
 * @param figure the figure
 * @param panel the panel
 * @param path the path
 * @param x query x, panel-local logical pixels
 * @param y query y
 * @param tx authored translation applied by the visual transform, x
 * @param ty authored translation, y
 * @return the outcome
 */
static EqOutcome _eq_probe_in(
    DvzPathEnvelopeLayoutScope* layouts, DvzFigure* figure, DvzPanel* panel, DvzVisual* path,
    double x, double y, double tx, double ty)
{
    DvzPendingQueryRequest pending = {0};
    pending.panel = panel;
    pending.x = x;
    pending.y = y;
    DvzSceneQueryBuildContext ctx = {0};
    ctx.figure = figure;
    ctx.panel = panel;
    ctx.visual = path;
    ctx.pending = &pending;
    ctx.layouts = layouts;
    DvzSceneQueryScratch scratch = {0};
    uint64_t vertex_count = 0, index_count = 0;
    if (!_path_envelope_query_geometry(&ctx, &scratch, &vertex_count, &index_count))
    {
        _scene_query_scratch_destroy(&scratch);
        return EQ_FAILED;
    }
    EqOutcome outcome = EQ_NONE;
    if (vertex_count % 4 != 0 || index_count != 6 * (vertex_count / 4))
        outcome = EQ_FAILED;
    for (uint64_t k = 0; outcome != EQ_FAILED && k < vertex_count / 4; k++)
    {
        if (scratch.query_ids[4 * k] == 0u)
            continue; // the inert placeholder
        if (outcome == EQ_NONE)
            outcome = EQ_NEAR;
        const float* a = &scratch.query_position_start[12 * k];
        const float* b = &scratch.query_position_end[12 * k];
        double half = 0.5 * scratch.query_line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * 4 * k];
        double ax = a[0] + tx, ay = a[1] + ty, bx = b[0] + tx, by = b[1] + ty;
        double vx = bx - ax, vy = by - ay;
        double len2 = vx * vx + vy * vy;
        double t = len2 > 0.0 ? ((x - ax) * vx + (y - ay) * vy) / len2 : 0.0;
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        if (hypot(x - (ax + t * vx), y - (ay + t * vy)) <= half)
            outcome = EQ_BLOCK;
    }
    _scene_query_scratch_destroy(&scratch);
    return outcome;
}



/**
 * Build the blocker near one query pixel in a scope of this call.
 *
 * @param figure the figure
 * @param panel the panel
 * @param path the path
 * @param x query x, panel-local logical pixels
 * @param y query y
 * @param tx authored translation applied by the visual transform, x
 * @param ty authored translation, y
 * @return the outcome
 */
static EqOutcome _eq_probe(
    DvzFigure* figure, DvzPanel* panel, DvzVisual* path, double x, double y, double tx, double ty)
{
    return _eq_probe_in(NULL, figure, panel, path, x, y, tx, ty);
}



/**
 * Return a translation matrix in panel-local pixels.
 *
 * @param tx x translation
 * @param ty y translation
 * @param out output matrix
 */
static void _eq_translate(float tx, float ty, mat4 out)
{
    glm_mat4_identity(out);
    out[3][0] = tx;
    out[3][1] = ty;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Square and triangle-out caps: the blocker covers the authored cap pixels.
 *
 * Sol's square-cap counterexample: segment (100, 100) -> (150, 150), width 40, square start cap.
 * (72.5, 100.5) is 27.5 px from the start point, outside a 20 px round cap but inside the square
 * cap (19.09 px back along the segment, 19.80 px across). A triangle-out start cap on a 10 px
 * horizontal segment reaches max(3 w, w / 2 + 1.5) + 1 = 31 px back along the axis: (72, 100) is
 * 28 px back. A far pixel has nothing to block.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_caps(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    const double square[4] = {100.0, 100.0, 150.0, 150.0};
    DvzVisual* path = _eq_path(
        scene, panel, square, 2, 40.0f, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_ROUND,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 200, 200));
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_path_envelope_query_active(panel, path));

    // The oracle: the pixel lies in the square cap and outside the round one.
    const double q[2] = {72.5, 100.5};
    AT(hypot(q[0] - 100.0, q[1] - 100.0) > 20.0);
    const double d = 0.70710678118654752440;
    double along = (q[0] - 100.0) * d + (q[1] - 100.0) * d;
    double across = -(q[0] - 100.0) * d + (q[1] - 100.0) * d;
    AT(along >= -20.0 && along <= 0.0 && fabs(across) <= 20.0);
    AT(_eq_probe(figure, panel, path, q[0], q[1], 0, 0) == EQ_BLOCK);
    AT(EQ_CLEAR(_eq_probe(figure, panel, path, 20.0, 180.0, 0, 0)));
    dvz_scene_destroy(scene);

    scene = dvz_scene();
    figure = dvz_figure(scene, 200, 200, 0);
    panel = dvz_panel_full(figure);
    const double flat[4] = {100.0, 100.0, 150.0, 100.0};
    path = _eq_path(
        scene, panel, flat, 2, 10.0f, DVZ_SEGMENT_CAP_TRIANGLE_OUT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 200, 200));
    AT(_eq_probe(figure, panel, path, 72.0, 100.0, 0, 0) == EQ_BLOCK);
    // Beyond the tip and every radius: nothing blocks there.
    AT(EQ_CLEAR(_eq_probe(figure, panel, path, 40.0, 100.0, 0, 0)));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * One current revision: a view, width or eligibility change after a committed frame.
 *
 * Frame A draws a narrow run at x = 50..60. Before another emission the visual is translated by
 * 100 px: a query at x = 155 must block (current rows, current view), and one at x = 55 must not.
 * The committed A view would do the opposite. A width increase blocks at the new radius. A colour
 * change that makes the series ineligible returns the attachment to authored IDs at once, and an
 * ENVELOPE request made after a STROKED frame blocks before its first envelope frame.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_current(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    const double run[8] = {50.0, 100.0, 53.0, 104.0, 57.0, 96.0, 60.0, 100.0};
    DvzVisual* path = _eq_path(
        scene, panel, run, 4, 2.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 200, 200));
    AT(_eq_probe(figure, panel, path, 55.0, 100.0, 0, 0) == EQ_BLOCK);
    AT(EQ_CLEAR(_eq_probe(figure, panel, path, 155.0, 100.0, 0, 0)));

    // Pan by 100 px without emitting.
    mat4 shift;
    _eq_translate(100.0f, 0.0f, shift);
    AT(dvz_visual_set_transform(path, shift) == DVZ_OK);
    AT(_eq_probe(figure, panel, path, 155.0, 100.0, 100.0, 0.0) == EQ_BLOCK);
    AT(EQ_CLEAR(_eq_probe(figure, panel, path, 55.0, 100.0, 100.0, 0.0)));

    // Width 2 -> 30 without emitting: 12 px beside the run is now inside the stroke.
    _eq_translate(0.0f, 0.0f, shift);
    AT(dvz_visual_set_transform(path, shift) == DVZ_OK);
    AT(EQ_CLEAR(_eq_probe(figure, panel, path, 55.0, 120.0, 0, 0)));
    float widths[4] = {30.0f, 30.0f, 30.0f, 30.0f};
    AT(dvz_visual_set_data(path, "line_width", widths, 4) == DVZ_OK);
    AT(_eq_probe(figure, panel, path, 55.0, 116.0, 0, 0) == EQ_BLOCK);

    // Ineligible before the next emission: authored IDs again, committed status untouched.
    DvzColor colors[4] = {
        dvz_color_rgba(255, 255, 255, 255), dvz_color_rgba(255, 0, 0, 255),
        dvz_color_rgba(255, 255, 255, 255), dvz_color_rgba(255, 255, 255, 255)};
    AT(dvz_visual_set_data(path, "color", colors, 4) == DVZ_OK);
    AT(!_path_envelope_query_active(panel, path));
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    DvzPathEnvelopeQueryResolve resolve = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &resolve));
    AT(!resolve.envelope && resolve.reason == DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE);
    dvz_scene_destroy(scene);

    // ENVELOPE requested after a STROKED frame: the blocker applies before the first envelope
    // frame, in the attachment that frame planned.
    scene = dvz_scene();
    figure = dvz_figure(scene, 200, 200, 0);
    panel = dvz_panel_full(figure);
    path = _eq_path(
        scene, panel, run, 4, 2.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(_eq_emit(figure, 200, 200));
    AT(!_path_envelope_query_active(panel, path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_path_envelope_query_active(panel, path));
    AT(_eq_probe(figure, panel, path, 55.0, 100.0, 0, 0) == EQ_BLOCK);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Offset panels, physical/logical ratios, fractional edges and owned products.
 *
 * Sol's counterexample: a 400 px figure, a panel starting at global x = 100, a short run at
 * panel-local x = 10..20 and a panel-local query at x = 10.5. The query must block whatever the
 * physical target (1x and 2x), with a fractional panel origin (global 100.3 logical px, so
 * 200.6 physical at 2x: snapped to 201, owned allocation at 200), and in a genuinely owned
 * product whose attachment starts at the panel's floor origin. PANEL keeps the
 * snapped panel rectangle translated by that origin; TARGET covers the whole attachment.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_owned(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const float origins[2] = {0.25f, 0.25075f}; /* global 100 and 100.3 logical px */
    const uint32_t ratios[2] = {1, 2};
    for (uint32_t oi = 0; oi < 2; oi++)
    {
        for (uint32_t ri = 0; ri < 2; ri++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
            DvzPanel* panel =
                dvz_panel(figure, &(DvzPanelDesc){origins[oi], 0.0f, 0.5f, 1.0f});
            ANN(panel);
            const double run[6] = {10.0, 100.0, 15.0, 104.0, 20.0, 100.0};
            DvzVisual* path = _eq_path(
                scene, panel, run, 3, 2.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
                DVZ_VISUAL_VIEWPORT_AUTO);
            ANN(path);
            AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
            const uint32_t k = ratios[ri];
            AT(_eq_emit(figure, 400 * k, 200 * k));
            DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
            AT(entry != NULL && entry->layout.valid && entry->layout.uniform);
            AT(entry->layout.target_width == 400 * k && !entry->layout.panel_local);

            // Borrowed figure grid: the draw viewport is the snapped panel in global pixels.
            DvzPathEnvelopeQueryResolve r = {0};
            AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
            const double gx = floor((double)origins[oi] * 400.0 * k + 0.5);
            AT(r.view.viewport_x == gx);
            AT(_eq_probe(figure, panel, path, 10.5, 100.0, 0, 0) == EQ_BLOCK);
            AT(_eq_probe(figure, panel, path, 10.25, 100.5, 0, 0) == EQ_BLOCK);
            AT(EQ_CLEAR(_eq_probe(figure, panel, path, 110.5, 100.0, 0, 0)));

            // A stale/corrupted retained allocation is not authoritative. Current composition
            // still draws this overlay into the figure target.
            const int32_t origin = (int32_t)floor((double)origins[oi] * 400.0 * k);
            entry->layout.panel_local = true;
            entry->layout.origin_x = origin;
            entry->layout.origin_y = 0;
            entry->layout.raster_width = 200 * k + 2;
            entry->layout.raster_height = 200 * k;
            entry->layout.global_width = 400 * k;
            entry->layout.global_height = 200 * k;
            AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
            AT(r.origin_x == 0 && r.view.viewport_x == gx);
            AT(r.view.viewport_width == floor(((double)origins[oi] + 0.5) * 400.0 * k + 0.5) - gx);
            AT(_eq_probe(figure, panel, path, 10.5, 100.0, 0, 0) == EQ_BLOCK);
            AT(EQ_CLEAR(_eq_probe(figure, panel, path, 110.5, 100.0, 0, 0)));
            dvz_scene_destroy(scene);
        }
    }

    // MSAA draws opaque geometry into a real owned color attachment before resolving it.
    // Its texel zero is the floor of the physical panel origin (200.6 -> 200 at 2x).
    for (uint32_t ri = 0; ri < 2; ri++)
    {
        const uint32_t k = ratios[ri];
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25075f, 0.0f, 0.5f, 1.0f});
        ANN(panel);
        // An opaque DATA path participates in the owned geometry product. The pixel-to-NDC
        // model keeps the oracle in authored pixels without using the renderer's projection.
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        const vec3 positions[3] = {{10, 100, 0}, {15, 104, 0}, {20, 100, 0}};
        const DvzColor colors[3] = {{255, 255, 255, 255}, {255, 255, 255, 255},
                                   {255, 255, 255, 255}};
        const float widths[3] = {2, 2, 2};
        AT(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "line_width", widths, 3) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_OPAQUE) == DVZ_OK);
        mat4 model;
        glm_mat4_identity(model);
        model[0][0] = .01f;
        model[1][1] = -.01f;
        model[3][0] = -1.0f;
        model[3][1] = 1.0f;
        AT(dvz_visual_set_transform(path, model) == DVZ_OK);
        DvzVisualAttachDesc data_attach = dvz_visual_attach_desc();
        data_attach.controller_mode = DVZ_CONTROLLER_APPLY;
        data_attach.viewport_rect = k == 1 ? DVZ_VISUAL_VIEWPORT_PLOT
                                         : DVZ_VISUAL_VIEWPORT_TARGET;
        AT(dvz_panel_add_visual(panel, path, &data_attach) == DVZ_OK);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.enabled = true;
        msaa.sample_count = 4;
        AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        AT(_eq_emit(figure, 400 * k, 200 * k));
        DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
        AT(entry != NULL && entry->layout.valid && entry->layout.uniform);
        AT(entry->layout.panel_local);
        const double physical_x = 0.25075 * 400.0 * k;
        AT(entry->layout.origin_x == (int32_t)floor(physical_x));
        DvzPathEnvelopeQueryResolve r = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
        AT(r.view.viewport_x == (k == 1 ? floor(physical_x + 0.5) - floor(physical_x) : 0));
        AT(_eq_probe(figure, panel, path, 10.5, 100.0, 0, 0) == EQ_BLOCK);
        AT(EQ_CLEAR(_eq_probe(figure, panel, path, 110.5, 100.0, 0, 0)));
        // Move/resize, reserves and provider changes are resolved before another emission.
        uint64_t serial = figure->emit_serial;
        AT(dvz_panel_set_desc(panel, &(DvzPanelDesc){.5f, 0, .25f, 1}) == DVZ_OK);
        AT(dvz_panel_set_reserve(
               panel, &(DvzPanelReserve){20.0f, 20.0f, 0.0f, 0.0f}) == DVZ_OK);
        AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
        AT(r.origin_x == 200 * (int32_t)k);
        AT(r.view.viewport_width == (k == 1 ? 60 * k : 100 * k));
        msaa.enabled = false;
        AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
        AT(r.origin_x == 0);
        AT(r.view.viewport_width == (k == 1 ? 60 * k : 400 * k));
        msaa.enabled = true;
        AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
        AT(r.origin_x == 200 * (int32_t)k);
        AT(figure->emit_serial == serial && !figure->emit_target_active);
        dvz_scene_destroy(scene);
    }

    // TARGET follows the real figure target even when a stale layout claims a smaller owner.
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.0f, 0.5f, 1.0f});
    const double run[6] = {10.0, 100.0, 15.0, 104.0, 20.0, 100.0};
    DvzVisual* path = _eq_path(
        scene, panel, run, 3, 2.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_TARGET);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 400, 200));
    DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
    ANN(entry);
    entry->layout.panel_local = true;
    entry->layout.origin_x = 100;
    entry->layout.raster_width = 200;
    entry->layout.raster_height = 200;
    entry->layout.global_width = 400;
    entry->layout.global_height = 200;
    DvzPathEnvelopeQueryResolve r = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &r));
    AT(r.origin_x == 0 && r.view.viewport_x == 0.0 && r.view.viewport_width == 400.0);
    AT(r.view.viewport_height == 200.0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Finite huge widths and nonfinite reaches are refused structurally before any conversion.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_reach(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzPathEnvelopeView view = {0};
    bool empty = false;
    // The widened domain ends at INT32_MAX - 1. Its right edge is ceil(100 + reach) + 1.
    const double limit = 2147483646.0 - 101.0;
    DvzPathEnvelopeVerdict v = _path_envelope_view_domain(
        0, 0, 100, 100, 0, 0, 100, 100, limit, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_NONE && !empty);
    AT(view.left == -(int64_t)limit - 1 && view.right == 100 + (int64_t)limit + 1);
    v = _path_envelope_view_domain(
        0, 0, 100, 100, 0, 0, 100, 100, nextafter(limit, INFINITY), &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(v.detail[0] == (uint64_t)limit + 1 && v.detail[1] == 2147483646ull);
    // Width 1e20 with a square cap: reach about 7.1e19, beyond int64 and refused, not capped.
    const double huge = _path_envelope_blocker_reach(
        DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_BUTT, 1e20);
    AT(isfinite(huge) && huge > 9.3e18);
    v = _path_envelope_view_domain(0, 0, 100, 100, 0, 0, 100, 100, huge, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT && v.detail[0] == UINT64_MAX);
    AT(view.left == 0 && view.right == 0);
    v = _path_envelope_view_domain(0, 0, 100, 100, 0, 0, 100, 100, INFINITY, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    v = _path_envelope_view_domain(0, 0, 100, 100, 0, 0, 100, 100, NAN, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    v = _path_envelope_view_domain(0, 0, 0, 100, 0, 0, 100, 100, 1.0, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    v = _path_envelope_view_domain(NAN, 0, 100, 100, 0, 0, 100, 100, 1.0, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    // An empty draw is empty before its reach matters.
    v = _path_envelope_view_domain(0, 0, 100, 100, 200, 0, 10, 100, huge, &view, &empty);
    AT(v.reason == DVZ_PATH_LINE_REASON_NONE && empty);
    int64_t out = 1;
    AT(!_path_envelope_floor_i64(1e30, &out) && out == 0);
    AT(!_path_envelope_floor_i64(-INFINITY, &out));
    AT(_path_envelope_floor_i64(-2.5, &out) && out == -3);

    // Public: a 1e20 width is eligible view-independently, then refused per attachment.
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    const double run[4] = {50.0, 100.0, 60.0, 100.0};
    DvzVisual* path = _eq_path(
        scene, panel, run, 2, 1e20f, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzPathEnvelopeQueryResolve r = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &r));
    AT(!r.envelope && r.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(!_path_envelope_query_active(panel, path));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A picking draw of an ENVELOPE attachment forces the exact STROKED fallback before any effect.
 *
 * Scene emission does not plan picking nodes today; a plan that does must not substitute the
 * envelope while the picking node keeps authored IDs.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_picking(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    const double run[4] = {50.0, 100.0, 60.0, 100.0};
    DvzVisual* path = _eq_path(
        scene, panel, run, 2, 2.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    const DvzPanelAttach* attach = &panel->visuals[panel->visual_count - 1];
    AT(attach->visual == path);

    DvzFramePlan* plan = dvz_frame_plan("figure", 1);
    ANN(plan);
    DvzFramePlanVisualMeta meta = {0};
    meta.has_metadata = true;
    meta.source_attach_serial = attach->attach_serial;
    meta.visual_index = (uint32_t)(path - scene->visuals);
    for (uint32_t picking = 0; picking < 2; picking++)
    {
        AT(dvz_frame_plan_render_panel(
            plan, "panel", "rt", picking != 0, (DvzPanelDesc){0, 0, 1, 1}));
        AT(dvz_frame_plan_render_visual(plan, "path"));
        AT(dvz_frame_plan_render_visual_metadata(plan, &meta));
    }
    const uint32_t nodes = plan->count;

    scene->emit_attempt_serial++;
    DvzVisualAttachDrawFacts facts = {.columns = 200, .target_width = 200, .target_height = 200};
    facts.raster = (DvzSceneRasterTarget){.width = 200, .height = 200};
    AT(_scene_path_visual_stage_attach(figure, panel, attach, &facts));
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.target_width = 200;
    cfg.target_height = 200;
    tst_expect_error_begin(suite);
    bool planned = _scene_path_visual_plan_attach(figure, plan, panel, attach, &cfg);
    (void)tst_expect_error_end(suite);
    AT(planned);
    DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
    ANN(entry);
    AT(entry->decided);
    AT(entry->staged.effective == DVZ_PATH_LINE_STROKED);
    AT(entry->staged.reason == DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    AT(entry->staged.reason_detail[0] == 1);
    AT(plan->count == nodes);
    for (uint32_t ni = 0; ni < plan->count; ni++)
        if (plan->nodes[ni].type == DVZ_FRAME_PLAN_NODE_RENDER)
            AT(plan->nodes[ni].u.render.visual_metadata[0].path_envelope_stamp == 0);
    dvz_frame_plan_destroy(plan);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The single-family plan, as the WebGPU route keeps it, decodes after its builder is gone.
 *
 * WebGPU copies the plan and decodes asynchronously: the blocker material must be plan-owned,
 * a blocker token is terminal with the visual ID and no item, a zero token falls through, and
 * readout is skipped.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_query_plan_lifetime(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    // A high public ID must pass through unchanged.
    scene->next_id = (UINT64_C(1) << 40) + 7;
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    const double run[4] = {50.0, 100.0, 60.0, 100.0};
    DvzVisual* path = _eq_path(
        scene, panel, run, 2, 4.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_AUTO);
    ANN(path);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 200, 200));
    const uint64_t visual_id = _scene_visual_public_id(scene, path);
    AT(visual_id > UINT32_MAX);

    const DvzSceneQueryFamilyOps* ops = _dvz_scene_query_path_ops();
    DvzPendingQueryRequest pending = {0};
    pending.panel = panel;
    pending.x = 55.0;
    pending.y = 100.0;
    pending.request.request_id = 3;
    pending.request.target = DVZ_SCENE_TARGET_ITEM;
    DvzSceneQueryBuildContext build = {0};
    build.figure = figure;
    build.panel = panel;
    build.visual = path;
    build.pending = &pending;
    build.profile = DVZ_QUERY_PROFILE_U32_R32;
    AT(_scene_query_request_ndc(figure, panel, pending.x, pending.y, build.request_ndc));
    DvzQueryStatus representation = DVZ_QUERY_STATUS_UNKNOWN;
    AT(ops->representation_status(&build, &representation));
    AT(representation == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);

    DvzSceneQueryPlan built = {0};
    AT(ops->build(&build, &built));
    DvzSceneQueryPlan kept = built; // the route keeps a copy; the builder's frame is gone
    dvz_memset(&built, sizeof(built), 0, sizeof(built));
    AT(kept.representation_blocker && kept.scratch.plan != NULL);
    const DvzSceneMaterialParams* visual_material = &_visual_family_state(path)->material_params;
    bool owned = false;
    for (uint32_t ni = 0; ni < kept.scratch.plan->count; ni++)
    {
        const DvzFramePlanNode* node = &kept.scratch.plan->nodes[ni];
        if (node->type != DVZ_FRAME_PLAN_NODE_UPLOAD ||
            strcmp(node->u.upload.data_tag, "material_params") != 0)
            continue;
        AT(node->u.upload.owned_data != NULL && node->u.upload.data != visual_material);
        const DvzSceneMaterialParams* params = (const DvzSceneMaterialParams*)node->u.upload.data;
        AT(params->params[0] == (float)DVZ_SEGMENT_CAP_ROUND);
        owned = true;
    }
    AT(owned);

    DvzQueryResult result = {0};
    uint32_t token = 1;
    DvzSceneQueryDecodeContext decode = {
        .build = &build, .plan = &kept, .bytes = (const uint8_t*)&token,
        .byte_size = sizeof(token)};
    AT(ops->decode(&decode, &result));
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);
    AT(result.visual_id == visual_id && result.item_id == 0);
    DvzSceneQueryReadoutContext readout = {.build = &build, .plan = &kept};
    AT(ops->readout(&readout, &result));
    AT(result.item_id == 0);
    token = 0;
    result = (DvzQueryResult){0};
    AT(!ops->decode(&decode, &result));
    _scene_query_scratch_destroy(&kept.scratch);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * A PLOT viewport moves authored panel pixels; querying a panel pixel must not move with it.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_plot(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t ratio = 1; ratio <= 2; ratio++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 100, 100, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(scene);
        ANN(figure);
        ANN(panel);
        AT(dvz_panel_set_reserve(
               panel, &(DvzPanelReserve){20.0f, 20.0f, 0.0f, 0.0f}) == DVZ_OK);
        const double run[4] = {10, 50, 20, 50};
        DvzVisual* path = _eq_path(
            scene, panel, run, 2, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PLOT);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        AT(_eq_emit(figure, 100 * ratio, 100 * ratio));
        // Independent viewport arithmetic: x -> 20 + .6*x. The stroke covers x=26..32.
        AT(_eq_probe(figure, panel, path, 30, 50, 0, 0) == EQ_BLOCK);
        AT(EQ_CLEAR(_eq_probe(figure, panel, path, 10, 50, 0, 0)));
        AT(EQ_CLEAR(_eq_probe(figure, panel, path, 70, 50, 0, 0)));
        dvz_scene_destroy(scene);
    }
    return 0;
}


/**
 * Query representation uses the render's supplied capabilities and fails closed on index failure.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_resolution(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t small_caps = 0; small_caps < 2; small_caps++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 512, 100, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(scene);
        ANN(figure);
        ANN(panel);
        scene->caps.max_buffer_size = small_caps ? 268435456u : 32768u;
        const double run[8] = {10, 50, 13, 54, 17, 46, 20, 50};
        DvzVisual* path = _eq_path(
            scene, panel, run, 4, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PANEL);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        if (small_caps)
            tst_expect_error_begin(suite);
        bool emitted = _eq_emit_limit(figure, 512, 100, small_caps ? 32768u : 268435456u);
        if (small_caps)
            (void)tst_expect_error_end(suite);
        AT(emitted);
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        AT(status.effective == (small_caps ? DVZ_PATH_LINE_STROKED : DVZ_PATH_LINE_ENVELOPE));
        DvzPathEnvelopeQueryResolve resolve = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &resolve));
        AT(resolve.envelope == !small_caps);
        if (!small_caps)
        {
            uint32_t count = 4;
            AT(dvz_path_set_subpaths(path, 1, &count) == DVZ_OK);
            const char* fault = "envelope_index";
            dvz_memcpy(
                scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), fault,
                strlen(fault) + 1);
            scene->test.fail_payload_skip = 0;
            tst_expect_error_begin(suite);
            bool resolved = _path_envelope_query_resolve(figure, panel, path, &resolve);
            (void)tst_expect_error_end(suite);
            AT(!resolved && scene->test.fail_payload_name[0] == '\0');
            // A failed resolution is not an ordinary STROKED source. The policy must still
            // route it through the blocker family and let geometry construction fail closed.
            dvz_memcpy(
                scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), fault,
                strlen(fault) + 1);
            tst_expect_error_begin(suite);
            bool active = _path_envelope_query_active(panel, path);
            (void)tst_expect_error_end(suite);
            AT(active && scene->test.fail_payload_name[0] == '\0');
            DvzPathLineStatus unchanged = {0};
            AT(dvz_panel_path_line_status(panel, path, &unchanged) == DVZ_OK);
            AT(unchanged.emit_serial == status.emit_serial);
            AT(unchanged.effective == DVZ_PATH_LINE_ENVELOPE);
            AT(_path_envelope_query_resolve(figure, panel, path, &resolve) && resolve.envelope);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * One known render context, chosen before limits and layout: the latest successful emission.
 *
 * Three cases from the query source audit, each compared with the next actual emission:
 *   - a path added after an empty 512 px frame at a 32 KiB buffer limit, queried before its
 *     first draw, resolves the RESOURCE_LIMIT/STROKED fallback that frame then plans;
 *   - a path drawn at a 128 px target, hidden while the figure renders at 256 px with other
 *     capabilities, then shown, resolves in the 256 px context, not its own last draw;
 *   - a failed emission with other capabilities and target leaves the previous successful
 *     context authoritative.
 * Taking limits or the target from the attachment's own last draw fails all three.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_context(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const double run[8] = {10, 50, 13, 54, 17, 46, 20, 50};
    const uint64_t large = 268435456u;
    const uint64_t small_limit = 32768u;

    // A new attachment after an empty small-capability frame.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 512, 100, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        // The scene's default snapshot is not the render context.
        scene->caps.max_buffer_size = large;
        AT(_eq_emit_logged(suite, figure, 512, 100, small_limit));
        AT(figure->has_committed_render_context);
        AT(figure->committed_render_caps.max_buffer_size == small_limit);
        DvzVisual* path = _eq_path(
            scene, panel, run, 4, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PANEL);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        const DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
        AT(entry == NULL || !entry->layout.valid);
        DvzPathEnvelopeQueryResolve before = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &before));
        AT(!before.envelope && before.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
        AT(!_path_envelope_query_active(panel, path));
        AT(_eq_emit_logged(suite, figure, 512, 100, small_limit));
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        AT(status.effective == DVZ_PATH_LINE_STROKED && status.reason == before.reason);
        dvz_scene_destroy(scene);
    }

    // Hidden while the figure context changes, shown and queried before its next draw.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 256, 100, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzVisual* path = _eq_path(
            scene, panel, run, 4, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PANEL);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        AT(_eq_emit_limit(figure, 128, 50, large));
        const DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
        AT(entry != NULL && entry->layout.valid && entry->layout.target_width == 128);
        AT(entry->layout.max_buffer_size == large);
        AT(dvz_visual_set_visible(path, false) == DVZ_OK);
        AT(_eq_emit_logged(suite, figure, 256, 100, small_limit));
        AT(figure->committed_render_cfg.target_width == 256);
        AT(figure->committed_render_caps.max_buffer_size == small_limit);
        entry = _eq_entry(panel, path);
        // The hidden attachment keeps its own last draw; the query must not use it.
        AT(entry != NULL && entry->layout.target_width == 128);
        AT(dvz_visual_set_visible(path, true) == DVZ_OK);
        DvzPathEnvelopeQueryResolve before = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &before));
        if (before.envelope)
        {
            AT(before.target_width == 256 && before.target_height == 100);
        }
        AT(_eq_emit_logged(suite, figure, 256, 100, small_limit));
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        AT(status.effective ==
           (before.envelope ? DVZ_PATH_LINE_ENVELOPE : DVZ_PATH_LINE_STROKED));
        AT(status.reason == before.reason);
        entry = _eq_entry(panel, path);
        AT(entry != NULL && entry->layout.target_width == 256);
        AT(entry->layout.max_buffer_size == small_limit);
        DvzPathEnvelopeQueryResolve after = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &after));
        AT(after.envelope == before.envelope && after.reason == before.reason);
        if (before.envelope)
        {
            AT(after.view.viewport_x == before.view.viewport_x);
            AT(after.view.viewport_width == before.view.viewport_width);
            AT(after.scissor[2] == before.scissor[2] && after.origin_x == before.origin_x);
        }
        dvz_scene_destroy(scene);
    }

    // A failed emission with other capabilities and target changes nothing a query uses.
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 512, 100, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        AT(_eq_emit_logged(suite, figure, 512, 100, small_limit));
        DvzCapabilitySnapshot committed_caps;
        DvzFramePlanEmitConfig committed_cfg;
        dvz_memcpy(
            &committed_caps, sizeof(committed_caps), &figure->committed_render_caps,
            sizeof(committed_caps));
        dvz_memcpy(
            &committed_cfg, sizeof(committed_cfg), &figure->committed_render_cfg,
            sizeof(committed_cfg));
        DvzVisual* path = _eq_path(
            scene, panel, run, 4, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PANEL);
        ANN(path);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        // The large-capability attempt plans the envelope, then fails appending its parameters.
        const char* fault = "envelope_params";
        dvz_memcpy(
            scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), fault,
            strlen(fault) + 1);
        scene->test.fail_payload_skip = 0;
        AT(!_eq_emit_logged(suite, figure, 256, 100, large));
        AT(scene->test.fail_payload_name[0] == '\0');
        AT(memcmp(&figure->committed_render_caps, &committed_caps, sizeof(committed_caps)) == 0);
        AT(memcmp(&figure->committed_render_cfg, &committed_cfg, sizeof(committed_cfg)) == 0);
        DvzPathEnvelopeQueryResolve before = {0};
        AT(_path_envelope_query_resolve(figure, panel, path, &before));
        AT(!before.envelope && before.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
        AT(_eq_emit_logged(suite, figure, 512, 100, small_limit));
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        AT(status.effective == DVZ_PATH_LINE_STROKED && status.reason == before.reason);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * One panel plan per request, shared by every participant and every resolution stage.
 *
 * Twelve envelope paths and one selectable stroked path share a panel. In one request scope,
 * representation status, resolution and blocker geometry of all twelve plan the panel once, and
 * so does the identity pass selection and build. Separate scopes plan again, and a later request
 * sees a panel edit made between requests.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_scope(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    enum
    {
        EQ_SCOPE_PATHS = 12
    };
    DvzVisual* paths[EQ_SCOPE_PATHS] = {0};
    for (uint32_t i = 0; i < EQ_SCOPE_PATHS; i++)
    {
        const double y = 10.0 + 15.0 * i;
        const double run[8] = {10, y, 13, y + 4, 17, y - 4, 20, y};
        paths[i] = _eq_path(
            scene, panel, run, 4, 2, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_VISUAL_VIEWPORT_PANEL);
        ANN(paths[i]);
        AT(dvz_path_set_line_mode(paths[i], DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    }
    const double stroke_run[4] = {300, 100, 340, 100};
    DvzVisual* stroked = _eq_path(
        scene, panel, stroke_run, 2, 4, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_PANEL);
    ANN(stroked);
    AT(_eq_emit(figure, 400, 200));

    // Every participant and stage in one scope: one panel plan.
    DvzPathEnvelopeLayoutScope scope;
    _scene_path_envelope_layout_scope_init(&scope);
    uint64_t plans = scene->test.path_query_layout_plans;
    for (uint32_t i = 0; i < EQ_SCOPE_PATHS; i++)
    {
        const double y = 10.0 + 15.0 * i;
        DvzPathEnvelopeQueryResolve r = {0};
        AT(_path_envelope_query_active_in(&scope, panel, paths[i]));
        AT(_path_envelope_query_resolve_in(&scope, figure, panel, paths[i], &r) && r.envelope);
        AT(_eq_probe_in(&scope, figure, panel, paths[i], 15.0, y, 0, 0) == EQ_BLOCK);
    }
    AT(!_path_envelope_query_active_in(&scope, panel, stroked));
    AT(scene->test.path_query_layout_plans == plans + 1);
    _scene_path_envelope_layout_scope_destroy(&scope);
    AT(scope.slots == NULL && scope.figure == NULL && !scope.planned);

    // A scope per call plans per call.
    plans = scene->test.path_query_layout_plans;
    for (uint32_t i = 0; i < EQ_SCOPE_PATHS; i++)
        AT(_path_envelope_query_active(panel, paths[i]));
    AT(scene->test.path_query_layout_plans == plans + EQ_SCOPE_PATHS);

    // The identity pass: selection (representation status) and build (resolution and
    // geometry) of every blocker share the request's one plan.
    DvzPendingQueryRequest pending = {0};
    pending.panel = panel;
    pending.x = 15.0;
    pending.y = 10.0;
    pending.request.request_id = 1;
    pending.request.target = DVZ_SCENE_TARGET_ITEM;
    pending.request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    vec2 ndc = {0};
    AT(_scene_query_request_ndc(figure, panel, pending.x, pending.y, ndc));
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzQueryResult result = {0};
    DvzSceneQueryIdentityPass pass = {0};
    _scene_path_envelope_layout_scope_init(&scope);
    plans = scene->test.path_query_layout_plans;
    DvzSceneQueryIdentityStep step = _dvz_scene_query_identity_select(
        figure, &pending, DVZ_QUERY_PROFILE_U32_R32, &scope, &result, &pass);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_READY && pass.count == EQ_SCOPE_PATHS + 1);
    AT(scene->test.path_query_layout_plans == plans + 1);
    step = _dvz_scene_query_identity_build(
        &pass, &scene->query_executor, &caps, ndc, &scope, &result);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_READY && pass.plan != NULL);
    AT(scene->test.path_query_layout_plans == plans + 1);
    _dvz_scene_query_identity_pass_destroy(&pass);
    _scene_path_envelope_layout_scope_destroy(&scope);

    // An edit between requests is seen by the next request.
    DvzPathEnvelopeQueryResolve a = {0}, b = {0};
    AT(_path_envelope_query_resolve(figure, panel, paths[0], &a) && a.envelope);
    AT(dvz_panel_set_desc(panel, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f}) == DVZ_OK);
    AT(_path_envelope_query_resolve(figure, panel, paths[0], &b) && b.envelope);
    AT(a.view.viewport_x == 0.0 && a.view.viewport_width == 400.0);
    AT(b.view.viewport_x == 200.0 && b.view.viewport_width == 200.0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Resolving a panel layout, successfully or not, leaves no producer or planner state behind.
 *
 * A genuine owned MSAA panel makes the planner write its technique workspace. Snapshots cover the
 * figure (emission serial, scoped target and limit, committed context, technique uniform bytes,
 * composition timing, panel diagnostics), the shared emitter tables, the attempt serial and the
 * attachment status. The failure is injected after the planner ran. A scope keeps its result:
 * neither outcome plans again within it.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_scope_state(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25075f, 0.0f, 0.5f, 1.0f});
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const vec3 positions[3] = {{10, 100, 0}, {15, 104, 0}, {20, 100, 0}};
    const DvzColor colors[3] = {{255, 255, 255, 255}, {255, 255, 255, 255},
                               {255, 255, 255, 255}};
    const float widths[3] = {2, 2, 2};
    AT(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", widths, 3) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_OPAQUE) == DVZ_OK);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    mat4 model;
    glm_mat4_identity(model);
    model[0][0] = .01f;
    model[1][1] = -.01f;
    model[3][0] = -1.0f;
    model[3][1] = 1.0f;
    AT(dvz_visual_set_transform(path, model) == DVZ_OK);
    DvzVisualAttachDesc attach_desc = dvz_visual_attach_desc();
    attach_desc.controller_mode = DVZ_CONTROLLER_APPLY;
    AT(dvz_panel_add_visual(panel, path, &attach_desc) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzMsaaDesc msaa = dvz_msaa_desc();
    msaa.enabled = true;
    msaa.sample_count = 4;
    AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
    AT(_eq_emit(figure, 800, 400));
    const DvzPanelAttach* attach = &panel->visuals[panel->visual_count - 1];
    AT(attach->visual == path);
    const DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
    AT(entry != NULL && entry->layout.valid && entry->layout.panel_local);

    // A sentinel the planner overwrites: restoration must bring these exact bytes back.
    panel->composition_ns = UINT64_C(0x5A5A5A5A5A5A);
    DvzFigure* figure_before = (DvzFigure*)dvz_malloc(sizeof(DvzFigure));
    DvzFramePlanEmitter* emitter_before =
        (DvzFramePlanEmitter*)dvz_malloc(sizeof(DvzFramePlanEmitter));
    ANN(figure_before);
    ANN(emitter_before);
    ANN(scene->emitter);
    dvz_memcpy(figure_before, sizeof(DvzFigure), figure, sizeof(DvzFigure));
    dvz_memcpy(
        emitter_before, sizeof(DvzFramePlanEmitter), scene->emitter, sizeof(DvzFramePlanEmitter));
    DvzPathLineAttachStatus entry_before;
    dvz_memcpy(&entry_before, sizeof(entry_before), entry, sizeof(entry_before));
    const uint64_t attempt = scene->emit_attempt_serial;
    const uint32_t pi = (uint32_t)(panel - figure->panels);

    for (uint32_t fail = 0; fail < 2; fail++)
    {
        const uint64_t plans = scene->test.path_query_layout_plans;
        scene->test.fail_path_query_layout = fail != 0;
        DvzPathEnvelopeLayoutScope scope;
        _scene_path_envelope_layout_scope_init(&scope);
        DvzPathLineDrawLayout layout = {0};
        const bool ok = _scene_path_envelope_scope_layout(&scope, panel, attach, &layout);
        AT(ok == (fail == 0) && !scene->test.fail_path_query_layout);
        if (ok)
        {
            AT(layout.valid && layout.uniform && layout.panel_local);
            AT(layout.target_width == 800 && layout.origin_x == entry_before.layout.origin_x);
        }
        DvzPathLineDrawLayout again = {0};
        AT(_scene_path_envelope_scope_layout(&scope, panel, attach, &again) == ok);
        AT(scene->test.path_query_layout_plans == plans + 1);
        _scene_path_envelope_layout_scope_destroy(&scope);

        // Field checks first, so that a failure names the state that moved.
        AT(figure->emit_target_active == figure_before->emit_target_active);
        AT(figure->emit_target_width == figure_before->emit_target_width);
        AT(figure->emit_target_height == figure_before->emit_target_height);
        AT(figure->emit_max_buffer_size == figure_before->emit_max_buffer_size);
        AT(figure->emit_serial == figure_before->emit_serial);
        AT(panel->composition_ns == UINT64_C(0x5A5A5A5A5A5A));
        AT(memcmp(
               &panel->techniques, &figure_before->panels[pi].techniques,
               sizeof(panel->techniques)) == 0);
        AT(memcmp(
               figure->panel_diagnostics, figure_before->panel_diagnostics,
               sizeof(figure->panel_diagnostics)) == 0);
        AT(memcmp(
               &figure->committed_render_cfg, &figure_before->committed_render_cfg,
               sizeof(figure->committed_render_cfg)) == 0);
        AT(scene->emit_attempt_serial == attempt);
        AT(memcmp(scene->emitter, emitter_before, sizeof(DvzFramePlanEmitter)) == 0);
        AT(memcmp(_eq_entry(panel, path), &entry_before, sizeof(entry_before)) == 0);
        AT(memcmp(figure, figure_before, sizeof(DvzFigure)) == 0);
    }

    // A fresh scope after the failure plans and succeeds again.
    DvzPathEnvelopeQueryResolve r = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &r) && r.envelope);
    dvz_free(figure_before);
    dvz_free(emitter_before);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A failed envelope layout ends the request instead of exposing a selectable visual behind it.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 100, 100, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    const double back_run[4] = {10, 50, 90, 50};
    const double front_run[8] = {10, 50, 40, 54, 60, 46, 90, 50};
    const double empty_run[2] = {50, 50};
    DvzVisual* background = _eq_path(
        scene, panel, back_run, 2, 4, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_PANEL);
    DvzVisual* foreground = _eq_path(
        scene, panel, front_run, 4, 4, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_PANEL);
    ANN(background);
    ANN(foreground);
    AT(dvz_path_set_line_mode(foreground, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_eq_emit(figure, 100, 100));
    // A one-row ordinary stroke has no segment. Its false build remains an empty contribution.
    DvzVisual* empty = _eq_path(
        scene, panel, empty_run, 1, 4, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
        DVZ_VISUAL_VIEWPORT_PANEL);
    ANN(empty);
    const DvzId foreground_id = _scene_visual_public_id(scene, foreground);
    const DvzId background_id = _scene_visual_public_id(scene, background);
    DvzPendingQueryRequest pending = {0};
    pending.panel = panel;
    pending.x = pending.y = 50;
    pending.request.request_id = 1;
    pending.request.target = DVZ_SCENE_TARGET_ITEM;
    pending.request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    vec2 ndc = {0};
    AT(_scene_query_request_ndc(figure, panel, pending.x, pending.y, ndc));
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzPathEnvelopeLayoutScope scope;
    _scene_path_envelope_layout_scope_init(&scope);
    DvzQueryResult result = {0};
    DvzSceneQueryIdentityPass pass = {0};
    scene->test.fail_path_query_layout = true;
    DvzSceneQueryIdentityStep step = _dvz_scene_query_identity_select(
        figure, &pending, DVZ_QUERY_PROFILE_U32_R32, &scope, &result, &pass);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_READY && pass.count == 3);
    AT(!scene->test.fail_path_query_layout);
    tst_expect_error_begin(suite);
    step = _dvz_scene_query_identity_build(
        &pass, &scene->query_executor, &caps, ndc, &scope, &result);
    (void)tst_expect_error_end(suite);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED);
    AT(result.status == DVZ_QUERY_STATUS_GPU_EXEC_FAILED && !result.hit);
    AT(result.visual_id == foreground_id);
    AT(pass.plan == NULL && pass.slots == NULL && pass.count == 0);
    _scene_path_envelope_layout_scope_destroy(&scope);

    // Native family fallback must also answer an error rather than decline into MISS.
    DvzDrp2RuntimeConfig runtime_cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    runtime_cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    _scene_path_envelope_layout_scope_init(&scope);
    scene->test.fail_path_query_layout = true;
    result = (DvzQueryResult){0};
    tst_expect_error_begin(suite);
    bool answered = _dvz_scene_query_execute_family(
        figure, runtime, &scene->query_executor, &caps, &pending, ndc,
        DVZ_QUERY_PROFILE_U32_R32, foreground, NULL, _dvz_scene_query_path_ops(), &scope, &result);
    (void)tst_expect_error_end(suite);
    AT(answered && result.status == DVZ_QUERY_STATUS_GPU_EXEC_FAILED && !result.hit);
    AT(result.visual_id == foreground_id && !scene->test.fail_path_query_layout);
    _scene_path_envelope_layout_scope_destroy(&scope);
    dvz_drp2_runtime_destroy(runtime);

    // Fresh setup recovers. This is the same select/build retained by the asynchronous bridge.
    _scene_path_envelope_layout_scope_init(&scope);
    result = (DvzQueryResult){0};
    step = _dvz_scene_query_identity_select(
        figure, &pending, DVZ_QUERY_PROFILE_U32_R32, &scope, &result, &pass);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_READY && pass.count == 3);
    step = _dvz_scene_query_identity_build(
        &pass, &scene->query_executor, &caps, ndc, &scope, &result);
    AT(step == DVZ_SCENE_QUERY_IDENTITY_READY && pass.plan != NULL);
    uint32_t contributions = 0;
    for (uint32_t ni = 0; ni < pass.plan->count; ni++)
        if (pass.plan->nodes[ni].type == DVZ_FRAME_PLAN_NODE_RENDER)
            contributions += pass.plan->nodes[ni].u.render.visual_count;
    AT(contributions == 2);
    _scene_path_envelope_layout_scope_destroy(&scope);
    // Decode after scope destruction with a synthetic background token; this is not GPU coverage.
    const uint32_t payload[2] = {1, 0};
    _dvz_scene_query_identity_finish(&pass, payload, sizeof(uint32_t), &result, NULL);
    AT(result.hit && result.visual_id == background_id);
    AT(pass.plan == NULL && pass.slots == NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A failed scale-changing emission cannot replace the context of an owned PLOT blocker.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_query_failed_scales(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 200, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.25075f, .125f, .5f, .75f});
    ANN(panel);
    AT(dvz_panel_set_reserve(
           panel, &(DvzPanelReserve){.left_px = 20, .right_px = 10, .top_px = 5, .bottom_px = 15}) ==
       DVZ_OK);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const vec3 positions[4] = {{20, 70, 0}, {90, 74, 0}, {110, 66, 0}, {180, 70, 0}};
    const DvzColor colors[4] = {{255, 255, 255, 255}, {255, 255, 255, 255},
                               {255, 255, 255, 255}, {255, 255, 255, 255}};
    const float widths[4] = {8, 8, 8, 8};
    AT(dvz_visual_set_data(path, "position", positions, 4) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 4) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", widths, 4) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_OPAQUE) == DVZ_OK);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    mat4 model;
    glm_mat4_identity(model);
    model[0][0] = .01f;
    model[1][1] = -2.0f / 150.0f;
    model[3][0] = -1;
    model[3][1] = 1;
    AT(dvz_visual_set_transform(path, model) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    AT(dvz_panel_add_visual(panel, path, &attach) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzMsaaDesc msaa = dvz_msaa_desc();
    msaa.enabled = true;
    msaa.sample_count = 4;
    AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
    AT(_eq_emit(figure, 800, 400));
    const DvzPathLineAttachStatus* entry = _eq_entry(panel, path);
    AT(entry != NULL && entry->layout.panel_local);
    DvzPathEnvelopeQueryResolve before = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &before) && before.envelope);
    // Independent grid calculation: floor(800*.25075), 400*.125 and the reserved PLOT edges.
    AT(before.origin_x == 200 && before.origin_y == 50);
    AT(before.view.viewport_x == 41 && before.view.viewport_y == 10);
    AT(before.view.viewport_width == 340 && before.view.viewport_height == 260);
    const EqOutcome coverage = _eq_probe(figure, panel, path, 96.7, 69.13, 0, 0);
    AT(coverage == EQ_BLOCK);
    DvzFramePlanEmitConfig committed_cfg = figure->committed_render_cfg;
    DvzCapabilitySnapshot caps = figure->committed_render_caps;
    DvzFramePlanEmitConfig changed_cfg = committed_cfg;
    changed_cfg.device_scale_x = 2;
    changed_cfg.device_scale_y = 3;
    changed_cfg.render_scale = .5f;
    changed_cfg.user_scale = 4;
    const char* fault = "envelope_params";
    dvz_memcpy(
        scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), fault,
        strlen(fault) + 1);
    scene->test.fail_payload_skip = 0;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream =
        _test_scene_emit_stream_ex(figure, &caps, &report, &changed_cfg);
    (void)tst_expect_error_end(suite);
    AT(stream == NULL && scene->test.fail_payload_name[0] == '\0');
    AT(memcmp(&figure->committed_render_cfg, &committed_cfg, sizeof(committed_cfg)) == 0);
    AT(figure->device_scale_x == 2 && figure->device_scale_y == 3);
    AT(figure->render_scale == .5f && figure->user_scale == 4);
    DvzSceneTechniqueState techniques;
    dvz_memcpy(&techniques, sizeof(techniques), &panel->techniques, sizeof(techniques));
    const bool target_active = figure->emit_target_active;
    const uint32_t target_width = figure->emit_target_width;
    const uint32_t target_height = figure->emit_target_height;
    const uint64_t max_buffer = figure->emit_max_buffer_size;
    DvzPathEnvelopeQueryResolve after = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &after) && after.envelope);
    AT(memcmp(&before, &after, sizeof(before)) == 0);
    AT(_eq_probe(figure, panel, path, 96.7, 69.13, 0, 0) == coverage);
    AT(figure->device_scale_x == 2 && figure->device_scale_y == 3);
    AT(figure->render_scale == .5f && figure->user_scale == 4);
    AT(figure->emit_target_active == target_active && figure->emit_target_width == target_width);
    AT(figure->emit_target_height == target_height && figure->emit_max_buffer_size == max_buffer);
    AT(memcmp(&techniques, &panel->techniques, sizeof(techniques)) == 0);

    // A real success, unlike the failed attempt, advances the known scale and producer context.
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &changed_cfg);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    DvzPathEnvelopeQueryResolve retried = {0};
    AT(_path_envelope_query_resolve(figure, panel, path, &retried) && retried.envelope);
    AT(retried.reach_px > before.reach_px);
    AT(memcmp(&figure->committed_render_cfg, &changed_cfg, sizeof(changed_cfg)) == 0);
    entry = _eq_entry(panel, path);
    AT(entry != NULL && entry->committed.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(retried.target_width == entry->layout.target_width);
    AT(retried.origin_x == entry->layout.origin_x && retried.origin_y == entry->layout.origin_y);
    AT(entry->committed.envelope_slots > 0);
    dvz_scene_destroy(scene);
    return 0;
}
