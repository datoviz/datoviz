/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Panel MSAA coverage of the ordered 2D paint pass (DVZ_PANEL_PAINT_ORDER_SOURCE)              */
/*************************************************************************************************/

/* A SOURCE panel draws its data in an ordered paint pass after the opaque pass. With panel MSAA,
 * the paint pass continues the opaque multisample color target and resolves before overlays, so
 * imported triangle fills get antialiased boundaries while overlays stay single-sample. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/scene.h"
#include "frame_plan/internal.h"
#include "paint_capture.h"
#include "scene_emit/panel_render_plan.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_pipeline.h"

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#endif



/*************************************************************************************************/
/*  Composition and graph routing                                                                */
/*************************************************************************************************/

static DvzPanelRenderVisualPlan
_sm_visual(uint32_t index, DvzSceneVisualLayer layer, uint32_t phase)
{
    return (DvzPanelRenderVisualPlan){
        .visual_index = index,
        .authored_order = index,
        .layer = layer,
        .caps = {.layer = layer, .phase_participation = phase},
    };
}



/**
 * Build a SOURCE-like render plan: one opaque visual, optional transparent group, one paint group
 * and one overlay group.
 */
static void
_sm_plan(DvzPanelRenderPlan* plan, const DvzSceneMsaaTechniqueState* msaa, bool transparent)
{
    dvz_memset(plan, sizeof(*plan), 0, sizeof(*plan));
    dvz_strlcpy(plan->panel_id, "figure_0_p0", sizeof(plan->panel_id));
    plan->width = 64;
    plan->height = 64;
    plan->msaa_state = msaa;
    plan->opaque_visuals[0] = _sm_visual(
        0, DVZ_SCENE_VISUAL_LAYER_SURFACE_OPAQUE, DVZ_SCENE_VISUAL_PHASE_OPAQUE_SHADING);
    plan->opaque_visual_count = 1;
    plan->has_transparent = true;
    uint32_t n = 0;
    if (transparent)
    {
        plan->blended_visuals[n] = _sm_visual(
            1, DVZ_SCENE_VISUAL_LAYER_TRANSPARENT, DVZ_SCENE_VISUAL_PHASE_TRANSPARENT_SHADING);
        plan->blended_visuals[n].blend_group = n;
        plan->transparent_passes[n] = (DvzPanelRenderTransparentPassPlan){
            .kind = DVZ_PANEL_RENDER_TRANSPARENT_BLENDED, .index = n};
        n++;
    }
    plan->blended_visuals[n] =
        _sm_visual(2, DVZ_SCENE_VISUAL_LAYER_PAINT, DVZ_SCENE_VISUAL_PHASE_PAINT);
    plan->blended_visuals[n].blend_group = n;
    plan->transparent_passes[n] = (DvzPanelRenderTransparentPassPlan){
        .kind = DVZ_PANEL_RENDER_TRANSPARENT_BLENDED, .index = n};
    n++;
    plan->blended_visuals[n] =
        _sm_visual(3, DVZ_SCENE_VISUAL_LAYER_OVERLAY, DVZ_SCENE_VISUAL_PHASE_OVERLAY);
    plan->blended_visuals[n].blend_group = n;
    plan->transparent_passes[n] = (DvzPanelRenderTransparentPassPlan){
        .kind = DVZ_PANEL_RENDER_TRANSPARENT_BLENDED, .index = n};
    n++;
    plan->blended_visual_count = n;
    plan->blended_group_count = n;
    plan->transparent_pass_count = n;
    plan->drawable_count = n + 1;
    plan->visual_count = n + 1;
    plan->visuals[0] = plan->opaque_visuals[0];
    for (uint32_t i = 0; i < n; i++)
        plan->visuals[i + 1] = plan->blended_visuals[i];
}



static const DvzSceneResolvedPass*
_sm_pass(const DvzPanelCompositionSnapshot* snapshot, DvzSceneTechniqueId technique)
{
    for (uint32_t i = 0; i < snapshot->pass_count; i++)
        if (snapshot->passes[i].technique_id == technique)
            return &snapshot->passes[i];
    return NULL;
}



static const DvzFrameGraphPass*
_sm_graph_pass(const DvzFramePlan* plan, const DvzSceneResolvedPass* pass)
{
    for (uint32_t i = 0; pass != NULL && i < plan->graph_pass_count; i++)
        if (plan->graph_passes[i].has_composition_pass &&
            plan->graph_passes[i].composition_pass_id.value == pass->id.value)
            return &plan->graph_passes[i];
    return NULL;
}



/**
 * The ordered paint pass joins the opaque multisample color target, loads it, resolves into the
 * scene color, and leaves overlays single-sample; anything between opaque and paint keeps paint
 * single-sample; one-sample capabilities keep every pass single-sample.
 */
