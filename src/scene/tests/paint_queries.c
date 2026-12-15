/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Ordered paint query regressions (native GPU)                                                 */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../query/internal.h"
#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "domain/field_internal.h"
#include "scientific.h"
#include "testing.h"

#define PQ_SIZE 128

/* View a writable ring as the const ring a polygon descriptor borrows. */
#define PQ_RING(r) ((const dvec2*)(r))

/* 64-bit semantic region IDs: both words must survive decode. */
#define PQ_ID_A 0x0000000100000001ull
#define PQ_ID_B 0xFFFFFFFF00000002ull
#define PQ_ID_C 0x8000000000000003ull

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint64_t request_id;
} PqFixture;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static const DvzColor PQ_FILL_A = {230, 40, 40, 255};
static const DvzColor PQ_STROKE_A = {40, 230, 40, 255};
static const DvzColor PQ_FILL_B = {40, 40, 230, 255};
static const DvzColor PQ_STROKE_B = {230, 230, 40, 255};



/**
 * Create a scene with one full panel; paint uses view coordinates.
 *
 * @param fx output fixture
 * @return 0 on success
 */
static int _pq_scene(PqFixture* fx)
{
    *fx = (PqFixture){0};
    fx->scene = dvz_scene();
    ANN(fx->scene);
    fx->figure = dvz_figure(fx->scene, PQ_SIZE, PQ_SIZE, 0);
    ANN(fx->figure);
    fx->panel = dvz_panel_full(fx->figure);
    ANN(fx->panel);
    fx->request_id = 1;
    return 0;
}



/**
 * Open the offscreen app view, or report a skip.
 *
 * @param suite active test context
 * @param fx fixture
 * @param out_opened output: false after a GPU-fixture skip
 * @return 0 on success
 */
static int _pq_open(TstContext* suite, PqFixture* fx, bool* out_opened)
{
    *out_opened = false;
    fx->app = _test_scientific_app(suite, fx->scene);
    if (fx->app == NULL)
        return 0;
    fx->view = dvz_view_offscreen(fx->app, fx->figure, PQ_SIZE, PQ_SIZE);
    AT(fx->view != NULL);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    *out_opened = true;
    return 0;
}



/**
 * Release the app and scene.
 *
 * @param fx fixture
 */
static void _pq_close(PqFixture* fx)
{
    if (fx->app != NULL)
        dvz_app_destroy(fx->app);
    dvz_scene_destroy(fx->scene);
    *fx = (PqFixture){0};
}



/**
 * Return the panel pixel of one view-space position (top-left origin).
 *
 * @param x view x in [-1, 1]
 * @param y view y in [-1, 1], upwards
 * @param out output panel pixel
 */
static void _pq_px(double x, double y, double out[2])
{
    out[0] = (x + 1.0) * 0.5 * PQ_SIZE;
    out[1] = (1.0 - y) * 0.5 * PQ_SIZE;
}



/**
 * Query one panel pixel through the frame loop and return the single, fresh result.
 *
 * @param fx fixture
 * @param px panel pixel
 * @param target query target
 * @param out output result
 * @return 0 on success
 */
static int _pq_query_px(PqFixture* fx, const double px[2], DvzSceneTargetKind target,
                        DvzQueryResult* out)
{
    uint64_t request_id = fx->request_id++;
    AT(dvz_panel_query_px(
           fx->panel, px[0], px[1],
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = target}) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(fx->scene, &result));
    AT(result.request_id == request_id);
    DvzQueryResult extra = {0};
    AT(!dvz_scene_poll_query(fx->scene, &extra));
    *out = result;
    return 0;
}



/**
 * Query one view-space position for its semantic region.
 *
 * @param fx fixture
 * @param x view x
 * @param y view y
 * @param out output result
 * @return 0 on success
 */
static int _pq_query(PqFixture* fx, double x, double y, DvzQueryResult* out)
{
    double px[2] = {0};
    _pq_px(x, y, px);
    return _pq_query_px(fx, px, DVZ_SCENE_TARGET_ITEM, out);
}



/**
 * Build an axis-aligned square ring.
 *
 * @param x0 left
 * @param y0 bottom
 * @param x1 right
 * @param y1 top
 * @param out output four corners
 */
static void _pq_square(double x0, double y0, double x1, double y1, dvec2 out[4])
{
    out[0][0] = x0, out[0][1] = y0;
    out[1][0] = x1, out[1][1] = y0;
    out[2][0] = x1, out[2][1] = y1;
    out[3][0] = x0, out[3][1] = y1;
}



/* Square A covers x in [-0.7, 0.2]; square B covers x in [-0.2, 0.7]; both y in [-0.5, 0.5]. */
static void _pq_ring_a(dvec2 out[4]) { _pq_square(-0.7, -0.5, 0.2, 0.5, out); }
static void _pq_ring_b(dvec2 out[4]) { _pq_square(-0.2, -0.5, 0.7, 0.5, out); }



/**
 * Create one styled single polygon.
 *
 * @param fx fixture
 * @param ring outer ring
 * @param id semantic ID
 * @param fill fill color
 * @param stroke stroke color
 * @return the polygon
 */
static DvzPolygon* _pq_polygon(
    PqFixture* fx, const dvec2* ring, uint64_t id, DvzColor fill, DvzColor stroke)
{
    DvzPolygon* polygon = dvz_polygon(fx->scene, 0);
    if (polygon == NULL ||
        dvz_polygon_set_geometry(
            polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                       .outer = {.xy = ring, .count = 4}}) != DVZ_OK ||
        dvz_polygon_set_id(polygon, id) != DVZ_OK ||
        dvz_polygon_set_fill_color(polygon, fill) != DVZ_OK ||
        dvz_polygon_set_stroke_color(polygon, stroke) != DVZ_OK ||
        dvz_polygon_set_stroke_width_px(polygon, 8.0f) != DVZ_OK)
        return NULL;
    return polygon;
}



/**
 * Attach a composite with item query capability on both roles.
 *
 * @param fx fixture
 * @param composite polygon view
 * @return 0 on success
 */
