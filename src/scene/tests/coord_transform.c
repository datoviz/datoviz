/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  ARCH-XFORM-1 tests: projection registry, panel slot, read-out, Q1, tessellation, images      */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "query/internal.h"
#include "_visual_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2/packet.h"
#include "datoviz/scene.h"
#include "datoviz/scene/text.h"
#include "domain/field_internal.h"
#include "scene_emit/scale_stage.h"
#include "stroke/cache.h"
#include "stroke/internal.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define XF_PI 3.14159265358979323846


static DvzCoordTransformDesc _xf_polar(double offset, double direction, double origin)
{
    DvzCoordTransformDesc desc = dvz_coord_transform_desc();
    desc.kind = DVZ_COORD_TRANSFORM_POLAR;
    desc.params[0] = offset;
    desc.params[1] = direction;
    desc.params[2] = origin;
    return desc;
}


/* Deterministic uniform [0, 1) generator (xorshift64*). */
static double _xf_rand(uint64_t* state)
{
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return (double)((x * UINT64_C(2685821657736338717)) >> 11) / 9007199254740992.0;
}


static uint64_t _xf_hash(uint64_t h, const void* data, uint64_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (uint64_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}


static int _xf_frame_hash(DvzFigure* figure, uint64_t* out)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    // A frame whose only visual is not drawn checks its uploads against the fixture limit.
    caps.max_vertex_buffers = 16;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    uint64_t h = UINT64_C(1469598103934665603);
    const DvzDrp2PacketKind kinds[3] = {
        DVZ_DRP2_PACKET_SETUP, DVZ_DRP2_PACKET_UPDATE, DVZ_DRP2_PACKET_FRAME};
    for (uint32_t k = 0; k < 3; k++)
    {
        const void* packet = NULL;
        const void* arena = NULL;
        uint64_t packet_size = 0;
        uint64_t arena_size = 0;
        AT(dvz_scene_frame_artifact_get_packet(
            artifact, kinds[k], &packet, &packet_size, &arena, &arena_size));
        h = _xf_hash(h, &packet_size, sizeof(packet_size));
        h = _xf_hash(h, &arena_size, sizeof(arena_size));
        if (packet != NULL)
            h = _xf_hash(h, packet, packet_size);
        if (arena != NULL)
            h = _xf_hash(h, arena, arena_size);
    }
    dvz_scene_frame_artifact_destroy(artifact);
    if (out != NULL)
        *out = h;
    return 0;
}


static DvzVisual*
_xf_points(DvzScene* scene, const double* xs, const double* ys, uint32_t n, DvzColor rgb, float px)
{
    DvzVisual* points = dvz_point(scene, 0);
    if (points == NULL || n > 64)
        return NULL;
    vec3 pos[64];
    DvzColor color[64];
    float size[64];
    for (uint32_t i = 0; i < n; i++)
    {
        pos[i][0] = (float)xs[i];
        pos[i][1] = (float)ys[i];
        pos[i][2] = 0.0f;
        color[i] = rgb;
        size[i] = px;
    }
    if (dvz_visual_set_data(points, "position", pos, n) != DVZ_OK ||
        dvz_visual_set_data(points, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(points, "size", size, n) != DVZ_OK)
        return NULL;
    return points;
}


/* A square panel with an equal-aspect, unpadded view over (theta, r) domains. */
static int _xf_view(DvzPanel* panel, double t0, double t1, double r0, double r1)
{
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    view.padding = 0.0;
    view.has_domain_x = true;
    view.has_domain_y = true;
    view.domain_x[0] = t0;
    view.domain_x[1] = t1;
    view.domain_y[0] = r0;
    view.domain_y[1] = r1;
    AT(dvz_panel_set_view2d(panel, &view) == DVZ_OK);
    return 0;
}


/*
 * Analytic oracle of a full-circle polar panel with an equal aspect and no padding: the disc of
 * radius rho_max is centered in the plot rectangle and touches its shorter side.
 */
typedef struct
{
    double w, h;        /* plot rectangle size, logical pixels */
    double offset, dir; /* theta offset and direction */
    double rho0;        /* scaled r_origin */
    double rho_max;     /* scaled r_max - rho0 */
    double theta_min;
} XfOracle;


static void _xf_oracle_fwd(const XfOracle* o, double theta, double rs, double plot_px[2])
{
    const double k = fmin(o->w, o->h) / (2.0 * o->rho_max);
    const double rho = rs - o->rho0;
    const double phi = o->offset + o->dir * theta;
    plot_px[0] = 0.5 * o->w + k * rho * cos(phi);
    plot_px[1] = 0.5 * o->h - k * rho * sin(phi);
}


static void _xf_oracle_inv(const XfOracle* o, const double plot_px[2], double out[2])
{
    const double k = fmin(o->w, o->h) / (2.0 * o->rho_max);
    const double x = (plot_px[0] - 0.5 * o->w) / k;
    const double y = (0.5 * o->h - plot_px[1]) / k;
    const double rho = hypot(x, y);
    double theta = (atan2(y, x) - o->offset) * o->dir;
    theta = o->theta_min + fmod(fmod(theta - o->theta_min, 2 * XF_PI) + 2 * XF_PI, 2 * XF_PI);
    out[0] = theta;
    out[1] = rho + o->rho0;
}



/*************************************************************************************************/
/*  X1: descriptor ABI and registry math                                                         */
/*************************************************************************************************/

/* Layout (no 16-byte-aligned member; the same offsets on 32-bit wasm) and defaults. */
static int test_xform_desc_abi(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT(sizeof(DvzCoordTransformDesc) == 80);
    AT(offsetof(DvzCoordTransformDesc, struct_size) == 0);
    AT(offsetof(DvzCoordTransformDesc, flags) == 4);
    AT(offsetof(DvzCoordTransformDesc, kind) == 8);
    AT(offsetof(DvzCoordTransformDesc, _reserved) == 12);
    AT(offsetof(DvzCoordTransformDesc, params) == 16);
    AT(_Alignof(DvzCoordTransformDesc) <= 8);
    AT(sizeof(DvzCoordTransformKind) == 4);
    DvzCoordTransformDesc def = dvz_coord_transform_desc();
    AT(def.struct_size == sizeof(DvzCoordTransformDesc));
    AT(def.flags == 0 && def._reserved == 0);
    AT(def.kind == DVZ_COORD_TRANSFORM_NONE);
    AT(def.params[0] == 0.0 && def.params[1] == 0.0 && isnan(def.params[2]));
    for (uint32_t i = 3; i < 8; i++)
        AT(def.params[i] == 0.0);
    return 0;
}


/* Invalid descriptors are refused by the standalone functions. */
static int test_xform_desc_refusals(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double in[2] = {0.5, 1.0};
    double out[2] = {0};
    DvzCoordTransformDesc ok = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_coord_transform_forward(&ok, 1, in, out) == DVZ_OK);
    AT(dvz_coord_transform_forward(&ok, 0, NULL, NULL) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_coord_transform_forward(&ok, 1, NULL, out) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_coord_transform_forward(NULL, 1, in, out) != DVZ_OK);

    DvzCoordTransformDesc bad[9];
    for (uint32_t i = 0; i < 9; i++)
        bad[i] = ok;
    bad[0].kind = (DvzCoordTransformKind)7; // unknown kind
    bad[1].params[3] = 1.0;                 // reserved parameter
    bad[2].params[0] = INFINITY;            // non-finite offset
    bad[3].params[1] = 2.0;                 // theta_direction = 2
    bad[4].params[2] = -INFINITY;           // infinite r_origin
    bad[5].flags = 1;                       // unknown flag
    bad[6]._reserved = 3;                   // reserved field
    bad[7].struct_size = 72;                // ABI size
    bad[8].params[1] = NAN;                 // NaN direction
    for (uint32_t i = 0; i < 9; i++)
    {
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_coord_transform_forward(&bad[i], 1, in, out) != DVZ_OK);
        AT_EXPECTED_ERROR_STRICT(
            suite, dvz_coord_transform_inverse(&bad[i], 1, in, out) != DVZ_OK);
    }
    // NONE with a stray parameter.
    DvzCoordTransformDesc none = dvz_coord_transform_desc();
    none.params[0] = 1.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_coord_transform_forward(&none, 1, in, out) != DVZ_OK);
    none = dvz_coord_transform_desc();
    AT(dvz_coord_transform_forward(&none, 1, in, out) == DVZ_OK);
    AT(out[0] == in[0] && out[1] == in[1]);
    return 0;
}


/* Round trip over a domain sweep, the pole, seams, hidden radii, large ranges and invalid input.
 */
