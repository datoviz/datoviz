/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Dashed path GPU tests: rendered dashes against a CPU dash oracle                             */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drp2/_runtime.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "datoviz/vk/gpu_ctx.h"
#include "frame_plan/emit.h"
#include "scientific.h"
#include "test_scene.h"
#include "testing.h"



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE

/*************************************************************************************************/
/*  Constants and types                                                                          */
/*************************************************************************************************/

#define PDG_W 256u
#define PDG_H 128u
#define PDG_MAX_POINTS 4096u

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    DvzAppResources resources;
    uint32_t validation_errors;
    uint8_t* rgba;
} PdgFixture;

/* One horizontal dashed run checked against the oracle. */
typedef struct
{
    float x0, x1;  /* run start and end, panel pixels */
    uint32_t row;  /* pixel row */
    float offset;  /* dash offset, logical px */
    float on, off; /* dash pattern, logical px */
    bool vertical; /* run along a pixel column: x0, x1 are rows and row is the column */
} PdgRun;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create a white dashed path of horizontal runs in panel-pixel coordinates.
 *
 * Each run gets `points` evenly spaced points, so a run of many points spans many scan tiles.
 *
 * @param fx fixture
 * @param runs the runs, one subpath each, sharing one pattern and offset
 * @param run_count run count
 * @param points points per run
 * @param space attachment coordinate space; y is the run row plus one half in panel pixels
 * @return the path, or NULL
 */
static DvzVisual* _pdg_path(
    PdgFixture* fx, const PdgRun* runs, uint32_t run_count, uint32_t points, DvzVisualCoordSpace space)
{
    uint32_t n = run_count * points;
    if (n > PDG_MAX_POINTS || points < 2)
        return NULL;
    vec3* position = (vec3*)dvz_calloc(n, sizeof(vec3));
    DvzColor* color = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* width = (float*)dvz_calloc(n, sizeof(float));
    uint32_t lengths[8] = {0};
    DvzVisual* path = dvz_path(fx->scene, 0);
    bool ok = path != NULL && position != NULL && color != NULL && width != NULL && run_count <= 8;
    for (uint32_t r = 0; ok && r < run_count; r++)
    {
        lengths[r] = points;
        for (uint32_t i = 0; i < points; i++)
        {
            float t = (float)i / (float)(points - 1);
            vec3* p = &position[r * points + i];
            (*p)[0] = runs[r].x0 + t * (runs[r].x1 - runs[r].x0);
            (*p)[1] = (float)runs[r].row + 0.5f;
            (*p)[2] = 0.0f;
            color[r * points + i] = dvz_color_rgba(255, 255, 255, 255);
            width[r * points + i] = 6.0f;
        }
    }
    ok = ok && dvz_visual_set_data(path, "position", position, n) == DVZ_OK &&
         dvz_visual_set_data(path, "color", color, n) == DVZ_OK &&
         dvz_visual_set_data(path, "line_width", width, n) == DVZ_OK &&
         dvz_path_set_subpaths(path, run_count, lengths) == DVZ_OK &&
         dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK;
    DvzStrokeDash dash = dvz_stroke_dash();
    dash.count = 2;
    dash.pattern_px[0] = runs[0].on;
    dash.pattern_px[1] = runs[0].off;
    dash.offset_px = runs[0].offset;
    ok = ok && dvz_path_set_dash(path, &dash) == DVZ_OK;
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.coord_space = space;
    ok = ok && dvz_panel_add_visual(fx->panel, path, &desc) == DVZ_OK;
    dvz_free(position);
    dvz_free(color);
    dvz_free(width);
    return ok ? path : NULL;
}



/**
 * Create a dashed path from explicit points, attach it, and return it.
 *
 * @param fx fixture
 * @param positions point positions
 * @param n point count
 * @param lengths subpath lengths, or NULL for one subpath
 * @param subpath_count subpath count
 * @param color stroke color
 * @param width stroke width, logical px
 * @param dash dash pattern
 * @param cap path cap at run ends
 * @param attach attachment descriptor
 * @return the path, or NULL
 */
static DvzVisual* _pdg_points(
    PdgFixture* fx, vec3* positions, uint32_t n, const uint32_t* lengths, uint32_t subpath_count,
    DvzColor color, float width, const DvzStrokeDash* dash, DvzSegmentCap cap,
    const DvzVisualAttachDesc* attach)
{
    if (n > PDG_MAX_POINTS || n < 2)
        return NULL;
    DvzColor* colors = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(n, sizeof(float));
    DvzVisual* path = dvz_path(fx->scene, 0);
    bool ok = path != NULL && colors != NULL && widths != NULL;
    for (uint32_t i = 0; ok && i < n; i++)
    {
        colors[i] = color;
        widths[i] = width;
    }
    uint32_t single = n;
    ok = ok && dvz_visual_set_data(path, "position", positions, n) == DVZ_OK &&
         dvz_visual_set_data(path, "color", colors, n) == DVZ_OK &&
         dvz_visual_set_data(path, "line_width", widths, n) == DVZ_OK &&
         dvz_path_set_subpaths(
             path, lengths != NULL ? subpath_count : 1u, lengths != NULL ? lengths : &single) ==
             DVZ_OK &&
         dvz_path_set_caps(path, cap, cap) == DVZ_OK && dvz_path_set_dash(path, dash) == DVZ_OK;
    if (ok && color.a < 255)
        ok = dvz_visual_set_alpha_mode(path, DVZ_ALPHA_BLENDED) == DVZ_OK;
    ok = ok && dvz_panel_add_visual(fx->panel, path, attach) == DVZ_OK;
    dvz_free(colors);
    dvz_free(widths);
    return ok ? path : NULL;
}



/**
 * Return a dash pattern of one on and one off entry.
 *
 * @param on dash length, logical px
 * @param off gap length, logical px
 * @param cap dash cap
 * @return the pattern
 */