static int _pq_attach(PqFixture* fx, DvzComposite* composite)
{
    ANN(composite);
    AT(dvz_panel_add_composite(fx->panel, composite, NULL) == DVZ_OK);
    dvz_visual_set_query_capabilities(
        dvz_composite_visual(composite, "fill"), DVZ_QUERY_CAPABILITY_ITEM);
    dvz_visual_set_query_capabilities(
        dvz_composite_visual(composite, "stroke"), DVZ_QUERY_CAPABILITY_ITEM);
    return 0;
}



/**
 * Create a two-region polygon set A then B.
 *
 * @param fx fixture
 * @param order composition order
 * @param out_set output set
 * @return the attached composite
 */
static DvzComposite* _pq_set(PqFixture* fx, DvzPolygonOrder order, DvzPolygons** out_set)
{
    DvzPolygons* set = dvz_polygons(fx->scene, 0);
    if (set == NULL)
        return NULL;
    dvec2 a[4], b[4];
    _pq_ring_a(a);
    _pq_ring_b(b);
    uint32_t ia = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {PQ_RING(a), 4}});
    uint32_t ib = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {PQ_RING(b), 4}});
    const uint64_t ids[2] = {PQ_ID_A, PQ_ID_B};
    const DvzColor fills[2] = {PQ_FILL_A, PQ_FILL_B};
    const DvzColor strokes[2] = {PQ_STROKE_A, PQ_STROKE_B};
    if (ia != 0 || ib != 1 || dvz_polygons_set_region_ids(set, 0, 2, ids) != DVZ_OK ||
        dvz_polygons_set_region_fill_colors(set, 0, 2, fills) != DVZ_OK ||
        dvz_polygons_set_region_stroke_colors(set, 0, 2, strokes) != DVZ_OK ||
        dvz_polygons_set_region_stroke_width_px(set, 0, 8.0f) != DVZ_OK ||
        dvz_polygons_set_region_stroke_width_px(set, 1, 8.0f) != DVZ_OK)
        return NULL;
    DvzComposite* composite = dvz_polygons_composite(set, 0);
    if (composite == NULL || dvz_polygon_composite_set_order(composite, order) != DVZ_OK ||
        _pq_attach(fx, composite) != 0)
        return NULL;
    *out_set = set;
    return composite;
}



/**
 * Check a semantic region hit.
 *
 * @param fx fixture
 * @param result query result
 * @param visual expected role
 * @param region expected region index
 * @param id expected 64-bit semantic ID
 * @return 0 on success
 */
static int _pq_expect_hit(
    const PqFixture* fx, const DvzQueryResult* result, const DvzVisual* visual, uint64_t region,
    uint64_t id)
{
    if (result->status != DVZ_QUERY_STATUS_HIT ||
        result->visual_id != _scene_visual_public_id(fx->scene, visual) ||
        result->item_id != region || result->resolved_id != id)
    {
        log_error(
            "paint hit mismatch: status=%u visual=%" PRIu64 "/%" PRIu64 " item=%" PRIu64
            "/%" PRIu64 " id=%" PRIx64 "/%" PRIx64,
            result->status, result->visual_id, _scene_visual_public_id(fx->scene, visual),
            result->item_id, region, result->resolved_id, id);
    }
    AT(result->hit);
    AT(result->status == DVZ_QUERY_STATUS_HIT);
    AT(result->visual_id == _scene_visual_public_id(fx->scene, visual));
    AT(result->raw_target == DVZ_SCENE_TARGET_ITEM);
    AT(result->item_id == region);
    AT(result->raw_id == region);
    AT(result->resolved_id == id);
    AT(result->face_id == 0);
    return 0;
}



/**
 * Check that nothing at the request answers.
 *
 * @param result query result
 * @return 0 on success
 */
static int _pq_expect_miss(const DvzQueryResult* result)
{
    AT(!result->hit);
    AT(result->status == DVZ_QUERY_STATUS_MISS);
    AT(result->resolved_id == 0 && result->item_id == 0);
    return 0;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * A set in item order answers like the equivalent singles; collection order lifts strokes.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_set_order(TstContext* suite, const TstCase* item)
{
    ANN(item);
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        PqFixture fx = {0};
        AT(_pq_scene(&fx) == 0);
        DvzPolygons* set = NULL;
        DvzComposite* composite = _pq_set(
            &fx, mode == 0 ? DVZ_POLYGON_ORDER_ITEMS : DVZ_POLYGON_ORDER_COLLECTION, &set);
        ANN(composite);
        DvzVisual* fill = dvz_composite_visual(composite, "fill");
        DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
        bool opened = false;
        AT(_pq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _pq_close(&fx);
            return 0;
        }
        DvzQueryResult r = {0};
        /* A only, B only, the overlap (B is later), and outside. */
        AT(_pq_query(&fx, -0.5, 0.0, &r) == 0);
        AT(_pq_expect_hit(&fx, &r, fill, 0, PQ_ID_A) == 0);
        AT(_pq_query(&fx, 0.5, 0.0, &r) == 0);
        AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_B) == 0);
        AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
        AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_B) == 0);
        AT(_pq_query(&fx, 0.9, 0.9, &r) == 0);
        AT(_pq_expect_miss(&r) == 0);
        /* A's right edge lies inside B: B's fill hides it in item order only. */
        AT(_pq_query(&fx, 0.2, 0.0, &r) == 0);
        if (mode == 0)
        {
            AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_B) == 0);
        }
        else
        {
            AT(_pq_expect_hit(&fx, &r, stroke, 0, PQ_ID_A) == 0);
        }
        /* B's left edge is the last role drawn at that pixel in both orders. */
        AT(_pq_query(&fx, -0.2, 0.0, &r) == 0);
        AT(_pq_expect_hit(&fx, &r, stroke, 1, PQ_ID_B) == 0);
        _pq_close(&fx);
    }
    return 0;
}



