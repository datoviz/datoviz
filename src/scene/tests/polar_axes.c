/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  ARCH-POLAR-1 tests: polar guides (P2), polar clip (P3), navigation (P4), images (P5) */
/*************************************************************************************************/

/*
 * The guide checks compare the prepared ticks and label boxes with an analytic oracle built from
 * the plot rectangle only: on a full circle with an equal aspect and no padding, the pole is the
 * plot center and the outer spine radius is half the plot side. The GPU checks classify every
 * pixel of a capture with the same oracle and require the DATA draws to stay inside the drawn
 * annular sector. Set DVZ_TEST_POLAR_SHOTS to a directory to write the captures as PNG files.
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
#include "annotation/polar_axes_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/generated_visual_policy.h"
#include "query/internal.h"
#include "scene_emit/scale_stage.h"
#include "shaders/_shader_registry.h"
#include "datoviz/canvas.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/input/router.h"
#include "datoviz/scene.h"
#include "datoviz/scene/text.h"
#include "domain/field_internal.h"
#include "helpers.h"
#include "../../drp2/_stream.h"
#include "test_scene.h"
#include "testing.h"

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/fileio/fileio.h"
#endif



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define PA_PI 3.14159265358979323846


static int _pa_view(DvzPanel* panel, double t0, double t1, double r0, double r1)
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


static DvzCoordTransformDesc _pa_polar(double offset, double direction, double origin)
{
    DvzCoordTransformDesc desc = dvz_coord_transform_desc();
    desc.kind = DVZ_COORD_TRANSFORM_POLAR;
    desc.params[0] = offset;
    desc.params[1] = direction;
    desc.params[2] = origin;
    return desc;
}


/* Emit one CPU frame (runs the guide prepare and the layout) at a user scale. */
static float PA_USER_SCALE = 1.0f;

static int _pa_emit(DvzFigure* figure)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.user_scale = PA_USER_SCALE;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, &cfg);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    return 0;
}


/* Emit until the reserve fixed point is stable (at most a few frames). */
static int _pa_settle(DvzFigure* figure, DvzPolarAxes* axes)
{
    for (uint32_t i = 0; i < 4; i++)
    {
        AT(_pa_emit(figure) == 0);
        if (axes->overlay_valid)
            return 0;
    }
    AT(axes->overlay_valid);
    return 0;
}


/* Full-circle oracle: pole and outer radius (figure px) from the plot rectangle alone. */
typedef struct
{
    double pole[2];
    double radius;
    double offset, dir;
    double r_lo, r_hi; /* DATA radius at the pole and at the spine (linear radius) */
} PaOracle;


static void _pa_oracle(const DvzPanel* panel, PaOracle* o)
{
    DvzRect plot = {0};
    (void)dvz_panel_plot_rect_px(panel, &plot);
    float x = 0, y = 0, w = 0, h = 0;
    _scene_panel_pixel_rect(panel, &x, &y, &w, &h);
    o->pole[0] = x + plot.x + 0.5 * plot.width;
    o->pole[1] = y + plot.y + 0.5 * plot.height;
    o->radius = 0.5 * fmin(plot.width, plot.height);
}


static void _pa_oracle_px(const PaOracle* o, double theta, double r, double out[2])
{
    const double phi = o->offset + o->dir * theta;
    const double s = o->radius * (r - o->r_lo) / (o->r_hi - o->r_lo);
    out[0] = o->pole[0] + s * cos(phi);
    out[1] = o->pole[1] - s * sin(phi);
}


/* Ray-exit placement of a w x h box beyond an anchor along a unit direction (independent). */
static void _pa_beyond(const double a[2], const double n[2], double w, double h, double out[2])
{
    const double tx = fabs(n[0]) > 1e-12 ? 0.5 * w / fabs(n[0]) : INFINITY;
    const double ty = fabs(n[1]) > 1e-12 ? 0.5 * h / fabs(n[1]) : INFINITY;
    const double t = fmin(tx, ty);
    out[0] = a[0] + n[0] * t;
    out[1] = a[1] + n[1] * t;
}


static bool _pa_nice_step(double step)
{
    const double e = pow(10.0, floor(log10(step) + 1e-9));
    const double m = step / e;
    return fabs(m - 1.0) < 1e-9 || fabs(m - 2.0) < 1e-9 || fabs(m - 2.5) < 1e-9 ||
           fabs(m - 5.0) < 1e-9 || fabs(m - 10.0) < 1e-9;
}



/*************************************************************************************************/
/*  P2: refusals and setters                                                                     */
/*************************************************************************************************/

static int test_polar_guides_refusals(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);

    // A Cartesian panel has no polar axes.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_polar_axes(panel) == NULL);
    AT(panel->polar_axes == NULL);

    // A reversed radius domain is refused (GSP_POLAR_R_REVERSED), the panel stays Cartesian.
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 1.0, 0.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_coord_transform(panel, &polar) != DVZ_OK);
    AT(panel->coord_transform.kind == DVZ_COORD_TRANSFORM_NONE);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_polar_axes(panel) == NULL);

    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(axes != NULL);
    AT(dvz_panel_polar_axes(panel) == axes);

    // Invalid arguments leave the settings unchanged.
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    const DvzAxisTickPolicy before = axes->tick_policy[1];
    policy.target_count = 1;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_polar_axes_set_tick_policy(axes, DVZ_DIM_Y, &policy) != DVZ_OK);
    policy.target_count = 65;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_polar_axes_set_tick_policy(axes, DVZ_DIM_Y, &policy) != DVZ_OK);
    AT(memcmp(&before, &axes->tick_policy[1], sizeof(before)) == 0);
    policy.target_count = 4;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_polar_axes_set_tick_policy(axes, DVZ_DIM_Z, &policy) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_polar_axes_set_rlabel_angle(axes, NAN) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_polar_axes_set_navigation(axes, 0x08u) != DVZ_OK);
    AT(axes->navigation == DVZ_POLAR_NAV_ALL);

    // A twin X or Y domain (domain 1) is refused on the projected panel; nothing is attached.
    DvzVisual* twin = dvz_point(scene, 0);
    DvzVisualAttachDesc twin_desc = dvz_visual_attach_desc();
    twin_desc.domain_y = 1;
    const uint32_t attached = panel->visual_count;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, twin, &twin_desc) != DVZ_OK);
    twin_desc.domain_y = 0;
    twin_desc.domain_x = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_add_visual(panel, twin, &twin_desc) != DVZ_OK);
    AT(panel->visual_count == attached);
    double values[65] = {0};
    for (uint32_t i = 0; i < 65; i++)
        values[i] = (double)i / 64.0;
    DvzAxisTicks ticks = {DVZ_STRUCT_INIT_FIELDS(DvzAxisTicks)};
    ticks.values = values;
    ticks.count = 65;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_polar_axes_set_ticks(axes, DVZ_DIM_Y, &ticks) != DVZ_OK);
    AT(!axes->explicit_ticks[1]);
    DvzAxisStyle style = dvz_axis_style();
    style.tick_size_px = -1.0f;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_polar_axes_set_style(axes, DVZ_DIM_X, &style) != DVZ_OK);

    // Valid setters are applied.
    AT(dvz_polar_axes_set_tick_policy(axes, DVZ_DIM_Y, &policy) == DVZ_OK);
    AT(axes->tick_policy[1].target_count == 4);
    AT(dvz_polar_axes_set_rlabel_angle(axes, 1.0) == DVZ_OK);
    AT(dvz_polar_axes_set_navigation(axes, DVZ_POLAR_NAV_ZOOM) == DVZ_OK);
    DvzPolarAxesState state = {.struct_size = sizeof(state)};
    AT(dvz_polar_axes_state(axes, &state));
    AT(state.rlabel_angle == 1.0 && state.navigation == DVZ_POLAR_NAV_ZOOM);
    // A truncated state struct is refused.
    DvzPolarAxesState small = {.struct_size = 8};
    AT(!dvz_polar_axes_state(axes, &small));
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  P2: full-circle guides against the analytic oracle                                           */
/*************************************************************************************************/

static int _pa_full_circle(TstContext* suite, double offset, double dir, uint32_t fw, uint32_t fh)
{
    (void)suite;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, fw, fh, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(offset, dir, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(axes != NULL);
    AT(_pa_settle(figure, axes) == 0);

    DvzPolarAxesState state = {.struct_size = sizeof(state)};
    AT(dvz_polar_axes_state(axes, &state));
    AT(state.status == DVZ_POLAR_AXES_STATUS_OK);
    AT(state.r_view == 1.0);
    AT(state.flags == 0); // the native font measured every label

    // Angle ticks: the eight multiples of 45 degrees, Matplotlib ThetaFormatter labels.
    AT(state.theta_tick_count == 8);
    static const char* deg[8] = {"0°", "45°", "90°", "135°", "180°", "225°", "270°", "315°"};
    for (uint32_t i = 0; i < 8; i++)
    {
        AT(fabs(axes->ticks[0].values[i] - i * PA_PI / 4) < 1e-12);
        AT(strcmp(axes->ticks[0].labels[i], deg[i]) == 0);
    }
    // Radius ticks: nice step, inside (0, 1], the origin tick dropped (RadialLocator).
    const DvzPolarTicks* rt = &axes->ticks[1];
    AT(rt->count >= 2 && state.r_tick_count == rt->count);
    const double step = rt->values[1] - rt->values[0];
    AT(_pa_nice_step(step));
    for (uint32_t i = 0; i < rt->count; i++)
    {
        AT(rt->values[i] > 0.0 && rt->values[i] <= 1.0 + 1e-12);
        AT(fabs(rt->values[i] / step - round(rt->values[i] / step)) < 1e-9);
        AT(i == 0 || fabs(rt->values[i] - rt->values[i - 1] - step) < 1e-9);
    }
    AT(fabs(rt->values[rt->count - 1] + step - 1.0) > 1e-9 || rt->values[rt->count - 1] > 1.0);

    // The plot box is square (equal aspect) and inside the panel.
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(fabs(plot.width - plot.height) <= 1.0);
    PaOracle o = {.offset = offset, .dir = dir, .r_lo = 0.0, .r_hi = 1.0};
    _pa_oracle(panel, &o);

    // Angle labels: beyond the spine by gap + spine/2 + tick length, touching that point.
    const DvzAxisStyle* st = &axes->style[0];
    const double d = st->tick_gap_px + (st->show_spine ? 0.5 * st->spine_width : 0.0) +
                     (st->show_major_ticks ? st->major_tick_length : 0.0);
    float px = 0, py = 0, pw = 0, ph = 0;
    _scene_panel_pixel_rect(panel, &px, &py, &pw, &ph);
    double worst = 0.0;
    for (uint32_t i = 0; i < 8; i++)
    {
        double p[2] = {0};
        _pa_oracle_px(&o, axes->ticks[0].values[i], 1.0, p);
        const double n[2] = {(p[0] - o.pole[0]) / o.radius, (p[1] - o.pole[1]) / o.radius};
        const double a[2] = {p[0] + n[0] * d, p[1] + n[1] * d};
        const double* sz = axes->label_size[0][i];
        AT(sz[0] > 0.0 && sz[1] > 0.0);
        double c[2] = {0};
        _pa_beyond(a, n, sz[0], sz[1], c);
        const double* got = axes->label_center[0][i];
        worst = fmax(worst, fmax(fabs(got[0] - c[0]), fabs(got[1] - c[1])));
        // Every label box lies in the panel (the reserve made room for it).
        AT(got[0] - 0.5 * sz[0] >= px - 0.5 && got[0] + 0.5 * sz[0] <= px + pw + 0.5);
        AT(got[1] - 0.5 * sz[1] >= py - 0.5 && got[1] + 0.5 * sz[1] <= py + ph + 0.5);
    }
    // Radius labels: bottom-left corner at the DATA point on the radius-label ray.
    for (uint32_t i = 0; i < rt->count; i++)
    {
        double p[2] = {0};
        _pa_oracle_px(&o, axes->rlabel_angle, rt->values[i], p);
        const double* sz = axes->label_size[1][i];
        const double* got = axes->label_center[1][i];
        AT(sz[0] > 0.0);
        worst = fmax(
            worst, fmax(fabs(got[0] - (p[0] + 0.5 * sz[0])), fabs(got[1] - (p[1] - 0.5 * sz[1]))));
    }
    log_info(
        "polar guides full circle (offset %.3g, dir %+.0f, %ux%u): plot %.1fx%.1f, %u r ticks "
        "(step %g), worst label offset %.3g px",
        offset, dir, fw, fh, plot.width, plot.height, rt->count, step, worst);
    AT(worst <= 1e-3);

    // The "0°" label sits on the screen direction of the offset.
    const double* c0 = axes->label_center[0][0];
    const double phi = atan2(-(c0[1] - o.pole[1]), c0[0] - o.pole[0]);
    AT(fabs(remainder(phi - offset, 2 * PA_PI)) < 0.2);
    // Direction: the 90° label is a quarter turn from it in the direction's sense.
    const double* c2 = axes->label_center[0][2];
    const double phi2 = atan2(-(c2[1] - o.pole[1]), c2[0] - o.pole[0]);
    AT(fabs(remainder(phi2 - (offset + dir * PA_PI / 2), 2 * PA_PI)) < 0.2);
    dvz_scene_destroy(scene);
    return 0;
}


static int test_polar_guides_full_circle(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_pa_full_circle(suite, 0.0, 1.0, 400, 400) == 0);
    AT(_pa_full_circle(suite, PA_PI / 2, -1.0, 400, 400) == 0);
    // Narrow and wide panels: the disc stays round and centered, the labels fit.
    AT(_pa_full_circle(suite, 0.3, 1.0, 640, 260) == 0);
    AT(_pa_full_circle(suite, 0.3, -1.0, 260, 640) == 0);
    return 0;
}



/*************************************************************************************************/
/*  P2: sectors, holes and log radius                                                            */
/*************************************************************************************************/

static int test_polar_guides_sector(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 420, 360, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    // Quarter sector with a hole: r in [0.5, 2] drawn from r_origin 0.25.
    AT(_pa_view(panel, 0.0, PA_PI / 2, 0.5, 2.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.4, -1.0, 0.25);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(_pa_settle(figure, axes) == 0);

    DvzPolarFrame frame = {0};
    AT(_panel_polar_frame(panel, &frame));
    AT(!frame.full && fabs(frame.rho_in - 0.25) < 1e-12 && frame.r_in == 0.5);

    // Angle ticks: nice degrees inside the sector, labels with the degree sign.
    const DvzPolarTicks* tt = &axes->ticks[0];
    AT(tt->count >= 2);
    for (uint32_t i = 0; i < tt->count; i++)
    {
        const double deg = tt->values[i] * 180.0 / PA_PI;
        AT(tt->values[i] >= -1e-12 && tt->values[i] <= PA_PI / 2 + 1e-12);
        AT(fabs(deg / 15.0 - round(deg / 15.0)) < 1e-9 ||
           fabs(deg / 10.0 - round(deg / 10.0)) < 1e-9);
        char want[32];
        dvz_snprintf(want, sizeof(want), "%.0f°", deg);
        AT(strcmp(tt->labels[i], want) == 0);
    }
    // Radius ticks inside [r_min, r_max]; no origin drop on a sector.
    const DvzPolarTicks* rt = &axes->ticks[1];
    AT(rt->count >= 2);
    for (uint32_t i = 0; i < rt->count; i++)
        AT(rt->values[i] >= 0.5 - 1e-12 && rt->values[i] <= 2.0 + 1e-12);

    // Radius labels sit outside the sector, next to the start edge (theta_max for dir -1).
    for (uint32_t i = 0; i < rt->count; i++)
    {
        const double* c = axes->label_center[1][i];
        double edge[2] = {0}, uv[2] = {0};
        AT(dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){PA_PI / 2, rt->values[i]}, edge));
        _polar_frame_px_to_uv(&frame, c, uv);
        const double ang = atan2(uv[1], uv[0]);
        AT(!_polar_frame_contains_px(&frame, c));
        AT(ang > PA_PI / 2 - 1e-9 || ang < -PA_PI / 2); // beyond the start edge
        AT(hypot(c[0] - edge[0], c[1] - edge[1]) < 60.0);
    }
    // Angle labels lie outside the outer arc.
    for (uint32_t i = 0; i < tt->count; i++)
    {
        double uv[2] = {0};
        _polar_frame_px_to_uv(&frame, axes->label_center[0][i], uv);
        AT(hypot(uv[0], uv[1]) > frame.rho_view);
    }
    log_info("polar sector: %u angle ticks, %u radius ticks", tt->count, rt->count);
    dvz_scene_destroy(scene);
    return 0;
}


static int test_polar_guides_log(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 1.0, 1000.0) == 0);
    DvzAxisScaleDesc log = dvz_axis_scale_desc();
    log.kind = DVZ_AXIS_SCALE_LOG;
    AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log) == DVZ_OK);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(_pa_settle(figure, axes) == 0);
    // Decades; the origin decade (r = 1) is dropped on a full circle without a hole.
    const DvzPolarTicks* rt = &axes->ticks[1];
    AT(rt->count == 3);
    AT(fabs(rt->values[0] - 10.0) < 1e-9 && fabs(rt->values[1] - 100.0) < 1e-9 &&
       fabs(rt->values[2] - 1000.0) < 1e-9);
    // The label of 100 sits at the middle of the radius (log), on the label ray.
    PaOracle o = {.offset = 0.0, .dir = 1.0, .r_lo = 0.0, .r_hi = 3.0};
    _pa_oracle(panel, &o);
    double p[2] = {0};
    _pa_oracle_px(&o, axes->rlabel_angle, 2.0, p);
    const double* c = axes->label_center[1][1];
    const double* sz = axes->label_size[1][1];
    AT(fabs(c[0] - 0.5 * sz[0] - p[0]) < 1e-3 && fabs(c[1] + 0.5 * sz[1] - p[1]) < 1e-3);
    log_info("polar log radius ticks: %s %s %s", rt->labels[0], rt->labels[1], rt->labels[2]);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  P2/P3: caching, user scale, lifecycle and clip metadata                                     */
/*************************************************************************************************/

/* z_layer of the panel background slot, or INT32_MIN when the panel has none. */
static int32_t _pa_background_z(const DvzPanel* panel)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->background_visual != NULL && panel->visuals[i].visual == panel->background_visual)
            return panel->visuals[i].z_layer;
    return INT32_MIN;
}


