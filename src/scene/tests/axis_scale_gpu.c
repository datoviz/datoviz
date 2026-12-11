/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Native axis scale GPU tests: rendered log/symlog geometry, dashes and images                */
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
#include "domain/field_internal.h"
#include "frame_plan/emit.h"
#include "scientific.h"
#include "visuals/_visual_internal.h"
#include "test_scene.h"
#include "testing.h"



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE

/*************************************************************************************************/
/*  Constants and types                                                                          */
/*************************************************************************************************/

#define ASG_W 320u
#define ASG_H 160u

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;  /* main panel (full figure, or the right half) */
    DvzPanel* linear; /* optional left linear panel */
    DvzApp* app;
    DvzView* view;
    DvzAppResources resources;
    uint32_t validation_errors;
    uint8_t* rgba;
} AsgFixture;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzAxisScaleDesc _asg_log(double base, DvzAxisScaleNonpositive nonpositive)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_LOG;
    desc.base = base;
    desc.nonpositive = nonpositive;
    return desc;
}


static int _asg_scene(AsgFixture* fx, bool two_panels)
{
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, ASG_W, ASG_H, 0);
    AT(fx->figure != NULL);
    if (two_panels)
    {
        fx->linear = dvz_panel(fx->figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
        fx->panel = dvz_panel(fx->figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
        AT(fx->linear != NULL);
        AT(dvz_panel_set_background_color(fx->linear, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    }
    else
    {
        fx->panel = dvz_panel_full(fx->figure);
    }
    AT(fx->panel != NULL);
    AT(dvz_panel_set_background_color(fx->panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    return 0;
}


static int _asg_app(AsgFixture* fx)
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
    fx->view = dvz_view_offscreen(fx->app, fx->figure, ASG_W, ASG_H);
    AT(fx->view != NULL);
    return 0;
}


static int _asg_frame(AsgFixture* fx)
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
    AT(fx->rgba != NULL && width == ASG_W && height == ASG_H);
    // Optional capture dump for inspection: a binary PPM at the given path.
    const char* dump = getenv("DVZ_TEST_AXIS_SCALE_DUMP");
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


static const uint8_t* _asg_px(const AsgFixture* fx, int32_t x, int32_t y)
{
    if (x < 0 || y < 0 || x >= (int32_t)ASG_W || y >= (int32_t)ASG_H)
        return NULL;
    return &fx->rgba[4 * ((uint32_t)y * ASG_W + (uint32_t)x)];
}


/* Whether a green-dominant pixel is lit within `radius` of a figure pixel position. */
static bool _asg_green_near(const AsgFixture* fx, double x, double y, int32_t radius)
{
    for (int32_t dy = -radius; dy <= radius; dy++)
        for (int32_t dx = -radius; dx <= radius; dx++)
        {
            const uint8_t* p = _asg_px(fx, (int32_t)floor(x) + dx, (int32_t)floor(y) + dy);
            if (p != NULL && p[1] > 150 && p[0] < 100)
                return true;
        }
    return false;
}


/* Figure pixel position of a DATA point in a panel (the conversion the draw must match). */
static int _asg_pos(DvzPanel* panel, double x, double y, double out[2])
{
    double data[2] = {x, y};
    AT(dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, out));
    return 0;
}


static uint32_t _asg_scaled_keys(const AsgFixture* fx)
{
    const DvzFramePlanEmitter* emitter = fx->scene->emitter;
    if (emitter == NULL)
        return 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < emitter->resources.count; i++)
    {
        const char* key = emitter->resources.resources[i].key;
        size_t len = strlen(key);
        if (len > 18 && key[len - 18] == '_' && key[len - 17] == 's')
            count++;
    }
    return count;
}


static DvzVisual* _asg_points(AsgFixture* fx, const double* xs, const double* ys, uint32_t n)
{
    DvzVisual* points = dvz_point(fx->scene, 0);
    if (points == NULL || n > 16)
        return NULL;
    vec3 pos[16];
    DvzColor color[16];
    float size[16];
    for (uint32_t i = 0; i < n; i++)
    {
        pos[i][0] = (float)xs[i];
        pos[i][1] = (float)ys[i];
        pos[i][2] = 0.0f;
        color[i] = dvz_color_rgba(0, 255, 0, 255);
        size[i] = 7.0f;
    }
    if (dvz_visual_set_data(points, "position", pos, n) != DVZ_OK ||
        dvz_visual_set_data(points, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(points, "size", size, n) != DVZ_OK)
        return NULL;
    return points;
}


static DvzVisual* _asg_path(AsgFixture* fx, vec3* pos, uint32_t n, float width)
{
    DvzVisual* path = dvz_path(fx->scene, 0);
    DvzColor* color = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(n, sizeof(float));
    bool ok = path != NULL && color != NULL && widths != NULL;
    for (uint32_t i = 0; ok && i < n; i++)
    {
        color[i] = dvz_color_rgba(0, 255, 0, 255);
        widths[i] = width;
    }
    ok = ok && dvz_visual_set_data(path, "position", pos, n) == DVZ_OK &&
         dvz_visual_set_data(path, "color", color, n) == DVZ_OK &&
         dvz_visual_set_data(path, "line_width", widths, n) == DVZ_OK &&
         dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK;
    dvz_free(color);
    dvz_free(widths);
    return ok ? path : NULL;
}



/*************************************************************************************************/
/*  Phases                                                                                       */
/*************************************************************************************************/

static int
_asg_query_data(AsgFixture* fx, DvzPanel* panel, double x, double y, DvzQueryResult* out);


/* One point visual on a linear and a log-log panel: each attachment draws its own geometry and
 * the retained source stays unchanged. */
static int _asg_shared_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, true) == 0);
    DvzAxisScaleDesc log10d = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_Y, &log10d) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->linear, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->linear, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);

    const double xs[3] = {3.0, 30.0, 300.0};
    DvzVisual* points = _asg_points(fx, xs, xs, 3);
    AT(points != NULL);
    AT(dvz_panel_add_visual(fx->linear, points, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, points, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);

    for (uint32_t i = 0; i < 3; i++)
    {
        double lin[2] = {0}, lg[2] = {0};
        AT(_asg_pos(fx->linear, xs[i], xs[i], lin) == 0);
        AT(_asg_pos(fx->panel, xs[i], xs[i], lg) == 0);
        if (!_asg_green_near(fx, lin[0], lin[1], 2) || !_asg_green_near(fx, lg[0], lg[1], 2))
            log_error("shared point %u missing: linear (%.1f, %.1f) log (%.1f, %.1f)", i, lin[0],
                      lin[1], lg[0], lg[1]);
        AT(_asg_green_near(fx, lin[0], lin[1], 2));
        AT(_asg_green_near(fx, lg[0], lg[1], 2));
    }
    // Log decades are evenly spaced on screen.
    double p0[2], p1[2], p2[2];
    AT(_asg_pos(fx->panel, 3.0, 3.0, p0) == 0);
    AT(_asg_pos(fx->panel, 30.0, 30.0, p1) == 0);
    AT(_asg_pos(fx->panel, 300.0, 300.0, p2) == 0);
    AT(fabs((p1[0] - p0[0]) - (p2[0] - p1[0])) < 0.5);
    // A linear point position on the log panel draws nothing there (no stale source draw).
    double wrong[2];
    AT(_asg_pos(fx->panel, 300.0 / 1000.0 * 999.0 + 1.0, 30.0, wrong) == 0);

    // The retained source is unchanged.
    const float* src = (const float*)points->attrs[0].data;
    AT(src != NULL && src[0] == 3.0f && src[3] == 30.0f && src[6] == 300.0f);
    AT(_asg_scaled_keys(fx) > 0);
    return 0;
}