/**
 * Separate single polygons follow their parent attachment order.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_singles_parent_order(TstContext* suite, const TstCase* item)
{
    ANN(item);
    for (uint32_t reversed = 0; reversed < 2; reversed++)
    {
        PqFixture fx = {0};
        AT(_pq_scene(&fx) == 0);
        dvec2 a[4], b[4];
        _pq_ring_a(a);
        _pq_ring_b(b);
        DvzPolygon* pa = _pq_polygon(&fx, PQ_RING(a), PQ_ID_A, PQ_FILL_A, PQ_STROKE_A);
        DvzPolygon* pb = _pq_polygon(&fx, PQ_RING(b), PQ_ID_B, PQ_FILL_B, PQ_STROKE_B);
        ANN(pa);
        ANN(pb);
        DvzComposite* ca = dvz_polygon_composite(pa, 0);
        DvzComposite* cb = dvz_polygon_composite(pb, 0);
        AT(_pq_attach(&fx, reversed ? cb : ca) == 0);
        AT(_pq_attach(&fx, reversed ? ca : cb) == 0);
        bool opened = false;
        AT(_pq_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _pq_close(&fx);
            return 0;
        }
        DvzComposite* top = reversed ? ca : cb;
        DvzQueryResult r = {0};
        AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
        AT(_pq_expect_hit(
               &fx, &r, dvz_composite_visual(top, "fill"), 0, reversed ? PQ_ID_A : PQ_ID_B) ==
           0);
        /* The lower polygon's edge inside the upper one is hidden by the upper fill. */
        AT(_pq_query(&fx, reversed ? -0.2 : 0.2, 0.0, &r) == 0);
        AT(_pq_expect_hit(
               &fx, &r, dvz_composite_visual(top, "fill"), 0, reversed ? PQ_ID_A : PQ_ID_B) ==
           0);
        _pq_close(&fx);
    }
    return 0;
}



/**
 * Positive effective alpha, visibility, material alpha and capability restrictions.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_alpha_visibility(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqFixture fx = {0};
    AT(_pq_scene(&fx) == 0);
    dvec2 a[4], b[4];
    _pq_ring_a(a);
    _pq_ring_b(b);
    DvzPolygon* pa = _pq_polygon(&fx, PQ_RING(a), PQ_ID_A, PQ_FILL_A, PQ_STROKE_A);
    DvzPolygon* pb = _pq_polygon(&fx, PQ_RING(b), PQ_ID_B, PQ_FILL_B, PQ_STROKE_B);
    ANN(pa);
    ANN(pb);
    DvzComposite* ca = dvz_polygon_composite(pa, 0);
    DvzComposite* cb = dvz_polygon_composite(pb, 0);
    AT(_pq_attach(&fx, ca) == 0);
    AT(_pq_attach(&fx, cb) == 0);
    DvzVisual* fill_a = dvz_composite_visual(ca, "fill");
    DvzVisual* fill_b = dvz_composite_visual(cb, "fill");
    bool opened = false;
    AT(_pq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _pq_close(&fx);
        return 0;
    }
    DvzQueryResult r = {0};

    /* Alpha 0 has no coverage; alpha 1/255 is the topmost covered contribution. */
    DvzColor clear = PQ_FILL_B;
    clear.a = 0;
    AT(dvz_polygon_set_fill_color(pb, clear) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_a, 0, PQ_ID_A) == 0);
    DvzColor faint = PQ_FILL_B;
    faint.a = 1;
    AT(dvz_polygon_set_fill_color(pb, faint) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_b, 0, PQ_ID_B) == 0);
    AT(dvz_polygon_set_fill_color(pb, PQ_FILL_B) == DVZ_OK);

    /* Hidden regions do not cover; showing them again restores the hit. */
    AT(dvz_polygon_set_visible(pb, false) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_a, 0, PQ_ID_A) == 0);
    AT(dvz_polygon_set_visible(pb, true) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_b, 0, PQ_ID_B) == 0);

    /* Zero material opacity excludes the role; full opacity restores it. */
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.alpha_mode = DVZ_ALPHA_BLENDED;
    material.opacity = 0;
    AT(dvz_visual_set_material(fill_b, &material) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_a, 0, PQ_ID_A) == 0);
    material.opacity = 1;
    AT(dvz_visual_set_material(fill_b, &material) == DVZ_OK);

    /* A covering role without item capability blocks explicitly; it never reveals A. */
    dvz_visual_set_query_capabilities(fill_b, 0);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(!r.hit);
    AT(r.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(r.visual_id == _scene_visual_public_id(fx.scene, fill_b));
    AT(r.resolved_id == 0 && r.item_id == 0);
    /* Where the blocker does not cover, A still answers. */
    AT(_pq_query(&fx, -0.5, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill_a, 0, PQ_ID_A) == 0);
    _pq_close(&fx);
    return 0;
}



/**
 * Holes expose world content below; covered paint always wins over world content.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_holes_over_world(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqFixture fx = {0};
    AT(_pq_scene(&fx) == 0);

    /* A world mesh behind everything, attached later with a higher z-layer. */
    DvzVisual* world = dvz_mesh(fx.scene, 0);
    ANN(world);
    vec3 pos[6] = {
        {-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, -1, 0}, {1, 1, 0}, {-1, 1, 0},
    };
    DvzColor color[6];
    for (uint32_t i = 0; i < 6; i++)
        color[i] = (DvzColor){90, 90, 90, 255};
    AT(dvz_visual_set_data(world, "position", pos, 6) == 0);
    AT(dvz_visual_set_data(world, "color", color, 6) == 0);
    dvz_visual_set_query_capabilities(world, DVZ_QUERY_CAPABILITY_ITEM);

    dvec2 outer[4], hole[4];
    _pq_square(-0.8, -0.8, 0.8, 0.8, outer);
    _pq_square(-0.3, -0.3, 0.3, 0.3, hole);
    DvzPolygon* polygon = dvz_polygon(fx.scene, 0);
    ANN(polygon);
    DvzPolygonRing holes[1] = {{.xy = PQ_RING(hole), .count = 4}};
    AT(dvz_polygon_set_geometry(
           polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                      .outer = {PQ_RING(outer), 4}, .holes = holes, .hole_count = 1}) ==
       DVZ_OK);
    AT(dvz_polygon_set_id(polygon, PQ_ID_C) == DVZ_OK);
    AT(dvz_polygon_set_fill_color(polygon, PQ_FILL_A) == DVZ_OK);
    AT(dvz_polygon_set_stroke_color(polygon, PQ_STROKE_A) == DVZ_OK);
    AT(dvz_polygon_set_stroke_width_px(polygon, 8.0f) == DVZ_OK);
    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    AT(_pq_attach(&fx, composite) == 0);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = 100;
    AT(dvz_panel_add_visual(fx.panel, world, &attach) == DVZ_OK);
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
    bool opened = false;
    AT(_pq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _pq_close(&fx);
        return 0;
    }
    DvzQueryResult r = {0};
    /* Filled ring: paint wins over the world mesh despite its z-layer. */
    AT(_pq_query(&fx, 0.55, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 0, PQ_ID_C) == 0);
    /* The hole stroke is paint coverage too. */
    AT(_pq_query(&fx, 0.3, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, stroke, 0, PQ_ID_C) == 0);
    /* Inside the hole the world mesh answers. */
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(r.hit);
    AT(r.status == DVZ_QUERY_STATUS_HIT);
    AT(r.visual_id == _scene_visual_public_id(fx.scene, world));
    /* Outside the polygon the world mesh answers. */
    AT(_pq_query(&fx, 0.95, 0.95, &r) == 0);
    AT(r.hit && r.visual_id == _scene_visual_public_id(fx.scene, world));
    _pq_close(&fx);
    return 0;
}



