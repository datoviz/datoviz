/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Native axis scale tests: scale math, panel scales, log ticks and labels                     */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/axis_labels_internal.h"
#include "core/axis_scale_internal.h"
#include "datoviz/scene.h"
#include "datoviz/scene/panzoom.h"
#include "scene_emit/scale_stage.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzAxisScaleDesc _log_desc(double base, DvzAxisScaleNonpositive nonpositive)
{
    DvzAxisScaleDesc desc = dvz_axis_scale_desc();
    desc.kind = DVZ_AXIS_SCALE_LOG;
    desc.base = base;
    desc.nonpositive = nonpositive;
    return desc;
}


static bool _close(double a, double b, double tol)
{
    return fabs(a - b) <= tol * fmax(1.0, fmax(fabs(a), fabs(b)));
}


typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzAxis* axis;
} AxsFixture;


static int _axs_fixture(AxsFixture* fx)
{
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, 640, 480, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel(fx->figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(fx->panel != NULL);
    fx->axis = dvz_panel_axis(fx->panel, DVZ_DIM_X);
    AT(fx->axis != NULL);
    return 0;
}


/* Expected auto-log-v1 ticks, from GSP resolve_ticks(TickSpec.auto_log(numticks=n)). */
typedef struct
{
    double vmin, vmax, base;
    uint32_t numticks;
    uint32_t major_count;
    double majors[8];
    const char* labels[8];
    uint32_t minor_count; /* 0 for none */
    double minor_first, minor_last;
} AxsTickCase;


static const AxsTickCase AXS_TICK_CASES[] = {
    {1e-7, 1e7, 10.0, 2, 2, {1e-7, 1e7}, {"10⁻⁷", "10⁷"}, 0, 0, 0},
    {1e-7, 1e7, 10.0, 3, 3, {1e-7, 1.0, 1e7}, {"10⁻⁷", "10⁰", "10⁷"}, 0, 0, 0},
    {1e-7, 1e7, 10.0, 4, 4, {1e-7, 1e-3, 10.0, 1e5}, {"10⁻⁷", "10⁻³", "10¹", "10⁵"}, 0, 0, 0},
    {1e-7,
     1e7,
     10.0,
     6,
     5,
     {1e-6, 1e-3, 1.0, 1e3, 1e6},
     {"10⁻⁶", "10⁻³", "10⁰", "10³", "10⁶"},
     0,
     0,
     0},
    {0.5, 50.0, 10.0, 9, 2, {1.0, 10.0}, {"10⁰", "10¹"}, 17, 0.5, 50.0},
    {2.0,
     2e3,
     2.0,
     9,
     5,
     {4.0, 16.0, 64.0, 256.0, 1024.0},
     {"2²", "2⁴", "2⁶", "2⁸", "2¹⁰"},
     0,
     0,
     0},
    {3.0, 7.0, 10.0, 9, 0, {0}, {NULL}, 5, 3.0, 7.0},
    {1e-2,
     1e2,
     10.0,
     5,
     5,
     {1e-2, 1e-1, 1.0, 10.0, 100.0},
     {"10⁻²", "10⁻¹", "10⁰", "10¹", "10²"},
     32,
     0.02,
     90.0},
    {1.0, 1e10, 10.0, 4, 4, {1.0, 1e3, 1e6, 1e9}, {"10⁰", "10³", "10⁶", "10⁹"}, 0, 0, 0},
};



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/* Log and symlog forward/inverse, U-01 clip value and mask for base 10 and 2. */
static int test_axis_scale_math(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double bases[2] = {10.0, 2.0};
    for (uint32_t b = 0; b < 2; b++)
    {
        DvzAxisScaleDesc clip = _log_desc(bases[b], DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
        DvzAxisScaleDesc mask = _log_desc(bases[b], DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
        // f = log10 for every base: the base changes ticks and labels, not the scaled space.
        const double values[5] = {1e-3, 0.5, 1.0, 8.0, 1e6};
        for (uint32_t i = 0; i < 5; i++)
        {
            double y = _axis_scale_forward(&clip, values[i]);
            AT(_close(y, log10(values[i]), 1e-15));
            AT(_close(_axis_scale_inverse(&clip, y), values[i], 1e-12));
        }
        // U-01: nonpositive clip sentinel is -1000 * log10(base), not -1000 for every base.
        double sentinel = -1000.0 * log10(bases[b]);
        AT(_axis_scale_forward(&clip, 0.0) == sentinel);
        AT(_axis_scale_forward(&clip, -5.0) == sentinel);
        AT(isnan(_axis_scale_forward(&mask, 0.0)));
        AT(isnan(_axis_scale_forward(&mask, -1.0)));
        // Source-invalid values stay invalid.
        AT(isnan(_axis_scale_forward(&clip, NAN)));
        AT(isnan(_axis_scale_forward(&mask, NAN)));
    }
    AT(_close(-1000.0 * log10(2.0), -301.02999566398120, 1e-14));

    // Public batch API.
    DvzAxisScaleDesc desc = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    double in[4] = {1.0, 100.0, -1.0, 0.001};
    double out[4] = {0};
    double back[4] = {0};
    AT(dvz_axis_scale_forward(&desc, 4, in, out) == DVZ_OK);
    AT(out[0] == 0.0 && _close(out[1], 2.0, 1e-15) && isnan(out[2]) && _close(out[3], -3.0, 1e-15));
    AT(dvz_axis_scale_inverse(&desc, 4, out, back) == DVZ_OK);
    AT(_close(back[1], 100.0, 1e-12) && isnan(back[2]) && _close(back[3], 0.001, 1e-12));

    // Symlog: Matplotlib's transform, continuous at the threshold, exact inverse.
    DvzAxisScaleDesc sym = dvz_axis_scale_desc();
    sym.kind = DVZ_AXIS_SCALE_SYMLOG;
    sym.base = 10.0;
    sym.linthresh = 2.0;
    sym.linscale = 1.0;
    double a = 1.0 / (1.0 - 0.1);
    AT(_close(_axis_scale_forward(&sym, 1.0), a, 1e-15));
    AT(_close(_axis_scale_forward(&sym, 20.0), 2.0 * (a + 1.0), 1e-15));
    AT(_close(_axis_scale_forward(&sym, -20.0), -2.0 * (a + 1.0), 1e-15));
    double lo = _axis_scale_forward(&sym, 2.0 - 1e-9);
    double hi = _axis_scale_forward(&sym, 2.0 + 1e-9);
    AT(fabs(hi - lo) < 1e-8);
    const double sv[7] = {-1e4, -20.0, -2.0, 0.0, 0.5, 2.0, 3e5};
    for (uint32_t i = 0; i < 7; i++)
        AT(_close(_axis_scale_inverse(&sym, _axis_scale_forward(&sym, sv[i])), sv[i], 1e-12));
    return 0;
}


/* Descriptor validation, panel storage, link-free defaults and the scale signature. */
static int test_axis_scale_panel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzPanel* panel = fx.panel;

    DvzAxisScaleDesc out = {0};
    AT(dvz_panel_scale(panel, DVZ_DIM_X, &out));
    AT(out.kind == DVZ_AXIS_SCALE_LINEAR);
    AT(!_panel_has_axis_scale(panel));
    AT(_panel_axis_scale_signature(panel) == 0);

    DvzAxisScaleDesc bad = _log_desc(1.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_scale(panel, DVZ_DIM_X, &bad) != DVZ_OK);
    bad = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    bad.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_scale(panel, DVZ_DIM_X, &bad) != DVZ_OK);
    DvzAxisScaleDesc sym = dvz_axis_scale_desc();
    sym.kind = DVZ_AXIS_SCALE_SYMLOG;
    sym.linthresh = 0.0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_scale(panel, DVZ_DIM_Y, &sym) != DVZ_OK);
    AT(!_panel_has_axis_scale(panel));

    DvzAxisScaleDesc log2 = _log_desc(2.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log2) == DVZ_OK);
    AT(dvz_panel_scale(panel, DVZ_DIM_X, &out));
    AT(out.kind == DVZ_AXIS_SCALE_LOG && out.base == 2.0);
    AT(out.nonpositive == DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    uint64_t sig2 = _panel_axis_scale_signature(panel);
    AT(sig2 != 0);
    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(_panel_axis_scale_signature(panel) != sig2);

    // A log axis refuses a non-positive domain; a positive one is accepted.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, 10.0) != DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);

    // DATA attachments are scaled; other coordinate spaces never are.
    DvzPanelAttach attach = {0};
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(_panel_attach_scaled(panel, &attach));
    attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    AT(!_panel_attach_scaled(panel, &attach));

    // Back to linear: NULL resets the dimension.
    AT(dvz_panel_set_scale(panel, DVZ_DIM_X, NULL) == DVZ_OK);
    AT(_panel_axis_scale_signature(panel) == 0);
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(!_panel_attach_scaled(panel, &attach));

    dvz_scene_destroy(fx.scene);
    return 0;
}


