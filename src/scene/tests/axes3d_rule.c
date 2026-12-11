/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D axes selection rule conformance tests (ARCH-3D-1 stage 3D-2)                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "annotation/axes3d_internal.h"
#include "axes3d_reference_fixture.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzAxes3DRuleInput _axes3d_ref_input(const Axes3DReferenceView* view)
{
    DvzAxes3DRuleInput input = {0};
    memcpy(input.limits, AXES3D_REF_LIMITS, sizeof(input.limits));
    memcpy(input.data_to_eye, view->eye, sizeof(input.data_to_eye));
    memcpy(input.data_to_clip, view->clip, sizeof(input.data_to_clip));
    input.viewport_px[0] = AXES3D_REF_VIEWPORT[0];
    input.viewport_px[1] = AXES3D_REF_VIEWPORT[1];
    return input;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

int test_axes3d_rule_reference_conformance(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    uint32_t checked[3] = {0};
    double max_outward = 0.0;
    double max_angle = 0.0;
    double max_length = 0.0;
    for (uint32_t v = 0; v < AXES3D_REF_VIEW_COUNT; v++)
    {
        const Axes3DReferenceView* view = &AXES3D_REF_VIEWS[v];
        DvzAxes3DRuleInput input = _axes3d_ref_input(view);
        DvzAxes3DRuleAxis axes[3] = {0};
        AT(_axes3d_rule_select(&input, axes) == DVZ_AXES3D_STATUS_OK);
        for (uint32_t a = 0; a < 3; a++)
        {
            const DvzAxes3DRuleAxis* got = &axes[a];
            if ((int)got->far_side != view->far_side[a] ||
                (int)got->edge_side[0] != view->tick_edge[a][0] ||
                (int)got->edge_side[1] != view->tick_edge[a][1])
            {
                log_error(
                    "axes3d conformance: %s az=%g el=%g axis %u: far %u edge (%u, %u), reference "
                    "far %d edge (%d, %d)",
                    view->ortho ? "ortho" : "persp", view->az, view->el, a, got->far_side,
                    got->edge_side[0], got->edge_side[1], view->far_side[a], view->tick_edge[a][0],
                    view->tick_edge[a][1]);
                return 1;
            }
            AT(got->tick_edge == (got->edge_side[0] | (got->edge_side[1] << 1)));
            max_outward = fmax(max_outward, fabs(got->outward_px[0] - view->outward[a][0]));
            max_outward = fmax(max_outward, fabs(got->outward_px[1] - view->outward[a][1]));
            max_angle = fmax(max_angle, fabs(got->label_angle_deg - view->rotation[a]));
            max_length = fmax(max_length, fabs(got->edge_length_px - view->length[a]));
            AT((int)got->tick_target == view->target[a]);
            AT((int)got->labels_hidden == view->hidden[a]);
            AT(got->label_angle_deg > -75.0 && got->label_angle_deg <= 105.0);
        }
        checked[view->group]++;
    }
    log_info(
        "axes3d conformance: %u logged, %u sweep, %u fold views; max |d outward| %.3g, "
        "max |d angle| %.3g deg, max |d length| %.3g px",
        checked[0], checked[1], checked[2], max_outward, max_angle, max_length);
    // 9 logged prototype views plus the edge-rejection view, in both projections where logged.
    AT(checked[0] == 10);
    // Rotation sweep of the draft ADR: azimuth every 15 degrees, elevations -60, 0, 30, 89, both
    // projections.
    AT(checked[1] == 2 * 4 * 24);
    AT(checked[2] > 0);
    // Value tolerances of the draft ADR.
    AT(max_outward <= 1e-6);
    AT(max_angle <= 0.01);
    AT(max_length <= 1e-3);
    return 0;
}



int test_axes3d_rule_label_fold_continuity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    // Elevation through 0 and the Z edge across the screen centre: the Z label stays in
    // (-75, 105] and never flips by 180 degrees between neighbouring views.
    uint32_t pairs = 0;
    for (uint32_t v = 1; v < AXES3D_REF_VIEW_COUNT; v++)
    {
        const Axes3DReferenceView* prev = &AXES3D_REF_VIEWS[v - 1];
        const Axes3DReferenceView* view = &AXES3D_REF_VIEWS[v];
        if (prev->group != 2 || view->group != 2 || prev->ortho != view->ortho)
            continue;
        bool same_series = (prev->az == view->az) || (prev->el == view->el);
        if (!same_series)
            continue;
        DvzAxes3DRuleInput a = _axes3d_ref_input(prev);
        DvzAxes3DRuleInput b = _axes3d_ref_input(view);
        DvzAxes3DRuleAxis sa[3] = {0};
        DvzAxes3DRuleAxis sb[3] = {0};
        AT(_axes3d_rule_select(&a, sa) == DVZ_AXES3D_STATUS_OK);
        AT(_axes3d_rule_select(&b, sb) == DVZ_AXES3D_STATUS_OK);
        AT(sb[2].label_angle_deg > -75.0 && sb[2].label_angle_deg <= 105.0);
        AT(fabs(sb[2].label_angle_deg - sa[2].label_angle_deg) < 90.0);
        pairs++;
    }
    AT(pairs >= 10);
    return 0;
}



