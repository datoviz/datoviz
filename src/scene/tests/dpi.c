/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene DPI tests                                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "../../drp2/_stream.h"
#include "domain/field_internal.h"
#include "frame_plan/frame_plan.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Verify DPI scaling reaches DRP2 viewport/scissor, shader viewport, and point sizes.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_physical_viewport_and_screen_scale(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.0f, 0.5f, 1.0f});
    AT(panel != NULL);

    DvzVisual* point = dvz_point(scene, 0);
    AT(point != NULL);
    vec3 pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float size[1] = {8.0f};
    AT(dvz_visual_set_data(point, "position", pos, 1) == 0);
    AT(dvz_visual_set_data(point, "color", color, 1) == 0);
    AT(dvz_visual_set_data(point, "size", size, 1) == 0);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    DvzVisual* path = dvz_path(scene, 0);
    vec3 path_pos[2] = {{-0.5f, 0, 0}, {0.5f, 0, 0}};
    DvzColor path_color[2] = {{255, 255, 255, 255}, {255, 255, 255, 255}};
    float path_width[2] = {4, 4};
    AT(dvz_visual_set_data(path, "position", path_pos, 2) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", path_color, 2) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", path_width, 2) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 15, 8) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 image_pos[1] = {{10.0f, 20.0f, 0.0f}};
    vec2 image_extent[1] = {{30.0f, 40.0f}};
    vec2 image_anchor[1] = {{-1.0f, -1.0f}};
    uint8_t image_pixels[4 * 4 * 4] = {0};
    AT(dvz_visual_set_data(image, "position_px", image_pos, 1) == 0);
    AT(dvz_visual_set_data(image, "extent_px", image_extent, 1) == 0);
    AT(dvz_visual_set_data(image, "anchor", image_anchor, 1) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)image_pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(
           panel, image,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 1, .controller_mode = DVZ_CONTROLLER_FIXED}) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;
    cfg.device_scale_x = 2.0f;
    cfg.device_scale_y = 2.0f;
    cfg.user_scale = 1.5f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_viewport = false;
    bool found_scissor = false;
    bool found_viewport_uniform = false;
    bool found_size_upload = false;
    bool found_image_position_upload = false;
    bool found_path_endpoint_upload = false;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size == 4 * 9 * sizeof(float))
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
            if (label != NULL && strstr(label, "path_distance") != NULL)
            {
                const float* data = cmd->u.write_buffer.data_raw;
                for (uint32_t row = 0; row < 4; row++)
                {
                    AC(data[9 * row + 1], -0.5f, 1e-6f);
                    AC(data[9 * row + 5], 0.5f, 1e-6f);
                    AC(data[9 * row + 4], 45.0f, 1e-6f);
                    AC(data[9 * row + 8], 24.0f, 1e-6f);
                }
                found_path_endpoint_upload = true;
            }
        }
        if (cmd->type == DVZ_DRP2_COMMAND_SET_VIEWPORT)
        {
            AC(cmd->u.set_viewport.viewport[0], 200.0f, 1e-6f);
            AC(cmd->u.set_viewport.viewport[1], 0.0f, 1e-6f);
            AC(cmd->u.set_viewport.viewport[2], 400.0f, 1e-6f);
            AC(cmd->u.set_viewport.viewport[3], 600.0f, 1e-6f);
            found_viewport = true;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_SCISSOR)
        {
            AC(cmd->u.set_scissor.scissor[0], 200.0f, 1e-6f);
            AC(cmd->u.set_scissor.scissor[1], 0.0f, 1e-6f);
            AC(cmd->u.set_scissor.scissor[2], 400.0f, 1e-6f);
            AC(cmd->u.set_scissor.scissor[3], 600.0f, 1e-6f);
            found_scissor = true;
        }
        else if (
            cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size == sizeof(DvzSceneViewportUniform))
        {
            const DvzSceneViewportUniform* viewport =
                (const DvzSceneViewportUniform*)cmd->u.write_buffer.data_raw;
            ANN(viewport);
            if (fabsf(viewport->width - 400.0f) <= 1e-6f &&
                fabsf(viewport->height - 600.0f) <= 1e-6f)
            {
                AC(viewport->x, 200.0f, 1e-6f);
                AC(viewport->y, 0.0f, 1e-6f);
                found_viewport_uniform = true;
            }
        }
        else if (
            cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size == sizeof(float))
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
            if (label != NULL && strstr(label, "_size") != NULL)
            {
                const float* uploaded = (const float*)cmd->u.write_buffer.data_raw;
                ANN(uploaded);
                AC(uploaded[0], 24.0f, 1e-6f);
                found_size_upload = true;
            }
        }
        else if (
            cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size == 18 * sizeof(float))
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
            if (label != NULL && strstr(label, "_position") != NULL)
            {
                const float* uploaded = (const float*)cmd->u.write_buffer.data_raw;
                ANN(uploaded);
                const float expected[18] = {
                    20.0f, 40.0f, 0.0f, 20.0f, 120.0f, 0.0f, 80.0f, 40.0f, 0.0f,
                    80.0f, 40.0f, 0.0f, 20.0f, 120.0f, 0.0f, 80.0f, 120.0f, 0.0f,
                };
                bool matches = true;
                for (uint32_t j = 0; j < 18; j++)
                    matches = matches && fabsf(uploaded[j] - expected[j]) < 1e-6f;
                found_image_position_upload = found_image_position_upload || matches;
            }
        }
    }

    AT(found_viewport);
    AT(found_scissor);
    AT(found_viewport_uniform);
    AT(found_size_upload);
    AT(found_image_position_upload);
    AT(found_path_endpoint_upload);
    AC(_visual_family_state(path)->path.gpu.path_distance[4], 15, 1e-6f);
    AC(_visual_family_state(path)->path.gpu.path_distance[8], 8, 1e-6f);

    _test_scene_stream_destroy(stream);

    cfg.user_scale = 2.0f;
    DvzDiagnosticReport report2;
    dvz_diagnostic_report_init(&report2);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report2, &cfg);
    AT(dvz_diagnostic_report_count(&report2) == 0);
    ANN(stream);

    bool found_rescaled_size_upload = false;
    count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER ||
            cmd->u.write_buffer.size != sizeof(float))
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label == NULL || strstr(label, "_size") == NULL)
            continue;
        const float* uploaded = (const float*)cmd->u.write_buffer.data_raw;
        ANN(uploaded);
        if (fabsf(uploaded[0] - 32.0f) < 1e-6f)
            found_rescaled_size_upload = true;
    }
    AT(found_rescaled_size_upload);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify data-space sphere radii are unchanged by device and user scale.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_sphere_radius_stays_in_data_space(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, NULL);
    AT(panel != NULL);

    DvzVisual* sphere = dvz_sphere(scene, 0);
    AT(sphere != NULL);
    vec3 pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float radius[1] = {0.25f};
    AT(dvz_visual_set_data(sphere, "position", pos, 1) == 0);
    AT(dvz_visual_set_data(sphere, "color", color, 1) == 0);
    AT(dvz_visual_set_data(sphere, "radius", radius, 1) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;
    cfg.device_scale_x = 2.0f;
    cfg.device_scale_y = 2.0f;
    cfg.user_scale = 1.5f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_radius_upload = false;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER ||
            cmd->u.write_buffer.size != sizeof(float))
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label == NULL || strstr(label, "_size") == NULL)
            continue;
        const float* uploaded = (const float*)cmd->u.write_buffer.data_raw;
        ANN(uploaded);
        AC(uploaded[0], radius[0], 1e-6f);
        found_radius_upload = true;
    }
    AT(found_radius_upload);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify user scale affects built-in marker edge widths in material uploads.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_user_scale_marker_edge_width(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);

    DvzVisual* marker = dvz_marker(scene, 0);
    AT(marker != NULL);

    DvzMarkerStyle style = dvz_marker_style();
    style.aspect = DVZ_SHAPE_ASPECT_OUTLINE;
    style.stroke_width_px = 2.75f;
    AT(dvz_marker_set_style(marker, &style) == 0);

    vec3 pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float diameter_px[1] = {24.0f};
    float angle[1] = {0.0f};
    uint32_t symbol[1] = {DVZ_SYMBOL_DISC};
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = pos, .item_count = 1},
        {.attr_name = "color", .data = color, .item_count = 1},
        {.attr_name = "diameter_px", .data = diameter_px, .item_count = 1},
        {.attr_name = "angle", .data = angle, .item_count = 1},
        {.attr_name = "symbol", .data = symbol, .item_count = 1},
    };
    AT(dvz_visual_set_data_many(marker, updates, DVZ_ARRAY_COUNT(updates)) == 0);
    AT(dvz_panel_add_visual(panel, marker, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 400;
    cfg.target_height = 300;
    cfg.user_scale = 1.0f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    cfg.user_scale = 2.0f;
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_material_params = false;
    const uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER ||
            cmd->u.write_buffer.size != sizeof(DvzSceneMaterialParams))
        {
            continue;
        }

        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label == NULL || strstr(label, "material_params") == NULL)
            continue;

        const DvzSceneMaterialParams* params =
            (const DvzSceneMaterialParams*)cmd->u.write_buffer.data_raw;
        ANN(params);
        AC(params->params[0], style.stroke_width_px * cfg.user_scale, 1e-6f);
        found_material_params = true;
    }
    AT(found_material_params);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify generated axis segment widths are stored once, without the user scale.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_user_scale_axis_segment_width(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);

    DvzAxis* axis = dvz_panel_axis(panel, DVZ_DIM_X);
    AT(axis != NULL);
    DvzAxisStyle style = dvz_axis_style();
    style.spine_width = 4.0f;
    style.show_major_ticks = false;
    style.show_minor_ticks = false;
    style.show_grid = false;
    AT(dvz_axis_set_style(axis, &style) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;
    cfg.user_scale = 1.0f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    // The spine is a two-point guide path whose stroke width is in logical pixels.
    DvzVisualDataView width_view = {0};
    AT(dvz_visual_data(axis->visual, "line_width", &width_view) == 0);
    AT(width_view.item_count == 2);
    const float thickness0 = ((const float*)width_view.data)[0];
    AC(thickness0, style.spine_width, 1e-6f);

    cfg.user_scale = 2.0f;
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    width_view = (DvzVisualDataView){0};
    AT(dvz_visual_data(axis->visual, "line_width", &width_view) == 0);
    AT(width_view.item_count == 2);
    // The stored width stays in unscaled logical pixels: the path renderer applies the screen
    // scale (device x user) once. Rendered widths are checked by scene/axes2/gpu_widths.
    const float thickness1 = ((const float*)width_view.data)[0];
    AC(thickness1, style.spine_width, 1e-6f);
    AC(thickness1, thickness0, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify user scale affects left-axis tick/title text placement gaps.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_user_scale_axis_text_gap(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);

    AT(dvz_panel_set_domain(panel, DVZ_DIM_X, -1.0, +1.0) == 0);
    AT(dvz_panel_set_domain(panel, DVZ_DIM_Y, -1.0, +1.0) == 0);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    AT(y_axis != NULL);
    AT(dvz_axis_set_label(y_axis, "amplitude") == DVZ_OK);
    DvzAxisStyle style = dvz_axis_style();
    style.tick_gap_px = 8.0f;
    style.label_gap_px = 12.0f;
    style.tick_size_px = 16.0f;
    AT(dvz_axis_set_style(y_axis, &style) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;

    float offsets[2] = {0};
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        cfg.user_scale = pass == 0 ? 1.0f : 2.0f;
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        ANN(stream);
        _test_scene_stream_destroy(stream);

        DvzRect plot = {0};
        AT(dvz_panel_plot_rect_px(panel, &plot));
        bool found_label = false;
        for (uint32_t i = 0; i < y_axis->text_count; i++)
        {
            if (strcmp(y_axis->text_labels[i], "amplitude") != 0)
                continue;
            offsets[pass] = plot.x - y_axis->text_positions[i][0];
            found_label = true;
            break;
        }
        AT(found_label);
    }

    // Default outward ticks start on the spine centre, at least half a spine width outside the
    // plot, and push the label out by the major tick length past it. The drawn spine centre
    // snaps to a pixel up to one pixel further out, and the label follows the drawn marks.
    AT(style.major_tick_direction == DVZ_AXIS_TICK_DIRECTION_OUT);
    AT(style.major_tick_length >= style.minor_tick_length);
    const float expected = 0.5f * style.spine_width + style.major_tick_length + style.tick_gap_px +
                           2.25f * style.tick_size_px + style.label_gap_px;
    AT(offsets[0] >= expected - 1e-4f && offsets[0] <= expected + 1.0f + 1e-4f);
    AT(offsets[1] >= 2.0f * expected - 1e-4f && offsets[1] <= 2.0f * expected + 1.0f + 1e-4f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify user scale affects resolved panel reserves around the plot area.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_user_scale_panel_margin(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 40.0f, .right_px = 20.0f, .top_px = 30.0f,
                                  .bottom_px = 10.0f}) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;
    cfg.user_scale = 2.0f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AC(plot.x, 80.0f, 1e-4f);
    AC(plot.y, 60.0f, 1e-4f);
    AC(plot.width, 680.0f, 1e-4f);
    AC(plot.height, 520.0f, 1e-4f);

    DvzPanelDesc plot_desc = _scene_panel_plot_desc(panel);
    AC(plot_desc.x, 0.10f, 1e-6f);
    AC(plot_desc.y, 0.10f, 1e-6f);
    AC(plot_desc.width, 0.85f, 1e-6f);
    AC(plot_desc.height, 520.0f / 600.0f, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify user scale applies to manual logical-pixel panel reserves.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
static int test_scene_dpi_user_scale_pixel_reserve(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);

    AT(dvz_panel_set_reserve(
        panel, &(DvzPanelReserve){.left_px = 40.0f, .right_px = 20.0f, .bottom_px = 36.0f,
                                        .top_px = 24.0f}) == DVZ_OK);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 1024 * 1024;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = 800;
    cfg.target_height = 600;
    cfg.user_scale = 2.0f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    _test_scene_stream_destroy(stream);

    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    AC(plot.x, 80.0f, 1e-4f);
    AC(plot.y, 48.0f, 1e-4f);
    AC(plot.width, 680.0f, 1e-4f);
    AC(plot.height, 480.0f, 1e-4f);

    DvzPanelDesc plot_desc = _scene_panel_plot_desc(panel);
    AC(plot_desc.x, 0.10f, 1e-6f);
    AC(plot_desc.y, 0.08f, 1e-6f);
    AC(plot_desc.width, 0.85f, 1e-6f);
    AC(plot_desc.height, 0.80f, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Keep emitted raster commands and shader pixel coordinates on the same fractional-DPI edges.
 *
 * @param suite active test context
 * @param item active case
 * @return zero on success
 */
static int test_scene_dpi_fractional_raster_edges(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    // These physical rectangles are authored expectations, not calls to the snapping helper.
    const struct
    {
        uint32_t width, height;
        float scale_x, scale_y;
        DvzPanelDesc expected;
    } cases[] = {
        {500, 450, 1.25f, 1.5f, {1, 0, 10, 14}},
        {600, 450, 1.5f, 1.5f, {1, 0, 12, 14}},
        {800, 600, 2, 2, {1, 1, 16, 18}},
    };
    for (uint32_t format = 0; format < 2; format++)
    for (uint32_t variant = 0; variant < 3; variant++)
    for (uint32_t ci = 0; ci < DVZ_ARRAY_COUNT(cases); ci++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.001f, .001f, .0204f, .03f});
        ANN(panel);
        if (variant == 1)
        {
            DvzPanelReserve reserve = {.2f, .2f, .2f, .2f};
            AT(dvz_panel_set_reserve(panel, &reserve) == DVZ_OK);
        }
        DvzVisual* point = dvz_point(scene, 0);
        vec3 position[1] = {{0, 0, 0}};
        AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
        DvzColor color[1] = {{255, 255, 255, 255}};
        float size[1] = {2};
        AT(dvz_visual_set_data(point, "color", color, 1) == DVZ_OK);
        AT(dvz_visual_set_data(point, "size", size, 1) == DVZ_OK);
        DvzVisualAttachDesc attach = {
            DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc),
            .controller_mode = DVZ_CONTROLLER_FIXED,
            .viewport_rect = variant == 1 ? DVZ_VISUAL_VIEWPORT_PLOT
                             : variant == 2 ? DVZ_VISUAL_VIEWPORT_TARGET
                                            : DVZ_VISUAL_VIEWPORT_PANEL,
            .clip_rect = variant == 1 ? DVZ_VISUAL_CLIP_PLOT : DVZ_VISUAL_CLIP_PANEL};
        AT(dvz_panel_add_visual(panel, point, &attach) == DVZ_OK);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = caps.shader_format_wgsl = true;
        caps.max_vertex_buffers = 16;
        caps.max_bind_groups = 4;
        caps.max_buffer_size = 1024 * 1024;
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = format == 0 ? DVZ_SCENE_SHADER_FORMAT_GLSL
                                       : DVZ_SCENE_SHADER_FORMAT_WGSL;
        cfg.target_width = cases[ci].width;
        cfg.target_height = cases[ci].height;
        cfg.device_scale_x = cases[ci].scale_x;
        cfg.device_scale_y = cases[ci].scale_y;
        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        for (uint32_t di = 0; di < dvz_diagnostic_report_count(&report); di++)
            log_warn("fractional emission format=%u variant=%u case=%u: %s", format, variant, ci,
                     dvz_diagnostic_report_get(&report, di));
        AT(stream != NULL);
        AT(dvz_diagnostic_report_count(&report) == 0);
        DvzPanelDesc expected = cases[ci].expected;
        if (variant == 1)
        {
            // A .2 logical-pixel reserve at each edge is independently rounded after DPI.
            if (ci == 0) expected = (DvzPanelDesc){1, 1, 9, 13};
            if (ci == 1) expected = (DvzPanelDesc){1, 1, 12, 13};
            if (ci == 2) expected = (DvzPanelDesc){1, 1, 16, 17};
        }
        if (variant == 2)
            expected = (DvzPanelDesc){0, 0, (float)cfg.target_width, (float)cfg.target_height};
        bool found_viewport = false, found_uniform = false, found_scissor = false;
        for (uint32_t k = 0; k < dvz_drp2_stream_count(stream); k++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, k);
            if (cmd->type == DVZ_DRP2_COMMAND_SET_VIEWPORT)
            {
                const float* v = cmd->u.set_viewport.viewport;
                if (v[0] == expected.x && v[1] == expected.y &&
                    v[2] == expected.width && v[3] == expected.height)
                    found_viewport = true;
            }
            if (cmd->type == DVZ_DRP2_COMMAND_SET_SCISSOR)
            {
                DvzPanelDesc clip = variant == 2 ? cases[ci].expected : expected;
                const float* v = cmd->u.set_scissor.scissor;
                if (v[0] == clip.x && v[1] == clip.y && v[2] == clip.width && v[3] == clip.height)
                    found_scissor = true;
            }
            if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
                cmd->u.write_buffer.size == sizeof(DvzSceneViewportUniform))
            {
                const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
                if (label == NULL || strstr(label, "viewport") == NULL)
                    continue;
                const DvzSceneViewportUniform* v = cmd->u.write_buffer.data_raw;
                if (v->x == expected.x && v->y == expected.y &&
                    v->width == expected.width && v->height == expected.height)
                    found_uniform = true;
            }
        }
        if (!found_viewport || !found_scissor || !found_uniform)
            log_warn("fractional raster format=%u variant=%u case=%u: viewport=%d scissor=%d uniform=%d",
                     format, variant, ci, found_viewport, found_scissor, found_uniform);
        AT(found_viewport && found_scissor && found_uniform);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    return 0;
}



int test_scene_dpi(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,dpi";
    TST_CASE(test_scene_dpi_fractional_raster_edges);
    TST_CASE(test_scene_dpi_physical_viewport_and_screen_scale);
    TST_CASE(test_scene_dpi_sphere_radius_stays_in_data_space);
    TST_CASE(test_scene_dpi_user_scale_marker_edge_width);
    TST_CASE(test_scene_dpi_user_scale_axis_segment_width);
    TST_CASE(test_scene_dpi_user_scale_axis_text_gap);
    TST_CASE(test_scene_dpi_user_scale_panel_margin);
    TST_CASE(test_scene_dpi_user_scale_pixel_reserve);
    return 0;
}