/* A controller link group shares one scale per linked dimension (NLA-04). */
static int test_axis_scale_link(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzPanel* panels[3] = {
        dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.33f, 1.0f}),
        dvz_panel(figure, &(DvzPanelDesc){0.33f, 0.0f, 0.33f, 1.0f}),
        dvz_panel(figure, &(DvzPanelDesc){0.66f, 0.0f, 0.34f, 1.0f}),
    };
    DvzController* ctrl[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        AT(panels[i] != NULL);
        ctrl[i] = dvz_panzoom(scene, NULL);
        AT(ctrl[i] != NULL);
        AT(dvz_panel_bind_controller(panels[i], ctrl[i], DVZ_DIM_MASK_XY) == DVZ_OK);
    }
    const uint32_t panzoom = DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM;
    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    DvzAxisScaleDesc out = {0};

    // A log-x panel cannot be linked to a linear panel: pan and zoom would mix spaces.
    AT(dvz_panel_set_scale(panels[0], DVZ_DIM_X, &log10d) == DVZ_OK);
    DvzControllerLink* link = NULL;
    AT_EXPECTED_ERROR_STRICT(
        suite, (link = dvz_controller_link(
                    scene, ctrl[0], ctrl[1], panzoom, DVZ_CONTROLLER_LINK_TWO_WAY)) == NULL);
    AT(dvz_panel_scale(panels[1], DVZ_DIM_X, &out) && out.kind == DVZ_AXIS_SCALE_LINEAR);
    // A y-extent link shares only y, where both panels are linear: accepted.
    link = dvz_controller_link(
        scene, ctrl[0], ctrl[1], DVZ_CONTROLLER_LINK_EXTENT_Y, DVZ_CONTROLLER_LINK_TWO_WAY);
    AT(link != NULL);
    dvz_controller_link_destroy(link);

    // Equal scales link; the group then changes scale together.
    AT(dvz_panel_set_scale(panels[2], DVZ_DIM_X, &log10d) == DVZ_OK);
    link = dvz_controller_link(scene, ctrl[0], ctrl[2], panzoom, DVZ_CONTROLLER_LINK_TWO_WAY);
    AT(link != NULL);
    AT(dvz_panel_set_scale(panels[2], DVZ_DIM_X, NULL) == DVZ_OK);
    AT(dvz_panel_scale(panels[0], DVZ_DIM_X, &out) && out.kind == DVZ_AXIS_SCALE_LINEAR);
    DvzAxisScaleDesc log2d = _log_desc(2.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(panels[0], DVZ_DIM_X, &log2d) == DVZ_OK);
    AT(dvz_panel_scale(panels[2], DVZ_DIM_X, &out));
    AT(out.kind == DVZ_AXIS_SCALE_LOG && out.base == 2.0);
    AT(out.nonpositive == DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    // The unlinked panel is untouched.
    AT(dvz_panel_scale(panels[1], DVZ_DIM_X, &out) && out.kind == DVZ_AXIS_SCALE_LINEAR);

    // Same kind, different base: still different scales.
    AT(dvz_panel_set_scale(panels[1], DVZ_DIM_X, &log10d) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_controller_link(
                   scene, ctrl[1], ctrl[0], panzoom, DVZ_CONTROLLER_LINK_ONE_WAY) == NULL);
    dvz_scene_destroy(scene);
    return 0;
}