static int test_polar_guides_lifecycle(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzVisual* points = dvz_point(scene, 0);
    vec3 pos[1] = {{1.0f, 0.5f, 0.0f}};
    const DvzColor color[1] = {{0, 255, 0, 255}};
    const float size[1] = {8.0f};
    AT(dvz_visual_set_data(points, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "color", color, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, points, NULL) == DVZ_OK);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(_pa_settle(figure, axes) == 0);
    // PA7: the background keeps its bottom-most policy z (below the polar grid) without any
    // polar-local lowering, before and after the projection is cleared.
    const int32_t bg_z =
        _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_PANEL_BACKGROUND).z_layer;
    AT(bg_z < _scene_generated_visual_policy(DVZ_GENERATED_VISUAL_POLAR_GRID).z_layer);
    AT(_pa_background_z(panel) == bg_z);

    // The DATA attachment is polar-clipped; the generated guides are not.
    DvzPanelAttach* data_attach = NULL;
    uint32_t clipped = 0, guides = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        DvzPolarClip clip = {0};
        const bool on = _panel_polar_clip(panel, &panel->visuals[i], &clip);
        if (panel->visuals[i].has_generated_role)
        {
            guides++;
            AT(!on);
            continue;
        }
        data_attach = &panel->visuals[i];
        AT(on && clip.full && clip.rho_in == 0.0 && clip.rho_view == 1.0);
        clipped++;
    }
    AT(clipped == 1 && guides >= 4 && data_attach != NULL);

    // An unchanged frame rebuilds nothing.
    const uint64_t rev = axes->revision, geo = axes->geometry_rebuilds;
    AT(_pa_emit(figure) == 0);
    AT(axes->revision == rev && axes->geometry_rebuilds == geo);

    // A user scale scales the measured labels and the reserve.
    const double w1 = axes->label_size[0][0][0];
    PA_USER_SCALE = 2.0f;
    AT(_pa_settle(figure, axes) == 0);
    PA_USER_SCALE = 1.0f;
    AT(axes->revision > rev);
    AT(fabs(axes->label_size[0][0][0] / w1 - 2.0) < 0.05);
    AT(_pa_settle(figure, axes) == 0);

    // Clearing the projection hides the guides and leaves no stale clip.
    AT(dvz_panel_set_coord_transform(panel, NULL) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    DvzPolarAxesState state = {.struct_size = sizeof(state)};
    AT(dvz_polar_axes_state(axes, &state));
    AT(state.status == DVZ_POLAR_AXES_STATUS_NO_POLAR);
    DvzPolarClip clip = {0};
    AT(!_panel_polar_clip(panel, data_attach, &clip));
    for (uint32_t i = 0; i < panel->visual_count; i++)
        AT(!_panel_polar_clip(panel, &panel->visuals[i], &clip));
    AT(_pa_background_z(panel) == bg_z);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(fabs(plot.width - 400) < 1e-3 && fabs(plot.height - 400) < 1e-3); // reserve released

    // Setting it again restores them with the kept settings.
    AT(dvz_polar_axes_set_rlabel_angle(axes, 0.5) == DVZ_OK);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    AT(_pa_settle(figure, axes) == 0);
    AT(dvz_polar_axes_state(axes, &state));
    AT(state.status == DVZ_POLAR_AXES_STATUS_OK && state.rlabel_angle == 0.5);

    // Hidden guides keep their settings and release their reserve.
    AT(dvz_polar_axes_set_visible(axes, false) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    AT(_pa_emit(figure) == 0);
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(fabs(plot.width - 400) < 1e-3);
    dvz_scene_destroy(scene);
    return 0;
}



/* PA1: lit and fragment-clip primitives on a POLAR panel draw with their polar clip variant. A
 * figure with polar axes, a lit DATA fill, a lit CHORD triangle and a Cartesian neighbour panel
 * emits every frame, and both lit attachments report DRAWN. (Before, the lit fragment had no
 * polar variant: its draw was dropped at emit time and the whole frame failed.) */
static int test_polar_lit_fill_emits(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzPanel* cart = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    AT(axes != NULL);
    DvzVisual* lit[2] = {NULL, NULL};
    for (uint32_t k = 0; k < 2; k++)
    {
        lit[k] = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        vec3 pos[3] = {{0.2f, 0.2f, 0}, {1.4f, 0.9f, 0}, {2.6f, 0.5f, 0}};
        vec3 normal[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
        const DvzColor c[3] = {{0, 255, 0, 255}, {0, 255, 0, 255}, {0, 255, 0, 255}};
        AT(dvz_visual_set_data(lit[k], "position", pos, 3) == DVZ_OK);
        AT(dvz_visual_set_data(lit[k], "normal", normal, 3) == DVZ_OK);
        AT(dvz_visual_set_data(lit[k], "color", c, 3) == DVZ_OK);
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_PHONG;
        AT(dvz_visual_set_material(lit[k], &material) == DVZ_OK);
        DvzVisualAttachDesc attach = dvz_visual_attach_desc();
        attach.interpolation =
            k == 0 ? DVZ_COORD_INTERPOLATION_DATA : DVZ_COORD_INTERPOLATION_CHORD;
        AT(dvz_panel_add_visual(panel, lit[k], &attach) == DVZ_OK);
    }
    DvzVisual* points = dvz_point(scene, 0);
    vec3 ppos[1] = {{0.5f, 0.5f, 0}};
    const float size[1] = {8.0f};
    const DvzColor pcolor[1] = {{255, 0, 0, 255}};
    AT(dvz_visual_set_data(points, "position", ppos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "color", pcolor, 1) == DVZ_OK);
    AT(dvz_panel_add_visual(cart, points, NULL) == DVZ_OK);
    for (uint32_t f = 0; f < 3; f++)
        AT(_pa_emit(figure) == 0);
    for (uint32_t k = 0; k < 2; k++)
    {
        DvzCoordAttachState state = {.struct_size = sizeof(state)};
        AT(dvz_panel_visual_coord_state(panel, lit[k], &state));
        AT(state.status == DVZ_COORD_ATTACH_DRAWN);
        AT(dvz_panel_visual_coord_supported(panel, lit[k]));
    }
    // The fragment selection agrees: the lit and fragment-clip variants have polar variants.
    AT(_scene_builtin_shader_polar_clip(DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT));
    AT(_scene_builtin_shader_polar_clip(DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT_CLIP));
    AT(_scene_builtin_shader_polar_clip(DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_CLIP));
    AT(_scene_builtin_shader_polar_clip(DVZ_SCENE_BUILTIN_SHADER_WBOIT_ACCUM_LIT));
    AT(_scene_builtin_shader_polar_clip(DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE));
    dvz_scene_destroy(scene);
    return 0;
}



/* PA1: one DATA attachment on a POLAR panel, next to a Cartesian panel. */
typedef enum
{
    PA_FRAG_SPLAT,
    PA_FRAG_SPLAT_WBOIT,
    PA_FRAG_TEXTURED_MESH,
    PA_FRAG_PRIMITIVE_PEEL,
    PA_FRAG_MESH_PRIMITIVE,
    PA_FRAG_PRIMITIVE_WBOIT,
    PA_FRAG_POINT_WBOIT,
    PA_FRAG_POINT_EDL,
    PA_FRAG_PRIMITIVE_AO,
    PA_FRAG_PRIMITIVE_OCCLUDED,
    PA_FRAG_COUNT,
} PaFragCase;


static DvzVisual* _pa_frag_visual(DvzScene* scene, PaFragCase kind)
{
    const vec3 tri[3] = {{0.2f, 0.2f, 0}, {1.4f, 0.9f, 0}, {2.6f, 0.5f, 0}};
    const DvzColor green[3] = {{0, 255, 0, 255}, {0, 255, 0, 255}, {0, 255, 0, 255}};
    DvzVisual* v = NULL;
    switch (kind)
    {
    case PA_FRAG_SPLAT:
    case PA_FRAG_SPLAT_WBOIT:
    {
        v = dvz_splat(scene, 0);
        const vec2 sigma[3] = {{4, 4}, {4, 4}, {4, 4}};
        const float angle[3] = {0, 0, 0};
        if (dvz_visual_set_data(v, "position", tri, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "color", green, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "sigma", sigma, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "angle", angle, 3) != DVZ_OK)
            return NULL;
        if (kind == PA_FRAG_SPLAT_WBOIT && dvz_visual_set_alpha_mode(v, DVZ_ALPHA_WBOIT) != DVZ_OK)
            return NULL;
        return v;
    }
    case PA_FRAG_TEXTURED_MESH:
    case PA_FRAG_MESH_PRIMITIVE:
    {
        v = dvz_mesh(scene, 0);
        const vec2 uv[3] = {{0, 0}, {1, 0}, {0, 1}};
        const vec3 normal[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
        if (dvz_visual_set_data(v, "position", tri, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "color", green, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "normal", normal, 3) != DVZ_OK)
            return NULL;
        if (kind == PA_FRAG_MESH_PRIMITIVE)
            return v;
        uint8_t pixels[2 * 2 * 4];
        memset(pixels, 200, sizeof(pixels));
        DvzSampledFieldDesc fd = dvz_sampled_field_desc();
        fd.semantic = DVZ_FIELD_SEMANTIC_COLOR;
        fd.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
        fd.width = 2;
        fd.height = 2;
        DvzSampledField* field = dvz_sampled_field(scene, &fd);
        DvzFieldDataView view = dvz_field_data_view();
        view.data = pixels;
        view.bytes_per_row = 2 * 4;
        view.rows_per_image = 2;
        if (field == NULL || dvz_sampled_field_set_data(field, &view) != DVZ_OK ||
            dvz_visual_set_data(v, "texcoords", uv, 3) != DVZ_OK ||
            dvz_visual_set_field(v, "texture", field) != DVZ_OK)
            return NULL;
        return v;
    }
    case PA_FRAG_PRIMITIVE_PEEL:
    case PA_FRAG_PRIMITIVE_WBOIT:
    {
        v = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        DvzColor c[3] = {{0, 255, 0, 128}, {0, 255, 0, 128}, {0, 255, 0, 128}};
        if (dvz_visual_set_data(v, "position", tri, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "color", c, 3) != DVZ_OK ||
            dvz_visual_set_alpha_mode(
                v, kind == PA_FRAG_PRIMITIVE_PEEL ? DVZ_ALPHA_DEPTH_PEEL : DVZ_ALPHA_WBOIT) !=
                DVZ_OK)
            return NULL;
        return v;
    }
    case PA_FRAG_PRIMITIVE_AO:
    case PA_FRAG_PRIMITIVE_OCCLUDED:
    {
        v = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        const vec3 normal[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
        if (dvz_visual_set_data(v, "position", tri, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "normal", normal, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "color", green, 3) != DVZ_OK)
            return NULL;
        if (kind == PA_FRAG_PRIMITIVE_OCCLUDED &&
            (dvz_visual_set_scene_occluder(v, true) != DVZ_OK ||
             dvz_visual_set_scene_occluded(v, true) != DVZ_OK))
            return NULL;
        return v;
    }
    case PA_FRAG_POINT_WBOIT:
    case PA_FRAG_POINT_EDL:
    {
        v = dvz_point(scene, 0);
        const float size[3] = {8, 8, 8};
        if (dvz_visual_set_data(v, "position", tri, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "size", size, 3) != DVZ_OK ||
            dvz_visual_set_data(v, "color", green, 3) != DVZ_OK)
            return NULL;
        if (kind == PA_FRAG_POINT_WBOIT && dvz_visual_set_alpha_mode(v, DVZ_ALPHA_WBOIT) != DVZ_OK)
            return NULL;
        return v;
    }
    default:
        return NULL;
    }
}


/* Emit one frame with the color attachments WBOIT and depth peeling need. */
static int _pa_emit_oit(DvzFigure* figure, DvzSceneShaderFormat format)
{
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    caps.max_color_attachments = 4;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.user_scale = PA_USER_SCALE;
    cfg.shader_format = format;
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, &cfg);
    for (uint32_t i = 0; artifact == NULL && i < report.count; i++)
        log_error("emission diagnostic: %s", report.messages[i]);
    AT(artifact != NULL);
    dvz_scene_frame_artifact_destroy(artifact);
    return 0;
}



/*
 * Scene occlusion with a 2D primitive occluder (DATA quad over theta in [0.3, 1.2] and r in
 * [r0, 2], twice the spine radius) and a huge scene-occluded DATA point behind it. A nearly
 * transparent occluder (blended) shows only through the occlusion it causes.
 */
static int _pa_occlusion_scene(
    DvzScene* scene, DvzPanel* panel, bool polar, float r0, uint8_t occluder_alpha)
{
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    if (polar)
    {
        DvzCoordTransformDesc desc = _pa_polar(0.0, 1.0, NAN);
        AT(dvz_panel_set_coord_transform(panel, &desc) == DVZ_OK);
    }
    DvzVisual* occluder = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    const float t0 = 0.3f, t1 = 1.2f, r1 = 2.0f, zf = 0.4f;
    vec3 quad[6] = {{t0, r0, zf}, {t1, r0, zf}, {t0, r1, zf},
                    {t1, r0, zf}, {t1, r1, zf}, {t0, r1, zf}};
    DvzColor red[6];
    for (uint32_t i = 0; i < 6; i++)
        red[i] = dvz_color_rgba(255, 0, 0, occluder_alpha);
    AT(dvz_visual_set_data(occluder, "position", quad, 6) == DVZ_OK);
    AT(dvz_visual_set_data(occluder, "color", red, 6) == DVZ_OK);
    if (occluder_alpha < 255)
        AT(dvz_visual_set_alpha_mode(occluder, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_scene_occluder(occluder, true) == DVZ_OK);
    DvzVisual* point = dvz_point(scene, 0);
    vec3 pos[1] = {{(float)PA_PI, 0.5f, 0.05f}};
    const float size[1] = {4000.0f};
    const DvzColor green = dvz_color_rgba(0, 255, 0, 255);
    AT(dvz_visual_set_data(point, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(point, "size", size, 1) == DVZ_OK);
    AT(dvz_visual_set_data(point, "color", &green, 1) == DVZ_OK);
    AT(dvz_visual_set_scene_occluded(point, true) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, occluder, NULL) == DVZ_OK);
    AT(dvz_panel_set_scene_occlusion(
           panel, &(DvzSceneOcclusionDesc){
                      DVZ_STRUCT_INIT_FIELDS(DvzSceneOcclusionDesc), .enabled = true,
                      .depth_bias = 0.0f, .soft_edge = 0.001f, .hidden_alpha = 0.0f}) == DVZ_OK);
    return 0;
}


/*
 * P3 and the existing scene-occlusion pass: the depth prepass of a polar 2D primitive occluder
 * uses the shared polar clip (its color draw already does), so depth and color agree. Before the
 * fix the polar DATA occluder reached emission without a polar fragment and the frame failed.
 * WGSL has no scene-occlusion depth source on any panel: the polar panel fails exactly like a
 * Cartesian one (a preexisting global gap, not a polar refusal).
 */
static int test_polar_scene_occlusion_emits(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t polar = 0; polar < 2; polar++)
    {
        for (uint32_t fmt = 0; fmt < 2; fmt++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 200, 200, 0);
            DvzPanel* panel = dvz_panel_full(figure);
            AT(_pa_occlusion_scene(scene, panel, polar != 0, 0.4f, 255) == 0);
            DvzCapabilitySnapshot caps = dvz_capability_snapshot();
            caps.supports_color_blending = true;
            caps.supports_render_target_sampling = true;
            DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
            cfg.shader_format =
                fmt == 0 ? DVZ_SCENE_SHADER_FORMAT_GLSL : DVZ_SCENE_SHADER_FORMAT_WGSL;
            cfg.target_width = 200;
            cfg.target_height = 200;
            DvzDiagnosticReport report = {0};
            dvz_diagnostic_report_init(&report);
            DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            if (fmt == 1)
            {
                // The same missing WGSL vertex source with and without the projection.
                AT(stream == NULL);
                bool missing = false;
                for (uint32_t i = 0; i < report.count; i++)
                    missing = missing || (strstr(report.messages[i], "_vs_scene_occ_primw") &&
                                          strstr(report.messages[i], "missing WGSL source"));
                log_info(
                    "scene occlusion WGSL on a %s panel: %u diagnostics, missing source %d",
                    polar ? "polar" : "Cartesian", report.count, missing);
                AT(missing);
                dvz_scene_destroy(scene);
                continue;
            }
            for (uint32_t i = 0; stream == NULL && i < report.count; i++)
                log_error("emission diagnostic: %s", report.messages[i]);
            AT(stream != NULL);
            AT(dvz_drp2_validate_stream(stream).ok);
            uint32_t depth_shaders = 0, polar_depth_shaders = 0, polar_depth_pipes = 0;
            for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
            {
                const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
                if (command->type == DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE &&
                    command->u.create_shader_module.code != NULL &&
                    strstr(command->u.create_shader_module.code, "outDepth") != NULL)
                {
                    const char* code = command->u.create_shader_module.code;
                    depth_shaders++;
                    // The polar variant defines the clip and calls it in main().
                    polar_depth_shaders += strstr(code, "#define DVZ_POLAR_CLIP 1") != NULL &&
                                           strstr(code, "DVZ_POLAR_CLIP_FRAGMENT();") != NULL;
                }
                if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
                {
                    const char* label =
                        dvz_drp2_stream_label(stream, command->u.create_render_pipeline.id);
                    polar_depth_pipes += label != NULL &&
                                         strstr(label, "_pipe_scene_occ_prim") != NULL &&
                                         strstr(label, "_polar") != NULL;
                }
            }
            log_info(
                "scene occlusion GLSL on a %s panel: %u depth shaders, %u polar, %u polar depth "
                "pipelines",
                polar ? "polar" : "Cartesian", depth_shaders, polar_depth_shaders,
                polar_depth_pipes);
            AT(depth_shaders >= 1);
            AT(polar_depth_shaders == (polar ? depth_shaders : 0));
            AT(polar_depth_pipes == (polar ? 1u : 0u));
            _test_scene_stream_destroy(stream);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



static int test_polar_unsupported_fragments(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    // Splats, textured meshes and depth peeling have no polar clip fragment: they are refused
    // per attachment before planning. The other cases draw with polar clip variants.
    const bool refused[PA_FRAG_COUNT] = {
        [PA_FRAG_SPLAT] = true,
        [PA_FRAG_SPLAT_WBOIT] = true,
        [PA_FRAG_TEXTURED_MESH] = true,
        [PA_FRAG_PRIMITIVE_PEEL] = true,
    };
    for (uint32_t kind = 0; kind < PA_FRAG_COUNT; kind++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
        DvzPanel* cart = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
        AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
        DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
        AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
        AT(dvz_panel_polar_axes(panel) != NULL);
        DvzVisual* v = _pa_frag_visual(scene, (PaFragCase)kind);
        AT(v != NULL);
        AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        DvzVisualAttachDesc attach = dvz_visual_attach_desc();
        attach.interpolation = DVZ_COORD_INTERPOLATION_CHORD;
        AT(dvz_panel_add_visual(panel, v, &attach) == DVZ_OK);
        if (kind == PA_FRAG_POINT_EDL)
        {
            DvzEdlDesc edl = dvz_edl_desc();
            AT(dvz_panel_set_edl(panel, &edl) == DVZ_OK);
        }
        if (kind == PA_FRAG_PRIMITIVE_AO)
        {
            DvzAoDesc ao = dvz_ao_desc();
            AT(dvz_panel_set_ao(panel, &ao) == DVZ_OK);
        }
        DvzVisual* points = dvz_point(scene, 0);
        const vec3 ppos[1] = {{0.5f, 0.5f, 0}};
        const float size[1] = {8.0f};
        const DvzColor pcolor[1] = {{255, 0, 0, 255}};
        AT(dvz_visual_set_data(points, "position", ppos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "color", pcolor, 1) == DVZ_OK);
        AT(dvz_panel_add_visual(cart, points, NULL) == DVZ_OK);
        // Native GLSL, then WGSL. On any panel, EDL with paths has no WGSL surface-depth path
        // variant and the AO surface capture has no WGSL shaders (gaps outside polar), so
        // those two cases emit GLSL only.
        for (uint32_t f = 0; f < 3; f++)
        {
            AT(_pa_emit_oit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL) == 0);
            if (kind != PA_FRAG_POINT_EDL && kind != PA_FRAG_PRIMITIVE_AO)
                AT(_pa_emit_oit(figure, DVZ_SCENE_SHADER_FORMAT_WGSL) == 0);
        }
        DvzCoordAttachState state = {.struct_size = sizeof(state)};
        AT(dvz_panel_visual_coord_state(panel, v, &state));
        DvzQueryRequest request = dvz_query_request();
        const bool routed = _dvz_scene_query_family_ops_for_attach(panel, v, NULL, &request);
        log_info(
            "PA1 fragment case %u: status %u, supported %d, query routed %d", kind, state.status,
            dvz_panel_visual_coord_supported(panel, v), routed);
        if (refused[kind])
        {
            AT(state.status == DVZ_COORD_ATTACH_UNSUPPORTED);
            AT(!dvz_panel_visual_coord_supported(panel, v));
            AT(!routed);
        }
        else
        {
            AT(state.status == DVZ_COORD_ATTACH_DRAWN);
            AT(dvz_panel_visual_coord_supported(panel, v));
        }
        if (kind == PA_FRAG_PRIMITIVE_PEEL)
        {
            // Back to blending: the same attachment draws again with a polar clip variant.
            AT(dvz_visual_set_alpha_mode(v, DVZ_ALPHA_BLENDED) == DVZ_OK);
            AT(_pa_emit_oit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL) == 0);
            AT(dvz_panel_visual_coord_state(panel, v, &state));
            AT(state.status == DVZ_COORD_ATTACH_DRAWN);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



static uint32_t _pa_count(const char* text, const char* needle)
{
    uint32_t n = 0;
    for (const char* p = strstr(text, needle); p != NULL; p = strstr(p + 1, needle))
        n++;
    return n;
}


/* Every polar clip fragment with a WGSL source builds polar and default runtime variants: the
 * polar one tests the region and declares the viewport once, the default one has no polar code.
 * DVZ_POLAR_WGSL_DUMP=<dir> writes them for tools/check_polar_shaders.py --runtime-dir. */
static int test_polar_wgsl_variants(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const char* dump = getenv("DVZ_POLAR_WGSL_DUMP");
    const char* done[64] = {0};
    uint32_t done_count = 0;
    uint32_t without_wgsl = 0;
    for (uint32_t s = 0; s < (uint32_t)DVZ_SCENE_BUILTIN_SHADER_COUNT; s++)
    {
        DvzSceneBuiltinShader shader = (DvzSceneBuiltinShader)s;
        if (!_scene_builtin_shader_polar_clip(shader))
            continue;
        const char* key = _builtin_shader_resource_key(shader, true);
        bool seen = false;
        for (uint32_t i = 0; i < done_count; i++)
            seen = seen || strcmp(done[i], key) == 0;
        if (seen)
            continue;
        AT(done_count < DVZ_ARRAY_COUNT(done));
        done[done_count++] = key;
        const char* wgsl = _builtin_shader_wgsl(shader, true);
        if (wgsl == NULL)
        {
            // Only the scene-occlusion depth pass lacks a WGSL source.
            AT(strcmp(key, "scene_occlusion_depth_frag") == 0);
            without_wgsl++;
            continue;
        }
        for (uint32_t v = 0; v < 4; v++)
        {
            const bool polar = (v & 1) != 0;
            const bool legacy = (v & 2) != 0;
            char* text = _shader_wgsl_variant(wgsl, legacy, legacy, polar);
            AT(text != NULL);
            AT(_pa_count(text, "struct Viewport {") <= 1);
            if (polar)
            {
                AT(strstr(text, "!dvz_polar_inside(") != NULL); // the call, not the definition
                AT(strstr(text, "polar_affine") != NULL);
            }
            else
            {
                AT(strstr(text, "dvz_polar") == NULL);
                AT(strstr(text, "polar_affine") == NULL);
            }
            if (dump != NULL)
            {
                char path[1024];
                dvz_snprintf(
                    path, sizeof(path), "%s/%s.%s%s.wgsl", dump, key,
                    polar ? "polar" : "default", legacy ? "_legacy_alpha1" : "");
                FILE* fp = fopen(path, "wb");
                AT(fp != NULL);
                fwrite(text, 1, strlen(text), fp);
                fclose(fp);
            }
            dvz_free(text);
        }
    }
    log_info(
        "polar WGSL variants: %u polar fragments, %u without WGSL", done_count, without_wgsl);
    AT(done_count >= 30);
    AT(without_wgsl == 1);
    return 0;
}



/*************************************************************************************************/
/*  XA5: unclipped DATA text on projected radius domains */
/*************************************************************************************************/

static int _pa_text_route(double r0, double r1, bool log_r)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, r0, r1) == 0);
    if (log_r)
    {
        DvzAxisScaleDesc log = dvz_axis_scale_desc();
        log.kind = DVZ_AXIS_SCALE_LOG;
        AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log) == DVZ_OK);
    }
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    // Text anchored on the outer ring, so its glyphs extend outside the plot rectangle.
    DvzText* text = dvz_text(panel, 0);
    AT(text != NULL);
    DvzTextPlacement placement = dvz_text_placement();
    placement.mode = DVZ_TEXT_PLACEMENT_DATA;
    placement.flags = DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP;
    placement.position[0] = 0.0;
    placement.position[1] = r1;
    AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
    AT(dvz_text_set_string(text, "outside label") == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    AT(text->visual != NULL);
    const DvzPanelAttach* attach = NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == text->visual)
            attach = &panel->visuals[i];
    AT(attach != NULL);
    log_info(
        "unclipped DATA text r [%g, %g]%s: probe %d, coord space %d", r0, r1, log_r ? " log" : "",
        text->visual_data_probe_set, (int)attach->coord_space);
    AT(text->visual_data_probe_set);
    AT(attach->coord_space == DVZ_VISUAL_COORD_PANEL_PIXEL);
    // The anchor is the projected outer-ring point (theta 0: right of the pole).
    double px[2] = {0};
    AT(dvz_panel_data_to_position(
        panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){0.0, r1}, px));
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AT(fabs(px[0] - (plot.x + plot.width)) < 1.0);
    dvz_scene_destroy(scene);
    return 0;
}


/* PA10: the unclipped DATA text probe keeps two distinct pixels on wrapped angle domains, and a
 * rotation or zoom changes it, so the cached glyph placement refreshes. */
