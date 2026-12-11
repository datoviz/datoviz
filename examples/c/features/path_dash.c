/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* path_dash - This example dashes data lines and axis grid lines on the GPU.
 *
 * Scenario: features_path_dash
 * Style: features, graphite_cyan, 1280x720 window target
 *
 * Build:  just example-c features/path_dash
 * Run:    ./build/examples/c/features/path_dash --live
 * Smoke:  ./build/examples/c/features/path_dash --png
 *
 * What to look for: one solid signal, one dashed signal, and one dotted threshold line share the
 * same panel as dashed grid lines. Each dash pattern is set in logical pixels with
 * dvz_path_set_dash() or DvzAxisStyle.grid_dash. Pan and zoom the panel: the curves stretch, but
 * dashes and gaps keep the same length on screen, and the pattern stays continuous along each
 * curve. The grid uses the same path dashing as the data lines.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "_assertions.h"
#include "datoviz/scene.h"
#include "example_style.h"
#include "runner/scenario_runner.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define WIDTH       EXAMPLE_WINDOW_WIDTH
#define HEIGHT      EXAMPLE_WINDOW_HEIGHT
#define CURVE_COUNT 512u

static const float TAU = 6.28318530718f;



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

DvzScenarioSpec dvz_example_path_dash_scenario(void);



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Add one data-space path with a dash pattern.
 *
 * @param scene the scene
 * @param panel the panel
 * @param kind curve kind: 0 solid signal, 1 dashed signal, 2 dotted threshold
 * @param color stroke color
 * @param width stroke width in logical pixels
 * @param dash dash pattern, solid when count is zero
 * @param cap path and dash cap
 * @return true when the visual was added
 */
static bool _add_curve(
    DvzScene* scene, DvzPanel* panel, uint32_t kind, DvzColor color, float width,
    const DvzStrokeDash* dash, DvzSegmentCap cap)
{
    ANN(scene);
    ANN(panel);
    ANN(dash);

    vec3 positions[CURVE_COUNT] = {{0}};
    DvzColor colors[CURVE_COUNT] = {{0}};
    float widths[CURVE_COUNT] = {0};
    for (uint32_t i = 0; i < CURVE_COUNT; i++)
    {
        const float t = (float)i / (float)(CURVE_COUNT - 1u);
        const float x = 10.0f * t;
        float y = 1.2f;
        if (kind == 0)
            y = expf(-0.12f * x) * 1.6f * sinf(1.25f * TAU * t);
        else if (kind == 1)
            y = 0.9f * cosf(2.0f * TAU * t) * expf(-0.05f * x) - 0.3f;
        positions[i][0] = x;
        positions[i][1] = y;
        colors[i] = color;
        widths[i] = width;
    }

    DvzVisual* path = dvz_path(scene, 0);
    if (path == NULL)
        return false;
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = CURVE_COUNT},
        {.attr_name = "color", .data = colors, .item_count = CURVE_COUNT},
        {.attr_name = "stroke_width_px", .data = widths, .item_count = CURVE_COUNT},
    };
    if (dvz_visual_set_data_many(path, updates, 3) != 0)
        return false;
    if (dvz_path_set_caps(path, cap, cap) != 0 ||
        dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) != 0)
        return false;
    // Dash lengths are logical pixels on screen, not data units.
    if (dvz_path_set_dash(path, dash) != DVZ_OK)
        return false;
    return dvz_panel_add_visual(panel, path, NULL) == 0;
}



/*************************************************************************************************/
/*  Scenario callbacks                                                                           */
/*************************************************************************************************/

/**
 * Initialize the path dash scenario.
 *
 * @param ctx scenario context
 * @param out_user scenario state output
 * @return true on success
 */
static bool _scenario_init(DvzScenarioContext* ctx, void** out_user)
{
    if (ctx == NULL)
        return false;
    if (out_user != NULL)
        *out_user = NULL;

    ctx->figure = dvz_figure(ctx->scene, ctx->width, ctx->height, 0);
    if (ctx->figure == NULL)
        return false;
    DvzPanel* panel = dvz_panel_full(ctx->figure);
    if (panel == NULL)
        return false;
    example_graphite_cyan_set_panel_background(panel);
    if (dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0) != 0 ||
        dvz_panel_set_domain(panel, DVZ_DIM_Y, -2.0, 2.0) != 0)
        return false;

    // A solid signal, a long-dash signal, and round dots: a zero-length dash draws only its caps.
    DvzStrokeDash solid = dvz_stroke_dash();
    DvzStrokeDash dashed = dvz_stroke_dash();
    dashed.count = 2;
    dashed.pattern_px[0] = 18.0f;
    dashed.pattern_px[1] = 10.0f;
    DvzStrokeDash dotted = dvz_stroke_dash();
    dotted.count = 2;
    dotted.pattern_px[0] = 0.0f;
    dotted.pattern_px[1] = 12.0f;
    dotted.cap = DVZ_SEGMENT_CAP_ROUND;

    bool ok =
        _add_curve(
            ctx->scene, panel, 0, example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ACCENT_PRIMARY),
            4.0f, &solid, DVZ_SEGMENT_CAP_ROUND) &&
        _add_curve(
            ctx->scene, panel, 1,
            example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_ACCENT_SECONDARY), 4.0f, &dashed,
            DVZ_SEGMENT_CAP_BUTT) &&
        _add_curve(
            ctx->scene, panel, 2, example_graphite_cyan_color(EXAMPLE_STYLE_COLOR_WARNING), 5.0f,
            &dotted, DVZ_SEGMENT_CAP_ROUND);
    if (!ok)
        return false;

    // Grid lines use the same GPU dashing as data paths.
    DvzAxis* axes[2] = {dvz_panel_axis(panel, DVZ_DIM_X), dvz_panel_axis(panel, DVZ_DIM_Y)};
    for (uint32_t i = 0; i < 2; i++)
    {
        if (axes[i] == NULL)
            return false;
        DvzAxisStyle style = example_graphite_cyan_axis_style(i == 1, NULL);
        style.grid_dash.count = 2;
        style.grid_dash.pattern_px[0] = 6.0f;
        style.grid_dash.pattern_px[1] = 4.0f;
        if (dvz_axis_set_style(axes[i], &style) != DVZ_OK)
            return false;
    }
    if (dvz_axis_set_label(axes[0], "time (s)") != DVZ_OK ||
        dvz_axis_set_label(axes[1], "signal") != DVZ_OK)
        return false;

    return dvz_scenario_panzoom(ctx, panel, NULL, DVZ_DIM_MASK_XY) != NULL;
}



/**
 * Return the path dash scenario specification.
 *
 * @return scenario specification
 */
DvzScenarioSpec dvz_example_path_dash_scenario(void)
{
    return (DvzScenarioSpec){
        .id = "features_path_dash",
        .title = "Path Dash",
        .width = WIDTH,
        .height = HEIGHT,
        .fps = 60.0,
        .requirements =
            DVZ_SCENARIO_REQ_TEXT_VISUAL | DVZ_SCENARIO_REQ_CONTROLLER | DVZ_SCENARIO_REQ_PANZOOM,
        .init = _scenario_init,
    };
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Run the path dash example through the native scenario runner.
 *
 * @param argc command-line argument count
 * @param argv command-line argument vector
 * @return process exit code
 */
#ifndef DVZ_EXAMPLE_NO_MAIN
int main(int argc, char** argv)
{
    DvzScenarioSpec spec = dvz_example_path_dash_scenario();
    return dvz_scenario_run_native_cli(&spec, argc, argv) == 0 ? 0 : 1;
}
#endif