/* DATA -> VIEW -> DATA on a log axis: decades are evenly spaced and the inverse is exact. */
static int test_axis_scale_view_roundtrip(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);

    double view[4] = {0};
    const double xs[4] = {1.0, 10.0, 100.0, 1000.0};
    for (uint32_t i = 0; i < 4; i++)
    {
        double data[2] = {xs[i], 0.5};
        double pos[2] = {0};
        AT(dvz_panel_data_to_position(fx.panel, DVZ_PANEL_COORD_VIEW, data, pos));
        view[i] = pos[0];
        double back[2] = {0};
        AT(dvz_panel_position_to_data(fx.panel, DVZ_PANEL_COORD_VIEW, pos, back));
        AT(_close(back[0], xs[i], 1e-5));
        AT(_close(back[1], 0.5, 1e-6));
    }
    AT(view[1] > view[0]);
    AT(fabs((view[1] - view[0]) - (view[2] - view[1])) < 1e-5);
    AT(fabs((view[2] - view[1]) - (view[3] - view[2])) < 1e-5);

    // The visible domain is reported in DATA units.
    DvzPanelView2DState state = {0};
    state.struct_size = sizeof(state);
    AT(dvz_panel_view2d_state(fx.panel, &state));
    AT(state.domain_x[0] > 0.0 && state.domain_x[0] <= 1.0 + 1e-9);
    AT(state.domain_x[1] >= 1000.0 - 1e-6);

    dvz_scene_destroy(fx.scene);
    return 0;
}