/**
 * Paint without an ordered query route fails closed for the whole panel.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_unsupported_paint(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqFixture fx = {0};
    AT(_pq_scene(&fx) == 0);
    dvec2 a[4];
    _pq_ring_a(a);
    DvzPolygon* pa = _pq_polygon(&fx, PQ_RING(a), PQ_ID_A, PQ_FILL_A, PQ_STROKE_A);
    ANN(pa);
    DvzComposite* ca = dvz_polygon_composite(pa, 0);
    AT(_pq_attach(&fx, ca) == 0);
    /* An admitted image paint contribution in a corner, far from A. */
    DvzVisual* other = dvz_image(fx.scene, 0);
    ANN(other);
    const vec3 positions[4] = {
        {0.6f, 0.6f, 0}, {0.6f, 0.9f, 0}, {0.9f, 0.6f, 0}, {0.9f, 0.9f, 0}};
    const vec2 texcoords[4] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    const DvzColor texture[4] = {
        {255, 0, 255, 255}, {255, 0, 255, 255}, {255, 0, 255, 255}, {255, 0, 255, 255}};
    AT(dvz_visual_set_data(other, "position", positions, 4) == DVZ_OK);
    AT(dvz_visual_set_data(other, "texcoords", texcoords, 4) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(other, (const uint8_t*)texture, 2, 2, sizeof(texture)) ==
       DVZ_OK);
    AT(dvz_visual_set_paint(other, true) == DVZ_OK);
    dvz_visual_set_query_capabilities(other, DVZ_QUERY_CAPABILITY_ITEM);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    AT(dvz_panel_add_visual(fx.panel, other, &attach) == DVZ_OK);
    bool opened = false;
    AT(_pq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _pq_close(&fx);
        return 0;
    }
    DvzQueryResult r = {0};
    AT(_pq_query(&fx, -0.5, 0.0, &r) == 0);
    AT(!r.hit);
    AT(r.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(r.visual_id == _scene_visual_public_id(fx.scene, other));
    /* Hiding the unsupported contribution re-enables the ordered route. */
    AT(dvz_visual_set_visible(other, false) == 0);
    AT(_pq_query(&fx, -0.5, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, dvz_composite_visual(ca, "fill"), 0, PQ_ID_A) == 0);
    /* Non-item targets over paint keep an explicit diagnostic. */
    double px[2] = {0};
    _pq_px(-0.5, 0.0, px);
    AT(_pq_query_px(&fx, px, DVZ_SCENE_TARGET_FACE, &r) == 0);
    AT(!r.hit && r.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    _pq_close(&fx);
    return 0;
}



/**
 * Incremental edits are answered from the current semantic state, not the previous frame.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_incremental(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqFixture fx = {0};
    AT(_pq_scene(&fx) == 0);
    DvzPolygons* set = NULL;
    DvzComposite* composite = _pq_set(&fx, DVZ_POLYGON_ORDER_ITEMS, &set);
    ANN(composite);
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    bool opened = false;
    AT(_pq_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _pq_close(&fx);
        return 0;
    }
    DvzQueryResult r = {0};
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_B) == 0);

    /* Recoloring keeps identity; a new ID is reported by the next query. */
    AT(dvz_polygons_set_region_fill_color(set, 1, (DvzColor){10, 200, 200, 128}) == DVZ_OK);
    AT(dvz_polygons_set_region_id(set, 1, PQ_ID_C) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_C) == 0);

    /* Move B away: the overlap now belongs to A, and B answers at its new place. */
    dvec2 moved[4], b_ring[4];
    _pq_ring_b(b_ring);
    _pq_square(0.3, -0.9, 0.9, -0.6, moved);
    AT(dvz_polygons_set_region_geometry(
           set, 1, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                     .outer = {PQ_RING(moved), 4}}) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 0, PQ_ID_A) == 0);
    AT(_pq_query(&fx, 0.6, -0.75, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_C) == 0);

    /* Switching to collection order at runtime lifts every stroke over every fill. */
    AT(dvz_polygons_set_region_geometry(
           set, 1, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                     .outer = {PQ_RING(b_ring), 4}}) == DVZ_OK);
    AT(_pq_query(&fx, 0.2, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_C) == 0);
    AT(dvz_polygon_composite_set_order(composite, DVZ_POLYGON_ORDER_COLLECTION) == DVZ_OK);
    AT(_pq_query(&fx, 0.2, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, dvz_composite_visual(composite, "stroke"), 0, PQ_ID_A) == 0);
    AT(dvz_polygon_composite_set_order(composite, DVZ_POLYGON_ORDER_ITEMS) == DVZ_OK);

    /* A hidden set region has no coverage; zero base-color alpha removes the whole role. */
    const bool hidden[1] = {false}, shown[1] = {true};
    AT(dvz_polygons_set_region_visibilities(set, 1, 1, hidden) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 0, PQ_ID_A) == 0);
    AT(dvz_polygons_set_region_visibilities(set, 1, 1, shown) == DVZ_OK);
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.alpha_mode = DVZ_ALPHA_BLENDED;
    material.base_color_factor[3] = 0;
    AT(dvz_visual_set_material(fill, &material) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_miss(&r) == 0);
    material.base_color_factor[3] = 1;
    AT(dvz_visual_set_material(fill, &material) == DVZ_OK);
    AT(_pq_query(&fx, 0.0, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 1, PQ_ID_C) == 0);
    AT(dvz_polygons_set_region_geometry(
           set, 1, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                     .outer = {PQ_RING(moved), 4}}) == DVZ_OK);

    /* A new region appended on top answers with its own ID. */
    dvec2 extra[4];
    _pq_square(-0.6, -0.2, -0.3, 0.2, extra);
    uint32_t ic = dvz_polygons_add_region(
        set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc), .outer = {PQ_RING(extra), 4}});
    AT(ic == 2);
    AT(dvz_polygons_set_region_id(set, 2, PQ_ID_B) == DVZ_OK);
    AT(_pq_query(&fx, -0.45, 0.0, &r) == 0);
    AT(_pq_expect_hit(&fx, &r, fill, 2, PQ_ID_B) == 0);
    _pq_close(&fx);
    return 0;
}