static int _pa_probe_case(double t0, double t1)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, t0, t1, 0.0, 10.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    DvzText* text = dvz_text(panel, 0);
    AT(text != NULL);
    DvzTextPlacement placement = dvz_text_placement();
    placement.mode = DVZ_TEXT_PLACEMENT_DATA;
    placement.flags = DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP;
    placement.position[0] = t0;
    placement.position[1] = 10.0;
    AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
    AT(dvz_text_set_string(text, "edge") == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    AT(text->visual_data_probe_set);
    double p0[DVZ_TEXT_DATA_PROBE_COUNT];
    memcpy(p0, text->visual_data_probe, sizeof(p0));
    const double gap = hypot(p0[2] - p0[0], p0[3] - p0[1]);
    // A rotation of the angle offset and a zoom each change the probe pixels.
    DvzCoordTransformDesc rot = _pa_polar(0.4, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(panel, &rot) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    double p1[DVZ_TEXT_DATA_PROBE_COUNT];
    memcpy(p1, text->visual_data_probe, sizeof(p1));
    AT(dvz_panzoom_zoom(pz, (vec2){1.5f, 1.5f}) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    double p2[DVZ_TEXT_DATA_PROBE_COUNT];
    memcpy(p2, text->visual_data_probe, sizeof(p2));
    const double moved_rot = hypot(p1[2] - p0[2], p1[3] - p0[3]);
    const double moved_zoom = hypot(p2[0] - p1[0], p2[1] - p1[1]);
    log_info(
        "polar text probe [%g, %g]: probes %.1f px apart; rotation moves %.1f px, zoom %.1f px",
        t0, t1, gap, moved_rot, moved_zoom);
    AT(gap > 50.0);
    AT(moved_rot > 1.0 && moved_zoom > 1.0);
    dvz_scene_destroy(scene);
    return 0;
}


static int test_polar_text_probe_wrapped(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT(_pa_probe_case(0.0, 4 * PA_PI) == 0);
    AT(_pa_probe_case(-3 * PA_PI, PA_PI / 2) == 0);
    AT(_pa_probe_case(0.0, 8 * PA_PI) == 0);
    AT(_pa_probe_case(0.0, 2 * PA_PI) == 0);
    AT(_pa_probe_case(0.5, 2.0) == 0);
    return 0;
}


static int test_polar_text_unclipped_route(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT(_pa_text_route(2.0, 10.0, false) == 0);
    AT(_pa_text_route(100.0, 1000.0, true) == 0);
    AT(_pa_text_route(0.0, 10.0, false) == 0);
    return 0;
}



/*************************************************************************************************/
/*  XA4: DATA-interpolated triangle fills (polar bars)                                           */
/*************************************************************************************************/

#define PA_BARS 8u


/* Polar bars as a triangle list: bar b spans [theta_b, theta_b + width] x [r0, height_b]. */
static uint32_t _pa_bars(vec3* pos, DvzColor* color, double r0)
{
    uint32_t n = 0;
    for (uint32_t b = 0; b < PA_BARS; b++)
    {
        const double t0 = b * 2 * PA_PI / PA_BARS + 0.05, t1 = t0 + 0.6;
        const double h = 0.35 + 0.08 * b;
        const double q[6][2] = {{t0, r0}, {t1, r0}, {t1, h}, {t0, r0}, {t1, h}, {t0, h}};
        for (uint32_t k = 0; k < 6; k++, n++)
        {
            pos[n][0] = (float)q[k][0];
            pos[n][1] = (float)q[k][1];
            pos[n][2] = 0;
            color[n] = dvz_color_rgba((uint8_t)(30 * b), 120, 200, 255);
        }
    }
    return n;
}


typedef struct
{
    float a[3], b[3];
} PaEdge;


static int _pa_float3_cmp(const float* a, const float* b)
{
    for (uint32_t i = 0; i < 3; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}


static int _pa_edge_cmp(const void* pa, const void* pb)
{
    const PaEdge* a = (const PaEdge*)pa;
    const PaEdge* b = (const PaEdge*)pb;
    const int c = _pa_float3_cmp(a->a, b->a);
    return c != 0 ? c : _pa_float3_cmp(a->b, b->b);
}


/* Whether a projected point lies on the outline of one bar (scaled domain, within eps). */
static bool _pa_on_bar_outline(const DvzCoordProjection* proj, const float* p, double r0)
{
    double s[2] = {0};
    const double uv[2] = {p[0], p[1]};
    _coord_projection_inverse(proj, 0.0, 1e-9, uv, s);
    const double eps = 1e-5;
    if (hypot(uv[0], uv[1]) < eps)
        return true; // the pole
    for (uint32_t b = 0; b < PA_BARS; b++)
    {
        const double t0 = b * 2 * PA_PI / PA_BARS + 0.05, t1 = t0 + 0.6;
        const double h = 0.35 + 0.08 * b;
        double t = s[0];
        while (t < t0 - 1e-4)
            t += 2 * PA_PI;
        while (t > t1 + 1e-4)
            t -= 2 * PA_PI;
        const bool in_t = t >= t0 - 1e-4 && t <= t1 + 1e-4;
        const bool in_r = s[1] >= r0 - eps && s[1] <= h + eps;
        if (in_t && in_r &&
            (fabs(t - t0) < 1e-4 || fabs(t - t1) < 1e-4 || fabs(s[1] - r0) < eps ||
             fabs(s[1] - h) < eps))
            return true;
    }
    return false;
}


static int _pa_fill_case(TstContext* suite, double origin)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(_pa_view(panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.3, -1.0, origin);
    AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);

    vec3 pos[6 * PA_BARS];
    DvzColor color[6 * PA_BARS];
    const uint32_t n = _pa_bars(pos, color, 0.0);
    DvzVisual* bars = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    AT(dvz_visual_set_data(bars, "position", pos, n) == DVZ_OK);
    AT(dvz_visual_set_data(bars, "color", color, n) == DVZ_OK);
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    AT(dvz_panel_add_visual(panel, bars, &desc) == DVZ_OK);
    AT(_pa_emit(figure) == 0);

    DvzCoordAttachState st = {.struct_size = sizeof(st)};
    AT(dvz_panel_visual_coord_state(panel, bars, &st));
    AT(st.status == DVZ_COORD_ATTACH_DRAWN);
    AT((st.flags & DVZ_COORD_ATTACH_TESSELLATED) != 0);
    AT((st.flags & DVZ_COORD_ATTACH_ITEMS_HIDDEN) == 0);
    AT(st.source_rows == n && st.derived_vertices > n);
    AT(dvz_panel_visual_coord_supported(panel, bars));

    // The render variant and an independent call of the tessellator agree.
    const DvzPanelAttach* attach = NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == bars)
            attach = &panel->visuals[i];
    AT(attach != NULL);
    DvzCoordChain chain = {0};
    _attach_coord_chain(panel, attach, &chain);
    AT(chain.tessellate);
    DvzCoordTessFill fill = {0};
    AT(_coord_tessellate_triangles(bars, &chain, (const float*)pos, n, NULL, n / 3, &fill));
    AT(fill.vertex_count == st.derived_vertices && !fill.budget_exceeded && fill.hidden == 0);

    // Watertight: every edge of a non-degenerate derived triangle is shared by two triangles,
    // except the edges on the outline of a bar.
    const uint64_t tri = fill.index_count / 3;
    PaEdge* edges = (PaEdge*)dvz_calloc(3 * tri, sizeof(PaEdge));
    AT(edges != NULL);
    uint64_t ne = 0;
    double area = 0.0;
    for (uint64_t t = 0; t < tri; t++)
    {
        const float* v[3];
        for (uint32_t k = 0; k < 3; k++)
            v[k] = &fill.position[3 * (uint64_t)fill.index[3 * t + k]];
        if (_pa_float3_cmp(v[0], v[1]) == 0 || _pa_float3_cmp(v[1], v[2]) == 0 ||
            _pa_float3_cmp(v[0], v[2]) == 0)
            continue;
        area += 0.5 * fabs(
                          ((double)v[1][0] - v[0][0]) * ((double)v[2][1] - v[0][1]) -
                          ((double)v[2][0] - v[0][0]) * ((double)v[1][1] - v[0][1]));
        for (uint32_t k = 0; k < 3; k++)
        {
            const float* a = v[k];
            const float* b = v[(k + 1) % 3];
            const bool swap = _pa_float3_cmp(a, b) > 0;
            memcpy(edges[ne].a, swap ? b : a, sizeof(float) * 3);
            memcpy(edges[ne].b, swap ? a : b, sizeof(float) * 3);
            ne++;
        }
    }
    qsort(edges, ne, sizeof(PaEdge), _pa_edge_cmp);
    uint64_t outline = 0, shared = 0, bad = 0;
    for (uint64_t i = 0; i < ne;)
    {
        uint64_t j = i + 1;
        while (j < ne && _pa_edge_cmp(&edges[i], &edges[j]) == 0)
            j++;
        const uint64_t mult = j - i;
        if (mult == 2)
            shared++;
        else if (
            mult == 1 && _pa_on_bar_outline(&chain.projection, edges[i].a, 0.0) &&
            _pa_on_bar_outline(&chain.projection, edges[i].b, 0.0))
            outline++;
        else
            bad++;
        i = j;
    }
    dvz_free(edges);

    // Area of the derived triangles against the exact annular sectors.
    const double rho0 = chain.projection.rho0;
    double exact = 0.0, perimeter = 0.0;
    for (uint32_t b = 0; b < PA_BARS; b++)
    {
        const double h = 0.35 + 0.08 * b;
        const double ra = 0.0 - rho0, rb = h - rho0;
        exact += 0.5 * 0.6 * (rb * rb - ra * ra);
        perimeter += 0.6 * (ra + rb) + 2 * (rb - ra);
    }
    const double tol = DVZ_COORD_TESS_TOLERANCE_PX / chain.px_per_unit;
    log_info(
        "polar fill (r_origin %g): %u source rows -> %" PRIu64 " vertices, %" PRIu64
        " triangles; edges: %" PRIu64 " shared, %" PRIu64 " on the outline, %" PRIu64
        " unmatched; area %.6f vs %.6f (bound %.2e)",
        origin, n, fill.vertex_count, tri, shared, outline, bad, area, exact, perimeter * tol);
    AT(bad == 0 && outline > 0 && shared > 0);
    AT(area <= exact + 1e-6 && exact - area <= perimeter * tol);
    _coord_tess_fill_free(&fill);

    // A query on the GPU-free path is not available here; the budget and refusals are.
    const uint64_t previous = _coord_tessellation_set_budget(64);
    AT(_pa_emit(figure) == 0);
    AT(dvz_panel_visual_coord_state(panel, bars, &st));
    AT(st.status == DVZ_COORD_ATTACH_BUDGET_EXCEEDED && st.derived_vertices == 0);
    AT(!dvz_panel_visual_coord_supported(panel, bars));
    _coord_tessellation_set_budget(previous);
    AT(_pa_emit(figure) == 0);
    AT(dvz_panel_visual_coord_state(panel, bars, &st));
    AT(st.status == DVZ_COORD_ATTACH_DRAWN);

    // A bar reaching below the radius origin is hidden, the others stay drawn.
    if (isnan(origin))
    {
        pos[0][1] = pos[3][1] = -0.2f;
        pos[1][1] = -0.2f;
        AT(dvz_visual_set_data(bars, "position", pos, n) == DVZ_OK);
        AT(_pa_emit(figure) == 0);
        AT(dvz_panel_visual_coord_state(panel, bars, &st));
        log_info("bar below the radius origin: status %u, %u hidden", st.status, st.hidden_items);
        AT(st.status == DVZ_COORD_ATTACH_DRAWN);
        AT((st.flags & DVZ_COORD_ATTACH_ITEMS_HIDDEN) != 0 && st.hidden_items == 2);
    }

    // A strip and an indexed list of the same wedge fill like the triangle list.
    {
        const vec3 strip_pos[4] = {
            {0.1f, 0.2f, 0}, {0.1f, 0.6f, 0}, {1.9f, 0.2f, 0}, {1.9f, 0.6f, 0}};
        DvzColor strip_col[4];
        for (uint32_t i = 0; i < 4; i++)
            strip_col[i] = dvz_color_rgba(255, 0, 0, 255);
        DvzVisual* strip = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0);
        AT(dvz_visual_set_data(strip, "position", strip_pos, 4) == DVZ_OK);
        AT(dvz_visual_set_data(strip, "color", strip_col, 4) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, strip, &desc) == DVZ_OK);
        DvzVisual* indexed = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        AT(dvz_visual_set_data(indexed, "position", strip_pos, 4) == DVZ_OK);
        AT(dvz_visual_set_data(indexed, "color", strip_col, 4) == DVZ_OK);
        const DvzIndex idx[6] = {0, 2, 3, 0, 3, 1};
        AT(dvz_visual_set_index_data(indexed, idx, 6) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, indexed, &desc) == DVZ_OK);
        AT(_pa_emit(figure) == 0);
        DvzCoordAttachState a = {.struct_size = sizeof(a)}, b = {.struct_size = sizeof(b)};
        AT(dvz_panel_visual_coord_state(panel, strip, &a));
        AT(dvz_panel_visual_coord_state(panel, indexed, &b));
        log_info(
            "strip fill: status %u, %" PRIu64 " vertices; indexed fill: status %u, %" PRIu64
            " vertices",
            a.status, a.derived_vertices, b.status, b.derived_vertices);
        AT(a.status == DVZ_COORD_ATTACH_DRAWN && b.status == DVZ_COORD_ATTACH_DRAWN);
        // Same wedge, same edges: the same derived size.
        AT(a.derived_vertices > 4 && a.derived_vertices == b.derived_vertices);
    }

    // Lines and item state have no fill: refused, not drawn; CHORD still draws them.
    DvzVisual* lines = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST, 0);
    AT(dvz_visual_set_data(lines, "position", pos, 6) == DVZ_OK);
    AT(dvz_visual_set_data(lines, "color", color, 6) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, lines, &desc) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    AT(dvz_panel_visual_coord_state(panel, lines, &st));
    AT(st.status == DVZ_COORD_ATTACH_UNSUPPORTED);
    AT(!dvz_panel_visual_coord_supported(panel, lines));
    DvzVisual* chord = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST, 0);
    AT(dvz_visual_set_data(chord, "position", pos, 6) == DVZ_OK);
    AT(dvz_visual_set_data(chord, "color", color, 6) == DVZ_OK);
    DvzVisualAttachDesc chord_desc = dvz_visual_attach_desc();
    AT(dvz_panel_add_visual(panel, chord, &chord_desc) == DVZ_OK);
    AT(_pa_emit(figure) == 0);
    AT(dvz_panel_visual_coord_supported(panel, chord));
    (void)suite;
    dvz_scene_destroy(scene);
    return 0;
}


static int test_polar_fill_wedges(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_pa_fill_case(suite, NAN) == 0);
    AT(_pa_fill_case(suite, -0.4) == 0); // a hole of 0.4 at the pole
    return 0;
}



/*************************************************************************************************/
/*  P1: forward and read-out samples for the Matplotlib parity check                             */
/*************************************************************************************************/

/*
 * Each configuration maps 10k seeded (theta, r) samples to plot-normalized coordinates (0..1,
 * y up) and reads them back. The read-out must round-trip here; with DVZ_POLAR_PARITY_OUT set,
 * the samples are written for tools/polar_parity.py, which compares them with Matplotlib.
 */
typedef struct
{
    const char* name;
    double t0, t1, r0, r1, offset, dir, origin;
    bool log_r;
} PaParity;


static int test_polar_parity_samples(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    static const PaParity cfg[] = {
        {"full", 0.0, 2 * PA_PI, 0.0, 1.0, 0.0, 1.0, NAN, false},
        {"offset_cw_hole", 0.0, 2 * PA_PI, 0.2, 2.0, PA_PI / 2, -1.0, -0.5, false},
        {"sector", 0.3, 2.2, 0.5, 2.0, 0.0, 1.0, 0.0, false},
        {"sector_cw", -0.4, 1.1, 1.0, 3.0, 0.7, -1.0, 0.5, false},
        {"log", 0.0, 2 * PA_PI, 1.0, 1000.0, 0.0, 1.0, NAN, true},
    };
    const char* dir = getenv("DVZ_POLAR_PARITY_OUT");
    for (uint32_t c = 0; c < DVZ_ARRAY_COUNT(cfg); c++)
    {
        const PaParity* k = &cfg[c];
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 400, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        AT(_pa_view(panel, k->t0, k->t1, k->r0, k->r1) == 0);
        if (k->log_r)
        {
            DvzAxisScaleDesc log = dvz_axis_scale_desc();
            log.kind = DVZ_AXIS_SCALE_LOG;
            AT(dvz_panel_set_scale(panel, DVZ_DIM_Y, &log) == DVZ_OK);
        }
        DvzCoordTransformDesc polar = _pa_polar(k->offset, k->dir, k->origin);
        AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
        AT(_pa_emit(figure) == 0);
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(panel, &plot));
        float qx = 0, qy = 0, qw = 0, qh = 0;
        _scene_panel_pixel_rect(panel, &qx, &qy, &qw, &qh);
        FILE* fp = NULL;
        if (dir != NULL && dir[0] != '\0')
        {
            char path[1024];
            dvz_snprintf(path, sizeof(path), "%s/parity_%s.csv", dir, k->name);
            fp = fopen(path, "w");
            AT(fp != NULL);
            fprintf(
                fp,
                "# t0=%.17g t1=%.17g r0=%.17g r1=%.17g offset=%.17g dir=%.17g origin=%.17g "
                "log=%d plot_w=%.17g plot_h=%.17g\n",
                k->t0, k->t1, k->r0, k->r1, k->offset, k->dir, k->origin, k->log_r ? 1 : 0,
                (double)plot.width, (double)plot.height);
            fprintf(fp, "theta,r,nx,ny,theta_back,r_back\n");
        }
        uint64_t seed = 12345 + c;
        double worst_t = 0, worst_r = 0;
        for (uint32_t i = 0; i < 10000; i++)
        {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            const double u = (double)(seed >> 11) / 9007199254740992.0;
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            const double v = (double)(seed >> 11) / 9007199254740992.0;
            const double theta = k->t0 + u * (k->t1 - k->t0);
            const double r =
                k->log_r ? k->r0 * pow(k->r1 / k->r0, v) : k->r0 + v * (k->r1 - k->r0);
            double px[2] = {0}, back[2] = {0};
            AT(dvz_panel_data_to_position(
                panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){theta, r}, px));
            AT(dvz_panel_position_to_data(panel, DVZ_PANEL_COORD_FIGURE_PX, px, back));
            const double nx = (px[0] - qx - plot.x) / plot.width;
            const double ny = 1.0 - (px[1] - qy - plot.y) / plot.height;
            // Read-out: the angle comes back in the domain's turn (unwrapped), r exactly.
            worst_t = fmax(worst_t, fabs(remainder(back[0] - theta, 2 * PA_PI)));
            worst_r = fmax(worst_r, fabs(back[1] - r) / fmax(1.0, fabs(r)));
            if (fp != NULL)
                fprintf(
                    fp, "%.17g,%.17g,%.17g,%.17g,%.17g,%.17g\n", theta, r, nx, ny, back[0],
                    back[1]);
        }
        if (fp != NULL)
            fclose(fp);
        log_info(
            "polar parity %s: plot %.1fx%.1f, read-out worst |dtheta| %.2e rad, |dr|/r %.2e",
            k->name, plot.width, plot.height, worst_t, worst_r);
        // Figure pixels are float32 rows: the read-out is within float32 of the source.
        AT(worst_t < 1e-4 && worst_r < 1e-4);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/*************************************************************************************************/
/*  P4: navigation gestures through the input router                                             */
/*************************************************************************************************/

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzPolarAxes* axes;
    DvzPanzoom* pz;
    DvzInputRouter* router;
    DvzVisual* path;
} PaNav;


static int
_pa_nav_ex(PaNav* n, double t0, double t1, double r0, double r1, bool log_r, bool settle)
{
    memset(n, 0, sizeof(*n));
    n->scene = dvz_scene();
    n->figure = dvz_figure(n->scene, 400, 400, 0);
    n->panel = dvz_panel_full(n->figure);
    AT(_pa_view(n->panel, t0, t1, r0, r1) == 0);
    if (log_r)
    {
        DvzAxisScaleDesc log = dvz_axis_scale_desc();
        log.kind = DVZ_AXIS_SCALE_LOG;
        AT(dvz_panel_set_scale(n->panel, DVZ_DIM_Y, &log) == DVZ_OK);
    }
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(n->panel, &polar) == DVZ_OK);
    n->axes = dvz_panel_polar_axes(n->panel);
    AT(n->axes != NULL);
    DvzController* controller = dvz_panzoom(n->scene, NULL);
    AT(dvz_panel_bind_controller(n->panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    n->pz = dvz_controller_panzoom(controller);
    n->router = dvz_input_router();
    AT(n->router != NULL);
    AT(dvz_panel_connect_input(n->panel, n->router) == DVZ_OK);
    // A DATA-interpolated spiral: tessellated, so any re-projection would rebuild it.
    n->path = dvz_path(n->scene, 0);
    enum
    {
        N = 32
    };
    vec3 pos[N];
    DvzColor c[N];
    float w[N];
    for (uint32_t i = 0; i < N; i++)
    {
        const double u = (double)i / (N - 1);
        pos[i][0] = (float)(t0 + (t1 - t0) * u);
        pos[i][1] =
            (float)(log_r ? r0 * pow(r1 / r0, 0.2 + 0.7 * u) : r0 + (r1 - r0) * (0.2 + 0.7 * u));
        pos[i][2] = 0;
        c[i] = dvz_color_rgba(0, 255, 0, 255);
        w[i] = 2.0f;
    }
    AT(dvz_visual_set_data(n->path, "position", pos, N) == DVZ_OK);
    AT(dvz_visual_set_data(n->path, "color", c, N) == DVZ_OK);
    AT(dvz_visual_set_data(n->path, "line_width", w, N) == DVZ_OK);
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    AT(dvz_panel_add_visual(n->panel, n->path, &desc) == DVZ_OK);
    // A GPU test creates its view first: a CPU emission would consume the resource creations.
    if (settle)
        AT(_pa_settle(n->figure, n->axes) == 0);
    return 0;
}


static int _pa_nav(PaNav* n, double t0, double t1, double r0, double r1, bool log_r)
{
    return _pa_nav_ex(n, t0, t1, r0, r1, log_r, true);
}


static void _pa_nav_free(PaNav* n)
{
    // Unsubscribe the panel before its router goes away.
    if (n->router != NULL && n->panel != NULL)
        (void)dvz_panel_connect_input(n->panel, NULL);
    if (n->router != NULL)
        dvz_input_router_destroy(n->router);
    if (n->scene != NULL)
        dvz_scene_destroy(n->scene);
    memset(n, 0, sizeof(*n));
}


// macOS uses a lower gain for trackpad wheel events. Exercise a comparable zoom.
#if defined(__APPLE__)
#define PA_WHEEL_DELTA 14.0f
#else
#define PA_WHEEL_DELTA 2.0f
#endif

static void _pa_ptr(
    PaNav* n, DvzPointerEventType type, DvzPointerButton button, const double pos[2],
    const double press[2], double wheel)
{
    DvzInputEvent event = {.type = DVZ_INPUT_EVENT_POINTER};
    DvzPointerEvent* p = &event.content.pointer;
    p->type = type;
    p->button = button;
    p->pos[0] = (float)pos[0];
    p->pos[1] = (float)pos[1];
    p->window_size[0] = 400.0f;
    p->window_size[1] = 400.0f;
    p->content_scale = 1.0f;
    if (type == DVZ_POINTER_EVENT_WHEEL)
    {
        p->content.w.dir[0] = 0.0f;
        p->content.w.dir[1] = (float)wheel;
    }
    else if (press != NULL)
    {
        p->content.d.press_pos[0] = (float)press[0];
        p->content.d.press_pos[1] = (float)press[1];
        p->content.d.last_pos[0] = (float)pos[0];
        p->content.d.last_pos[1] = (float)pos[1];
        p->content.d.shift[0] = (float)(pos[0] - press[0]);
        p->content.d.shift[1] = (float)(pos[1] - press[1]);
        p->content.d.is_press_valid = true;
    }
    dvz_input_emit_event(n->router, &event);
}


/* Figure pixel at a screen angle (degrees, y up) and a fraction of the spine radius. */
static void _pa_screen_px(const DvzPolarFrame* f, double deg, double frac, double out[2])
{
    const double R = f->rho_view * f->px_per_unit * frac;
    out[0] = f->pole_px[0] + R * cos(deg * PA_PI / 180.0);
    out[1] = f->pole_px[1] - R * sin(deg * PA_PI / 180.0);
}


/* PA6: the bucket of an anisotropic programmatic zoom follows its larger factor. */
static int _pa_bucket_at(vec2 zoom, int32_t* out, uint64_t* builds, bool sector)
{
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
    AT(dvz_panzoom_zoom(n.pz, zoom) == DVZ_OK);
    uint32_t frames = 0;
    for (; frames < 12 && (frames == 0 || !n.axes->overlay_valid); frames++)
        AT(_pa_emit(n.figure) == 0);
    log_info(
        "polar zoom (%g, %g): overlay valid %d after %u frames", (double)zoom[0], (double)zoom[1],
        n.axes->overlay_valid, frames);
    // A programmatic zoom, anisotropic or not, lays the guides out in one frame (P2/P4).
    AT(n.axes->overlay_valid && frames == 1);
    AT(_panel_coord_bucket(n.panel, out, NULL));
    DvzCoordAttachState st = {.struct_size = sizeof(st)};
    AT(dvz_panel_visual_coord_state(n.panel, n.path, &st));
    AT(st.status == DVZ_COORD_ATTACH_DRAWN && st.bucket == *out);
    if (builds != NULL)
    {
        // Panning under the zoom keeps the bucket and re-tessellates nothing: neither the DATA
        // spiral nor the guides (rule 4b; the guide reserve ignores navigation).
        const uint64_t b0 = _coord_tessellation_build_count();
        for (uint32_t i = 0; i < 8; i++)
        {
            AT(dvz_panzoom_pan(n.pz, (vec2){0.01f * (float)i, -0.02f * (float)i}) == DVZ_OK);
            AT(_pa_emit(n.figure) == 0);
            int32_t b = INT32_MIN;
            AT(_panel_coord_bucket(n.panel, &b, NULL) && b == *out);
        }
        *builds = _coord_tessellation_build_count() - b0;
        // A new theta offset is a new transform (rebuilt), but never a new bucket.
        for (uint32_t i = 1; i <= 8; i++)
        {
            DvzCoordTransformDesc rot = _pa_polar(0.3 * (double)i, 1.0, NAN);
            AT(dvz_panel_set_coord_transform(n.panel, &rot) == DVZ_OK);
            AT(_pa_emit(n.figure) == 0);
            int32_t b = INT32_MIN;
            AT(_panel_coord_bucket(n.panel, &b, NULL) && b == *out);
        }
    }
    dvz_scene_destroy(n.scene);
    return 0;
}


static int test_polar_aniso_bucket(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t sector = 0; sector < 2; sector++)
    {
        int32_t b11 = 0, b22 = 0, b44 = 0, b41 = 0, b14 = 0;
        uint64_t builds = UINT64_MAX, builds_iso = UINT64_MAX;
        AT(_pa_bucket_at((vec2){1, 1}, &b11, NULL, sector) == 0);
        AT(_pa_bucket_at((vec2){2, 2}, &b22, &builds_iso, sector) == 0);
        AT(_pa_bucket_at((vec2){4, 4}, &b44, NULL, sector) == 0);
        AT(_pa_bucket_at((vec2){4, 1}, &b41, &builds, sector) == 0);
        AT(_pa_bucket_at((vec2){1, 4}, &b14, NULL, sector) == 0);
        log_info(
            "polar %s bucket: zoom 1 -> %d, 2 -> %d, 4 -> %d, (4,1) -> %d, (1,4) -> %d; pan "
            "rebuilds under (2,2) %" PRIu64 ", under (4,1) %" PRIu64,
            sector ? "sector" : "circle", b11, b22, b44, b41, b14, builds_iso, builds);
        AT(b22 == b11 + 1 && b44 == b11 + 2);
        AT(b41 == b44 && b14 == b44);
        AT(builds_iso == 0 && builds == 0);
    }
    return 0;
}


/* Rebuild counters of a navigation case: CPU passes per visual, tessellations, layout. */
typedef struct
{
    uint64_t tess;     /* tessellation passes, all visuals */
    uint64_t data;     /* scale-stage builds of the DATA-interpolated spiral */
    uint64_t chord;    /* scale-stage builds of the CHORD markers */
    uint64_t guide[3]; /* scale-stage builds of the rays, rings and spine */
    uint64_t geometry; /* guide DATA geometry rebuilds */
    int32_t bucket;
    DvzRect plot;
    uint64_t derived_rows;
} PaCounters;


static void _pa_counters(const PaNav* n, const DvzVisual* chord, PaCounters* out)
{
    memset(out, 0, sizeof(*out));
    out->tess = _coord_tessellation_build_count();
    out->data = _scene_scale_stage_build_count(n->path);
    out->chord = _scene_scale_stage_build_count(chord);
    out->guide[0] = _scene_scale_stage_build_count(n->axes->rays);
    out->guide[1] = _scene_scale_stage_build_count(n->axes->rings);
    out->guide[2] = _scene_scale_stage_build_count(n->axes->spine);
    out->geometry = n->axes->geometry_rebuilds;
    out->bucket = INT32_MIN;
    (void)_panel_coord_bucket(n->panel, &out->bucket, NULL);
    (void)dvz_panel_plot_rect_px(n->panel, &out->plot);
    DvzCoordAttachState st = {.struct_size = sizeof(st)};
    if (dvz_panel_visual_coord_state(n->panel, n->path, &st))
        out->derived_rows = st.derived_rows;
}


static bool _pa_counters_same(const PaCounters* a, const PaCounters* b)
{
    return a->tess == b->tess && a->data == b->data && a->chord == b->chord &&
           a->guide[0] == b->guide[0] && a->guide[1] == b->guide[1] &&
           a->guide[2] == b->guide[2] && a->geometry == b->geometry && a->bucket == b->bucket &&
           a->derived_rows == b->derived_rows && a->plot.x == b->plot.x &&
           a->plot.y == b->plot.y && a->plot.width == b->plot.width &&
           a->plot.height == b->plot.height;
}