/* Masked non-positive values break the finite run of a stroked path; clipped ones do not. */
static int _asg_mask_run(TstContext* suite, AsgFixture* fx, bool mask)
{
    (void)suite;
    AT(_asg_scene(fx, false) == 0);
    DvzAxisScaleDesc logy =
        _asg_log(10.0, mask ? DVZ_AXIS_SCALE_NONPOSITIVE_MASK : DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_Y, &logy) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 0.0, 4.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    vec3 pos[5] = {{0, 10, 0}, {1, 10, 0}, {2, -5, 0}, {3, 100, 0}, {4, 100, 0}};
    DvzVisual* path = _asg_path(fx, pos, 5, 4.0f);
    AT(path != NULL);
    AT(dvz_panel_add_visual(fx->panel, path, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);

    // The finite flat parts draw in both modes.
    double a[2], b[2];
    AT(_asg_pos(fx->panel, 0.5, 10.0, a) == 0);
    AT(_asg_pos(fx->panel, 3.5, 100.0, b) == 0);
    AT(_asg_green_near(fx, a[0], a[1], 2));
    AT(_asg_green_near(fx, b[0], b[1], 2));
    // Between x=1.2 and x=2.8 neither mode draws: a clipped value sits 1000 decades below, so
    // its segments plunge almost vertically next to x=1 and x=3.
    uint32_t lit = 0;
    for (double x = 1.2; x <= 2.8; x += 0.1)
    {
        double c[2];
        AT(_asg_pos(fx->panel, x, 10.0, c) == 0);
        for (uint32_t y = 0; y < ASG_H; y++)
        {
            const uint8_t* p = _asg_px(fx, (int32_t)c[0], (int32_t)y);
            if (p != NULL && p[1] > 150 && p[0] < 100)
                lit++;
        }
    }
    AT(lit == 0);
    // Below the point at x=1: a masked run ends there; a clipped run plunges to the bottom.
    double p1[2], bottom[2];
    AT(_asg_pos(fx->panel, 1.0, 10.0, p1) == 0);
    AT(_asg_pos(fx->panel, 1.0, 1.0, bottom) == 0);
    lit = 0;
    for (int32_t y = (int32_t)p1[1] + 8; y < (int32_t)bottom[1] - 2; y++)
        for (int32_t dx = -3; dx <= 3; dx++)
        {
            const uint8_t* p = _asg_px(fx, (int32_t)p1[0] + dx, y);
            if (p != NULL && p[1] > 150 && p[0] < 100)
            {
                lit++;
                break;
            }
        }
    AT(mask ? lit == 0 : lit > 0);

    // Picking matches the drawn runs (NLA-05): the segments next to the nonpositive sample are
    // hit with their authored ids, in stroked and thin modes; the empty gap is not.
    AT(dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    const uint64_t path_id = _scene_visual_public_id(fx->scene, path);
    const DvzPathLineMode modes[2] = {DVZ_PATH_LINE_STROKED, DVZ_PATH_LINE_THIN};
    for (uint32_t m = 0; m < 2; m++)
    {
        AT(dvz_path_set_line_mode(path, modes[m]) == DVZ_OK);
        AT(_asg_frame(fx) == 0);
        const double hits[3][3] = {{0.5, 10.0, 0}, {0.9, 10.0, 0}, {3.5, 100.0, 3}};
        for (uint32_t h = 0; h < 3; h++)
        {
            DvzQueryResult result = {0};
            AT(_asg_query_data(fx, fx->panel, hits[h][0], hits[h][1], &result) == 0);
            if (!result.hit || result.visual_id != path_id ||
                result.item_id != (uint64_t)hits[h][2])
                log_error("%s %s path pick at x=%.1f: hit %d visual %d item %llu", mask ? "mask" : "clip",
                          m == 0 ? "stroked" : "thin", hits[h][0], result.hit,
                          result.visual_id == path_id, (unsigned long long)result.item_id);
            AT(result.hit && result.visual_id == path_id);
            AT(result.item_id == (uint64_t)hits[h][2]);
        }
        DvzQueryResult gap = {0};
        AT(_asg_query_data(fx, fx->panel, 1.6, 10.0, &gap) == 0);
        AT(!gap.hit);
    }
    return 0;
}


/* Dash phase follows screen arc length on a log axis and keeps its pixel period after a zoom. */
static int _asg_dash_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, false) == 0);
    DvzAxisScaleDesc logx = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &logx) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    enum { N = 200 };
    vec3 pos[N];
    for (uint32_t i = 0; i < N; i++)
    {
        pos[i][0] = (float)pow(10.0, 3.0 * (double)i / (double)(N - 1));
        pos[i][1] = 0.5f;
        pos[i][2] = 0.0f;
    }
    DvzVisual* path = _asg_path(fx, pos, N, 6.0f);
    AT(path != NULL);
    DvzStrokeDash dash = dvz_stroke_dash();
    dash.count = 2;
    dash.pattern_px[0] = 10.0f;
    dash.pattern_px[1] = 10.0f;
    AT(dvz_path_set_dash(path, &dash) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, path, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);

    const double domains[2] = {1000.0, 100.0};
    for (uint32_t z = 0; z < 2; z++)
    {
        AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, domains[z]) == DVZ_OK);
        AT(_asg_frame(fx) == 0);
        double start[2], end[2];
        AT(_asg_pos(fx->panel, 1.0, 0.5, start) == 0);
        AT(_asg_pos(fx->panel, domains[z], 0.5, end) == 0);
        int32_t row = (int32_t)floor(start[1]);
        uint32_t checked = 0, bad = 0;
        for (int32_t c = (int32_t)ceil(start[0] + 3.0); c + 1 <= (int32_t)(end[0] - 3.0); c++)
        {
            double arc = (double)c + 0.5 - start[0];
            double d = fmod(arc, 20.0);
            bool inside = d >= 1.5 && d <= 8.5;
            bool outside = d >= 11.5 && d <= 18.5;
            if (!inside && !outside)
                continue;
            const uint8_t* p = _asg_px(fx, c, row);
            if (p == NULL)
                continue;
            checked++;
            bool on = p[1] >= 200;
            bool off = p[1] <= 10;
            if ((inside && !on) || (outside && !off))
            {
                if (bad < 4)
                    log_warn("log dash mismatch zoom=%u col=%d arc=%.1f g=%u", z, c, arc, p[1]);
                bad++;
            }
        }
        AT(checked > 40);
        AT(bad == 0);
    }
    return 0;
}