static int test_source_msaa_routing(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    AT((dvz_msaa_supported_scopes() & DVZ_MSAA_SCOPE_OPAQUE) != 0);
    AT((dvz_msaa_supported_scopes() & DVZ_MSAA_SCOPE_SOURCE_PAINT) != 0);

    typedef struct
    {
        DvzPanelRenderPlan plan;
        DvzPanelCompositionSnapshot snapshot;
    } SmWork;
    SmWork* w = (SmWork*)dvz_calloc(1, sizeof(SmWork));
    ANN(w);
    const DvzSceneMsaaTechniqueState msaa = {
        .enabled = true, .sample_count = 4, .alpha_to_coverage = true};
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    caps.max_color_sample_count = 4;
    caps.max_depth_sample_count = 4;

    _sm_plan(&w->plan, &msaa, false);
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    bool resolved = _scene_panel_composition_resolve(&w->plan, &caps, &w->snapshot, &report);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        log_info("source msaa composition: %s", dvz_diagnostic_report_get(&report, i));
    AT(resolved);
    const DvzSceneResolvedPass* opaque =
        _sm_pass(&w->snapshot, DVZ_SCENE_TECHNIQUE_OPAQUE_SHADING);
    const DvzSceneResolvedPass* paint =
        _sm_pass(&w->snapshot, DVZ_SCENE_TECHNIQUE_PAINT_COMPOSITE);
    const DvzSceneResolvedPass* overlay =
        _sm_pass(&w->snapshot, DVZ_SCENE_TECHNIQUE_OVERLAY_COMPOSITE);
    ANN(opaque);
    ANN(paint);
    ANN(overlay);
    // The opaque pass keeps its samples for the paint pass; only paint resolves.
    AT(opaque->sample_count == 4 && opaque->alpha_to_coverage);
    AT(opaque->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_NONE);
    AT(paint->sample_count == 4);
    AT(paint->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_LINEAR_COLOR);
    AT(!paint->alpha_to_coverage);
    AT(overlay->sample_count == 1 && !overlay->alpha_to_coverage);
    AT(overlay->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_NONE);

    DvzFramePlan* graph = dvz_frame_plan("source-msaa.graph", 0);
    ANN(graph);
    AT(_scene_panel_composition_lower_graph(graph, &w->snapshot, &report));
    AT(dvz_diagnostic_report_count(&report) == 0);
    const DvzFrameGraphPass* gopaque = _sm_graph_pass(graph, opaque);
    const DvzFrameGraphPass* gpaint = _sm_graph_pass(graph, paint);
    const DvzFrameGraphPass* goverlay = _sm_graph_pass(graph, overlay);
    ANN(gopaque);
    ANN(gpaint);
    ANN(goverlay);
    const DvzFrameGraphAttachment* ao = &gopaque->color_attachments[0];
    const DvzFrameGraphAttachment* ap = &gpaint->color_attachments[0];
    const DvzFrameGraphAttachment* av = &goverlay->color_attachments[0];
    // One panel multisample color resource, cleared and stored by the opaque pass, then loaded.
    AT(strstr(ao->resource_id, "msaa.color") != NULL);
    AT(strcmp(ao->resource_id, ap->resource_id) == 0);
    AT(ao->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR);
    AT(ao->store_op == DVZ_FRAME_GRAPH_ATTACHMENT_STORE_STORE);
    AT(ao->resolve_resource_id[0] == '\0');
    AT(ap->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_LOAD);
    AT(ap->store_op == DVZ_FRAME_GRAPH_ATTACHMENT_STORE_STORE);
    // The paint pass resolves into the single-sample scene color that the overlay pass loads.
    AT(ap->resolve_resource_id[0] != '\0');
    AT(ap->resolve_mode == VK_RESOLVE_MODE_AVERAGE_BIT);
    AT(strcmp(av->resource_id, ap->resolve_resource_id) == 0);
    AT(av->resolve_resource_id[0] == '\0');
    AT(av->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_LOAD);
    uint32_t msaa_resources = 0;
    for (uint32_t i = 0; i < graph->graph_resource_count; i++)
    {
        if (strstr(graph->graph_resources[i].id, "msaa.color") == NULL)
            continue;
        msaa_resources++;
        AT(graph->graph_resources[i].sample_count == 4);
        AT(graph->graph_resources[i].lifetime == DVZ_FRAME_GRAPH_RESOURCE_LIFETIME_PER_FRAME);
    }
    AT(msaa_resources == 1);
    // Product contracts: the opaque color is a multisample product that the paint pass loads;
    // the paint output is its single resolved product.
    uint32_t multisample = 0, resolved_products = 0;
    for (uint32_t i = 0; i < graph->product_count; i++)
    {
        const DvzRenderProductContract* product = &graph->products[i];
        if (product->kind != DVZ_RENDER_PRODUCT_SCENE_COLOR)
            continue;
        if (product->sample_domain == DVZ_RENDER_PRODUCT_SAMPLES_MULTISAMPLE)
        {
            multisample++;
            AT(product->sample_count == 4);
            AT(&graph->graph_passes[product->producer_pass_index] == gopaque);
        }
        if (product->sample_domain == DVZ_RENDER_PRODUCT_SAMPLES_RESOLVED)
        {
            resolved_products++;
            AT(product->sample_count == 1);
            AT(product->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_LINEAR_COLOR);
            AT(&graph->graph_passes[product->producer_pass_index] == gpaint);
        }
    }
    AT(multisample == 1 && resolved_products == 1);
    dvz_frame_plan_destroy(graph);

    // A transparent group between opaque and paint breaks the chain: paint stays single-sample
    // and loads the resolved scene color.
    _sm_plan(&w->plan, &msaa, true);
    AT(_scene_panel_composition_resolve(&w->plan, &caps, &w->snapshot, NULL));
    paint = _sm_pass(&w->snapshot, DVZ_SCENE_TECHNIQUE_PAINT_COMPOSITE);
    ANN(paint);
    opaque = _sm_pass(&w->snapshot, DVZ_SCENE_TECHNIQUE_OPAQUE_SHADING);
    AT(opaque->sample_count == 4);
    AT(opaque->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_LINEAR_COLOR);
    AT(paint->sample_count == 1);
    AT(paint->resolve_policy == DVZ_RENDER_PRODUCT_RESOLVE_NONE);
    graph = dvz_frame_plan("source-msaa.chain", 0);
    ANN(graph);
    AT(_scene_panel_composition_lower_graph(graph, &w->snapshot, &report));
    gpaint = _sm_graph_pass(graph, paint);
    ANN(gpaint);
    AT(strstr(gpaint->color_attachments[0].resource_id, "msaa.color") == NULL);
    dvz_frame_plan_destroy(graph);

    // Single-sample capabilities: every pass stays single-sample.
    caps.max_color_sample_count = 1;
    caps.max_depth_sample_count = 1;
    _sm_plan(&w->plan, &msaa, false);
    AT(_scene_panel_composition_resolve(&w->plan, &caps, &w->snapshot, NULL));
    for (uint32_t i = 0; i < w->snapshot.pass_count; i++)
        AT(w->snapshot.passes[i].sample_count == 1);

    // No MSAA request: unchanged single-sample routing.
    caps.max_color_sample_count = 4;
    caps.max_depth_sample_count = 4;
    _sm_plan(&w->plan, NULL, false);
    AT(_scene_panel_composition_resolve(&w->plan, &caps, &w->snapshot, NULL));
    for (uint32_t i = 0; i < w->snapshot.pass_count; i++)
        AT(w->snapshot.passes[i].sample_count == 1);
    dvz_free(w);
    return 0;
}