int test_axes3d_rule_helpers_match_reference(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    const double degs[] = {-90.0, -75.0, -74.9, 0.0, 89.7, 90.0, 104.9, 105.0, 180.0, 270.0};
    for (uint32_t i = 0; i < sizeof(degs) / sizeof(degs[0]); i++)
    {
        double f = _axes3d_fold_label_angle(degs[i]);
        AT(f > -75.0 && f <= 105.0);
        AT(fabs(sin((f - degs[i]) * 3.14159265358979323846 / 180.0)) < 1e-9);
    }
    float anchor[2] = {0};
    _axes3d_tick_label_anchor((double[2]){0.0, 1.0}, anchor);
    AT(anchor[0] == 0.5f && anchor[1] == 0.0f); // below the edge: top centre
    _axes3d_tick_label_anchor((double[2]){-1.0, 0.0}, anchor);
    AT(anchor[0] == 1.0f && anchor[1] == 0.5f); // left of the edge: right middle
    _axes3d_tick_label_anchor((double[2]){0.6, 0.8}, anchor);
    AT(fabsf(anchor[0] - 0.125f) < 1e-6f && anchor[1] == 0.0f); // diagonal: corner side

    const float boxes[3][4] = {{0, 0, 10, 10}, {5, 5, 15, 15}, {20, 0, 30, 10}};
    const bool candidate[3] = {true, true, true};
    bool kept[3] = {0};
    AT(_axes3d_cull_boxes(boxes, candidate, 3, kept) == 1);
    AT(kept[0] && !kept[1] && kept[2]);
    // Axis labels (non-candidates) are never culled and do not block tick labels.
    const bool mixed[3] = {false, true, true};
    AT(_axes3d_cull_boxes(boxes, mixed, 3, kept) == 0);
    AT(kept[0] && kept[1] && kept[2]);

    double rotated[2] = {0};
    _axes3d_counter_rotate_offset((double[2]){10.0, 0.0}, 90.0, rotated);
    AT(fabs(rotated[0]) < 1e-12 && fabs(rotated[1] - 10.0) < 1e-12);

    // Axis label distance: horizontal outward, unrotated label.
    double d = _axes3d_axis_label_distance(
        (double[2]){1.0, 0.0}, 0.0, 40.0, 16.0, 30.0, 13.0, 6.0, 4.0, 8.0);
    AT(fabs(d - (6.0 + 4.0 + 30.0 + 8.0 + 20.0)) < 1e-12);
    return 0;
}



