/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* polygon - This example compares one holed polygon with a multi-region polygon set.
 *
 * What to look for: the left shape uses outer and hole coordinate rings plus fill, stroke, width,
 * join, and ID settings; the right shape uses three regions with per-region IDs and styles.
 * Compare the transparent fills, hole, and beveled versus rounded joins to see how polygon
 * composites support maps, masks, regions of interest, and segmented spatial data.
 *
 * Polygon colors are unlit paint: lights do not change their data colors. Fill and stroke use
 * source-over transparency without scene depth; each region paints its fill then its stroke,
 * in append order. Use dvz_polygon_composite_set_order(..., DVZ_POLYGON_ORDER_COLLECTION) to
 * draw every fill before every stroke when all map boundaries should stay visible.
 * Hovering reports the semantic polygon ID under the cursor: the paint on top wins, so a
 * stroke covering a neighbouring fill reports its own region.
 *
 * Scenario: composites_polygon
 * Style: feature composite, graphite_cyan, 1280x720 window target
 *
 * Build:  just example-c composites/polygon
 * Run:    ./build/examples/c/composites/polygon --live
 * Smoke:  ./build/examples/c/composites/polygon --png
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "_alloc.h"
#include "_assertions.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/scene.h"
#include "example_common.h"
#include "example_style.h"
#include "runner/scenario_runner.h"



/*************************************************************************************************/
/*  Forward declarations                                                                         */
/*************************************************************************************************/

DvzScenarioSpec dvz_composite_polygon_scenario(void);



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define WIDTH          EXAMPLE_WINDOW_WIDTH
#define HEIGHT         EXAMPLE_WINDOW_HEIGHT
#define QUERY_HOVER_ID 1u



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    DvzScene* scene;
    DvzPanel* panel;
    uint64_t hover_id; /* polygon ID under the cursor, 0 when none */
} PolygonState;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Configure the panel used by the polygon composite example.
 *
 * @param panel target panel
 * @return whether setup succeeded
 */
static bool _configure_panel(DvzPanel* panel)
{
    ANN(panel);
    if (dvz_panel_set_padding(
            panel, &(DvzPanelReserve){
                       .left_px = 24.0f, .right_px = 24.0f, .bottom_px = 18.0f,
                       .top_px = 18.0f}) != DVZ_OK)
        return false;
    return example_configure_equal_aspect_panel(
        panel, (DvzDataDomain){.min = -2.18, .max = +3.06},
        (DvzDataDomain){.min = -0.88, .max = +0.88}, 0.05);
}



/**
 * Let the fill and stroke paint of one polygon composite answer item queries.
 *
 * @param composite polygon composite
 * @return true on success
 */
static bool _enable_picking(DvzComposite* composite)
{
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
    if (fill == NULL || stroke == NULL)
        return false;
    dvz_visual_set_query_capabilities(fill, DVZ_QUERY_CAPABILITY_ITEM);
    dvz_visual_set_query_capabilities(stroke, DVZ_QUERY_CAPABILITY_ITEM);
    return true;
}



/**
 * Add one semantic polygon with a visible hole.
 *
 * @param scene scene owning the polygon
 * @param panel panel receiving the composite
 * @return whether the polygon was created and attached
 */
static bool _add_holed_polygon(DvzScene* scene, DvzPanel* panel)
{
    ANN(scene);
    ANN(panel);

    static const dvec2 outer[8] = {
        {-2.12, +0.00}, {-1.88, -0.58}, {-1.30, -0.82}, {-0.72, -0.58},
        {-0.48, +0.00}, {-0.72, +0.58}, {-1.30, +0.82}, {-1.88, +0.58},
    };
    static const dvec2 hole[6] = {
        {-1.66, +0.00}, {-1.52, -0.26}, {-1.22, -0.26},
        {-1.08, +0.00}, {-1.22, +0.26}, {-1.52, +0.26},
    };

    DvzPolygon* polygon = dvz_polygon(scene, 0);
    if (polygon == NULL)
        return false;
    int rc = dvz_polygon_set_geometry(
        polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                   .outer = {.xy = outer, .count = DVZ_ARRAY_COUNT(outer)}});
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_hole(polygon, 0, hole, DVZ_ARRAY_COUNT(hole));
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_id(polygon, 10);
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_fill_color(polygon, (DvzColor){36, 151, 178, 210});
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_stroke_color(polygon, (DvzColor){214, 240, 255, 255});
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_stroke_width_px(polygon, 8.0f);
    if (rc != 0)
        return false;
    rc = dvz_polygon_set_stroke_join(polygon, DVZ_PATH_JOIN_ROUND, 4.0f);
    if (rc != 0)
        return false;

    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    if (composite == NULL)
        return false;

    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    rc = dvz_panel_add_composite(panel, composite, &attach);
    return rc == 0 && _enable_picking(composite);
}