/* A CHORD point visual on the nav panel: projected on the CPU, never tessellated. */
static DvzVisual* _pa_chord_markers(PaNav* n, double r1)
{
    DvzVisual* v = dvz_point(n->scene, 0);
    enum
    {
        M = 16
    };
    vec3 pos[M];
    DvzColor c[M];
    float d[M];
    for (uint32_t i = 0; i < M; i++)
    {
        pos[i][0] = (float)(0.1 + 0.37 * i);
        pos[i][1] = (float)(r1 * (0.15 + 0.05 * i));
        pos[i][2] = 0;
        c[i] = dvz_color_rgba(255, 0, 255, 255);
        d[i] = 6.0f;
    }
    if (dvz_visual_set_data(v, "position", pos, M) != DVZ_OK ||
        dvz_visual_set_data(v, "color", c, M) != DVZ_OK ||
        dvz_visual_set_data(v, "size", d, M) != DVZ_OK ||
        dvz_panel_add_visual(n->panel, v, NULL) != DVZ_OK)
        return NULL;
    return v;
}


/*
 * XFORM X2 / acceptance "no rebuild during a 200-step pan": MVP navigation never re-projects or
 * re-tessellates. Projected rows are cached per attachment; a programmatic pan moves only the
 * navigation transform, so the DATA spiral, the CHORD markers and the guide paths keep their
 * builds, the plot box and the bucket over 200 rendered pans, at rest and under isotropic and
 * anisotropic zoom. The fixed data point must move on screen, so the pans are real.
 */
static int _pa_pan_case(bool sector, vec2 zoom)
{
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
    DvzVisual* chord = _pa_chord_markers(&n, 1.0);
    AT(chord != NULL);
    AT(dvz_panzoom_zoom(n.pz, zoom) == DVZ_OK);
    AT(_pa_settle(n.figure, n.axes) == 0);
    AT(n.axes->overlay_valid);
    PaCounters c0 = {0};
    _pa_counters(&n, chord, &c0);
    AT(c0.data > 0 && c0.chord > 0 && c0.guide[1] > 0);
    const double probe[2] = {sector ? 0.6 : 2.0, 0.7};
    double px0[2] = {0};
    AT(dvz_panel_data_to_position(n.panel, DVZ_PANEL_COORD_FIGURE_PX, probe, px0));
    uint32_t moved = 0;
    for (uint32_t k = 0; k < 200; k++)
    {
        const double t = 2.0 * PA_PI * (double)k / 200.0;
        const vec2 pan = {(float)(0.35 * sin(3.0 * t)), (float)(0.3 * sin(2.0 * t + 0.4))};
        AT(dvz_panzoom_pan(n.pz, (vec2){pan[0], pan[1]}) == DVZ_OK);
        AT(_pa_emit(n.figure) == 0);
        PaCounters c = {0};
        _pa_counters(&n, chord, &c);
        if (!_pa_counters_same(&c0, &c))
        {
            log_error(
                "pan %u under (%g, %g) %s: tess %" PRIu64 "->%" PRIu64 ", data %" PRIu64
                "->%" PRIu64 ", chord %" PRIu64 "->%" PRIu64 ", rings %" PRIu64 "->%" PRIu64
                ", geometry %" PRIu64 "->%" PRIu64 ", plot %g %g %g %g -> %g %g %g %g",
                k, (double)zoom[0], (double)zoom[1], sector ? "sector" : "circle", c0.tess,
                c.tess, c0.data, c.data, c0.chord, c.chord, c0.guide[1], c.guide[1],
                c0.geometry, c.geometry, c0.plot.x, c0.plot.y, c0.plot.width, c0.plot.height,
                c.plot.x, c.plot.y, c.plot.width, c.plot.height);
            AT(false);
        }
        AT(n.axes->overlay_valid);
        double px[2] = {0};
        AT(dvz_panel_data_to_position(n.panel, DVZ_PANEL_COORD_FIGURE_PX, probe, px));
        moved += hypot(px[0] - px0[0], px[1] - px0[1]) > 1.0;
    }
    log_info(
        "polar %s pan under (%g, %g): 200 pans, probe moved in %u, 0 rebuilds (data %" PRIu64
        ", chord %" PRIu64 ", rings %" PRIu64 ", tess %" PRIu64 ")",
        sector ? "sector" : "circle", (double)zoom[0], (double)zoom[1], moved, c0.data, c0.chord,
        c0.guide[1], c0.tess);
    AT(moved >= 190);
    _pa_nav_free(&n);
    return 0;
}


/*
 * Zoom: inside a bucket the DATA spiral and the CHORD markers keep their builds (the guides
 * follow the new radius range and tick values: their source data changes); each bucket crossing
 * rebuilds the DATA spiral exactly once and never the CHORD markers. Source and projection
 * changes invalidate exactly the attachments they affect.
 */
static int _pa_zoom_case(bool sector, bool aniso)
{
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
    DvzVisual* chord = _pa_chord_markers(&n, 1.0);
    AT(chord != NULL);
    AT(_pa_settle(n.figure, n.axes) == 0);
    PaCounters prev = {0};
    _pa_counters(&n, chord, &prev);
    const int32_t b_first = prev.bucket;
    uint32_t crossings = 0, in_bucket = 0;
    for (uint32_t k = 1; k <= 72; k++)
    {
        const float z = (float)pow(1.02, (double)k);
        AT(dvz_panzoom_zoom(n.pz, aniso ? (vec2){1.0f, z} : (vec2){z, z}) == DVZ_OK);
        AT(_pa_emit(n.figure) == 0);
        AT(n.axes->overlay_valid);
        PaCounters c = {0};
        _pa_counters(&n, chord, &c);
        AT(c.chord == prev.chord);
        // Equal aspect: a full circle keeps a square plot box at every zoom.
        if (!sector)
            AT(fabsf(c.plot.width - c.plot.height) < 1e-3f);
        if (c.bucket == prev.bucket)
        {
            in_bucket++;
            AT(c.data == prev.data);
        }
        else
        {
            crossings++;
            AT(c.bucket == prev.bucket + 1);
            AT(c.data == prev.data + 1);
        }
        // Every tessellation pass belongs to the spiral or a guide path.
        const uint64_t passes = (c.data - prev.data) + (c.guide[0] - prev.guide[0]) +
                                (c.guide[1] - prev.guide[1]) + (c.guide[2] - prev.guide[2]);
        AT(c.tess - prev.tess == passes);
        prev = c;
    }
    log_info(
        "polar %s %s zoom 1 -> %.3g: %u frames inside a bucket, %u crossings (bucket %d -> %d)",
        sector ? "sector" : "circle", aniso ? "anisotropic" : "isotropic", pow(1.02, 72.0),
        in_bucket, crossings, b_first, prev.bucket);
    AT(crossings == (uint32_t)(prev.bucket - b_first) && crossings >= 2 && in_bucket >= 40);

    // Source change: only the changed visual is rebuilt.
    PaCounters c0 = {0};
    _pa_counters(&n, chord, &c0);
    vec3 moved_pos[16];
    for (uint32_t i = 0; i < 16; i++)
    {
        moved_pos[i][0] = (float)(0.2 + 0.3 * i);
        moved_pos[i][1] = 0.5f;
        moved_pos[i][2] = 0.0f;
    }
    AT(dvz_visual_set_data(chord, "position", moved_pos, 16) == DVZ_OK);
    AT(_pa_emit(n.figure) == 0);
    PaCounters c1 = {0};
    _pa_counters(&n, chord, &c1);
    AT(c1.chord == c0.chord + 1 && c1.data == c0.data);

    // Theta offset and direction live in the affine fit: no attachment re-projects.
    DvzCoordTransformDesc rot = _pa_polar(0.7, -1.0, NAN);
    AT(dvz_panel_set_coord_transform(n.panel, &rot) == DVZ_OK);
    AT(_pa_emit(n.figure) == 0);
    PaCounters c2 = {0};
    _pa_counters(&n, chord, &c2);
    AT(c2.chord == c1.chord && c2.data == c1.data);

    // r_origin changes the projected rows: every DATA attachment re-projects once.
    DvzCoordTransformDesc origin = _pa_polar(0.7, -1.0, -0.25);
    AT(dvz_panel_set_coord_transform(n.panel, &origin) == DVZ_OK);
    AT(_pa_emit(n.figure) == 0);
    PaCounters c3 = {0};
    _pa_counters(&n, chord, &c3);
    AT(c3.chord == c2.chord + 1 && c3.data == c2.data + 1);
    AT(_pa_emit(n.figure) == 0);
    PaCounters c4 = {0};
    _pa_counters(&n, chord, &c4);
    AT(c4.chord == c3.chord && c4.data == c3.data);
    _pa_nav_free(&n);
    return 0;
}


static int test_polar_nav_cache_invariants(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t sector = 0; sector < 2; sector++)
    {
        AT(_pa_pan_case(sector, (vec2){1, 1}) == 0);
        AT(_pa_pan_case(sector, (vec2){1.5f, 1.5f}) == 0);
        AT(_pa_pan_case(sector, (vec2){1, 4}) == 0);
        AT(_pa_pan_case(sector, (vec2){4, 1}) == 0);
        AT(_pa_zoom_case(sector, false) == 0);
        AT(_pa_zoom_case(sector, true) == 0);
    }
    return 0;
}


/*
 * P2/P4 under a programmatic anisotropic zoom: the guides converge in one frame and stay valid,
 * the reserve and plot box are those of the unzoomed panel (equal aspect kept), the clip region
 * follows the drawn spine, and read-out inverts the drawn mapping.
 */
static int _pa_aniso_case(bool sector, vec2 zoom, const DvzRect* rest_plot)
{
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
    AT(dvz_panzoom_zoom(n.pz, zoom) == DVZ_OK);
    AT(_pa_emit(n.figure) == 0);
    AT(n.axes->overlay_valid);
    DvzPolarAxesState st0 = {.struct_size = sizeof(st0)};
    AT(dvz_polar_axes_state(n.axes, &st0));
    const DvzPanelReserve reserve = n.axes->reserve;
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(n.panel, &plot));
    for (uint32_t f = 0; f < 6; f++)
    {
        AT(_pa_emit(n.figure) == 0);
        DvzPolarAxesState st = {.struct_size = sizeof(st)};
        AT(dvz_polar_axes_state(n.axes, &st));
        AT(n.axes->overlay_valid && st.revision == st0.revision && st.status == 0);
        AT(memcmp(&reserve, &n.axes->reserve, sizeof(reserve)) == 0);
    }
    if (rest_plot != NULL)
    {
        // The reserve ignores navigation under isotropic zoom exactly, and the plot box of an
        // anisotropic zoom stays within a few pixels of the unzoomed box.
        const bool iso = zoom[0] == zoom[1];
        const float tol = iso ? 1e-3f : 3.0f;
        AT(fabsf(plot.x - rest_plot->x) <= tol && fabsf(plot.y - rest_plot->y) <= tol);
        AT(fabsf(plot.width - rest_plot->width) <= tol);
        AT(fabsf(plot.height - rest_plot->height) <= tol);
    }
    if (!sector)
        AT(fabsf(plot.width - plot.height) < 1e-3f);

    // Clip and query use the drawn frame: the spine radius and the uv mapping agree.
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));
    DvzPolarClip clip = {0};
    AT(_panel_polar_clip(n.panel, _panel_visual_attach(n.panel, n.path), &clip));
    AT(clip.rho_view == f.rho_view && clip.rho_in == f.rho_in);
    AT(fabs(f.r_view - st0.r_view) < 1e-12);
    AT(fabs(f.r_view - 1.0 / sqrt((double)zoom[0] * (double)zoom[1])) < 1e-6);
    // Read-out of every drawn pixel of a grid over the plot box: the exact inverse of the drawn
    // mapping (theta offset 0, counterclockwise, r_origin 0: uv = r (cos theta, sin theta)).
    uint32_t checked = 0;
    for (uint32_t iy = 1; iy < 24; iy++)
        for (uint32_t ix = 1; ix < 24; ix++)
        {
            const double px[2] = {
                plot.x + plot.width * ix / 24.0, plot.y + plot.height * iy / 24.0};
            if (!_polar_frame_contains_px(&f, px))
                continue;
            double data[2] = {0}, again[2] = {0}, uv[2] = {0};
            AT(dvz_panel_position_to_data(n.panel, DVZ_PANEL_COORD_FIGURE_PX, px, data));
            AT(data[1] >= f.r_in - 1e-6 && data[1] <= f.r_view + 1e-6);
            _polar_frame_px_to_uv(&f, px, uv);
            double theta = atan2(uv[1], uv[0]);
            if (theta < f.theta[0])
                theta += 2 * PA_PI;
            AT(fabs(data[1] - hypot(uv[0], uv[1])) < 1e-6);
            AT(fabs(data[0] - theta) < 1e-5 || fabs(fabs(data[0] - theta) - 2 * PA_PI) < 1e-5);
            AT(dvz_panel_data_to_position(n.panel, DVZ_PANEL_COORD_FIGURE_PX, data, again));
            AT(fabs(again[0] - px[0]) < 1e-3 && fabs(again[1] - px[1]) < 1e-3);
            checked++;
        }
    log_info(
        "polar %s zoom (%g, %g): plot %g %g %g %g, reserve %g %g %g %g, r_view %g, %u read-outs",
        sector ? "sector" : "circle", (double)zoom[0], (double)zoom[1], plot.x, plot.y,
        plot.width, plot.height, reserve.left_px, reserve.right_px, reserve.top_px,
        reserve.bottom_px, f.r_view, checked);
    AT(checked >= 20);
    _pa_nav_free(&n);
    return 0;
}


static int test_polar_aniso_guides(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t sector = 0; sector < 2; sector++)
    {
        PaNav n = {0};
        AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
        DvzRect rest = {0};
        AT(dvz_panel_plot_rect_px(n.panel, &rest));
        _pa_nav_free(&n);
        AT(_pa_aniso_case(sector, (vec2){1, 1}, &rest) == 0);
        AT(_pa_aniso_case(sector, (vec2){2, 2}, &rest) == 0);
        AT(_pa_aniso_case(sector, (vec2){1, 4}, &rest) == 0);
        AT(_pa_aniso_case(sector, (vec2){4, 1}, &rest) == 0);
        AT(_pa_aniso_case(sector, (vec2){0.5f, 3}, &rest) == 0);
    }
    return 0;
}


/* A 400-step rotation drag: theta_offset follows the pointer, nothing is re-tessellated. */
static int _pa_rotation(TstContext* suite, bool sector)
{
    (void)suite;
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, sector ? PA_PI / 2 : 2 * PA_PI, 0.0, 1.0, false) == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));
    DvzRect plot0 = {0};
    AT(dvz_panel_plot_rect_px(n.panel, &plot0));
    const uint64_t builds = _coord_tessellation_build_count();
    const uint64_t rev = n.axes->revision;
    int32_t bucket0 = INT32_MIN;
    AT(_panel_coord_bucket(n.panel, &bucket0, NULL));
    double press[2] = {0}, pos[2] = {0};
    // Start away from the radius-label band (22.5 degrees).
    _pa_screen_px(&f, sector ? 60.0 : 120.0, 0.6, press);
    _pa_ptr(&n, DVZ_POINTER_EVENT_PRESS, DVZ_POINTER_BUTTON_LEFT, press, NULL, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_LEFT, press, press, 0);
    AT(n.axes->drag == DVZ_POLAR_DRAG_ROTATE && n.panel->polar_fit_frozen);
    double expected = 0.0;
    for (uint32_t i = 1; i <= 400; i++)
    {
        const double sweep = 225.0 * i / 400.0;
        _pa_screen_px(&f, (sector ? 60.0 : 120.0) + sweep, 0.6, pos);
        _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
        AT(_pa_emit(n.figure) == 0);
        int32_t bucket = INT32_MIN;
        AT(_panel_coord_bucket(n.panel, &bucket, NULL) && bucket == bucket0);
        expected = remainder(sweep * PA_PI / 180.0, 2 * PA_PI);
        AT(fabs(remainder(n.panel->coord_transform.params[0] - expected, 2 * PA_PI)) < 1e-4);
        // The plot box keeps its size during the drag.
        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(n.panel, &plot));
        AT(fabs(plot.width - plot0.width) < 1e-3 && fabs(plot.height - plot0.height) < 1e-3);
    }
    const uint64_t during = _coord_tessellation_build_count() - builds;
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_RELEASE, DVZ_POINTER_BUTTON_LEFT, pos, NULL, 0);
    AT(n.axes->drag == DVZ_POLAR_DRAG_NONE && !n.panel->polar_fit_frozen);
    AT(_pa_settle(n.figure, n.axes) == 0);
    const uint64_t after = _coord_tessellation_build_count() - builds;
    DvzRect plot1 = {0};
    AT(dvz_panel_plot_rect_px(n.panel, &plot1));
    log_info(
        "polar rotation drag (%s): 400 frames, offset %.4f rad, re-tessellations %" PRIu64
        " during, %" PRIu64 " after the refit; overlay revisions %" PRIu64
        "; plot %.1fx%.1f -> %.1fx%.1f",
        sector ? "sector" : "full circle", n.panel->coord_transform.params[0], during, after,
        n.axes->revision - rev, plot0.width, plot0.height, plot1.width, plot1.height);
    AT(during == 0 && after == 0);
    AT(n.axes->revision > rev + 100); // the labels follow the rotation
    // The "0°" label moved with the offset.
    AT(_panel_polar_frame(n.panel, &f));
    const double* c0 = n.axes->label_center[0][0];
    const double phi = atan2(-(c0[1] - f.pole_px[1]), c0[0] - f.pole_px[0]);
    const double want = sector ? n.panel->coord_transform.params[0] : expected;
    if (!sector)
        AT(fabs(remainder(phi - want, 2 * PA_PI)) < 0.25);
    if (sector)
        AT(fabs(plot1.width / plot1.height - plot0.width / plot0.height) > 1e-3); // refitted
    _pa_nav_free(&n);
    return 0;
}


static int test_polar_nav_rotation(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(_pa_rotation(suite, false) == 0);
    AT(_pa_rotation(suite, true) == 0);
    return 0;
}


static int test_polar_nav_rlabel_zoom_pan(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, 2 * PA_PI, 0.0, 1.0, false) == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));

    // Radius-label drag: press within 4 degrees of 22.5 degrees, move to 60 degrees.
    double press[2] = {0}, pos[2] = {0};
    const uint64_t builds = _coord_tessellation_build_count();
    _pa_screen_px(&f, 24.0, 0.5, press);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_LEFT, press, press, 0);
    AT(n.axes->drag == DVZ_POLAR_DRAG_RLABEL && !n.panel->polar_fit_frozen);
    _pa_screen_px(&f, 61.5, 0.5, pos);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    AT(_pa_settle(n.figure, n.axes) == 0);
    DvzPolarAxesState st = {.struct_size = sizeof(st)};
    AT(dvz_polar_axes_state(n.axes, &st));
    log_info(
        "rlabel drag: angle %.4f deg, %" PRIu64 " re-tessellations",
        st.rlabel_angle * 180.0 / PA_PI, _coord_tessellation_build_count() - builds);
    AT(_coord_tessellation_build_count() == builds);
    AT(fabs(st.rlabel_angle - 60.0 * PA_PI / 180.0) < 1e-4);
    AT(n.panel->coord_transform.params[0] == 0.0);
    // The radius labels moved to the new ray.
    const double* c = n.axes->label_center[1][0];
    const double* sz = n.axes->label_size[1][0];
    double q[2] = {0};
    AT(dvz_panel_data_to_position(
        n.panel, DVZ_PANEL_COORD_FIGURE_PX,
        (const double[2]){st.rlabel_angle, n.axes->ticks[1].values[0]}, q));
    AT(fabs(c[0] - 0.5 * sz[0] - q[0]) < 1e-3 && fabs(c[1] + 0.5 * sz[1] - q[1]) < 1e-3);

    // Wheel zoom away from the pole: the pole stays, the radius drawn shrinks, the circle stays
    // round, the radius ticks follow.
    AT(_panel_polar_frame(n.panel, &f));
    const double pole0[2] = {f.pole_px[0], f.pole_px[1]};
    _pa_screen_px(&f, 200.0, 0.7, pos);
    _pa_ptr(&n, DVZ_POINTER_EVENT_WHEEL, DVZ_POINTER_BUTTON_NONE, pos, NULL, PA_WHEEL_DELTA);
    AT(_pa_settle(n.figure, n.axes) == 0);
    AT(_panel_polar_frame(n.panel, &f));
    log_info(
        "wheel zoom: pole (%.3f, %.3f) -> (%.3f, %.3f), r_view %.4f", pole0[0], pole0[1],
        f.pole_px[0], f.pole_px[1], f.r_view);
    AT(fabs(f.pole_px[0] - pole0[0]) < 1e-2 && fabs(f.pole_px[1] - pole0[1]) < 1e-2);
    AT(f.r_view < 0.95);
    AT(fabs(fabs(f.uv_to_px[0][0]) - fabs(f.uv_to_px[1][1])) < 1e-6 * fabs(f.uv_to_px[0][0]));
    for (uint32_t i = 0; i < n.axes->ticks[1].count; i++)
        AT(n.axes->ticks[1].values[i] <= f.r_view + 1e-12);

    // Right-drag zoom (started off the pole) keeps the pole too.
    const double r_before = f.r_view;
    _pa_screen_px(&f, 300.0, 0.5, press);
    pos[0] = press[0] + 40;
    pos[1] = press[1] - 40;
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_RIGHT, press, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_RIGHT, pos, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_RIGHT, pos, press, 0);
    AT(_pa_settle(n.figure, n.axes) == 0);
    AT(_panel_polar_frame(n.panel, &f));
    log_info("right-drag zoom: r_view %.4f -> %.4f", r_before, f.r_view);
    AT(fabs(f.r_view - r_before) > 1e-3);
    AT(fabs(f.pole_px[0] - pole0[0]) < 1e-2 && fabs(f.pole_px[1] - pole0[1]) < 1e-2);

    // Double click resets the zoom.
    _pa_ptr(&n, DVZ_POINTER_EVENT_DOUBLE_CLICK, DVZ_POINTER_BUTTON_LEFT, pos, NULL, 0);
    AT(_pa_settle(n.figure, n.axes) == 0);
    AT(_panel_polar_frame(n.panel, &f));
    AT(fabs(f.r_view - 1.0) < 1e-6);

    // Pan is locked: with rotation disabled, a left-drag changes neither the pan nor the offset.
    AT(dvz_polar_axes_set_navigation(n.axes, DVZ_POLAR_NAV_ZOOM) == DVZ_OK);
    _pa_screen_px(&f, 140.0, 0.5, press);
    pos[0] = press[0] + 60;
    pos[1] = press[1] + 30;
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_LEFT, press, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    DvzPanzoomState pzs = {0};
    AT(dvz_panzoom_state(n.pz, &pzs));
    AT(pzs.pan[0] == 0.0f && pzs.pan[1] == 0.0f);
    AT(n.panel->coord_transform.params[0] == 0.0);
    // With zoom disabled too, the wheel does nothing.
    AT(dvz_polar_axes_set_navigation(n.axes, 0) == DVZ_OK);
    _pa_ptr(&n, DVZ_POINTER_EVENT_WHEEL, DVZ_POINTER_BUTTON_NONE, pos, NULL, PA_WHEEL_DELTA);
    AT(dvz_panzoom_state(n.pz, &pzs));
    AT(pzs.zoom[0] == 1.0f && pzs.zoom[1] == 1.0f);
    _pa_nav_free(&n);
    return 0;
}


/* Log radius: a 10x zoom about the pole regenerates the radius decades. */
static int test_polar_nav_log_zoom(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    PaNav n = {0};
    AT(_pa_nav(&n, 0.0, 2 * PA_PI, 1.0, 1e4, true) == 0);
    const DvzPolarTicks before = n.axes->ticks[1];
    AT(before.count == 4); // 10, 100, 1000, 10000
    AT(dvz_panzoom_zoom(n.pz, (vec2){2.0f, 2.0f}) == DVZ_OK);
    AT(_pa_settle(n.figure, n.axes) == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));
    const DvzPolarTicks* after = &n.axes->ticks[1];
    log_info(
        "log radius zoom x2: r_view %.4g, %u -> %u radius ticks (last %s)", f.r_view, before.count,
        after->count, after->count > 0 ? after->labels[after->count - 1] : "");
    AT(fabs(f.r_view - 100.0) < 1e-6 * 100.0);
    AT(after->count >= 1 && after->values[after->count - 1] <= f.r_view * (1 + 1e-12));
    AT(after->count != before.count);
    _pa_nav_free(&n);
    return 0;
}



/*************************************************************************************************/
/*  P2: outer clearance of the guide reserve                                                     */
/*************************************************************************************************/

