/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* MULTIPLE_V1 major and MULTIPLE minor locators and the FIXED_V1 / PERCENT_V1 label formats,
 * checked against tables generated from Matplotlib 3.11.2 (axis_multiple_golden.h). */

#include "_assertions.h"
#include "_scene.h"
#include "annotation/axes3d_internal.h"
#include "annotation/axis_internal.h"
#include "annotation/polar_axes_internal.h"
#include "annotation/prepare_internal.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "axis_multiple_golden.h"

#define N_ITEMS(a) (sizeof(a) / sizeof((a)[0]))

static DvzAxisTickPolicy _multiple(double base, double offset, double minor_base)
{
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.major_locator = DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1;
    p.major_base = base;
    p.major_offset = offset;
    p.label_format = DVZ_AXIS_LABEL_FORMAT_FIXED_V1;
    p.label_decimals = 0;
    if (minor_base > 0)
    {
        p.minor_locator = DVZ_AXIS_MINOR_LOCATOR_MULTIPLE;
        p.minor_base = minor_base;
    }
    return p;
}

static DvzAxisTickPolicy _percent(double xmax, int32_t decimals)
{
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.label_format = DVZ_AXIS_LABEL_FORMAT_PERCENT_V1;
    p.label_decimals = decimals;
    p.label_xmax = xmax;
    p.label_symbol[0] = '%';
    return p;
}

static DvzAxisMajorTickState _state(DvzAxis* axis)
{
    DvzAxisMajorTickState st = {0};
    st.struct_size = sizeof(st);
    ANN(axis);
    if (dvz_axis_major_tick_state(axis, &st) != DVZ_OK)
        st.status = 99;
    return st;
}