/* auto-log-v1 majors, minors and labels against GSP resolve_ticks (Matplotlib 3.11). */
static int test_axis_scale_log_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzAxis* axis = fx.axis;
    for (uint32_t c = 0; c < sizeof(AXS_TICK_CASES) / sizeof(AXS_TICK_CASES[0]); c++)
    {
        const AxsTickCase* tc = &AXS_TICK_CASES[c];
        axis->tick_policy.log_numticks = tc->numticks;
        _axis_compute_log_ticks(axis, tc->vmin, tc->vmax, tc->base);
        if (axis->tick_count != tc->major_count)
            log_error("log ticks case %u: %u majors, expected %u", c, axis->tick_count,
                      tc->major_count);
        AT(axis->tick_count == tc->major_count);
        for (uint32_t i = 0; i < tc->major_count; i++)
        {
            AT(_close(axis->ticks[i], tc->majors[i], 1e-12));
            char label[DVZ_SCENE_LABEL_SIZE] = {0};
            _axis_format_log_label(axis->ticks[i], tc->base, label, sizeof(label));
            if (strcmp(label, tc->labels[i]) != 0)
                log_error("log ticks case %u: label '%s', expected '%s'", c, label, tc->labels[i]);
            AT(strcmp(label, tc->labels[i]) == 0);
        }
        if (axis->minor_tick_count != tc->minor_count)
            log_error("log ticks case %u: %u minors, expected %u", c, axis->minor_tick_count,
                      tc->minor_count);
        AT(axis->minor_tick_count == tc->minor_count);
        if (tc->minor_count > 0)
        {
            AT(_close(axis->minor_ticks[0], tc->minor_first, 1e-12));
            AT(_close(axis->minor_ticks[tc->minor_count - 1], tc->minor_last, 1e-12));
        }
    }

    // Labels: Unicode superscripts, U+207B minus, non-integral bases in shortest form.
    char label[DVZ_SCENE_LABEL_SIZE] = {0};
    _axis_format_log_label(1e12, 10.0, label, sizeof(label));
    AT(strcmp(label, "10¹²") == 0);
    _axis_format_log_label(32.0, 2.0, label, sizeof(label));
    AT(strcmp(label, "2⁵") == 0);
    _axis_format_log_label(0.125, 2.0, label, sizeof(label));
    AT(strcmp(label, "2⁻³") == 0);

    dvz_scene_destroy(fx.scene);
    return 0;
}


/* Labels from the axis label plan (the path of automatic and explicit unlabelled ticks): decades
 * get superscript labels, any other value its own number, so distinct ticks never share a label
 * (NLA-01). */
static int _axs_expect_labels(
    const DvzAxis* axis, const double* ticks, const char* const* labels, uint32_t count,
    double vmin, double vmax)
{
    DvzAxisLabelPlan plan = {0};
    AT(_axis_label_plan(axis, ticks, count, vmin, vmax, &plan));
    AT(plan.tick_count == count && !plan.has_offset_label);
    for (uint32_t i = 0; i < count; i++)
    {
        if (strcmp(plan.tick_labels[i], labels[i]) != 0)
            log_error("tick %g: label '%s', expected '%s'", ticks[i], plan.tick_labels[i],
                      labels[i]);
        AT(strcmp(plan.tick_labels[i], labels[i]) == 0);
    }
    return 0;
}


