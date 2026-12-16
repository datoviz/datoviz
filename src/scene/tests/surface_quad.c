/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

#include <string.h>

#include "../../drp2/_stream.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "scientific.h"
#include "visuals/mesh/internal.h"



/**
 * Check two-sided quad coverage and a closer conventional mesh across the entire stroke.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_surface_quads_depth(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t dpi = 1; dpi <= 2; dpi++)
    {
        uint32_t size = 128 * dpi;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, size, size, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
        dvz_panel_set_background_color(panel, (DvzColor){0, 0, 0, 255});
        const vec3 p[] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {.5f, .5f, 0}, {-.5f, .5f, 0}};
        DvzColor red = {255, 0, 0, 255}, green = {0, 255, 0, 255}, blue = {0, 0, 255, 255};
        float width = 4.0f * dpi;
        DvzVisual* quad =
            dvz_surface_quads(scene, p, &red, &green, &width, DVZ_PATH_JOIN_MITER, 4, 1);
        AT(quad != NULL);
        vec3 cover[] = {{-.8f, -.2f, -1e-6f}, {0, -.2f, -1e-6f}, {0, .2f, -1e-6f},
                        {-.8f, -.2f, -1e-6f}, {0, .2f, -1e-6f},  {-.8f, .2f, -1e-6f}};
        DvzColor colors[] = {blue, blue, blue, blue, blue, blue};
        DvzVisual* mesh = dvz_mesh(scene, 0);
        AT(dvz_visual_set_data(mesh, "position", cover, 6) == DVZ_OK);
        AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
        AT(dvz_visual_set_depth_test(mesh, true) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, dpi == 1 ? mesh : quad, NULL) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, dpi == 1 ? quad : mesh, NULL) == DVZ_OK);
        TstScientificCapture capture =
            _test_scientific_capture(suite, scene, figure, size, size, 2);
        dvz_scene_destroy(scene);
        if (capture.skipped)
            return 0;
        AT(capture.rgba != NULL);
        for (uint32_t x = 28 * dpi; x < 36 * dpi; x++)
        {
            AT(_test_scientific_pixel(&capture, x, 64 * dpi)[2] == 255);
        }
        for (uint32_t x = 65 * dpi; x < 99 * dpi; x++)
        {
            const uint8_t* pixel = _test_scientific_pixel(&capture, x, 64 * dpi);
            AT(pixel[0] == (x < 94 * dpi ? 255 : 0));
            AT(pixel[1] == (x >= 94 * dpi && x < 98 * dpi ? 255 : 0));
        }
        // Only the closer mesh interrupts the fill along the raster proxy diagonal.
        for (uint32_t x = 36 * dpi; x < 92 * dpi; x++)
        {
            bool covered = (float)x + .5f >= .4f * size && x < 64 * dpi;
            AT(_test_scientific_pixel(&capture, x, x)[covered ? 2 : 0] == 255);
        }
        AT(_test_scientific_pixel(&capture, 30 * dpi, 30 * dpi)[1] == 255);
        _test_scientific_capture_release(&capture);
    }
    return 0;
}



/**
 * Rotate and zoom a cube around a fully enclosed contrasting ring on one retained view.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_surface_quads_cube(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 160, 160, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    dvz_panel_set_background_color(panel, (DvzColor){0, 0, 0, 255});
    DvzCameraDesc desc = dvz_camera_desc();
    AT(dvz_panel_set_camera_desc(panel, &desc) == DVZ_OK);
    DvzCamera* camera = dvz_panel_camera(panel);
    vec3 points[28] = {0};
    DvzColor fills[7] = {0}, edges[7] = {0};
    float widths[7] = {0};
    const float signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (uint32_t face = 0; face < 7; face++)
    {
        bool hidden = face == 6;
        uint32_t axis = face / 2 % 3;
        for (uint32_t i = 0; i < 4; i++)
        {
            float* p = points[4 * face + i];
            p[axis] = hidden ? 0 : (face % 2 ? .5f : -.5f);
            for (uint32_t j = 0; j < 2; j++)
                p[(axis + j + 1) % 3] = signs[i][j] * (hidden ? .18f : .5f);
        }
        fills[face] = hidden ? (DvzColor){0, 0, 255, 255} : (DvzColor){255, 0, 0, 255};
        edges[face] = hidden ? fills[face] : (DvzColor){0, 255, 0, 255};
        widths[face] = face % 2 ? 3 : 2;
    }
    DvzVisual* cube = dvz_surface_quads(
        scene, (const vec3*)points, fills, edges, widths, DVZ_PATH_JOIN_ROUND, 4, 7);
    AT(cube != NULL);
    AT(dvz_panel_add_visual(panel, cube, NULL) == DVZ_OK);
    DvzApp* app = _test_scientific_app(suite, scene);
    if (!app)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 160, 160);
    AT(view != NULL);
    uint32_t previous = 0;
    for (uint32_t frame = 0; frame < 4; frame++)
    {
        DvzCameraView pose = dvz_camera_view();
        pose.eye[0] = frame < 2 ? 1.5f : -1.5f;
        pose.eye[1] = 1;
        pose.eye[2] = 3;
        AT(dvz_camera_set_view(camera, &pose) == DVZ_OK);
        if (frame < 2)
        {
            AT(dvz_camera_set_perspective(camera, frame ? .65f : .95f, .1f, 20) == DVZ_OK);
        }
        else
        {
            AT(dvz_camera_set_orthographic(camera, frame == 2 ? 3 : 2, .1f, 20) == DVZ_OK);
        }
        AT(dvz_view_request_frame(view) == DVZ_OK);
        dvz_app_run(app, 2);
        TstScientificCapture capture = {0};
        AT(dvz_canvas_capture_rgba(
               dvz_view_canvas(view), &capture.width, &capture.height, &capture.rgba) == DVZ_OK);
        uint32_t red = 0, green = 0, blue = 0;
        for (uint32_t i = 0; i < capture.width * capture.height; i++)
        {
            red += capture.rgba[4 * i] > 200;
            green += capture.rgba[4 * i + 1] > 200;
            blue += capture.rgba[4 * i + 2] > 200;
        }
        _test_scientific_capture_release(&capture);
        AT(red > 800 && green > 150 && blue == 0);
        if (frame % 2)
        {
            AT(red > previous * 3 / 2);
        }
        previous = red;
    }
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check per-ring style, mirrored winding, clipping and fill-only controls.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_surface_quads_styles(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    dvz_panel_set_background_color(panel, (DvzColor){0, 0, 0, 255});
    const vec3 p[] = {{-.75f, -.75f, 0}, {0, -.75f, 0},   {0, 0, 0},        {-.75f, 0, 0},
                      {0, 0, 0},         {.75f, 0, 0},    {.75f, -.75f, 0}, {0, -.75f, 0},
                      {-.75f, .25f, -2}, {.75f, .25f, 0}, {.75f, .75f, 0},  {-.75f, .75f, -2}};
    DvzColor red = {255, 0, 0, 255}, green = {0, 255, 0, 255}, blue = {0, 0, 255, 255};
    DvzColor fills[] = {red, red, red}, edges[] = {green, blue, green};
    float widths[] = {2, 6, 4};
    DvzVisual* quad = dvz_surface_quads(scene, p, fills, edges, widths, DVZ_PATH_JOIN_BEVEL, 4, 3);
    AT(quad != NULL);
    AT(dvz_panel_add_visual(panel, quad, NULL) == DVZ_OK);
    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, 128, 128, 2);
    dvz_scene_destroy(scene);
    if (capture.skipped)
        return 0;
    AT(capture.rgba != NULL);
    uint32_t green_count = 0, blue_count = 0;
    for (uint32_t x = 10; x < 22; x++)
    {
        green_count += _test_scientific_pixel(&capture, x, 88)[1] > 200;
        blue_count += _test_scientific_pixel(&capture, 127 - x, 88)[2] > 200;
    }
    AT(green_count == 2 && blue_count == 6);
    AT(_test_scientific_pixel(&capture, 114, 114)[2] == 0);
    AT(_test_scientific_pixel(&capture, 112, 112)[2] == 255);
    // The clipping plane creates a fill edge, never an authored stroke.
    AT(_test_scientific_pixel(&capture, 62, 32)[0] == 0);
    AT(_test_scientific_pixel(&capture, 64, 32)[0] == 255);
    AT(_test_scientific_pixel(&capture, 64, 32)[1] == 0);
    AT(_test_scientific_pixel(&capture, 112, 32)[1] == 255);
    _test_scientific_capture_release(&capture);
    return 0;
}



/**
 * Capture a tilted red quad with a green ring, over black and in front of a hidden blue quad.
 *
 * @param suite test context
 * @param msaa whether to request four samples
 * @return capture, without pixels on failure
 */