typedef enum
{
    PA_EDGE_FULL,   /* compass full circle with labels */
    PA_EDGE_SECTOR, /* 30..120 degree sector with labels */
    PA_EDGE_SPINE,  /* full circle, spine only */
    PA_EDGE_NONE,   /* full circle, no spine, no ticks, no labels */
} PaEdgeCase;


/* One 480 x 480 edge panel with its polar axes in one of the edge cases. */
static DvzPolarAxes* _pa_edge_scene(DvzScene* scene, PaEdgeCase kind, DvzFigure** figure)
{
    *figure = dvz_figure(scene, 480, 480, 0);
    DvzPanel* panel = dvz_panel_full(*figure);
    if (kind == PA_EDGE_SECTOR)
    {
        if (_pa_view(panel, 30.0 * PA_PI / 180.0, 120.0 * PA_PI / 180.0, 0.0, 10.0) != 0)
            return NULL;
    }
    else if (_pa_view(panel, 0.0, 2 * PA_PI, 1.0, 10.0) != 0)
        return NULL;
    DvzCoordTransformDesc polar =
        kind == PA_EDGE_SECTOR ? _pa_polar(0.0, 1.0, 0.0) : _pa_polar(PA_PI / 2, -1.0, 0.0);
    if (dvz_panel_set_coord_transform(panel, &polar) != DVZ_OK)
        return NULL;
    DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
    if (axes == NULL || kind == PA_EDGE_FULL || kind == PA_EDGE_SECTOR)
        return axes;
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxisStyle st = axes->style[d];
        st.show_tick_labels = false;
        st.show_major_ticks = false;
        st.show_minor_ticks = false;
        if (kind == PA_EDGE_NONE)
            st.show_spine = false;
        if (dvz_polar_axes_set_style(axes, d == 0 ? DVZ_DIM_X : DVZ_DIM_Y, &st) != DVZ_OK)
            return NULL;
    }
    return axes;
}


/*
 * The reserve keeps the guide ink DVZ_POLAR_OUTER_CLEARANCE_PX inside the panel: the measured
 * label boxes and the spine stroke, on every side they overflow the plot box. A spine-only guide
 * reserves the stroke half width plus the clearance; a guide drawing nothing beyond the plot box
 * reserves nothing.
 */
static int test_polar_guides_outer_clearance(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double tol = (double)DVZ_POLAR_RESERVE_TOL_PX + 1e-6;
    const double clear = (double)DVZ_POLAR_OUTER_CLEARANCE_PX;
    const char* names[] = {"full", "sector", "spine", "none"};
    for (uint32_t k = 0; k < 4; k++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPolarAxes* axes = _pa_edge_scene(scene, (PaEdgeCase)k, &figure);
        AT(axes != NULL);
        AT(_pa_settle(figure, axes) == 0);
        float x = 0, y = 0, w = 0, h = 0;
        _scene_panel_pixel_rect(axes->panel, &x, &y, &w, &h);
        DvzPolarFrame f = {0};
        AT(_panel_polar_frame(axes->panel, &f));
        const DvzPanelReserve* r = &axes->reserve;
        log_info(
            "polar outer clearance %s: reserve l %.2f t %.2f r %.2f b %.2f, plot %.1f %.1f %.1f "
            "%.1f",
            names[k], r->left_px, r->top_px, r->right_px, r->bottom_px, f.plot.x, f.plot.y,
            f.plot.width, f.plot.height);

        // Every drawn label box keeps the clearance from the panel edge.
        uint32_t labels = 0;
        for (uint32_t d = 0; d < 2; d++)
            for (uint32_t i = 0; i < axes->ticks[d].count; i++)
            {
                const double* c = axes->label_center[d][i];
                const double* s = axes->label_size[d][i];
                if (!(s[0] > 0.0 && s[1] > 0.0))
                    continue;
                labels++;
                AT(c[0] - 0.5 * s[0] >= x + clear - tol);
                AT(c[1] - 0.5 * s[1] >= y + clear - tol);
                AT(c[0] + 0.5 * s[0] <= x + w - clear + tol);
                AT(c[1] + 0.5 * s[1] <= y + h - clear + tol);
            }
        AT((labels > 0) == (k == PA_EDGE_FULL || k == PA_EDGE_SECTOR));

        // The spine stroke too: the plot box is inset by its half width plus the clearance.
        const DvzAxisStyle* st = &axes->style[0];
        const double half = st->show_spine ? 0.5 * (double)st->spine_width : 0.0;
        if (st->show_spine)
        {
            AT(f.plot.x >= x + half + clear - tol);
            AT(f.plot.y >= y + half + clear - tol);
            AT(f.plot.x + f.plot.width <= x + w - half - clear + tol);
            AT(f.plot.y + f.plot.height <= y + h - half - clear + tol);
        }
        if (k == PA_EDGE_SPINE)
        {
            // Spine only: exactly the stroke half width plus the clearance on every side.
            const float want = (float)(half + clear);
            AT(fabsf(r->left_px - want) <= DVZ_POLAR_RESERVE_TOL_PX);
            AT(fabsf(r->top_px - want) <= DVZ_POLAR_RESERVE_TOL_PX);
            AT(fabsf(r->right_px - want) <= DVZ_POLAR_RESERVE_TOL_PX);
            AT(fabsf(r->bottom_px - want) <= DVZ_POLAR_RESERVE_TOL_PX);
        }
        if (k == PA_EDGE_NONE)
        {
            // Nothing beyond the plot box: no band, no clearance.
            AT(r->left_px == 0.0f && r->top_px == 0.0f);
            AT(r->right_px == 0.0f && r->bottom_px == 0.0f);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/* Return the snapshot box of a panel's title guide, figure pixels. */
static bool _pa_title_box(DvzPanel* panel, DvzRect* out)
{
    DvzPanelFrameSnapshot* snapshot = dvz_panel_resolve_frame(panel);
    if (snapshot == NULL)
        return false;
    bool found = false;
    uint32_t count = dvz_panel_frame_guide_count(snapshot);
    for (uint32_t i = 0; i < count; i++)
    {
        DvzGuideLayout guide = {0};
        if (dvz_panel_frame_guide_layout(snapshot, i, &guide) &&
            guide.role == DVZ_GUIDE_ROLE_PANEL_TITLE)
        {
            *out = guide.box_px;
            found = true;
        }
    }
    dvz_panel_frame_unref(snapshot);
    return found;
}



/*
 * A panel title sits its gap above the polar guide ink, not above the plot box: on a full circle
 * with 90 degrees at the top and on a 30..120 degree sector, the title box ends at least the
 * title gap above every measured angle and radius label box and above the spine stroke, and does
 * not intersect any label box, at user scales 1 and 2. The title stays inside its panel and
 * centred on the plot.
 */
static int test_polar_guides_title_clearance(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const float scales[] = {1.0f, 2.0f};
    const char* names[] = {"full", "sector"};
    for (uint32_t si = 0; si < 2; si++)
    {
        for (uint32_t k = 0; k < 2; k++)
        {
            PA_USER_SCALE = scales[si];
            DvzScene* scene = dvz_scene();
            // Wide enough that the scaled title is not clipped by the panel.
            DvzFigure* figure = dvz_figure(scene, 800, 900, 0);
            DvzPanel* panel = dvz_panel_full(figure);
            const int view =
                k == 1 ? _pa_view(panel, 30.0 * PA_PI / 180.0, 120.0 * PA_PI / 180.0, 0.0, 10.0)
                       : _pa_view(panel, 0.0, 2 * PA_PI, 0.0, 2.0);
            AT(view == 0);
            DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, 0.0);
            AT(dvz_panel_set_coord_transform(panel, &polar) == DVZ_OK);
            DvzPolarAxes* axes = dvz_panel_polar_axes(panel);
            ANN(axes);
            DvzPanelTitleDesc desc = dvz_panel_title_desc();
            desc.text = "A line plot on a polar axis";
            DvzPanelTitle* title = dvz_panel_title(panel, &desc);
            ANN(title);
            AT(_pa_settle(figure, axes) == 0);
            AT(_pa_emit(figure) == 0);

            const double us = (double)_scene_scale_or_one(figure->user_scale);
            DvzRect box = {0};
            AT(_pa_title_box(panel, &box));
            DvzPolarFrame f = {0};
            AT(_panel_polar_frame(panel, &f));
            float px = 0, py = 0, pw = 0, ph = 0;
            _scene_panel_pixel_rect(panel, &px, &py, &pw, &ph);

            // Top of the guide ink: the spine stroke and every drawn label box.
            const DvzAxisStyle* st = &axes->style[0];
            double ink_top =
                st->show_spine ? f.plot.y - 0.5 * (double)st->spine_width * us : (double)f.plot.y;
            uint32_t labels = 0;
            bool top_angle = false;
            const double bottom = (double)box.y + (double)box.height;
            for (uint32_t d = 0; d < 2; d++)
                for (uint32_t i = 0; i < axes->ticks[d].count; i++)
                {
                    const double* c = axes->label_center[d][i];
                    const double* s = axes->label_size[d][i];
                    if (!(s[0] > 0.0 && s[1] > 0.0))
                        continue;
                    labels++;
                    const double y0 = c[1] - 0.5 * s[1];
                    ink_top = fmin(ink_top, y0);
                    // An angle label above the plot box (the 90 degree tick).
                    top_angle = top_angle || (d == 0 && y0 < (double)f.plot.y);
                    // No label box intersects the title box.
                    const bool apart = c[0] + 0.5 * s[0] <= box.x ||
                                       c[0] - 0.5 * s[0] >= box.x + box.width ||
                                       c[1] + 0.5 * s[1] <= box.y || y0 >= bottom;
                    AT(apart);
                }
            log_info(
                "polar title clearance %s x%.0f: title box %.2f %.2f %.2f %.2f, ink top %.2f, "
                "plot y %.2f, reserve top %.2f",
                names[k], us, box.x, box.y, box.width, box.height, ink_top, f.plot.y,
                axes->reserve.top_px);
            AT(labels > 0);
            AT(top_angle);
            // The title ends at least its gap above the guide ink.
            AT(bottom <= ink_top - (double)title->title_gap_px * us + 0.01);
            // It stays inside the panel and centred on the plot.
            AT(box.y >= py - 0.01f);
            DvzRect plot = {0};
            AT(dvz_panel_plot_rect_px(panel, &plot));
            AC(box.x + 0.5f * box.width, plot.x + 0.5f * plot.width, 0.01f);
            dvz_scene_destroy(scene);
        }
    }
    PA_USER_SCALE = 1.0f;
    return 0;
}



/*
 * An aligned 2x1 grid (Matplotlib's polar_demo layout: a titled full circle above a titled
 * 0..225 degree sector with a hole) measures the polar label bands in the frame that draws
 * them: after one frame, at user scales 1 and 2, every label box lies inside its panel and each
 * title ends at least its gap above its guide ink.
 */
static int test_polar_guides_aligned_title_clearance(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const float scales[] = {1.0f, 2.0f};
    const double tol = 0.01;
    for (uint32_t si = 0; si < 2; si++)
    {
        PA_USER_SCALE = scales[si];
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 1000, 1600, 0);
        DvzGrid* grid = dvz_figure_grid(figure, 2, 1);
        AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
        DvzPanel* panels[2] = {dvz_grid_panel(grid, 0, 0), dvz_grid_panel(grid, 1, 0)};
        DvzPanelTitle* titles[2] = {0};
        const char* texts[2] = {"A line plot on a polar axis", "Same plot, reduced limits"};
        for (uint32_t k = 0; k < 2; k++)
        {
            ANN(panels[k]);
            const int view = k == 0 ? _pa_view(panels[k], 0.0, 2 * PA_PI, 0.0, 2.0)
                                    : _pa_view(panels[k], 0.0, 225.0 * PA_PI / 180.0, 1.0, 2.0);
            AT(view == 0);
            DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, 0.0);
            AT(dvz_panel_set_coord_transform(panels[k], &polar) == DVZ_OK);
            ANN(dvz_panel_polar_axes(panels[k]));
            DvzPanelTitleDesc desc = dvz_panel_title_desc();
            desc.text = texts[k];
            titles[k] = dvz_panel_title(panels[k], &desc);
            ANN(titles[k]);
        }
        // One frame: the capture a static export takes.
        AT(_pa_emit(figure) == 0);

        const double us = (double)_scene_scale_or_one(figure->user_scale);
        for (uint32_t k = 0; k < 2; k++)
        {
            DvzPolarAxes* axes = panels[k]->polar_axes;
            DvzRect inner = {0}, box = {0};
            AT(dvz_panel_inner_rect_px(panels[k], &inner));
            AT(_pa_title_box(panels[k], &box));
            DvzPolarFrame f = {0};
            AT(_panel_polar_frame(panels[k], &f));
            float px = 0, py = 0, pw = 0, ph = 0;
            _scene_panel_pixel_rect(panels[k], &px, &py, &pw, &ph);
            const DvzAxisStyle* st = &axes->style[0];
            double ink_top =
                st->show_spine ? f.plot.y - 0.5 * (double)st->spine_width * us : (double)f.plot.y;
            double ink_bottom = 0.0;
            uint32_t labels = 0;
            for (uint32_t d = 0; d < 2; d++)
                for (uint32_t i = 0; i < axes->ticks[d].count; i++)
                {
                    const double* c = axes->label_center[d][i];
                    const double* s = axes->label_size[d][i];
                    if (!(s[0] > 0.0 && s[1] > 0.0))
                        continue;
                    labels++;
                    ink_top = fmin(ink_top, c[1] - 0.5 * s[1]);
                    ink_bottom = fmax(ink_bottom, c[1] + 0.5 * s[1]);
                    // Every label box is inside its panel (glyphs are clipped to it).
                    AT(c[0] - 0.5 * s[0] >= px - tol);
                    AT(c[0] + 0.5 * s[0] <= px + pw + tol);
                    AT(c[1] - 0.5 * s[1] >= py - tol);
                    AT(c[1] + 0.5 * s[1] <= py + ph + tol);
                }
            const double bottom = (double)box.y + (double)box.height;
            log_info(
                "aligned polar title %u x%.0f: panel y %.2f h %.2f, title %.2f..%.2f, ink "
                "%.2f..%.2f, plot y %.2f h %.2f, flags 0x%x, converged %d",
                k, us, py, ph, box.y, bottom, ink_top, ink_bottom, f.plot.y, f.plot.height,
                dvz_panel_layout_flags(panels[k]), axes->overlay_valid);
            AT(labels > 0);
            AT(bottom <= ink_top - (double)titles[k]->title_gap_px * us + tol);
            AT(box.y >= py - tol);
        }
        dvz_scene_destroy(scene);
    }
    PA_USER_SCALE = 1.0f;
    return 0;
}



/*************************************************************************************************/
/*  GPU: polar clip per family, queries, DPR, no stale clip                                      */
/*************************************************************************************************/

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define PG_W 320u
#define PG_H 320u

// Lavapipe caps hardware points at 256 physical pixels. Keep the entire clip region
// inside a single disc, including under anisotropic zoom, without relying on clamping.
#define PG_POINT_SIDE 112u
#define PG_POINT_SIZE 240.0f

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint32_t fw, fh; /* physical capture size */
    float dpr;
    uint8_t* rgba;
} PgGpu;


static int _pg_app(TstContext* suite, PgGpu* g)
{
    g->app = dvz_app(g->scene);
    if (g->app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    g->view = dvz_view_offscreen(g->app, g->figure, g->figure->width, g->figure->height);
    if (g->view == NULL)
        return -1;
    g->fw = g->figure->width;
    g->fh = g->figure->height;
    g->dpr = 1.0f;
    return 1;
}


static int _pg_frame(PgGpu* g, const char* shot)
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
    AT(g->rgba != NULL);
    g->fw = width;
    g->fh = height;
    const char* dir = getenv("DVZ_TEST_POLAR_SHOTS");
    if (shot != NULL && dir != NULL && dir[0] != '\0')
    {
        char path[1024];
        dvz_snprintf(path, sizeof(path), "%s/%s.png", dir, shot);
        if (dvz_write_png(path, width, height, g->rgba) != 0)
            log_warn("cannot write %s", path);
    }
    return 0;
}


static void _pg_free(PgGpu* g)
{
    dvz_free(g->rgba);
    if (g->app != NULL)
        dvz_app_destroy(g->app);
    if (g->scene != NULL)
        dvz_scene_destroy(g->scene);
    *g = (PgGpu){0};
}


/* Region class of a figure logical pixel: 1 inside, 0 outside, -1 within `margin` of the edge. */
static int _pg_region(const DvzPolarFrame* f, double x, double y, double margin)
{
    double uv[2] = {0};
    _polar_frame_px_to_uv(f, (const double[2]){x, y}, uv);
    const double rho = hypot(uv[0], uv[1]);
    const double m = margin / f->px_per_unit;
    double dist = fmin(rho - f->rho_in, f->rho_view - rho); // signed distance to the arcs
    if (!f->full)
    {
        // Angular distance to the sector, converted to an arc length at this radius.
        double a = atan2(uv[1], uv[0]) - f->theta[0];
        a = a - 2 * PA_PI * floor(a / (2 * PA_PI));
        const double ext = f->theta[1] - f->theta[0];
        const double in = fmin(a, ext - a);
        const double out = a > ext ? fmin(a - ext, 2 * PA_PI - a) : 0.0;
        const double ad = a <= ext ? in : -out;
        dist = fmin(dist, rho * sin(fmin(fabs(ad), PA_PI / 2)) * (ad >= 0 ? 1.0 : -1.0));
    }
    if (dist > m)
        return 1;
    if (dist < -m)
        return 0;
    return -1;
}


/* Classify a capture: colored pixels outside the region and background pixels inside it. */
static int _pg_check(
    const PgGpu* g, const DvzPolarFrame* f, const char* label, bool expect_fill, uint32_t* lit_in)
{
    uint32_t out_lit = 0, in_lit = 0, in_dark = 0, inside = 0;
    const double s = (double)g->fw / (double)g->figure->width; // physical per logical px
    for (uint32_t y = 0; y < g->fh; y++)
        for (uint32_t x = 0; x < g->fw; x++)
        {
            const double lx = (x + 0.5) / s, ly = (y + 0.5) / s;
            // Stay inside the plot rectangle: the scissor already clips beyond it.
            if (lx < f->plot.x + 1 || ly < f->plot.y + 1 || lx > f->plot.x + f->plot.width - 1 ||
                ly > f->plot.y + f->plot.height - 1)
                continue;
            const int r = _pg_region(f, lx, ly, 1.5);
            if (r < 0)
                continue;
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + x)];
            const bool lit = p[1] > 120 && p[0] < 100;
            if (r == 0)
                out_lit += lit;
            else
            {
                inside++;
                in_lit += lit;
                in_dark += !lit;
            }
        }
    log_info(
        "polar clip %s: inside %u (lit %u, unlit %u), lit outside %u", label, inside, in_lit,
        in_dark, out_lit);
    AT(out_lit == 0);
    AT(in_lit > 0);
    if (expect_fill)
        AT(in_dark == 0);
    if (lit_in != NULL)
        *lit_in = in_lit;
    return 0;
}


typedef enum
{
    PG_POINT,
    PG_MARKER,
    PG_SEGMENT,
    PG_PATH,
    PG_PRIMITIVE,
    PG_PIXEL,
    PG_IMAGE,
    PG_TEXT,
    PG_PRIMITIVE_LIT,
    PG_POINT_CUE,
    PG_FAMILY_COUNT,
} PgFamily;

static const char* PG_NAMES[PG_FAMILY_COUNT] = {
    "point", "marker", "segment", "path", "primitive", "pixel", "image", "text",
    "primitive_lit", "point_cue"};