static int test_axis_scale_log_labels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);

    // Linear control: plain numbers.
    const double lin[4] = {1.0, 2.0, 5.0, 10.0};
    const char* lin_labels[4] = {"1", "2", "5", "10"};
    AT(_axs_expect_labels(fx.axis, lin, lin_labels, 4, 0.0, 10.0) == 0);

    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);

    // Explicit ticks: decades as 10^n, everything else as its value (GSP %g labels).
    const double expl[8] = {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 300.0, 1000.0};
    const char* expl_labels[8] = {"10⁰", "2", "5", "10¹", "20", "50", "300", "10³"};
    AT(_axs_expect_labels(fx.axis, expl, expl_labels, 8, 1.0, 1000.0) == 0);
    const double small[3] = {0.001, 0.002, 0.5};
    const char* small_labels[3] = {"10⁻³", "0.002", "0.5"};
    AT(_axs_expect_labels(fx.axis, small, small_labels, 3, 0.001, 1.0) == 0);

    // Automatic ticks stay superscript decades (U-05).
    fx.axis->tick_policy.log_numticks = 0;
    _axis_compute_log_ticks(fx.axis, 1.0, 1000.0, 10.0);
    AT(fx.axis->tick_count == 4);
    const char* auto_labels[4] = {"10⁰", "10¹", "10²", "10³"};
    AT(_axs_expect_labels(fx.axis, fx.axis->ticks, auto_labels, 4, 1.0, 1000.0) == 0);

    // Base 2: powers of two are decades of the base.
    DvzAxisScaleDesc log2d = _log_desc(2.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &log2d) == DVZ_OK);
    const double b2[5] = {1.0, 3.0, 4.0, 6.0, 8.0};
    const char* b2_labels[5] = {"2⁰", "3", "2²", "6", "2³"};
    AT(_axs_expect_labels(fx.axis, b2, b2_labels, 5, 1.0, 8.0) == 0);

    // Symlog explicit ticks: 0 is a number, signed decades get superscripts, other values
    // numbers (automatic non-decade majors use the 1.5×10⁰ form, see axis_minor.c).
    DvzAxisScaleDesc sym = dvz_axis_scale_desc();
    sym.kind = DVZ_AXIS_SCALE_SYMLOG;
    sym.linthresh = 1.0;
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &sym) == DVZ_OK);
    const double sl[5] = {-100.0, -3.0, 0.0, 10.0, 50.0};
    DvzAxisTicks sl_ticks = {.struct_size = sizeof(DvzAxisTicks), .count = 5, .values = sl};
    AT(dvz_axis_set_ticks(fx.axis, &sl_ticks) == DVZ_OK);
    const char* sl_labels[5] = {"-10²", "-3", "0", "10¹", "50"};
    AT(_axs_expect_labels(fx.axis, sl, sl_labels, 5, -100.0, 100.0) == 0);
    dvz_scene_destroy(fx.scene);
    return 0;
}


/* Symlog majors: 0 and signed decades outside the linear threshold. */
static int test_axis_scale_symlog_ticks(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzAxisScaleDesc sym = dvz_axis_scale_desc();
    sym.kind = DVZ_AXIS_SCALE_SYMLOG;
    sym.base = 10.0;
    sym.linthresh = 1.0;
    sym.linscale = 1.0;
    _axis_compute_symlog_ticks(fx.axis, -1000.0, 1000.0, &sym);
    // Matplotlib SymmetricalLogLocator(linthresh=1, base=10).tick_values(-1000, 1000).
    const double expected[9] = {-1000.0, -100.0, -10.0, -1.0, 0.0, 1.0, 10.0, 100.0, 1000.0};
    if (fx.axis->tick_count != 9)
        log_error("symlog ticks: %u majors", fx.axis->tick_count);
    AT(fx.axis->tick_count == 9);
    for (uint32_t i = 0; i < 9; i++)
        AT(_close(fx.axis->ticks[i], expected[i], 1e-12));
    // tick_values(-50, 2e4).
    _axis_compute_symlog_ticks(fx.axis, -50.0, 2e4, &sym);
    const double asym[8] = {-10.0, -1.0, 0.0, 1.0, 10.0, 100.0, 1000.0, 10000.0};
    AT(fx.axis->tick_count == 8);
    for (uint32_t i = 0; i < 8; i++)
        AT(_close(fx.axis->ticks[i], asym[i], 1e-12));

    // Edge decades of panel domains are ticks (NLA-06).
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &sym) == DVZ_OK);
    // Domain, then the expected first and last ticks (Matplotlib SymmetricalLogLocator).
    const double domains[4][4] = {
        {-1000.0, 1000.0, -1000.0, 1000.0},
        {-1e4, 1e4, -1e4, 1e4},
        {-30.0, 2000.0, -10.0, 1000.0},
        {1.0, 1e4, 1.0, 1e4},
    };
    for (uint32_t d = 0; d < 4; d++)
    {
        AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, domains[d][0], domains[d][1]) == DVZ_OK);
        _axis_compute_ticks(fx.axis);
        AT(fx.axis->tick_count >= 2);
        double first = fx.axis->ticks[0], last = fx.axis->ticks[fx.axis->tick_count - 1];
        bool ok = first == domains[d][2] && last == domains[d][3];
        if (!ok)
            log_error("symlog domain [%g, %g]: ticks %g..%g (%u)", domains[d][0], domains[d][1],
                      first, last, fx.axis->tick_count);
        AT(ok);
    }
    // Edge decades survive the view round trip (NLA-06): the panel resolves the visible range
    // through the affine view and the symlog inverse, which returns 999.999999999999 for 1000.
    // Matplotlib keeps ticks within 1e-10 of the view in scaled space.
    _axis_compute_symlog_ticks(fx.axis, -1000.0, 999.999999999999, &sym);
    AT(fx.axis->tick_count == 9 && fx.axis->ticks[8] == 1000.0);
    // Negative control: a tick clearly outside the view is still dropped.
    _axis_compute_symlog_ticks(fx.axis, -1000.0, 999.0, &sym);
    AT(fx.axis->tick_count == 8 && fx.axis->ticks[7] == 100.0);
    dvz_scene_destroy(fx.scene);
    return 0;
}