/**
 * A requested MSAA that the composition cannot realize reports an explicit warning.
 */
static int test_source_msaa_fallback_report(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t k = 0; k < 2; k++)
    {
        const bool wboit = k == 1;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, PO_SIZE, PO_SIZE, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        AT(dvz_panel_set_paint_order(
               panel, wboit ? DVZ_PANEL_PAINT_ORDER_PHASED : DVZ_PANEL_PAINT_ORDER_SOURCE) ==
           DVZ_OK);
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.alpha_to_coverage = false;
        AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        const vec3 pos[3] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .5f, 0}};
        const DvzColor color = {200, 30, 30, 128};
        const DvzColor colors[3] = {color, color, color};
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        material.alpha_mode = wboit ? DVZ_ALPHA_WBOIT : DVZ_ALPHA_BLENDED;
        AT(dvz_visual_set_data(visual, "position", pos, 3) == DVZ_OK);
        AT(dvz_visual_set_data(visual, "color", colors, 3) == DVZ_OK);
        AT(dvz_visual_set_material(visual, &material) == DVZ_OK);
        AT(dvz_visual_set_alpha_mode(visual, material.alpha_mode) == DVZ_OK);
        DvzVisualAttachDesc attach = dvz_visual_attach_desc();
        attach.coord_space = DVZ_VISUAL_COORD_VIEW;
        attach.controller_mode = DVZ_CONTROLLER_FIXED;
        AT(dvz_panel_add_visual(panel, visual, &attach) == DVZ_OK);
        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        AT(_po_emits(figure, &report));
        // SOURCE paint is covered: no fallback warning. WBOIT keeps the honest fallback.
        AT(_po_report_contains(&report, "falls back to single-sample") == wboit);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/*************************************************************************************************/
/*  GPU captures                                                                                 */
/*************************************************************************************************/

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE

#define SM_W     360
#define SM_H     280
#define SM_MAX_W 960
#define SM_MAX_H 720
#define SM_NPOLY 24

