/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "_compat.h"

#include "_scene.h"
#include "datoviz/canvas.h"
#include "datoviz/controller/panzoom.h"
#include "helpers.h"
#include "scientific.h"
#include "visuals/path/internal.h"



/**
 * Validate exact corners and atomic rejection of changes to the immutable paint profile.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_profile(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzColor color = {0, 0, 255, 128};
    const vec2 p[] = {{-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}};
    const vec2 bad[] = {{-.5f, -.5f}, {.5f, -.5f}, {.6f, .5f}, {-.5f, .5f}};
    AT(!dvz_path_rectangle(scene, NULL, color, 3, 4));
    AT(!dvz_path_rectangle(scene, p, color, 3, 3));
    AT(!dvz_path_rectangle(scene, bad, color, 3, 4));
    AT(!dvz_path_rectangle(scene, p, color, NAN, 4));
    AT(!dvz_path_rectangle(scene, p, color, 0, 4));
    AT(!dvz_path_rectangle(scene, p, color, 4097, 4));
    DvzVisual* path = dvz_path_rectangle(scene, p, color, 3, 4);
    AT(path != NULL);
    AT(!_path_rectangle_error(path));
    AT(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 2) != DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 3, 2) != DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) != DVZ_OK);
    AT(dvz_path_set_subpaths(path, 1, (uint32_t[]){5}) != DVZ_OK);
    AT(!_path_rectangle_error(path));
    const DvzColor colors[] = {color, color, color, color, color};
    const DvzVisualDataUpdate update = {"color", colors, 5};
    tst_expect_error_begin(suite);
    AT(dvz_visual_set_data(path, "color", colors, 5) != DVZ_OK);
    AT(dvz_visual_set_data_range(path, "color", 0, colors, 1) != DVZ_OK);
    AT(dvz_visual_set_data_many(path, &update, 1) != DVZ_OK);
    AT(dvz_visual_set_attr_source(path, "color", DVZ_VISUAL_ATTR_SOURCE_CONSTANT) != DVZ_OK);
    (void)tst_expect_error_end(suite);
    AT(!_path_rectangle_error(path));
    DvzVisual* ordinary = dvz_path(scene, 0);
    AT(dvz_visual_set_data(ordinary, "color", colors, 5) == DVZ_OK);
    AT(dvz_visual_set_data_range(ordinary, "color", 0, colors, 1) == DVZ_OK);
    tst_expect_error_begin(suite);
    AT(dvz_visual_set_item_range(path, 1, 2) != DVZ_OK);
    (void)tst_expect_error_end(suite);
    for (uint32_t i = scene->visual_count; i < DVZ_SCENE_MAX_VISUALS; i++)
    {
        AT(dvz_path_rectangle(scene, p, color, 3, 4) != NULL);
    }
    AT(!dvz_path_rectangle(scene, p, color, 3, 4));
    AT(!_path_rectangle_error(path));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Compare every pixel of a collapsed hole with one or two authored paint operations.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_alpha(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
    const vec2 p[][4] = {
        {{-.5f, -.5f}, {-.46875f, -.5f}, {-.46875f, .5f}, {-.5f, .5f}},
        {{.5f, -.5f}, {.5f, .5f}, {.46875f, .5f}, {.46875f, -.5f}},
        {{-2, -.5f}, {-.75f, -.5f}, {-.75f, .5f}, {-2, .5f}},
    };
    for (uint32_t i = 0; i < 4; i++)
    {
        DvzVisual* path =
            dvz_path_rectangle(scene, p[i == 3 ? 1 : i], (DvzColor){0, 0, 255, 128}, 6, 4);
        AT(path != NULL);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    }
    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, 128, 128, 2);
    dvz_scene_destroy(scene);
    if (capture.skipped)
        return 0;
    AT(capture.rgba != NULL);
    for (uint32_t y = 0; y < 128; y++)
    {
        for (uint32_t x = 0; x < 128; x++)
        {
            bool painted = y >= 29 && y < 99;
            bool left = (x < 19 && (x >= 13 || y < 35 || y >= 93)) || (x >= 29 && x < 37);
            bool right = x >= 91 && x < 99;
            int red = painted && left ? 127 : painted && right ? 63 : 255;
            const uint8_t* pixel = _test_scientific_pixel(&capture, x, y);
            AT(abs((int)pixel[0] - red) <= 1 && pixel[1] == pixel[0] && pixel[2] == 255);
        }
    }
    _test_scientific_capture_release(&capture);
    return 0;
}



/**
 * Check that a completed rectangle refuses incompatible state without any notification.
 *
 * @param figure owner of the attached visual
 * @param path retained rectangle
 * @return test status
 */