/* A green item covering (or crossing) the whole region and its surroundings. */
static int _pg_family(PgGpu* g, PgFamily fam, double r_max, bool* fill)
{
    const DvzColor green = dvz_color_rgba(0, 255, 0, 255);
    DvzScene* scene = g->scene;
    DvzVisual* v = NULL;
    *fill = true;
    switch (fam)
    {
    case PG_POINT:
    case PG_MARKER:
    {
        // One huge item at the middle of the region.
        vec3 pos[1] = {{(float)(PA_PI / 4), (float)(0.6 * r_max), 0}};
        const float size[1] = {PG_POINT_SIZE};
        if (fam == PG_POINT)
        {
            v = dvz_point(scene, 0);
            AT(dvz_visual_set_data(v, "size", size, 1) == DVZ_OK);
        }
        else
        {
            v = dvz_marker(scene, 0);
            const uint32_t symbol[1] = {DVZ_SYMBOL_SQUARE};
            const float angle[1] = {0.0f};
            AT(dvz_visual_set_data(v, "diameter_px", size, 1) == DVZ_OK);
            AT(dvz_visual_set_data(v, "angle", angle, 1) == DVZ_OK);
            AT(dvz_visual_set_data(v, "symbol", symbol, 1) == DVZ_OK);
        }
        AT(dvz_visual_set_data(v, "position", pos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", &green, 1) == DVZ_OK);
        break;
    }
    case PG_SEGMENT:
    {
        // Thick radial segments crossing the arcs, chords across the sector edges.
        *fill = false;
        v = dvz_segment(scene, 0);
        vec3 a[8], b[8];
        DvzColor c[8];
        float w[8];
        for (uint32_t i = 0; i < 8; i++)
        {
            const double t = -0.5 + i * 2 * PA_PI / 8;
            a[i][0] = (float)t, a[i][1] = 0.0f, a[i][2] = 0;
            b[i][0] = (float)t, b[i][1] = (float)(2.0 * r_max), b[i][2] = 0;
            c[i] = green;
            w[i] = 18.0f;
        }
        AT(dvz_visual_set_data(v, "position_start", a, 8) == DVZ_OK);
        AT(dvz_visual_set_data(v, "position_end", b, 8) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", c, 8) == DVZ_OK);
        AT(dvz_visual_set_data(v, "line_width", w, 8) == DVZ_OK);
        break;
    }
    case PG_PATH:
    {
        // A thick spiral from the pole to beyond r_max, DATA-interpolated.
        *fill = false;
        v = dvz_path(scene, 0);
        enum
        {
            N = 64
        };
        vec3 pos[N];
        DvzColor c[N];
        float w[N];
        for (uint32_t i = 0; i < N; i++)
        {
            const double u = (double)i / (N - 1);
            pos[i][0] = (float)(-1.0 + 4 * PA_PI * u);
            pos[i][1] = (float)(1.3 * r_max * u);
            pos[i][2] = 0;
            c[i] = green;
            w[i] = 16.0f;
        }
        AT(dvz_visual_set_data(v, "position", pos, N) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", c, N) == DVZ_OK);
        AT(dvz_visual_set_data(v, "line_width", w, N) == DVZ_OK);
        break;
    }
    case PG_PRIMITIVE:
    {
        // A chord triangle around the whole disc.
        v = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        vec3 pos[3];
        DvzColor c[3] = {green, green, green};
        for (uint32_t i = 0; i < 3; i++)
        {
            pos[i][0] = (float)(i * 2 * PA_PI / 3);
            pos[i][1] = (float)(8.0 * r_max);
            pos[i][2] = 0;
        }
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        AT(dvz_visual_set_data(v, "position", pos, 3) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", c, 3) == DVZ_OK);
        AT(dvz_visual_set_material(v, &material) == DVZ_OK);
        break;
    }
    case PG_PIXEL:
    {
        // A dense lattice of 3 px pixels over the projected plane and beyond.
        *fill = false;
        v = dvz_pixel(scene, 0);
        enum
        {
            M = 48
        };
        vec3* pos = (vec3*)dvz_calloc(M * M, sizeof(vec3));
        DvzColor* c = (DvzColor*)dvz_calloc(M * M, sizeof(DvzColor));
        for (uint32_t i = 0; i < M; i++)
            for (uint32_t j = 0; j < M; j++)
            {
                pos[i * M + j][0] = (float)(2 * PA_PI * i / M);
                pos[i * M + j][1] = (float)(1.4 * r_max * j / (M - 1));
                c[i * M + j] = green;
            }
        AT(dvz_visual_set_data(v, "position", pos, M * M) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", c, M * M) == DVZ_OK);
        float* psize = (float*)dvz_calloc(M * M, sizeof(float));
        for (uint32_t k = 0; k < M * M; k++)
            psize[k] = 3.0f;
        AT(dvz_visual_set_data(v, "pixel_size_px", psize, M * M) == DVZ_OK);
        dvz_free(psize);
        dvz_free(pos);
        dvz_free(c);
        break;
    }
    case PG_IMAGE:
    {
        // One image item over a full turn, from the pole to twice r_max.
        v = dvz_image(scene, 0);
        vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
        vec2 extent[1] = {{(float)(2 * PA_PI), (float)(2.0 * r_max)}};
        vec2 anchor[1] = {{-1.0f, -1.0f}};
        const uint8_t texels[4] = {0, 255, 0, 255};
        AT(dvz_visual_set_data(v, "position", position, 1) == DVZ_OK);
        AT(dvz_visual_set_data(v, "extent", extent, 1) == DVZ_OK);
        AT(dvz_visual_set_data(v, "anchor", anchor, 1) == DVZ_OK);
        AT(_scene_visual_set_texture_rgba8(v, texels, 1, 1, 4) == DVZ_OK);
        break;
    }
    case PG_TEXT:
    {
        // Large clipped DATA text across the outer arc.
        *fill = false;
        DvzText* text = dvz_text(g->panel, 0);
        AT(text != NULL);
        DvzTextPlacement placement = dvz_text_placement();
        placement.mode = DVZ_TEXT_PLACEMENT_DATA;
        placement.position[0] = PA_PI / 4;
        placement.position[1] = 0.95 * r_max;
        AT(dvz_text_set_placement(text, &placement) == DVZ_OK);
        DvzTextStyle style = dvz_text_style();
        style.size_px = 90.0f;
        memcpy(style.color, (uint8_t[4]){0, 255, 0, 255}, 4);
        AT(dvz_text_set_style(text, &style) == DVZ_OK);
        AT(dvz_text_set_string(text, "MMMM") == DVZ_OK);
        return 0;
    }
    case PG_PRIMITIVE_LIT:
    {
        // PA1: a chord triangle with normals around the whole disc selects the lit fragment,
        // which carries the polar clip hook (an UNLIT material keeps the full color).
        *fill = true;
        v = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        vec3 pos[3];
        vec3 normal[3];
        DvzColor c[3] = {green, green, green};
        for (uint32_t i = 0; i < 3; i++)
        {
            pos[i][0] = (float)(i * 2 * PA_PI / 3);
            pos[i][1] = (float)(8.0 * r_max);
            pos[i][2] = 0;
            normal[i][0] = 0.0f, normal[i][1] = 0.0f, normal[i][2] = 1.0f;
        }
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        AT(dvz_visual_set_data(v, "position", pos, 3) == DVZ_OK);
        AT(dvz_visual_set_data(v, "normal", normal, 3) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", c, 3) == DVZ_OK);
        AT(dvz_visual_set_material(v, &material) == DVZ_OK);
        break;
    }
    case PG_POINT_CUE:
    {
        // PA1: a depth-cued point (no fade) selects the depth-cue fragment.
        *fill = false;
        v = dvz_point(scene, 0);
        vec3 pos[1] = {{(float)(PA_PI / 4), (float)(0.6 * r_max), 0}};
        const float size[1] = {PG_POINT_SIZE};
        AT(dvz_visual_set_data(v, "size", size, 1) == DVZ_OK);
        AT(dvz_visual_set_data(v, "position", pos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", &green, 1) == DVZ_OK);
        DvzDepthCueDesc cue = dvz_depth_cue_desc();
        cue.strength = 0.0f;
        AT(dvz_visual_set_depth_cue(v, &cue) == DVZ_OK);
        break;
    }
    default:
        return 1;
    }
    AT(v != NULL);
    AT(dvz_panel_add_visual(g->panel, v, NULL) == DVZ_OK);
    AT(dvz_panel_visual_coord_supported(g->panel, v));
    return 0;
}


/* Build one clip scene: a quarter-plus sector with a hole, or a full circle. */
static int _pg_scene(PgGpu* g, bool sector, double offset, double dir, uint32_t side)
{
    g->scene = dvz_scene();
    g->figure = dvz_figure(g->scene, side, side, 0);
    g->panel = dvz_panel_full(g->figure);
    AT(dvz_panel_set_background_color(g->panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    if (sector)
    {
        AT(_pa_view(g->panel, 0.3, 2.2, 0.5, 2.0) == 0);
    }
    else
    {
        AT(_pa_view(g->panel, 0.0, 2 * PA_PI, 0.0, 2.0) == 0);
    }
    DvzCoordTransformDesc polar = _pa_polar(offset, dir, sector ? 0.0 : NAN);
    AT(dvz_panel_set_coord_transform(g->panel, &polar) == DVZ_OK);
    return 0;
}


static int test_polar_gpu_clip_families(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t shape = 0; shape < 2; shape++)
    {
        for (uint32_t fam = 0; fam < PG_FAMILY_COUNT; fam++)
        {
            PgGpu g = {0};
            const uint32_t side =
                fam == PG_POINT || fam == PG_MARKER || fam == PG_POINT_CUE ? PG_POINT_SIDE : PG_W;
            AT(_pg_scene(&g, shape == 1, shape == 1 ? 0.9 : 0.0, shape == 1 ? -1.0 : 1.0, side) ==
               0);
            bool fill = true;
            AT(_pg_family(&g, (PgFamily)fam, 2.0, &fill) == 0);
            const int ready = _pg_app(suite, &g);
            AT(ready >= 0);
            if (ready == 0)
            {
                _pg_free(&g);
                return 0;
            }
            char name[96];
            dvz_snprintf(
                name, sizeof(name), "polar_clip_%s_%s", shape ? "sector" : "circle",
                PG_NAMES[fam]);
            AT(_pg_frame(&g, name) == 0);
            DvzPolarFrame f = {0};
            AT(_panel_polar_frame(g.panel, &f));
            AT(_pg_check(&g, &f, name, fill, NULL) == 0);
            _pg_free(&g);
        }
    }
    return 0;
}


/*
 * Queries outside the drawn region miss even where a covering item would be hit; inside they
 * hit. Clearing the projection removes the clip (no stale uniform); a DPR 2 frame clips on the
 * same logical region.
 */
static int _pg_query(PgGpu* g, double x, double y, DvzQueryResult* out)
{
    static uint64_t request_id = 9100;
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


static int test_polar_gpu_query_lifecycle(TstContext* suite, const TstCase* item)
{
    (void)item;
    PgGpu g = {0};
    AT(_pg_scene(&g, true, 0.9, -1.0, PG_POINT_SIDE) == 0);
    DvzVisual* points = dvz_point(g.scene, 0);
    vec3 pos[1] = {{(float)(PA_PI / 4), 1.2f, 0}};
    const float size[1] = {PG_POINT_SIZE};
    const DvzColor green = dvz_color_rgba(0, 255, 0, 255);
    AT(dvz_visual_set_data(points, "position", pos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
    AT(dvz_visual_set_data(points, "color", &green, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(g.panel, points, NULL) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(g.panel);
    AT(axes != NULL);
    // Keep label margins from consuming the small DPR 2 viewport. The clip stays active.
    AT(dvz_polar_axes_set_visible(axes, false) == DVZ_OK);
    const int ready = _pg_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _pg_free(&g);
        return 0;
    }
    AT(_pg_frame(&g, "polar_query_sector") == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(g.panel, &f));

    // Probes in the region and in the hole (DATA points), then two probes found in the plot box
    // outside the region (PA3): one beyond the outer arc, one beside the angular edge. None may
    // be skipped.
    double probes_px[4][2] = {{0}};
    const bool in[4] = {true, true, false, false};
    const double data_probes[3][2] = {{1.2, 1.0}, {1.6, 1.8}, {1.2, 0.2}};
    for (uint32_t i = 0; i < 2; i++)
    {
        // The projected point of (theta, r), computed even outside the domain.
        const double rho = data_probes[i][1] - f.chain.projection.rho0;
        const double uv[2] = {rho * cos(data_probes[i][0]), rho * sin(data_probes[i][0])};
        _polar_frame_uv_to_px(&f, uv, probes_px[i]);
    }
    {
        // Scan the plot box for pixels clearly outside the region (6 px from any edge).
        bool beyond_found = false, beside_found = false;
        const double y1 = f.plot.y + f.plot.height - 4, x1 = f.plot.x + f.plot.width - 4;
        for (double y = f.plot.y + 4; y < y1 && !(beyond_found && beside_found); y += 2)
            for (double x = f.plot.x + 4; x < x1; x += 2)
            {
                if (_pg_region(&f, x, y, 6.0) != 0)
                    continue;
                double uv[2] = {0};
                _polar_frame_px_to_uv(&f, (const double[2]){x, y}, uv);
                const double rho = hypot(uv[0], uv[1]);
                if (!beyond_found && rho > f.rho_view)
                {
                    probes_px[2][0] = x, probes_px[2][1] = y;
                    beyond_found = true;
                }
                else if (!beside_found && rho > f.rho_in && rho < f.rho_view)
                {
                    probes_px[3][0] = x, probes_px[3][1] = y;
                    beside_found = true;
                }
            }
        AT(beyond_found && beside_found);
    }
    float qx = 0, qy = 0, qw = 0, qh = 0;
    _scene_panel_pixel_rect(g.panel, &qx, &qy, &qw, &qh);
    {
        // The hole probe: DATA r = 0.2, below r_in.
        const double rho = data_probes[2][1] - f.chain.projection.rho0;
        const double uv[2] = {rho * cos(data_probes[2][0]), rho * sin(data_probes[2][0])};
        double hole[2] = {0};
        _polar_frame_uv_to_px(&f, uv, hole);
        AT(hole[0] >= f.plot.x + 2 && hole[1] >= f.plot.y + 2 &&
           hole[0] <= f.plot.x + f.plot.width - 2 && hole[1] <= f.plot.y + f.plot.height - 2);
        AT(_pg_region(&f, hole[0], hole[1], 2.0) == 0);
        DvzQueryResult r = {0};
        AT(_pg_query(&g, hole[0] - qx, hole[1] - qy, &r) == 0);
        log_info("polar query hole probe (%.1f, %.1f): hit %d", hole[0], hole[1], r.hit);
        AT(!r.hit);
    }
    const char* labels[4] = {"region", "region", "beyond the outer arc", "beside the sector"};
    for (uint32_t i = 0; i < 4; i++)
    {
        const double* px = probes_px[i];
        AT(px[0] >= f.plot.x + 2 && px[1] >= f.plot.y + 2 &&
           px[0] <= f.plot.x + f.plot.width - 2 && px[1] <= f.plot.y + f.plot.height - 2);
        AT(_pg_region(&f, px[0], px[1], 2.0) == (in[i] ? 1 : 0));
        DvzQueryResult r = {0};
        AT(_pg_query(&g, px[0] - qx, px[1] - qy, &r) == 0);
        log_info(
            "polar query probe %u %s (%.1f, %.1f): hit %d", i, labels[i], px[0], px[1], r.hit);
        AT(r.hit == in[i]);
    }

    // DPR 2: the same logical region is clipped.
    AT(dvz_view_resize_scaled(g.view, PG_POINT_SIDE / 2, PG_POINT_SIDE / 2, 2.0f) == DVZ_OK);
    AT(_pg_frame(&g, "polar_query_sector_dpr2") == 0);
    AT(_panel_polar_frame(g.panel, &f));
    AT(_pg_check(&g, &f, "dpr2", true, NULL) == 0);
    AT(dvz_view_resize_scaled(g.view, PG_POINT_SIDE, PG_POINT_SIDE, 1.0f) == DVZ_OK);

    // No stale clip: without the projection, the point covers the whole plot box.
    AT(dvz_panel_set_coord_transform(g.panel, NULL) == DVZ_OK);
    AT(_pg_frame(&g, "polar_query_cleared") == 0);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g.panel, &plot));
    uint32_t dark = 0;
    for (uint32_t y = (uint32_t)plot.y + 2; y + 2 < (uint32_t)(plot.y + plot.height); y++)
        for (uint32_t x = (uint32_t)plot.x + 2; x + 2 < (uint32_t)(plot.x + plot.width); x++)
            dark += g.rgba[4 * ((size_t)y * g.fw + x) + 1] < 120;
    log_info("polar cleared: %u unlit pixels in the plot box", dark);
    AT(dark == 0);
    _pg_free(&g);
    return 0;
}



/*************************************************************************************************/
/*  GPU: projected image sampling (P5; XA6, XA7, XA8) */
/*************************************************************************************************/

/* One image item (x0, x1) x (y0, y1) with an RGBA texture on the panel. */
static DvzVisual* _pg_image(
    PgGpu* g, double x0, double x1, double y0, double y1, const uint8_t* texels, uint32_t tw,
    uint32_t th, DvzImageSampling sampling)
{
    DvzVisual* v = dvz_image(g->scene, 0);
    vec3 position[1] = {{(float)x0, (float)y0, 0.0f}};
    vec2 extent[1] = {{(float)(x1 - x0), (float)(y1 - y0)}};
    vec2 anchor[1] = {{-1.0f, -1.0f}};
    if (v == NULL || dvz_visual_set_data(v, "position", position, 1) != DVZ_OK ||
        dvz_visual_set_data(v, "extent", extent, 1) != DVZ_OK ||
        dvz_visual_set_data(v, "anchor", anchor, 1) != DVZ_OK ||
        _scene_visual_set_texture_rgba8(v, texels, tw, th, (DvzSize)tw * th * 4) != DVZ_OK ||
        dvz_image_set_sampling(v, sampling) != DVZ_OK ||
        dvz_panel_add_visual(g->panel, v, NULL) != DVZ_OK)
        return NULL;
    return v;
}


/* Float64 texture coordinates (tx, ty) of a figure pixel for an image item; false outside. */
static bool _pg_image_tc(
    const PgGpu* g, double x0, double x1, double y0, double y1, double lx, double ly, double tc[2])
{
    double data[2] = {0};
    if (!dvz_panel_position_to_data(
            g->panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){lx, ly}, data))
        return false;
    // Read-out returns theta in [theta_min, theta_min + 2 pi): bring it to the item.
    double t = data[0];
    while (t < x0)
        t += 2 * PA_PI;
    while (t >= x0 + 2 * PA_PI)
        t -= 2 * PA_PI;
    tc[0] = (t - x0) / (x1 - x0);
    const DvzAxisScaleDesc* sc = _panel_axis_scale(g->panel, DVZ_DIM_Y);
    if (sc != NULL && sc->kind == DVZ_AXIS_SCALE_LOG)
        tc[1] = (log10(data[1]) - log10(y0)) / (log10(y1) - log10(y0));
    else
        tc[1] = (data[1] - y0) / (y1 - y0);
    return tc[0] >= 0.0 && tc[0] <= 1.0 && tc[1] >= 0.0 && tc[1] <= 1.0;
}


/*
 * XA6: HANNING on a partial sector (start edge) and on a full turn (seam) with a smooth periodic
 * texture matches the cosine interpolation of the texels everywhere the texture is upsampled,
 * including the start-edge and seam pixels where implicit derivatives jump.
 */
static int _pg_hanning_case(TstContext* suite, bool full, int* skipped)
{
    enum
    {
        TW = 64,
        TH = 8
    };
    static uint8_t tex[TW * TH * 4];
    for (uint32_t j = 0; j < TH; j++)
        for (uint32_t i = 0; i < TW; i++)
        {
            uint8_t* t = &tex[4 * (j * TW + i)];
            t[0] = (uint8_t)lround(255.0 * 0.5 * (1.0 - cos(2 * PA_PI * (i + 0.5) / TW)));
            t[1] = (uint8_t)lround(255.0 * (j + 0.5) / TH);
            t[2] = 0;
            t[3] = 255;
        }
    PgGpu g = {0};
    AT(_pg_scene(&g, false, 0.4, 1.0, PG_W) == 0);
    const double x0 = full ? 0.0 : 0.3, x1 = full ? 2 * PA_PI : 2.0, y0 = 0.6, y1 = 2.0;
    AT(_pg_image(&g, x0, x1, y0, y1, tex, TW, TH, DVZ_IMAGE_SAMPLING_HANNING) != NULL);
    const int ready = _pg_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        *skipped = 1;
        _pg_free(&g);
        return 0;
    }
    AT(_pg_frame(&g, full ? "polar_image_hanning_full" : "polar_image_hanning_sector") == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(g.panel, &f));
    uint32_t checked = 0, edge = 0, bad = 0;
    double worst = 0.0;
    for (uint32_t y = 0; y < g.fh; y++)
        for (uint32_t x = 0; x < g.fw; x++)
        {
            const double lx = x + 0.5, ly = y + 0.5;
            double tc[2] = {0};
            if (!_pg_image_tc(&g, x0, x1, y0, y1, lx, ly, tc))
                continue;
            // Stay 1.5 px inside the radial edges (clamped kernels) and, on a sector, the far
            // angular edge; the start edge and the seam are the pixels under test.
            double uv[2] = {0};
            _polar_frame_px_to_uv(&f, (const double[2]){lx, ly}, uv);
            const double rho_px = hypot(uv[0], uv[1]) * f.px_per_unit;
            const double ra = (y0 - f.chain.projection.rho0) * f.px_per_unit;
            const double rb = (y1 - f.chain.projection.rho0) * f.px_per_unit;
            if (rho_px < ra + 1.5 || rho_px > rb - 1.5)
                continue;
            if (!full && (1.0 - tc[0]) * (x1 - x0) * rho_px < 1.5)
                continue;
            // Reference: cosine (Hanning) interpolation between the two nearest texel centers.
            const double sx = tc[0] * TW - 0.5;
            const double fx = floor(sx);
            const double w1 = 0.5 - 0.5 * cos(PA_PI * (sx - fx)), w0 = 1.0 - w1;
            int32_t i0 = (int32_t)fx, i1 = i0 + 1;
            i0 = i0 < 0 ? 0 : (i0 > TW - 1 ? TW - 1 : i0);
            i1 = i1 < 0 ? 0 : (i1 > TW - 1 ? TW - 1 : i1);
            const double want = w0 * tex[4 * i0] + w1 * tex[4 * i1];
            const uint8_t* p = &g.rgba[4 * ((size_t)y * g.fw + x)];
            const double err = fabs((double)p[0] - want);
            const bool near_edge = tc[0] * (x1 - x0) * rho_px < 2.0 ||
                                   (full && (1.0 - tc[0]) * (x1 - x0) * rho_px < 2.0);
            edge += near_edge;
            checked++;
            worst = fmax(worst, err);
            if (err > 6.0)
            {
                if (bad < 6)
                    log_warn(
                        "hanning %s: pixel (%u, %u) R %u, reference %.1f (tx %.4f)",
                        full ? "full" : "sector", x, y, p[0], want, tc[0]);
                bad++;
            }
        }
    log_info(
        "polar hanning %s: %u pixels (%u at the start edge or seam), worst |dR| %.2f, %u above 6",
        full ? "full turn" : "sector", checked, edge, worst, bad);
    AT(checked > 2000 && edge > 20);
    AT(bad == 0);
    _pg_free(&g);
    return 0;
}


/*
 * XA7 and XA8: NEAREST rows of a 1 x 4096 log-radius image over [1e6, 1.001e6], and columns of a
 * 4096 x 1 full-turn image, against the float64 reference: the sampled texel lies within
 * `bound` texels of the reference position at every pixel with rho >= 1e-3 rho_max.
 */
/* Fragment position precision allowed by the image precision check (device pixels). */
#define PG_POS_EPS_PX 1e-3


static int _pg_precision_case(TstContext* suite, bool log_r, double* out_worst, int* skipped)
{
    const uint32_t n = 4096;
    uint8_t* tex = (uint8_t*)dvz_calloc(n * 4, 1);
    ANN(tex);
    for (uint32_t i = 0; i < n; i++)
    {
        tex[4 * i + 0] = (uint8_t)(4 * (i % 64));
        tex[4 * i + 1] = (uint8_t)(4 * (i / 64));
        tex[4 * i + 2] = 0;
        tex[4 * i + 3] = 255;
    }
    PgGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, PG_W, PG_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 255, 255)) == DVZ_OK);
    const double y0 = log_r ? 1e6 : 0.0, y1 = log_r ? 1.001e6 : 1.0;
    AT(_pa_view(g.panel, 0.0, 2 * PA_PI, y0, y1) == 0);
    if (log_r)
    {
        DvzAxisScaleDesc log = dvz_axis_scale_desc();
        log.kind = DVZ_AXIS_SCALE_LOG;
        AT(dvz_panel_set_scale(g.panel, DVZ_DIM_Y, &log) == DVZ_OK);
    }
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, log_r ? 1e6 : NAN);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    AT(_pg_image(
           &g, 0.0, 2 * PA_PI, y0, y1, tex, log_r ? 1 : n, log_r ? n : 1,
           DVZ_IMAGE_SAMPLING_NEAREST) != NULL);
    dvz_free(tex);
    const int ready = _pg_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        *skipped = 1;
        _pg_free(&g);
        return 0;
    }
    AT(_pg_frame(&g, log_r ? "polar_image_log_rows" : "polar_image_turn_columns") == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(g.panel, &f));
    double worst = 0.0, worst_excess = 0.0, max_density = 0.0;
    uint32_t checked = 0;
    for (uint32_t y = 0; y < g.fh; y++)
        for (uint32_t x = 0; x < g.fw; x++)
        {
            const double lx = x + 0.5, ly = y + 0.5;
            double tc[2] = {0};
            if (!_pg_image_tc(&g, 0.0, 2 * PA_PI, y0, y1, lx, ly, tc))
                continue;
            double uv[2] = {0};
            _polar_frame_px_to_uv(&f, (const double[2]){lx, ly}, uv);
            if (hypot(uv[0], uv[1]) < 1e-3 * f.rho_max ||
                hypot(uv[0], uv[1]) > f.rho_view - 2.0 / f.px_per_unit)
                continue;
            const uint8_t* p = &g.rgba[4 * ((size_t)y * g.fw + x)];
            if (p[2] > 128)
                continue; // background
            const int32_t idx = (int32_t)lround(p[0] / 4.0) + 64 * (int32_t)lround(p[1] / 4.0);
            const double ref = (log_r ? tc[1] : tc[0]) * n;
            // Distance from the reference position to the sampled texel's interval.
            const double err = ref < idx ? idx - ref : (ref > idx + 1 ? ref - (idx + 1) : 0.0);
            // On a full turn, the seam wraps column 0 next to column n - 1.
            const double err_wrap =
                log_r ? err : fmin(err, fabs(fmod(err + n / 2.0, (double)n) - n / 2.0));
            worst = fmax(worst, err_wrap);
            // Texels per device pixel here: rows across the radius, columns along the arc. A
            // fragment position known to PG_POS_EPS_PX adds that many pixels of texels.
            const double rho_px = hypot(uv[0], uv[1]) * f.px_per_unit;
            const double density =
                log_r ? n / (f.rho_view * f.px_per_unit) : n / (2 * PA_PI * rho_px);
            worst_excess = fmax(worst_excess, err_wrap - PG_POS_EPS_PX * density);
            max_density = fmax(max_density, density);
            checked++;
        }
    log_info(
        "polar image %s: %u pixels, worst distance to the sampled texel %.3f texel (up to %.1f "
        "texels per pixel); minus %.0e px of position: %.3f texel",
        log_r ? "log radius [1e6, 1.001e6], 4096 rows" : "full turn, 4096 columns", checked, worst,
        max_density, PG_POS_EPS_PX, worst_excess);
    AT(checked > 10000);
    *out_worst = worst_excess;
    _pg_free(&g);
    return 0;
}


static int test_polar_gpu_image_sampling(TstContext* suite, const TstCase* item)
{
    (void)item;
    int skipped = 0;
    AT(_pg_hanning_case(suite, false, &skipped) == 0);
    if (skipped)
        return 0;
    AT(_pg_hanning_case(suite, true, &skipped) == 0);
    double worst_log = 0.0, worst_turn = 0.0;
    AT(_pg_precision_case(suite, true, &worst_log, &skipped) == 0);
    AT(_pg_precision_case(suite, false, &worst_turn, &skipped) == 0);
    // F4 on this device: within half a texel of the float64 reference, plus the texels covered
    // by PG_POS_EPS_PX of fragment position where several texels share one pixel (XA8).
    AT(worst_log <= 0.5);
    AT(worst_turn <= 0.5);
    return 0;
}



/*************************************************************************************************/
/*  GPU: DATA-interpolated polar bars (XA4), dashed rings, gesture frames (P4) */
/*************************************************************************************************/

/* Distance margin of the bar oracle: tessellation tolerance plus the rasterizer subpixel step. */
#define PF_MARGIN (DVZ_COORD_TESS_TOLERANCE_PX + 1.0 / 64.0)


/*
 * Signed distance (logical px, positive inside) of a point to the drawn bars, from the plot
 * rectangle alone: the pole is the plot centre, rho = 1 lies at zoom * radius, the spine clips at
 * radius. Distances outside are lower bounds.
 */
static double _pf_signed(const PaOracle* o, double zoom, double x, double y)
{
    const double dx = x - o->pole[0], dy = o->pole[1] - y;
    const double rho = hypot(dx, dy);
    const double Rz = o->radius * zoom;
    const double theta = (atan2(dy, dx) - o->offset) / o->dir;
    const double r = rho / Rz;
    double best_in = -INFINITY, best_out = INFINITY;
    for (uint32_t b = 0; b < PA_BARS; b++)
    {
        const double t0 = b * 2 * PA_PI / PA_BARS + 0.05, t1 = t0 + 0.6;
        const double h = 0.35 + 0.08 * b;
        const double t = t0 + fmod(fmod(theta - t0, 2 * PA_PI) + 2 * PA_PI, 2 * PA_PI);
        if (t <= t1)
        {
            if (r <= h)
                best_in = fmax(
                    best_in, fmin(Rz * h - rho, rho * sin(fmin(fmin(t - t0, t1 - t), PA_PI / 2))));
            else
                best_out = fmin(best_out, rho - Rz * h);
        }
        else
        {
            const double a = fmin(t - t1, t0 + 2 * PA_PI - t);
            best_out = fmin(best_out, rho * sin(fmin(a, PA_PI / 2)));
        }
    }
    const double spine = o->radius - rho;
    if (best_in > -INFINITY)
        return spine > 0 ? fmin(best_in, spine) : spine;
    return -fmax(best_out == INFINITY ? 0.0 : best_out, -spine);
}


/* Compare a capture with the bar oracle; pixels within PF_MARGIN of an edge are skipped. */
static int _pf_check(const PgGpu* g, const PaOracle* o, double zoom, const char* label)
{
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(g->panel, &plot));
    float px0 = 0, py0 = 0, pw = 0, ph = 0;
    _scene_panel_pixel_rect(g->panel, &px0, &py0, &pw, &ph);
    plot.x += px0;
    plot.y += py0;
    const double s = (double)g->fw / (double)g->figure->width;
    uint64_t checked = 0, near = 0, wrong = 0;
    double worst = 0.0;
    for (uint32_t y = 0; y < g->fh; y++)
        for (uint32_t x = 0; x < g->fw; x++)
        {
            const double lx = (x + 0.5) / s, ly = (y + 0.5) / s;
            if (lx < plot.x + 1 || ly < plot.y + 1 || lx > plot.x + plot.width - 1 ||
                ly > plot.y + plot.height - 1)
                continue;
            const double d = _pf_signed(o, zoom, lx, ly) * s; // physical px
            if (fabs(d) <= PF_MARGIN)
                continue;
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + x)];
            const bool lit = p[0] > 127;
            checked++;
            near += fabs(d) < 1.5;
            if (lit != (d > 0))
            {
                wrong++;
                worst = fmax(worst, fabs(d));
            }
        }
    log_info(
        "polar fill %s: %" PRIu64 " pixels checked (%" PRIu64
        " within 1.5 px of an edge), %" PRIu64 " misclassified beyond %.3f px (worst %.3f px)",
        label, checked, near, wrong, PF_MARGIN, worst);
    AT(near > 100);
    AT(wrong == 0);
    return 0;
}


static int test_polar_gpu_fill_wedges(TstContext* suite, const TstCase* item)
{
    (void)item;
    PgGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, PG_W, PG_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_pa_view(g.panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.3, -1.0, NAN);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    DvzController* controller = dvz_panzoom(g.scene, NULL);
    AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);

    vec3 pos[6 * PA_BARS];
    DvzColor color[6 * PA_BARS];
    const uint32_t n = _pa_bars(pos, color, 0.0);
    for (uint32_t i = 0; i < n; i++)
        color[i] = dvz_color_rgba(255, 255, 255, 255);
    DvzVisual* bars = dvz_primitive(g.scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    AT(dvz_visual_set_data(bars, "position", pos, n) == DVZ_OK);
    AT(dvz_visual_set_data(bars, "color", color, n) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(bars, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc desc = dvz_visual_attach_desc();
    desc.interpolation = DVZ_COORD_INTERPOLATION_DATA;
    AT(dvz_panel_add_visual(g.panel, bars, &desc) == DVZ_OK);
    const int app = _pg_app(suite, &g);
    AT(app >= 0);
    if (app == 0)
    {
        _pg_free(&g);
        return 0;
    }

    PaOracle o = {.offset = 0.3, .dir = -1.0, .r_lo = 0.0, .r_hi = 1.0};
    const double zooms[3] = {1.0, 1.9, 3.9};
    for (uint32_t k = 0; k < 3; k++)
    {
        AT(dvz_panzoom_zoom(pz, (vec2){(float)zooms[k], (float)zooms[k]}) == DVZ_OK);
        char shot[64];
        dvz_snprintf(shot, sizeof(shot), "polar_fill_zoom%u", k);
        AT(_pg_frame(&g, shot) == 0);
        _pa_oracle(g.panel, &o);
        DvzCoordAttachState st = {.struct_size = sizeof(st)};
        AT(dvz_panel_visual_coord_state(g.panel, bars, &st));
        log_info(
            "polar fill zoom %.1f: bucket %d, %" PRIu64 " derived vertices", zooms[k], st.bucket,
            st.derived_vertices);
        AT(st.status == DVZ_COORD_ATTACH_DRAWN);
        char label[32];
        dvz_snprintf(label, sizeof(label), "zoom %.1f", zooms[k]);
        AT(_pf_check(&g, &o, zooms[k], label) == 0);
    }

    // Item queries return the source triangle of the bar under the pointer; outside, a miss.
    AT(dvz_panzoom_zoom(pz, (vec2){1.0f, 1.0f}) == DVZ_OK);
    AT(_pg_frame(&g, NULL) == 0);
    _pa_oracle(g.panel, &o);
    const uint32_t bar = 3;
    const double tm = bar * 2 * PA_PI / PA_BARS + 0.35, h = 0.35 + 0.08 * bar;
    const double probe_r[3] = {0.5 * h, h - 3.0 / o.radius, h + 3.0 / o.radius};
    for (uint32_t i = 0; i < 3; i++)
    {
        double px[2] = {0};
        _pa_oracle_px(&o, tm, probe_r[i], px);
        float qx = 0, qy = 0, qw = 0, qh = 0;
        _scene_panel_pixel_rect(g.panel, &qx, &qy, &qw, &qh);
        DvzQueryResult r = {0};
        AT(_pg_query(&g, px[0] - qx, px[1] - qy, &r) == 0);
        log_info(
            "polar fill query r=%.4f (%.1f, %.1f): status %d, hit %d, item %" PRIu64, probe_r[i],
            px[0], px[1], (int)r.status, r.hit, r.raw_id);
        AT(r.hit == (i < 2));
        if (i < 2)
            AT(r.raw_id / 2 == bar);
    }

    // Wide aspect and DPR 2: the same oracle, from the new plot rectangle.
    AT(dvz_view_resize(g.view, 480, 260) == DVZ_OK);
    AT(_pg_frame(&g, "polar_fill_wide") == 0);
    _pa_oracle(g.panel, &o);
    AT(_pf_check(&g, &o, 1.0, "wide 480x260") == 0);
    AT(dvz_view_resize_scaled(g.view, 200, 300, 2.0f) == DVZ_OK);
    AT(_pg_frame(&g, "polar_fill_tall_dpr2") == 0);
    _pa_oracle(g.panel, &o);
    AT(_pf_check(&g, &o, 1.0, "tall 200x300 dpr2") == 0);
    _pg_free(&g);
    return 0;
}


/* Mean dash period (logical px) along a circle of the capture, from the starts of lit runs. */
static double _pf_dash_period(const PgGpu* g, const double pole[2], double radius, uint32_t* runs)
{
    const double s = (double)g->fw / (double)g->figure->width;
    const double step = 0.1;
    const uint32_t count = (uint32_t)(2 * PA_PI * radius / step);
    double first = -1, last = -1;
    uint32_t n = 0;
    bool prev = true; // start inside a run: the first run is partial
    for (uint32_t i = 0; i < count; i++)
    {
        // The brightest pixel across the 1.5 px stroke: one truncated pixel can split a dash.
        const double a = i * step / radius;
        bool lit = false;
        for (int j = -4; j <= 4 && !lit; j++)
        {
            const double rr = radius + 0.3 * j;
            const double x = (pole[0] + rr * cos(a)) * s, y = (pole[1] - rr * sin(a)) * s;
            if (x < 0 || y < 0 || (uint32_t)x >= g->fw || (uint32_t)y >= g->fh)
                continue;
            lit = g->rgba[4 * ((size_t)(uint32_t)y * g->fw + (uint32_t)x)] > 127;
        }
        if (lit && !prev)
        {
            if (first < 0)
                first = i * step;
            last = i * step;
            n++;
        }
        prev = lit;
    }
    *runs = n;
    return n > 1 ? (last - first) / (n - 1) : 0.0;
}


static int test_polar_gpu_dashed_rings(TstContext* suite, const TstCase* item)
{
    (void)item;
    PgGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, PG_W, PG_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_pa_view(g.panel, 0.0, 2 * PA_PI, 0.0, 1.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    DvzPolarAxes* axes = dvz_panel_polar_axes(g.panel);
    AT(axes != NULL);
    AT(dvz_polar_axes_set_grid(axes, DVZ_DIM_X, false) == DVZ_OK);
    DvzAxisStyle style = dvz_axis_style();
    memcpy(style.grid_color, (uint8_t[4]){255, 255, 255, 255}, 4);
    style.grid_width = 1.5f;
    style.grid_dash.count = 2;
    style.grid_dash.pattern_px[0] = 6.0f;
    style.grid_dash.pattern_px[1] = 4.0f;
    style.show_spine = false;
    style.show_tick_labels = false;
    AT(dvz_polar_axes_set_style(axes, DVZ_DIM_Y, &style) == DVZ_OK);
    DvzController* controller = dvz_panzoom(g.scene, NULL);
    AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    const int app = _pg_app(suite, &g);
    AT(app >= 0);
    if (app == 0)
    {
        _pg_free(&g);
        return 0;
    }

    const double zooms[3] = {1.0, 1.9, 3.9};
    for (uint32_t k = 0; k < 3; k++)
    {
        AT(dvz_panzoom_zoom(pz, (vec2){(float)zooms[k], (float)zooms[k]}) == DVZ_OK);
        char shot[64];
        dvz_snprintf(shot, sizeof(shot), "polar_dashed_rings_zoom%u", k);
        AT(_pg_frame(&g, shot) == 0);
        AT(_pg_frame(&g, shot) == 0); // the guides settle after one layout frame
        PaOracle o = {0};
        _pa_oracle(g.panel, &o);
        DvzVisual* guides[3] = {axes->rays, axes->rings, axes->spine};
        for (uint32_t v = 0; v < 3; v++)
        {
            DvzCoordAttachState cs = {.struct_size = sizeof(cs)};
            const bool known =
                guides[v] != NULL && dvz_panel_visual_coord_state(g.panel, guides[v], &cs);
            log_info(
                "dashed rings guide %u: known %d status %d rows %" PRIu64 " derived %" PRIu64
                " hidden %u",
                v, known, (int)cs.status, cs.source_rows, cs.derived_vertices, cs.hidden_items);
        }
        // The ring of largest pixel radius inside the plot circle.
        const DvzPolarTicks* rt = &axes->ticks[1];
        double ring = 0, value = 0;
        for (uint32_t i = 0; i < rt->count; i++)
        {
            const double px = o.radius * zooms[k] * rt->values[i];
            if (px < o.radius - 4 && px > ring)
            {
                ring = px;
                value = rt->values[i];
            }
        }
        AT(ring > 40);
        uint32_t runs = 0;
        const double period = _pf_dash_period(&g, o.pole, ring, &runs);
        log_info(
            "dashed ring zoom %.1f: pole (%.2f, %.2f), ring r=%g at %.1f px, %u dashes, period "
            "%.3f px (pattern 10)",
            zooms[k], o.pole[0], o.pole[1], value, ring, runs, period);
        AT(runs > 10);
        AT(fabs(period - 10.0) < 0.25);
    }
    _pg_free(&g);
    return 0;
}


static uint32_t
_pf_ink(const PgGpu* g, const double c[2], const double size[2], const uint8_t bg[3]);


/* XF1: a DATA path over its tessellation budget, beside drawn visuals of the same panel. */
static int _pg_budget_case(
    TstContext* suite, uint32_t controls, bool huge_data, bool source, bool* skipped)
{
    PgGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, PG_W, PG_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_pa_view(g.panel, 0.0, 2 * PA_PI, 0.0, 10.0) == 0);
    DvzCoordTransformDesc polar = _pa_polar(0.0, 1.0, NAN);
    AT(dvz_panel_set_coord_transform(g.panel, &polar) == DVZ_OK);
    if (source)
        AT(dvz_panel_set_paint_order(g.panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    const DvzColor blue = dvz_color_rgba(0, 0, 255, 255);
    const DvzColor green = dvz_color_rgba(0, 255, 0, 255);
    // controls 3: a PA1-refused splat instead of the budget path, beside markers.
    const bool splat = controls == 3;
    DvzVisual* huge = splat ? dvz_splat(g.scene, 0) : dvz_path(g.scene, 0);
    const vec3 hp[2] = {{0.0f, 3.0f, 0}, {splat ? 3.0f : 2.0e5f, 3.0f, 0}};
    const DvzColor hc[2] = {blue, blue};
    const float hw[2] = {1.0f, 1.0f};
    const vec2 sigma[2] = {{6, 6}, {6, 6}};
    AT(dvz_visual_set_data(huge, "position", hp, 2) == DVZ_OK);
    AT(dvz_visual_set_data(huge, "color", hc, 2) == DVZ_OK);
    if (splat)
    {
        AT(dvz_visual_set_data(huge, "sigma", sigma, 2) == DVZ_OK);
        AT(dvz_visual_set_data(huge, "angle", hw, 2) == DVZ_OK);
    }
    else
        AT(dvz_visual_set_data(huge, "line_width", hw, 2) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(huge, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.interpolation = huge_data ? DVZ_COORD_INTERPOLATION_DATA : DVZ_COORD_INTERPOLATION_CHORD;
    AT(dvz_panel_add_visual(g.panel, huge, &attach) == DVZ_OK);
    DvzVisual* control = NULL;
    attach.interpolation = DVZ_COORD_INTERPOLATION_CHORD;
    if (controls == 1 || controls == 3)
    {
        // Markers at (0, 8): right of the pole.
        control = dvz_marker(g.scene, 0);
        const vec3 mp[1] = {{0.0f, 8.0f, 0}};
        const float d[1] = {24.0f};
        const uint32_t symbol[1] = {DVZ_SYMBOL_SQUARE};
        const float angle[1] = {0.0f};
        AT(dvz_visual_set_data(control, "position", mp, 1) == DVZ_OK);
        AT(dvz_visual_set_data(control, "diameter_px", d, 1) == DVZ_OK);
        AT(dvz_visual_set_data(control, "angle", angle, 1) == DVZ_OK);
        AT(dvz_visual_set_data(control, "symbol", symbol, 1) == DVZ_OK);
        AT(dvz_visual_set_data(control, "color", &green, 1) == DVZ_OK);
    }
    else if (controls == 2)
    {
        // A CHORD ring at r = 8.
        control = dvz_path(g.scene, 0);
        enum
        {
            N = 65
        };
        vec3 rp[N];
        DvzColor rc[N];
        float rw[N];
        for (uint32_t i = 0; i < N; i++)
        {
            rp[i][0] = (float)(2 * PA_PI * i / (N - 1));
            rp[i][1] = 8.0f;
            rp[i][2] = 0;
            rc[i] = green;
            rw[i] = 6.0f;
        }
        AT(dvz_visual_set_data(control, "position", rp, N) == DVZ_OK);
        AT(dvz_visual_set_data(control, "color", rc, N) == DVZ_OK);
        AT(dvz_visual_set_data(control, "line_width", rw, N) == DVZ_OK);
    }
    if (control != NULL)
        AT(dvz_panel_add_visual(g.panel, control, &attach) == DVZ_OK);
    const int app = _pg_app(suite, &g);
    AT(app >= 0);
    if (app == 0)
    {
        *skipped = true;
        _pg_free(&g);
        return 0;
    }
    char shot[64];
    dvz_snprintf(
        shot, sizeof(shot), "polar_budget_c%u_%s%s", controls, huge_data ? "data" : "chord",
        source ? "_source" : "");
    if (_pg_frame(&g, shot) != 0)
    {
        log_error(
            "XF1 budget case controls %u %s%s: frame failed", controls,
            huge_data ? "DATA" : "CHORD", source ? " SOURCE" : "");
        _pg_free(&g);
        return -1;
    }
    DvzCoordAttachState hs = {.struct_size = sizeof(hs)};
    AT(dvz_panel_visual_coord_state(g.panel, huge, &hs));
    DvzQueryRequest request = dvz_query_request();
    const bool routed = _dvz_scene_query_family_ops_for_attach(g.panel, huge, NULL, &request);
    // Green at (0, 8): the control is drawn.
    double at[2] = {0};
    AT(dvz_panel_data_to_position(
        g.panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){0.0, 8.0}, at));
    const uint8_t bg[3] = {0, 0, 0};
    const uint32_t ink = _pf_ink(&g, at, (const double[2]){8.0, 8.0}, bg);
    log_info(
        "XF1 budget case controls %u %s%s: huge status %u (vertices %" PRIu64 "), query routed "
        "%d, control ink %u",
        controls, huge_data ? "DATA" : "CHORD", source ? " SOURCE" : "", hs.status,
        hs.derived_vertices, routed, ink);
    if (splat)
    {
        AT(hs.status == DVZ_COORD_ATTACH_UNSUPPORTED);
        AT(!routed);
    }
    else if (huge_data)
    {
        AT(hs.status == DVZ_COORD_ATTACH_BUDGET_EXCEEDED);
        AT(!routed);
    }
    else
        AT(hs.status == DVZ_COORD_ATTACH_DRAWN);
    if (control != NULL)
    {
        DvzCoordAttachState cs = {.struct_size = sizeof(cs)};
        AT(dvz_panel_visual_coord_state(g.panel, control, &cs));
        AT(cs.status == DVZ_COORD_ATTACH_DRAWN);
        AT(ink > 20);
    }
    _pg_free(&g);
    return 0;
}


static int test_polar_gpu_budget_beside_drawn(TstContext* suite, const TstCase* item)
{
    (void)item;
    bool skipped = false;
    AT(_pg_budget_case(suite, 0, true, false, &skipped) == 0);
    if (skipped)
        return 0;
    // Default and SOURCE paint order: alone, beside markers, beside a CHORD ring, and the
    // CHORD-interpolated control that stays under the budget.
    int failed = 0;
    for (uint32_t source = 0; source < 2; source++)
    {
        if (source)
            failed += _pg_budget_case(suite, 0, true, true, &skipped) != 0;
        failed += _pg_budget_case(suite, 1, true, source, &skipped) != 0;
        failed += _pg_budget_case(suite, 2, true, source, &skipped) != 0;
        failed += _pg_budget_case(suite, 1, false, source, &skipped) != 0;
        failed += _pg_budget_case(suite, 3, true, source, &skipped) != 0;
    }
    AT(failed == 0);
    return 0;
}


/* Count non-background pixels in a logical box (centre, size) of the capture. */
static uint32_t
_pf_ink(const PgGpu* g, const double c[2], const double size[2], const uint8_t bg[3])
{
    const double s = (double)g->fw / (double)g->figure->width;
    uint32_t ink = 0;
    for (double y = c[1] - 0.5 * size[1]; y < c[1] + 0.5 * size[1]; y += 1.0 / s)
        for (double x = c[0] - 0.5 * size[0]; x < c[0] + 0.5 * size[0]; x += 1.0 / s)
        {
            const uint32_t xi = (uint32_t)(x * s), yi = (uint32_t)(y * s);
            if (x < 0 || y < 0 || xi >= g->fw || yi >= g->fh)
                continue;
            const uint8_t* p = &g->rgba[4 * ((size_t)yi * g->fw + xi)];
            ink += abs(p[0] - bg[0]) + abs(p[1] - bg[1]) + abs(p[2] - bg[2]) > 90;
        }
    return ink;
}


static int test_polar_gpu_gesture_frames(TstContext* suite, const TstCase* item)
{
    (void)item;
    PaNav n = {0};
    AT(_pa_nav_ex(&n, 0.0, 2 * PA_PI, 0.0, 1.0, false, false) == 0);
    // The default labels are light: a black background gives them full contrast.
    const uint8_t bg[3] = {0, 0, 0};
    AT(dvz_panel_set_background_color(n.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    PgGpu g = {.scene = n.scene, .figure = n.figure, .panel = n.panel};
    const int app = _pg_app(suite, &g);
    AT(app >= 0);
    if (app == 0)
    {
        (void)dvz_panel_connect_input(n.panel, NULL);
        dvz_input_router_destroy(n.router);
        _pg_free(&g);
        return 0;
    }
    // The figure is 400 x 400; render it at that size. The view connects the panel to its own
    // router: drive the gestures through the test router instead.
    AT(dvz_view_resize(g.view, 400, 400) == DVZ_OK);
    AT(dvz_panel_connect_input(n.panel, n.router) == DVZ_OK);
    AT(_pg_frame(&g, "polar_gesture_start") == 0);
    double old_center[8][2];
    for (uint32_t i = 0; i < 8; i++)
        memcpy(old_center[i], n.axes->label_center[0][i], sizeof(old_center[i]));

    // A 30 degree rotation drag over 30 rendered frames.
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));
    double press[2] = {0}, pos[2] = {0};
    _pa_screen_px(&f, 120.0, 0.6, press);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_LEFT, press, press, 0);
    const uint64_t builds = _coord_tessellation_build_count();
    for (uint32_t i = 1; i <= 30; i++)
    {
        _pa_screen_px(&f, 120.0 + i, 0.6, pos);
        _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
        AT(_pg_frame(&g, i == 15 ? "polar_gesture_mid" : NULL) == 0);
    }
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    AT(_pg_frame(&g, "polar_gesture_rotated") == 0);
    AT(_pg_frame(&g, NULL) == 0);
    const uint64_t rebuilds = _coord_tessellation_build_count() - builds;
    // Every angle label moved with the 30 degree offset: ink at the new boxes, little at the old.
    uint32_t moved = 0;
    for (uint32_t i = 0; i < n.axes->ticks[0].count && i < 8; i++)
    {
        const uint32_t ink_new =
            _pf_ink(&g, n.axes->label_center[0][i], n.axes->label_size[0][i], bg);
        const uint32_t ink_old = _pf_ink(&g, old_center[i], n.axes->label_size[0][i], bg);
        log_debug(
            "gesture label %u: capture %ux%u figure %.0f, size %.1fx%.1f, new (%.1f, %.1f) ink "
            "%u, old (%.1f, %.1f) ink %u",
            i, g.fw, g.fh, (double)g.figure->width, n.axes->label_size[0][i][0],
            n.axes->label_size[0][i][1], n.axes->label_center[0][i][0],
            n.axes->label_center[0][i][1], ink_new, old_center[i][0], old_center[i][1], ink_old);
        // The spine may cross an old box: a few stroke pixels, far below a label's ink.
        moved += ink_new > 20 && 4 * ink_old < ink_new;
    }
    log_info(
        "gesture frames: offset %.4f rad, %u of %u angle labels moved, %" PRIu64
        " re-tessellations",
        n.panel->coord_transform.params[0], moved, n.axes->ticks[0].count, rebuilds);
    AT(fabs(n.panel->coord_transform.params[0] - PA_PI / 6) < 1e-3);
    AT(moved == n.axes->ticks[0].count);
    AT(rebuilds == 0);

    // Radius-label drag to 60 degrees: the labels are drawn along the new ray.
    AT(_panel_polar_frame(n.panel, &f));
    const double screen = 22.5 + 30.0; // the ray rotates with the offset
    _pa_screen_px(&f, screen + 1.0, 0.5, press);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_BUTTON_LEFT, press, press, 0);
    AT(n.axes->drag == DVZ_POLAR_DRAG_RLABEL);
    _pa_screen_px(&f, screen + 38.5, 0.5, pos);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    _pa_ptr(&n, DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_BUTTON_LEFT, pos, press, 0);
    AT(_pg_frame(&g, "polar_gesture_rlabel") == 0);
    AT(_pg_frame(&g, NULL) == 0);
    uint32_t inked = 0;
    for (uint32_t i = 0; i < n.axes->ticks[1].count; i++)
        inked += _pf_ink(&g, n.axes->label_center[1][i], n.axes->label_size[1][i], bg) > 4;
    log_info(
        "gesture rlabel: angle %.3f deg, %u of %u radius labels inked",
        n.axes->rlabel_angle * 180 / PA_PI, inked, n.axes->ticks[1].count);
    AT(fabs(n.axes->rlabel_angle * 180 / PA_PI - 60.0) < 1e-3);
    AT(inked == n.axes->ticks[1].count);

    // Unsubscribe the panel from the test router before the router and the app go away.
    AT(dvz_panel_connect_input(n.panel, NULL) == DVZ_OK);
    dvz_input_router_destroy(n.router);
    n.router = NULL;
    _pg_free(&g);
    return 0;
}


/*************************************************************************************************/
/*  GPU: DPR 2 gestures, queries and visible pixels (PA9) */
/*************************************************************************************************/

/* Magenta marker ink in a 5 x 5 physical block around a figure logical pixel. */
static uint32_t _pg_magenta_at(const PgGpu* g, const double fig[2])
{
    const double s = (double)g->fw / (double)g->figure->width;
    const int cx = (int)floor(fig[0] * s), cy = (int)floor(fig[1] * s);
    uint32_t ink = 0;
    for (int y = cy - 2; y <= cy + 2; y++)
        for (int x = cx - 2; x <= cx + 2; x++)
        {
            if (x < 0 || y < 0 || (uint32_t)x >= g->fw || (uint32_t)y >= g->fh)
                continue;
            const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + (uint32_t)x)];
            ink += p[0] > 150 && p[2] > 150 && p[1] < 100;
        }
    return ink;
}


/* The marker at DATA (theta, r) is drawn at its figure pixel and the query there hits it; the
 * diametrically opposite pixel shows no marker and misses. */
static int _pg_dpr_probe(PgGpu* g, const double data[2], const char* label, double out_px[2])
{
    double px[2] = {0}, back[2] = {0}, opp[2] = {0};
    AT(dvz_panel_data_to_position(g->panel, DVZ_PANEL_COORD_FIGURE_PX, data, px));
    AT(dvz_panel_data_to_position(
        g->panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){data[0] + PA_PI, data[1]}, opp));
    AT(dvz_panel_position_to_data(g->panel, DVZ_PANEL_COORD_FIGURE_PX, px, back));
    double dt = back[0] - data[0];
    dt -= 2 * PA_PI * round(dt / (2 * PA_PI));
    float qx = 0, qy = 0, qw = 0, qh = 0;
    _scene_panel_pixel_rect(g->panel, &qx, &qy, &qw, &qh);
    DvzQueryResult hit = {0}, miss = {0};
    AT(_pg_query(g, px[0] - qx, px[1] - qy, &hit) == 0);
    AT(_pg_query(g, opp[0] - qx, opp[1] - qy, &miss) == 0);
    const uint32_t ink = _pg_magenta_at(g, px), ink_opp = _pg_magenta_at(g, opp);
    log_info(
        "polar dpr2 %s: capture %ux%u, marker (%.1f, %.1f) ink %u query %d, opposite (%.1f, "
        "%.1f) ink %u query %d, round trip %.2e",
        label, g->fw, g->fh, px[0], px[1], ink, hit.hit, opp[0], opp[1], ink_opp, miss.hit,
        fmax(fabs(dt), fabs(back[1] - data[1])));
    AT(fabs(dt) < 1e-6 && fabs(back[1] - data[1]) < 1e-6);
    AT(ink == 25 && ink_opp == 0);
    AT(hit.hit && !miss.hit);
    if (out_px != NULL)
        memcpy(out_px, px, 2 * sizeof(double));
    return 0;
}


static void _pg_host_ptr(PgGpu* g, DvzPointerEventType type, const double px[2], bool left)
{
    // Hosted events in logical window coordinates (the figure is the 400 x 400 logical window).
    (void)dvz_view_emit_pointer(
        g->view, type, (float)px[0], (float)px[1], 400.0f, 400.0f,
        left ? DVZ_POINTER_BUTTON_LEFT : DVZ_POINTER_BUTTON_NONE, 0);
}


static int test_polar_gpu_gesture_dpr2(TstContext* suite, const TstCase* item)
{
    (void)item;
    PaNav n = {0};
    AT(_pa_nav_ex(&n, 0.0, 2 * PA_PI, 0.0, 1.0, false, false) == 0);
    const uint8_t bg[3] = {0, 0, 0};
    AT(dvz_panel_set_background_color(n.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    // A queryable magenta marker away from the green spiral.
    DvzVisual* marker = dvz_point(n.scene, 0);
    const double mdata[2] = {PA_PI / 4, 0.6};
    vec3 mpos[1] = {{(float)mdata[0], (float)mdata[1], 0}};
    const float msize[1] = {16.0f};
    const DvzColor magenta = dvz_color_rgba(255, 0, 255, 255);
    AT(dvz_visual_set_data(marker, "position", mpos, 1) == DVZ_OK);
    AT(dvz_visual_set_data(marker, "size", msize, 1) == DVZ_OK);
    AT(dvz_visual_set_data(marker, "color", &magenta, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(n.panel, marker, NULL) == DVZ_OK);
    // The view connects the panel to its own router; the hosted events go through it.
    AT(dvz_panel_connect_input(n.panel, NULL) == DVZ_OK);
    dvz_input_router_destroy(n.router);
    n.router = NULL;
    PgGpu g = {.scene = n.scene, .figure = n.figure, .panel = n.panel};
    const int app = _pg_app(suite, &g);
    AT(app >= 0);
    if (app == 0)
    {
        _pg_free(&g);
        return 0;
    }
    AT(dvz_panel_connect_input(n.panel, dvz_canvas_input(dvz_view_canvas(g.view))) == DVZ_OK);
    AT(dvz_view_resize_scaled(g.view, 400, 400, 2.0f) == DVZ_OK);
    AT(_pg_frame(&g, "polar_dpr2_start") == 0);
    AT(g.fw == 800 && g.fh == 800 && g.figure->width == 400 && g.figure->height == 400);
    double m0[2] = {0};
    AT(_pg_dpr_probe(&g, mdata, "start", m0) == 0);
    {
        // Control: reading the capture as if physical were logical pixels misses the marker.
        uint32_t ink = 0;
        for (int y = (int)m0[1] - 2; y <= (int)m0[1] + 2; y++)
            for (int x = (int)m0[0] - 2; x <= (int)m0[0] + 2; x++)
            {
                const uint8_t* p = &g.rgba[4 * ((size_t)y * g.fw + (uint32_t)x)];
                ink += p[0] > 150 && p[2] > 150 && p[1] < 100;
            }
        log_info("polar dpr2 control: marker ink at the unscaled physical pixel %u", ink);
        AT(ink == 0);
    }
    double old_center[8][2];
    for (uint32_t i = 0; i < 8; i++)
        memcpy(old_center[i], n.axes->label_center[0][i], sizeof(old_center[i]));

    // A 30 degree rotation: press, 30 one-degree moves with a frame each, release.
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(n.panel, &f));
    double press[2] = {0}, pos[2] = {0};
    _pa_screen_px(&f, 120.0, 0.6, press);
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_PRESS, press, true);
    const uint64_t builds = _coord_tessellation_build_count();
    for (uint32_t i = 1; i <= 30; i++)
    {
        _pa_screen_px(&f, 120.0 + i, 0.6, pos);
        _pg_host_ptr(&g, DVZ_POINTER_EVENT_MOVE, pos, true);
        AT(_pg_frame(&g, i == 15 ? "polar_dpr2_mid" : NULL) == 0);
    }
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_RELEASE, pos, true);
    AT(_pg_frame(&g, "polar_dpr2_rotated") == 0);
    AT(_pg_frame(&g, NULL) == 0);
    const uint64_t rebuilds = _coord_tessellation_build_count() - builds;
    uint32_t moved = 0;
    for (uint32_t i = 0; i < n.axes->ticks[0].count && i < 8; i++)
    {
        const uint32_t ink_new =
            _pf_ink(&g, n.axes->label_center[0][i], n.axes->label_size[0][i], bg);
        const uint32_t ink_old = _pf_ink(&g, old_center[i], n.axes->label_size[0][i], bg);
        moved += ink_new > 20 && 4 * ink_old < ink_new;
    }
    log_info(
        "polar dpr2 rotation: offset %.4f rad, %u of %u angle labels moved, %" PRIu64
        " re-tessellations",
        n.panel->coord_transform.params[0], moved, n.axes->ticks[0].count, rebuilds);
    AT(fabs(n.panel->coord_transform.params[0] - PA_PI / 6) < 1e-3);
    AT(moved == n.axes->ticks[0].count);
    AT(rebuilds == 0);
    // The marker turned 30 degrees about the pole: drawn and hit there, gone from the old pixel.
    double m1[2] = {0};
    AT(_pg_dpr_probe(&g, mdata, "rotated", m1) == 0);
    {
        // The label reserve can move the pole: measure each angle about its own pole.
        const double p0[2] = {f.pole_px[0], f.pole_px[1]};
        AT(_panel_polar_frame(n.panel, &f));
        const double a0 = atan2(-(m0[1] - p0[1]), m0[0] - p0[0]);
        const double a1 = atan2(-(m1[1] - f.pole_px[1]), m1[0] - f.pole_px[0]);
        log_info(
            "polar dpr2 rotation: pole (%.2f, %.2f) -> (%.2f, %.2f), marker angle %.3f -> %.3f "
            "deg",
            p0[0], p0[1], f.pole_px[0], f.pole_px[1], a0 * 180 / PA_PI, a1 * 180 / PA_PI);
        AT(fabs((a1 - a0) * 180 / PA_PI - 30.0) < 0.1);
        AT(_pg_magenta_at(&g, m0) == 0);
        float qx = 0, qy = 0, qw = 0, qh = 0;
        _scene_panel_pixel_rect(g.panel, &qx, &qy, &qw, &qh);
        DvzQueryResult r = {0};
        AT(_pg_query(&g, m0[0] - qx, m0[1] - qy, &r) == 0);
        AT(!r.hit);
    }

    // Radius-label drag to 60 degrees inside the label band.
    AT(_panel_polar_frame(n.panel, &f));
    const double screen = 22.5 + 30.0;
    _pa_screen_px(&f, screen + 1.0, 0.5, press);
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_PRESS, press, true);
    _pa_screen_px(&f, screen + 20.0, 0.5, pos);
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_MOVE, pos, true);
    AT(n.axes->drag == DVZ_POLAR_DRAG_RLABEL);
    _pa_screen_px(&f, screen + 38.5, 0.5, pos);
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_MOVE, pos, true);
    _pg_host_ptr(&g, DVZ_POINTER_EVENT_RELEASE, pos, true);
    AT(_pg_frame(&g, "polar_dpr2_rlabel") == 0);
    AT(_pg_frame(&g, NULL) == 0);
    uint32_t inked = 0;
    for (uint32_t i = 0; i < n.axes->ticks[1].count; i++)
        inked += _pf_ink(&g, n.axes->label_center[1][i], n.axes->label_size[1][i], bg) > 4;
    log_info(
        "polar dpr2 rlabel: angle %.3f deg, %u of %u radius labels inked",
        n.axes->rlabel_angle * 180 / PA_PI, inked, n.axes->ticks[1].count);
    AT(fabs(n.axes->rlabel_angle * 180 / PA_PI - 60.0) < 1e-3);
    AT(inked == n.axes->ticks[1].count);
    AT(fabs(n.panel->coord_transform.params[0] - PA_PI / 6) < 1e-3);

    // Wheel away from the pole: the pole stays, the drawn radius shrinks, the marker moves
    // toward the pole along its ray.
    AT(_panel_polar_frame(n.panel, &f));
    const double pole0[2] = {f.pole_px[0], f.pole_px[1]};
    const double rv0 = f.r_view;
    AT(dvz_panel_data_to_position(n.panel, DVZ_PANEL_COORD_FIGURE_PX, mdata, m1));
    _pa_screen_px(&f, 200.0, 0.7, pos);
    (void)dvz_view_emit_wheel(
        g.view, (float)pos[0], (float)pos[1], 400.0f, 400.0f, 0.0f, PA_WHEEL_DELTA, 0);
    for (uint32_t i = 0; i < 4; i++)
        AT(_pg_frame(&g, i == 3 ? "polar_dpr2_wheel" : NULL) == 0);
    AT(_panel_polar_frame(n.panel, &f));
    double m2[2] = {0};
    AT(_pg_dpr_probe(&g, mdata, "wheel", m2) == 0);
    const double d1 = hypot(m1[0] - pole0[0], m1[1] - pole0[1]);
    const double d2 = hypot(m2[0] - pole0[0], m2[1] - pole0[1]);
    log_info(
        "polar dpr2 wheel: pole (%.3f, %.3f) -> (%.3f, %.3f), r_view %.4f -> %.4f, marker "
        "radius %.1f -> %.1f px",
        pole0[0], pole0[1], f.pole_px[0], f.pole_px[1], rv0, f.r_view, d1, d2);
    AT(fabs(f.pole_px[0] - pole0[0]) < 1e-2 && fabs(f.pole_px[1] - pole0[1]) < 1e-2);
    AT(f.r_view < 0.95 * rv0);
    AT(fabs(d2 / d1 - rv0 / f.r_view) < 1e-3 * (rv0 / f.r_view));
    AT(_pg_check(&g, &f, "dpr2 wheel", false, NULL) == 0);

    AT(dvz_panel_connect_input(n.panel, NULL) == DVZ_OK);
    _pg_free(&g);
    return 0;
}