static const uint8_t SM_FACE[4] = {250, 250, 245, 255};
static const DvzColor SM_ELLIPSE = {20, 60, 200, 255};
static const DvzColor SM_QUAD = {230, 30, 30, 140};

typedef struct
{
    double x[SM_NPOLY], y[SM_NPOLY]; /* framebuffer pixels, convex */
    uint32_t n;
} SmPoly;

typedef struct
{
    const char* name;
    uint32_t samples;
    float device;
    float user;
    bool reversed; /* quad attached before the ellipse */
    bool grid;
} SmCase;



static void _sm_data_px(DvzPanel* panel, double x, double y, float device, double out[2])
{
    double data[2] = {x, y}, px[2] = {0};
    (void)dvz_panel_data_to_position(panel, DVZ_PANEL_COORD_FIGURE_PX, data, px);
    out[0] = px[0] * device;
    out[1] = px[1] * device;
}



static void _sm_ellipse_data(uint32_t i, double* x, double* y)
{
    const double t = 2.0 * M_PI * (double)i / SM_NPOLY;
    *x = 3.2 + 2.2 * cos(t);
    *y = 6.0 + 1.6 * sin(t);
}



static const double SM_QUAD_DATA[4][2] = {{4.6, 2.4}, {8.6, 3.4}, {7.8, 6.6}, {3.8, 5.6}};



/**
 * Build the fill scene: gray panel background, light plot face, an opaque 24-triangle ellipse fan
 * and a translucent two-triangle quad with a slanted internal diagonal that overlaps it.
 */
static DvzPanel*
_sm_scene(DvzScene* scene, DvzFigure* figure, const SmCase* c, DvzVisual** out_ellipse)
{
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    (void)dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE);
    (void)dvz_panel_set_axes_2d(panel, NULL);
    (void)dvz_panel_set_background_color(panel, (DvzColor){128, 128, 128, 255});
    (void)dvz_panel_set_plot_background_color(
        panel, (DvzColor){SM_FACE[0], SM_FACE[1], SM_FACE[2], 255});
    (void)dvz_panel_set_domain(panel, DVZ_DIM_X, 0.0, 10.0);
    (void)dvz_panel_set_domain(panel, DVZ_DIM_Y, 0.0, 10.0);
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = dvz_panel_axis(panel, (DvzDim)d);
        DvzAxisStyle style = axis->style;
        style.show_grid = c->grid;
        style.grid_width = 3.0f;
        const uint8_t blue[4] = {0, 0, 160, 255};
        dvz_memcpy(style.grid_color, 4, blue, 4);
        (void)dvz_axis_set_style(axis, &style);
    }
    if (c->samples > 1)
    {
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.sample_count = c->samples;
        msaa.alpha_to_coverage = false;
        (void)dvz_panel_set_msaa(panel, &msaa);
    }
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;

    DvzVisual* ellipse = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    vec3 epos[3 * SM_NPOLY];
    DvzColor ecol[3 * SM_NPOLY];
    for (uint32_t i = 0; i < SM_NPOLY; i++)
    {
        double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        _sm_ellipse_data(i, &x0, &y0);
        _sm_ellipse_data((i + 1) % SM_NPOLY, &x1, &y1);
        epos[3 * i + 0][0] = 3.2f, epos[3 * i + 0][1] = 6.0f, epos[3 * i + 0][2] = 0;
        epos[3 * i + 1][0] = (float)x0, epos[3 * i + 1][1] = (float)y0, epos[3 * i + 1][2] = 0;
        epos[3 * i + 2][0] = (float)x1, epos[3 * i + 2][1] = (float)y1, epos[3 * i + 2][2] = 0;
        ecol[3 * i] = ecol[3 * i + 1] = ecol[3 * i + 2] = SM_ELLIPSE;
    }
    (void)dvz_visual_set_data(ellipse, "position", epos, 3 * SM_NPOLY);
    (void)dvz_visual_set_data(ellipse, "color", ecol, 3 * SM_NPOLY);
    (void)dvz_visual_set_material(ellipse, &material);

    DvzVisual* quad = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    const uint32_t order[6] = {0, 1, 2, 0, 2, 3};
    vec3 qpos[6];
    DvzColor qcol[6];
    for (uint32_t i = 0; i < 6; i++)
    {
        qpos[i][0] = (float)SM_QUAD_DATA[order[i]][0];
        qpos[i][1] = (float)SM_QUAD_DATA[order[i]][1];
        qpos[i][2] = 0;
        qcol[i] = SM_QUAD;
    }
    material.alpha_mode = DVZ_ALPHA_BLENDED;
    (void)dvz_visual_set_data(quad, "position", qpos, 6);
    (void)dvz_visual_set_data(quad, "color", qcol, 6);
    (void)dvz_visual_set_material(quad, &material);
    (void)dvz_visual_set_alpha_mode(quad, DVZ_ALPHA_BLENDED);

    (void)dvz_panel_add_visual(panel, c->reversed ? quad : ellipse, NULL);
    (void)dvz_panel_add_visual(panel, c->reversed ? ellipse : quad, NULL);
    if (out_ellipse != NULL)
        *out_ellipse = ellipse;
    return panel;
}



