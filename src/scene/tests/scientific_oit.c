/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D tests: WBOIT item-state compatibility (T01)                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "datoviz/app.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define OIT_SIZE    64u
#define OIT_LEFT_X  16u
#define OIT_RIGHT_X 48u
#define OIT_ROW     32u



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Build one public hover/selection query result for an item of a visual.
 *
 * @param scene scene owning the visual
 * @param visual hit visual
 * @param item item index
 * @return query result
 */
static DvzQueryResult _oit_item_query(DvzScene* scene, DvzVisual* visual, uint32_t item)
{
    ANN(scene);
    ANN(visual);
    DvzQueryResult query = {0};
    query.scene_id = dvz_scene_id(scene);
    query.visual_id = dvz_visual_id(visual);
    query.visual_family = DVZ_SCENE_VISUAL_FAMILY_MESH;
    query.status = DVZ_QUERY_STATUS_HIT;
    query.hit = true;
    query.resolved_target = DVZ_SCENE_TARGET_ITEM;
    query.resolved_id = item;
    query.item_id = item;
    return query;
}



/**
 * Return whether a visual currently validates without diagnostics.
 *
 * @param visual visual
 * @return whether validation passes with no diagnostics
 */
static bool _oit_valid(DvzVisual* visual)
{
    ANN(visual);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    bool valid = dvz_visual_validate(visual, &report);
    return valid && dvz_diagnostic_report_count(&report) == 0;
}



/**
 * Create one translucent WBOIT triangle mesh from the audit probe.
 *
 * @param scene scene
 * @return mesh visual
 */
static DvzVisual* _oit_probe_mesh(DvzScene* scene)
{
    ANN(scene);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    vec3 positions[3] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .5f, 0}};
    DvzColor colors[3] = {{255, 0, 0, 128}, {255, 0, 0, 128}, {255, 0, 0, 128}};
    int rc = dvz_visual_set_data(mesh, "position", positions, 3);
    ASSERT(rc == 0);
    rc = dvz_visual_set_data(mesh, "color", colors, 3);
    ASSERT(rc == 0);
    rc = dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_WBOIT);
    ASSERT(rc == 0);
    return mesh;
}



/**
 * Return whether a figure emits a GLSL command stream without diagnostics.
 *
 * @param figure figure to emit
 * @return whether emission succeeded without diagnostics
 */
static bool _oit_emit_ok(DvzFigure* figure)
{
    ANN(figure);
    /* WBOIT needs two blendable float color targets. */
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_color_attachments = 2;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    caps.supports_color_blending = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 64;
    cfg.target_height = 64;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    bool ok = stream != NULL && dvz_diagnostic_report_count(&report) == 0;
    if (stream != NULL)
        _test_scene_stream_destroy(stream);
    return ok;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Hover, selection and their reset keep an ordinary WBOIT mesh valid and emittable.
 *
 * Regression for audit G02 (`sol61/oit_hover_probe.c`): hovering a WBOIT mesh created an
 * `item_state` attribute and made the visual invalid.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_oit_wboit_mesh_item_state_valid(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* mesh = _oit_probe_mesh(scene);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    AT(_oit_valid(mesh));
    AT(_oit_emit_ok(figure));

    /* Hover through the public API (the probe sequence). */
    DvzHover* hover = dvz_hover(scene, NULL);
    ANN(hover);
    DvzQueryResult query = _oit_item_query(scene, mesh, 0);
    AT(dvz_hover_apply_query(hover, &query) == DVZ_OK);
    DvzVisualDataView state_view = {0};
    AT(dvz_visual_data(mesh, "item_state", &state_view) == 0);
    ANN(state_view.data);
    AT(((const uint32_t*)state_view.data)[0] == DVZ_ITEM_STATE_HOVERED);
    AT(_oit_valid(mesh));
    AT(_oit_emit_ok(figure));

    /* Selection on top of hover. */
    DvzSelection* selection = dvz_selection(scene, NULL);
    ANN(selection);
    AT(dvz_selection_apply_query(selection, &query) == DVZ_OK);
    AT(dvz_selection_count(selection) == 1);
    AT(dvz_visual_data(mesh, "item_state", &state_view) == 0);
    AT(((const uint32_t*)state_view.data)[0] ==
       (DVZ_ITEM_STATE_HOVERED | DVZ_ITEM_STATE_SELECTED));
    AT(_oit_valid(mesh));
    AT(_oit_emit_ok(figure));

    /* Clearing both keeps the attribute but resets the state; the visual stays valid. */
    AT(dvz_hover_clear(hover) == DVZ_OK);
    AT(dvz_selection_clear(selection) == DVZ_OK);
    AT(dvz_visual_data(mesh, "item_state", &state_view) == 0);
    AT(((const uint32_t*)state_view.data)[0] == DVZ_ITEM_STATE_NONE);
    AT(_oit_valid(mesh));
    AT(_oit_emit_ok(figure));

    /* Lit WBOIT with item state is also valid. */
    vec3 normals[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    AT(dvz_visual_set_data(mesh, "normal", normals, 3) == 0);
    AT(_oit_valid(mesh));
    AT(_oit_emit_ok(figure));

    /* Depth peeling still rejects item state: no blanket OIT guard removal. */
    AT(dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_DEPTH_PEEL) == DVZ_OK);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    AT(!dvz_visual_validate(mesh, &report));
    AT(dvz_diagnostic_report_count(&report) == 1);
    AT(strstr(dvz_diagnostic_report_get(&report, 0), "item-state") != NULL);
    AT(dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_WBOIT) == DVZ_OK);
    AT(_oit_valid(mesh));

    dvz_scene_destroy(scene);
    return 0;
}