static int test_xform_polar_math(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double origins[3] = {NAN, 0.0, -2.5};
    const double scales[3] = {1.0, 1e-6, 1e9};
    uint64_t state = UINT64_C(0x9E3779B97F4A7C15);
    double worst = 0.0;
    for (uint32_t oi = 0; oi < 3; oi++)
        for (uint32_t si = 0; si < 3; si++)
        {
            DvzCoordTransformDesc desc = _xf_polar(0.3, -1.0, origins[oi]);
            const double r0 = isnan(origins[oi]) ? 0.0 : origins[oi];
            enum
            {
                N = 1200
            };
            double in[2 * N], fwd[2 * N], back[2 * N];
            for (uint32_t i = 0; i < N; i++)
            {
                // Angles in (-pi, pi], radii in [r0, r0 + scale].
                in[2 * i] = XF_PI - 2 * XF_PI * _xf_rand(&state);
                in[2 * i + 1] = r0 + scales[si] * (1e-3 + _xf_rand(&state));
            }
            AT(dvz_coord_transform_forward(&desc, N, in, fwd) == DVZ_OK);
            AT(dvz_coord_transform_inverse(&desc, N, fwd, back) == DVZ_OK);
            for (uint32_t i = 0; i < N; i++)
            {
                // The projection does not apply offset or direction: Stage A is (rho cos, rho
                // sin).
                const double rho = in[2 * i + 1] - r0;
                AT(fabs(fwd[2 * i] - rho * cos(in[2 * i])) <= 1e-15 * fmax(1.0, rho));
                AT(fabs(fwd[2 * i + 1] - rho * sin(in[2 * i])) <= 1e-15 * fmax(1.0, rho));
                const double et = fabs(back[2 * i] - in[2 * i]) / (2 * XF_PI);
                const double er =
                    fabs(back[2 * i + 1] - in[2 * i + 1]) / fmax(fabs(in[2 * i + 1]), scales[si]);
                worst = fmax(worst, fmax(et, er));
            }
        }
    log_info("polar round trip worst relative error %.3g", worst);
    AT(worst <= 1e-12);

    DvzCoordTransformDesc desc = _xf_polar(0.0, 1.0, 1.0);
    double out[2] = {0};
    // Pole: theta 0, r = r_origin, exactly.
    AT(dvz_coord_transform_inverse(&desc, 1, (const double[2]){0.0, 0.0}, out) == DVZ_OK);
    AT(out[0] == 0.0 && out[1] == 1.0);
    AT(dvz_coord_transform_forward(&desc, 1, (const double[2]){2.0, 1.0}, out) == DVZ_OK);
    AT(out[0] == 0.0 && out[1] == 0.0);
    // Hidden: r below r_origin.
    AT(dvz_coord_transform_forward(&desc, 1, (const double[2]){0.5, 0.999}, out) == DVZ_OK);
    AT(isnan(out[0]) && isnan(out[1]));
    // Validity domain of the angle and non-finite input.
    const double invalid[4][2] = {{1.5e6, 2.0}, {-1.5e6, 2.0}, {NAN, 2.0}, {0.3, INFINITY}};
    for (uint32_t i = 0; i < 4; i++)
    {
        AT(dvz_coord_transform_forward(&desc, 1, invalid[i], out) == DVZ_OK);
        AT(isnan(out[0]) && isnan(out[1]));
    }
    // The angle is never wrapped on input: theta = 7 lands past one turn, at 7 - 2 pi.
    AT(dvz_coord_transform_forward(&desc, 1, (const double[2]){7.0, 2.0}, out) == DVZ_OK);
    AT(fabs(out[0] - cos(7.0)) < 1e-15 && fabs(out[1] - sin(7.0)) < 1e-15);
    AT(dvz_coord_transform_inverse(&desc, 1, out, out) == DVZ_OK);
    AT(fabs(out[0] - (7.0 - 2 * XF_PI)) < 1e-14 && fabs(out[1] - 2.0) < 1e-15);
    // Seam: -pi and +pi project to the same point; the standalone inverse reports (-pi, pi].
    double a[2] = {0}, b[2] = {0};
    AT(dvz_coord_transform_forward(&desc, 1, (const double[2]){-XF_PI, 2.0}, a) == DVZ_OK);
    AT(dvz_coord_transform_forward(&desc, 1, (const double[2]){XF_PI, 2.0}, b) == DVZ_OK);
    AT(fabs(a[0] - b[0]) < 1e-15 && fabs(a[1] - b[1]) < 1e-15);
    AT(dvz_coord_transform_inverse(&desc, 1, (const double[2]){-1.0, 0.0}, out) == DVZ_OK);
    AT(out[0] == XF_PI);
    // Aliasing in and out.
    double io[4] = {0.25, 3.0, -1.0, 1.5};
    AT(dvz_coord_transform_forward(&desc, 2, io, io) == DVZ_OK);
    AT(dvz_coord_transform_inverse(&desc, 2, io, io) == DVZ_OK);
    AT(fabs(io[0] - 0.25) < 1e-15 && fabs(io[1] - 3.0) < 1e-15);
    AT(fabs(io[2] + 1.0) < 1e-15 && fabs(io[3] - 1.5) < 1e-15);
    return 0;
}



/*************************************************************************************************/
/*  X1: panel slot, refusals and Cartesian axes                                                  */
/*************************************************************************************************/

static int _xf_same_desc(const DvzPanel* panel, const DvzCoordTransformDesc* expected)
{
    DvzCoordTransformDesc got = {0};
    const bool has = dvz_panel_coord_transform(panel, &got);
    if (expected == NULL)
        return !has && got.kind == DVZ_COORD_TRANSFORM_NONE;
    if (!has || got.kind != expected->kind)
        return 0;
    for (uint32_t i = 0; i < 8; i++)
        if (!(got.params[i] == expected->params[i] ||
              (isnan(got.params[i]) && isnan(expected->params[i]))))
            return 0;
    return 1;
}