/* The tick policy accepts its previous ABI size (without log_numticks) as automatic. */
static int test_axis_scale_tick_policy_abi(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzAxisTickPolicy policy = dvz_axis_tick_policy();
    AT(policy.struct_size == sizeof(DvzAxisTickPolicy));
    AT(policy.log_numticks == 0);
    policy.log_numticks = 4;
    AT(dvz_axis_set_tick_policy(fx.axis, &policy) == DVZ_OK);
    AT(fx.axis->tick_policy.log_numticks == 4);
    policy.struct_size = (uint32_t)offsetof(DvzAxisTickPolicy, log_numticks);
    AT(dvz_axis_set_tick_policy(fx.axis, &policy) == DVZ_OK);
    AT(fx.axis->tick_policy.log_numticks == 0);
    policy.struct_size = 8;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(fx.axis, &policy) != DVZ_OK);
    dvz_scene_destroy(fx.scene);
    return 0;
}


/* Linear panels keep source resources: no scaled variant is built for them. */
static int test_axis_scale_linear_unchanged(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzPanelAttach attach = {0};
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(!_panel_attach_scaled(fx.panel, &attach));
    // Scaled positions of a visual equal f(local * p) and never alias the source.
    DvzVisual* points = dvz_point(fx.scene, 0);
    AT(points != NULL);
    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_MASK);
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_Y, &log10d) == DVZ_OK);
    const float src[6] = {1.0f, 10.0f, 0.0f, 2.0f, -1.0f, 0.0f};
    float* scaled = _scene_scale_stage_positions(fx.panel, points, src, 2, 3);
    AT(scaled != NULL && scaled != src);
    AT(scaled[0] == 1.0f && fabsf(scaled[1] - 1.0f) < 1e-7f && scaled[2] == 0.0f);
    AT(scaled[3] == 2.0f && isnan(scaled[4]));
    AT(src[1] == 10.0f && src[4] == -1.0f);
    dvz_free(scaled);
    dvz_scene_destroy(fx.scene);
    return 0;
}


/* Screen bounds of a DATA attachment follow the axis scale. A nonpositive minimum on a log axis
 * is replaced by the smallest positive coordinate, like Matplotlib's log autoscaling (minpos):
 * the drawn positive points stay inside, and the CLIP sentinel never extends the bounds. */