static DvzStrokeDash _pdg_dash(float on, float off, DvzSegmentCap cap)
{
    DvzStrokeDash dash = dvz_stroke_dash();
    dash.count = 2;
    dash.pattern_px[0] = on;
    dash.pattern_px[1] = off;
    dash.cap = cap;
    return dash;
}



/**
 * Return the panel-pixel attachment descriptor.
 *
 * @return the descriptor
 */
static DvzVisualAttachDesc _pdg_pixel_attach(void)
{
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    return desc;
}



/**
 * Create the scene, figure and black full panel of one phase.
 *
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_scene(PdgFixture* fx)
{
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, PDG_W, PDG_H, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_background_color(fx->panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    return 0;
}



/**
 * Create the app and the offscreen view of one phase.
 *
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_app(PdgFixture* fx)
{
    dvz_drp2_runtime_reset(fx->resources.runtime);
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    fx->app = dvz_app_with_resources(fx->scene, &config, &fx->resources);
    AT(fx->app != NULL);
    fx->validation_errors = dvz_gpu_ctx_error_count(fx->resources.gpu_ctx);
    fx->view = dvz_view_offscreen(fx->app, fx->figure, PDG_W, PDG_H);
    AT(fx->view != NULL);
    return 0;
}



/**
 * Count the dash buffers the committed emitter holds.
 *
 * @param fx fixture
 * @param attach_serial count only this attachment's buffers, or 0 for all
 * @return the buffer count
 */
static uint32_t _pdg_dash_buffers(const PdgFixture* fx, uint64_t attach_serial)
{
    const DvzFramePlanEmitter* emitter = fx->scene->emitter;
    if (emitter == NULL)
        return 0;
    char tag[32] = {0};
    dvz_snprintf(tag, sizeof(tag), "_a%" PRIu64 "_w", attach_serial);
    uint32_t count = 0;
    for (uint32_t i = 0; i < emitter->resources.count; i++)
    {
        const char* key = emitter->resources.resources[i].key;
        if (strstr(key, "_dash_") != NULL && (attach_serial == 0 || strstr(key, tag) != NULL))
            count++;
    }
    return count;
}



/**
 * Return the brightest red value in a pixel rectangle of the capture.
 *
 * @param fx fixture holding the capture
 * @param x0 first column
 * @param x1 last column, inclusive
 * @param y0 first row
 * @param y1 last row, inclusive
 * @return the brightest red value
 */
static uint8_t
_pdg_max_red(const PdgFixture* fx, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1)
{
    uint8_t best = 0;
    for (uint32_t y = y0; y <= y1 && y < PDG_H; y++)
        for (uint32_t x = x0; x <= x1 && x < PDG_W; x++)
            best = fx->rgba[4 * (y * PDG_W + x)] > best ? fx->rgba[4 * (y * PDG_W + x)] : best;
    return best;
}



/**
 * Render twice and keep the last capture.
 *
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_frame(PdgFixture* fx)
{
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        AT(dvz_view_request_frame(fx->view) == DVZ_OK);
        AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    }
    dvz_free(fx->rgba);
    fx->rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(fx->view), &width, &height, &fx->rgba) == DVZ_OK);
    AT(fx->rgba != NULL && width == PDG_W && height == PDG_H);
    // Optional capture dump for inspection: a binary PPM at the given path.
    const char* dump = getenv("DVZ_TEST_PATH_DASH_DUMP");
    if (dump != NULL && dump[0] != '\0')
    {
        FILE* file = fopen(dump, "wb");
        if (file != NULL)
        {
            fprintf(file, "P6\n%u %u\n255\n", width, height);
            for (uint32_t i = 0; i < width * height; i++)
                fwrite(&fx->rgba[4 * i], 1, 3, file);
            fclose(file);
        }
    }
    AT(dvz_gpu_ctx_error_count(fx->resources.gpu_ctx) == fx->validation_errors);
    return 0;
}



/**
 * Count the pixel centres of one run that disagree with the dash oracle.
 *
 * A pixel centre at arc distance `a` from the run start is inside a dash when
 * mod(a + offset, on + off) < on. Centres within 1.5 px of a dash boundary or 3 px of a run end
 * are not checked.
 *
 * @param fx fixture holding the capture
 * @param run the run
 * @param solid whether the run is expected solid (dashes off)
 * @param quiet whether mismatches are expected and not logged
 * @param out_checked output count of checked centres inside and outside dashes
 * @return the mismatch count
 */
static uint32_t
_pdg_mismatches(const PdgFixture* fx, const PdgRun* run, bool solid, bool quiet, uint32_t out_checked[2])
{
    float period = run->on + run->off;
    uint32_t bad = 0;
    out_checked[0] = out_checked[1] = 0;
    const uint32_t extent = run->vertical ? PDG_H : PDG_W;
    for (uint32_t c = (uint32_t)fmaxf(0.0f, ceilf(run->x0 + 3.0f));
         c < extent && (float)c + 1.0f <= run->x1 - 3.0f; c++)
    {
        float arc = (float)c + 0.5f - run->x0;
        float d = fmodf(arc + run->offset, period);
        bool inside = solid || (d >= 1.5f && d <= run->on - 1.5f);
        bool outside = !solid && d >= run->on + 1.5f && d <= period - 1.5f;
        if (!inside && !outside)
            continue;
        uint8_t v = run->vertical ? fx->rgba[4 * (c * PDG_W + run->row)]
                                  : fx->rgba[4 * (run->row * PDG_W + c)];
        bool ok = inside ? v >= 200 : v <= 10;
        out_checked[inside ? 0 : 1]++;
        if (!ok)
        {
            if (!quiet && bad < 6)
                log_warn(
                    "dash oracle mismatch row=%u col=%u arc=%.2f phase=%.2f expected=%s got=%u",
                    run->row, c, arc, d, inside ? "on" : "off", v);
            bad++;
        }
    }
    return bad;
}