/*
 * The canvas border stays free of guide ink on an edge panel (the P6 qualification check: no
 * pixel of the outermost row or column darker than 200 on any channel over white): full circle
 * and sector with their labels, and a spine-only guide.
 */
static int test_polar_gpu_border_clear(TstContext* suite, const TstCase* item)
{
    (void)item;
    const char* names[] = {"polar_border_full", "polar_border_sector", "polar_border_spine"};
    uint32_t border_ink = 0;
    for (uint32_t k = 0; k < 3; k++)
    {
        PgGpu g = {0};
        g.scene = dvz_scene();
        DvzPolarAxes* axes = _pa_edge_scene(g.scene, (PaEdgeCase)k, &g.figure);
        AT(axes != NULL);
        g.panel = axes->panel;
        // Dark guide ink, as the P6 scene draws it (the default guide gray is lighter than 200).
        for (uint32_t d = 0; d < 2; d++)
        {
            DvzAxisStyle st = axes->style[d];
            const uint8_t black[4] = {0, 0, 0, 255};
            memcpy(st.spine_color, black, sizeof(black));
            memcpy(st.major_tick_color, black, sizeof(black));
            AT(dvz_polar_axes_set_style(axes, d == 0 ? DVZ_DIM_X : DVZ_DIM_Y, &st) == DVZ_OK);
        }
        AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(255, 255, 255, 255)) == DVZ_OK);
        g.app = dvz_app(g.scene);
        if (g.app == NULL)
        {
            _pg_free(&g);
            tst_skip(suite, "GPU app creation failed");
            return 0;
        }
        g.view = dvz_view_offscreen(g.app, g.figure, 480, 480);
        AT(g.view != NULL);
        AT(_pg_frame(&g, names[k]) == 0);
        uint32_t ink = 0, dark = 0;
        for (uint32_t y = 0; y < g.fh; y++)
            for (uint32_t x = 0; x < g.fw; x++)
            {
                const uint8_t* p = &g.rgba[4 * ((size_t)y * g.fw + x)];
                const uint8_t lo =
                    p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
                const bool edge = x == 0 || y == 0 || x + 1 == g.fw || y + 1 == g.fh;
                ink += edge && lo < 200;
                dark += lo < 200;
            }
        log_info("%s: %u border ink pixels, %u ink pixels", names[k], ink, dark);
        AT(dark > 100); // the guide is drawn
        border_ink += ink;
        _pg_free(&g);
    }
    // Checked after all three cases, so a failure reports each of them.
    AT(border_ink == 0);
    return 0;
}



