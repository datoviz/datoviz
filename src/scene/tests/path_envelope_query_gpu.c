/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope query tests (GPU)                                                              */
/*************************************************************************************************/

/*
 * Public query outcomes of an effective ENVELOPE path through the app frame loop. Geometry is
 * authored in panel-local logical pixels, so query pixels are the authored coordinates: no
 * implementation projection is read to place a probe. Each case skips without a GPU context.
 * Draw order uses z_layer; 2D attachments do not write depth, so a later draw is in front.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/scene.h"
#include "scientific.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Fixture                                                                                      */
/*************************************************************************************************/

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

#define EQG_SIZE 128

typedef struct
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzPanel* panel;
    DvzApp* app;
    DvzView* view;
    uint64_t request_id;
} EqgFixture;



/**
 * Create the scene, figure and full panel.
 *
 * @param fx fixture
 * @param high_ids whether public IDs start above 2^40
 */
static void _eqg_init(EqgFixture* fx, bool high_ids)
{
    *fx = (EqgFixture){0};
    fx->scene = dvz_scene();
    if (high_ids)
        fx->scene->next_id = (UINT64_C(1) << 40) + 11;
    fx->figure = dvz_figure(fx->scene, EQG_SIZE, EQG_SIZE, 0);
    fx->panel = dvz_panel_full(fx->figure);
    fx->request_id = 1;
}



/**
 * Attach a horizontal envelope path in panel pixels: (30, 64) -> (90, 64), width 6.
 *
 * @param fx fixture
 * @param start start cap
 * @param z_layer draw order
 * @return the path, or NULL on failure
 */
static DvzVisual* _eqg_path(
    EqgFixture* fx, DvzSegmentCap start, int32_t z_layer, DvzVisualViewportRect viewport)
{
    DvzVisual* path = dvz_path(fx->scene, 0);
    if (path == NULL)
        return NULL;
    vec3 position[4] = {{30, 64, 0}, {50, 64, 0}, {70, 64, 0}, {90, 64, 0}};
    DvzColor color[4];
    float width[4];
    for (uint32_t i = 0; i < 4; i++)
    {
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 6.0f;
    }
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    attach.z_layer = z_layer;
    attach.viewport_rect = viewport;
    bool ok = dvz_visual_set_data(path, "position", position, 4) == DVZ_OK &&
              dvz_visual_set_data(path, "color", color, 4) == DVZ_OK &&
              dvz_visual_set_data(path, "line_width", width, 4) == DVZ_OK &&
              dvz_path_set_caps(path, start, DVZ_SEGMENT_CAP_ROUND) == DVZ_OK &&
              dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK &&
              dvz_panel_add_visual(fx->panel, path, &attach) == DVZ_OK;
    return ok ? path : NULL;
}



/**
 * Attach an opaque item-capable rectangle in panel pixels.
 *
 * @param fx fixture
 * @param x0 left
 * @param y0 top
 * @param x1 right
 * @param y1 bottom
 * @param z_layer draw order
 * @return the mesh, or NULL on failure
 */
static DvzVisual*
_eqg_rect(EqgFixture* fx, float x0, float y0, float x1, float y1, int32_t z_layer)
{
    DvzVisual* mesh = dvz_mesh(fx->scene, 0);
    if (mesh == NULL)
        return NULL;
    vec3 position[6] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0},
                        {x0, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
    DvzColor color[6];
    for (uint32_t i = 0; i < 6; i++)
        color[i] = dvz_color_rgba(40, 120, 220, 255);
    dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_ITEM);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
    attach.z_layer = z_layer;
    bool ok = dvz_visual_set_data(mesh, "position", position, 6) == DVZ_OK &&
              dvz_visual_set_data(mesh, "color", color, 6) == DVZ_OK &&
              dvz_panel_add_visual(fx->panel, mesh, &attach) == DVZ_OK;
    return ok ? mesh : NULL;
}



/**
 * Open the offscreen view and render one frame.
 *
 * @param suite the test suite
 * @param fx fixture
 * @param out_opened output: false when the GPU fixture skipped
 * @return 0 on success
 */
