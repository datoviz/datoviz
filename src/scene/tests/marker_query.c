/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Circular item query tests for ordinary markers, stock markers and stock symbols             */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "../query/internal.h"
#include "_assertions.h"
#include "_alloc.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define MQ_SIZE 128
#define MQ_ROWS 4

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
#define MQ_HAS_FRAMED 1
#else
#define MQ_HAS_FRAMED 0
#endif



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

/* Every kind draws hollow shapes: transparent faces with an opaque edge. */
typedef enum
{
    MQ_BUILTIN = 0,
    MQ_FRAMED,
    MQ_STOCK_MARKER,
    MQ_STOCK_SYMBOL,
    MQ_KIND_COUNT,
} MqKind;

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint64_t request_id;
} MqFixture;

/* Expected answer at one logical pixel; a negative row expects a miss. */
typedef struct
{
    double x;
    double y;
    int32_t row;
} MqSample;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create a scene with one full panel and a [-1, 1] data view.
 *
 * @param order panel paint order
 * @param fx output fixture
 * @return 0 on success
 */
static int _mq_scene(DvzPanelPaintOrder order, MqFixture* fx)
{
    *fx = (MqFixture){.request_id = 1};
    fx->scene = dvz_scene();
    AT(fx->scene != NULL);
    fx->figure = dvz_figure(fx->scene, MQ_SIZE, MQ_SIZE, 0);
    AT(fx->figure != NULL);
    fx->panel = dvz_panel_full(fx->figure);
    AT(fx->panel != NULL);
    AT(dvz_panel_set_paint_order(fx->panel, order) == DVZ_OK);
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_FREE;
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -1;
    view.domain_x[1] = view.domain_y[1] = 1;
    AT(dvz_panel_set_view2d(fx->panel, &view) == DVZ_OK);
    return 0;
}



/**
 * Release the app and scene.
 *
 * @param fx fixture
 */
static void _mq_close(MqFixture* fx)
{
    if (fx->app != NULL)
        dvz_app_destroy(fx->app);
    dvz_scene_destroy(fx->scene);
    *fx = (MqFixture){0};
}



/**
 * Attach a visual in the plot rectangle.
 *
 * @param fx fixture
 * @param visual the visual
 * @return 0 on success
 */
static int _mq_attach(MqFixture* fx, DvzVisual* visual)
{
    AT(visual != NULL);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.clip_rect = DVZ_VISUAL_CLIP_PLOT;
    attach.viewport_rect = DVZ_VISUAL_VIEWPORT_PLOT;
    AT(dvz_panel_add_visual(fx->panel, visual, &attach) == DVZ_OK);
    return 0;
}



/**
 * Create one ordinary marker batch with a hollow style.
 *
 * @param scene the scene
 * @param framed whether to draw a framed vector path instead of a built-in symbol
 * @param xy row positions
 * @param sizes row diameters
 * @param count row count, at most MQ_ROWS
 * @return the visual, or NULL on error
 */
static DvzVisual*
_mq_ordinary(DvzScene* scene, bool framed, const double* xy, const double* sizes, uint32_t count)
{
    vec3 positions[MQ_ROWS] = {0};
    DvzColor colors[MQ_ROWS] = {0};
    float diameters[MQ_ROWS] = {0};
    float angles[MQ_ROWS] = {0};
    uint32_t shapes[MQ_ROWS] = {0};
    DvzVisual* visual = dvz_marker(scene, 0);
    if (visual == NULL || count > MQ_ROWS)
        return NULL;
    uint32_t shape = DVZ_MARKER_SHAPE_SQUARE;
    if (framed)
    {
        const double frame[4] = {0, 0, 10, 10};
        DvzSymbolSet* symbols = dvz_symbol_set(scene, 0);
        if (symbols == NULL)
            return NULL;
        shape =
            dvz_symbol_svg_path_frame(symbols, NULL, "M2,2 L8,2 L8,8 L2,8 Z", frame, 32, 32, NULL);
        if (shape == DVZ_SYMBOL_ID_INVALID || dvz_marker_set_symbols(visual, symbols) != DVZ_OK)
            return NULL;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        positions[i][0] = (float)xy[2 * i];
        positions[i][1] = (float)xy[2 * i + 1];
        diameters[i] = (float)sizes[i];
        angles[i] = .7f;
        shapes[i] = shape;
    }
    DvzMarkerStyle style = dvz_marker_style();
    style.aspect = framed ? DVZ_SHAPE_ASPECT_OUTLINE : DVZ_SHAPE_ASPECT_STROKE;
    style.edge_color = (DvzColor){255, 0, 0, 255};
    style.stroke_width_px = 2;
    if (dvz_visual_set_data(visual, "position", positions, count) != 0 ||
        dvz_visual_set_data(visual, "color", colors, count) != 0 ||
        dvz_visual_set_data(visual, "size", diameters, count) != 0 ||
        dvz_visual_set_data(visual, "angle", angles, count) != 0 ||
        dvz_visual_set_data(visual, "shape", shapes, count) != 0 ||
        dvz_marker_set_style(visual, &style) != DVZ_OK)
        return NULL;
    return visual;
}