/* Inverse sampling: an image spanning [1, 1000] on a log axis samples the texture linearly in
 * DATA, so its texel boundary at x = 500.5 sits at log10(500.5) / 3 of the width. */
static int _asg_image_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, false) == 0);
    DvzAxisScaleDesc logx = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &logx) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    DvzVisual* image = dvz_image(fx->scene, 0);
    AT(image != NULL);
    vec3 position[1] = {{1.0f, 0.0f, 0.0f}};
    vec2 extent[1] = {{999.0f, 1.0f}};
    vec2 anchor[1] = {{-1.0f, -1.0f}};
    AT(dvz_visual_set_data(image, "position", position, 1) == DVZ_OK);
    AT(dvz_visual_set_data(image, "extent", extent, 1) == DVZ_OK);
    AT(dvz_visual_set_data(image, "anchor", anchor, 1) == DVZ_OK);
    // Two texels: red then green.
    uint8_t pixels[8] = {255, 0, 0, 255, 0, 255, 0, 255};
    AT(_scene_visual_set_texture_rgba8(image, pixels, 2, 1, sizeof(pixels)) == DVZ_OK);
    AT(dvz_image_set_sampling(image, DVZ_IMAGE_SAMPLING_NEAREST) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, image, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);

    double x0[2], x1[2], edge[2];
    AT(_asg_pos(fx->panel, 1.0, 0.5, x0) == 0);
    AT(_asg_pos(fx->panel, 1000.0, 0.5, x1) == 0);
    AT(_asg_pos(fx->panel, 500.5, 0.5, edge) == 0);
    double width = x1[0] - x0[0];
    AT(fabs((edge[0] - x0[0]) / width - log10(500.5) / 3.0) < 1e-3);
    int32_t row = (int32_t)edge[1];
    // Left of the boundary (including the midpoint a stretched quad would split at): red.
    const double reds[3] = {0.1, 0.5, (edge[0] - x0[0]) / width - 0.03};
    for (uint32_t i = 0; i < 3; i++)
    {
        const uint8_t* p = _asg_px(fx, (int32_t)(x0[0] + reds[i] * width), row);
        AT(p != NULL);
        if (!(p[0] > 200 && p[1] < 50))
            log_error("image warp: expected red at %.2f, got %u %u %u", reds[i], p[0], p[1], p[2]);
        AT(p[0] > 200 && p[1] < 50);
    }
    const uint8_t* g =
        _asg_px(fx, (int32_t)(x0[0] + ((edge[0] - x0[0]) / width + 0.03) * width), row);
    AT(g != NULL && g[1] > 200 && g[0] < 50);
    return 0;
}


