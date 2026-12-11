/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Testing: images on projected (POLAR) panels, ARCH-XFORM-1 X3                                 */
/*************************************************************************************************/

/*
 * An image item on a POLAR panel is drawn as a quad covering its projected sector; the fragment
 * stage inverts the projection and the radius scale and samples the texture linearly in DATA.
 * The native GPU frame is compared with a float64 CPU reference built from the panel read-out:
 * every pixel whose center and four half-pixel neighbors map to the same texel (or all outside
 * the item) must show that texel. The same scenes are exported as WebGPU streams with probe
 * expectations for browser replay.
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
#include "datoviz/scene.h"
#include "domain/field_internal.h"
#include "frame_plan/emit.h"
#include "paint_capture.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"
#include "visuals/registry/registry.h"



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

/*************************************************************************************************/
/*  Scenes                                                                                       */
/*************************************************************************************************/

#define CI_PI 3.14159265358979323846
#define CI_TW 4u
#define CI_TH 2u

static const DvzColor CI_TEXELS[CI_TW * CI_TH] = {
    {255, 0, 0, 255},   {0, 255, 0, 255},   {0, 0, 255, 255},     {255, 255, 0, 255},
    {255, 0, 255, 255}, {0, 255, 255, 255}, {255, 255, 255, 255}, {255, 128, 0, 255},
};


typedef struct
{
    const char* name;
    double offset, direction, origin; /* POLAR parameters */
    bool log_radius;
    double domain_r[2];
    double x0, x1, y0, y1; /* DATA item rectangle: angles x, radii y */
} CiCase;


static const CiCase CI_CASES[] = {
    // Compass orientation, linear radius with a hole below r0.
    {"oriented", CI_PI / 2, -1.0, 0.0, false, {0.0, 1.0}, 0.3, 4.9, 0.2, 0.95},
    // Mirrored item (x1 < x0) on a log radius: texture rows linear in DATA radius.
    {"log_flipped", 0.4, 1.0, 1.0, true, {1.0, 100.0}, 5.5, 1.5, 2.0, 90.0},
    // Full turn down to the pole.
    {"full_turn", 0.0, 1.0, 0.0, false, {0.0, 1.0}, 0.0, 2 * CI_PI, 0.0, 1.0},
};


typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzVisual* image;
} CiScene;


