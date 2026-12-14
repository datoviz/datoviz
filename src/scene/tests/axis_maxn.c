/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* MAXN_INTEGER_V1 major locator, committed major tick state and mirror marks. */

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
#include <string.h>

static DvzAxisTickPolicy _maxn(void)
{
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.major_locator = DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1;
    return p;
}

static void _no_minors(DvzAxis* axis)
{
    DvzAxisStyle style = axis->style;
    style.show_minor_ticks = false;
    style.show_minor_grid = false;
    ANN(axis);
    if (dvz_axis_set_style(axis, &style) != DVZ_OK)
        ANN(NULL);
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

static int test_axis_maxn_abi_sizes(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    const uint32_t sizes[3] = {
        (uint32_t)offsetof(DvzAxisTickPolicy, log_numticks),
        (uint32_t)offsetof(DvzAxisTickPolicy, minor_locator),
        (uint32_t)offsetof(DvzAxisTickPolicy, major_locator)};
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzAxisTickPolicy p = dvz_axis_tick_policy();
        p.target_count = 9;
        p.major_locator = 77; /* beyond the caller's size: must be ignored */
        p.struct_size = sizes[i];
        AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
        AT(axis->tick_policy.target_count == 9);
        AT(axis->tick_policy.major_locator == DVZ_AXIS_MAJOR_LOCATOR_NICE);
        AT(axis->tick_policy.struct_size == sizeof(DvzAxisTickPolicy));
        AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE);
    }
    /* V3 keeps today's minor-field validation. */
    DvzAxisTickPolicy bad = dvz_axis_tick_policy();
    bad.struct_size = sizes[2];
    bad.minor_locator = (DvzAxisMinorLocator)9;
    DvzAxisTickPolicy before = axis->tick_policy;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &bad) == DVZ_ERROR);
    bad.minor_locator = DVZ_AXIS_MINOR_LOCATOR_AUTO;
    bad.minor_ndivs = 101;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &bad) == DVZ_ERROR);
    AT(memcmp(&before, &axis->tick_policy, sizeof(before)) == 0);
    /* V4: unknown locator and any non-default parameter in MAXN mode are refused. */
    DvzAxisTickPolicy p = _maxn();
    p.major_locator = 2;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _maxn();
    p.target_count = 9;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _maxn();
    p.min_pixel_spacing = 50;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _maxn();
    p.log_numticks = 4;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    p = _maxn();
    p.minor_locator = DVZ_AXIS_MINOR_LOCATOR_AUTO;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_tick_policy(axis, &p) == DVZ_ERROR);
    AT(memcmp(&before, &axis->tick_policy, sizeof(before)) == 0);
    p = _maxn();
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    AT(_state(axis).status == DVZ_AXIS_MAJOR_STATUS_PENDING);
    /* Explicit and minor ticks are refused on a MAXN axis. */
    double v[2] = {0, 1};
    DvzAxisTicks t = {.struct_size = sizeof(t), .count = 2, .values = v};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_ticks(axis, &t) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_minor_ticks(axis, &t) == DVZ_ERROR);
    AT(!axis->explicit_ticks_enabled && !axis->explicit_minor_enabled);
    /* Bad state ABI. */
    DvzAxisMajorTickState st = {0};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_major_tick_state(axis, &st) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_maxn_3d_polar_refused(TstContext* suite, const TstCase* item)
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
    DvzAxisTickPolicy p = dvz_axis_tick_policy();
    p.target_count = 5;
    AT(dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_OK);
    DvzAxisTickPolicy saved3 = axes->tick_policy[0];
    p.struct_size = (uint32_t)offsetof(DvzAxisTickPolicy, major_locator);
    p.target_count = 7;
    AT(dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_OK);
    AT(axes->tick_policy[0].target_count == 7);
    saved3 = axes->tick_policy[0];
    p = _maxn();
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axes3d_set_tick_policy(axes, DVZ_DIM_X, &p) == DVZ_ERROR);
    AT(memcmp(&saved3, &axes->tick_policy[0], sizeof(saved3)) == 0);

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
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_polar_axes_set_tick_policy(polar, DVZ_DIM_X, &p) == DVZ_ERROR);
    AT(memcmp(&before, &polar->label_axis->tick_policy, sizeof(before)) == 0);
    /* Mirror on a projected panel is refused. */
    DvzAxisMirrorDesc m = dvz_axis_mirror_desc();
    m.parts = DVZ_AXIS_MIRROR_MAJOR_MARKS;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_axis_set_mirror(dvz_panel_axis(pp, DVZ_DIM_X), &m) == DVZ_ERROR);
    dvz_scene_destroy(scene);
    return 0;
}

static bool _resolve(DvzAxis* axis, double a, double b) { return _axis_maxn_resolve(axis, a, b); }