static int test_xform_panel_slot(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    AT(_xf_same_desc(panel, NULL));
    AT(!dvz_panel_coord_transform(NULL, NULL));

    // Cartesian axes exist before the projection.
    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(x_axis != NULL && y_axis != NULL);
    AT(dvz_axis_set_visible(y_axis, false) == DVZ_OK);

    DvzCoordTransformDesc polar = _xf_polar(XF_PI / 2, -1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    AT(_xf_same_desc(panel, &polar));
    // theta_direction 0 is stored as +1.
    DvzCoordTransformDesc zero_dir = _xf_polar(0.0, 0.0, NAN);
    DvzCoordTransformDesc canonical = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &zero_dir) == DVZ_OK);
    AT(_xf_same_desc(panel, &canonical));
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);

    // A-7: axes hidden while projected, state kept; dvz_panel_axis returns the kept axis.
    AT(!x_axis->enabled && !y_axis->enabled);
    AT(panel->coord_axes_saved[0] && !panel->coord_axes_saved[1]);
    AT(dvz_panel_axis(panel, DVZ_DIM_X) == x_axis);
    AT(!x_axis->enabled && panel->coord_axes_saved[0]);
    // The 2D axes descriptor applies to the kept axes, which stay undrawn.
    AT(dvz_axis_set_visible(y_axis, true) == DVZ_OK); // recorded, not applied
    AT(!y_axis->enabled && panel->coord_axes_saved[1]);
    AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
    AT(!x_axis->enabled && !y_axis->enabled);
    double vmin = 0, vmax = 0;
    AT(!dvz_panel_visible_domain(panel, DVZ_DIM_X, &vmin, &vmax));

    // Refusals leave the panel unchanged.
    DvzCoordTransformDesc bad = polar;
    bad.params[1] = 2.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &bad) != DVZ_OK);
    AT(_xf_same_desc(panel, &polar));
    DvzAxisScaleDesc log = dvz_axis_scale_desc();
    log.kind = DVZ_AXIS_SCALE_LOG;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_scale(panel, DVZ_DIM_X, &log) != DVZ_OK);
    AT(_panel_axis_scale(panel, DVZ_DIM_X) == NULL);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_domain(panel, DVZ_DIM_Y, 1.0, 0.0) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 2e6) != DVZ_OK);
    AT(panel->view2d_domain_y.min == 0.0 && panel->view2d_domain_y.max == 1.0);
    // No camera, 3D view or link on a projected panel.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_camera_desc(panel, NULL) != DVZ_OK);
    AT(panel->camera == NULL);
    // A log radius is accepted with the default r_origin; an explicit r_origin <= 0 is refused.
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log) == DVZ_OK);
    DvzCoordTransformDesc neg_origin = _xf_polar(0.0, 1.0, 0.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &neg_origin) != DVZ_OK);
    AT(_xf_same_desc(panel, &polar));
    AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, NULL) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);

    // XA9: an explicit r_origin at or above the radius maximum is refused at set time, and a
    // later domain or scale change that would produce it is refused, the panel unchanged.
    DvzCoordTransformDesc high_origin = _xf_polar(0.0, 1.0, 2.0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &high_origin) != DVZ_OK);
    high_origin.params[2] = 1.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &high_origin) != DVZ_OK);
    AT(_xf_same_desc(panel, &polar));
    DvzCoordTransformDesc mid_origin = _xf_polar(XF_PI / 2, -1.0, 0.5);
    AT(dvz_panel_set_coord_transform(panel, &mid_origin) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 0.4) != DVZ_OK);
    AT(panel->view2d_domain_y.min == 0.0 && panel->view2d_domain_y.max == 1.0);
    double probe[2] = {0};
    AT(dvz_panel_data_to_position(
        panel, DVZ_PANEL_COORD_PLOT_PX, (const double[2]){1.0, 0.8}, probe));
    // PA2: set_view2d is atomic too. A new X domain with a Y domain below r_origin is refused,
    // and neither the view settings nor the X domain change (the mapping stays the same).
    {
        const DvzPanelView2DDesc view_before = panel->view2d;
        const DvzDataDomain x_before = panel->view2d_domain_x;
        DvzPanelView2DDesc bad_view = view_before;
        bad_view.has_domain_x = true;
        bad_view.has_domain_y = true;
        bad_view.domain_x[0] = 0.0;
        bad_view.domain_x[1] = XF_PI;
        bad_view.domain_y[0] = 0.0;
        bad_view.domain_y[1] = 0.3;
        bad_view.padding = 0.25;
        AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_view2d(panel, &bad_view) != DVZ_OK);
        AT(memcmp(&panel->view2d, &view_before, sizeof(view_before)) == 0);
        AT(panel->view2d_domain_x.min == x_before.min && panel->view2d_domain_x.max == x_before.max);
        AT(panel->view2d_domain_y.min == 0.0 && panel->view2d_domain_y.max == 1.0);
        double after[2] = {0};
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_PLOT_PX, (const double[2]){1.0, 0.8}, after));
        AT(after[0] == probe[0] && after[1] == probe[1]);
    }
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);

    // Clearing restores the axes as they were requested.
    AT(dvz_panel_set_coord_transform(panel, NULL) == DVZ_OK);
    AT(_xf_same_desc(panel, NULL));
    AT(x_axis->enabled && y_axis->enabled);
    AT(dvz_panel_axis(panel, DVZ_DIM_X) == x_axis);
    // kind NONE also clears; clearing twice is a no-op.
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzCoordTransformDesc none = dvz_coord_transform_desc();
    AT(dvz_panel_set_coord_transform(panel, &none) == DVZ_OK);
    AT(dvz_panel_set_coord_transform(panel, NULL) == DVZ_OK);
    AT(_xf_same_desc(panel, NULL));

    // Refused on a log-angle panel and on reversed domains, panel unchanged.
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &polar) != DVZ_OK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, NULL) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 1.0, 0.0) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &polar) != DVZ_OK);
    AT(_xf_same_desc(panel, NULL));
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);

    // Refused on a 3D panel.
    DvzPanel* panel3d = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 0.5f});
    AT(dvz_panel_set_camera_desc(panel3d, NULL) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel3d, &polar) != DVZ_OK);
    AT(_xf_same_desc(panel3d, NULL));

    // Refused on linked panels, and a projected panel cannot be linked.
    DvzPanel* a = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 0.5f});
    DvzPanel* b = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.5f, 0.5f, 0.5f});
    DvzController* ca = dvz_panzoom(scene, NULL);
    DvzController* cb = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(a, ca, DVZ_DIM_MASK_XY) == 0);
    AT(dvz_panel_bind_controller(b, cb, DVZ_DIM_MASK_XY) == 0);
    DvzControllerLink* link = dvz_controller_link(
        scene, ca, cb, DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_TWO_WAY);
    AT(link != NULL);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(a, &polar) != DVZ_OK);
    dvz_controller_link_destroy(link);
    AT(dvz_panel_set_coord_transform(a, &polar) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_controller_link(
                   scene, ca, cb, DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
                   DVZ_CONTROLLER_LINK_TWO_WAY) == NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  X1: exact read-out against an analytic oracle                                                */
/*************************************************************************************************/

static int _xf_readout_case(
    double offset, double dir, double origin, bool log_r, double t0, double t1, double r0,
    double r1, bool full_circle)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 300, 220, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, t0, t1, r0, r1) == 0);
    if (log_r)
    {
        DvzAxisScaleDesc log = dvz_axis_scale_desc();
        log.kind = DVZ_AXIS_SCALE_LOG;
        AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log) == DVZ_OK);
    }
    DvzCoordTransformDesc polar = _xf_polar(offset, dir, origin);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    const double lr0 = log_r ? log10(r0) : r0;
    const double lr1 = log_r ? log10(r1) : r1;
    const double rho0 = isnan(origin) ? lr0 : (log_r ? log10(origin) : origin);
    XfOracle o = {
        .w = plot.width,
        .h = plot.height,
        .offset = offset,
        .dir = dir,
        .rho0 = rho0,
        .rho_max = lr1 - rho0,
        .theta_min = t0};

    uint64_t state = 1234567;
    double worst_px = 0.0, worst_rt = 0.0;
    for (uint32_t i = 0; i < 400; i++)
    {
        const double theta = t0 + (t1 - t0) * _xf_rand(&state);
        // Sectors fit a tight box around the drawn annular sector, so a radius below r_min can
        // project outside the plot rect (beside the pole); sample the visible radii there.
        const double rlo = full_circle ? rho0 : fmax(rho0, lr0);
        const double rs = rlo + (lr1 - rlo) * (0.02 + 0.98 * _xf_rand(&state));
        const double r = log_r ? pow(10.0, rs) : rs;
        double px[2] = {0}, back[2] = {0};
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_PLOT_PX, (const double[2]){theta, r}, px));
        AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_PLOT_PX, px, back));
        worst_rt = fmax(worst_rt, fabs(back[0] - theta) / (2 * XF_PI));
        worst_rt = fmax(worst_rt, fabs(back[1] - r) / fmax(fabs(r), 1e-300));
        if (full_circle)
        {
            double expected[2] = {0};
            _xf_oracle_fwd(&o, theta, rs, expected);
            worst_px = fmax(worst_px, fmax(fabs(px[0] - expected[0]), fabs(px[1] - expected[1])));
            // Read-out of an arbitrary pixel against the analytic inverse. The polar plot box
            // is tight around the disc, so the offset points inward to stay in the plot.
            const double probe[2] = {
                expected[0] + (expected[0] < 0.5 * o.w ? 0.37 : -0.37),
                expected[1] + (expected[1] < 0.5 * o.h ? 0.21 : -0.21)};
            double got[2] = {0}, want[2] = {0};
            AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_PLOT_PX, probe, got));
            _xf_oracle_inv(&o, probe, want);
            const double rw = log_r ? pow(10.0, want[1]) : want[1];
            AT(fabs(got[0] - want[0]) <= 1e-5);
            AT(fabs(got[1] - rw) <= 1e-5 * fmax(1.0, fabs(rw)));
        }
    }
    log_info(
        "polar read-out (offset %.3g, dir %+.0f, origin %g, log %d): round trip %.3g, oracle %.3g "
        "px",
        offset, dir, origin, log_r, worst_rt, worst_px);
    AT(worst_rt <= 1e-9);
    if (full_circle)
        AT(worst_px <= 1e-3);

    // The value at (3 pi / 4, 0.5) round trips within 1e-9 (POLAR-1 read-out row).
    if (!log_r && t0 <= 3 * XF_PI / 4 && 3 * XF_PI / 4 < t1 && r0 < 0.5 && 0.5 < r1 &&
        !(origin > 0.5))
    {
        double px[2] = {0}, back[2] = {0};
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){3 * XF_PI / 4, 0.5}, px));
        AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, px, back));
        AT(fabs(back[0] - 3 * XF_PI / 4) <= 1e-9 && fabs(back[1] - 0.5) <= 1e-9);
    }

    // Pole: theta_min and r_origin.
    double pole_px[2] = {0}, pole[2] = {0};
    if (isnan(origin) || origin >= r0)
    {
        const double r_or = isnan(origin) ? r0 : origin;
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_PLOT_PX, (const double[2]){t0 + 0.5, r_or}, pole_px));
        AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_PLOT_PX, pole_px, pole));
        AT(pole[0] == t0);
        AT(fabs(pole[1] - r_or) <= 1e-12 * fmax(1.0, fabs(r_or)));
    }
    dvz_scene_destroy(scene);
    return 0;
}


static int test_xform_readout(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    // Full circles: analytic oracle on every point.
    AT(_xf_readout_case(0.0, 1.0, NAN, false, 0.0, 2 * XF_PI, 0.0, 1.0, true) == 0);
    AT(_xf_readout_case(XF_PI / 2, -1.0, NAN, false, 0.0, 2 * XF_PI, 0.0, 1.0, true) == 0);
    AT(_xf_readout_case(1.0, 1.0, -0.5, false, -XF_PI, XF_PI, 0.0, 2.0, true) == 0);
    AT(_xf_readout_case(XF_PI / 2, -1.0, NAN, true, 0.0, 2 * XF_PI, 1.0, 1e3, true) == 0);
    // Large ranges and offsets far from the origin.
    AT(_xf_readout_case(0.0, 1.0, NAN, false, 0.0, 2 * XF_PI, 1e6, 1e6 + 10.0, true) == 0);
    AT(_xf_readout_case(0.2, 1.0, NAN, false, 1e5, 1e5 + 2 * XF_PI, 0.0, 1e9, true) == 0);
    // Sectors (round trip only) and an inner hole.
    AT(_xf_readout_case(0.0, 1.0, NAN, false, XF_PI / 4, 3 * XF_PI / 4, 0.0, 1.0, false) == 0);
    AT(_xf_readout_case(0.7, -1.0, 0.25, false, 0.0, 1.0, 0.5, 2.0, false) == 0);
    return 0;
}



/*************************************************************************************************/
/*  X1: signatures, rebuild rules and identity                                                   */
/*************************************************************************************************/

static int _xf_variant_stamp(const DvzVisual* visual, uint64_t* sig, uint64_t* stamp)
{
    AT(_scene_scale_stage_variant_count(visual) == 1);
    bool unsupported = true;
    AT(_scene_scale_stage_variant_info(visual, 0, sig, stamp, &unsupported));
    AT(!unsupported);
    return 0;
}