#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  GPU helpers                                                                                  */
/*************************************************************************************************/

typedef struct OitScene OitScene;

/* Two translucent quads (left item 0, right item 1) rendered with WBOIT. */
struct OitScene
{
    DvzScene* scene;
    DvzFigure* figure;
    DvzVisual* left;  /* visual holding the left item */
    DvzVisual* right; /* visual holding the right item (same as `left` when instanced) */
    uint32_t right_item;
};



/**
 * Create one translucent quad mesh, optionally lit and instanced twice.
 *
 * @param scene scene
 * @param lit whether to add normals
 * @param instanced whether to draw two instances at x = -0.5 and x = +0.5
 * @param x quad center when not instanced
 * @return mesh visual
 */
static DvzVisual* _oit_quad(DvzScene* scene, bool lit, bool instanced, float x)
{
    ANN(scene);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    const float h = 0.3f;
    const float cx = instanced ? 0.0f : x;
    vec3 positions[6] = {
        {cx - h, -h, 0}, {cx + h, -h, 0}, {cx + h, +h, 0},
        {cx - h, -h, 0}, {cx + h, +h, 0}, {cx - h, +h, 0},
    };
    DvzColor colors[6] = {0};
    vec3 normals[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        colors[i] = (DvzColor){255, 32, 32, 160};
        normals[i][2] = 1.0f;
    }
    int rc = dvz_visual_set_data(mesh, "position", positions, 6);
    ASSERT(rc == 0);
    rc = dvz_visual_set_data(mesh, "color", colors, 6);
    ASSERT(rc == 0);
    if (lit)
    {
        rc = dvz_visual_set_data(mesh, "normal", normals, 6);
        ASSERT(rc == 0);
    }
    if (instanced)
    {
        float transforms[2][16] = {
            {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0, 1},
            {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, +0.5f, 0, 0, 1},
        };
        rc = dvz_visual_set_data(mesh, "instance_transform", transforms, 2);
        ASSERT(rc == 0);
    }
    dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_ITEM);
    rc = dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_WBOIT);
    ASSERT(rc == 0);
    return mesh;
}



/**
 * Build the two-item WBOIT scene.
 *
 * @param lit whether the quads are lit
 * @param instanced whether both items are instances of one visual
 * @return scene description
 */