static TstScientificCapture _surface_quads_tilted(TstContext* suite, bool msaa)
{
    TstScientificCapture capture = {0};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    dvz_panel_set_background_color(panel, (DvzColor){0, 0, 0, 255});
    // The farther quad is last, so only depth testing can hide it.
    const vec3 p[] = {{-.6f, -.35f, 0},   {.35f, -.6f, 0},   {.6f, .35f, 0},   {-.35f, .6f, 0},
                      {-.3f, -.18f, .5f}, {.18f, -.3f, .5f}, {.3f, .18f, .5f}, {-.18f, .3f, .5f}};
    const DvzColor red = {255, 0, 0, 255}, green = {0, 255, 0, 255}, blue = {0, 0, 255, 255};
    const DvzColor fills[] = {red, blue}, edges[] = {green, blue};
    const float widths[] = {6, 6};
    DvzVisual* quads =
        dvz_surface_quads(scene, p, fills, edges, widths, DVZ_PATH_JOIN_MITER, 4, 2);
    DvzMsaaDesc desc = dvz_msaa_desc();
    desc.alpha_to_coverage = false;
    bool ready = quads != NULL && (!msaa || dvz_panel_set_msaa(panel, &desc) == DVZ_OK) &&
                 dvz_panel_add_visual(panel, quads, NULL) == DVZ_OK;
    if (ready)
        capture = _test_scientific_capture(suite, scene, figure, 128, 128, 2);
    dvz_scene_destroy(scene);
    return capture;
}