/**
 * Require one run to match the dash oracle.
 *
 * @param fx fixture holding the capture
 * @param run the run
 * @param solid whether the run is expected solid (dashes off)
 * @return zero on success
 */
static int _pdg_check(const PdgFixture* fx, const PdgRun* run, bool solid)
{
    uint32_t checked[2] = {0};
    AT(_pdg_mismatches(fx, run, solid, false, checked) == 0);
    AT(checked[0] > 0);
    AT(solid || checked[1] > 0);
    return 0;
}



/**
 * Require one run to disagree with an oracle: the negative control of a check.
 *
 * @param fx fixture holding the capture
 * @param run the (wrong) oracle run
 * @return zero when at least a tenth of the checked centres disagree
 */
static int _pdg_check_fails(const PdgFixture* fx, const PdgRun* run)
{
    uint32_t checked[2] = {0};
    uint32_t bad = _pdg_mismatches(fx, run, false, true, checked);
    AT(10 * bad >= checked[0] + checked[1]);
    return 0;
}



/**
 * Return the pixel row with the most lit centres in a row range.
 *
 * @param fx fixture holding the capture
 * @param row0 first row
 * @param row1 last row, inclusive
 * @return the row
 */
static uint32_t _pdg_brightest_row(const PdgFixture* fx, uint32_t row0, uint32_t row1)
{
    uint32_t best = row0, best_count = 0;
    for (uint32_t r = row0; r <= row1 && r < PDG_H; r++)
    {
        uint32_t count = 0;
        for (uint32_t c = 0; c < PDG_W; c++)
            count += fx->rgba[4 * (r * PDG_W + c)] >= 200 ? 1u : 0u;
        if (count > best_count)
        {
            best = r;
            best_count = count;
        }
    }
    return best;
}



/**
 * Count the interior dash and gap runs of one row whose screen length is off the pattern.
 *
 * The first and last runs may be partial and are ignored. A run is lit when the red channel is
 * at least 128; dash ends are exact to the pixel, so each length must be within 1 px.
 *
 * @param fx fixture holding the capture
 * @param row pixel row
 * @param on dash length, physical px
 * @param off gap length, physical px
 * @param out_runs output count of interior runs
 * @return the count of interior runs with a wrong length
 */