static void _sm_polys(DvzPanel* panel, float device, SmPoly* ellipse, SmPoly* quad)
{
    ellipse->n = SM_NPOLY;
    for (uint32_t i = 0; i < SM_NPOLY; i++)
    {
        double x = 0, y = 0, p[2] = {0};
        _sm_ellipse_data(i, &x, &y);
        _sm_data_px(panel, x, y, device, p);
        ellipse->x[i] = p[0];
        ellipse->y[i] = p[1];
    }
    quad->n = 4;
    for (uint32_t i = 0; i < 4; i++)
    {
        double p[2] = {0};
        _sm_data_px(panel, SM_QUAD_DATA[i][0], SM_QUAD_DATA[i][1], device, p);
        quad->x[i] = p[0];
        quad->y[i] = p[1];
    }
}



/** Return the distance from a point to a polygon boundary; set inside for convex polygons. */
static double _sm_poly_dist(const SmPoly* poly, double x, double y, bool* inside)
{
    double best = 1e30;
    int sign = 0;
    bool convex_inside = true;
    for (uint32_t i = 0; i < poly->n; i++)
    {
        const uint32_t j = (i + 1) % poly->n;
        const double ax = poly->x[i], ay = poly->y[i], bx = poly->x[j], by = poly->y[j];
        const double ex = bx - ax, ey = by - ay;
        const double cross = ex * (y - ay) - ey * (x - ax);
        const int s = cross > 0 ? 1 : -1;
        if (sign == 0)
            sign = s;
        else if (s != sign)
            convex_inside = false;
        double t = ((x - ax) * ex + (y - ay) * ey) / (ex * ex + ey * ey);
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        const double dx = x - (ax + t * ex), dy = y - (ay + t * ey);
        const double d = sqrt(dx * dx + dy * dy);
        best = d < best ? d : best;
    }
    if (inside != NULL)
        *inside = convex_inside;
    return best;
}



static int
_sm_render(TstContext* suite, DvzScene* scene, DvzFigure* figure, const SmCase* c, uint8_t* rgba)
{
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, SM_W, SM_H);
    const uint32_t fw = (uint32_t)lroundf((float)SM_W * c->device);
    const uint32_t fh = (uint32_t)lroundf((float)SM_H * c->device);
    int rc = -1;
    if (view != NULL &&
        (c->device == 1.0f || dvz_view_resize_scaled(view, SM_W, SM_H, c->device) == 0) &&
        (c->user == 1.0f || dvz_view_set_user_scale(view, c->user) == DVZ_OK) &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY &&
        dvz_canvas_capture_rgba_into(dvz_view_canvas(view), fw, fh, rgba, (DvzSize)fw * fh * 4) ==
            0)
    {
        rc = 1;
        char path[TST_PATH_MAX] = {0};
        if (tst_tmp_path(c->name, path, sizeof(path)) == 0 &&
            dvz_view_capture_png(view, path) == 0)
            log_info("source msaa capture: %s", path);
    }
    dvz_app_destroy(app);
    return rc;
}



static bool _sm_near(const uint8_t* p, const uint8_t* q, int tol)
{
    return abs(p[0] - q[0]) <= tol && abs(p[1] - q[1]) <= tol && abs(p[2] - q[2]) <= tol;
}



typedef struct
{
    uint32_t mixed;           /* ellipse-boundary pixels strictly between fill and face */
    uint32_t out_of_range;    /* boundary pixels outside the fill/face channel range */
    uint32_t interior_bad;    /* ellipse interior pixels that are not the fill color */
    uint32_t quad_bad;        /* quad-over-face interior pixels that differ from the first */
    uint8_t quad_color[4];    /* quad over face */
    uint8_t overlap_color[4]; /* quad and ellipse overlap */
    bool has_quad, has_overlap;
} SmStats;