int test_axes3d_rule_failure_status(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    const Axes3DReferenceView* view = &AXES3D_REF_VIEWS[0];
    DvzAxes3DRuleAxis axes[3] = {0};

    // A camera inside the box: some corner is behind it.
    DvzAxes3DRuleInput behind = _axes3d_ref_input(view);
    // Shift DATA so the box surrounds the eye: translate eye space along -z by the eye depth of
    // the box centre (the camera ends up at the centre).
    double centre[3] = {0.0, 0.0, 0.25};
    double depth = _axes3d_depth(&behind, centre);
    AT(depth > 0.0);
    behind.data_to_eye[3][2] += depth;
    AT(_axes3d_rule_select(&behind, axes) == DVZ_AXES3D_STATUS_BEHIND_CAMERA);

    DvzAxes3DRuleInput bad = _axes3d_ref_input(view);
    bad.data_to_clip[0][0] = NAN;
    AT(_axes3d_rule_select(&bad, axes) == DVZ_AXES3D_STATUS_DEGENERATE);

    bad = _axes3d_ref_input(view);
    bad.viewport_px[0] = 0.0;
    AT(_axes3d_rule_select(&bad, axes) == DVZ_AXES3D_STATUS_DEGENERATE);

    bad = _axes3d_ref_input(view);
    bad.limits[1][0] = bad.limits[1][1];
    AT(_axes3d_rule_select(&bad, axes) == DVZ_AXES3D_STATUS_DEGENERATE);

    bad = _axes3d_ref_input(view);
    bad.limits[2][0] = INFINITY;
    AT(_axes3d_rule_select(&bad, axes) == DVZ_AXES3D_STATUS_DEGENERATE);
    return 0;
}



/* Native off-centre fixture (not from the reference corpus): a look-at camera in float64. */
static void
_ar_camera(const double eye[3], const double target[3], bool ortho, DvzAxes3DRuleInput* out)
{
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0; i < 3; i++)
    {
        out->limits[i][0] = 0.0;
        out->limits[i][1] = 1.0;
    }
    double f[3], s[3], u[3];
    const double up[3] = {0.0, 0.0, 1.0};
    double n = 0.0;
    for (uint32_t i = 0; i < 3; i++)
    {
        f[i] = target[i] - eye[i];
        n += f[i] * f[i];
    }
    n = sqrt(n);
    for (uint32_t i = 0; i < 3; i++)
        f[i] /= n;
    s[0] = f[1] * up[2] - f[2] * up[1];
    s[1] = f[2] * up[0] - f[0] * up[2];
    s[2] = f[0] * up[1] - f[1] * up[0];
    n = sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (uint32_t i = 0; i < 3; i++)
        s[i] /= n;
    u[0] = s[1] * f[2] - s[2] * f[1];
    u[1] = s[2] * f[0] - s[0] * f[2];
    u[2] = s[0] * f[1] - s[1] * f[0];
    double view[4][4] = {{0}};
    for (uint32_t c = 0; c < 3; c++)
    {
        view[c][0] = s[c];
        view[c][1] = u[c];
        view[c][2] = -f[c];
    }
    view[3][0] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    view[3][1] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    view[3][2] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
    view[3][3] = 1.0;
    const double aspect = 4.0 / 3.0, near = 0.05, far = 100.0;
    double proj[4][4] = {{0}};
    if (ortho)
    {
        const double h = 3.0;
        proj[0][0] = 2.0 / (h * aspect);
        proj[1][1] = 2.0 / h;
        proj[2][2] = -2.0 / (far - near);
        proj[3][2] = -(far + near) / (far - near);
        proj[3][3] = 1.0;
    }
    else
    {
        const double t = 1.0 / tan(0.45);
        proj[0][0] = t / aspect;
        proj[1][1] = t;
        proj[2][2] = -(far + near) / (far - near);
        proj[2][3] = -1.0;
        proj[3][2] = -2.0 * far * near / (far - near);
    }
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
        {
            double a = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                a += proj[k][r] * view[c][k];
            out->data_to_clip[c][r] = a;
            out->data_to_eye[c][r] = view[c][r];
        }
    out->viewport_px[0] = 800.0;
    out->viewport_px[1] = 600.0;
}


/* The reference forward-depth far side (axes3d_far_panes_v1 without the native amendment). */
static uint32_t _ar_depth_far(const DvzAxes3DRuleInput* input, uint32_t i)
{
    double plo[3] = {0.5, 0.5, 0.5}, phi[3] = {0.5, 0.5, 0.5};
    plo[i] = input->limits[i][0];
    phi[i] = input->limits[i][1];
    double dlo = _axes3d_depth(input, plo), dhi = _axes3d_depth(input, phi);
    return dhi - dlo > 1e-9 * fmax(fabs(dlo), fabs(dhi)) ? 1u : 0u;
}