/**
 * Return the role whose exact color one pixel shows, or -1.
 *
 * @param rgba pixel
 * @param background background pixel of the same capture
 * @return 0 fill A, 1 stroke A, 2 fill B, 3 stroke B, 4 background, -1 mixed
 */
static int _pq_pixel_role(const uint8_t* rgba, const uint8_t* background)
{
    const DvzColor colors[4] = {PQ_FILL_A, PQ_STROKE_A, PQ_FILL_B, PQ_STROKE_B};
    for (int k = 0; k < 4; k++)
    {
        if (abs((int)rgba[0] - colors[k].r) <= 2 && abs((int)rgba[1] - colors[k].g) <= 2 &&
            abs((int)rgba[2] - colors[k].b) <= 2)
            return k;
    }
    if (rgba[0] == background[0] && rgba[1] == background[1] && rgba[2] == background[2])
        return 4;
    return -1;
}



/**
 * Query results agree with the visible frame at every exactly colored sampled pixel.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_match_pixels(TstContext* suite, const TstCase* item)
{
    ANN(item);
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        const DvzPolygonOrder order =
            mode == 0 ? DVZ_POLYGON_ORDER_ITEMS : DVZ_POLYGON_ORDER_COLLECTION;
        /* Capture the visible frame of an identical scene, then query the same pixels. */
        PqFixture shown = {0};
        AT(_pq_scene(&shown) == 0);
        DvzPolygons* shown_set = NULL;
        ANN(_pq_set(&shown, order, &shown_set));
        TstScientificCapture capture =
            _test_scientific_capture(suite, shown.scene, shown.figure, PQ_SIZE, PQ_SIZE, 1);
        _pq_close(&shown);
        if (capture.skipped)
            return 0;
        ANN(capture.rgba);
        PqFixture fx = {0};
        AT(_pq_scene(&fx) == 0);
        DvzPolygons* set = NULL;
        DvzComposite* composite = _pq_set(&fx, order, &set);
        ANN(composite);
        DvzVisual* fill = dvz_composite_visual(composite, "fill");
        DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
        bool opened = false;
        AT(_pq_open(suite, &fx, &opened) == 0);
        AT(opened);
        uint32_t checked[5] = {0};
        for (uint32_t y = 2; y < PQ_SIZE; y += 5)
        {
            for (uint32_t x = 2; x < PQ_SIZE; x += 3)
            {
                int role = _pq_pixel_role(
                    _test_scientific_pixel(&capture, x, y), _test_scientific_pixel(&capture, 0, 0));
                if (role < 0)
                    continue;
                const double px[2] = {x + 0.5, y + 0.5};
                DvzQueryResult r = {0};
                AT(_pq_query_px(&fx, px, DVZ_SCENE_TARGET_ITEM, &r) == 0);
                if (role == 4)
                {
                    AT(_pq_expect_miss(&r) == 0);
                }
                else
                {
                    AT(_pq_expect_hit(
                           &fx, &r, (role % 2) == 0 ? fill : stroke, (uint64_t)(role / 2),
                           role < 2 ? PQ_ID_A : PQ_ID_B) == 0);
                }
                checked[role]++;
            }
        }
        log_info(
            "paint pixel agreement (%s): fillA=%u strokeA=%u fillB=%u strokeB=%u bg=%u",
            mode == 0 ? "items" : "collection", checked[0], checked[1], checked[2], checked[3],
            checked[4]);
        for (uint32_t k = 0; k < 5; k++)
            AT(checked[k] > 0);
        _test_scientific_capture_release(&capture);
        _pq_close(&fx);
    }
    return 0;
}

/*************************************************************************************************/
/*  Visible-frame agreement on transformed, clipped and anti-aliased paint                      */
/*************************************************************************************************/

#define PQ_MAX_ROLES 6

/* The panel rectangle of agreement scenes, in figure fractions. */
static const DvzPanelDesc PQ_SUBPANEL = {0.12f, 0.08f, 0.76f, 0.80f};

typedef struct
{
    uint32_t count;
    DvzColor color[PQ_MAX_ROLES];
    DvzVisual* visual[PQ_MAX_ROLES];
    uint64_t region[PQ_MAX_ROLES];
    uint64_t id[PQ_MAX_ROLES];
    /* Anti-aliased roles: their sub-quantum coverage may hit on a background-colored pixel. */
    bool aa[PQ_MAX_ROLES];
    /* Role expected at non-background pixels whose color matches no role (AA blends), or -1. */
    int blend_role;
} PqRoles;

typedef int (*PqBuild)(PqFixture* fx, PqRoles* roles);
typedef int (*PqView)(PqFixture* fx, uint32_t variant);

typedef struct
{
    uint32_t role[PQ_MAX_ROLES];
    uint32_t blend;
    uint32_t background;
    uint32_t background_hit;
    uint32_t clipped;
} PqStats;



/**
 * Create a sub-panel fixture with optional padding around its plot rectangle.
 *
 * @param fx output fixture
 * @param reserve padding in pixels, or NULL for none
 * @return 0 on success
 */
static int _pq_scene_sub_reserve(PqFixture* fx, const DvzPanelReserve* reserve)
{
    *fx = (PqFixture){0};
    fx->scene = dvz_scene();
    ANN(fx->scene);
    fx->figure = dvz_figure(fx->scene, PQ_SIZE, PQ_SIZE, 0);
    ANN(fx->figure);
    fx->panel = dvz_panel(fx->figure, &PQ_SUBPANEL);
    ANN(fx->panel);
    if (reserve != NULL)
        AT(dvz_panel_set_padding(fx->panel, reserve) == DVZ_OK);
    AT(dvz_panel_set_background_color(fx->panel, (DvzColor){12, 14, 16, 255}) == DVZ_OK);
    fx->request_id = 1;
    return 0;
}