static void _sm_stats(
    const uint8_t* rgba, uint32_t fw, uint32_t fh, const SmPoly* e, const SmPoly* q, SmStats* st)
{
    dvz_memset(st, sizeof(*st), 0, sizeof(*st));
    const uint8_t fill[4] = {SM_ELLIPSE.r, SM_ELLIPSE.g, SM_ELLIPSE.b, 255};
    for (uint32_t y = 0; y < fh; y++)
        for (uint32_t x = 0; x < fw; x++)
        {
            const double cx = x + 0.5, cy = y + 0.5;
            bool in_e = false, in_q = false;
            const double de = _sm_poly_dist(e, cx, cy, &in_e);
            const double dq = _sm_poly_dist(q, cx, cy, &in_q);
            const uint8_t* p = &rgba[((size_t)y * fw + x) * 4];
            if (de < 1.5 && !in_q && dq > 3.0)
            {
                bool between = true, distinct = !_sm_near(p, fill, 6) && !_sm_near(p, SM_FACE, 6);
                for (uint32_t k = 0; k < 3; k++)
                {
                    const int lo = fill[k] < SM_FACE[k] ? fill[k] : SM_FACE[k];
                    const int hi = fill[k] < SM_FACE[k] ? SM_FACE[k] : fill[k];
                    between = between && p[k] >= lo - 2 && p[k] <= hi + 2;
                }
                st->mixed += distinct && between;
                st->out_of_range += !between;
            }
            if (in_e && de > 2.5 && (!in_q && dq > 2.5) && !_sm_near(p, fill, 1))
                st->interior_bad++;
            if (in_q && dq > 2.5 && !in_e && de > 2.5)
            {
                if (!st->has_quad)
                {
                    dvz_memcpy(st->quad_color, 4, p, 4);
                    st->has_quad = true;
                }
                st->quad_bad += !_sm_near(p, st->quad_color, 1);
            }
            if (in_q && dq > 3.0 && in_e && de > 3.0 && !st->has_overlap)
            {
                dvz_memcpy(st->overlap_color, 4, p, 4);
                st->has_overlap = true;
            }
        }
}



/**
 * Count pixels that differ between two captures, split by distance to the fill outer boundary.
 */
static void _sm_diff(
    const uint8_t* a, const uint8_t* b, uint32_t fw, uint32_t fh, const SmPoly* e, const SmPoly* q,
    uint32_t* near_edges, uint32_t* far_from_edges)
{
    *near_edges = 0;
    *far_from_edges = 0;
    for (uint32_t y = 0; y < fh; y++)
        for (uint32_t x = 0; x < fw; x++)
        {
            const uint8_t* p = &a[((size_t)y * fw + x) * 4];
            const uint8_t* r = &b[((size_t)y * fw + x) * 4];
            if (_sm_near(p, r, 1) && abs(p[3] - r[3]) <= 1)
                continue;
            const double d0 = _sm_poly_dist(e, x + 0.5, y + 0.5, NULL);
            const double d1 = _sm_poly_dist(q, x + 0.5, y + 0.5, NULL);
            if ((d0 < d1 ? d0 : d1) <= 2.5)
                (*near_edges)++;
            else
                (*far_from_edges)++;
        }
}



/**
 * SOURCE panel MSAA covers imported triangle fills. For DPR 1 and 2 and user scale 2, 1x and 4x
 * captures differ only within 2.5 px of the true fill boundaries; 4x boundary pixels mix fill and
 * face colors; interiors of the 24-triangle fan and of the two-triangle translucent quad stay
 * uniform (no cracks or visible internal diagonals); overlays, the face and the background are
 * identical, so text and ticks are not blurred; reversing the source order changes the overlap.
 */