static int _rectangle_check_style(DvzFigure* figure, DvzVisual* path)
{
    AT(dvz_visual_validate(path, NULL));
    DvzVisual before = {0};
    DvzVisualFamilyState family = {0};
    dvz_memcpy(&before, sizeof(before), path, sizeof(before));
    dvz_memcpy(&family, sizeof(family), _visual_family_state(path), sizeof(family));
    uint64_t frame = figure->frame_revision;
    uint64_t query = figure->query_input_revision;
    mat4 transform = GLM_MAT4_IDENTITY_INIT;
    transform[0][1] = .25f;

    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_OPAQUE) == DVZ_ERROR);
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_MASK) == DVZ_ERROR);
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_WBOIT) == DVZ_ERROR);
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_DEPTH_PEEL) == DVZ_ERROR);
    AT(dvz_visual_set_depth_test(path, true) == DVZ_ERROR);
    AT(dvz_visual_set_blend_mode(path, DVZ_BLEND_ADDITIVE) == DVZ_ERROR);
    AT(dvz_visual_set_scene_occluded(path, true) == DVZ_ERROR);
    AT(dvz_visual_set_scene_occluder(path, true) == DVZ_ERROR);
    AT(dvz_visual_set_volume_occluded(path, true) == DVZ_ERROR);
    AT(dvz_visual_set_transform(path, transform) == DVZ_ERROR);

    // Reapplying compatible values must not invalidate frame or query state either.
    AT(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_depth_test(path, false) == DVZ_OK);
    AT(dvz_visual_set_blend_mode(path, DVZ_BLEND_SOURCE_OVER) == DVZ_OK);
    AT(dvz_visual_set_scene_occluded(path, false) == DVZ_OK);
    AT(dvz_visual_set_scene_occluder(path, false) == DVZ_OK);
    AT(dvz_visual_set_volume_occluded(path, false) == DVZ_OK);
    AT(dvz_visual_clear_transform(path) == DVZ_OK);

    AT(memcmp(&before, path, sizeof(before)) == 0);
    AT(memcmp(&family, _visual_family_state(path), sizeof(family)) == 0);
    AT(figure->frame_revision == frame && figure->query_input_revision == query);
    AT(dvz_visual_alpha_mode(path) == DVZ_ALPHA_BLENDED);
    AT(!dvz_visual_depth_test(path));
    AT(dvz_visual_blend_mode(path) == DVZ_BLEND_SOURCE_OVER);
    AT(!dvz_visual_has_transform(path));
    AT(dvz_visual_validate(path, NULL));
    return 0;
}