/**
 * Create a scene with one padded sub-panel; paint uses data coordinates.
 *
 * @param fx output fixture
 * @return 0 on success
 */
static int _pq_scene_sub(PqFixture* fx)
{
    const DvzPanelReserve reserve = {
        .left_px = 6.0f, .right_px = 9.0f, .bottom_px = 5.0f, .top_px = 7.0f};
    return _pq_scene_sub_reserve(fx, &reserve);
}



/**
 * Apply one data domain: variant 0 shows [0, 10]^2, variant 1 pans and zooms to an anisotropic
 * window that clips both regions at the plot boundary.
 *
 * @param fx fixture
 * @param variant view variant
 * @return 0 on success
 */
static int _pq_view_domain(PqFixture* fx, uint32_t variant)
{
    const double x0 = variant == 0 ? 0.0 : 2.5, x1 = variant == 0 ? 10.0 : 7.5;
    const double y0 = variant == 0 ? 0.0 : 3.0, y1 = variant == 0 ? 10.0 : 9.0;
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_X, x0, x1) == DVZ_OK);
    AT(dvz_panel_set_domain(fx->panel, DVZ_DIM_Y, y0, y1) == DVZ_OK);
    return 0;
}



/**
 * Two overlapping data-space regions with 64-bit IDs; B extends beyond the data domain.
 *
 * @param fx fixture
 * @param roles output roles
 * @return 0 on success
 */
static int _pq_build_data(PqFixture* fx, PqRoles* roles)
{
    AT(_pq_scene_sub(fx) == 0);
    DvzPolygons* set = dvz_polygons(fx->scene, 0);
    ANN(set);
    dvec2 a[4], b[4];
    _pq_square(1.0, 1.5, 6.0, 7.0, a);
    _pq_square(4.0, 3.0, 12.0, 11.5, b);
    AT(dvz_polygons_add_region(
           set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                  .outer = {PQ_RING(a), 4}}) == 0);
    AT(dvz_polygons_add_region(
           set, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                  .outer = {PQ_RING(b), 4}}) == 1);
    const uint64_t ids[2] = {PQ_ID_A, PQ_ID_B};
    const DvzColor fills[2] = {PQ_FILL_A, PQ_FILL_B};
    const DvzColor strokes[2] = {PQ_STROKE_A, PQ_STROKE_B};
    AT(dvz_polygons_set_region_ids(set, 0, 2, ids) == DVZ_OK);
    AT(dvz_polygons_set_region_fill_colors(set, 0, 2, fills) == DVZ_OK);
    AT(dvz_polygons_set_region_stroke_colors(set, 0, 2, strokes) == DVZ_OK);
    AT(dvz_polygons_set_region_stroke_width_px(set, 0, 6.0f) == DVZ_OK);
    AT(dvz_polygons_set_region_stroke_width_px(set, 1, 6.0f) == DVZ_OK);
    DvzComposite* composite = dvz_polygons_composite(set, 0);
    ANN(composite);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(dvz_panel_add_composite(fx->panel, composite, &attach) == DVZ_OK);
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
    dvz_visual_set_query_capabilities(fill, DVZ_QUERY_CAPABILITY_ITEM);
    dvz_visual_set_query_capabilities(stroke, DVZ_QUERY_CAPABILITY_ITEM);
    *roles = (PqRoles){
        .count = 4,
        .color = {PQ_FILL_A, PQ_STROKE_A, PQ_FILL_B, PQ_STROKE_B},
        .visual = {fill, stroke, fill, stroke},
        .region = {0, 0, 1, 1},
        .id = {PQ_ID_A, PQ_ID_A, PQ_ID_B, PQ_ID_B},
        .aa = {false, true, false, true},
        .blend_role = -1,
    };
    return 0;
}



/* World (non-paint) points in data coordinates; colors are distinct from the background. */
static const DvzColor PQ_POINT_COLORS[4] = {
    {230, 40, 40, 255}, {40, 230, 40, 255}, {40, 40, 230, 255}, {230, 230, 40, 255}};



/**
 * Four data-space points with item queries, in a sub-panel with or without padding.
 *
 * In the zoomed view, points 0 and 2 straddle the plot boundary: their visible part is clipped
 * at the plot rectangle, so requests in the padding beside them must miss.
 *
 * @param fx fixture
 * @param roles output roles
 * @param padded whether the panel reserves a large asymmetric padding
 * @return 0 on success
 */