static uint32_t
_pdg_bad_runs(const PdgFixture* fx, uint32_t row, float on, float off, uint32_t* out_runs)
{
    uint32_t lengths[PDG_W] = {0};
    bool lit[PDG_W] = {0};
    uint32_t count = 0;
    for (uint32_t c = 0; c < PDG_W; c++)
    {
        bool l = fx->rgba[4 * (row * PDG_W + c)] >= 128;
        if (count == 0 || l != lit[count - 1])
        {
            lit[count] = l;
            lengths[count++] = 0;
        }
        lengths[count - 1]++;
    }
    uint32_t bad = 0;
    *out_runs = 0;
    for (uint32_t i = 2; i + 2 < count; i++)
    {
        float expected = lit[i] ? on : off;
        (*out_runs)++;
        if (fabsf((float)lengths[i] - expected) > 1.0f)
            bad++;
    }
    return bad;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Render dashed runs and compare them with the CPU oracle.
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, PDG_W, PDG_H, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_background_color(fx->panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);

    // One segment; many segments across scan tiles (same oracle); two subpaths with their own
    // phase origin; a non-zero offset.
    PdgRun single = {8.0f, 248.0f, 12, 0.0f, 10.0f, 6.0f, false};
    PdgRun many = {8.0f, 248.0f, 32, 0.0f, 10.0f, 6.0f, false};
    PdgRun sub[2] = {
        {8.0f, 117.0f, 56, 0.0f, 10.0f, 6.0f, false},
        {13.0f, 248.0f, 76, 0.0f, 10.0f, 6.0f, false},
    };
    PdgRun shifted = {8.0f, 248.0f, 100, 5.0f, 10.0f, 6.0f, false};
    DvzVisual* p_single = _pdg_path(fx, &single, 1, 2, DVZ_VISUAL_COORD_PANEL_PIXEL);
    DvzVisual* p_many = _pdg_path(fx, &many, 1, 3001, DVZ_VISUAL_COORD_PANEL_PIXEL);
    DvzVisual* p_sub = _pdg_path(fx, sub, 2, 40, DVZ_VISUAL_COORD_PANEL_PIXEL);
    DvzVisual* p_shifted = _pdg_path(fx, &shifted, 1, 17, DVZ_VISUAL_COORD_PANEL_PIXEL);
    AT(p_single != NULL && p_many != NULL && p_sub != NULL && p_shifted != NULL);

    dvz_drp2_runtime_reset(fx->resources.runtime);
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    fx->app = dvz_app_with_resources(fx->scene, &config, &fx->resources);
    AT(fx->app != NULL);
    fx->validation_errors = dvz_gpu_ctx_error_count(fx->resources.gpu_ctx);
    fx->view = dvz_view_offscreen(fx->app, fx->figure, PDG_W, PDG_H);
    AT(fx->view != NULL);

    AT(_pdg_frame(fx) == 0);
    AT(_pdg_check(fx, &single, false) == 0);
    AT(_pdg_check(fx, &many, false) == 0);
    AT(_pdg_check(fx, &sub[0], false) == 0);
    AT(_pdg_check(fx, &sub[1], false) == 0);
    AT(_pdg_check(fx, &shifted, false) == 0);

    // Solid again: the default draw is restored.
    DvzStrokeDash solid = dvz_stroke_dash();
    AT(dvz_path_set_dash(p_many, &solid) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_check(fx, &many, true) == 0);
    AT(_pdg_check(fx, &single, false) == 0);

    // A new pattern on the same geometry recomputes the arcs for the new period.
    DvzStrokeDash wide = dvz_stroke_dash();
    wide.count = 2;
    wide.pattern_px[0] = 20.0f;
    wide.pattern_px[1] = 12.0f;
    AT(dvz_path_set_dash(p_many, &wide) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    PdgRun many_wide = many;
    many_wide.on = 20.0f;
    many_wide.off = 12.0f;
    AT(_pdg_check(fx, &many_wide, false) == 0);
    AT(dvz_path_set_dash(p_many, &solid) == DVZ_OK);

    // Negative control of the phase reset: the second subpath does not continue the first
    // one's phase (109 px, 13 px into the period), and the oracle tells the two apart.
    PdgRun continued = sub[1];
    continued.offset = 13.0f;
    AT(_pdg_check_fails(fx, &continued) == 0);

    // Negative control of pass 2: without carries, tiles after the first restart their arcs.
    DvzStrokeDash base = dvz_stroke_dash();
    base.count = 2;
    base.pattern_px[0] = 10.0f;
    base.pattern_px[1] = 6.0f;
    fx->scene->test.path_dash_fault = 0x1u;
    AT(dvz_path_set_dash(p_many, &base) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_check_fails(fx, &many) == 0);
    fx->scene->test.path_dash_fault = 0;
    base.offset_px = 0.0f;
    AT(dvz_path_set_dash(p_many, &solid) == DVZ_OK);
    AT(dvz_path_set_dash(p_many, &base) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_check(fx, &many, false) == 0);

    // The offset is applied per fragment: the arcs of the period are reused as they are.
    DvzStrokeDash moved = base;
    moved.offset_px = 3.0f;
    AT(dvz_path_set_dash(p_many, &moved) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    PdgRun many_moved = many;
    many_moved.offset = 3.0f;
    AT(_pdg_check(fx, &many_moved, false) == 0);

    // Negative control of the producer stamp: a draw whose scan did not run (new period) fails
    // the frame instead of reading stale arcs.
    fx->scene->test.path_dash_fault = 0x4u;
    DvzStrokeDash other = base;
    other.pattern_px[0] = 9.0f;
    AT(dvz_path_set_dash(p_many, &other) == DVZ_OK);
    tst_expect_error_begin(suite);
    AT(dvz_view_request_frame(fx->view) == DVZ_OK);
    int failed = dvz_view_render_once(fx->view);
    int log_result = tst_expect_error_end(suite);
    AT(failed != DVZ_CANVAS_FRAME_READY);
    AT(log_result == 0);
    fx->scene->test.path_dash_fault = 0;
    AT(_pdg_frame(fx) == 0);
    PdgRun many_other = many;
    many_other.on = 9.0f;
    AT(_pdg_check(fx, &many_other, false) == 0);
    return 0;
}



/**
 * Change the view of a data-space dashed path: dashes keep their screen length.
 *
 * With the view left out of the cache key (negative control), the arcs of the first view are
 * reused and the dash lengths scale with the zoom.
 *
 * @param suite test context
 * @param fx fixture
 * @param stale whether to run the negative control
 * @return zero on success
 */
static int _pdg_view_run(TstContext* suite, PdgFixture* fx, bool stale)
{
    ANN(suite);
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->scene->test.path_dash_fault = stale ? 0x2u : 0u;
    fx->figure = dvz_figure(fx->scene, PDG_W, PDG_H, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_background_color(fx->panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 256.0) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 128.0) == 0);
    PdgRun data = {0.0f, 240.0f, 63, 0.0f, 10.0f, 6.0f, false};
    AT(_pdg_path(fx, &data, 1, 3001, DVZ_VISUAL_COORD_DATA) != NULL);

    dvz_drp2_runtime_reset(fx->resources.runtime);
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    fx->app = dvz_app_with_resources(fx->scene, &config, &fx->resources);
    AT(fx->app != NULL);
    fx->validation_errors = dvz_gpu_ctx_error_count(fx->resources.gpu_ctx);
    fx->view = dvz_view_offscreen(fx->app, fx->figure, PDG_W, PDG_H);
    AT(fx->view != NULL);

    uint32_t runs = 0;
    AT(_pdg_frame(fx) == 0);
    uint32_t row = _pdg_brightest_row(fx, 40, 90);
    AT(_pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs) == 0);
    AT(runs >= 10);

    // Zoom in twice along x: same geometry, new view.
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 128.0) == 0);
    AT(_pdg_frame(fx) == 0);
    row = _pdg_brightest_row(fx, 40, 90);
    uint32_t bad = _pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs);
    AT(runs >= 6);
    AT(stale ? 2 * bad >= runs : bad == 0);
    return 0;
}



/**
 * Count the lit columns of the capture whose vertical runs do not follow one dash pattern.
 *
 * A column is a guide column when at least a quarter of its pixels are lit (red >= 128). Its
 * interior runs, the first and last excepted, must be `on` and `off` pixels long within 1 px.
 *
 * @param fx fixture holding the capture
 * @param on dash length, physical px, or 0 for a solid column
 * @param off gap length, physical px
 * @param out_columns output count of guide columns
 * @return the count of guide columns with a wrong pattern
 */