static int test_axis_maxn_resolver(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxisTickPolicy p = _maxn();
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    /* Minor ticks shown: every view is refused for its parameters. */
    AT(!_resolve(axis, -0.5, 19.5) && axis->maxn_reason == DVZ_AXIS_MAJOR_REASON_PARAMETERS);
    _no_minors(axis);
    /* Twenty cells: 0 5 10 15 plus the bounding locations -5 and 20. */
    AT(_resolve(axis, -0.5, 19.5));
    AT(axis->maxn_count == 6 && axis->maxn_values[0] == -5 && axis->maxn_values[5] == 20);
    AT(strcmp(
           axis->maxn_labels[0], "\xE2\x88\x92"
                                 "5") == 0);
    AT(strcmp(axis->maxn_labels[2], "5") == 0);
    uint64_t g = axis->maxn_generation;
    /* Reversed range: same readings. */
    AT(_resolve(axis, 19.5, -0.5));
    AT(axis->maxn_count == 6 && axis->maxn_values[1] == 0 && axis->maxn_generation == g + 1);
    /* Fifteen cells: integer steps of 2. */
    AT(_resolve(axis, -0.5, 14.5));
    AT(axis->maxn_values[1] == 0 && axis->maxn_values[2] == 2);
    /* Subunit zoom admits fractional steps with adaptive places. */
    AT(_resolve(axis, 2.1, 2.9));
    AT(axis->maxn_values[1] - axis->maxn_values[0] < 1);
    AT(strchr(axis->maxn_labels[1], '.') != NULL);
    /* Refusals clear every reading and report a reason. */
    const double bad[][2] = {{NAN, 0},  {0, INFINITY}, {0, 32769},   {1, 1},
                             {0, 1e-6}, {120, 120.1},  {-5e-5, 5e-5}};
    const uint32_t why[] = {DVZ_AXIS_MAJOR_REASON_DOMAIN, DVZ_AXIS_MAJOR_REASON_DOMAIN,
                            DVZ_AXIS_MAJOR_REASON_DOMAIN, DVZ_AXIS_MAJOR_REASON_SPAN,
                            DVZ_AXIS_MAJOR_REASON_SPAN,   DVZ_AXIS_MAJOR_REASON_CENTER,
                            DVZ_AXIS_MAJOR_REASON_LABEL};
    for (uint32_t i = 0; i < sizeof(why) / sizeof(why[0]); i++)
    {
        AT(_resolve(axis, -0.5, 19.5));
        AT(!_resolve(axis, bad[i][0], bad[i][1]));
        AT(axis->maxn_status == DVZ_AXIS_MAJOR_STATUS_REFUSED && axis->maxn_reason == why[i]);
        AT(axis->maxn_count == 0 && axis->maxn_values[0] == 0 && axis->maxn_labels[0][0] == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}

static int test_axis_maxn_frame_and_mirror(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -0.5, 19.5) == DVZ_OK);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -0.5, 19.5) == DVZ_OK);
    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxisTickPolicy p = _maxn();
    AT(dvz_axis_set_tick_policy(axis, &p) == DVZ_OK);
    _no_minors(axis);
    AT(dvz_axis_set_side(axis, DVZ_AXIS_SIDE_TOP) == DVZ_OK);
    DvzAxisMirrorDesc m = dvz_axis_mirror_desc();
    m.parts = 4;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_mirror(axis, &m) == DVZ_ERROR);
    m.parts = DVZ_AXIS_MIRROR_MAJOR_MARKS | DVZ_AXIS_MIRROR_SPINE;
    m.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_axis_set_mirror(axis, &m) == DVZ_ERROR);
    m.flags = 0;
    AT(dvz_axis_set_mirror(axis, &m) == DVZ_OK);
    float bottom_before = panel->axis_reserve.bottom_px;
    _scene_prepare_axis_visuals(figure);
    DvzAxisMajorTickState st = _state(axis);
    AT(st.status == DVZ_AXIS_MAJOR_STATUS_OK && st.count == 6 && st.generation >= 1);
    AT(st.values[1] == 0 && strcmp(st.labels[3], "10") == 0);
    AT(axis->tick_count == st.count);
    for (uint32_t i = 0; i < st.count; i++)
        AT(axis->ticks[i] == st.values[i]);
    AT(panel->axis_reserve.bottom_px >= bottom_before);
    AT(panel->axis_reserve.bottom_px > 0);
    /* Labels drawn are exactly the committed labels of the visible ticks. */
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
    AT(labelled == 4);
    /* A view change regenerates one array for both sides. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -0.5, 14.5) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    DvzAxisMajorTickState st2 = _state(axis);
    AT(st2.status == DVZ_AXIS_MAJOR_STATUS_OK && st2.generation > st.generation);
    AT(st2.values[2] == 2 && axis->ticks[2] == 2);
    /* A refused view draws no major tick or label and keeps nothing from the previous view. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, 120, 120.1) == DVZ_OK);
    _scene_prepare_axis_visuals(figure);
    DvzAxisMajorTickState st3 = _state(axis);
    AT(st3.status == DVZ_AXIS_MAJOR_STATUS_REFUSED && st3.reason == DVZ_AXIS_MAJOR_REASON_CENTER);
    AT(st3.count == 0 && axis->tick_count == 0);
    for (uint32_t i = 0; i < axis->text_count; i++)
        AT(!axis->text_tick_valid[i]);
    /* Mirror side occupied: refused, previous mirror kept. */
    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -0.5, 19.5) == DVZ_OK);
    DvzAxis* ya = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(dvz_axis_set_mirror(ya, &m) == DVZ_OK);
    AT(ya->mirror_parts == m.parts);
    AT(dvz_axis_set_mirror(ya, NULL) == DVZ_OK && ya->mirror_parts == 0);
    dvz_scene_destroy(scene);
    return 0;
}

int test_scene_axis_maxn(TstSuite* suite)
{
    const char* tags = "scene";
    TST_MODULE(suite, "scene");
    TST_GROUP("axis-maxn");
    TST_CASE(test_axis_maxn_abi_sizes);
    TST_CASE(test_axis_maxn_3d_polar_refused);
    TST_CASE(test_axis_maxn_resolver);
    TST_CASE(test_axis_maxn_frame_and_mirror);
    return 0;
}