/**
 * Create one hollow stock batch.
 *
 * @param scene the scene
 * @param symbol whether to build a vector symbol instead of a V1 marker
 * @param xy row positions
 * @param sizes row diameters, positive for a V1 marker
 * @param count row count, at most MQ_ROWS
 * @param hidden_row row without any visible color, or a negative value
 * @return the visual, or NULL on error
 */
static DvzVisual* _mq_stock(
    DvzScene* scene, bool symbol, const double* xy, const double* sizes, uint32_t count,
    int32_t hidden_row)
{
    double angles[MQ_ROWS] = {.7, .7, .7, .7};
    uint32_t indices[MQ_ROWS] = {0, 1, 2, 3};
    uint8_t faces[4 * MQ_ROWS] = {0};
    uint8_t edges[4 * MQ_ROWS] = {0};
    if (count > MQ_ROWS)
        return NULL;
    for (uint32_t i = 0; i < count; i++)
        edges[4 * i + 3] = (int32_t)i == hidden_row ? 0 : 255;
    DvzVisual* visual = NULL;
    if (symbol)
    {
        const double square[8] = {-.5, -.5, .5, -.5, .5, .5, -.5, .5};
        DvzStockSymbolDescV1 desc = dvz_stock_symbol_desc_v1();
        desc.item_count = count;
        desc.positions = (DvzStockMarkerF64SpanV1){xy, 16 * (uint64_t)count};
        desc.nominal_sizes_px = (DvzStockMarkerF64SpanV1){sizes, 8 * (uint64_t)count};
        desc.angles_rad = (DvzStockMarkerF64SpanV1){angles, 8 * (uint64_t)count};
        desc.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){faces, 4 * (uint64_t)count};
        desc.edge_rgba8 = (DvzStockMarkerRGBA8SpanV1){edges, 4 * (uint64_t)count};
        desc.style.topology = DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED;
        desc.style.vertex_count = 4;
        desc.style.stroke_width_px = 2;
        memcpy(desc.style.vertices, square, sizeof(square));
        return dvz_stock_symbol_v1(scene, &desc, &visual) == DVZ_OK ? visual : NULL;
    }
    DvzStockMarkerDescV1 desc = dvz_stock_marker_desc_v1();
    desc.item_count = count;
    desc.source_count = 2 * count;
    desc.positions = (DvzStockMarkerF64SpanV1){xy, 16 * (uint64_t)count};
    desc.source_indices = (DvzStockMarkerU32SpanV1){indices, 4 * (uint64_t)count};
    desc.nominal_sizes_px = (DvzStockMarkerF64SpanV1){sizes, 8 * (uint64_t)count};
    desc.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){faces, 4 * (uint64_t)count};
    desc.edge_rgba8 = (DvzStockMarkerRGBA8SpanV1){edges, 4 * (uint64_t)count};
    desc.style.stroke_width_px = 2;
    return dvz_stock_marker_v1(scene, &desc, &visual) == DVZ_OK ? visual : NULL;
}



/**
 * Create a hollow batch of one kind, with row 2 hidden.
 *
 * Symbols and ordinary markers hide row 2 by a zero size. A V1 marker has no zero size, so its
 * row 2 has no visible color instead.
 *
 * @param scene the scene
 * @param kind batch kind
 * @param xy row positions
 * @param sizes row diameters
 * @return the visual, or NULL on error
 */
static DvzVisual* _mq_batch(DvzScene* scene, MqKind kind, const double* xy, const double* sizes)
{
    double rows[MQ_ROWS] = {sizes[0], sizes[1], kind == MQ_STOCK_MARKER ? 20 : 0, sizes[3]};
    if (kind == MQ_STOCK_MARKER || kind == MQ_STOCK_SYMBOL)
        return _mq_stock(
            scene, kind == MQ_STOCK_SYMBOL, xy, rows, MQ_ROWS, kind == MQ_STOCK_MARKER ? 2 : -1);
    return _mq_ordinary(scene, kind == MQ_FRAMED, xy, rows, MQ_ROWS);
}



/**
 * Build the item query plan of one attached visual at the panel center.
 *
 * @param fx fixture
 * @param visual attached marker or stock batch
 * @param pending output request, which the context borrows
 * @param ctx output build context
 * @param plan output plan, released by the caller
 * @return 0 on success
 */