/* theta offset/direction and pan/zoom never rebuild; r_origin and the radius scale do. */
static int test_xform_rebuild_rules(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    const double ts[3] = {0.1, 1.2, 4.0}, rs[3] = {0.2, 0.5, 0.9};
    DvzVisual* points = _xf_points(scene, ts, rs, 3, dvz_color_rgba(0, 255, 0, 255), 5.0f);
    AT(points != NULL);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
    const DvzPanelAttach* attach = _panel_visual_attach(panel, points);
    AT(_attach_coord_signature(panel, attach) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    const uint64_t sig0 = _attach_coord_signature(panel, attach);
    AT(sig0 != 0);
    AT(_xf_frame_hash(figure, NULL) == 0);
    uint64_t s = 0, stamp0 = 0, stamp = 0;
    AT(_xf_variant_stamp(points, &s, &stamp0) == 0);
    AT(s == sig0);

    // Rotation and mirror: same signature, same variant content.
    DvzCoordTransformDesc rotated = _xf_polar(1.3, -1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &rotated) == DVZ_OK);
    AT(_attach_coord_signature(panel, attach) == sig0);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_xf_variant_stamp(points, &s, &stamp) == 0);
    AT(s == sig0 && stamp == stamp0);

    // Pan and zoom: no rebuild.
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    for (uint32_t step = 0; step < 20; step++)
    {
        dvz_panzoom_pan(pz, (vec2){0.01f * (float)step, -0.02f});
        dvz_panzoom_zoom(pz, (vec2){1.0f + 0.05f * (float)step, 1.0f + 0.05f * (float)step});
        AT(_xf_frame_hash(figure, NULL) == 0);
        AT(_xf_variant_stamp(points, &s, &stamp) == 0);
        AT(s == sig0 && stamp == stamp0);
    }

    // r_origin and the radius domain minimum (default r_origin) re-project.
    DvzCoordTransformDesc hole = _xf_polar(1.3, -1.0, -0.5);
    AT(dvz_panel_set_coord_transform(panel, &hole) == DVZ_OK);
    const uint64_t sig1 = _attach_coord_signature(panel, attach);
    AT(sig1 != sig0);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_xf_variant_stamp(points, &s, &stamp) == 0); // old variant swept
    AT(s == sig1);
    AT(dvz_panel_set_coord_transform(panel, &rotated) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.1, 1.0) == DVZ_OK);
    AT(_attach_coord_signature(panel, attach) != sig0);
    // The angle domain lives in the affine fit only.
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, XF_PI) == DVZ_OK);
    AT(_attach_coord_signature(panel, attach) == sig0);

    // Clearing returns to the identity chain and sweeps the variant.
    AT(dvz_panel_set_coord_transform(panel, NULL) == DVZ_OK);
    AT(_attach_coord_signature(panel, attach) == 0);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_scene_scale_stage_variant_count(points) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


static int _xf_identity_scene(bool touch, uint64_t* out)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 160, 120, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0) == DVZ_OK);
    AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
    const double xs[3] = {1.0, 4.0, 9.0};
    DvzVisual* points = _xf_points(scene, xs, xs, 3, dvz_color_rgba(0, 255, 0, 255), 7.0f);
    AT(points != NULL);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
    if (touch)
    {
        // Set and clear before any emission: no residue in panel, axes or visual state.
        DvzCoordTransformDesc polar = _xf_polar(0.4, -1.0, NAN);
        AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
        AT(dvz_panel_set_coord_transform(panel, NULL) == DVZ_OK);
    }
    AT(_xf_frame_hash(figure, out) == 0);
    AT(_scene_scale_stage_variant_count(points) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* Panels without a projection keep the identity chain and their DRP2 stream byte for byte. */
static int test_xform_identity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    uint64_t warmup = 0, a = 0, b = 0;
    AT(_xf_identity_scene(false, &warmup) == 0);
    AT(_xf_identity_scene(false, &a) == 0);
    AT(_xf_identity_scene(true, &b) == 0);
    if (a != b)
        log_error("identity: setting and clearing a projection changes the stream");
    AT(a == b);
    return 0;
}



/*************************************************************************************************/
/*  X2: CPU tessellation of DATA-interpolated paths                                              */
/*************************************************************************************************/

static DvzVisual* _xf_path(
    DvzScene* scene, const double* ts, const double* rs, uint32_t n, DvzColor rgb, float width)
{
    DvzVisual* path = dvz_path(scene, 0);
    if (path == NULL || n > 64)
        return NULL;
    vec3 pos[64];
    DvzColor color[64];
    float widths[64];
    for (uint32_t i = 0; i < n; i++)
    {
        pos[i][0] = (float)ts[i];
        pos[i][1] = (float)rs[i];
        pos[i][2] = 0.0f;
        color[i] = rgb;
        widths[i] = width;
    }
    if (dvz_visual_set_data(path, "position", pos, n) != DVZ_OK ||
        dvz_visual_set_data(path, "color", color, n) != DVZ_OK ||
        dvz_visual_set_data(path, "line_width", widths, n) != DVZ_OK ||
        dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return NULL;
    return path;
}


static int _xf_attach(DvzPanel* panel, DvzVisual* visual, DvzCoordInterpolation interpolation)
{
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.interpolation = interpolation;
    AT(dvz_panel_add_visual(panel, visual, &desc) == DVZ_OK);
    return 0;
}


/* Distance from p to the segment [a, b]. */
static double _xf_seg_dist(const double p[2], const double a[2], const double b[2])
{
    const double dx = b[0] - a[0], dy = b[1] - a[1];
    const double len2 = dx * dx + dy * dy;
    double t = len2 > 0 ? ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / len2 : 0.0;
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return hypot(p[0] - (a[0] + t * dx), p[1] - (a[1] + t * dy));
}


/*
 * Worst screen distance, in device pixels at the panel's current zoom, between the projected
 * curve of each source edge and the tessellated chords that replace it.
 */
static double _xf_tess_worst_px(
    const DvzCoordChain* chain, const vec3* src, const DvzCoordTessPolyline* poly, double ppu)
{
    double worst = 0.0;
    for (uint64_t k = 0; k + 1 < poly->count; k++)
    {
        const uint64_t e = poly->src_row[k];
        const double t0 = poly->src_t[k];
        const double t1 = poly->src_row[k + 1] == e ? (double)poly->src_t[k + 1] : 1.0;
        const double a[2] = {poly->position[3 * k], poly->position[3 * k + 1]};
        const double b[2] = {poly->position[3 * k + 3], poly->position[3 * k + 4]};
        if (!isfinite(a[0]) || !isfinite(b[0]) || !isfinite(a[1]) || !isfinite(b[1]))
            continue;
        const double sa[2] = {src[e][0], src[e][1]};
        const double sb[2] = {src[e + 1][0], src[e + 1][1]};
        for (uint32_t j = 1; j < 32; j++)
        {
            const double t = t0 + (t1 - t0) * (double)j / 32.0;
            const double s[2] = {sa[0] + t * (sb[0] - sa[0]), sa[1] + t * (sb[1] - sa[1])};
            double p[2] = {0};
            _coord_projection_forward(&chain->projection, s, p);
            if (!isfinite(p[0]) || !isfinite(p[1]))
                continue;
            worst = fmax(worst, _xf_seg_dist(p, a, b) * ppu);
        }
    }
    return worst;
}


/*
 * At zooms 1, 1.9 and 3.9 every tessellated chord stays within 0.25 device pixel of the projected
 * curve (rings, spirals, a 3 pi turn, a radial edge, near-pole edges), with source rows kept.
 */
static int test_xform_tess_sagitta(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    const double ts[9] = {0.3, 2.9, 6.0, 6.0 + 3 * XF_PI, 1.0, 1.0, 0.0, 3.0, 0.5};
    const double rs[9] = {0.9, 0.9, 0.2, 0.95, 0.1, 1.0, 0.05, 0.05, 0.02};
    DvzVisual* path = _xf_path(scene, ts, rs, 9, dvz_color_rgba(0, 255, 0, 255), 3.0f);
    AT(path != NULL);
    AT(_xf_attach(panel, path, DVZ_COORD_INTERPOLATION_DATA) == 0);
    const DvzPanelAttach* attach = _panel_visual_attach(panel, path);
    const vec3* src = (const vec3*)path->attrs[_attr_index(path, "position")].data;

    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    const float zooms[3] = {1.0f, 1.9f, 3.9f};
    uint64_t rows[3] = {0};
    int32_t buckets[3] = {0};
    for (uint32_t z = 0; z < 3; z++)
    {
        AT(dvz_panzoom_zoom(pz, (vec2){zooms[z], zooms[z]}) == DVZ_OK);
        double ppu = 0.0;
        AT(_panel_coord_bucket(panel, &buckets[z], &ppu));
        DvzCoordChain chain = {0};
        _attach_coord_chain(panel, attach, &chain);
        AT(chain.tessellate && chain.bucket == buckets[z]);
        AT(ppu <= chain.px_per_unit && chain.px_per_unit < 2.0 * ppu * 1.0000001);
        DvzCoordTessPolyline poly = {0};
        AT(_coord_tessellate_polyline(path, &chain, (const float*)src, 9, NULL, 0, &poly));
        if (poly.depth_limited)
            log_warn(
                "tess zoom %.1f: depth limited, worst %.4f px", (double)zooms[z],
                poly.worst_error_px);
        AT(!poly.budget_exceeded && !poly.depth_limited);
        // Every source row is kept, in order, with t = 0.
        uint64_t next = 0;
        for (uint64_t k = 0; k < poly.count; k++)
            if (poly.src_t[k] == 0.0f)
            {
                AT(poly.src_row[k] == next);
                next++;
            }
        AT(next == 9);
        const double worst = _xf_tess_worst_px(&chain, src, &poly, ppu);
        log_info(
            "tess zoom %.1f: bucket %d, %.1f px/unit, %" PRIu64 " rows, worst %.4f px",
            (double)zooms[z], buckets[z], ppu, poly.count, worst);
        AT(worst <= DVZ_COORD_TESS_TOLERANCE_PX);
        rows[z] = poly.count;
        _coord_tess_polyline_free(&poly);
    }
    AT(buckets[1] == buckets[0] || buckets[1] == buckets[0] + 1);
    AT(buckets[2] >= buckets[0] + 1);
    AT(rows[2] > rows[0]);
    dvz_scene_destroy(scene);
    return 0;
}


static int _xf_tess_variant(
    const DvzPanel* panel, const DvzVisual* visual, uint64_t* sig, uint64_t* stamp,
    DvzCoordTessReport* report)
{
    const DvzPanelAttach* attach = _panel_visual_attach(panel, visual);
    *sig = _attach_coord_signature(panel, attach);
    AT(_scene_scale_stage_tess_report(visual, *sig, report));
    for (uint32_t i = 0; i < _scene_scale_stage_variant_count(visual); i++)
    {
        uint64_t s = 0;
        AT(_scene_scale_stage_variant_info(visual, i, &s, stamp, NULL));
        if (s == *sig)
            return 0;
    }
    return -1;
}


/*
 * A 200-step pan reuses the tessellated variant without any tessellation; a zoom that changes the
 * bucket rebuilds once, a zoom within the bucket does not. The source rows are never modified.
 */
static int test_xform_tess_pan_bucket(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    const double ts[4] = {0.2, 2.8, 5.5, 6.2};
    const double rs[4] = {0.8, 0.8, 0.3, 0.9};
    DvzVisual* path = _xf_path(scene, ts, rs, 4, dvz_color_rgba(0, 255, 0, 255), 3.0f);
    AT(path != NULL);
    AT(_xf_attach(panel, path, DVZ_COORD_INTERPOLATION_DATA) == 0);
    const DvzVisualAttr* pos = &path->attrs[_attr_index(path, "position")];
    vec3 before[4];
    memcpy(before, pos->data, sizeof(before));
    const uint64_t version = pos->version;

    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    AT(_xf_frame_hash(figure, NULL) == 0);
    uint64_t sig0 = 0, stamp0 = 0, sig = 0, stamp = 0;
    DvzCoordTessReport rep = {0};
    AT(_xf_tess_variant(panel, path, &sig0, &stamp0, &rep) == 0);
    AT(rep.tessellated && !rep.budget_exceeded && rep.source_rows == 4 && rep.rows > 4);
    const int32_t bucket0 = rep.bucket;
    const uint64_t builds0 = _coord_tessellation_build_count();
    for (uint32_t step = 0; step < 200; step++)
    {
        const float a = 0.05f * (float)step;
        AT(dvz_panzoom_pan(pz, (vec2){0.4f * sinf(a), 0.3f * cosf(0.7f * a)}) == DVZ_OK);
        AT(_xf_frame_hash(figure, NULL) == 0);
    }
    AT(_coord_tessellation_build_count() == builds0);
    AT(_xf_tess_variant(panel, path, &sig, &stamp, &rep) == 0);
    AT(sig == sig0 && stamp == stamp0 && rep.bucket == bucket0);

    // Doubling the zoom moves to the next bucket: one rebuild, the old variant is swept.
    AT(dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f}) == DVZ_OK);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_coord_tessellation_build_count() == builds0 + 1);
    AT(_xf_tess_variant(panel, path, &sig, &stamp, &rep) == 0);
    AT(sig != sig0 && rep.bucket == bucket0 + 1);
    AT(_scene_scale_stage_variant_count(path) == 1);
    // A zoom within the bucket keeps it.
    AT(dvz_panzoom_zoom(pz, (vec2){2.1f, 2.1f}) == DVZ_OK);
    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_coord_tessellation_build_count() == builds0 + 1);

    AT(pos->version == version);
    AT(memcmp(before, pos->data, sizeof(before)) == 0);
    dvz_scene_destroy(scene);
    return 0;
}