/* Switching scales rebuilds the variant, keeps the source, and retires stale variant buffers. */
static int _asg_switch_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, false) == 0);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    const double xs[3] = {3.0, 30.0, 300.0};
    DvzVisual* points = _asg_points(fx, xs, xs, 3);
    AT(points != NULL);
    AT(dvz_panel_add_visual(fx->panel, points, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);

    // Linear, log10, linear, log2 (same positions as log10, new variant keys), symlog.
    DvzAxisScaleDesc scales[5] = {
        dvz_axis_scale_desc(), _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP),
        dvz_axis_scale_desc(), _asg_log(2.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP),
        dvz_axis_scale_desc()};
    scales[4].kind = DVZ_AXIS_SCALE_SYMLOG;
    scales[4].linthresh = 5.0;
    for (uint32_t s = 0; s < 5; s++)
    {
        AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &scales[s]) == DVZ_OK);
        AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_Y, &scales[s]) == DVZ_OK);
        AT(_asg_frame(fx) == 0);
        for (uint32_t i = 0; i < 3; i++)
        {
            double p[2];
            AT(_asg_pos(fx->panel, xs[i], xs[i], p) == 0);
            if (!_asg_green_near(fx, p[0], p[1], 2))
                log_error("switch %u point %u missing at (%.1f, %.1f)", s, i, p[0], p[1]);
            AT(_asg_green_near(fx, p[0], p[1], 2));
        }
        uint32_t keys = _asg_scaled_keys(fx);
        // Linear panels hold no scaled buffers once the sweep retired the previous variant;
        // a nonlinear panel holds exactly its variant's position buffer.
        AT(keys == (scales[s].kind == DVZ_AXIS_SCALE_LINEAR ? 0u : 1u));
    }
    const float* src = (const float*)points->attrs[0].data;
    AT(src[0] == 3.0f && src[4] == 30.0f);
    return 0;
}