static bool _ci_scene(const CiCase* c, CiScene* out)
{
    out->scene = dvz_scene();
    out->figure = dvz_figure(out->scene, PO_SIZE, PO_SIZE, 0);
    out->panel = dvz_panel(out->figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    if (out->panel == NULL ||
        dvz_panel_set_background_color(out->panel, dvz_color_rgba(0, 0, 0, 255)) != DVZ_OK)
        return false;
    if (c->log_radius)
    {
        DvzAxisScaleDesc log10d = dvz_axis_scale_desc();
        log10d.kind = DVZ_AXIS_SCALE_LOG;
        log10d.base = 10.0;
        if (dvz_panel_set_scale(out->panel, DVZ_DIM_Y, &log10d) != DVZ_OK)
            return false;
    }
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    view.padding = 0.0;
    view.has_domain_x = true;
    view.has_domain_y = true;
    view.domain_x[0] = 0.0;
    view.domain_x[1] = 2 * CI_PI;
    view.domain_y[0] = c->domain_r[0];
    view.domain_y[1] = c->domain_r[1];
    if (dvz_panel_set_view2d(out->panel, &view) != DVZ_OK)
        return false;
    DvzCoordTransformDesc polar = dvz_coord_transform_desc();
    polar.kind = DVZ_COORD_TRANSFORM_POLAR;
    polar.params[0] = c->offset;
    polar.params[1] = c->direction;
    polar.params[2] = c->origin;
    if (dvz_panel_set_coord_transform(out->panel, &polar) != DVZ_OK)
        return false;

    out->image = dvz_image(out->scene, 0);
    vec3 position[1] = {{(float)c->x0, (float)c->y0, 0.0f}};
    vec2 extent[1] = {{(float)(c->x1 - c->x0), (float)(c->y1 - c->y0)}};
    vec2 anchor[1] = {{-1.0f, -1.0f}};
    return out->image != NULL &&
           dvz_visual_set_data(out->image, "position", position, 1) == DVZ_OK &&
           dvz_visual_set_data(out->image, "extent", extent, 1) == DVZ_OK &&
           dvz_visual_set_data(out->image, "anchor", anchor, 1) == DVZ_OK &&
           _scene_visual_set_texture_rgba8(
               out->image, (const uint8_t*)CI_TEXELS, CI_TW, CI_TH, (DvzSize)CI_TW * CI_TH * 4) ==
               DVZ_OK &&
           dvz_image_set_sampling(out->image, DVZ_IMAGE_SAMPLING_NEAREST) == DVZ_OK &&
           dvz_visual_set_query_capabilities(out->image, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK &&
           dvz_panel_add_visual(out->panel, out->image, NULL) == DVZ_OK &&
           dvz_panel_visual_coord_supported(out->panel, out->image);
}



/*************************************************************************************************/
/*  Float64 CPU reference                                                                        */
/*************************************************************************************************/

/*
 * Texel index of a figure pixel position, or -1 outside the item, or -2 where rho is tiny. The
 * negative control mirrors the angle mapping inside the item.
 */
static int32_t
_ci_reference_ex(const CiScene* s, const CiCase* c, double fx, double fy, bool mirror)
{
    double data[2] = {0};
    if (!dvz_panel_position_to_data(
            s->panel, DVZ_PANEL_COORD_FIGURE_PX, (double[2]){fx, fy}, data))
        return -1;
    if (!isfinite(data[0]) || !isfinite(data[1]))
        return -1;
    // rho >= 1e-3 rho_max only (the f32 angle is ill-conditioned at the pole).
    const double rf = c->log_radius ? log10(data[1]) : data[1];
    const double r0 = c->log_radius ? log10(c->domain_r[0]) : c->origin;
    const double rmax = c->log_radius ? log10(c->domain_r[1]) - r0 : c->domain_r[1] - r0;
    if (rf - r0 < 1e-3 * rmax)
        return -2;
    // Angle relative to the item start, in [0, 2 pi).
    const double start = fmin(c->x0, c->x1), extent = c->x1 - c->x0;
    double d = fmod(data[0] - start, 2 * CI_PI);
    if (d < 0)
        d += 2 * CI_PI;
    double tx = d / fabs(extent);
    tx = extent < 0 ? 1.0 - tx : tx;
    tx = mirror ? 1.0 - tx : tx;
    const double ty = (data[1] - c->y0) / (c->y1 - c->y0);
    if (!(tx >= 0 && tx <= 1 && ty >= 0 && ty <= 1))
        return -1;
    const float* uv = _visual_family_state(s->image)->image_gpu.texcoords;
    const double u = uv[0] + tx * (uv[10] - uv[0]);
    const double v = uv[1] + ty * (uv[11] - uv[1]);
    int32_t ix = (int32_t)floor(u * CI_TW), iy = (int32_t)floor(v * CI_TH);
    ix = ix < 0 ? 0 : (ix >= (int32_t)CI_TW ? (int32_t)CI_TW - 1 : ix);
    iy = iy < 0 ? 0 : (iy >= (int32_t)CI_TH ? (int32_t)CI_TH - 1 : iy);
    return iy * (int32_t)CI_TW + ix;
}


static int32_t _ci_reference(const CiScene* s, const CiCase* c, double fx, double fy)
{
    return _ci_reference_ex(s, c, fx, fy, false);
}


/* Reference of a pixel when its center and four half-pixel neighbors agree, else -3. */
static int32_t _ci_reference_pixel(const CiScene* s, const CiCase* c, uint32_t x, uint32_t y)
{
    const double cx = x + 0.5, cy = y + 0.5;
    const int32_t ref = _ci_reference(s, c, cx, cy);
    const double off[4][2] = {{-0.5, 0}, {0.5, 0}, {0, -0.5}, {0, 0.5}};
    for (uint32_t k = 0; k < 4; k++)
        if (_ci_reference(s, c, cx + off[k][0], cy + off[k][1]) != ref)
            return -3;
    return ref;
}


static PoWork _ci_work(int32_t texel)
{
    PoWork w = {0};
    _po_over(false, &w, texel >= 0 ? CI_TEXELS[texel] : dvz_color_rgba(0, 0, 0, 255));
    return w;
}


/*
 * Compare every unambiguous pixel with the reference (native), and record one probe per texel
 * plus outside probes as browser expectations (both modes).
 */
static int _ci_run(PoCapture* capture, const CiCase* c, uint8_t* pixels)
{
    CiScene s = {0};
    AT(_ci_scene(c, &s));
    dvz_snprintf(capture->name, sizeof(capture->name), "xform_image_%s", c->name);
    AT(_po_capture(capture, s.figure, false, pixels));

    // Probe the pixel nearest each texel center, and two outside pixels.
    double best[CI_TW * CI_TH + 1][3];
    for (uint32_t t = 0; t < CI_TW * CI_TH + 1; t++)
        best[t][0] = -1.0;
    uint32_t compared = 0, mismatches = 0, inside = 0, control = 0;
    for (uint32_t y = 0; y < PO_SIZE; y++)
        for (uint32_t x = 0; x < PO_SIZE; x++)
        {
            const int32_t ref = _ci_reference_pixel(&s, c, x, y);
            if (ref < -1)
                continue;
            inside += ref >= 0;
            // Distance to the nearest ambiguous neighbor ranks probe candidates.
            double margin = 10.0;
            for (int32_t dy = -3; dy <= 3; dy++)
                for (int32_t dx = -3; dx <= 3; dx++)
                {
                    const int32_t nx = (int32_t)x + dx, ny = (int32_t)y + dy;
                    if (nx < 0 || ny < 0 || nx >= PO_SIZE || ny >= PO_SIZE)
                        continue;
                    if (_ci_reference(&s, c, nx + 0.5, ny + 0.5) != ref)
                        margin = fmin(margin, hypot(dx, dy));
                }
            const uint32_t slot = ref >= 0 ? (uint32_t)ref : CI_TW * CI_TH;
            if (margin > 2.5 && margin > best[slot][0])
            {
                best[slot][0] = margin;
                best[slot][1] = x;
                best[slot][2] = y;
            }
            if (pixels == NULL)
                continue;
            compared++;
            const PoWork want = _ci_work(ref);
            const uint8_t* p = &pixels[4 * (y * PO_SIZE + x)];
            bool ok = true;
            for (uint32_t i = 0; i < 3; i++)
                ok = ok && abs((int)p[i] - _po_byte(false, &want, i)) <= PO_TOL;
            // Negative control: the mirrored angle mapping disagrees with the frame.
            const PoWork wrong = _ci_work(_ci_reference_ex(&s, c, x + 0.5, y + 0.5, true));
            bool same = true;
            for (uint32_t i = 0; i < 3; i++)
                same = same && abs((int)p[i] - _po_byte(false, &wrong, i)) <= PO_TOL;
            control += !same;
            if (!ok)
            {
                if (mismatches < 8)
                    log_warn(
                        "xform image %s: pixel (%u, %u) RGB %u,%u,%u, reference texel %d", c->name,
                        x, y, p[0], p[1], p[2], ref);
                mismatches++;
            }
        }
    uint32_t probes = 0;
    for (uint32_t t = 0; t < CI_TW * CI_TH + 1; t++)
    {
        if (best[t][0] < 0.0)
            continue;
        const uint32_t x = (uint32_t)best[t][1], y = (uint32_t)best[t][2];
        const int32_t ref = t < CI_TW * CI_TH ? (int32_t)t : -1;
        const PoWork want = _ci_work(ref);
        char label[64];
        dvz_snprintf(label, sizeof(label), "%s texel %d", c->name, ref);
        _po_expect(capture, false, x, y, &want, NULL, label);
        if (pixels != NULL)
            AT(_po_match(&pixels[4 * (y * PO_SIZE + x)], false, &want, label));
        probes++;
    }
    log_info(
        "xform image %s: %u pixels compared, %u inside the item, %u mismatches, %u probes, "
        "mirrored control %u mismatches",
        c->name, compared, inside, mismatches, probes, control);
    AT(probes >= 7 && best[CI_TW * CI_TH][0] > 0.0);
    if (pixels != NULL)
    {
        AT(compared > 1500 && inside > 300);
        AT(mismatches == 0);
        AT(control > inside / 4);
    }
    dvz_scene_destroy(s.scene);
    return 0;
}


/* Native GPU frames match the float64 CPU reference for oriented, log and full-turn items. */
static int test_xform_image_reference(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    uint8_t* pixels = (uint8_t*)dvz_calloc(1, PO_BYTES);
    ANN(pixels);
    int rc = 0;
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(CI_CASES) && rc == 0; i++)
    {
        rc = _ci_run(&capture, &CI_CASES[i], pixels);
        char name[96];
        dvz_snprintf(name, sizeof(name), "xform_image_%s.ppm", CI_CASES[i].name);
        char path[TST_PATH_MAX] = {0};
        FILE* f = tst_tmp_path(name, path, sizeof(path)) == 0 ? fopen(path, "wb") : NULL;
        if (f != NULL)
        {
            fprintf(f, "P6\n%u %u\n255\n", PO_SIZE, PO_SIZE);
            for (uint32_t k = 0; k < PO_SIZE * PO_SIZE; k++)
                fwrite(&pixels[4 * k], 1, 3, f);
            fclose(f);
            log_info("xform image capture: %s", path);
        }
    }
    dvz_free(pixels);
    _po_capture_destroy(&capture);
    return rc;
}


/*
 * The same scenes emit as WebGPU streams with the projected image WGSL. When
 * DVZ_XFORM_IMAGE_WGSL_DIR names a directory inside the repository, the streams and an
 * expectations.jsonl file are written there for tools/webgpu_paint_order_check.mjs.
 */
static int test_xform_image_wgsl_streams(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    PoCapture capture = {.wgsl = true, .export_dir = getenv("DVZ_XFORM_IMAGE_WGSL_DIR")};
    if (capture.export_dir != NULL && capture.export_dir[0] == '\0')
        capture.export_dir = NULL;
    if (capture.export_dir != NULL)
    {
        char path[512];
        dvz_snprintf(path, sizeof(path), "%s/expectations.jsonl", capture.export_dir);
        capture.manifest = fopen(path, "wb");
        AT(capture.manifest != NULL);
    }
    int rc = 0;
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(CI_CASES) && rc == 0; i++)
        rc = _ci_run(&capture, &CI_CASES[i], NULL);
    if (capture.manifest != NULL)
        fclose(capture.manifest);
    return rc;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

int test_scene_coord_image(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("coord-image");
    const char* tags = "scene";
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TST_CASE(test_xform_image_wgsl_streams);
    TstCaseDesc desc = tst_case_desc(
        "test_xform_image_reference", "test_xform_image_reference", test_xform_image_reference);
    desc.tags = "scene";
    desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
    desc.isolation = TST_ISOLATION_PROCESS;
    desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
    tst_suite_add_case(suite, desc);
#endif
    (void)tags;
    return 0;
}