static int test_axis_multiple_policy(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    /* V4 size (before label_format): fields beyond the caller's size are ignored. */
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.struct_size = (uint32_t)offsetof(DvzAxisTickPolicy, label_format);
    p.label_format = 77;
    p.major_base = -1;
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    AT(axis->tick_policy.label_format == DVZ_AXIS_LABEL_FORMAT_DEFAULT);
    AT(axis->tick_policy.major_base == 0 && axis->tick_policy.struct_size == sizeof(p));
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE);
    DvzAxisTickPolicy before = axis->tick_policy;
    /* Invalid MULTIPLE_V1 parameters. */
    const double bad_base[] = {0.0, -1.0, NAN, INFINITY};
    for (uint32_t i = 0; i < N_ITEMS(bad_base); i++)
    {
        p = _multiple(bad_base[i], 0, 0);
        AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    }
    p = _multiple(1, NAN, 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _multiple(1, 0, 0);
    p.label_format = DVZ_AXIS_LABEL_FORMAT_DEFAULT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _multiple(1, 0, 0);
    p.target_count = 9;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _multiple(1, 0, 0);
    p.minor_locator = DVZ_AXIS_MINOR_LOCATOR_AUTO;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _multiple(1, 0, -2);
    p.minor_locator = DVZ_AXIS_MINOR_LOCATOR_MULTIPLE;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    /* Parameters without their locator, MULTIPLE minors without MULTIPLE_V1 majors. */
    p = dvz_axis_tick_policy();
    p.major_base = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = dvz_axis_tick_policy();
    p.minor_locator = DVZ_AXIS_MINOR_LOCATOR_MULTIPLE;
    p.minor_base = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = dvz_axis_tick_policy();
    p.major_locator = DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1;
    p.label_format = DVZ_AXIS_LABEL_FORMAT_FIXED_V1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    /* Invalid label formats. */
    p = _percent(0.0, -1);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _percent(1.0, -2);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _percent(1.0, 16);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _percent(1.0, 1);
    memset(p.label_symbol, 'x', sizeof(p.label_symbol));
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _multiple(1, 0, 0);
    p.label_decimals = -1; /* automatic decimals are PERCENT_V1 only */
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = dvz_axis_tick_policy();
    p.label_decimals = 2; /* format fields need a format */
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = dvz_axis_tick_policy();
    p.label_format = 9;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    AT(memcmp(&before, &axis->tick_policy, sizeof(before)) == 0);
    /* Valid: committed mode, explicit ticks refused. */
    p = _multiple(20, 0, 5);
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_PENDING);
    double v[2] = {0, 1};
    DvzAxisTicks t = {.struct_size = sizeof(t), .count = 2, .values = v};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_ticks(axis, &t) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_minor_ticks(axis, &t) == DVZ_ERROR);
    /* Back to NICE / default labels: not applicable again. */
    p = dvz_axis_tick_policy();
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE);
    /* Older minor tick state callers keep the counts only. */
    DvzAxisMinorTickState ms = {0};
    ms.struct_size = (uint32_t)offsetof(DvzAxisMinorTickState, values);
    AT(dvz_axis_minor_tick_state(axis, &ms) == DVZ_OK);
    AT(ms.struct_size == (uint32_t)offsetof(DvzAxisMinorTickState, values));
    ms.struct_size = 4;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_minor_tick_state(axis, &ms) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_multiple_3d_polar_refused(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* p3 = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.5f, 1});
    DvzPanelView3DDesc v3 = dvz_panel_view3d_desc();
    v3.view.eye[0] = 3.0f;
    v3.view.eye[1] = 3.0f;
    v3.view.eye[2] = 3.0f;
    v3.view.up[2] = 1.0f;
    v3.view.up[1] = 0.0f;
    v3.projection.type = DVZ_CAMERA_PERSPECTIVE;
    v3.projection.fov_y = 0.62f;
    v3.projection.near_clip = 0.05f;
    v3.projection.far_clip = 100.0f;
    AT(dvz_panel_set_view3d_desc(p3, &v3) == DVZ_OK);
    DvzPanelDataBox3D box = dvz_panel_data_box3d_desc();
    for (uint32_t d = 0; d < 3; d++)
    {
        box.limits[d][0] = -1;
        box.limits[d][1] = 1;
        box.box_aspect[d] = 1;
    }
    AT(dvz_panel_set_data_box3d(p3, &box) == DVZ_OK);
    DvzAxes3D* axes = dvz_panel_axes3d(p3);
    ANN(axes);
    DvzAxisTickPolicy p = _multiple(1, 0, 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_ERROR);
    p = _percent(1, -1);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_ERROR);
    /* V4 3D callers stay accepted. */
    p = dvz_axis_tick_policy();
    p.struct_size = (uint32_t)offsetof(DvzAxisTickPolicy, label_format);
    AT(dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_OK);
    DvzPanel* pp = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0, 0.5f, 1});
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.mode = DVZ_PANEL_VIEW2D_CONTAIN;
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    view.padding = 0.0;
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = 0;
    view.domain_x[1] = 6.283185307179586;
    view.domain_y[0] = 0;
    view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(pp, &view) == DVZ_OK);
    DvzCoordTransformDesc ct = dvz_coord_transform_desc();
    ct.kind = DVZ_COORD_TRANSFORM_POLAR;
    ct.params[0] = 0;
    ct.params[1] = 1;
    ct.params[2] = NAN;
    AT(dvz_panel_set_coord_transform(pp, &ct) == DVZ_OK);
    DvzPolarAxes* polar = dvz_panel_polar_axes(pp);
    ANN(polar);
    DvzAxisTickPolicy before = polar->label_axis->tick_policy;
    p = _percent(1, 0);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_polar_axes_set_tick_policy(polar, DVZ_DIM_X, &p) == DVZ_ERROR);
    AT(memcmp(&before, &polar->label_axis->tick_policy, sizeof(before)) == 0);
    /* Scaled axes are refused too. */
    DvzPanel* pl = dvz_panel(figure, &(DvzPanelDesc){0, 0, 0.2f, 0.2f});
    AT(dvz_panel_set_domain(pl, DVZ_DIM_Y, 1, 100) == DVZ_OK);
    DvzAxis* ya = dvz_panel_axis(pl, DVZ_DIM_Y);
    DvzAxisScaleDesc scale = dvz_axis_scale_desc();
    scale.kind = DVZ_AXIS_SCALE_LOG;
    scale.base = 10;
    AT(dvz_panel_set_scale(pl, DVZ_DIM_Y, &scale) == DVZ_OK);
    {
        p = _multiple(1, 0, 0);
        AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(ya, &p) == DVZ_ERROR);
    }
    dvz_scene_destroy(scene);
    return 0;
}