static OitScene _oit_scene(bool lit, bool instanced)
{
    OitScene out = {0};
    out.scene = dvz_scene();
    ANN(out.scene);
    out.figure = dvz_figure(out.scene, OIT_SIZE, OIT_SIZE, 0);
    ANN(out.figure);
    DvzPanel* panel = dvz_panel_full(out.figure);
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    if (instanced)
    {
        out.left = _oit_quad(out.scene, lit, true, 0.0f);
        out.right = out.left;
        out.right_item = 1;
        int rc = dvz_panel_add_visual(panel, out.left, NULL);
        ASSERT(rc == 0);
    }
    else
    {
        out.left = _oit_quad(out.scene, lit, false, -0.5f);
        out.right = _oit_quad(out.scene, lit, false, +0.5f);
        out.right_item = 0;
        int rc = dvz_panel_add_visual(panel, out.left, NULL);
        ASSERT(rc == 0);
        rc = dvz_panel_add_visual(panel, out.right, NULL);
        ASSERT(rc == 0);
    }
    return out;
}



/**
 * Run frames on a live app and capture the left and right probe pixels.
 *
 * @param app app
 * @param canvas offscreen canvas
 * @param left output left RGB
 * @param right output right RGB
 * @return whether the capture succeeded
 */
static bool _oit_frame(DvzApp* app, DvzCanvas* canvas, uint8_t left[3], uint8_t right[3])
{
    ANN(app);
    ANN(canvas);
    dvz_app_run(app, 3);
    TstScientificCapture capture = {0};
    if (dvz_canvas_capture_rgba(canvas, &capture.width, &capture.height, &capture.rgba) != 0 ||
        capture.rgba == NULL || capture.width != OIT_SIZE || capture.height != OIT_SIZE)
    {
        _test_scientific_capture_release(&capture);
        return false;
    }
    const uint8_t* l = _test_scientific_pixel(&capture, OIT_LEFT_X, OIT_ROW);
    const uint8_t* r = _test_scientific_pixel(&capture, OIT_RIGHT_X, OIT_ROW);
    for (uint32_t i = 0; i < 3; i++)
    {
        left[i] = l[i];
        right[i] = r[i];
    }
    _test_scientific_capture_release(&capture);
    return true;
}



/**
 * Return the summed absolute RGB difference between two pixels.
 *
 * @param a first pixel
 * @param b second pixel
 * @return summed absolute difference
 */
static uint32_t _oit_diff(const uint8_t a[3], const uint8_t b[3])
{
    uint32_t diff = 0;
    for (uint32_t i = 0; i < 3; i++)
        diff += (uint32_t)abs((int)a[i] - (int)b[i]);
    return diff;
}



/**
 * Render a live WBOIT scene through hover, hidden-by-state, selection and reset.
 *
 * @param suite test context
 * @param lit whether the quads are lit
 * @param instanced whether both items belong to one instanced visual
 * @param skipped set when the GPU fixture is unavailable and the case was skipped
 * @return 0 on success or skip, 1 on failure
 */