/**
 * Check solid regions and depth, then count blended boundary pixels.
 *
 * @param capture tilted-quad capture
 * @param outer output number of green/background mixtures
 * @param inner output number of red/green mixtures
 * @return whether fill, background and hidden depth are correct
 */
static bool
_surface_quads_mixed(const TstScientificCapture* capture, uint32_t* outer, uint32_t* inner)
{
    *outer = *inner = 0;
    if (capture->rgba == NULL || capture->width != 128 || capture->height != 128)
        return false;
    for (uint32_t i = 0; i < 128 * 128; i++)
    {
        const uint8_t* pixel = capture->rgba + 4 * i;
        if (pixel[2] != 0)
            return false;
        *outer += pixel[0] == 0 && pixel[1] > 0 && pixel[1] < 255;
        *inner += pixel[0] > 0 && pixel[1] > 0;
    }
    const uint8_t* center = _test_scientific_pixel(capture, 64, 64);
    const uint8_t* corner = _test_scientific_pixel(capture, 4, 4);
    return center[0] == 255 && center[1] == 0 && corner[0] == 0 && corner[1] == 0;
}



/**
 * Compare binary sloped edges at one sample with resolved per-sample edges at four.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_surface_quads_msaa(TstContext* suite, const TstCase* item)
{
    (void)item;
    uint32_t outer = 0, inner = 0;
    TstScientificCapture capture = _surface_quads_tilted(suite, false);
    if (capture.skipped)
        return 0;
    bool valid = _surface_quads_mixed(&capture, &outer, &inner);
    _test_scientific_capture_release(&capture);
    AT(valid && outer == 0 && inner == 0);

    // The shared device need not enable sample shading; 4x must still render there.
    capture = _surface_quads_tilted(suite, true);
    valid = _surface_quads_mixed(&capture, &outer, &inner);
    _test_scientific_capture_release(&capture);
    AT(valid);

    if (!_test_scientific_sample_shading(suite))
        return 0;
    // Each boundary crosses over 200 pixels; per-pixel coverage would leave nearly none mixed.
    AT(outer > 100);
    AT(inner > 100);
    return 0;
}



/**
 * Validate surface profiles before allocation and require WGSL with depth writes.
 *
 * @param suite test context
 * @param item test case
 * @return test status
 */