static uint32_t _pdg_bad_columns(const PdgFixture* fx, float on, float off, uint32_t* out_columns)
{
    uint32_t bad = 0;
    *out_columns = 0;
    for (uint32_t c = 0; c < PDG_W; c++)
    {
        uint32_t lit_count = 0;
        for (uint32_t r = 0; r < PDG_H; r++)
            lit_count += fx->rgba[4 * (r * PDG_W + c)] >= 128 ? 1u : 0u;
        if (4 * lit_count < PDG_H)
            continue;
        (*out_columns)++;
        uint32_t lengths[PDG_H] = {0};
        bool lit[PDG_H] = {0};
        uint32_t count = 0;
        for (uint32_t r = 0; r < PDG_H; r++)
        {
            bool l = fx->rgba[4 * (r * PDG_W + c)] >= 128;
            if (count == 0 || l != lit[count - 1])
            {
                lit[count] = l;
                lengths[count++] = 0;
            }
            lengths[count - 1]++;
        }
        bool ok = true;
        if (on <= 0.0f)
            ok = count <= 3; // solid: optional dark margins around one lit run
        for (uint32_t i = 2; on > 0.0f && i + 2 < count; i++)
            ok = ok && fabsf((float)lengths[i] - (lit[i] ? on : off)) <= 1.0f;
        if (on > 0.0f && count < 6)
            ok = false;
        bad += ok ? 0u : 1u;
    }
    return bad;
}