/**
 * Add a small semantic polygon set with per-region styling.
 *
 * @param scene scene owning the polygon set
 * @param panel panel receiving the composite
 * @return whether the polygon set was created and attached
 */
static bool _add_polygon_set(DvzScene* scene, DvzPanel* panel)
{
    ANN(scene);
    ANN(panel);

    static const dvec2 left[10] = {
        {+0.30, +0.74}, {+0.49, +0.24}, {+1.03, +0.24}, {+0.60, -0.06}, {+0.77, -0.58},
        {+0.30, -0.26}, {-0.17, -0.58}, {+0.00, -0.06}, {-0.43, +0.24}, {+0.11, +0.24},
    };
    static const dvec2 middle[4] = {
        {+1.12, -0.82},
        {+1.92, -0.82},
        {+1.92, -0.10},
        {+1.12, -0.10},
    };
    static const dvec2 right[4] = {
        {+2.20, +0.10},
        {+3.00, +0.10},
        {+3.00, +0.82},
        {+2.20, +0.82},
    };

    DvzPolygons* set = dvz_polygons(scene, 0);
    if (set == NULL)
        return false;

    const uint32_t a = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                               .outer = {.xy = left, .count = DVZ_ARRAY_COUNT(left)}});
    const uint32_t b = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                               .outer = {.xy = middle, .count = DVZ_ARRAY_COUNT(middle)}});
    const uint32_t c = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                               .outer = {.xy = right, .count = DVZ_ARRAY_COUNT(right)}});
    if (a == UINT32_MAX || b == UINT32_MAX || c == UINT32_MAX)
        return false;

    const uint64_t ids[3] = {21, 22, 23};
    int rc = dvz_polygons_set_region_ids(set, 0, 3, ids);
    if (rc != 0)
        return false;

    const DvzColor fill[3] = {
        {231, 98, 82, 220},
        {240, 189, 72, 220},
        {92, 189, 132, 220},
    };
    const DvzColor stroke[3] = {
        {85, 42, 38, 255},
        {88, 68, 26, 255},
        {26, 74, 54, 255},
    };
    const float widths[3] = {5.0f, 7.0f, 5.0f};
    rc = dvz_polygons_set_region_fill_colors(set, 0, 3, fill);
    if (rc != 0)
        return false;
    rc = dvz_polygons_set_region_stroke_colors(set, 0, 3, stroke);
    if (rc != 0)
        return false;
    rc = dvz_polygons_set_region_stroke_widths_px(set, 0, 3, widths);
    if (rc != 0)
        return false;
    rc = dvz_polygons_set_stroke_join(set, DVZ_PATH_JOIN_BEVEL, 4.0f);
    if (rc != 0)
        return false;

    DvzComposite* composite = dvz_polygons_composite(set, 0);
    if (composite == NULL)
        return false;

    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = 2;
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    rc = dvz_panel_add_composite(panel, composite, &attach);
    return rc == 0 && _enable_picking(composite);
}



/**
 * Queue a hover query at the cursor.
 *
 * @param ctx scenario context
 * @param event portable event
 * @param user scenario state
 */
static void _scenario_event(DvzScenarioContext* ctx, const DvzScenarioEvent* event, void* user)
{
    (void)ctx;
    PolygonState* state = (PolygonState*)user;
    if (state == NULL || event == NULL || event->kind != DVZ_SCENARIO_EVENT_POINTER ||
        event->content.pointer.type != DVZ_SCENARIO_POINTER_MOVE)
        return;

    double pos[2] = {0};
    if (!dvz_panel_transform_point(
            state->panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
            (const double[2]){event->content.pointer.x, event->content.pointer.y}, pos))
        return;
    DvzQueryRequest request = dvz_query_request();
    request.request_id = QUERY_HOVER_ID;
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    if (dvz_panel_query_px(state->panel, pos[0], pos[1], &request) != 0)
        fprintf(stderr, "dvz_panel_query_px() failed\n");
}