/* Above the vertex budget the attachment is not drawn and reports why; within it, it draws. */
static int test_xform_tess_budget(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    const double ts[3] = {0.0, 3.0, 6.0};
    const double rs[3] = {0.9, 0.9, 0.9};
    DvzVisual* path = _xf_path(scene, ts, rs, 3, dvz_color_rgba(0, 255, 0, 255), 3.0f);
    AT(path != NULL);
    AT(_xf_attach(panel, path, DVZ_COORD_INTERPOLATION_DATA) == 0);

    const uint64_t previous = _coord_tessellation_set_budget(16);
    const int emitted = _xf_frame_hash(figure, NULL);
    uint64_t sig = 0, stamp = 0;
    DvzCoordTessReport rep = {0};
    const int found = _xf_tess_variant(panel, path, &sig, &stamp, &rep);
    bool unsupported = false;
    const bool info = _scene_scale_stage_variant_info(path, 0, NULL, NULL, &unsupported);
    // Restore the process-wide budget before any assertion can return.
    _coord_tessellation_set_budget(previous);
    AT(emitted == 0 && found == 0 && info);
    log_info(
        "budget 16: exceeded %d rows %" PRIu64 " unsupported %d", rep.budget_exceeded, rep.rows,
        unsupported);
    AT(rep.budget_exceeded && rep.rows == 0 && unsupported);
    // XA2: the public state reports it; the support query does not claim it is drawn.
    DvzCoordAttachState st = {.struct_size = sizeof(st)};
    AT(dvz_panel_visual_coord_state(panel, path, &st));
    AT(st.status == DVZ_COORD_ATTACH_BUDGET_EXCEEDED && (st.flags & DVZ_COORD_ATTACH_TESSELLATED));
    AT(st.derived_vertices == 0 && st.source_rows == 3);
    AT(!dvz_panel_visual_coord_supported(panel, path));
    DvzCoordAttachState small = {.struct_size = 8};
    AT(!dvz_panel_visual_coord_state(panel, path, &small));

    AT(_xf_frame_hash(figure, NULL) == 0);
    AT(_xf_tess_variant(panel, path, &sig, &stamp, &rep) == 0);
    AT(_scene_scale_stage_variant_info(path, 0, NULL, NULL, &unsupported));
    log_info("default budget: rows %" PRIu64, rep.rows);
    AT(!rep.budget_exceeded && rep.rows > 16 && !unsupported);
    AT(dvz_panel_visual_coord_state(panel, path, &st));
    AT(st.status == DVZ_COORD_ATTACH_DRAWN && st.derived_rows == rep.rows);
    AT(st.derived_vertices == 4 * (rep.rows - 1) && st.derived_bytes > st.derived_vertices * 48);
    AT(dvz_panel_visual_coord_supported(panel, path));
    dvz_scene_destroy(scene);
    return 0;
}


/* Emit one frame with a given buffer cap; return whether the artifact was produced. */
static bool _xf_emit_capped(DvzFigure* figure, uint64_t max_buffer_size)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 16;
    if (max_buffer_size > 0)
        caps.max_buffer_size = max_buffer_size;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, NULL);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    if (artifact == NULL)
        return false;
    dvz_scene_frame_artifact_destroy(artifact);
    return true;
}


/*
 * XA1: the budget bounds derived stroke vertices and the upload bytes of the capability buffer.
 * A long ring above either is refused alone: the frame still emits and the other visual draws.
 */