static int test_source_msaa_gpu_fill_edges(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t one[SM_MAX_W * SM_MAX_H * 4], four[SM_MAX_W * SM_MAX_H * 4];
    const SmCase cases[3][2] = {
        {{"source_msaa_1x.png", 1, 1, 1, false, false},
         {"source_msaa_4x.png", 4, 1, 1, false, false}},
        {{"source_msaa_dpr2_1x.png", 1, 2, 1, false, false},
         {"source_msaa_dpr2_4x.png", 4, 2, 1, false, false}},
        {{"source_msaa_user2_1x.png", 1, 1, 2, false, false},
         {"source_msaa_user2_4x.png", 4, 1, 2, false, false}},
    };
    uint8_t forward_overlap[4] = {0};
    for (uint32_t k = 0; k < 3; k++)
    {
        SmPoly e = {0}, q = {0};
        uint32_t fw = 0, fh = 0;
        SmStats st[2] = {0};
        for (uint32_t s = 0; s < 2; s++)
        {
            const SmCase* c = &cases[k][s];
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, SM_W, SM_H, 0);
            DvzPanel* panel = _sm_scene(scene, figure, c, NULL);
            int rc = _sm_render(suite, scene, figure, c, s == 0 ? one : four);
            if (rc == 0)
            {
                dvz_scene_destroy(scene);
                return 0;
            }
            AT(rc == 1);
            fw = (uint32_t)lroundf((float)SM_W * c->device);
            fh = (uint32_t)lroundf((float)SM_H * c->device);
            _sm_polys(panel, c->device, &e, &q);
            _sm_stats(s == 0 ? one : four, fw, fh, &e, &q, &st[s]);
            log_info(
                "%s: mixed %u out-of-range %u interior-bad %u quad-bad %u", c->name, st[s].mixed,
                st[s].out_of_range, st[s].interior_bad, st[s].quad_bad);
            dvz_scene_destroy(scene);
        }
        const float dev = cases[k][0].device;
        // Single-sample triangle fills have hard edges; 4x mixes fill and face at the boundary.
        AT(st[0].mixed <= 2);
        AT(st[1].mixed >= (uint32_t)(40 * dev));
        AT(st[1].out_of_range == 0);
        // Multi-triangle interiors: no dark cracks or internal diagonals in either capture.
        AT(st[0].interior_bad == 0 && st[1].interior_bad == 0);
        AT(st[0].has_quad && st[1].has_quad);
        AT(st[0].quad_bad == 0 && st[1].quad_bad == 0);
        // Translucent compositing is preserved: same quad-over-face and overlap colors.
        AT(st[0].has_overlap && st[1].has_overlap);
        AT(_sm_near(st[0].quad_color, st[1].quad_color, 1));
        AT(_sm_near(st[0].overlap_color, st[1].overlap_color, 1));
        const uint8_t fill[4] = {SM_ELLIPSE.r, SM_ELLIPSE.g, SM_ELLIPSE.b, 255};
        AT(!_sm_near(st[1].overlap_color, fill, 6));
        AT(!_sm_near(st[1].overlap_color, st[1].quad_color, 6));
        if (k == 0)
            dvz_memcpy(forward_overlap, 4, st[1].overlap_color, 4);
        // 1x and 4x differ only near the true outer fill boundaries: interiors, internal
        // diagonals, face, grid-free background, ticks and tick labels are identical.
        uint32_t near_edges = 0, far = 0;
        _sm_diff(one, four, fw, fh, &e, &q, &near_edges, &far);
        log_info(
            "%s: differing pixels near edges %u, elsewhere %u", cases[k][1].name, near_edges, far);
        AT(near_edges >= (uint32_t)(40 * dev));
        AT(far == 0);
    }

    // Source order: the opaque ellipse attached last covers the translucent quad.
    {
        const SmCase c = {"source_msaa_4x_reversed.png", 4, 1, 1, true, false};
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, SM_W, SM_H, 0);
        DvzPanel* panel = _sm_scene(scene, figure, &c, NULL);
        int rc = _sm_render(suite, scene, figure, &c, four);
        AT(rc == 1);
        SmPoly e = {0}, q = {0};
        _sm_polys(panel, 1, &e, &q);
        SmStats st = {0};
        _sm_stats(four, SM_W, SM_H, &e, &q, &st);
        const uint8_t fill[4] = {SM_ELLIPSE.r, SM_ELLIPSE.g, SM_ELLIPSE.b, 255};
        AT(st.has_overlap && _sm_near(st.overlap_color, fill, 1));
        AT(!_sm_near(st.overlap_color, forward_overlap, 6));
        AT(st.mixed > 40);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Plot face, grid and data keep their order with 4x SOURCE MSAA: the background fills the
 * reserves, the face reaches the plot corner, the grid lies over the face and the opaque fill
 * covers the grid.
 */
static int test_source_msaa_gpu_layer_order(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t rgba[SM_W * SM_H * 4];
    const SmCase c = {"source_msaa_4x_grid.png", 4, 1, 1, false, true};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, SM_W, SM_H, 0);
    DvzPanel* panel = _sm_scene(scene, figure, &c, NULL);
    int rc = _sm_render(suite, scene, figure, &c, rgba);
    if (rc == 0)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    AT(rc == 1);
    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    const uint8_t gray[4] = {128, 128, 128, 255}, blue[4] = {0, 0, 160, 255};
    const uint8_t fill[4] = {SM_ELLIPSE.r, SM_ELLIPSE.g, SM_ELLIPSE.b, 255};
#define SM_AT_PX(px, py, color, tol)                                                              \
    AT(_sm_near(&rgba[((size_t)(int)(py) * SM_W + (size_t)(int)(px)) * 4], color, tol))
    SM_AT_PX(plot.x + plot.width + 4, plot.y + plot.height / 2, gray, 3);
    SM_AT_PX(plot.x + plot.width - 4, plot.y + 4, SM_FACE, 3);
    double p[2] = {0};
    // Grid line y = 8 over the face, away from the fills.
    _sm_data_px(panel, 9.0, 8.0, 1, p);
    SM_AT_PX(p[0], p[1], blue, 40);
    // The opaque ellipse covers the grid lines x = 2 and y = 6.
    _sm_data_px(panel, 2.0, 6.5, 1, p);
    SM_AT_PX(p[0], p[1], fill, 3);
    _sm_data_px(panel, 3.0, 6.0, 1, p);
    SM_AT_PX(p[0], p[1], fill, 3);
    // The translucent quad lets the grid line y = 4 show through, darker than the quad on face.
    double on_line[2] = {0}, off_line[2] = {0};
    _sm_data_px(panel, 7.0, 4.0, 1, on_line);
    _sm_data_px(panel, 7.0, 4.6, 1, off_line);
    const uint8_t* lp = &rgba[((size_t)on_line[1] * SM_W + (size_t)on_line[0]) * 4];
    const uint8_t* fp = &rgba[((size_t)off_line[1] * SM_W + (size_t)off_line[0]) * 4];
    AT(!_sm_near(lp, fp, 20) && !_sm_near(lp, blue, 20));
    AT(lp[0] + lp[1] + lp[2] < fp[0] + fp[1] + fp[2]);