static int test_axis_scale_screen_bounds(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AxsFixture fx = {0};
    AT(_axs_fixture(&fx) == 0);
    DvzAxisScaleDesc log10d = _log_desc(10.0, DVZ_AXIS_SCALE_NONPOSITIVE_CLIP);
    AT(dvz_panel_set_scale(fx.panel, DVZ_DIM_X, &log10d) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_X, 1.0, 1000.0) == DVZ_OK);
    AT(dvz_panel_set_domain(fx.panel, DVZ_DIM_Y, 0.0, 1.0) == DVZ_OK);
    DvzVisual* points = dvz_point(fx.scene, 0);
    AT(points != NULL);
    const vec3 pos[3] = {{10.0f, 0.25f, 0.0f}, {100.0f, 0.75f, 0.0f}, {1.0f, 0.5f, 0.0f}};
    AT(dvz_visual_set_data(points, "position", pos, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(fx.panel, points, NULL) == DVZ_OK);

    // The positive points span x in [1, 100], two decades: the bounds are evenly split by 10.
    // Expected positions are taken in bounds space (the bounds use the panel rectangle, which
    // differs from the axis-inset plot rectangle of data_to_position, on linear panels too).
    DvzBounds bounds = {0};
    AT(dvz_panel_visual_bounds(fx.panel, points, DVZ_BOUNDS_SPACE_SCREEN, &bounds) == DVZ_OK);
    const double b1 = bounds.min[0], b100 = bounds.max[0];
    const double decade = 0.5 * (b100 - b1);
    AT(decade > 10.0);
    double p1[2] = {0}, p10[2] = {0}, p100[2] = {0};
    AT(dvz_panel_data_to_position(
        fx.panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){1.0, 0.5}, p1));
    AT(dvz_panel_data_to_position(
        fx.panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){10.0, 0.5}, p10));
    AT(dvz_panel_data_to_position(
        fx.panel, DVZ_PANEL_COORD_FIGURE_PX, (const double[2]){100.0, 0.5}, p100));
    AT(fabs((p10[0] - p1[0]) - (p100[0] - p10[0])) < 0.5);

    // Points at x = 10, 100 and -5: the bounds cover the drawn points at 10 and 100 (minpos 10)
    // and stop there instead of reaching the clip sentinel of -5 far to the left (NLA-03).
    const vec3 pos2[3] = {{10.0f, 0.25f, 0.0f}, {100.0f, 0.75f, 0.0f}, {-5.0f, 0.5f, 0.0f}};
    AT(dvz_visual_set_data(points, "position", pos2, 3) == DVZ_OK);
    AT(dvz_panel_visual_bounds(fx.panel, points, DVZ_BOUNDS_SPACE_SCREEN, &bounds) == DVZ_OK);
    if (fabs(bounds.min[0] - (b1 + decade)) >= 0.5 || fabs(bounds.max[0] - b100) >= 0.5)
        log_error("minpos bounds x [%.2f, %.2f], expected [%.2f, %.2f]", bounds.min[0],
                  bounds.max[0], b1 + decade, b100);
    AT(fabs(bounds.min[0] - (b1 + decade)) < 0.5);
    AT(fabs(bounds.max[0] - b100) < 0.5);
    // The linear y extent covers all three points, the masked-on-x one included.
    AT(bounds.max[1] - bounds.min[1] > 10.0);

    // Negative control: no positive x at all gives no log screen bounds.
    const vec3 pos3[2] = {{-10.0f, 0.25f, 0.0f}, {0.0f, 0.75f, 0.0f}};
    AT(dvz_visual_set_data(points, "position", pos3, 2) == DVZ_OK);
    AT(dvz_panel_visual_bounds(fx.panel, points, DVZ_BOUNDS_SPACE_SCREEN, &bounds) != DVZ_OK);
    AT(dvz_visual_set_data(points, "position", pos2, 3) == DVZ_OK);
    // Visual-space bounds stay in source values.
    AT(dvz_panel_visual_bounds(fx.panel, points, DVZ_BOUNDS_SPACE_VISUAL, &bounds) == DVZ_OK);
    AT(bounds.min[0] == -5.0 && bounds.max[0] == 100.0);
    dvz_scene_destroy(fx.scene);
    return 0;
}



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

int test_scene_axis_scale(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,axis,scale";

    TST_MODULE(suite, "scene");
    TST_GROUP("axis_scale");

    TST_CASE(test_axis_scale_math);
    TST_CASE(test_axis_scale_panel);
    TST_CASE(test_axis_scale_link);
    TST_CASE(test_axis_scale_view_roundtrip);
    TST_CASE(test_axis_scale_log_ticks);
    TST_CASE(test_axis_scale_log_labels);
    TST_CASE(test_axis_scale_symlog_ticks);
    TST_CASE(test_axis_scale_tick_policy_abi);
    TST_CASE(test_axis_scale_linear_unchanged);
    TST_CASE(test_axis_scale_screen_bounds);
    return 0;
}