static int test_xform_tess_derived_budget(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    // A two-row ring over 2e5 rad: about 2e6 rows, 8e6 stroke vertices (audit repro).
    const double ts[2] = {0.0, 2e5};
    const double rs[2] = {0.9, 0.9};
    DvzVisual* ring = _xf_path(scene, ts, rs, 2, dvz_color_rgba(0, 255, 0, 255), 2.0f);
    AT(ring != NULL);
    AT(dvz_visual_set_query_capabilities(ring, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(_xf_attach(panel, ring, DVZ_COORD_INTERPOLATION_DATA) == 0);
    const double pt[1] = {1.0}, pr[1] = {0.5};
    DvzVisual* points = _xf_points(scene, pt, pr, 1, dvz_color_rgba(255, 0, 0, 255), 8.0f);
    AT(points != NULL);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);

    DvzCoordAttachState st = {.struct_size = sizeof(st)};
    AT(dvz_panel_visual_coord_state(panel, ring, &st));
    AT(st.status == DVZ_COORD_ATTACH_PENDING);
    AT(_xf_emit_capped(figure, 0));
    AT(dvz_panel_visual_coord_state(panel, ring, &st));
    log_info(
        "ring 2e5 rad: status %u rows %" PRIu64 " vertices %" PRIu64, st.status, st.derived_rows,
        st.derived_vertices);
    AT(st.status == DVZ_COORD_ATTACH_BUDGET_EXCEEDED);
    AT(dvz_panel_visual_coord_state(panel, points, &st));
    AT(st.status == DVZ_COORD_ATTACH_DRAWN);

    // Within the vertex budget but above a 1 MiB buffer cap: refused by bytes, frame emitted.
    const double ts2[2] = {0.0, 2000.0};
    AT(dvz_visual_set_data(
           ring, "position",
           (vec3[2]){{(float)ts2[0], 0.9f, 0.0f}, {(float)ts2[1], 0.9f, 0.0f}}, 2) == DVZ_OK);
    AT(_xf_emit_capped(figure, UINT64_C(1) << 20));
    AT(dvz_panel_visual_coord_state(panel, ring, &st));
    log_info(
        "ring 2000 rad, 1 MiB cap: status %u vertices %" PRIu64, st.status, st.derived_vertices);
    AT(st.status == DVZ_COORD_ATTACH_BUDGET_EXCEEDED);
    // PA4: a budget-refused attachment draws nothing, so no query family routes to it.
    DvzQueryRequest request = dvz_query_request();
    AT(_dvz_scene_query_family_ops_for_attach(panel, ring, NULL, &request) == NULL);
    // The same ring under the default cap draws, and reports its derived size.
    AT(_xf_emit_capped(figure, 0));
    AT(dvz_panel_visual_coord_state(panel, ring, &st));
    log_info(
        "ring 2000 rad: status %u rows %" PRIu64 " vertices %" PRIu64 " bytes %" PRIu64,
        st.status, st.derived_rows, st.derived_vertices, st.derived_bytes);
    AT(st.status == DVZ_COORD_ATTACH_DRAWN && st.derived_bytes > (UINT64_C(1) << 20));
    // Drawn again: the query routes to it (the path is item-queryable).
    AT(_dvz_scene_query_family_ops_for_attach(panel, ring, NULL, &request) != NULL);
    AT(st.derived_vertices <= DVZ_COORD_TESS_DEFAULT_BUDGET);
    AT(!(st.flags & DVZ_COORD_ATTACH_DEPTH_LIMITED));

    // A spiral edge at a 1e4 zoom needs more than 2^8 pieces per quarter turn: drawn, reported
    // as depth limited with its worst error.
    AT(dvz_visual_set_data(
           ring, "position", (vec3[2]){{0.0f, 0.5f, 0.0f}, {1.5f, 1.0f, 0.0f}}, 2) == DVZ_OK);
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    AT(dvz_panzoom_zoom(dvz_controller_panzoom(controller), (vec2){1e4f, 1e4f}) == DVZ_OK);
    AT(_xf_emit_capped(figure, 0));
    AT(dvz_panel_visual_coord_state(panel, ring, &st));
    log_info(
        "spiral at zoom 1e4: status %u flags 0x%x worst %.3g px", st.status, st.flags,
        st.worst_error_px);
    AT(st.status == DVZ_COORD_ATTACH_DRAWN && (st.flags & DVZ_COORD_ATTACH_DEPTH_LIMITED));
    AT(st.worst_error_px > DVZ_COORD_TESS_TOLERANCE_PX);
    dvz_scene_destroy(scene);
    return 0;
}


/*
 * The tessellated stroke bundle keeps one finite run per source run: path distances continue
 * across added rows (dashes run on), restart only after a non-finite source row, and colors and
 * widths interpolate along each source edge.
 */
static int test_xform_tess_stroke_runs(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    const double ts[5] = {0.2, 2.0, NAN, 3.0, 5.0};
    const double rs[5] = {0.8, 0.8, 0.5, 0.6, 0.6};
    DvzVisual* path = _xf_path(scene, ts, rs, 5, dvz_color_rgba(0, 255, 0, 255), 3.0f);
    AT(path != NULL);
    float widths[5] = {2.0f, 10.0f, 4.0f, 4.0f, 4.0f};
    DvzColor colors[5] = {
        dvz_color_rgba(0, 0, 0, 255), dvz_color_rgba(200, 100, 0, 255),
        dvz_color_rgba(0, 0, 0, 255), dvz_color_rgba(0, 0, 0, 255), dvz_color_rgba(0, 0, 0, 255)};
    AT(dvz_visual_set_data(path, "line_width", widths, 5) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 5) == DVZ_OK);
    AT(_xf_attach(panel, path, DVZ_COORD_INTERPOLATION_DATA) == 0);
    DvzCoordChain chain = {0};
    _attach_coord_chain(panel, _panel_visual_attach(panel, path), &chain);
    AT(chain.tessellate);

    DvzPathStrokeTess tess = {0};
    DvzPathStrokeView view = {0};
    AT(_path_stroke_view_tessellate(path, &chain, &tess, &view));
    AT(view.point_count > 5 && view.src_row != NULL);
    // Interpolated widths and colors on the first edge.
    for (uint64_t k = 0; k < view.point_count && view.src_row[k] == 0; k++)
    {
        const double t = tess.poly.src_t[k];
        AT(fabs(view.line_width[k] - (2.0 + 8.0 * t)) < 1e-4);
        AT(abs((int)view.color[k].r - (int)lround(200.0 * t)) <= 1);
    }
    DvzPathGpuCache cache = {0};
    AT(_path_stroke_cache_build_view(path, &cache, &view));
    uint32_t restarts = 0;
    for (uint64_t s = 0; s + 1 < cache.segment_count; s++)
    {
        const float end = cache.path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * (4 * s + 2)];
        const float next = cache.path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * (4 * (s + 1))];
        if (next == 0.0f)
            restarts++;
        else
            AT(fabsf(next - end) <= 1e-6f * fmaxf(1.0f, end));
    }
    log_info(
        "stroke runs: %" PRIu64 " rows, %" PRIu64 " segments, %u restarts", view.point_count,
        cache.segment_count, restarts);
    AT(restarts == 1);
    _path_stroke_gpu_cache_free(&cache);
    _path_stroke_tess_free(&tess);
    dvz_scene_destroy(scene);
    return 0;
}


/*
 * DATA interpolation of a family without a tessellated form is refused on projected panels (not
 * drawn, warned); CHORD stays supported, and anchors accept DATA (a vertex has no edge).
 */
static int test_xform_tess_refusals(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_xf_view(panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzColor colors[1] = {dvz_color_rgba(0, 255, 0, 255)};
    float width[1] = {3.0f};
    vec3 start[1] = {{0.5f, 0.5f, 0.0f}};
    vec3 end[1] = {{2.5f, 0.5f, 0.0f}};
    DvzVisual* segs[2] = {NULL, NULL};
    for (uint32_t i = 0; i < 2; i++)
    {
        segs[i] = dvz_segment(scene, 0);
        AT(segs[i] != NULL);
        AT(dvz_visual_set_data(segs[i], "position_start", start, 1) == DVZ_OK);
        AT(dvz_visual_set_data(segs[i], "position_end", end, 1) == DVZ_OK);
        AT(dvz_visual_set_data(segs[i], "color", colors, 1) == DVZ_OK);
        AT(dvz_visual_set_data(segs[i], "line_width", width, 1) == DVZ_OK);
    }
    AT(_xf_attach(panel, segs[0], DVZ_COORD_INTERPOLATION_DATA) == 0);
    AT(_xf_attach(panel, segs[1], DVZ_COORD_INTERPOLATION_CHORD) == 0);
    const double ts[2] = {0.5, 1.5}, rs[2] = {0.5, 0.7};
    DvzVisual* points = _xf_points(scene, ts, rs, 2, colors[0], 5.0f);
    AT(points != NULL);
    AT(_xf_attach(panel, points, DVZ_COORD_INTERPOLATION_DATA) == 0);
    // Cartesian: DATA has no effect.
    AT(dvz_panel_visual_coord_supported(panel, segs[0]));
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    AT(!dvz_panel_visual_coord_supported(panel, segs[0]));
    AT(dvz_panel_visual_coord_supported(panel, segs[1]));
    AT(dvz_panel_visual_coord_supported(panel, points));
    AT(_xf_frame_hash(figure, NULL) == 0);
    bool unsupported = false;
    AT(_scene_scale_stage_variant_info(segs[0], 0, NULL, NULL, &unsupported));
    AT(unsupported);
    AT(_scene_scale_stage_variant_info(segs[1], 0, NULL, NULL, &unsupported));
    AT(!unsupported);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  X1: drawn pixels, queries and Q1 on the GPU                                                  */
/*************************************************************************************************/

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define XF_W 240u
#define XF_H 240u

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint32_t fw, fh;
    uint8_t* rgba;
} XfGpu;


static int _xf_gpu_app(TstContext* suite, XfGpu* g)
{
    g->app = dvz_app(g->scene);
    if (g->app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    g->view = dvz_view_offscreen(g->app, g->figure, XF_W, XF_H);
    if (g->view == NULL)
        return -1;
    g->fw = XF_W;
    g->fh = XF_H;
    return 1;
}


static int _xf_gpu_frame(XfGpu* g, const char* name)
{
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        AT(dvz_view_request_frame(g->view) == DVZ_OK);
        AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
    }
    dvz_free(g->rgba);
    g->rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(g->view), &width, &height, &g->rgba) == DVZ_OK);
    AT(g->rgba != NULL && width == g->fw && height == g->fh);
    char path[TST_PATH_MAX] = {0};
    if (name != NULL && tst_tmp_path(name, path, sizeof(path)) == 0 &&
        dvz_view_capture_png(g->view, path) == 0)
        log_info("xform capture: %s", path);
    return 0;
}