#undef SM_AT_PX
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * One app reuses its 4x SOURCE resources across frames, a resize and a data update, and matches
 * a fresh render at the final size; the app then destroys them.
 */
static int test_source_msaa_gpu_resize_update(TstContext* suite, const TstCase* item)
{
    (void)item;
    static uint8_t a[SM_MAX_W * SM_MAX_H * 4], b[SM_MAX_W * SM_MAX_H * 4];
    const uint32_t w2 = 480, h2 = 320;
    const SmCase c = {"source_msaa_resize.png", 4, 1, 1, false, false};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, SM_W, SM_H, 0);
    DvzVisual* ellipse = NULL;
    DvzPanel* panel = _sm_scene(scene, figure, &c, &ellipse);
    DvzApp* app = dvz_app(scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        tst_skip(suite, "GPU app creation failed");
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, SM_W, SM_H);
    ANN(view);
    for (uint32_t i = 0; i < 3; i++)
        AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_resize(view, w2, h2) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_canvas_capture_rgba_into(dvz_view_canvas(view), w2, h2, a, (DvzSize)w2 * h2 * 4) == 0);
    SmPoly e = {0}, q = {0};
    _sm_polys(panel, 1, &e, &q);
    SmStats st = {0};
    _sm_stats(a, w2, h2, &e, &q, &st);
    log_info("resized: mixed %u interior-bad %u", st.mixed, st.interior_bad);
    AT(st.mixed > 40 && st.out_of_range == 0 && st.interior_bad == 0 && st.quad_bad == 0);

    // Data update: new ellipse color, still antialiased.
    const DvzColor green = {20, 150, 40, 255};
    DvzColor colors[3 * SM_NPOLY];
    for (uint32_t i = 0; i < 3 * SM_NPOLY; i++)
        colors[i] = green;
    AT(dvz_visual_set_data(ellipse, "color", colors, 3 * SM_NPOLY) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_canvas_capture_rgba_into(dvz_view_canvas(view), w2, h2, b, (DvzSize)w2 * h2 * 4) == 0);
    double center[2] = {0};
    _sm_data_px(panel, 2.2, 6.4, 1, center);
    const uint8_t* pc = &b[((size_t)center[1] * w2 + (size_t)center[0]) * 4];
    const uint8_t g8[4] = {green.r, green.g, green.b, 255};
    AT(_sm_near(pc, g8, 1));
    uint32_t near_edges = 0, far = 0;
    _sm_diff(a, b, w2, h2, &e, &q, &near_edges, &far);
    AT(far > 0); // the interior changed color
    char path[TST_PATH_MAX] = {0};
    if (tst_tmp_path("source_msaa_updated.png", path, sizeof(path)) == 0 &&
        dvz_view_capture_png(view, path) == 0)
        log_info("source msaa capture: %s", path);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);

    // The resized frame matches a fresh 4x render at the final size.
    scene = dvz_scene();
    figure = dvz_figure(scene, w2, h2, 0);
    panel = _sm_scene(scene, figure, &c, NULL);
    app = dvz_app(scene);
    ANN(app);
    view = dvz_view_offscreen(app, figure, w2, h2);
    ANN(view);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_canvas_capture_rgba_into(dvz_view_canvas(view), w2, h2, b, (DvzSize)w2 * h2 * 4) == 0);
    _sm_diff(a, b, w2, h2, &e, &q, &near_edges, &far);
    log_info("resized vs fresh: %u near edges, %u elsewhere", near_edges, far);
    AT(near_edges == 0 && far == 0);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry point                                                                                  */
/*************************************************************************************************/

int test_scene_source_msaa(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("source-msaa");
    const char* tags = "scene";
    TST_CASE(test_source_msaa_routing);
    TST_CASE(test_source_msaa_fallback_report);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP && defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    const char* gpu_names[3] = {
        "test_source_msaa_gpu_fill_edges", "test_source_msaa_gpu_layer_order",
        "test_source_msaa_gpu_resize_update"};
    TstFunction gpu_fns[3] = {
        test_source_msaa_gpu_fill_edges, test_source_msaa_gpu_layer_order,
        test_source_msaa_gpu_resize_update};
    for (uint32_t i = 0; i < 3; i++)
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