/**
 * Dash the X grid of a panel axis: guides go through the same GPU dash path as data lines.
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_axis_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, PDG_W, PDG_H, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 10.0) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 10.0) == 0);
    DvzAxis* x_axis = dvz_panel_axis(fx->panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(fx->panel, DVZ_DIM_Y);
    AT(x_axis != NULL && y_axis != NULL);
    DvzAxisStyle style = dvz_axis_style();
    style.show_spine = false;
    style.show_major_ticks = false;
    style.show_minor_ticks = false;
    style.show_tick_labels = false;
    style.show_grid = true;
    // An opaque grid (alpha 255) is drawn under an opaque panel background, so this phase keeps
    // the default clear, which is darker than the lit threshold.
    style.grid_width = 2.0f;
    for (uint32_t i = 0; i < 4; i++)
        style.grid_color[i] = 255;
    style.grid_dash.count = 2;
    style.grid_dash.pattern_px[0] = 6.0f;
    style.grid_dash.pattern_px[1] = 4.0f;
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    DvzAxisStyle hidden = dvz_axis_style();
    hidden.show_spine = false;
    hidden.show_major_ticks = false;
    hidden.show_minor_ticks = false;
    hidden.show_tick_labels = false;
    hidden.show_grid = false;
    AT(dvz_axis_set_style(y_axis, &hidden) == DVZ_OK);
    // Equal mark dashes share one guide path visual: no extra mark visual was created.
    AT(x_axis->mark_extra[0] == NULL && x_axis->mark_extra[1] == NULL);
    AT(x_axis->grid_visual->type == DVZ_VISUAL_TYPE_PATH);

    dvz_drp2_runtime_reset(fx->resources.runtime);
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    fx->app = dvz_app_with_resources(fx->scene, &config, &fx->resources);
    AT(fx->app != NULL);
    fx->validation_errors = dvz_gpu_ctx_error_count(fx->resources.gpu_ctx);
    fx->view = dvz_view_offscreen(fx->app, fx->figure, PDG_W, PDG_H);
    AT(fx->view != NULL);

    uint32_t columns = 0;
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_bad_columns(fx, 6.0f, 4.0f, &columns) == 0);
    AT(columns >= 3);

    // Zooming the Y domain changes the view, not the dash lengths on screen.
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 2.5) == 0);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_bad_columns(fx, 6.0f, 4.0f, &columns) == 0);
    AT(columns >= 3);

    // Back to the solid default.
    style.grid_dash = dvz_stroke_dash();
    AT(dvz_axis_set_style(x_axis, &style) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_bad_columns(fx, 0.0f, 0.0f, &columns) == 0);
    AT(columns >= 3);

    // Spine and tick dashes that differ get their own mark visuals, the spine's last.
    DvzAxisStyle marks = style;
    marks.show_spine = true;
    marks.spine_dash.count = 2;
    marks.spine_dash.pattern_px[0] = 3.0f;
    marks.spine_dash.pattern_px[1] = 3.0f;
    AT(dvz_axis_set_style(x_axis, &marks) == DVZ_OK);
    AT(x_axis->mark_extra[0] != NULL && x_axis->mark_extra[1] == NULL);
    AT(_pdg_frame(fx) == 0);
    return 0;
}



/**
 * Run starts, closed rings, dash caps, dots and alpha-once at corners.
 *
 * A NaN row and a closed ring restart the pattern, with negative controls for a continued
 * phase; a round dash cap extends past the dash end where a butt cap does not; a zero-length
 * entry draws round dots; a translucent dash keeps alpha-once at a corner, and two overlapping
 * single-segment paths show that the corner check detects double blending.
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_shape_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    AT(_pdg_scene(fx) == 0);
    const DvzColor white = dvz_color_rgba(255, 255, 255, 255);
    const DvzVisualAttachDesc pixel = _pdg_pixel_attach();
    const DvzStrokeDash base = _pdg_dash(10.0f, 6.0f, DVZ_SEGMENT_CAP_BUTT);

    // A NaN row splits one subpath into two finite runs; the second restarts at x = 128, half a
    // period away from the continued phase.
    vec3 nan_pts[9] = {{8, 8.5f, 0},   {40, 8.5f, 0},  {72, 8.5f, 0},
                       {104, 8.5f, 0}, {NAN, 8.5f, 0}, {128, 8.5f, 0},
                       {168, 8.5f, 0}, {208, 8.5f, 0}, {248, 8.5f, 0}};
    AT(_pdg_points(fx, nan_pts, 9, NULL, 0, white, 6, &base, DVZ_SEGMENT_CAP_BUTT, &pixel));

    // A closed rectangle ring (repeated first point): 170 x 90, perimeter 520, which is half a
    // period past a whole number of periods, so a wrapped phase is detectable.
    vec3 ring[5] = {
        {40, 24.5f, 0}, {210, 24.5f, 0}, {210, 114.5f, 0}, {40, 114.5f, 0}, {40, 24.5f, 0}};
    AT(_pdg_points(fx, ring, 5, NULL, 0, white, 6, &base, DVZ_SEGMENT_CAP_BUTT, &pixel));

    // Round against butt dash caps, and round dots from a zero-length on entry.
    const DvzStrokeDash round_caps = _pdg_dash(10.0f, 14.0f, DVZ_SEGMENT_CAP_ROUND);
    const DvzStrokeDash butt_caps = _pdg_dash(10.0f, 14.0f, DVZ_SEGMENT_CAP_BUTT);
    const DvzStrokeDash dots = _pdg_dash(0.0f, 12.0f, DVZ_SEGMENT_CAP_ROUND);
    vec3 round_pts[2] = {{60, 60.5f, 0}, {196, 60.5f, 0}};
    vec3 butt_pts[2] = {{60, 80.5f, 0}, {196, 80.5f, 0}};
    vec3 dot_pts[2] = {{60, 100.5f, 0}, {196, 100.5f, 0}};
    AT(_pdg_points(
        fx, round_pts, 2, NULL, 0, white, 6, &round_caps, DVZ_SEGMENT_CAP_BUTT, &pixel));
    AT(_pdg_points(fx, butt_pts, 2, NULL, 0, white, 6, &butt_caps, DVZ_SEGMENT_CAP_BUTT, &pixel));
    AT(_pdg_points(fx, dot_pts, 2, NULL, 0, white, 6, &dots, DVZ_SEGMENT_CAP_ROUND, &pixel));

    // Translucent corners inside the ring: a dash across the corner (legs of 33 px), and a round
    // dash cap ending 2 px before the corner. Right of the ring, two separate translucent legs
    // overlap at their shared vertex: the negative control of the corner check.
    const DvzColor half = dvz_color_rgba(255, 255, 255, 128);
    const DvzStrokeDash across = _pdg_dash(50.0f, 10.0f, DVZ_SEGMENT_CAP_BUTT);
    const DvzStrokeDash near_end = _pdg_dash(31.0f, 10.0f, DVZ_SEGMENT_CAP_ROUND);
    const DvzStrokeDash solid = dvz_stroke_dash();
    vec3 v1[3] = {{50, 50, 0}, {80, 36, 0}, {110, 50, 0}};
    vec3 v2[3] = {{120, 50, 0}, {150, 36, 0}, {180, 50, 0}};
    vec3 leg_a[2] = {{220, 100, 0}, {236, 80, 0}};
    vec3 leg_b[2] = {{236, 80, 0}, {252, 100, 0}};
    AT(_pdg_points(fx, v1, 3, NULL, 0, half, 8, &across, DVZ_SEGMENT_CAP_BUTT, &pixel));
    AT(_pdg_points(fx, v2, 3, NULL, 0, half, 8, &near_end, DVZ_SEGMENT_CAP_BUTT, &pixel));
    AT(_pdg_points(fx, leg_a, 2, NULL, 0, half, 8, &solid, DVZ_SEGMENT_CAP_BUTT, &pixel));
    AT(_pdg_points(fx, leg_b, 2, NULL, 0, half, 8, &solid, DVZ_SEGMENT_CAP_BUTT, &pixel));

    AT(_pdg_app(fx) == 0);
    AT(_pdg_frame(fx) == 0);

    // NaN restart.
    PdgRun first = {8.0f, 104.0f, 8, 0.0f, 10.0f, 6.0f, false};
    PdgRun second = {128.0f, 248.0f, 8, 0.0f, 10.0f, 6.0f, false};
    AT(_pdg_check(fx, &first, false) == 0);
    AT(_pdg_check(fx, &second, false) == 0);
    PdgRun second_continued = second;
    second_continued.offset = 120.0f;
    AT(_pdg_check_fails(fx, &second_continued) == 0);

    // Closed ring: the top edge starts the pattern at vertex 0 and the right edge continues
    // across the corner (arc 170 at its start). A ring wrapped onto its own end would start
    // 520 px into the pattern.
    PdgRun top = {44.0f, 206.0f, 24, 4.0f, 10.0f, 6.0f, false};
    PdgRun right = {28.5f, 110.5f, 210, 174.0f, 10.0f, 6.0f, true};
    AT(_pdg_check(fx, &top, false) == 0);
    AT(_pdg_check(fx, &right, false) == 0);
    PdgRun top_wrapped = top;
    top_wrapped.offset = 4.0f + 520.0f;
    AT(_pdg_check_fails(fx, &top_wrapped) == 0);

    // 1.5 px past each dash end on the centerline: lit with a round cap (radius 3), dark with a
    // butt cap. Dots: lit at each dot centre, dark halfway between dots.
    for (uint32_t k = 0; k < 5; k++)
    {
        uint32_t c = 71 + 24 * k;
        AT(fx->rgba[4 * (60 * PDG_W + c)] >= 200);
        AT(fx->rgba[4 * (80 * PDG_W + c)] <= 10);
    }
    for (uint32_t k = 1; k < 10; k++)
    {
        AT(fx->rgba[4 * (100 * PDG_W + 60 + 12 * k)] >= 200);
        AT(fx->rgba[4 * (100 * PDG_W + 66 + 12 * k)] <= 10);
    }

    // Alpha once: the corners are not brighter than a straight part of the same dash.
    uint8_t straight = _pdg_max_red(fx, 61, 66, 41, 46);
    uint8_t corner1 = _pdg_max_red(fx, 74, 86, 28, 42);
    uint8_t corner2 = _pdg_max_red(fx, 144, 156, 28, 42);
    uint8_t overlap = _pdg_max_red(fx, 230, 242, 74, 88);
    log_debug(
        "path dash alpha-once: straight=%u corners=%u,%u overlap=%u", straight, corner1, corner2,
        overlap);
    AT(straight >= 60 && straight <= 220);
    AT(corner1 <= straight + 4);
    AT(corner2 <= straight + 4);
    AT(overlap >= straight + 10);
    return 0;
}



/**
 * Return a view-coordinate point at a panel pixel position of the 256 x 128 panel.
 *
 * @param out output point
 * @param px pixel x
 * @param py pixel y, from the top
 */