/**
 * Compare a sealed rectangle's profile with ordinary mutable path state.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_style(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    const vec2 p[] = {{-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}};
    DvzVisual* path = dvz_path_rectangle(scene, p, (DvzColor){0, 0, 255, 128}, 4, 4);
    AT(path != NULL);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(_rectangle_check_style(figure, path) == 0);
    DvzVisualTransformDesc transform_desc = dvz_visual_transform_desc();
    transform_desc.kind = DVZ_VISUAL_TRANSFORM_LINEAR;
    DvzMaterialDesc material = dvz_material_desc();
    tst_expect_error_begin(suite);
    AT(dvz_visual_set_transform_desc(path, &transform_desc) != DVZ_OK);
    AT(dvz_visual_set_material(path, &material) != DVZ_OK);
    (void)tst_expect_error_end(suite);
    AT(dvz_visual_set_transform_desc(path, NULL) == DVZ_OK);
    AT(dvz_visual_set_paint(path, true) == DVZ_OK);
    AT(dvz_visual_validate(path, NULL));
    AT(dvz_visual_set_paint(path, false) == DVZ_OK);
    AT(_rectangle_check_style(figure, path) == 0);

    DvzVisual* ordinary = dvz_path(scene, 0);
    mat4 transform = GLM_MAT4_IDENTITY_INIT;
    transform[3][0] = .5f;
    AT(dvz_visual_set_alpha_mode(ordinary, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_blend_mode(ordinary, DVZ_BLEND_ADDITIVE) == DVZ_OK);
    AT(dvz_visual_set_depth_test(ordinary, false) == DVZ_OK);
    AT(dvz_visual_set_transform(ordinary, transform) == DVZ_OK);
    AT(dvz_visual_has_transform(ordinary));
    AT(dvz_visual_clear_transform(ordinary) == DVZ_OK);
    AT(dvz_visual_set_volume_occluded(ordinary, true) == DVZ_OK);
    AT(dvz_visual_set_scene_occluded(ordinary, true) == DVZ_OK);
    AT(dvz_visual_set_scene_occluder(ordinary, true) == DVZ_OK);
    AT(dvz_visual_alpha_mode(ordinary) == DVZ_ALPHA_BLENDED);
    AT(dvz_visual_blend_mode(ordinary) == DVZ_BLEND_ADDITIVE);
    AT(!dvz_visual_depth_test(ordinary));
    AT(ordinary->scene_occluded && ordinary->scene_occluder);
    AT(_visual_family_state(ordinary)->volume_occluded);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Exercise all four authored segment IDs and projection changes on a retained offscreen view.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_query(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    DvzController* controller = dvz_panzoom(scene, NULL);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == DVZ_OK);
    dvz_panel_set_background_color(panel, (DvzColor){0, 0, 0, 255});
    const vec2 p[] = {{-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}};
    DvzVisual* path = dvz_path_rectangle(scene, p, (DvzColor){255, 0, 0, 255}, 4, 4);
    AT(path != NULL);
    AT(dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    DvzApp* app = _test_scientific_app(suite, scene);
    if (!app)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 128, 128);
    AT(view != NULL);
    for (uint32_t dpi = 1; dpi <= 2; dpi++)
    {
        if (dpi == 2)
        {
            AT(dvz_view_resize_scaled(view, 128, 128, 2) == DVZ_OK);
            AT(dvz_panzoom_zoom(dvz_controller_panzoom(controller), (vec2){1.5f, 1.5f}) == DVZ_OK);
        }
        AT(dvz_view_request_frame(view) == DVZ_OK);
        dvz_app_run(app, 2);
        TstScientificCapture capture = {0};
        AT(dvz_canvas_capture_rgba(
               dvz_view_canvas(view), &capture.width, &capture.height, &capture.rgba) == DVZ_OK);
        AT(capture.width == 128 * dpi);
        uint32_t lo = dpi == 1 ? 32 : 16, hi = 128 - lo;
        for (uint32_t x = 0; x < capture.width; x++)
        {
            bool painted = (x >= (lo - 2) * dpi && x < (lo + 2) * dpi) ||
                           (x >= (hi - 2) * dpi && x < (hi + 2) * dpi);
            AT(_test_scientific_pixel(&capture, x, 64 * dpi)[0] == (painted ? 255 : 0));
        }
        AT(_rectangle_check_style(figure, path) == 0);
        AT(dvz_view_request_frame(view) == DVZ_OK);
        dvz_app_run(app, 2);
        TstScientificCapture after = {0};
        AT(dvz_canvas_capture_rgba(
               dvz_view_canvas(view), &after.width, &after.height, &after.rgba) == DVZ_OK);
        AT(after.width == capture.width && after.height == capture.height);
        AT(memcmp(after.rgba, capture.rgba, 4 * capture.width * capture.height) == 0);
        _test_scientific_capture_release(&after);
        _test_scientific_capture_release(&capture);
        const uint32_t targets[][2] = {{64, hi}, {hi, 64}, {64, lo}, {lo, 64}, {64, 64}};
        for (uint32_t i = 0; i < 5; i++)
        {
            AT(dvz_panel_query_px(
                   panel, targets[i][0], targets[i][1],
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 10 * dpi + i,
                       .target = DVZ_SCENE_TARGET_SEGMENT,
                       .profile = DVZ_QUERY_PROFILE_U32_R32}) == DVZ_OK);
            AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
            DvzQueryResult result = {0};
            AT(dvz_scene_poll_query(scene, &result));
            AT(result.hit == (i < 4));
            if (i < 4)
            {
                // Paths expose authored segment indices through their ordinary item IDs.
                AT(result.resolved_target == DVZ_SCENE_TARGET_ITEM);
                AT(result.resolved_id == i);
            }
        }
    }
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify independent source-over face and stroke alpha, including fractional edge samples.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_face(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    dvz_panel_set_background_color(panel, (DvzColor){255, 255, 255, 255});
    const vec2 p[] = {{-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}};
    const vec3 pos[] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {.5f, .5f, 0},
                        {-.5f, -.5f, 0}, {.5f, .5f, 0},  {-.5f, .5f, 0}};
    DvzColor red = {255, 0, 0, 128};
    const DvzColor colors[] = {red, red, red, red, red, red};
    DvzVisual* face = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.alpha_mode = DVZ_ALPHA_BLENDED;
    AT(dvz_visual_set_data(face, "position", pos, 6) == DVZ_OK);
    AT(dvz_visual_set_data(face, "color", colors, 6) == DVZ_OK);
    AT(dvz_visual_set_material(face, &material) == DVZ_OK);
    AT(dvz_visual_set_depth_test(face, false) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, face, NULL) == DVZ_OK);
    DvzVisual* edge = dvz_path_rectangle(scene, p, (DvzColor){0, 0, 255, 128}, 3, 4);
    AT(dvz_panel_add_visual(panel, edge, NULL) == DVZ_OK);
    DvzVisual* clear = dvz_path_rectangle(scene, p, (DvzColor){0, 255, 0, 0}, 6, 4);
    AT(dvz_panel_add_visual(panel, clear, NULL) == DVZ_OK);
    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, 128, 128, 2);
    dvz_scene_destroy(scene);
    if (capture.skipped)
        return 0;
    AT(capture.rgba != NULL);
    const int rgb[][3] = {
        {191, 191, 255}, {127, 127, 255}, {127, 63, 191}, {191, 95, 159}, {255, 127, 127}};
    for (uint32_t i = 0; i < 5; i++)
    {
        const uint8_t* pixel = _test_scientific_pixel(&capture, 30 + i, 64);
        for (uint32_t c = 0; c < 3; c++)
        {
            AT(abs((int)pixel[c] - rgb[i][c]) <= 1);
        }
    }
    // A quarter-covered outer corner and a three-quarter-covered inner corner.
    AT(abs((int)_test_scientific_pixel(&capture, 30, 30)[0] - 223) <= 1);
    AT(abs((int)_test_scientific_pixel(&capture, 33, 33)[0] - 159) <= 1);
    _test_scientific_capture_release(&capture);
    return 0;
}



/**
 * Exercise independent scene allocations and panel attachments without publishing a frame.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_path_rectangle_slots(TstContext* suite, const TstCase* item)
{
    (void)item;
    AT(dvz_scene_visual_slots_remaining(NULL) == 0);
    AT(dvz_panel_visual_slots_remaining(NULL) == 0);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(dvz_scene_visual_slots_remaining(scene) == DVZ_SCENE_MAX_VISUALS);
    AT(dvz_panel_visual_slots_remaining(panel) == DVZ_SCENE_MAX_VISUALS);
    const vec2 p[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const DvzColor color = {255, 0, 0, 128};
    DvzVisual* path = dvz_path_rectangle(scene, p, color, 3, 4);
    AT(path != NULL);
    AT(dvz_visual_set_visible(path, false) == DVZ_OK);
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_VISUALS; i++)
    {
        AT(dvz_panel_visual_slots_remaining(panel) == DVZ_SCENE_MAX_VISUALS - i);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    }
    const uint64_t generation = scene->query_content_generation;
    const uint64_t frame = figure->frame_revision;
    for (uint32_t i = 0; i < 2; i++)
    {
        AT(dvz_scene_visual_slots_remaining(scene) == DVZ_SCENE_MAX_VISUALS - 1);
        AT(dvz_panel_visual_slots_remaining(panel) == 0);
    }
    AT(scene->query_content_generation == generation);
    AT(figure->frame_revision == frame);
    _scene_panel_remove_attach(panel, 0);
    AT(dvz_panel_visual_slots_remaining(panel) == 1);
    dvz_visual_destroy(path);
    AT(dvz_scene_visual_slots_remaining(scene) == DVZ_SCENE_MAX_VISUALS - 1);
    for (uint32_t i = 1; i < DVZ_SCENE_MAX_VISUALS; i++)
    {
        AT(dvz_scene_visual_slots_remaining(scene) == DVZ_SCENE_MAX_VISUALS - i);
        AT(dvz_path_rectangle(scene, p, color, 3, 4) != NULL);
    }
    AT(dvz_scene_visual_slots_remaining(scene) == 0);
    dvz_panel_destroy(panel);
    AT(dvz_panel_visual_slots_remaining(panel) == 0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Register rectangle paint controls.
 *
 * @param suite test suite
 * @param tags test tags
 */
void _test_path_rectangle_register(TstSuite* suite, const char* tags)
{
    TstCaseDesc desc = tst_case_desc(
        "path_rectangle_profile", "test_path_rectangle_profile", test_path_rectangle_profile);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    desc = tst_case_desc(
        "path_rectangle_slots", "test_path_rectangle_slots", test_path_rectangle_slots);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    desc = tst_case_desc(
        "path_rectangle_style", "test_path_rectangle_style", test_path_rectangle_style);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    _test_scientific_add_gpu_case(suite, "path_rectangle_alpha", test_path_rectangle_alpha, tags);
    _test_scientific_add_gpu_case(suite, "path_rectangle_face", test_path_rectangle_face, tags);
    _test_scientific_add_gpu_case(suite, "path_rectangle_query", test_path_rectangle_query, tags);
}