/**
 * Report the polygon ID under the cursor when it changes.
 *
 * @param ctx scenario context
 * @param user scenario state
 */
static void _scenario_post_frame(DvzScenarioContext* ctx, void* user)
{
    (void)ctx;
    PolygonState* state = (PolygonState*)user;
    if (state == NULL)
        return;
    DvzQueryResult query = {0};
    while (dvz_scene_poll_query(state->scene, &query))
    {
        if (query.request_id != QUERY_HOVER_ID)
            continue;
        const bool hit = query.status == DVZ_QUERY_STATUS_HIT && query.hit &&
                         query.resolved_target == DVZ_SCENE_TARGET_ITEM;
        const uint64_t id = hit ? query.resolved_id : 0;
        if (id == state->hover_id)
            continue;
        state->hover_id = id;
        if (hit)
            fprintf(stdout, "hover polygon id=%" PRIu64 "\n", id);
        else
            fprintf(stdout, "hover polygon none\n");
    }
}



static void _scenario_destroy(DvzScenarioContext* ctx, void* user)
{
    (void)ctx;
    dvz_free(user);
}



static bool _scenario_init(DvzScenarioContext* ctx, void** out_user)
{
    if (ctx == NULL)
        return false;
    if (out_user != NULL)
        *out_user = NULL;

    bool ok = false;
    PolygonState* state = (PolygonState*)dvz_calloc(1, sizeof(*state));
    EXAMPLE_CHECK(state != NULL, "state allocation failed");
    if (out_user != NULL)
        *out_user = state;
    ctx->figure = dvz_figure(ctx->scene, ctx->width, ctx->height, 0);
    EXAMPLE_CHECK(ctx->figure != NULL, "dvz_figure() failed");

    DvzPanel* panel = dvz_panel(ctx->figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    EXAMPLE_CHECK(panel != NULL, "dvz_panel() failed");
    state->scene = ctx->scene;
    state->panel = panel;
    EXAMPLE_CHECK(_configure_panel(panel), "panel configuration failed");
    EXAMPLE_CHECK(_add_holed_polygon(ctx->scene, panel), "holed polygon setup failed");
    EXAMPLE_CHECK(_add_polygon_set(ctx->scene, panel), "polygon set setup failed");

    DvzPanzoomDesc panzoom_desc = dvz_panzoom_desc();
    panzoom_desc.controller_flags = DVZ_PANZOOM_FLAGS_KEEP_ASPECT;
    DvzPanzoom* panzoom = dvz_scenario_panzoom(ctx, panel, &panzoom_desc, DVZ_DIM_MASK_XY);
    EXAMPLE_CHECK(panzoom != NULL, "failed to create or bind panzoom controller");
    (void)panzoom;

    ok = true;
cleanup:
    return ok;
}



DvzScenarioSpec dvz_composite_polygon_scenario(void)
{
    return (DvzScenarioSpec){
        .id = "composites_polygon",
        .title = "Polygon Composite",
        .width = WIDTH,
        .height = HEIGHT,
        .fps = 60.0,
        .requirements = DVZ_SCENARIO_REQ_QUERY_READBACK | DVZ_SCENARIO_REQ_CONTROLLER |
                        DVZ_SCENARIO_REQ_PANZOOM | DVZ_SCENARIO_REQ_FRAME_CALLBACKS,
        .init = _scenario_init,
        .event = _scenario_event,
        .post_frame = _scenario_post_frame,
        .destroy = _scenario_destroy,
    };
}



/*************************************************************************************************/
/*  Main                                                                                         */
/*************************************************************************************************/

#ifndef DVZ_EXAMPLE_NO_MAIN
int main(int argc, char** argv)
{
    DvzScenarioSpec spec = dvz_composite_polygon_scenario();
    return dvz_scenario_run_native_cli(&spec, argc, argv) == 0 ? 0 : 1;
}
#endif