/* C1/C2: the drawn majors and minors equal Matplotlib's, including reversed views. */
static int test_axis_multiple_golden(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    for (uint32_t c = 0; c < N_ITEMS(GOLD_MULTIPLE); c++)
    {
        const GoldMultiple* g = &GOLD_MULTIPLE[c];
        AT(dvz_panel_set_domain(panel, DVZ_DIM_X, g->lo, g->hi) == DVZ_OK);
        DvzAxisTickPolicy p = _multiple(g->base, g->offset, g->minor_base);
        p.label_decimals = 3;
        AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
        _scene_prepare_axis_visuals(figure);
        DvzAxisMajorTickState st = _state(axis);
        AT(st.status == DVZ_AXIS_MAJOR_STATUS_OK);
        AT(st.locator == DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1);
        AT(st.count == g->nmaj && axis->tick_count == g->nmaj);
        for (uint32_t i = 0; i < g->nmaj; i++)
            AT(st.values[i] == g->major[i] && axis->ticks[i] == g->major[i]);
        DvzAxisMinorTickState ms = {0};
        ms.struct_size = sizeof(ms);
        AT(dvz_axis_minor_tick_state(axis, &ms) == DVZ_OK);
        if (g->minor_base > 0)
        {
            AT(ms.resolved == 1 && ms.status == DVZ_AXIS_MINOR_STATUS_OK);
            AT(ms.count == g->nmin);
            for (uint32_t i = 0; i < g->nmin; i++)
                AT(ms.values[i] == g->minor[i]);
        }
    }
    dvz_scene_destroy(scene);
    return 0;
}

/* Over the committed capacity: the view is refused, nothing drawn, nothing clipped. */
static int test_axis_multiple_overflow(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 100) == DVZ_OK);
    DvzAxisTickPolicy p = _multiple(20, 0, 5);
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_OK);
    const double spans[] = {DVZ_AXIS_MAX_MAJOR_STATE * 20.0, 1e6};
    for (uint32_t i = 0; i < N_ITEMS(spans); i++)
    {
        AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, spans[i]) == DVZ_OK);
        _scene_prepare_axis_visuals(figure);
        DvzAxisMajorTickState st = _state(axis);
        AT(st.status == DVZ_AXIS_MAJOR_STATUS_REFUSED);
        AT(st.reason == DVZ_AXIS_MAJOR_REASON_COUNT);
        AT(st.count == 0 && axis->tick_count == 0);
        AT(axis->minor_tick_count == 0);
        for (uint32_t j = 0; j < axis->text_count; j++)
            AT(!axis->text_tick_valid[j]);
    }
    /* Back inside capacity: committed again. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 0, 100) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_OK && _state(axis).count == 6);
    dvz_scene_destroy(scene);
    return 0;
}

/* C3/C4/C6: percent labels and the automatic decimals rule at its switch points. */
static int test_axis_percent_golden(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    char label[DVZ_AXIS_MAJOR_LABEL_SIZE] = {0};
    for (uint32_t i = 0; i < N_ITEMS(GOLD_PERCENT); i++)
    {
        const GoldPercent* g = &GOLD_PERCENT[i];
        DvzAxisTickPolicy p = _percent(g->xmax, -1);
        p.label_ascii_minus = 1; /* format_pct output, before fix_minus */
        AT(_axis_format_label(&p, g->x, g->lo, g->hi, label));
        AT(strcmp(label, g->label) == 0);
        /* An inverted view gets the same decimals. */
        AT(_axis_format_label(&p, g->x, g->hi, g->lo, label));
        AT(strcmp(label, g->label) == 0);
    }
    AT(_axis_percent_auto_decimals(1.0, 0.0, 0.0) == 0);
    AT(_axis_percent_auto_decimals(-1.0, 0.0, 1.0) == 0);
    AT(_axis_percent_auto_decimals(1.0, 0.0, 1e-9) == 5);
    AT(_axis_percent_auto_decimals(1.0, 0.0, 1e9) == 0);
    return 0;
}