static void _pdg_view_point(vec3 out, float px, float py)
{
    out[0] = px / (0.5f * (float)PDG_W) - 1.0f;
    out[1] = 1.0f - py / (0.5f * (float)PDG_H);
    out[2] = 0.0f;
}



/**
 * Dash lengths follow the screen scale: at user scale 2, a 10/6 logical pattern is 20/12
 * physical pixels (negative control: the logical lengths do not match).
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_scale_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    AT(_pdg_scene(fx) == 0);
    vec3 pts[2];
    _pdg_view_point(pts[0], 8.0f, 64.5f);
    _pdg_view_point(pts[1], 248.0f, 64.5f);
    const DvzStrokeDash base = _pdg_dash(10.0f, 6.0f, DVZ_SEGMENT_CAP_BUTT);
    DvzVisualAttachDesc view_attach = dvz_visual_attach_desc();
    view_attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(_pdg_points(
        fx, pts, 2, NULL, 0, dvz_color_rgba(255, 255, 255, 255), 3, &base, DVZ_SEGMENT_CAP_BUTT,
        &view_attach));
    AT(_pdg_app(fx) == 0);
    AT(dvz_view_set_user_scale(fx->view, 2.0f) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    PdgRun physical = {8.0f, 248.0f, 64, 0.0f, 20.0f, 12.0f, false};
    AT(_pdg_check(fx, &physical, false) == 0);
    PdgRun logical = physical;
    logical.on = 10.0f;
    logical.off = 6.0f;
    AT(_pdg_check_fails(fx, &logical) == 0);
    return 0;
}



/**
 * One dashed path attached twice to one panel with different views (APPLY under a zoomed
 * panzoom, and FIXED): each attachment draws its own arcs, and its dash buffers retire on their
 * own when it is detached, then all of them when the path is undashed.
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_attach_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    AT(_pdg_scene(fx) == 0);
    vec3 pts[2];
    _pdg_view_point(pts[0], 72.0f, 48.5f);
    _pdg_view_point(pts[1], 184.0f, 48.5f);
    const DvzStrokeDash base = _pdg_dash(10.0f, 6.0f, DVZ_SEGMENT_CAP_BUTT);
    DvzVisualAttachDesc applied = dvz_visual_attach_desc();
    applied.coord_space = DVZ_VISUAL_COORD_VIEW;
    DvzVisual* path = _pdg_points(
        fx, pts, 2, NULL, 0, dvz_color_rgba(255, 255, 255, 255), 4, &base, DVZ_SEGMENT_CAP_BUTT,
        &applied);
    AT(path != NULL);
    DvzVisualAttachDesc fixed = applied;
    fixed.controller_mode = DVZ_CONTROLLER_FIXED;
    AT(dvz_panel_add_visual(fx->panel, path, &fixed) == DVZ_OK);
    uint64_t serial[2] = {0};
    uint32_t found = 0;
    for (uint32_t i = 0; i < fx->panel->visual_count && found < 2; i++)
        if (fx->panel->visuals[i].visual == path)
            serial[found++] = fx->panel->visuals[i].attach_serial;
    AT(found == 2 && serial[0] != 0 && serial[1] != 0 && serial[0] != serial[1]);

    AT(_pdg_app(fx) == 0);
    DvzPanzoom* pz = dvz_view_panzoom(fx->view, fx->panel, NULL);
    AT(pz != NULL);
    AT(dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f}) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);

    // FIXED keeps the authored pixels; APPLY draws the zoomed copy higher up with its own,
    // screen-space dashes.
    PdgRun fixed_run = {72.0f, 184.0f, 48, 0.0f, 10.0f, 6.0f, false};
    AT(_pdg_check(fx, &fixed_run, false) == 0);
    uint32_t runs = 0;
    uint32_t row = _pdg_brightest_row(fx, 20, 42);
    AT(_pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs) == 0);
    AT(runs >= 10);
    AT(_pdg_dash_buffers(fx, serial[0]) == 4);
    AT(_pdg_dash_buffers(fx, serial[1]) == 4);

    // Detach the FIXED attachment only (as the panel does for its own generated visuals): its
    // buffers retire, the APPLY attachment keeps drawing from its own.
    for (uint32_t i = 0; i < fx->panel->visual_count; i++)
    {
        if (fx->panel->visuals[i].attach_serial != serial[1])
            continue;
        for (uint32_t j = i + 1; j < fx->panel->visual_count; j++)
            fx->panel->visuals[j - 1] = fx->panel->visuals[j];
        fx->panel->visual_count--;
        for (uint32_t j = 0; j < fx->panel->visual_count; j++)
            fx->panel->visuals[j].insertion_index = j;
        break;
    }
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_dash_buffers(fx, serial[1]) == 0);
    AT(_pdg_dash_buffers(fx, serial[0]) == 4);
    AT(_pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs) == 0);
    AT(runs >= 10);
    uint32_t dark_checked[2] = {0};
    AT(_pdg_mismatches(fx, &fixed_run, true, true, dark_checked) == dark_checked[0]);

    // Undashed: every dash buffer retires.
    AT(dvz_path_set_dash(path, NULL) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    AT(_pdg_dash_buffers(fx, 0) == 0);
    return 0;
}



/**
 * Return whether a capture pixel is lit.
 *
 * @param fx fixture holding the capture
 * @param row pixel row
 * @param col pixel column
 * @return whether the red value is at least 128
 */