static int _oit_hover_pixels(TstContext* suite, bool lit, bool instanced, bool* skipped)
{
    ANN(suite);
    ANN(skipped);
    OitScene s = _oit_scene(lit, instanced);
    DvzApp* app = _test_scientific_app(suite, s.scene);
    if (app == NULL)
    {
        *skipped = true;
        dvz_scene_destroy(s.scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, s.figure, OIT_SIZE, OIT_SIZE);
    AT(view != NULL);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);

    uint8_t base_l[3] = {0}, base_r[3] = {0}, l[3] = {0}, r[3] = {0};
    AT(_oit_frame(app, canvas, base_l, base_r));
    /* Both translucent red items are visible over the black background. */
    AT(base_l[0] > 20 && base_l[0] > base_l[1] + 10);
    AT(base_r[0] > 20 && base_r[0] > base_r[1] + 10);

    /* Hover the right item with a green tint: the left item renders unchanged. */
    DvzHover* hover = dvz_hover(s.scene, NULL);
    ANN(hover);
    DvzItemStateVisualStyle hover_style = dvz_item_state_visual_style();
    hover_style.visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    hover_style.tint = (DvzColor){0, 255, 0, 255};
    hover_style.tint_mix = 1.0f;
    AT(dvz_hover_set_visual_style(hover, &hover_style) == DVZ_OK);
    DvzQueryResult query = _oit_item_query(s.scene, s.right, s.right_item);
    AT(dvz_hover_apply_query(hover, &query) == DVZ_OK);
    AT(_oit_valid(s.right));
    AT(_oit_frame(app, canvas, l, r));
    AT(_oit_diff(l, base_l) <= 6);
    AT(r[1] > base_r[1] + 20);
    AT(r[1] > r[0]);

    /* An item hidden by state (hover alpha 0) contributes no color. */
    hover_style.visual_flags = DVZ_ITEM_STATE_VISUAL_ALPHA;
    hover_style.alpha = 0.0f;
    AT(dvz_hover_set_visual_style(hover, &hover_style) == DVZ_OK);
    AT(_oit_frame(app, canvas, l, r));
    AT(_oit_diff(l, base_l) <= 6);
    AT(r[0] <= 4 && r[1] <= 4 && r[2] <= 4);

    /* Clearing hover restores the baseline. */
    AT(dvz_hover_clear(hover) == DVZ_OK);
    AT(_oit_frame(app, canvas, l, r));
    AT(_oit_diff(l, base_l) <= 6);
    AT(_oit_diff(r, base_r) <= 6);

    /* Select the right item with a blue tint; unselected items keep their style. */
    DvzSelection* selection = dvz_selection(s.scene, NULL);
    ANN(selection);
    DvzSelectionVisualStyle sel_style = dvz_selection_visual_style();
    sel_style.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    sel_style.selected_tint = (DvzColor){0, 0, 255, 255};
    sel_style.selected_tint_mix = 1.0f;
    sel_style.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
    AT(dvz_selection_set_visual_style(selection, &sel_style) == DVZ_OK);
    AT(dvz_selection_apply_query(selection, &query) == DVZ_OK);
    AT(_oit_frame(app, canvas, l, r));
    AT(_oit_diff(l, base_l) <= 6);
    AT(r[2] > base_r[2] + 20);
    AT(r[2] > r[0]);

    /* Clearing the selection restores the baseline. */
    AT(dvz_selection_clear(selection) == DVZ_OK);
    AT(_oit_frame(app, canvas, l, r));
    AT(_oit_diff(l, base_l) <= 6);
    AT(_oit_diff(r, base_r) <= 6);

    dvz_app_destroy(app);
    dvz_scene_destroy(s.scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Unlit WBOIT meshes honor hover tint, hidden state, selection and reset (plain and instanced).
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int
test_scientific_oit_wboit_mesh_item_state_pixels_unlit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    bool skipped = false;
    AT(_oit_hover_pixels(suite, false, false, &skipped) == 0);
    if (skipped)
        return 0;
    AT(_oit_hover_pixels(suite, false, true, &skipped) == 0);
    return 0;
}



/**
 * Lit WBOIT meshes honor hover tint, hidden state, selection and reset (plain and instanced).
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int
test_scientific_oit_wboit_mesh_item_state_pixels_lit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    bool skipped = false;
    AT(_oit_hover_pixels(suite, true, false, &skipped) == 0);
    if (skipped)
        return 0;
    AT(_oit_hover_pixels(suite, true, true, &skipped) == 0);
    return 0;
}

#endif



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/**
 * Register the T01 WBOIT item-state tests.
 *
 * @param suite test suite
 * @param tags case tags
 */
void _test_scientific_oit_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc desc = tst_case_desc(
        "scientific_oit_wboit_mesh_item_state_valid",
        "test_scientific_oit_wboit_mesh_item_state_valid",
        test_scientific_oit_wboit_mesh_item_state_valid);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "scientific_oit_wboit_mesh_item_state_pixels_unlit",
        test_scientific_oit_wboit_mesh_item_state_pixels_unlit, tags);
    _test_scientific_add_gpu_case(
        suite, "scientific_oit_wboit_mesh_item_state_pixels_lit",
        test_scientific_oit_wboit_mesh_item_state_pixels_lit, tags);
#endif
}