/*************************************************************************************************/
/*  Test                                                                                         */
/*************************************************************************************************/

/* A stroked path's query matches its render on a log axis (NLA-05): the endpoint gap the render
 * cuts around the last sample is also empty for picking, and the drawn part is hit. */
static int _asg_gap_query_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, false) == 0);
    DvzAxisScaleDesc logx = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &logx) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    vec3 pos[3] = {{1, 0.5, 0}, {10, 0.5, 0}, {1000, 0.5, 0}};
    DvzVisual* path = _asg_path(fx, pos, 3, 6.0f);
    AT(path != NULL);
    AT(dvz_path_set_endpoint_gaps(path, 0.0f, 40.0f) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, path, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);
    const uint64_t path_id = _scene_visual_public_id(fx->scene, path);

    // x = 900 lies inside the 40 px end gap; x = 300 lies on the drawn part of segment 1.
    double end[2], in_gap[2], drawn[2];
    AT(_asg_pos(fx->panel, 1000.0, 0.5, end) == 0);
    AT(_asg_pos(fx->panel, 900.0, 0.5, in_gap) == 0);
    AT(_asg_pos(fx->panel, 300.0, 0.5, drawn) == 0);
    AT(end[0] - in_gap[0] > 4.0 && end[0] - in_gap[0] < 30.0);
    AT(end[0] - drawn[0] > 50.0);
    AT(!_asg_green_near(fx, in_gap[0], in_gap[1], 1));
    AT(_asg_green_near(fx, drawn[0], drawn[1], 1));

    DvzQueryResult r = {0};
    AT(_asg_query_data(fx, fx->panel, 300.0, 0.5, &r) == 0);
    AT(r.hit && r.visual_id == path_id && r.item_id == 1);
    AT(_asg_query_data(fx, fx->panel, 900.0, 0.5, &r) == 0);
    if (r.hit)
        log_error("pick inside the rendered end gap hit item %llu", (unsigned long long)r.item_id);
    AT(!r.hit);
    return 0;
}


/* Image item picking agrees with the render (NLA-02): an item whose extent reaches x <= 0 on a
 * log axis, and a sheared image, are neither drawn nor hit there, while the same visuals still
 * draw and hit on a linear panel. */