static int test_surface_quads_wgsl(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    const vec3 p[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    const vec3 warped[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, .01f}, {-1, 1, 0}};
    const vec3 bow[] = {{-1, -1, 0}, {1, 1, 0}, {1, -1, 0}, {-1, 1, 0}};
    DvzColor fill = {255, 0, 0, 255}, edge = {0, 255, 0, 128};
    float width = 3;
    DvzPathJoin join = DVZ_PATH_JOIN_MITER;
    AT(dvz_surface_quads(scene, p, &fill, &edge, &width, join, 4, 1) == NULL);
    edge.a = 255;
    AT(dvz_surface_quads(scene, warped, &fill, &edge, &width, join, 4, 1) == NULL);
    AT(dvz_surface_quads(scene, bow, &fill, &edge, &width, join, 4, 1) == NULL);
    AT(dvz_surface_quads(scene, p, &fill, &edge, &width, join, 4, UINT32_MAX) == NULL);
    width = 0;
    DvzVisual* quad = dvz_surface_quads(scene, p, &fill, &edge, &width, join, 4, 1);
    AT(quad != NULL);
    AT(_scene_mesh_profile_error(quad) == NULL);
    AT(dvz_panel_add_visual(panel, quad, NULL) == DVZ_OK);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream != NULL);
    AT(dvz_diagnostic_report_count(&report) == 0);
    uint32_t stages = 0;
    bool depth = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE &&
            strcmp(cmd->u.create_shader_module.builtin_variant, "surface_quad") == 0)
        {
            AT(strcmp(cmd->u.create_shader_module.format, "wgsl") == 0);
            AT(cmd->u.create_shader_module.code != NULL);
            stages++;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
            depth |= cmd->u.create_render_pipeline.has_depth_attachment &&
                     cmd->u.create_render_pipeline.depth_write_enabled;
    }
    AT(stages == 2 && depth);
    _test_scene_stream_destroy(stream);
    AT(dvz_visual_set_depth_test(quad, false) == DVZ_OK);
    AT(_scene_mesh_profile_error(quad) != NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Register opaque surface boundary controls.
 *
 * @param suite test suite
 * @param tags test tags
 */
void _test_surface_quads_register(TstSuite* suite, const char* tags)
{
    TstCaseDesc desc =
        tst_case_desc("surface_quads_wgsl", "test_surface_quads_wgsl", test_surface_quads_wgsl);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
    _test_scientific_add_gpu_case(suite, "surface_quads_cube", test_surface_quads_cube, tags);
    _test_scientific_add_gpu_case(suite, "surface_quads_styles", test_surface_quads_styles, tags);
    _test_scientific_add_gpu_case(suite, "surface_quads_depth", test_surface_quads_depth, tags);
    _test_scientific_add_gpu_case(suite, "surface_quads_msaa", test_surface_quads_msaa, tags);
}