static void _xf_gpu_free(XfGpu* g)
{
    dvz_free(g->rgba);
    if (g->app != NULL)
        dvz_app_destroy(g->app);
    if (g->scene != NULL)
        dvz_scene_destroy(g->scene);
    *g = (XfGpu){0};
}


/* Weighted centroid of the green-dominant pixels in a window. */
static uint32_t
_xf_centroid(const XfGpu* g, int32_t x0, int32_t y0, int32_t x1, int32_t y1, double out[2])
{
    double sx = 0, sy = 0, sw = 0;
    uint32_t lit = 0;
    for (int32_t y = y0 < 0 ? 0 : y0; y < y1 && y < (int32_t)g->fh; y++)
        for (int32_t x = x0 < 0 ? 0 : x0; x < x1 && x < (int32_t)g->fw; x++)
        {
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + (size_t)x)];
            const double w = (double)p[1] - fmax((double)p[0], (double)p[2]);
            if (w <= 40.0)
                continue;
            lit++;
            sx += w * (x + 0.5);
            sy += w * (y + 0.5);
            sw += w;
        }
    out[0] = sw > 0 ? sx / sw : NAN;
    out[1] = sw > 0 ? sy / sw : NAN;
    return lit;
}


static int _xf_query(XfGpu* g, double x, double y, DvzQueryResult* out)
{
    static uint64_t request_id = 7700;
    request_id++;
    AT(dvz_panel_query_px(
           g->panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(g->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(g->scene, &result));
    AT(result.request_id == request_id);
    *out = result;
    return 0;
}


/*
 * Polar points drawn on the GPU land on the analytic oracle pixels; a query on a drawn pixel hits
 * the right item and its Q1 data_position equals the analytic inverse of that pixel; points below
 * r_origin are not drawn.
 */
static int test_xform_gpu_polar_points(TstContext* suite, const TstCase* item)
{
    (void)item;
    XfGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, XF_W, XF_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_xf_view(g.panel, 0.0, 2 * XF_PI, -0.2, 1.0) == 0);
    // Compass orientation: zero at the top, clockwise; r_origin 0 hides r < 0.
    DvzCoordTransformDesc polar = _xf_polar(XF_PI / 2, -1.0, 0.0);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    const double ts[7] = {0.0, 0.7, 1.9, 3 * XF_PI / 4, 3.6, 5.2, 1.0};
    const double rs[7] = {0.8, 0.35, 0.6, 0.5, 0.9, 0.25, -0.1};
    DvzVisual* points = _xf_points(g.scene, ts, rs, 7, dvz_color_rgba(0, 255, 0, 255), 7.0f);
    AT(points != NULL);
    AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(g.panel, points, NULL) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(g.panel, points));

    int ready = _xf_gpu_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _xf_gpu_free(&g);
        return 0;
    }
    AT(_xf_gpu_frame(&g, "xform_polar_points.png") == 0);

    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g.panel, &plot));
    XfOracle o = {
        .w = plot.width,
        .h = plot.height,
        .offset = XF_PI / 2,
        .dir = -1.0,
        .rho0 = 0.0,
        .rho_max = 1.0,
        .theta_min = 0.0};
    uint32_t total = 0;
    for (uint32_t i = 0; i < 6; i++)
    {
        double px[2] = {0};
        _xf_oracle_fwd(&o, ts[i], rs[i], px);
        px[0] += plot.x;
        px[1] += plot.y;
        double c[2] = {0};
        const uint32_t lit = _xf_centroid(
            &g, (int32_t)px[0] - 8, (int32_t)px[1] - 8, (int32_t)px[0] + 9, (int32_t)px[1] + 9, c);
        log_info(
            "polar point %u: oracle (%.2f, %.2f) drawn (%.2f, %.2f) lit %u", i, px[0], px[1], c[0],
            c[1], lit);
        AT(lit >= 20);
        AT(fabs(c[0] - px[0]) <= 0.5 && fabs(c[1] - px[1]) <= 0.5);
        total += lit;

        // Query the drawn pixel under the point center.
        const double qx = floor(px[0]) + 0.5, qy = floor(px[1]) + 0.5;
        const uint8_t* p = &g.rgba[4 * ((size_t)qy * g.fw + (size_t)qx)];
        AT(p[1] > 150); // the queried pixel is drawn
        DvzQueryResult r = {0};
        AT(_xf_query(&g, qx, qy, &r) == 0);
        log_info(
            "  query (%.1f, %.1f): hit %d status %d item %" PRIu64, qx, qy, r.hit, r.status,
            r.item_id);
        AT(r.hit && r.status == DVZ_QUERY_STATUS_HIT);
        AT(r.item_id == i);
        AT(r.has_data_position);
        double want[2] = {0};
        const double plot_px[2] = {r.panel_position[0] - plot.x, r.panel_position[1] - plot.y};
        _xf_oracle_inv(&o, plot_px, want);
        log_info(
            "  Q1 (%.9f, %.9f) oracle (%.9f, %.9f)", r.data_position[0], r.data_position[1],
            want[0], want[1]);
        AT(fabs(r.data_position[0] - want[0]) <= 1e-5);
        AT(fabs(r.data_position[1] - want[1]) <= 1e-5);
        double readout[2] = {0};
        AT(dvz_panel_position_to_data(
            g.panel, DVZ_PANEL_COORD_PANEL_PX, r.panel_position, readout));
        AT(fabs(r.data_position[0] - readout[0]) <= 1e-12 * fmax(1.0, fabs(readout[0])));
        AT(fabs(r.data_position[1] - readout[1]) <= 1e-12 * fmax(1.0, fabs(readout[1])));
    }
    // The hidden point (r < r_origin) draws nothing: all green pixels belong to the six others.
    double c[2] = {0};
    AT(_xf_centroid(&g, 0, 0, (int32_t)g.fw, (int32_t)g.fh, c) == total);
    _xf_gpu_free(&g);
    return 0;
}



static bool _xf_lit(const XfGpu* g, double x, double y, uint32_t channel)
{
    const int32_t ix = (int32_t)floor(x), iy = (int32_t)floor(y);
    if (ix < 0 || iy < 0 || ix >= (int32_t)g->fw || iy >= (int32_t)g->fh)
        return false;
    const uint8_t* p = &g->rgba[4 * ((size_t)iy * g->fw + (size_t)ix)];
    return p[channel] > 150;
}


/* Panel pixel of a DATA point on the full-circle oracle panel. */
static void _xf_px(const XfOracle* o, const DvzRect* plot, double theta, double r, double out[2])
{
    _xf_oracle_fwd(o, theta, r, out);
    out[0] += plot->x;
    out[1] += plot->y;
}


/*
 * A DATA-interpolated path draws the projected curve (ring arcs and spirals) on the GPU, and a
 * query on a pixel of the curve far from its chord hits the authored edge id. A CHORD path keeps
 * straight chords between projected vertices.
 */