static bool _pdg_lit(const PdgFixture* fx, uint32_t row, uint32_t col)
{
    return fx->rgba[4 * (row * PDG_W + col)] >= 128;
}



/**
 * Pan a data-space dashed path until its start leaves the view: the dashes move with the data,
 * because the arc is measured from the unclipped start (negative control: a pattern restarted
 * at the clip edge does not match).
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_pan_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    AT(_pdg_scene(fx) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 256.0) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 128.0) == 0);
    PdgRun data = {20.0f, 240.0f, 63, 0.0f, 10.0f, 6.0f, false};
    AT(_pdg_path(fx, &data, 1, 200, DVZ_VISUAL_COORD_DATA) != NULL);
    AT(_pdg_app(fx) == 0);

    AT(_pdg_frame(fx) == 0);
    uint32_t row = _pdg_brightest_row(fx, 40, 90);
    uint32_t start = 0;
    while (start < PDG_W && !_pdg_lit(fx, row, start))
        start++;
    // The domain maps one data unit to one pixel.
    AT(start >= 19 && start <= 21);
    bool before[PDG_W] = {0};
    for (uint32_t c = 0; c < PDG_W; c++)
        before[c] = _pdg_lit(fx, row, c);

    const uint32_t shift = 44;
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, (double)shift, 256.0 + (double)shift) == 0);
    AT(_pdg_frame(fx) == 0);
    uint32_t checked = 0, moved_bad = 0, restart_bad = 0;
    for (uint32_t c = 4; c + shift + 1 < PDG_W && c + shift < 236; c++)
    {
        uint32_t s0 = c + shift;
        if (before[s0 - 1] != before[s0] || before[s0 + 1] != before[s0])
            continue;
        bool now = _pdg_lit(fx, row, c);
        checked++;
        moved_bad += now != before[s0] ? 1u : 0u;
        restart_bad += now != (fmodf((float)c + 0.5f, 16.0f) < 10.0f) ? 1u : 0u;
    }
    AT(checked >= 100);
    AT(moved_bad == 0);
    AT(4 * restart_bad >= checked);
    return 0;
}



/**
 * Zoom a data-space dashed path with a panzoom controller after the first frame: the new view
 * rescans the arcs, so dashes keep their screen length.
 *
 * @param suite test context
 * @param fx fixture
 * @return zero on success
 */
static int _pdg_panzoom_run(TstContext* suite, PdgFixture* fx)
{
    ANN(suite);
    AT(_pdg_scene(fx) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 256.0) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 128.0) == 0);
    PdgRun data = {0.0f, 240.0f, 63, 0.0f, 10.0f, 6.0f, false};
    AT(_pdg_path(fx, &data, 1, 3001, DVZ_VISUAL_COORD_DATA) != NULL);
    AT(_pdg_app(fx) == 0);
    DvzPanzoom* pz = dvz_view_panzoom(fx->view, fx->panel, NULL);
    AT(pz != NULL);

    uint32_t runs = 0;
    AT(_pdg_frame(fx) == 0);
    uint32_t row = _pdg_brightest_row(fx, 40, 90);
    AT(_pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs) == 0);
    AT(runs >= 10);

    AT(dvz_panzoom_zoom(pz, (vec2){2.0f, 1.0f}) == DVZ_OK);
    AT(_pdg_frame(fx) == 0);
    row = _pdg_brightest_row(fx, 40, 90);
    uint32_t bad = _pdg_bad_runs(fx, row, 10.0f, 6.0f, &runs);
    if (bad != 0)
        log_warn("path dash panzoom: %u of %u runs off the pattern after zoom", bad, runs);
    AT(runs >= 6);
    AT(bad == 0);
    return 0;
}



/**
 * Run the dashed path oracle test and release all test ownership on every return.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
static int test_scene_path_dash_gpu(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    PdgFixture fx = {0};
    fx.resources = _test_scientific_resources(suite);
    if (fx.resources.runtime == NULL && fx.resources.gpu_ctx == NULL &&
        fx.resources.window_host == NULL)
    {
        tst_skip(suite, "shared native GPU fixture unavailable");
        return 0;
    }
    DvzAppResources resources = fx.resources;
    for (uint32_t phase = 0; phase < 9; phase++)
    {
        fx = (PdgFixture){0};
        fx.resources = resources;
        int result = 0;
        switch (phase)
        {
        case 0:
            result = _pdg_run(suite, &fx);
            break;
        case 1:
        case 2:
            result = _pdg_view_run(suite, &fx, phase == 2);
            break;
        case 3:
            result = _pdg_axis_run(suite, &fx);
            break;
        case 4:
            result = _pdg_shape_run(suite, &fx);
            break;
        case 5:
            result = _pdg_scale_run(suite, &fx);
            break;
        case 6:
            result = _pdg_attach_run(suite, &fx);
            break;
        case 7:
            result = _pdg_pan_run(suite, &fx);
            break;
        default:
            result = _pdg_panzoom_run(suite, &fx);
            break;
        }
        dvz_free(fx.rgba);
        if (fx.app != NULL)
            dvz_app_destroy(fx.app);
        bool validation_clean =
            result != 0 || dvz_gpu_ctx_error_count(fx.resources.gpu_ctx) == fx.validation_errors;
        if (fx.scene != NULL)
            dvz_scene_destroy(fx.scene);
        if (result != 0)
        {
            log_error("path dash GPU phase %u failed", phase);
            return result;
        }
        AT(validation_clean);
    }
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the dashed path GPU cases on the shared validated GPU fixture.
 *
 * @param suite test suite
 * @param tags case tags
 */
void _test_path_dash_gpu_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE
    _test_scientific_add_gpu_case(suite, "path_dash_gpu", test_scene_path_dash_gpu, tags);
#else
    (void)tags;
#endif
}
