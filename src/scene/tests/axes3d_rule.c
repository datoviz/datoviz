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
    return 0;
}