static int test_xform_gpu_tess_path(TstContext* suite, const TstCase* item)
{
    (void)item;
    XfGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, XF_W, XF_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_xf_view(g.panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, 0.0);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    // DATA: a one-edge ring arc (edge 0), then a two-edge spiral subpath (edges 1 and 2).
    const double ts[5] = {0.2, 2.8, 3.4, 4.6, 5.8};
    const double rs[5] = {0.8, 0.8, 0.3, 0.9, 0.5};
    DvzVisual* curve = _xf_path(g.scene, ts, rs, 5, dvz_color_rgba(0, 255, 0, 255), 5.0f);
    AT(curve != NULL);
    const uint32_t lengths[2] = {2, 3};
    AT(dvz_path_set_subpaths(curve, 2, lengths) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(curve, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(_xf_attach(g.panel, curve, DVZ_COORD_INTERPOLATION_DATA) == 0);
    // CHORD: the same arc at r = 0.5 stays one straight chord.
    const double ct[2] = {0.2, 2.8}, cr[2] = {0.5, 0.5};
    DvzVisual* chord = _xf_path(g.scene, ct, cr, 2, dvz_color_rgba(255, 0, 0, 255), 5.0f);
    AT(chord != NULL);
    AT(_xf_attach(g.panel, chord, DVZ_COORD_INTERPOLATION_CHORD) == 0);
    AT(dvz_panel_visual_coord_supported(g.panel, curve));
    AT(dvz_panel_visual_coord_supported(g.panel, chord));

    int ready = _xf_gpu_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _xf_gpu_free(&g);
        return 0;
    }
    AT(_xf_gpu_frame(&g, "xform_tess_path.png") == 0);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g.panel, &plot));
    const XfOracle o = {
        .w = plot.width, .h = plot.height, .offset = 0.0, .dir = 1.0, .rho0 = 0.0, .rho_max = 1.0};

    // The DATA arc is lit along the curve; its chord midpoint is not.
    double px[2] = {0};
    for (uint32_t j = 1; j < 20; j++)
    {
        const double t = (double)j / 20.0;
        _xf_px(&o, &plot, 0.2 + t * 2.6, 0.8, px);
        AT(_xf_lit(&g, px[0], px[1], 1));
        _xf_px(&o, &plot, 3.4 + t * 1.2, 0.3 + t * 0.6, px);
        AT(_xf_lit(&g, px[0], px[1], 1));
    }
    double a[2], b[2];
    _xf_px(&o, &plot, 0.2, 0.8, a);
    _xf_px(&o, &plot, 2.8, 0.8, b);
    AT(!_xf_lit(&g, 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), 1));
    // The CHORD path is lit at its chord midpoint, not on its arc.
    _xf_px(&o, &plot, 0.2, 0.5, a);
    _xf_px(&o, &plot, 2.8, 0.5, b);
    AT(_xf_lit(&g, 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1]), 0));
    _xf_px(&o, &plot, 1.5, 0.5, px);
    AT(!_xf_lit(&g, px[0], px[1], 0));

    // Queries on the curve report the authored edge ids; Q1 is the oracle inverse.
    const double qt[3] = {1.5, 4.0, 5.2}, qr[3] = {0.8, 0.6, 0.7};
    for (uint32_t e = 0; e < 3; e++)
    {
        _xf_px(&o, &plot, qt[e], qr[e], px);
        const double qx = floor(px[0]) + 0.5, qy = floor(px[1]) + 0.5;
        DvzQueryResult r = {0};
        AT(_xf_query(&g, qx, qy, &r) == 0);
        log_info(
            "tess query edge %u at (%.1f, %.1f): hit %d item %" PRIu64 " Q1 (%.6f, %.6f)", e, qx,
            qy, r.hit, r.item_id, r.data_position[0], r.data_position[1]);
        AT(r.hit && r.status == DVZ_QUERY_STATUS_HIT);
        AT(r.visual_id == curve->id);
        AT(r.item_id == e);
        AT(r.has_data_position);
        double want[2] = {0};
        const double plot_px[2] = {r.panel_position[0] - plot.x, r.panel_position[1] - plot.y};
        _xf_oracle_inv(&o, plot_px, want);
        AT(fabs(r.data_position[0] - want[0]) <= 1e-5);
        AT(fabs(r.data_position[1] - want[1]) <= 1e-5);
    }
    _xf_gpu_free(&g);
    return 0;
}


/*
 * A dashed DATA-interpolated ring arc keeps one continuous dash pattern along the projected arc:
 * dash phases measured along the arc land on the expected on/off pixels.
 */
static int test_xform_gpu_tess_dash(TstContext* suite, const TstCase* item)
{
    (void)item;
    XfGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, XF_W, XF_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_xf_view(g.panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, 0.0);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    // Three source edges on one ring: the pattern must run on across source and added rows.
    const double ts[4] = {0.2, 1.1, 2.0, 2.9};
    const double rs[4] = {0.8, 0.8, 0.8, 0.8};
    DvzVisual* path = _xf_path(g.scene, ts, rs, 4, dvz_color_rgba(0, 255, 0, 255), 5.0f);
    AT(path != NULL);
    DvzStrokeDash dash = dvz_stroke_dash();
    dash.count = 2;
    dash.pattern_px[0] = 10.0f;
    dash.pattern_px[1] = 10.0f;
    AT(dvz_path_set_dash(path, &dash) == DVZ_OK);
    AT(_xf_attach(g.panel, path, DVZ_COORD_INTERPOLATION_DATA) == 0);

    int ready = _xf_gpu_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _xf_gpu_free(&g);
        return 0;
    }
    AT(_xf_gpu_frame(&g, "xform_tess_dash.png") == 0);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g.panel, &plot));
    const XfOracle o = {
        .w = plot.width, .h = plot.height, .offset = 0.0, .dir = 1.0, .rho0 = 0.0, .rho_max = 1.0};
    const double k = fmin(o.w, o.h) / 2.0;
    const double radius_px = 0.8 * k;
    const double length_px = radius_px * 2.7;
    uint32_t checked = 0, bad = 0;
    for (double arc = 3.0; arc <= length_px - 3.0; arc += 0.5)
    {
        const double d = fmod(arc, 20.0);
        const bool inside = d >= 2.0 && d <= 8.0;
        const bool outside = d >= 12.0 && d <= 18.0;
        if (!inside && !outside)
            continue;
        double px[2] = {0};
        _xf_px(&o, &plot, 0.2 + arc / radius_px, 0.8, px);
        const int32_t ix = (int32_t)floor(px[0]), iy = (int32_t)floor(px[1]);
        const uint8_t* p = &g.rgba[4 * ((size_t)iy * g.fw + (size_t)ix)];
        checked++;
        if ((inside && p[1] < 150) || (outside && p[1] > 60))
        {
            if (bad < 6)
                log_warn("polar dash mismatch arc=%.1f g=%u", arc, p[1]);
            bad++;
        }
    }
    log_info("polar dash: %u samples, %u mismatches, arc %.1f px", checked, bad, length_px);
    AT(checked > 100);
    AT(bad == 0);
    _xf_gpu_free(&g);
    return 0;
}



/*
 * A projected image item is hit only inside its drawn sector: a query on a sector pixel reports
 * the item; a query inside the covering quad but outside the sector (the hole below r0) misses.
 */
static int test_xform_gpu_image_query(TstContext* suite, const TstCase* item)
{
    (void)item;
    XfGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, XF_W, XF_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_xf_view(g.panel, 0.0, 2 * XF_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _xf_polar(0.0, 1.0, 0.0);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    DvzVisual* image = dvz_image(g.scene, 0);
    AT(image != NULL);
    vec3 position[1] = {{0.5f, 0.4f, 0.0f}};
    vec2 extent[1] = {{4.0f, 0.5f}};
    vec2 anchor[1] = {{-1.0f, -1.0f}};
    const uint8_t texels[4] = {0, 255, 0, 255};
    AT(dvz_visual_set_data(image, "position", position, 1) == DVZ_OK);
    AT(dvz_visual_set_data(image, "extent", extent, 1) == DVZ_OK);
    AT(dvz_visual_set_data(image, "anchor", anchor, 1) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(image, texels, 1, 1, 4) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(g.panel, image, NULL) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(g.panel, image));

    int ready = _xf_gpu_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _xf_gpu_free(&g);
        return 0;
    }
    AT(_xf_gpu_frame(&g, "xform_image_query.png") == 0);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g.panel, &plot));
    const XfOracle o = {
        .w = plot.width, .h = plot.height, .offset = 0.0, .dir = 1.0, .rho0 = 0.0, .rho_max = 1.0};
    // Inside the sector: drawn and hit, near both arcs and both radial edges.
    const double in_t[4] = {2.5, 0.6, 4.4, 2.5}, in_r[4] = {0.65, 0.65, 0.65, 0.88};
    for (uint32_t i = 0; i < 4; i++)
    {
        double px[2] = {0};
        _xf_px(&o, &plot, in_t[i], in_r[i], px);
        const double qx = floor(px[0]) + 0.5, qy = floor(px[1]) + 0.5;
        AT(_xf_lit(&g, qx, qy, 1));
        DvzQueryResult r = {0};
        AT(_xf_query(&g, qx, qy, &r) == 0);
        log_info("image query in (%.1f, %.1f): hit %d item %" PRIu64, qx, qy, r.hit, r.item_id);
        AT(r.hit && r.visual_id == image->id && r.item_id == 0);
    }
    // Outside the sector but inside its covering quad: neither drawn nor hit.
    const double out_t[3] = {2.5, 0.0, 5.0}, out_r[3] = {0.2, 0.0, 0.3};
    for (uint32_t i = 0; i < 3; i++)
    {
        double px[2] = {0};
        _xf_px(&o, &plot, out_t[i], out_r[i], px);
        const double qx = floor(px[0]) + 0.5, qy = floor(px[1]) + 0.5;
        AT(!_xf_lit(&g, qx, qy, 1));
        DvzQueryResult r = {0};
        AT(_xf_query(&g, qx, qy, &r) == 0);
        log_info("image query out (%.1f, %.1f): hit %d", qx, qy, r.hit);
        AT(!r.hit);
    }
    _xf_gpu_free(&g);
    return 0;
}
#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

int test_scene_coord_transform(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("coord-transform");
    const char* tags = "scene";
    TST_CASE(test_xform_desc_abi);
    TST_CASE(test_xform_desc_refusals);
    TST_CASE(test_xform_polar_math);
    TST_CASE(test_xform_panel_slot);
    TST_CASE(test_xform_readout);
    TST_CASE(test_xform_rebuild_rules);
    TST_CASE(test_xform_identity);
    TST_CASE(test_xform_tess_sagitta);
    TST_CASE(test_xform_tess_pan_bucket);
    TST_CASE(test_xform_tess_budget);
    TST_CASE(test_xform_tess_derived_budget);
    TST_CASE(test_xform_tess_stroke_runs);
    TST_CASE(test_xform_tess_refusals);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[] = {
        "test_xform_gpu_polar_points", "test_xform_gpu_tess_path", "test_xform_gpu_tess_dash",
        "test_xform_gpu_image_query"};
    TstFunction gpu_fns[] = {
        test_xform_gpu_polar_points, test_xform_gpu_tess_path, test_xform_gpu_tess_dash,
        test_xform_gpu_image_query};
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(gpu_fns); i++)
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