/**
 * Native amendment: with a panned perspective target, a far pane is the box face on the other
 * side from the eye whenever the eye is outside that axis slab; forward depth decides inside the
 * slab and in orthographic projection, and centred targets are unchanged.
 */
int test_axes3d_rule_offcentre_perspective(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzAxes3DRuleAxis axes[3] = {0};

    // The audit case: eye beyond x = 1, target panned to x = 2.3 (forward.x > 0).
    const double eye[3] = {1.5, -4.0, 0.5}, target[3] = {2.3, 0.0, 0.5};
    DvzAxes3DRuleInput input = {0};
    _ar_camera(eye, target, false, &input);
    AT(_ar_depth_far(&input, 0) == 1u); // forward depth alone picks the near face
    AT(_axes3d_rule_select(&input, axes) == DVZ_AXES3D_STATUS_OK);
    AT(axes[0].far_side == 0u && axes[1].far_side == 1u);
    double e[3] = {0};
    AT(_axes3d_perspective_eye(&input, e));
    for (uint32_t k = 0; k < 3; k++)
        AC(e[k], eye[k], 1e-9);

    // Orthographic keeps forward depth (the view direction decides the back faces).
    _ar_camera(eye, target, true, &input);
    AT(!_axes3d_perspective_eye(&input, e));
    AT(_axes3d_rule_select(&input, axes) == DVZ_AXES3D_STATUS_OK);
    AT(axes[0].far_side == _ar_depth_far(&input, 0) && axes[0].far_side == 1u);

    // Sweep eyes around the box with panned targets: geometric back faces outside the slab,
    // forward depth inside; centred targets agree with forward depth everywhere.
    uint32_t checked = 0, corrected = 0, inside = 0;
    for (int az = 0; az < 360; az += 15)
    {
        for (int el = -60; el <= 60; el += 20)
        {
            const double a = az * 3.14159265358979323846 / 180.0;
            const double b = el * 3.14159265358979323846 / 180.0;
            const double ex[3] = {
                0.5 + 3.2 * cos(b) * cos(a), 0.5 + 3.2 * cos(b) * sin(a), 0.5 + 3.2 * sin(b)};
            for (int pan = 0; pan < 4; pan++)
            {
                const double off = pan == 0 ? 0.0 : 0.3 * pan;
                const double tg[3] = {0.5 + off, 0.5 - 0.5 * off, 0.5 + 0.25 * off};
                _ar_camera(ex, tg, false, &input);
                if (_axes3d_rule_select(&input, axes) != DVZ_AXES3D_STATUS_OK)
                    continue;
                for (uint32_t i = 0; i < 3; i++)
                {
                    uint32_t want = _ar_depth_far(&input, i);
                    if (ex[i] > 1.0)
                        want = 0u;
                    else if (ex[i] < 0.0)
                        want = 1u;
                    else
                        inside++;
                    if (pan == 0)
                    {
                        AT(axes[i].far_side == _ar_depth_far(&input, i));
                    }
                    else if (want != _ar_depth_far(&input, i))
                    {
                        corrected++;
                    }
                    AT(axes[i].far_side == want);
                }
                checked++;
            }
        }
    }
    log_info(
        "axes3d off-centre perspective: %u views, %u axes corrected from forward depth, %u eye "
        "coordinates inside the slab",
        checked, corrected, inside);
    AT(checked > 400 && corrected > 0 && inside > 0);
    return 0;
}


/*************************************************************************************************/
/*  Suite                                                                                        */
/*************************************************************************************************/

int test_scene_axes3d_rule(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,axes3d";
    TST_MODULE(suite, "scene");
    TST_GROUP("axes3d-rule");
    TST_CASE(test_axes3d_rule_reference_conformance);
    TST_CASE(test_axes3d_rule_label_fold_continuity);
    TST_CASE(test_axes3d_rule_helpers_match_reference);
    TST_CASE(test_axes3d_rule_failure_status);
    TST_CASE(test_axes3d_rule_offcentre_perspective);
    return 0;
}