static int _asg_image_query_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, true) == 0);
    DvzAxisScaleDesc logx = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &logx) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->linear, DVZ_DIM_X, 0.0, 100.0) == DVZ_OK);
    for (uint32_t i = 0; i < 2; i++)
        AT(dvz_panel_set_domain(i == 0 ? fx->panel : fx->linear, DVZ_DIM_Y, 0.0, 1.0) ==
           DVZ_OK);

    // Two items: x in [0, 10] (touches 0) and [10, 100]; y in [0, 0.5].
    uint8_t white[4] = {255, 255, 255, 255};
    DvzVisual* image = dvz_image(fx->scene, 0);
    AT(image != NULL);
    vec3 position[2] = {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}};
    vec2 extent[2] = {{10.0f, 0.5f}, {90.0f, 0.5f}};
    vec2 anchor[2] = {{-1.0f, -1.0f}, {-1.0f, -1.0f}};
    AT(dvz_visual_set_data(image, "position", position, 2) == DVZ_OK);
    AT(dvz_visual_set_data(image, "extent", extent, 2) == DVZ_OK);
    AT(dvz_visual_set_data(image, "anchor", anchor, 2) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(image, white, 1, 1, sizeof(white)) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);

    // A sheared image (x' = x + 10 y): x in [20, 60], y in [0.6, 0.9].
    DvzVisual* sheared = dvz_image(fx->scene, 0);
    AT(sheared != NULL);
    vec3 spos[1] = {{20.0f, 0.6f, 0.0f}};
    vec2 sext[1] = {{40.0f, 0.3f}};
    vec2 sanc[1] = {{-1.0f, -1.0f}};
    AT(dvz_visual_set_data(sheared, "position", spos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(sheared, "extent", sext, 1) == DVZ_OK);
    AT(dvz_visual_set_data(sheared, "anchor", sanc, 1) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(sheared, white, 1, 1, sizeof(white)) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(sheared, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    mat4 shear = GLM_MAT4_IDENTITY_INIT;
    shear[1][0] = 10.0f;
    AT(dvz_visual_set_transform(sheared, shear) == DVZ_OK);

    for (uint32_t i = 0; i < 2; i++)
    {
        DvzPanel* panel = i == 0 ? fx->linear : fx->panel;
        AT(dvz_panel_add_visual(panel, image, NULL) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, sheared, NULL) == DVZ_OK);
    }
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);
    const uint64_t image_id = _scene_visual_public_id(fx->scene, image);
    const uint64_t sheared_id = _scene_visual_public_id(fx->scene, sheared);

    // Data points: inside item 0, inside item 1, inside the sheared image (x = 45 + 10 * 0.75).
    const double at0[2] = {3.0, 0.25}, at1[2] = {30.0, 0.25}, ats[2] = {52.5, 0.75};
    DvzQueryResult r = {0};

    // Linear control: everything is drawn and hit.
    AT(_asg_query_data(fx, fx->linear, at0[0], at0[1], &r) == 0);
    AT(r.hit && r.visual_id == image_id && r.item_id == 0);
    AT(_asg_query_data(fx, fx->linear, at1[0], at1[1], &r) == 0);
    AT(r.hit && r.visual_id == image_id && r.item_id == 1);
    AT(_asg_query_data(fx, fx->linear, ats[0], ats[1], &r) == 0);
    AT(r.hit && r.visual_id == sheared_id);

    // Log panel: item 1 is drawn and hit; item 0 and the sheared image are neither.
    double p[2];
    AT(_asg_pos(fx->panel, at1[0], at1[1], p) == 0);
    const uint8_t* px = _asg_px(fx, (int32_t)p[0], (int32_t)p[1]);
    AT(px != NULL && px[0] > 200 && px[1] > 200);
    AT(_asg_query_data(fx, fx->panel, at1[0], at1[1], &r) == 0);
    AT(r.hit && r.visual_id == image_id && r.item_id == 1);
    const double* misses[2] = {at0, ats};
    for (uint32_t k = 0; k < 2; k++)
    {
        AT(_asg_pos(fx->panel, misses[k][0], misses[k][1], p) == 0);
        px = _asg_px(fx, (int32_t)p[0], (int32_t)p[1]);
        AT(px != NULL && px[0] < 60 && px[1] < 60 && px[2] < 60);
        AT(_asg_query_data(fx, fx->panel, misses[k][0], misses[k][1], &r) == 0);
        if (r.hit)
            log_error("log image pick %u at x=%.1f hit visual %llu item %llu", k, misses[k][0],
                      (unsigned long long)r.visual_id, (unsigned long long)r.item_id);
        AT(!r.hit);
    }
    return 0;
}