static int _eqg_open(TstContext* suite, EqgFixture* fx, bool* out_opened)
{
    *out_opened = false;
    fx->app = _test_scientific_app(suite, fx->scene);
    if (fx->app == NULL)
        return 0;
    fx->view = dvz_view_offscreen(fx->app, fx->figure, EQG_SIZE, EQG_SIZE);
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
static void _eqg_close(EqgFixture* fx)
{
    if (fx->app != NULL)
        dvz_app_destroy(fx->app);
    dvz_scene_destroy(fx->scene);
    *fx = (EqgFixture){0};
}



/**
 * Query one panel pixel through the frame loop.
 *
 * @param fx fixture
 * @param x panel x, logical pixels
 * @param y panel y
 * @param target query target
 * @param profile query profile
 * @param out output result
 * @return 0 on success
 */
static int _eqg_query(
    EqgFixture* fx, double x, double y, DvzSceneTargetKind target, DvzQueryProfile profile,
    DvzQueryResult* out)
{
    uint64_t request_id = fx->request_id++;
    AT(dvz_panel_query_px(
           fx->panel, x, y,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
               .target = target, .profile = profile}) == DVZ_OK);
    AT(dvz_view_render_once(fx->view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(fx->scene, &result));
    AT(result.request_id == request_id);
    DvzQueryResult extra = {0};
    AT(!dvz_scene_poll_query(fx->scene, &extra));
    *out = result;
    return 0;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * An envelope alone: blocked on the stroke and its square cap, a miss elsewhere.
 *
 * (27.5, 66) is 3.2 px from the start point, outside a 3 px round cap and inside the square
 * cap. Public IDs start above 2^40 and must come back unchanged, with no item ID.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
static int test_scene_path_envelope_query_gpu_blocker(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    EqgFixture fx = {0};
    _eqg_init(&fx, true);
    DvzVisual* path = _eqg_path(&fx, DVZ_SEGMENT_CAP_SQUARE, 0, DVZ_VISUAL_VIEWPORT_AUTO);
    AT(path != NULL);
    bool opened = false;
    AT(_eqg_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _eqg_close(&fx);
        return 0;
    }
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(fx.panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    const uint64_t id = _scene_visual_public_id(fx.scene, path);
    AT(id > UINT32_MAX);

    const double probes[2][2] = {{60.0, 64.0}, {27.5, 66.0}};
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzQueryResult r = {0};
        AT(_eqg_query(
               &fx, probes[i][0], probes[i][1], DVZ_SCENE_TARGET_ITEM,
               DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
        AT(!r.hit && r.status == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);
        AT(r.visual_id == id && r.item_id == 0);
    }
    DvzQueryResult miss = {0};
    AT(_eqg_query(&fx, 60.0, 110.0, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &miss) == 0);
    AT(!miss.hit && miss.status == DVZ_QUERY_STATUS_MISS);
    _eqg_close(&fx);
    return 0;
}



/**
 * Identity pass: a foreground item wins, a background item is blocked, a miss falls through.
 *
 * A rectangle spans (40, 40) -> (80, 100) under or over the path. At (60, 64) the frontmost of
 * the two answers; at (60, 90) only the rectangle is there, so it is hit in both orders.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
static int test_scene_path_envelope_query_gpu_identity(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t front = 0; front < 2; front++)
    {
        EqgFixture fx = {0};
        _eqg_init(&fx, true);
        DvzVisual* path = _eqg_path(&fx, DVZ_SEGMENT_CAP_ROUND, 1, DVZ_VISUAL_VIEWPORT_AUTO);
        DvzVisual* rect = _eqg_rect(&fx, 40, 40, 80, 100, front ? 2 : 0);
        AT(path != NULL && rect != NULL);
        bool opened = false;
        AT(_eqg_open(suite, &fx, &opened) == 0);
        if (!opened)
        {
            _eqg_close(&fx);
            return 0;
        }
        const uint64_t path_id = _scene_visual_public_id(fx.scene, path);
        const uint64_t rect_id = _scene_visual_public_id(fx.scene, rect);

        DvzQueryResult r = {0};
        AT(_eqg_query(&fx, 60.0, 64.0, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) ==
           0);
        if (front)
        {
            AT(r.hit && r.status == DVZ_QUERY_STATUS_HIT && r.visual_id == rect_id);
        }
        else
        {
            AT(!r.hit && r.status == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);
            AT(r.visual_id == path_id && r.item_id == 0);
        }
        AT(_eqg_query(&fx, 60.0, 90.0, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) ==
           0);
        AT(r.hit && r.visual_id == rect_id);

        // FACE: the path cannot answer it, so it blocks as an occluder; the U64 profile is refused
        // whole while an envelope is present.
        AT(_eqg_query(&fx, 60.0, 64.0, DVZ_SCENE_TARGET_FACE, DVZ_QUERY_PROFILE_U32_R32, &r) ==
           0);
        AT(!r.hit);
        AT(_eqg_query(&fx, 60.0, 64.0, DVZ_SCENE_TARGET_FACE, DVZ_QUERY_PROFILE_U64_RG32, &r) ==
           0);
        AT(!r.hit && r.status == DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE);
        _eqg_close(&fx);
    }
    return 0;
}



/**
 * A pan of the path between frames: the next query sees the current position only.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
static int test_scene_path_envelope_query_gpu_current(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    EqgFixture fx = {0};
    _eqg_init(&fx, false);
    DvzVisual* path = _eqg_path(&fx, DVZ_SEGMENT_CAP_ROUND, 0, DVZ_VISUAL_VIEWPORT_AUTO);
    AT(path != NULL);
    bool opened = false;
    AT(_eqg_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _eqg_close(&fx);
        return 0;
    }
    mat4 shift = GLM_MAT4_IDENTITY_INIT;
    shift[3][1] = 30.0f;
    AT(dvz_visual_set_transform(path, shift) == DVZ_OK);
    DvzQueryResult r = {0};
    AT(_eqg_query(&fx, 60.0, 94.0, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
    AT(r.status == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);
    AT(_eqg_query(&fx, 60.0, 64.0, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
    AT(r.status == DVZ_QUERY_STATUS_MISS);
    _eqg_close(&fx);
    return 0;
}


/**
 * The rendered PLOT stroke blocks its actual panel pixel, while the reserved margin is clear.
 *
 * With `identity`, a selectable rectangle away from the path routes the request through the
 * identity pass, whose envelope slot keeps its query-frame geometry (re-audit R-F).
 *
 * @param suite the suite
 * @param identity whether to add a selectable visual
 * @return zero on success
 */
static int _eqg_plot_case(TstContext* suite, bool identity)
{
    ANN(suite);
    EqgFixture fx = {0};
    _eqg_init(&fx, true);
    AT(dvz_panel_set_reserve(
           fx.panel, &(DvzPanelReserve){32.0f, 32.0f, 0.0f, 0.0f}) == DVZ_OK);
    AT(dvz_panel_set_background_color(fx.panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    DvzVisual* path = _eqg_path(&fx, DVZ_SEGMENT_CAP_BUTT, 0, DVZ_VISUAL_VIEWPORT_PLOT);
    AT(path != NULL);
    DvzVisual* rect = identity ? _eqg_rect(&fx, 70, 80, 100, 110, 1) : NULL;
    AT(!identity || rect != NULL);
    vec3 points[4] = {{10, 64, 0}, {13, 64, 0}, {17, 64, 0}, {20, 64, 0}};
    AT(dvz_visual_set_data(path, "position", points, 4) == DVZ_OK);
    // The selected PLOT maps x=10..20 into the actual panel pixels x=37..42.
    bool opened = false;
    AT(_eqg_open(suite, &fx, &opened) == 0);
    if (!opened)
    {
        _eqg_close(&fx);
        return 0;
    }
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(fx.panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    uint8_t* rgba = NULL;
    uint32_t width = 0, height = 0;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(fx.view), &width, &height, &rgba) == DVZ_OK);
    AT(rgba != NULL && width == EQG_SIZE && height == EQG_SIZE);
    bool drawn = rgba[4 * (64 * width + 40)] > 200;
    bool margin = rgba[4 * (64 * width + 10)] < 10;
    // Locate the rectangle from its drawn blue pixels rather than assuming its viewport.
    double rect_x = 0, rect_y = 0;
    uint32_t rect_px = 0;
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++)
        {
            const uint8_t* c = &rgba[4 * (y * width + x)];
            if (c[2] > 180 && c[0] < 100)
            {
                rect_x += x + 0.5;
                rect_y += y + 0.5;
                rect_px++;
            }
        }
    dvz_free(rgba);
    AT(drawn && margin);
    AT(identity ? rect_px > 50 : rect_px == 0);
    DvzQueryResult r = {0};
    AT(_eqg_query(&fx, 40, 64, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
    AT(r.status == DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION);
    AT(!r.hit && r.item_id == 0);
    AT(r.visual_id == _scene_visual_public_id(fx.scene, path));
    AT(_eqg_query(&fx, 10, 64, DVZ_SCENE_TARGET_ITEM, DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
    AT(r.status == DVZ_QUERY_STATUS_MISS);
    if (identity)
    {
        AT(_eqg_query(
               &fx, rect_x / rect_px, rect_y / rect_px, DVZ_SCENE_TARGET_ITEM,
               DVZ_QUERY_PROFILE_U32_R32, &r) == 0);
        AT(r.hit && r.visual_id == _scene_visual_public_id(fx.scene, rect));
    }
    _eqg_close(&fx);
    return 0;
}



static int test_scene_path_envelope_query_gpu_plot(TstContext* suite, const TstCase* item)
{
    (void)item;
    return _eqg_plot_case(suite, false);
}



static int test_scene_path_envelope_query_gpu_plot_identity(TstContext* suite, const TstCase* item)
{
    (void)item;
    return _eqg_plot_case(suite, true);
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the GPU envelope query cases.
 *
 * @param suite the test suite
 * @param tags case tags
 */
void _test_path_envelope_query_gpu_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "path_envelope_query_gpu_blocker", test_scene_path_envelope_query_gpu_blocker,
        tags);
    _test_scientific_add_gpu_case(
        suite, "path_envelope_query_gpu_identity", test_scene_path_envelope_query_gpu_identity,
        tags);
    _test_scientific_add_gpu_case(
        suite, "path_envelope_query_gpu_current", test_scene_path_envelope_query_gpu_current,
        tags);
    _test_scientific_add_gpu_case(
        suite, "path_envelope_query_gpu_plot", test_scene_path_envelope_query_gpu_plot, tags);
    _test_scientific_add_gpu_case(
        suite, "path_envelope_query_gpu_plot_identity",
        test_scene_path_envelope_query_gpu_plot_identity, tags);
#else
    (void)tags;
#endif
}