static int _mq_plan(
    MqFixture* fx, DvzVisual* visual, DvzPendingQueryRequest* pending,
    DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan)
{
    AT(_scene_figure_resolve_layouts(fx->figure));
    *pending = (DvzPendingQueryRequest){.panel = fx->panel, .x = 64, .y = 64};
    pending->request.request_id = 1;
    pending->request.target = DVZ_SCENE_TARGET_ITEM;
    *ctx = (DvzSceneQueryBuildContext){
        .figure = fx->figure,
        .panel = fx->panel,
        .visual = visual,
        .pending = pending,
        .profile = DVZ_QUERY_PROFILE_U32_R32,
    };
    AT(_scene_query_request_ndc(fx->figure, fx->panel, 64, 64, ctx->request_ndc));
    const DvzSceneQueryFamilyOps* ops =
        _dvz_scene_query_family_ops_for_visual(fx->panel, visual, &pending->request);
    AT(ops != NULL);
    AT(ops->build(ctx, plan));
    return 0;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Check the setter domain and the capability contract of sealed stock batches.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xy[2] = {0, 0}, size[1] = {20};
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzVisual* visuals[3] = {
        _mq_ordinary(scene, false, xy, size, 1), _mq_stock(scene, false, xy, size, 1, -1),
        _mq_stock(scene, true, xy, size, 1, -1)};
    for (uint32_t k = 0; k < 3; k++)
    {
        DvzVisual* v = visuals[k];
        AT(v != NULL);
        const bool stock = k > 0;
        // Without the region, ordinary markers keep their contract and stock batches stay sealed.
        const DvzResult before = dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM);
        AT(before == (stock ? DVZ_ERROR : DVZ_OK));
        AT(!_visual_family_state(v)->marker_pick.enabled);
        AT(dvz_marker_set_pick_radius(v, -1, 1) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, NAN, 1) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, INFINITY, 1) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, 0, 0) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, 0, -1) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, 0, NAN) == DVZ_ERROR);
        AT(dvz_marker_set_pick_radius(v, 0, INFINITY) == DVZ_ERROR);
        AT(!_visual_family_state(v)->marker_pick.enabled);

        const uint64_t generation = scene->query_content_generation;
        AT(dvz_marker_set_pick_radius(v, 0, 1) == DVZ_OK);
        AT(scene->query_content_generation == generation + 1);
        AT(dvz_marker_set_pick_radius(v, 0, 1) == DVZ_OK);
        AT(scene->query_content_generation == generation + 1);
        AT(dvz_marker_set_pick_radius(v, 5, .5f) == DVZ_OK);
        AT(_visual_family_state(v)->marker_pick.min_radius_px == 5);
        AT(_visual_family_state(v)->marker_pick.diameter_scale == .5f);

        AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(v->query_capabilities == DVZ_QUERY_CAPABILITY_ITEM);
        AT(dvz_visual_validate(v, NULL));
        if (stock)
        {
            AT(dvz_visual_set_query_capabilities(
                   v, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE) == DVZ_ERROR);
            AT(v->query_capabilities == DVZ_QUERY_CAPABILITY_ITEM);
        }
        AT(dvz_visual_set_query_capabilities(v, 0) == DVZ_OK);
        AT(dvz_visual_validate(v, NULL));
    }
    AT(dvz_marker_set_pick_radius(NULL, 0, 1) == DVZ_ERROR);
    AT(dvz_marker_set_pick_radius(dvz_point(scene, 0), 0, 1) == DVZ_OK);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the uploaded discs: scale, minimum, user scale, hidden rows and unchanged defaults.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_discs(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xy[2 * MQ_ROWS] = {0, 0, -.75, -.75, .75, .75, 1.2, 0};
    const double sizes[MQ_ROWS] = {40, 4, 0, 80};
    for (uint32_t k = 0; k < MQ_KIND_COUNT; k++)
    {
        if (k == MQ_FRAMED && !MQ_HAS_FRAMED)
            continue;
        MqFixture fx = {0};
        AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
        DvzVisual* v = _mq_batch(fx.scene, (MqKind)k, xy, sizes);
        AT(_mq_attach(&fx, v) == 0);
        AT(dvz_marker_set_pick_radius(v, 8, .5f) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        for (uint32_t scaled = 0; scaled < 2; scaled++)
        {
            fx.figure->user_scale = scaled ? 1.5f : 1;
            DvzPendingQueryRequest pending = {0};
            DvzSceneQueryBuildContext ctx = {0};
            DvzSceneQueryPlan plan = {0};
            AT(_mq_plan(&fx, v, &pending, &ctx, &plan) == 0);
            // Draw-wide controls live in the query material, not the retained rows.
            const double expected[MQ_ROWS] = {40, 4, 0, 80};
            AT(plan.scratch.query_size != NULL);
            for (uint32_t i = 0; i < MQ_ROWS; i++)
            {
                AT(fabs(plan.scratch.query_size[i] - expected[i]) < 1e-4);
                AT(plan.scratch.query_identity[i].id == i + 1);
                AT((plan.scratch.query_identity[i].alpha > 0) == (i != 2));
            }
            _scene_query_scratch_destroy(&plan.scratch);
        }
        _mq_close(&fx);
    }

    // Without the region, an ordinary marker keeps its retained sizes and its face alpha test.
    MqFixture fx = {0};
    AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
    DvzVisual* v = _mq_ordinary(fx.scene, false, xy, sizes, MQ_ROWS);
    AT(_mq_attach(&fx, v) == 0);
    AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    DvzPendingQueryRequest pending = {0};
    DvzSceneQueryBuildContext ctx = {0};
    DvzSceneQueryPlan plan = {0};
    AT(_mq_plan(&fx, v, &pending, &ctx, &plan) == 0);
    AT(plan.scratch.query_size == NULL);
    AT(plan.scratch.query_identity[0].alpha == 0);
    _scene_query_scratch_destroy(&plan.scratch);
    _mq_close(&fx);
    return 0;
}



/**
 * Check which colors make a row answer.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_visibility(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xy[2] = {0, 0}, size[1] = {20}, angle[1] = {0};
    const struct
    {
        uint32_t topology;
        uint32_t split;
        uint8_t face;
        uint8_t alternate;
        bool visible;
    } cases[] = {
        {DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED, DVZ_STOCK_SYMBOL_SPLIT_V1_NONE, 255, 0, true},
        {DVZ_STOCK_SYMBOL_TOPOLOGY_V1_CLOSED, DVZ_STOCK_SYMBOL_SPLIT_V1_NONE, 0, 0, false},
        {DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC, DVZ_STOCK_SYMBOL_SPLIT_V1_LEFT, 0, 1, true},
        {DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC, DVZ_STOCK_SYMBOL_SPLIT_V1_NONE, 0, 1, false},
        // An open outline has no area, so its face color paints nothing without a stroke.
        {DVZ_STOCK_SYMBOL_TOPOLOGY_V1_OPEN, DVZ_STOCK_SYMBOL_SPLIT_V1_NONE, 255, 0, false},
    };
    const double square[8] = {-.5, -.5, .5, -.5, .5, .5, -.5, .5};
    for (uint32_t c = 0; c < DVZ_ARRAY_COUNT(cases); c++)
    {
        MqFixture fx = {0};
        AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
        const uint8_t face[4] = {0, 0, 0, cases[c].face};
        DvzStockSymbolDescV1 desc = dvz_stock_symbol_desc_v1();
        desc.item_count = 1;
        desc.positions = (DvzStockMarkerF64SpanV1){xy, 16};
        desc.nominal_sizes_px = (DvzStockMarkerF64SpanV1){size, 8};
        desc.angles_rad = (DvzStockMarkerF64SpanV1){angle, 8};
        desc.face_rgba8 = (DvzStockMarkerRGBA8SpanV1){face, 4};
        desc.style.topology = cases[c].topology;
        desc.style.split = cases[c].split;
        desc.style.alternate_rgba8[3] = cases[c].alternate;
        desc.style.stroke_width_px = 0;
        if (cases[c].topology != DVZ_STOCK_SYMBOL_TOPOLOGY_V1_DISC)
        {
            desc.style.vertex_count = 4;
            memcpy(desc.style.vertices, square, sizeof(square));
        }
        DvzVisual* v = NULL;
        AT(dvz_stock_symbol_v1(fx.scene, &desc, &v) == DVZ_OK);
        AT(_mq_attach(&fx, v) == 0);
        AT(dvz_marker_set_pick_radius(v, 30, 1) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        DvzPendingQueryRequest pending = {0};
        DvzSceneQueryBuildContext ctx = {0};
        DvzSceneQueryPlan plan = {0};
        AT(_mq_plan(&fx, v, &pending, &ctx, &plan) == 0);
        AT((plan.scratch.query_identity[0].alpha > 0) == cases[c].visible);
        _scene_query_scratch_destroy(&plan.scratch);
        _mq_close(&fx);
    }
    return 0;
}



/**
 * Check that both shader formats emit the disc query as instanced quads.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_emit(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const double xy[2 * MQ_ROWS] = {0, 0, -.75, -.75, .75, .75, 1.2, 0};
    const double sizes[MQ_ROWS] = {40, 4, 0, 80};
    for (uint32_t wgsl = 0; wgsl < 2; wgsl++)
    {
        for (uint32_t k = 0; k < MQ_KIND_COUNT; k++)
        {
            if (k == MQ_FRAMED && !MQ_HAS_FRAMED)
                continue;
            MqFixture fx = {0};
            AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
            DvzVisual* v = _mq_batch(fx.scene, (MqKind)k, xy, sizes);
            AT(_mq_attach(&fx, v) == 0);
            AT(dvz_marker_set_pick_radius(v, 0, 1) == DVZ_OK);
            AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
            DvzPendingQueryRequest pending = {0};
            DvzSceneQueryBuildContext ctx = {0};
            DvzSceneQueryPlan plan = {0};
            AT(_mq_plan(&fx, v, &pending, &ctx, &plan) == 0);

            DvzCapabilitySnapshot caps = dvz_capability_snapshot();
            caps.shader_format_wgsl = wgsl != 0;
            caps.shader_format_glsl = wgsl == 0;
            DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
            cfg.shader_format = wgsl ? DVZ_SCENE_SHADER_FORMAT_WGSL : DVZ_SCENE_SHADER_FORMAT_GLSL;
            cfg.target_width = plan.target_width;
            cfg.target_height = plan.target_height;
            cfg.color_target_format = plan.format;
            DvzDiagnosticReport report;
            dvz_diagnostic_report_init(&report);
            DvzFramePlanEmitter* emitter = dvz_frame_plan_emitter();
            AT(emitter != NULL);
            DvzDrp2CommandStream* stream =
                dvz_frame_plan_emitter_emit_drp2(emitter, plan.scratch.plan, &caps, &report, &cfg);
            for (uint32_t n = 0; n < dvz_diagnostic_report_count(&report); n++)
                dvz_fprintf(stderr, "marker query: %s\n", dvz_diagnostic_report_get(&report, n));
            AT(stream != NULL && dvz_diagnostic_report_count(&report) == 0);
            uint32_t stages = 0;
            uint32_t draws = 0;
            for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
            {
                const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
                if (cmd->type == DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE)
                {
                    const char* code = cmd->u.create_shader_module.code;
                    // The GLSL route may carry precompiled SPIR-V instead of text.
                    AT(!wgsl || (code != NULL && strstr(code, "radius") != NULL));
                    stages++;
                }
                if (cmd->type == DVZ_DRP2_COMMAND_DRAW)
                {
                    AT(cmd->u.draw.vertex_count == 6);
                    AT(cmd->u.draw.instance_count == MQ_ROWS);
                    draws++;
                }
            }
            AT(stages == 2);
            AT(draws == 1);
            _test_scene_stream_destroy(stream);
            dvz_frame_plan_emitter_destroy(emitter);
            _scene_query_scratch_destroy(&plan.scratch);
            _mq_close(&fx);
        }
    }
    return 0;
}



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  GPU helpers                                                                                  */
/*************************************************************************************************/

/**
 * Open the offscreen app view, or report a skip.
 *
 * @param suite active test context
 * @param fx fixture
 * @param out_opened output: false after a GPU fixture skip
 * @return 0 on success
 */
static int _mq_open(TstContext* suite, MqFixture* fx, bool* out_opened)
{
    *out_opened = false;
    fx->app = _test_scientific_app(suite, fx->scene);
    if (fx->app == NULL)
        return 0;
    fx->view = dvz_view_offscreen(fx->app, fx->figure, MQ_SIZE, MQ_SIZE);
    AT(fx->view != NULL);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    *out_opened = true;
    return 0;
}



/**
 * Query one logical panel pixel through the frame loop.
 *
 * @param fx fixture
 * @param x panel x
 * @param y panel y
 * @param out output result
 * @return 0 on success
 */
static int _mq_query(MqFixture* fx, double x, double y, DvzQueryResult* out)
{
    const uint64_t request_id = fx->request_id++;
    AT(dvz_panel_query_px(
           fx->panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    *out = (DvzQueryResult){0};
    AT(dvz_scene_poll_query(fx->scene, out));
    AT(out->request_id == request_id);
    return 0;
}



/**
 * Check the row and visual answering one logical pixel.
 *
 * @param fx fixture
 * @param x panel x
 * @param y panel y
 * @param visual expected visual, ignored for a miss
 * @param row expected batch row, negative for a miss
 * @return 0 on success
 */
static int _mq_expect(MqFixture* fx, double x, double y, const DvzVisual* visual, int32_t row)
{
    DvzQueryResult result = {0};
    AT(_mq_query(fx, x, y, &result) == 0);
    if (result.hit != (row >= 0) || (row >= 0 && result.item_id != (uint64_t)row))
        log_error(
            "marker query at (%g, %g): status=%u hit=%d item=%u, expected row %d", x, y,
            (uint32_t)result.status, (int)result.hit, (uint32_t)result.item_id, row);
    AT(result.hit == (row >= 0));
    if (row < 0)
    {
        AT(result.status == DVZ_QUERY_STATUS_MISS);
        return 0;
    }
    AT(result.status == DVZ_QUERY_STATUS_HIT);
    AT(result.visual_id == _scene_visual_public_id(fx->scene, visual));
    AT(result.visual_family == dvz_visual_family(visual));
    AT(result.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(result.item_id == (uint64_t)row);
    AT(result.resolved_id == (uint64_t)row);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * A second circular point pick reuses rows until the authored diameter changes.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_point_query_reuse(TstContext* suite, const TstCase* item)
{
    (void)item;
    MqFixture fx = {0};
    AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
    DvzVisual* v = dvz_point(fx.scene, 0);
    AT(v != NULL);
    vec3 position = {0};
    DvzColor color = {255, 0, 0, 255};
    float size = 10;
    AT(dvz_visual_set_data(v, "position", &position, 1) == DVZ_OK);
    AT(dvz_visual_set_data(v, "color", &color, 1) == DVZ_OK);
    AT(dvz_visual_set_data(v, "size", &size, 1) == DVZ_OK);
    AT(_mq_attach(&fx, v) == 0);
    AT(dvz_marker_set_pick_radius(v, 8, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    bool opened = false;
    AT(_mq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _mq_close(&fx);
        return 0;
    }
    _dvz_scene_query_timing_enable(fx.scene, true);
    AT(_mq_expect(&fx, 70, 64, v, 0) == 0);
    AT(_mq_expect(&fx, 80, 64, v, -1) == 0);
    DvzSceneQueryTiming timing = {0};
    AT(_dvz_scene_query_timing_get(fx.scene, &timing));
    AT(timing.static_upload_bytes == 0);
    AT(timing.retained_resource_bytes > 0);

    // Grow the hit region, hide it, then restore it without changing retained rows.
    AT(dvz_point_set_size_scale(v, 4) == DVZ_OK);
    AT(_mq_expect(&fx, 80, 64, v, 0) == 0);
    AT(_dvz_scene_query_timing_get(fx.scene, &timing));
    AT(timing.static_upload_bytes == 0);
    AT(dvz_point_set_size_scale(v, 0) == DVZ_OK);
    AT(_mq_expect(&fx, 64, 64, v, -1) == 0);
    AT(dvz_point_set_size_scale(v, 1) == DVZ_OK);
    AT(_mq_expect(&fx, 70, 64, v, 0) == 0);

    // Reproject the same origin at x=96. The old center must no longer hit.
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_FREE;
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = -.75;
    view.domain_x[1] = .25;
    view.domain_y[0] = -.5;
    view.domain_y[1] = .5;
    AT(dvz_panel_set_view2d(fx.panel, &view) == DVZ_OK);
    AT(_mq_expect(&fx, 64, 64, v, -1) == 0);
    AT(_dvz_scene_query_timing_get(fx.scene, &timing));
    AT(timing.static_upload_bytes == 0);
    AT(_mq_expect(&fx, 96, 64, v, 0) == 0);

    size = 40;
    AT(dvz_visual_set_data(v, "size", &size, 1) == DVZ_OK);
    AT(_mq_expect(&fx, 80, 64, v, 0) == 0);
    AT(_dvz_scene_query_timing_get(fx.scene, &timing));
    AT(timing.static_upload_bytes > 0);
    color.a = 0;
    AT(dvz_visual_set_data(v, "color", &color, 1) == DVZ_OK);
    AT(_mq_expect(&fx, 96, 64, v, -1) == 0);
    _mq_close(&fx);
    return 0;
}


/**
 * Query hollow, tiny, hidden and clipped rows of every kind at two display densities.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_regions(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double xy[2 * MQ_ROWS] = {0, 0, -.75, -.75, .75, .75, 1.2, 0};
    const double sizes[MQ_ROWS] = {40, 4, 0, 80};
    const MqSample samples[] = {
        {64, 64, 0},   // hollow center
        {82, 64, 0},   // inside the radius of 20
        {87, 64, -1},  // between rows
        {81, 81, -1},  // corner of the enclosing square, outside the disc
        {22, 112, 1},  // inside the minimum radius of 8, outside the drawn radius of 2
        {26, 112, -1}, // outside the minimum radius
        {112, 16, -1}, // hidden row: the minimum radius does not revive it
        {120, 64, 3},  // visible part of a row centered outside the plot
    };
    for (uint32_t k = 0; k < MQ_KIND_COUNT; k++)
    {
        if (k == MQ_FRAMED && !MQ_HAS_FRAMED)
            continue;
        MqFixture fx = {0};
        AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
        DvzVisual* v = _mq_batch(fx.scene, (MqKind)k, xy, sizes);
        AT(_mq_attach(&fx, v) == 0);
        AT(dvz_marker_set_pick_radius(v, 8, 1) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(v, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        bool opened = false;
        AT(_mq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _mq_close(&fx);
            return 0;
        }
        _dvz_scene_query_timing_enable(fx.scene, true);
        for (uint32_t dpi = 1; dpi <= 2; dpi++)
        {
            if (dpi == 2)
                AT(dvz_view_resize_scaled(fx.view, MQ_SIZE, MQ_SIZE, 2) == DVZ_OK);
            for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(samples); i++)
                AT(_mq_expect(&fx, samples[i].x, samples[i].y, v, samples[i].row) == 0);
        }
        if (v->type == DVZ_VISUAL_TYPE_MARKER)
        {
            DvzSceneQueryTiming timing = {0};
            AT(_dvz_scene_query_timing_get(fx.scene, &timing));
            AT(timing.static_upload_bytes == 0);
            AT(timing.retained_resource_bytes > 0);
        }
        if (k == MQ_BUILTIN)
        {
            // Diameter updates invalidate query geometry, preserving the minimum pixel radius.
            AT(dvz_marker_set_size_scale(v, .5f) == DVZ_OK);
            AT(_mq_expect(&fx, 50, 64, v, -1) == 0);
            AT(_mq_expect(&fx, 22, 112, v, 1) == 0);
            AT(dvz_marker_set_size_scale(v, 2.0f) == DVZ_OK);
            AT(_mq_expect(&fx, 28, 64, v, 0) == 0);
            AT(dvz_marker_set_size_scale(v, 1.0f) == DVZ_OK);
            AT(_mq_expect(&fx, 28, 64, v, -1) == 0);
            AT(dvz_marker_set_size_scale(v, 0.0f) == DVZ_OK);
            AT(_mq_expect(&fx, 64, 64, v, -1) == 0);
            AT(_mq_expect(&fx, 16, 112, v, -1) == 0);
            AT(dvz_marker_set_size_scale(v, 1.0f) == DVZ_OK);
        }
        // A padded texture excludes its margin; the change applies to the next query.
        AT(dvz_marker_set_pick_radius(v, 0, .5f) == DVZ_OK);
        AT(_mq_expect(&fx, 72, 64, v, 0) == 0);
        AT(_mq_expect(&fx, 77, 64, v, -1) == 0);
        AT(_mq_expect(&fx, 22, 112, v, -1) == 0);
        _mq_close(&fx);
    }
    return 0;
}



/**
 * Check that the topmost painted row answers, within and across batches.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_painter_order(TstContext* suite, const TstCase* item)
{
    (void)item;
    // Rows 0 and 1 overlap at the center: the later row paints over the earlier one.
    const double xy[4] = {-.1, 0, .1, 0}, sizes[2] = {60, 60};
    for (uint32_t c = 0; c < 4; c++)
    {
        const bool marker_last = (c & 1) != 0;
        const bool symbol = (c & 2) != 0;
        MqFixture fx = {0};
        AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_SOURCE, &fx) == 0);
        DvzVisual* marker = _mq_ordinary(fx.scene, false, xy, sizes, 2);
        DvzVisual* stock = _mq_stock(fx.scene, symbol, xy, sizes, 2, -1);
        AT(_mq_attach(&fx, marker_last ? stock : marker) == 0);
        AT(_mq_attach(&fx, marker_last ? marker : stock) == 0);
        DvzVisual* top = marker_last ? marker : stock;
        DvzVisual* bottom = marker_last ? stock : marker;
        AT(dvz_marker_set_pick_radius(marker, 0, 1) == DVZ_OK);
        AT(dvz_marker_set_pick_radius(stock, 0, 1) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(stock, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        bool opened = false;
        AT(_mq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _mq_close(&fx);
            return 0;
        }
        AT(_mq_expect(&fx, 64, 64, top, 1) == 0);
        AT(_mq_expect(&fx, 32, 64, top, 0) == 0);
        // Where the top batch shrinks away, the batch below answers.
        AT(dvz_marker_set_pick_radius(top, 0, .1f) == DVZ_OK);
        AT(_mq_expect(&fx, 64, 64, bottom, 1) == 0);
        AT(dvz_marker_set_pick_radius(top, 0, 1) == DVZ_OK);
        dvz_visual_set_visible(top, false);
        AT(_mq_expect(&fx, 64, 64, bottom, 1) == 0);
        AT(_mq_expect(&fx, 64, 8, bottom, -1) == 0);
        _mq_close(&fx);
    }
    return 0;
}



/**
 * Check the stock guard: no region keeps the panel unsupported, no capability blocks the disc.
 *
 * @param suite test context
 * @param item test descriptor
 * @return 0 on success
 */
static int test_marker_query_guards(TstContext* suite, const TstCase* item)
{
    (void)item;
    const double xy[2] = {0, 0}, size[1] = {40};
    MqFixture fx = {0};
    AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
    DvzVisual* marker = _mq_ordinary(fx.scene, false, xy, size, 1);
    DvzVisual* stock = _mq_stock(fx.scene, true, xy, size, 1, -1);
    AT(_mq_attach(&fx, marker) == 0);
    AT(_mq_attach(&fx, stock) == 0);
    AT(dvz_marker_set_pick_radius(marker, 60, 1) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    bool opened = false;
    AT(_mq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _mq_close(&fx);
        return 0;
    }
    DvzQueryResult result = {0};
    AT(_mq_query(&fx, 64, 64, &result) == 0);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(dvz_marker_set_pick_radius(stock, 0, 1) == DVZ_OK);
    AT(_mq_query(&fx, 64, 64, &result) == 0);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(_mq_expect(&fx, 100, 64, marker, 0) == 0);
    AT(dvz_visual_set_query_capabilities(stock, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(_mq_expect(&fx, 64, 64, stock, 0) == 0);
    _mq_close(&fx);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Entry-point                                                                                  */
/*************************************************************************************************/

/**
 * Register the circular marker query tests.
 *
 * @param suite suite receiving the cases
 * @param tags case tags
 */

/** Retained scale updates upload bounded control bytes and preserve all item buffers. */
static int test_point_draw_scale_retained(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const uint32_t counts[] = {1000, 1000000};
    for (uint32_t k = 0; k < 2; k++)
    {
        MqFixture fx = {0};
        AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
        DvzVisual* v = dvz_point(fx.scene, 0);
        uint32_t n = counts[k];
        vec3* positions = dvz_calloc(n, sizeof(vec3));
        DvzColor* colors = dvz_calloc(n, sizeof(DvzColor));
        float* sizes = dvz_calloc(n, sizeof(float));
        AT(positions && colors && sizes);
        for (uint32_t i = 0; i < n; i++) { colors[i] = (DvzColor){255,0,0,255}; sizes[i] = 10; }
        AT(dvz_visual_set_data(v, "position", positions, n) == DVZ_OK);
        AT(dvz_visual_set_data(v, "color", colors, n) == DVZ_OK);
        AT(dvz_visual_set_data(v, "size", sizes, n) == DVZ_OK);
        AT(_mq_attach(&fx, v) == 0);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream(fx.figure, &caps, &report);
        AT(stream && dvz_diagnostic_report_count(&report) == 0);
        _test_scene_stream_destroy(stream);
        const void* rows[3] = {v->attrs[0].data,v->attrs[1].data,v->attrs[2].data};
        uint64_t versions[3] = {v->attrs[0].version,v->attrs[1].version,v->attrs[2].version};
        const float scales[] = {2,4,0,1};
        for (uint32_t j = 0; j < 4; j++)
        {
            AT(dvz_point_set_size_scale(v, scales[j]) == DVZ_OK);
            stream = _test_scene_emit_stream(fx.figure, &caps, &report);
            AT(stream && dvz_diagnostic_report_count(&report) == 0);
            uint32_t controls = 0;
            for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
            {
                const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
                AT(cmd->type != DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE);
                AT(cmd->type != DVZ_DRP2_COMMAND_CREATE_BUFFER);
                if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
                    cmd->u.write_buffer.size != sizeof(DvzMVP) &&
                    cmd->u.write_buffer.size != sizeof(DvzSceneViewportUniform))
                {
                    AT(cmd->u.write_buffer.size == sizeof(DvzSceneMaterialParams));
                    controls++;
                }
            }
            AT(controls == 1);
            for (uint32_t i=0;i<3;i++)
            { AT(v->attrs[i].data == rows[i]); AT(v->attrs[i].version == versions[i]); }
            _test_scene_stream_destroy(stream);
        }
        dvz_free(positions); dvz_free(colors); dvz_free(sizes);
        dvz_scene_destroy(fx.scene);
    }
    return 0;
}

/**
 * Keep uniform-only point controls out of static rows while preserving geometry identity.
 *
 * @param suite test context
 * @param item selected test case
 * @return test status
 */
static int test_point_query_geometry_keys(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    MqFixture fx = {0};
    AT(_mq_scene(DVZ_PANEL_PAINT_ORDER_PHASED, &fx) == 0);
    DvzVisual* visual = dvz_point(fx.scene, 0);
    AT(visual != NULL);
    AT(_mq_attach(&fx, visual) == 0);
    AT(dvz_marker_set_pick_radius(visual, 0, 1) == DVZ_OK);
    DvzQueryGeometrySlot entry = {.visual_id = visual->id, .target = DVZ_SCENE_TARGET_ITEM,
        .token_base = 7, .token_count = 11};
    for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
        entry.versions[k] = (k == 3 || k == 7) ? 0 : k + 1;
    DvzPendingQueryRequest pending = {0};
    pending.request.target = DVZ_SCENE_TARGET_ITEM;
    DvzSceneQueryIdentity identity = {.retained_geometry = &entry, .token_base = 7};
    DvzSceneQueryBuildContext ctx = {.figure = fx.figure, .panel = fx.panel, .visual = visual,
        .pending = &pending, .identity = &identity};
    DvzSceneQueryPlan plan = {0};
    for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
        plan.static_cache_keys[k] = entry.versions[k];
    plan.static_cache_keys[3] = 100;
    plan.static_cache_keys[7] = 200;
    AT(_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    AT(identity.token_count == 11);
    for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
    {
        if (k == 3 || k == 7)
            continue;
        plan.static_cache_keys[k]++;
        AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
        plan.static_cache_keys[k]--;
    }
    identity.token_base++;
    AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    identity.token_base--;
    identity.blocker = true;
    AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    identity.blocker = false;
    entry.visual_id++;
    AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    entry.visual_id--;
    entry.target = DVZ_SCENE_TARGET_FACE;
    AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    entry.target = DVZ_SCENE_TARGET_ITEM;
    visual->material.point_style_enabled = true;
    plan.static_cache_keys[3] = 100;
    AT(!_dvz_scene_query_reuse_point_geometry(&ctx, &plan));
    AT(plan.static_cache_keys[3] == 100);
    visual->material.point_style_enabled = false;
    const uint64_t generation = fx.scene->query_content_generation;
    const uint64_t revision = fx.figure->query_input_revision;
    AT(dvz_point_set_size_scale(visual, 2) == DVZ_OK);
    AT(fx.figure->query_input_revision != revision);
    AT(fx.scene->query_content_generation == generation);
    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.has_domain_x = view.has_domain_y = true;
    view.domain_x[0] = view.domain_y[0] = -2;
    view.domain_x[1] = view.domain_y[1] = 2;
    AT(dvz_panel_set_view2d(fx.panel, &view) == DVZ_OK);
    AT(fx.scene->query_content_generation == generation);
    _mq_close(&fx);
    return 0;
}



void _test_marker_query_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc keys = tst_case_desc("point_query_geometry_keys", "test_point_query_geometry_keys", test_point_query_geometry_keys);
    keys.tags = tags;
    tst_suite_add_case(suite, keys);
    TstCaseDesc retained = tst_case_desc("point_draw_scale_retained", "test_point_draw_scale_retained", test_point_draw_scale_retained);
    retained.tags = tags;
    tst_suite_add_case(suite, retained);
    TstCaseDesc desc = tst_case_desc(
        "marker_query_contract", "test_marker_query_contract", test_marker_query_contract);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    desc = tst_case_desc("marker_query_discs", "test_marker_query_discs", test_marker_query_discs);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    desc = tst_case_desc(
        "marker_query_visibility", "test_marker_query_visibility", test_marker_query_visibility);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    desc = tst_case_desc("marker_query_emit", "test_marker_query_emit", test_marker_query_emit);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(suite, "point_query_reuse", test_point_query_reuse, tags);
    _test_scientific_add_gpu_case(suite, "marker_query_regions", test_marker_query_regions, tags);
    _test_scientific_add_gpu_case(
        suite, "marker_query_painter_order", test_marker_query_painter_order, tags);
    _test_scientific_add_gpu_case(suite, "marker_query_guards", test_marker_query_guards, tags);
#endif
}