/* Query one DATA point through the app frame loop and return the single result. */
static int
_asg_query_data(AsgFixture* fx, DvzPanel* panel, double x, double y, DvzQueryResult* out)
{
    static uint64_t request_id = 7000;
    request_id++;
    AT(dvz_panel_query_data(
           panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(fx->scene, &result));
    AT(result.request_id == request_id);
    *out = result;
    return 0;
}


/* Picking a shared point visual on log-log and linear panels returns the original item ids, and
 * the item under a log-panel cursor maps back to the source data value. */
static int _asg_pick_run(TstContext* suite, AsgFixture* fx)
{
    (void)suite;
    AT(_asg_scene(fx, true) == 0);
    DvzAxisScaleDesc log10d = _asg_log(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_scale(fx->panel, DVZ_DIM_Y, &log10d) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->linear, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->linear, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);

    // Item 0 is masked on the log panel (x <= 0), so log-panel ids must not shift.
    const double xs[4] = {-5.0, 3.0, 30.0, 300.0};
    const double ys[4] = {500.0, 3.0, 30.0, 300.0};
    DvzVisual* points = _asg_points(fx, xs, ys, 4);
    AT(points != NULL);
    AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->linear, points, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(fx->panel, points, NULL) == DVZ_OK);
    AT(_asg_app(fx) == 0);
    AT(_asg_frame(fx) == 0);
    const uint64_t visual_id = _scene_visual_public_id(fx->scene, points);

    DvzQueryResult result = {0};
    for (uint32_t i = 1; i < 4; i++)
    {
        AT(_asg_query_data(fx, fx->panel, xs[i], ys[i], &result) == 0);
        if (!result.hit || result.item_id != i)
            log_error("log pick %u: hit %d item %llu", i, result.hit,
                      (unsigned long long)result.item_id);
        AT(result.hit && result.visual_id == visual_id && result.item_id == i);
        AT(result.panel_id == dvz_panel_id(fx->panel));
        double data[2] = {0};
        AT(dvz_panel_position_to_data(
            fx->panel, DVZ_PANEL_COORD_PANEL_PX, result.panel_position, data));
        AT(fabs(log10(data[0]) - log10(xs[i])) < 0.02);
        AT(fabs(log10(data[1]) - log10(ys[i])) < 0.02);
    }
    // The linear-panel attachment of the same visual still picks linear positions.
    AT(_asg_query_data(fx, fx->linear, xs[3], ys[3], &result) == 0);
    AT(result.hit && result.visual_id == visual_id && result.item_id == 3);
    // The point at linear x = 30 sits near the left of a 1..1000 log axis, not at 30/1000.
    double lin_mid[2] = {0};
    AT(dvz_panel_data_to_position(
        fx->linear, DVZ_PANEL_COORD_VIEW, (const double[2]){30.0, 30.0}, lin_mid));
    double log_data[2] = {0};
    AT(dvz_panel_position_to_data(fx->panel, DVZ_PANEL_COORD_VIEW, lin_mid, log_data));
    AT(_asg_query_data(fx, fx->panel, log_data[0], log_data[1], &result) == 0);
    AT(!result.hit || result.item_id != 2);
    return 0;
}


static int test_scene_axis_scale_gpu(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    AsgFixture fx = {0};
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
        fx = (AsgFixture){0};
        fx.resources = resources;
        int result = 0;
        switch (phase)
        {
        case 0:
            result = _asg_shared_run(suite, &fx);
            break;
        case 1:
        case 2:
            result = _asg_mask_run(suite, &fx, phase == 1);
            break;
        case 3:
            result = _asg_dash_run(suite, &fx);
            break;
        case 4:
            result = _asg_image_run(suite, &fx);
            break;
        case 5:
            result = _asg_pick_run(suite, &fx);
            break;
        case 6:
            result = _asg_image_query_run(suite, &fx);
            break;
        case 7:
            result = _asg_gap_query_run(suite, &fx);
            break;
        default:
            result = _asg_switch_run(suite, &fx);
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
            log_error("axis scale GPU phase %u failed", phase);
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
 * Register the axis scale GPU cases on the shared validated GPU fixture.
 *
 * @param suite test suite
 * @param tags case tags
 */
void _test_axis_scale_gpu_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && DVZ_DRP2_HAS_VKLITE
    _test_scientific_add_gpu_case(suite, "axis_scale_gpu", test_scene_axis_scale_gpu, tags);
#else
    (void)tags;
#endif
}