#endif



/* RGB of a capture at a figure logical pixel. */
static void _pg_rgb(const PgGpu* g, const double fig[2], uint8_t out[3])
{
    const double s = (double)g->fw / (double)g->figure->width;
    const uint32_t x = (uint32_t)(fig[0] * s), y = (uint32_t)(fig[1] * s);
    out[0] = out[1] = out[2] = 0;
    if (x >= g->fw || y >= g->fh)
        return;
    const uint8_t* p = &g->rgba[4 * ((size_t)y * g->fw + x)];
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
}


/*
 * Scene occlusion on a POLAR panel, GPU capture: the polar scene-occlusion depth pipeline compiles
 * and runs (before the fix the frame failed at emission), and the opaque occluder draws exactly
 * inside the spine. The depth variant's clip is proven on the streamed source
 * (`polar/occlusion_emits`) and by the shader check. A pixel test of the occlusion depth itself is
 * not possible: 2D scene occlusion hides a scene-occluded point even when the occluder lies
 * entirely off the drawn region, on Cartesian panels too (logs/occlusion_2d_observation.txt).
 */
static int test_polar_gpu_scene_occlusion(TstContext* suite, const TstCase* item)
{
    (void)item;
    PgGpu g = {0};
    g.scene = dvz_scene();
    g.figure = dvz_figure(g.scene, PG_W, PG_H, 0);
    g.panel = dvz_panel_full(g.figure);
    AT(dvz_panel_set_background_color(g.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_pa_occlusion_scene(g.scene, g.panel, true, 0.4f, 255) == 0);
    const int ready = _pg_app(suite, &g);
    AT(ready >= 0);
    if (ready == 0)
    {
        _pg_free(&g);
        return 0;
    }
    AT(_pg_frame(&g, "polar_scene_occlusion") == 0);
    DvzPolarFrame f = {0};
    AT(_panel_polar_frame(g.panel, &f));
    // Under the occluder inside the spine, then under its far part beyond the spine.
    const double probes[2][2] = {{0.75, 0.7}, {PA_PI / 4, 1.25}};
    for (uint32_t i = 0; i < 2; i++)
    {
        double px[2] = {0};
        uint8_t rgb[3] = {0};
        AT(dvz_panel_data_to_position(g.panel, DVZ_PANEL_COORD_FIGURE_PX, probes[i], px));
        AT(px[0] > f.plot.x + 2 && px[0] < f.plot.x + f.plot.width - 2);
        AT(px[1] > f.plot.y + 2 && px[1] < f.plot.y + f.plot.height - 2);
        AT(_polar_frame_contains_px(&f, px) == (i == 0));
        _pg_rgb(&g, px, rgb);
        log_info(
            "polar scene occlusion probe %u (%.3f, %.3f) at %.1f %.1f: rgb %u %u %u", i,
            probes[i][0], probes[i][1], px[0], px[1], rgb[0], rgb[1], rgb[2]);
        if (i == 0)
        {
            AT(rgb[0] > 200 && rgb[1] < 40);
        }
        else
        {
            AT(rgb[0] < 40 && rgb[1] < 40);
        }
    }
    // The whole capture: no red pixel beyond the spine.
    uint32_t red_out = 0, red_in = 0;
    const double sc = (double)g.fw / (double)g.figure->width;
    for (uint32_t y = 0; y < g.fh; y++)
        for (uint32_t x = 0; x < g.fw; x++)
        {
            const double lx = (x + 0.5) / sc, ly = (y + 0.5) / sc;
            const int region = _pg_region(&f, lx, ly, 1.5);
            const uint8_t* p = &g.rgba[4 * ((size_t)y * g.fw + x)];
            const bool red = p[0] > 120 && p[1] < 100;
            red_out += region == 0 && red;
            red_in += region == 1 && red;
        }
    log_info("polar scene occlusion: red inside %u, red beyond the spine %u", red_in, red_out);
    AT(red_in > 1000 && red_out == 0);
    _pg_free(&g);
    return 0;
}


/*
 * P2/P3/P4 under a programmatic anisotropic zoom, GPU capture: the spine is an ellipse. A huge
 * covering point is drawn exactly inside it (no lit pixel outside, no unlit pixel inside), the
 * guides are valid, and queries hit inside the ellipse and miss outside it in the plot box.
 */
static int test_polar_gpu_aniso_zoom(TstContext* suite, const TstCase* item)
{
    (void)item;
    const float zooms[2][2] = {{1.0f, 4.0f}, {4.0f, 1.0f}};
    for (uint32_t zi = 0; zi < 2; zi++)
    {
        PgGpu g = {0};
        AT(_pg_scene(&g, false, 0.0, 1.0, PG_POINT_SIDE) == 0);
        DvzVisual* points = dvz_point(g.scene, 0);
        vec3 pos[1] = {{(float)(PA_PI / 4), 0.6f, 0}};
        const float size[1] = {PG_POINT_SIZE};
        const DvzColor green = dvz_color_rgba(0, 255, 0, 255);
        AT(dvz_visual_set_data(points, "position", pos, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "size", size, 1) == DVZ_OK);
        AT(dvz_visual_set_data(points, "color", &green, 1) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_panel_add_visual(g.panel, points, NULL) == DVZ_OK);
        DvzPolarAxes* axes = dvz_panel_polar_axes(g.panel);
        AT(axes != NULL);
        // The radius labels sit inside the spine, over the fill: keep them out of the fill check.
        // The spine is drawn on the edge: keep it out too (the margin is in projected units,
        // narrower along the compressed axis).
        DvzAxisStyle rstyle = axes->style[1];
        rstyle.show_tick_labels = false;
        AT(dvz_polar_axes_set_style(axes, DVZ_DIM_Y, &rstyle) == DVZ_OK);
        DvzAxisStyle tstyle = axes->style[0];
        tstyle.show_spine = false;
        AT(dvz_polar_axes_set_style(axes, DVZ_DIM_X, &tstyle) == DVZ_OK);
        DvzController* controller = dvz_panzoom(g.scene, NULL);
        AT(dvz_panel_bind_controller(g.panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
        DvzPanzoom* pz = dvz_controller_panzoom(controller);
        AT(dvz_panzoom_zoom(pz, (vec2){zooms[zi][0], zooms[zi][1]}) == DVZ_OK);
        const int ready = _pg_app(suite, &g);
        AT(ready >= 0);
        if (ready == 0)
        {
            _pg_free(&g);
            return 0;
        }
        char name[64];
        dvz_snprintf(
            name, sizeof(name), "polar_aniso_zoom_%gx%g", (double)zooms[zi][0],
            (double)zooms[zi][1]);
        AT(_pg_frame(&g, name) == 0);
        AT(axes->overlay_valid);
        const uint64_t revision = axes->revision;
        AT(_pg_frame(&g, NULL) == 0);
        AT(axes->overlay_valid && axes->revision == revision);
        DvzPolarFrame f = {0};
        AT(_panel_polar_frame(g.panel, &f));
        AT(_pg_check(&g, &f, name, true, NULL) == 0);

        // Queries: the pole and a drawn pixel near the spine hit; plot pixels beyond the
        // ellipse miss.
        float qx = 0, qy = 0, qw = 0, qh = 0;
        _scene_panel_pixel_rect(g.panel, &qx, &qy, &qw, &qh);
        uint32_t hits = 0, misses = 0;
        for (double y = f.plot.y + 6; y < f.plot.y + f.plot.height - 6; y += 7)
            for (double x = f.plot.x + 6; x < f.plot.x + f.plot.width - 6; x += 7)
            {
                const int region = _pg_region(&f, x, y, 4.0);
                if (region < 0)
                    continue;
                DvzQueryResult r = {0};
                AT(_pg_query(&g, x - qx, y - qy, &r) == 0);
                AT(r.hit == (region == 1));
                hits += r.hit;
                misses += !r.hit;
            }
        log_info("polar aniso zoom %s: %u query hits inside, %u misses outside", name, hits, misses);
        AT(hits >= 10 && misses >= 10);
        _pg_free(&g);
    }
    return 0;
}

/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

int test_scene_polar_axes(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("polar");
    const char* tags = "scene";
    TST_CASE(test_polar_guides_refusals);
    TST_CASE(test_polar_guides_full_circle);
    TST_CASE(test_polar_guides_sector);
    TST_CASE(test_polar_guides_log);
    TST_CASE(test_polar_guides_lifecycle);
    TST_CASE(test_polar_guides_outer_clearance);
    TST_CASE(test_polar_guides_title_clearance);
    TST_CASE(test_polar_guides_aligned_title_clearance);
    TST_CASE(test_polar_lit_fill_emits);
    TST_CASE(test_polar_unsupported_fragments);
    TST_CASE(test_polar_scene_occlusion_emits);
    TST_CASE(test_polar_wgsl_variants);
    TST_CASE(test_polar_aniso_bucket);
    TST_CASE(test_polar_nav_cache_invariants);
    TST_CASE(test_polar_aniso_guides);
    TST_CASE(test_polar_text_probe_wrapped);
    TST_CASE(test_polar_text_unclipped_route);
    TST_CASE(test_polar_fill_wedges);
    TST_CASE(test_polar_parity_samples);
    TST_CASE(test_polar_nav_rotation);
    TST_CASE(test_polar_nav_rlabel_zoom_pan);
    TST_CASE(test_polar_nav_log_zoom);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[] = {
        "test_polar_gpu_clip_families",       "test_polar_gpu_query_lifecycle",
        "test_polar_gpu_image_sampling",      "test_polar_gpu_fill_wedges",
        "test_polar_gpu_dashed_rings",        "test_polar_gpu_gesture_frames",
        "test_polar_gpu_budget_beside_drawn", "test_polar_gpu_gesture_dpr2",
        "test_polar_gpu_scene_occlusion",     "test_polar_gpu_aniso_zoom",
        "test_polar_gpu_border_clear"};
    TstFunction gpu_fns[] = {test_polar_gpu_clip_families,       test_polar_gpu_query_lifecycle,
                             test_polar_gpu_image_sampling,      test_polar_gpu_fill_wedges,
                             test_polar_gpu_dashed_rings,        test_polar_gpu_gesture_frames,
                             test_polar_gpu_budget_beside_drawn, test_polar_gpu_gesture_dpr2,
                             test_polar_gpu_scene_occlusion,     test_polar_gpu_aniso_zoom,
                             test_polar_gpu_border_clear};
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
    (void)tags;
    return 0;
}