/* C5/C6: negative zero and the minus choice. */
static int test_axis_label_minus(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    char label[DVZ_AXIS_MAJOR_LABEL_SIZE] = {0};
    for (uint32_t i = 0; i < N_ITEMS(GOLD_MINUS); i++)
    {
        const GoldMinus* g = &GOLD_MINUS[i];
        DvzAxisTickPolicy p = dvz_axis_tick_policy();
        if (strcmp(g->fmt, "pct1") == 0)
            p = _percent(1.0, 1);
        else
        {
            p.label_format = DVZ_AXIS_LABEL_FORMAT_FIXED_V1;
            p.label_decimals = 0;
        }
        p.label_ascii_minus = strcmp(g->fmt, "fixed0_ascii") == 0 ? 1u : 0u;
        AT(_axis_format_label(&p, g->x, 0.0, 1.0, label));
        AT(strcmp(label, g->label) == 0);
    }
    /* Not finite, or too long for the committed label: refused. */
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.label_format = DVZ_AXIS_LABEL_FORMAT_FIXED_V1;
    p.label_decimals = 15;
    AT(!_axis_format_label(&p, NAN, 0, 1, label));
    AT(!_axis_format_label(&p, -1e20, 0, 1, label));
    return 0;
}

/* Formatted NICE axis (PercentFormatter on AutoLocator positions): committed labels drawn. */
static int test_axis_percent_frame(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 0.35) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    DvzAxisTickPolicy p = _percent(1.0, -1);
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    DvzAxisMajorTickState st = _state(axis);
    AT(st.status == DVZ_AXIS_MAJOR_STATUS_OK && st.count >= 2);
    AT(st.locator == DVZ_AXIS_MAJOR_LOCATOR_NICE);
    char expected[DVZ_AXIS_MAJOR_LABEL_SIZE] = {0};
    for (uint32_t i = 0; i < st.count; i++)
    {
        AT(st.values[i] >= 0.0 - 1e-12 && st.values[i] <= 0.35 + 1e-12);
        AT(_axis_format_label(&p, st.values[i], 0.0, 0.35, expected));
        AT(strcmp(st.labels[i], expected) == 0);
        AT(strchr(st.labels[i], '%') != NULL);
    }
    uint32_t labelled = 0;
    for (uint32_t i = 0; i < axis->text_count; i++)
        if (axis->text_tick_valid[i])
        {
            bool found = false;
            for (uint32_t j = 0; j < st.count; j++)
                found = found || (axis->text_tick_values[i] == st.values[j] &&
                                  strcmp(axis->text_labels[i], st.labels[j]) == 0);
            AT(found);
            labelled++;
        }
    AT(labelled == st.count);
    dvz_scene_destroy(scene);
    return 0;
}

int test_scene_axis_multiple(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("axis-multiple");
    TST_CASE(test_axis_multiple_policy);
    TST_CASE(test_axis_multiple_3d_polar_refused);
    TST_CASE(test_axis_multiple_golden);
    TST_CASE(test_axis_multiple_overflow);
    TST_CASE(test_axis_percent_golden);
    TST_CASE(test_axis_label_minus);
    TST_CASE(test_axis_percent_frame);
    return 0;
}
