/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing scene                                                                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_assertions.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Entry-point                                                                                  */
/*************************************************************************************************/

int test_scene_calendar(TstSuite* suite);

int test_scene(TstSuite* suite)
{
    ANN(suite);

    test_scene_calendar(suite);
    test_scene_axis_calendar(suite);
    test_scene_axis_maxn(suite);
    test_scene_axis_multiple(suite);
    test_scene_infinite_line(suite);
    test_scene_animation(suite);
    test_scene_panzoom_arcball(suite);
    test_scene_navigation_pan(suite);
    test_scene_frame_demand(suite);
    test_scene_axis(suite);
    test_scene_axis_scale(suite);
    test_scene_axis_minor(suite);
    test_scene_axis_style(suite);
    test_scene_source_msaa(suite);
    test_scene_grid_paint(suite);
    test_scene_coord_foundation(suite);
    test_scene_axes_twin(suite);
    test_scene_panel_background(suite);
    test_scene_coord_transform(suite);
    test_scene_coord_image(suite);
    test_scene_polar_axes(suite);
    test_scene_fly(suite);
    test_scene_turntable(suite);
    test_scene_axes3d(suite);
    test_scene_axes3d_rule(suite);
    test_scene_axes3d_guide(suite);
    test_scene_frame_plan(suite);
    test_scene_frame_plan_emit(suite);
    test_scene_dpi(suite);
    test_scene_sample_profile(suite);
    test_scene_fields(suite);
    test_scene_interaction(suite);
    test_scene_graph(suite);
    test_scene_query(suite);
    test_scene_text_atlas(suite);
    test_scene_text_formula(suite);
    test_scene_polygon_paint(suite);
    test_scene_paint_order(suite);
    test_scene_grid_align(suite);
    test_scene_guide_text_placement(suite);
    test_scene_log_paint(suite);
    test_scene_app(suite);
    test_scene_panel_diagnostics(suite);
    test_scene_scene_calls(suite);

    return 0;
}