static int _pq_build_points(PqFixture* fx, PqRoles* roles, bool padded)
{
    const DvzPanelReserve reserve = {
        .left_px = 22.0f, .right_px = 7.0f, .bottom_px = 17.0f, .top_px = 5.0f};
    AT(_pq_scene_sub_reserve(fx, padded ? &reserve : NULL) == 0);
    DvzVisual* point = dvz_point(fx->scene, 0);
    ANN(point);
    const vec3 positions[4] = {
        {2.55f, 3.6f, 0.0f}, {5.0f, 5.5f, 0.0f}, {7.45f, 8.4f, 0.0f}, {3.5f, 7.0f, 0.0f}};
    const float sizes[4] = {16.0f, 14.0f, 16.0f, 12.0f};
    AT(dvz_visual_set_data(point, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(point, "color", PQ_POINT_COLORS, 4) == 0);
    AT(dvz_visual_set_data(point, "diameter_px", sizes, 4) == 0);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(dvz_panel_add_visual(fx->panel, point, &attach) == DVZ_OK);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    *roles = (PqRoles){.count = 4, .blend_role = -1};
    for (uint32_t k = 0; k < 4; k++)
    {
        roles->color[k] = PQ_POINT_COLORS[k];
        roles->visual[k] = point;
        roles->region[k] = k;
        roles->id[k] = k;
        roles->aa[k] = true;
    }
    return 0;
}

/** Padded points scene (see `_pq_build_points`). */
static int _pq_build_points_padded(PqFixture* fx, PqRoles* roles)
{
    return _pq_build_points(fx, roles, true);
}

/** Unpadded points scene (see `_pq_build_points`). */
static int _pq_build_points_unpadded(PqFixture* fx, PqRoles* roles)
{
    return _pq_build_points(fx, roles, false);
}



/**
 * A stroke-only region (alpha-0 fill) whose anti-aliased boundary blends with the background.
 *
 * @param fx fixture
 * @param roles output roles
 * @return 0 on success
 */
static int _pq_build_aa(PqFixture* fx, PqRoles* roles)
{
    AT(_pq_scene_sub(fx) == 0);
    /* A rotated, non-axis-aligned ring maximises partially covered boundary pixels. */
    const dvec2 ring[5] = {{1.3, 2.1}, {8.7, 1.2}, {7.9, 8.4}, {4.6, 9.1}, {1.9, 6.2}};
    DvzPolygon* polygon = dvz_polygon(fx->scene, 0);
    ANN(polygon);
    AT(dvz_polygon_set_geometry(
           polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                      .outer = {ring, 5}}) == DVZ_OK);
    AT(dvz_polygon_set_id(polygon, PQ_ID_C) == DVZ_OK);
    AT(dvz_polygon_set_fill_color(polygon, (DvzColor){255, 255, 255, 0}) == DVZ_OK);
    AT(dvz_polygon_set_stroke_color(polygon, PQ_STROKE_B) == DVZ_OK);
    AT(dvz_polygon_set_stroke_width_px(polygon, 3.0f) == DVZ_OK);
    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    ANN(composite);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_DATA;
    AT(dvz_panel_add_composite(fx->panel, composite, &attach) == DVZ_OK);
    DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
    dvz_visual_set_query_capabilities(stroke, DVZ_QUERY_CAPABILITY_ITEM);
    dvz_visual_set_query_capabilities(
        dvz_composite_visual(composite, "fill"), DVZ_QUERY_CAPABILITY_ITEM);
    *roles = (PqRoles){
        .count = 1,
        .color = {PQ_STROKE_B},
        .visual = {stroke},
        .region = {0},
        .id = {PQ_ID_C},
        .aa = {true},
        .blend_role = 0,
    };
    return 0;
}



/**
 * Compare queries with the visible frame of an identical scene at every sampled plot pixel.
 *
 * The query scene opens with `initial` and switches to `shown` right before querying, so every
 * answer must describe the current view rather than the previously rendered one.
 *
 * @param suite test context
 * @param build scene builder
 * @param view view setter
 * @param shown view variant of the captured frame
 * @param initial view variant rendered before switching, or `shown`
 * @param stride sampling stride in pixels
 * @param stats output counts
 * @param out_skipped output: GPU fixture unavailable
 * @return 0 on success
 */
static int _pq_agree(
    TstContext* suite, PqBuild build, PqView view, uint32_t shown, uint32_t initial,
    uint32_t stride, PqStats* stats, bool* out_skipped)
{
    *stats = (PqStats){0};
    *out_skipped = false;
    PqFixture cap = {0};
    PqRoles cap_roles = {0};
    AT(build(&cap, &cap_roles) == 0);
    AT(view(&cap, shown) == 0);
    TstScientificCapture capture =
        _test_scientific_capture(suite, cap.scene, cap.figure, PQ_SIZE, PQ_SIZE, 1);
    _pq_close(&cap);
    if (capture.skipped)
    {
        *out_skipped = true;
        return 0;
    }
    ANN(capture.rgba);

    PqFixture fx = {0};
    PqRoles roles = {0};
    AT(build(&fx, &roles) == 0);
    AT(view(&fx, initial) == 0);
    bool opened = false;
    AT(_pq_open(suite, &fx, &opened) == 0);
    AT(opened);
    if (initial != shown)
        AT(view(&fx, shown) == 0);

    const uint32_t px0 = (uint32_t)(PQ_SUBPANEL.x * PQ_SIZE + 0.5f);
    const uint32_t py0 = (uint32_t)(PQ_SUBPANEL.y * PQ_SIZE + 0.5f);
    const uint32_t pw = (uint32_t)(PQ_SUBPANEL.width * PQ_SIZE + 0.5f);
    const uint32_t ph = (uint32_t)(PQ_SUBPANEL.height * PQ_SIZE + 0.5f);
    /* The plot background: a padded panel pixel close to the top-left corner of the plot. */
    const uint8_t* bg = _test_scientific_pixel(&capture, px0 + 1, py0 + 1);
    for (uint32_t y = py0 + 1; y + 1 < py0 + ph; y += stride)
    {
        for (uint32_t x = px0 + 1; x + 1 < px0 + pw; x += stride)
        {
            const uint8_t* rgba = _test_scientific_pixel(&capture, x, y);
            int role = -2;
            for (uint32_t k = 0; k < roles.count; k++)
            {
                if (abs((int)rgba[0] - roles.color[k].r) <= 2 &&
                    abs((int)rgba[1] - roles.color[k].g) <= 2 &&
                    abs((int)rgba[2] - roles.color[k].b) <= 2)
                    role = (int)k;
            }
            const bool is_bg = rgba[0] == bg[0] && rgba[1] == bg[1] && rgba[2] == bg[2];
            if (role == -2 && !is_bg)
            {
                if (roles.blend_role < 0)
                    continue;
                role = roles.blend_role;
                stats->blend++;
            }
            // Panel-local coordinates start at the exact (fractional) panel origin.
            const double px[2] = {
                (double)x + 0.5 - (double)PQ_SUBPANEL.x * PQ_SIZE,
                (double)y + 0.5 - (double)PQ_SUBPANEL.y * PQ_SIZE};
            DvzQueryResult r = {0};
            AT(_pq_query_px(&fx, px, DVZ_SCENE_TARGET_ITEM, &r) == 0);
            if (role != -2 && !r.hit && getenv("DVZ_PAINT_QUERY_DEBUG") != NULL)
            {
                log_warn(
                    "paint agreement pixel (%u,%u) rgba=%u,%u,%u role=%d status=%u visual=%" PRIu64
                    " item=%" PRIu64,
                    x, y, rgba[0], rgba[1], rgba[2], role, r.status, r.visual_id, r.item_id);
                continue;
            }
            if (role != -2 && !r.hit)
            {
                log_warn(
                    "paint agreement pixel (%u,%u) rgba=%u,%u,%u role=%d status=%u visual=%" PRIu64
                    " item=%" PRIu64,
                    x, y, rgba[0], rgba[1], rgba[2], role, r.status, r.visual_id, r.item_id);
            }
            if (role == -2)
            {
                // Background pixels: no paint answers. A sub-8-bit anti-aliased coverage may
                // round to the background color while still covering, so count those apart.
                if (r.hit)
                {
                    bool edge = false;
                    for (uint32_t k = 0; k < roles.count; k++)
                    {
                        edge = edge ||
                               (roles.aa[k] &&
                                r.visual_id == _scene_visual_public_id(fx.scene, roles.visual[k]) &&
                                r.item_id == roles.region[k] && r.resolved_id == roles.id[k]);
                    }
                    AT(edge);
                    stats->background_hit++;
                }
                else
                {
                    AT(_pq_expect_miss(&r) == 0);
                }
                stats->background++;
                continue;
            }
            if (r.visual_id != _scene_visual_public_id(fx.scene, roles.visual[role]))
                log_warn(
                    "paint agreement pixel (%u,%u) rgba=%u,%u,%u expected role=%d",
                    x, y, rgba[0], rgba[1], rgba[2], role);
            AT(_pq_expect_hit(&fx, &r, roles.visual[role], roles.region[role], roles.id[role]) ==
               0);
            if (role < (int)roles.count)
                stats->role[role]++;
        }
    }
    _test_scientific_capture_release(&capture);
    _pq_close(&fx);
    return 0;
}



/**
 * Data-space paint in a padded sub-panel matches the visible frame, including clipped edges.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_data_space_clipped(TstContext* suite, const TstCase* item)
{
    ANN(item);
    for (uint32_t variant = 0; variant < 2; variant++)
    {
        PqStats s = {0};
        bool skipped = false;
        AT(_pq_agree(suite, _pq_build_data, _pq_view_domain, variant, variant, 3, &s, &skipped) ==
           0);
        if (skipped)
            return 0;
        log_info(
            "paint data-space agreement (view %u): fillA=%u strokeA=%u fillB=%u strokeB=%u "
            "bg=%u",
            variant, s.role[0], s.role[1], s.role[2], s.role[3], s.background);
        for (uint32_t k = 0; k < 4; k++)
            AT(s.role[k] > 0);
        AT(s.background > 0);
        AT(s.background_hit * 20 < s.role[1] + s.role[3]);
    }
    return 0;
}



/**
 * World item queries agree with the visible frame in padded and unpadded panels.
 *
 * Data-space points render in the plot rectangle inside the padding. Each view (full domain,
 * then a pan and zoom clipping two points at the plot edge) must answer the visible point at
 * every sampled pixel, and miss on the background, the padding and clipped parts.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_world_queries_padded_viewport(TstContext* suite, const TstCase* item)
{
    ANN(item);
    const PqBuild builds[2] = {_pq_build_points_unpadded, _pq_build_points_padded};
    for (uint32_t b = 0; b < 2; b++)
    {
        for (uint32_t variant = 0; variant < 2; variant++)
        {
            PqStats s = {0};
            bool skipped = false;
            AT(_pq_agree(suite, builds[b], _pq_view_domain, variant, variant, 2, &s, &skipped) ==
               0);
            if (skipped)
                return 0;
            log_info(
                "world padded-viewport agreement (padded %u, view %u): points=%u/%u/%u/%u "
                "bg=%u bg_hits=%u",
                b, variant, s.role[0], s.role[1], s.role[2], s.role[3], s.background,
                s.background_hit);
            for (uint32_t k = 0; k < 4; k++)
                AT(s.role[k] > 0);
            AT(s.background > 0);
            AT(s.background_hit * 10 < s.role[0] + s.role[1] + s.role[2] + s.role[3]);
        }
    }
    return 0;
}



/**
 * A view change right before the query is answered from the new view.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_view_freshness(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqStats s = {0};
    bool skipped = false;
    AT(_pq_agree(suite, _pq_build_data, _pq_view_domain, 1, 0, 4, &s, &skipped) == 0);
    if (skipped)
        return 0;
    log_info(
        "paint freshness agreement: fillA=%u strokeA=%u fillB=%u strokeB=%u bg=%u", s.role[0],
        s.role[1], s.role[2], s.role[3], s.background);
    for (uint32_t k = 0; k < 4; k++)
        AT(s.role[k] > 0);
    return 0;
}



/**
 * Every visibly covered anti-aliased stroke pixel answers the stroke region.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_paint_queries_aa_boundary(TstContext* suite, const TstCase* item)
{
    ANN(item);
    PqStats s = {0};
    bool skipped = false;
    AT(_pq_agree(suite, _pq_build_aa, _pq_view_domain, 0, 0, 1, &s, &skipped) == 0);
    if (skipped)
        return 0;
    log_info(
        "paint AA agreement: exact=%u blended=%u background=%u background_hits=%u", s.role[0],
        s.blend, s.background, s.background_hit);
    AT(s.blend > 50);
    AT(s.role[0] > 0);
    /* Sub-quantum coverage may hit on a background-colored pixel, but only along the edge. */
    AT(s.background_hit * 10 < s.blend);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the native GPU paint query regressions.
 *
 * @param suite suite receiving the cases
 * @param tags case tags
 */
void _test_paint_queries_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "paint_queries_set_order", test_paint_queries_set_order, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_singles_parent_order", test_paint_queries_singles_parent_order,
        tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_alpha_visibility", test_paint_queries_alpha_visibility, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_holes_over_world", test_paint_queries_holes_over_world, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_unsupported_paint", test_paint_queries_unsupported_paint, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_incremental", test_paint_queries_incremental, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_match_pixels", test_paint_queries_match_pixels, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_data_space_clipped", test_paint_queries_data_space_clipped, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_view_freshness", test_paint_queries_view_freshness, tags);
    _test_scientific_add_gpu_case(
        suite, "paint_queries_aa_boundary", test_paint_queries_aa_boundary, tags);
    _test_scientific_add_gpu_case(
        suite, "world_queries_padded_viewport", test_world_queries_padded_viewport, tags);
#else
    (void)tags;
#endif
}
