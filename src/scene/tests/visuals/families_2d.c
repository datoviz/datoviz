/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D visual family tests                                                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_visual_pipeline_internal.h"
#include "common.h"
#include "query/internal.h"
#include "visuals/stroke/internal.h"
#include "stroke_pull_support.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Return the nearest positive analytic ray/sphere intersection distance.
 *
 * @param origin ray origin
 * @param direction normalized ray direction
 * @param center sphere center
 * @param radius sphere radius
 * @param distance output intersection distance
 * @return whether the ray has a positive intersection
 */
static bool _test_sphere_nearest_hit(
    const vec3 origin, const vec3 direction, const vec3 center, float radius, float* distance)
{
    ANN(distance);
    vec3 oc = {
        origin[0] - center[0], origin[1] - center[1], origin[2] - center[2]};
    float b = oc[0] * direction[0] + oc[1] * direction[1] + oc[2] * direction[2];
    float c = oc[0] * oc[0] + oc[1] * oc[1] + oc[2] * oc[2] - radius * radius;
    float discriminant = b * b - c;
    if (discriminant < 0.0f)
        return false;
    float root = sqrtf(fmaxf(discriminant, 0.0f));
    float near_distance = -b - root;
    float far_distance = -b + root;
    *distance = near_distance > 1e-6f ? near_distance : far_distance;
    return *distance > 1e-6f;
}



/**
 * Verify the shared GLSL sphere contract and characterize its projection-independent root choice.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_sphere_analytic_shader_contract(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    const DvzSceneBuiltinShader fragment_shaders[] = {
        DVZ_SCENE_BUILTIN_SHADER_SPHERE,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_A2C,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_GBUFFER,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_PICK,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_QUERY_U32,
    };
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(fragment_shaders); i++)
    {
        const char* source = _builtin_shader_glsl(fragment_shaders[i], true);
        ANN(source);
        AT(strstr(source, "struct DvzSphereHit") != NULL);
        AT(strstr(source, "bool sphereIntersect(") != NULL);
        AT(strstr(source, "sphereIntersect(fragCenterView, fragRadius, fragNdc, hit)") != NULL);
        AT(strstr(source, "gl_FragDepth = hit.deviceDepth;") != NULL);
        AT(strstr(source, "hit.deviceDepth < 0.0 || hit.deviceDepth > 1.0") != NULL);
    }

    const DvzSceneBuiltinShader vertex_shaders[] = {
        DVZ_SCENE_BUILTIN_SHADER_SPHERE,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_ITEM_STATE,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_GBUFFER,
        DVZ_SCENE_BUILTIN_SHADER_SPHERE_QUERY_U32,
    };
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(vertex_shaders); i++)
    {
        const char* source = _builtin_shader_glsl(vertex_shaders[i], false);
        ANN(source);
        // Every sphere vertex shader emits an instanced impostor quad spanning the exact
        // silhouette bounds, never a native point sprite sized by gl_PointSize.
        AT(strstr(source, "bool sphereSilhouetteNdc(") != NULL);
        AT(strstr(source, "void sphereQuadVertex(") != NULL);
        AT(strstr(
               source, "sphereQuadVertex(centerView.xyz, radius, gl_VertexIndex, clipPosition, ndc)")
           != NULL);
        AT(strstr(source, "gl_PointSize =") == NULL);
    }

    const char* ordinary = _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_SPHERE, true);
    const char* capture = _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_SPHERE_GBUFFER, true);
    ANN(ordinary);
    ANN(capture);
    AT(strstr(ordinary, "hit.coverage <= coverageThreshold") != NULL);
    AT(strstr(capture, "float coverage = hit.coverage;") != NULL);
    AT(strstr(capture, "coverage = 1.0;") != NULL);
    AT(strstr(capture, "outDepth = vec4(hit.linearDepth") != NULL);
    AT(strstr(capture, "outNormal = vec4(hit.normalView") != NULL);
    AT(strstr(ordinary, "layout(location = 1) out float outSurfaceDepth;") != NULL);
    AT(strstr(ordinary, "writeSurfaceDepth(hit.linearDepth);") != NULL);

    const DvzSceneBuiltinShader device_depth_shaders[] = {
        DVZ_SCENE_BUILTIN_SHADER_POINT,
        DVZ_SCENE_BUILTIN_SHADER_POINT_DEPTH_CUE,
        DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE,
        DVZ_SCENE_BUILTIN_SHADER_POINT_STYLE_DEPTH_CUE,
        DVZ_SCENE_BUILTIN_SHADER_POINT_ITEM_STATE,
        DVZ_SCENE_BUILTIN_SHADER_PIXEL,
        DVZ_SCENE_BUILTIN_SHADER_PIXEL_DEPTH_CUE,
        DVZ_SCENE_BUILTIN_SHADER_PIXEL_ITEM_STATE,
        DVZ_SCENE_BUILTIN_SHADER_MARKER,
        DVZ_SCENE_BUILTIN_SHADER_MARKER_BITMAP,
        DVZ_SCENE_BUILTIN_SHADER_MARKER_DISTANCE,
        DVZ_SCENE_BUILTIN_SHADER_SEGMENT,
        DVZ_SCENE_BUILTIN_SHADER_PATH,
        DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE,
        DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT,
        DVZ_SCENE_BUILTIN_SHADER_MESH_TEXTURED,
        DVZ_SCENE_BUILTIN_SHADER_SPLAT,
    };
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(device_depth_shaders); i++)
    {
        const char* source = _builtin_shader_glsl(device_depth_shaders[i], true);
        ANN(source);
        // Inspect the resolved stock source consumed by rendering, including shared bodies.
        char* resolved = _shader_glsl_variant(source, NULL);
        ANN(resolved);
        AT(strstr(resolved, "layout(location = 1) out float outSurfaceDepth;") != NULL);
        AT(strstr(resolved, "writeSurfaceDepthFromDevice();") != NULL);
        _shader_glsl_variant_destroy(resolved);
    }

    const char* edl = _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_EDL_RESOLVE, true);
    ANN(edl);
    AT(strstr(edl, "validSurfaceDepth(center)") != NULL);
    AT(strstr(edl, "neighbor - center") != NULL);
    AT(strstr(edl, "edl.invProj * clip") == NULL);

    DvzSceneVisualDesc surface_visual = {
        .kind = DVZ_SCENE_VISUAL_DESC_SPHERE,
        .depth_test_enabled = true,
    };
    DvzSceneVisualShaderDesc surface_shader = {0};
    dvz_strlcpy(surface_shader.vertex_key, "_vs_surface", sizeof(surface_shader.vertex_key));
    dvz_strlcpy(surface_shader.fragment_key, "_fs_surface", sizeof(surface_shader.fragment_key));
    dvz_strlcpy(surface_shader.pipeline_key, "_pipe_surface", sizeof(surface_shader.pipeline_key));
    surface_shader.fragment_glsl = ordinary;
    char* surface_variant = NULL;
    bool segment_coverage_blend = false;
    AT(_scene_visual_shader_desc_apply_pass_policy(
        &surface_visual, DVZ_SCENE_WORK_PROVIDER_OPAQUE, DVZ_ALPHA_OPAQUE,
        DVZ_CONTROLLER_APPLY, false, true, false, false, true, 1, false, false, false,
        &surface_shader, &surface_variant, &segment_coverage_blend));
    ANN(surface_variant);
    AT(strstr(surface_shader.fragment_key, "_surface_z") != NULL);
    AT(strstr(surface_shader.pipeline_key, "_surface_z") != NULL);
    AT(strstr(surface_variant, "#define DVZ_SURFACE_DEPTH_OUTPUT 1") != NULL);
    _shader_glsl_variant_destroy(surface_variant);

    // Perspective ray through an off-axis center selects the front surface.
    vec3 perspective_origin = {0.0f, 0.0f, 0.0f};
    vec3 off_axis_center = {1.0f, 0.5f, -5.0f};
    vec3 perspective_direction = {1.0f, 0.5f, -5.0f};
    glm_vec3_normalize(perspective_direction);
    float distance = 0.0f;
    AT(_test_sphere_nearest_hit(
        perspective_origin, perspective_direction, off_axis_center, 1.0f, &distance));
    AC(distance, glm_vec3_norm(off_axis_center) - 1.0f, 1e-5f);

    // Orthographic rays retain their per-fragment origin and select the same front surface.
    vec3 ortho_origin = {1.0f, 0.5f, 0.0f};
    vec3 ortho_direction = {0.0f, 0.0f, -1.0f};
    AT(_test_sphere_nearest_hit(
        ortho_origin, ortho_direction, off_axis_center, 1.0f, &distance));
    AC(distance, 4.0f, 1e-5f);

    // When the camera is inside the sphere, the negative near root is rejected for the positive
    // exit root.
    vec3 inside_origin = {1.0f, 0.5f, -5.0f};
    AT(_test_sphere_nearest_hit(
        inside_origin, ortho_direction, off_axis_center, 1.0f, &distance));
    AC(distance, 1.0f, 1e-5f);

    vec3 miss_origin = {2.01f, 0.5f, 0.0f};
    AT(!_test_sphere_nearest_hit(
        miss_origin, ortho_direction, off_axis_center, 1.0f, &distance));
    return 0;
}



/**
 * Check opaque inset outlines against black in the point-family fixture's 64 x 64 frame.
 *
 * @param runtime Runtime that executed the frame.
 * @param frame Executed command stream.
 * @return True when the wide, subpixel and radius-sized disc outlines have the expected coverage.
 */
static bool _marker_outline_pixels(DvzDrp2Runtime* runtime, DvzDrp2CommandStream* frame)
{
    uint64_t target = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(frame); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(frame, i);
        if (cmd->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS)
            target = cmd->u.begin_render_pass.texture_id;
    }
    uint8_t pixels[64 * 64 * 4] = {0};
    DvzDrp2CommandStream* copy = dvz_drp2_stream();
    if (copy == NULL)
        return false;
    bool ok = target != 0 &&
              dvz_drp2_stream_create_buffer(
                  copy, 9201, sizeof(pixels),
                  DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ) &&
              dvz_drp2_stream_begin_command_encoder(copy, 9202) &&
              dvz_drp2_stream_copy_texture_to_buffer(
                  copy, 9202, target, 9201, 0, 64, 64, 64 * 4, 64) &&
              dvz_drp2_stream_finish_command_encoder(copy, 9202, 9203) &&
              dvz_drp2_stream_queue_submit(copy, 9203, 9204) &&
              dvz_drp2_runtime_execute(runtime, copy).ok &&
              dvz_drp2_runtime_download_buffer(runtime, 9201, 0, sizeof(pixels), pixels);
    dvz_drp2_stream_destroy(copy);

    // Both paints carry full red. At radius 3.5 the wide edge mixes in green without a red dip.
    // Half a pixel inside the second disc, a quarter-pixel yellow rim leaves mostly red fill.
    const uint8_t* wide = &pixels[4 * (32 * 64 + 19)];
    const uint8_t* thin = &pixels[4 * (32 * 64 + 53)];
    // A radius-sized inset leaves pure yellow at the exact centre, with no red fill leak.
    const uint8_t* saturated = &pixels[4 * (32 * 64 + 32)];
    return ok && wide[0] > 240 && wide[1] > 70 && wide[1] < 210 && thin[0] > 160 &&
           thin[1] > 5 && thin[1] < 110 && saturated[0] > 250 && saturated[1] > 250;
}



int test_scene_point_emit_glsl_executes(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = _scene_graph_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    /* Build scene */
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    vec3 positions[3] = {
        {-0.5f, -0.5f, 0.0f},
        {0.5f, -0.5f, 0.0f},
        {0.0f, 0.5f, 0.0f},
    };
    DvzColor colors[3] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
    float sizes[3]     = {10.0f, 20.0f, 15.0f};

    AT(dvz_visual_set_data(visual, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 3) == 0);
    AT(dvz_panel_add_visual(
           panel, visual,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc),
               .controller_mode = DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL,
           }) == 0);
    AT(panel->visuals[0].controller_mode == DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL);

    // Centre the 5 px disc on the pixel at (32.5, 32.5) between the two larger discs.
    vec3 centers[3] = {{-0.5f, 0, 0}, {0.5f, 0, 0}, {1.0f / 64, -1.0f / 64, 0}};
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzVisual* marker = dvz_marker(scene, 0);
        AT(marker != NULL);
        DvzColor red = {255, 0, 0, 255};
        float diameter = i == 2 ? 5.0f : 12.0f;
        float angle = 0.0f;
        uint32_t shape = DVZ_MARKER_SHAPE_DISC;
        AT(dvz_visual_set_data(marker, "position", centers[i], 1) == 0);
        AT(dvz_visual_set_data(marker, "color", &red, 1) == 0);
        AT(dvz_visual_set_data(marker, "diameter_px", &diameter, 1) == 0);
        AT(dvz_visual_set_data(marker, "angle", &angle, 1) == 0);
        AT(dvz_visual_set_data(marker, "shape", &shape, 1) == 0);
        DvzMarkerStyle style = dvz_marker_style();
        style.aspect = DVZ_SHAPE_ASPECT_OUTLINE;
        style.edge_color = (DvzColor){255, 255, 0, 255};
        style.stroke_width_px = i == 1 ? 0.25f : 2.5f;
        AT(dvz_marker_set_style(marker, &style) == 0);
        AT(dvz_panel_add_visual(panel, marker, NULL) == 0);
    }

    /* Emit with GLSL */
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    caps.supports_color_blending = true;
    emit_cfg.target_width = emit_cfg.target_height = 64;
    emit_cfg.color_target_format = DVZ_FORMAT_R8G8B8A8_UNORM;
    emit_cfg.color_pipeline = DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
    emit_cfg.clear_color[0] = emit_cfg.clear_color[1] = emit_cfg.clear_color[2] = 0.0f;
    emit_cfg.clear_color[3] = 1.0f;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);

    /* Execute on GPU */
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(_marker_outline_pixels(runtime, stream));
    AT(dvz_gpu_ctx_error_count(ctx) == 0);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Execute the scene sphere visual GLSL path through the vklite runtime when available.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_sphere_emit_glsl_executes(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = _scene_graph_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    AT(sphere != NULL);

    vec3 positions[3] = {
        {-0.45f, -0.20f, 0.0f},
        {+0.25f, -0.05f, 0.2f},
        {+0.00f, +0.38f, 0.1f},
    };
    DvzColor colors[3] = {
        {220, 80, 80, 255},
        {80, 190, 120, 255},
        {80, 130, 230, 255},
    };
    float sizes[3] = {0.22f, 0.26f, 0.20f};

    AT(dvz_visual_set_data(sphere, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(sphere, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(sphere, "radius", sizes, 3) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    emit_cfg.target_width = 96;
    emit_cfg.target_height = 96;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(dvz_gpu_ctx_error_count(ctx) == 0);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify that sphere rendering mode state is retained and uploaded through material params.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_sphere_mode(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    AT(sphere != NULL);
    AT(_visual_family_state(sphere)->sphere_mode == DVZ_SPHERE_MODE_FAST_IMPOSTOR);
    AT(_visual_family_state(sphere)->material_params.depth_cue_extra[3] == (float)DVZ_SPHERE_MODE_FAST_IMPOSTOR);

    AT(dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == 0);
    AT(_visual_family_state(sphere)->sphere_mode == DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR);
    AT(_visual_family_state(sphere)->material_params.depth_cue_extra[3] == (float)DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR);
    AT(_visual_family_state(sphere)->material_params_dirty);

    AT(_scene_visuals_set_phong_material(
           sphere, 0.2f, 0.7f, 0.8f, 64.0f) == 0);
    AT(_visual_family_state(sphere)->sphere_mode == DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR);
    AT(_visual_family_state(sphere)->material_params.depth_cue_extra[3] == (float)DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR);
    AT(dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_FAST_IMPOSTOR) == 0);
    AT(_visual_family_state(sphere)->material_params.depth_cue_extra[3] == (float)DVZ_SPHERE_MODE_FAST_IMPOSTOR);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify segment cap defaults and retained cap updates.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_segment_caps(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzVisual* visual = dvz_segment(scene, 0);
    AT(visual != NULL);
    AT(_visual_family_state(visual)->segment.start_cap == DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->segment.end_cap == DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->material_params.params[1] == (float)DVZ_SEGMENT_CAP_BUTT);

    AT(dvz_segment_set_caps(visual, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_SQUARE) == 0);
    AT(_visual_family_state(visual)->segment.start_cap == DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->segment.end_cap == DVZ_SEGMENT_CAP_SQUARE);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->material_params.params[1] == (float)DVZ_SEGMENT_CAP_SQUARE);

    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_segment_set_caps(visual, (DvzSegmentCap)99, DVZ_SEGMENT_CAP_BUTT) < 0);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify path cap/join defaults and retained updates.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_stroke_style(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    AT(_visual_family_state(visual)->path.cap_start == DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->path.cap_end == DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->path.join == DVZ_PATH_JOIN_ROUND);
    AT(_visual_family_state(visual)->path.miter_limit == 4.0f);
    AT(_visual_family_state(visual)->path.gap_start_px == 0.0f);
    AT(_visual_family_state(visual)->path.gap_end_px == 0.0f);
    AT(dvz_path_set_endpoint_gaps(visual, 15.0f, 8.0f) == DVZ_OK);
    AT(_visual_family_state(visual)->path.gap_start_px == 15.0f);
    AT(_visual_family_state(visual)->path.gap_end_px == 8.0f);
    AT(_visual_family_state(visual)->path.gpu.dirty);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_endpoint_gaps(NULL, 0, 0) < 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_endpoint_gaps(visual, -1, 0) < 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_endpoint_gaps(visual, NAN, 0) < 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_endpoint_gaps(visual, 0, INFINITY) < 0);

    // Match insertion setup: alpha changes followed by no-op default setters
    // must retain the path-family payload, never Phong coefficients.
    AT(dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_OPAQUE) == DVZ_OK);
    AT(dvz_visual_set_depth_test(visual, true) == DVZ_OK);
    AT(dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND) == DVZ_OK);
    AT(dvz_path_set_join(visual, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK);
    AT(_visual_family_state(visual)->material_params.params[2] == (float)DVZ_PATH_JOIN_ROUND);
    AT(_visual_family_state(visual)->material_params.params[3] == 4.0f);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->material_params.params[1] == (float)DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->material_params.params[2] == (float)DVZ_PATH_JOIN_ROUND);
    AT(_visual_family_state(visual)->material_params.params[3] == 4.0f);

    AT(dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_SQUARE) == 0);
    AT(dvz_path_set_join(visual, DVZ_PATH_JOIN_MITER, 2.5f) == 0);
    AT(_visual_family_state(visual)->path.cap_start == DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->path.cap_end == DVZ_SEGMENT_CAP_SQUARE);
    AT(_visual_family_state(visual)->path.join == DVZ_PATH_JOIN_MITER);
    AT(_visual_family_state(visual)->path.miter_limit == 2.5f);
    AT(dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->material_params.params[2] == (float)DVZ_PATH_JOIN_MITER);
    AT(_visual_family_state(visual)->material_params.params[3] == 2.5f);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->material_params.params[1] == (float)DVZ_SEGMENT_CAP_SQUARE);
    AT(_visual_family_state(visual)->material_params.params[2] == (float)DVZ_PATH_JOIN_MITER);
    AT(_visual_family_state(visual)->material_params.params[3] == 2.5f);

    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_caps(visual, (DvzSegmentCap)99, DVZ_SEGMENT_CAP_BUTT) < 0);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_join(visual, (DvzPathJoin)99, 4.0f) < 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_join(visual, DVZ_PATH_JOIN_BEVEL, 0.0f) < 0);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify segment visuals lower to analytic indexed GLSL quads.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_segment_emit_glsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_segment(scene, 0);
    AT(visual != NULL);

    float position_start[] = {
        -0.8f, -0.5f, 0.0f,
        -0.2f,  0.5f, 0.0f,
    };
    float position_end[] = {
         0.6f, -0.2f, 0.0f,
         0.8f,  0.4f, 0.0f,
    };
    DvzColor colors[2] = {{255, 64, 32, 255}, {64, 160, 255, 255}};
    float stroke_widths[2] = {8.0f, 4.0f};

    AT(dvz_visual_set_data(visual, "position_start", position_start, 2) == 0);
    AT(dvz_visual_set_data(visual, "position_end", position_end, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", stroke_widths, 2) == 0);
    AT(dvz_segment_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_ROUND) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzFramePlan* plan = dvz_frame_plan("figure.segment.contract", 0);
    ANN(plan);
    AT(_scene_emit_panel_render(figure, 0, plan, "figure_0"));
    const DvzFramePlanNode* render = dvz_frame_plan_node_get(plan, 0);
    ANN(render);
    AT(_frame_plan_render_pass_role(render) == DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE);
    AT(render->u.render.visual_count == 1);
    AT(render->u.render.visual_metadata[0].renderable_kind == DVZ_RENDERABLE_STROKE_QUAD);
    AT(
        render->u.render.visual_metadata[0].draw_blend_policy ==
        DVZ_SCENE_BLEND_POLICY_SEGMENT_COVERAGE);

    DvzScenePassContract pass_contract = {0};
    AT(_scene_pass_contract_from_render(plan, panel, render, NULL, &pass_contract));
    AT(pass_contract.draw_count == 1);
    AT(pass_contract.draws[0].blend_policy == DVZ_SCENE_BLEND_POLICY_SEGMENT_COVERAGE);
    AT(pass_contract.draws[0].blend_target_count == 1);
    AT(pass_contract.draws[0].blend_targets[0].blend_enabled);
    AT(
        pass_contract.draws[0].blend_targets[0].src_color_blend_factor ==
        DVZ_BLEND_FACTOR_SRC_ALPHA);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_pipeline = false;
    bool found_set_index = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label != NULL && strstr(label, "_pipe_segmentg") == label)
            {
                found_pipeline = true;
                AT(cmd->u.create_render_pipeline.color_targets[0].blend_enabled);
                AT(
                    cmd->u.create_render_pipeline.color_targets[0].src_color_blend_factor ==
                    DVZ_BLEND_FACTOR_SRC_ALPHA);
                AT(
                    cmd->u.create_render_pipeline.color_targets[0].dst_color_blend_factor ==
                    DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_INDEX_BUFFER)
            found_set_index = strcmp(cmd->u.set_index_buffer.index_format, "uint32") == 0;
    }

    AT(found_pipeline);
    AT(found_set_index);
    AT(_stream_write_buffer_range_count(stream, 0, sizeof(DvzSceneMaterialParams)) == 1);

    // Rows are pulled from storage: no vertex buffer is bound, one window draws both items.
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(_test_stroke_pull_check_draws(&facts, 2, DVZ_SCENE_STORAGE_WINDOW_ITEMS, true) == 0);
    AT(_test_stroke_pull_check_rows(
           &shadow, position_start, position_end, colors, stroke_widths, 2,
           DVZ_SCENE_STORAGE_WINDOW_ITEMS) == 0);
    _test_stroke_pull_shadow_destroy(&shadow);

    dvz_frame_plan_destroy(plan);
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify vector defaults, style updates, and endpoint-derived bounds.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_style_and_bounds(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzVisual* visual = dvz_vector(scene, 0);
    AT(visual != NULL);
    AT(visual->type == DVZ_VISUAL_TYPE_VECTOR);
    AT(_visual_family_state(visual)->vector.scale == 1.0f);
    AT(_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_TAIL);
    AT(_visual_family_state(visual)->vector.start_cap == DVZ_SEGMENT_CAP_NONE);
    AT(_visual_family_state(visual)->vector.end_cap == DVZ_SEGMENT_CAP_TRIANGLE_OUT);
    AT(_visual_family_state(visual)->material_params.params[0] == (float)DVZ_SEGMENT_CAP_NONE);
    AT(_visual_family_state(visual)->material_params.params[1] == (float)DVZ_SEGMENT_CAP_TRIANGLE_OUT);
    AT(_visual_family_state(visual)->segment.start_cap == 0);
    AT(_visual_family_state(visual)->segment.end_cap == 0);
    AT(_visual_family_state(visual)->path.cap_start == 0);
    AT(_visual_family_state(visual)->path.cap_end == 0);
    AT(_visual_family_state(visual)->path.join == 0);

    DvzVectorStyle style = dvz_vector_style();
    style.scale = 2.0f;
    style.anchor = DVZ_VECTOR_ANCHOR_CENTER;
    style.start_cap = DVZ_SEGMENT_CAP_BUTT;
    style.end_cap = DVZ_SEGMENT_CAP_ROUND;
    style.join = DVZ_PATH_JOIN_MITER;
    style.miter_limit = 2.5f;
    AT(dvz_vector_set_style(visual, &style) == 0);
    AT(_visual_family_state(visual)->vector.scale == 2.0f);
    AT(_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_CENTER);
    AT(_visual_family_state(visual)->vector.start_cap == DVZ_SEGMENT_CAP_BUTT);
    AT(_visual_family_state(visual)->vector.end_cap == DVZ_SEGMENT_CAP_ROUND);
    AT(_visual_family_state(visual)->vector.join == DVZ_PATH_JOIN_MITER);
    AT(_visual_family_state(visual)->vector.miter_limit == 2.5f);
    AT(_visual_family_state(visual)->segment.start_cap == 0);
    AT(_visual_family_state(visual)->segment.end_cap == 0);
    AT(_visual_family_state(visual)->path.cap_start == 0);
    AT(_visual_family_state(visual)->path.cap_end == 0);
    AT(_visual_family_state(visual)->path.join == 0);

    float positions[] = {
        0.0f, 0.0f, 0.0f,
        1.0f, 1.0f, 0.0f,
    };
    float vectors[] = {
        1.0f, 0.0f, 0.0f,
        0.0f, 2.0f, 0.0f,
    };
    DvzColor colors[2] = {{255, 255, 255, 255}, {255, 0, 0, 255}};
    float widths[2] = {4.0f, 6.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(visual, "vector", vectors, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 2) == 0);

    DvzBounds bounds = {0};
    AT(dvz_visual_bounds(visual, &bounds) == 0);
    AT(_scene_visuals_bounds_expect(&bounds, 2, -1.0, -1.0, 0.0, +1.0, +3.0, 0.0) == 0);

    AT(dvz_vector_set_style(visual, NULL) == 0);
    AT(_visual_family_state(visual)->vector.scale == 1.0f);
    AT(_visual_family_state(visual)->vector.anchor == DVZ_VECTOR_ANCHOR_TAIL);
    AT(_visual_family_state(visual)->vector.start_cap == DVZ_SEGMENT_CAP_NONE);
    AT(_visual_family_state(visual)->vector.end_cap == DVZ_SEGMENT_CAP_TRIANGLE_OUT);

    AT_EXPECTED_ERROR_STRICT(suite, dvz_vector_set_style(visual, &(DvzVectorStyle){DVZ_STRUCT_INIT_FIELDS(DvzVectorStyle),
                                                            .scale = 1.0f,
                                                            .anchor = (DvzVectorAnchor)99,
                                                            .start_cap = DVZ_SEGMENT_CAP_NONE,
                                                            .end_cap = DVZ_SEGMENT_CAP_BUTT,
                                                            .join = DVZ_PATH_JOIN_ROUND,
                                                            .miter_limit = 4.0f,
                                                        }) < 0);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify straight vector visuals lower to the segment stroke pipeline.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_emit_glsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    AT(visual != NULL);

    float positions[] = {
        -0.8f, -0.4f, 0.0f,
        -0.2f,  0.2f, 0.0f,
    };
    float vectors[] = {
        1.0f, 0.2f, 0.0f,
        0.8f, 0.0f, 0.0f,
    };
    DvzColor colors[2] = {{255, 64, 32, 255}, {64, 160, 255, 255}};
    float stroke_widths[2] = {8.0f, 5.0f};

    AT(dvz_visual_set_data(visual, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(visual, "vector", vectors, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", stroke_widths, 2) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    AT(_visual_family_state(visual)->segment.gpu.vertex_count == 0);
    AT(_visual_family_state(visual)->segment.gpu.index_count == 0);
    AT(_visual_family_state(visual)->path.gpu.vertex_count == 0);
    AT(_visual_family_state(visual)->path.gpu.index_count == 0);
    // One storage row per straight vector and the window-local index list of two items.
    AT(_visual_family_state(visual)->vector.stroke_gpu.item_count == 2);
    AT(_visual_family_state(visual)->vector.stroke_gpu.vertex_count == 2);
    AT(_visual_family_state(visual)->vector.stroke_gpu.index_count ==
       2 * DVZ_SCENE_STORAGE_QUAD_INDICES);

    bool found_set_index = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_SET_INDEX_BUFFER)
            found_set_index = strcmp(cmd->u.set_index_buffer.index_format, "uint32") == 0;
    }

    AT(found_set_index);
    AT(_stream_write_buffer_range_count(stream, 0, sizeof(DvzSceneMaterialParams)) == 1);

    // Default tail anchor and unit scale: start = position, end = position + vector.
    float start[6] = {0};
    float end[6] = {0};
    for (uint32_t k = 0; k < 6; k++)
    {
        start[k] = positions[k];
        end[k] = positions[k] + vectors[k];
    }
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(_test_stroke_pull_check_draws(&facts, 2, DVZ_SCENE_STORAGE_WINDOW_ITEMS, true) == 0);
    AT(_test_stroke_pull_check_rows(
           &shadow, start, end, colors, stroke_widths, 2, DVZ_SCENE_STORAGE_WINDOW_ITEMS) == 0);
    _test_stroke_pull_shadow_destroy(&shadow);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


// Five authored segments: item 2 has zero length and item 3 zero width, and both stay
// addressable items.
static const float TEST_SEGMENT_START[15] = {
    -0.9f, -0.8f, 0.0f, -0.5f, -0.4f, 0.0f, 0.1f, 0.1f, 0.0f, -0.3f, 0.5f, 0.0f, 0.2f, 0.8f, 0.0f,
};
static const float TEST_SEGMENT_END[15] = {
    0.9f, -0.8f, 0.0f, 0.5f, -0.2f, 0.0f, 0.1f, 0.1f, 0.0f, 0.3f, 0.5f, 0.0f, 0.7f, 0.9f, 0.0f,
};
static const DvzColor TEST_SEGMENT_COLORS[5] = {
    {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 128}, {0, 255, 255, 255}};
static const float TEST_SEGMENT_WIDTHS[5] = {1.0f, 2.0f, 3.0f, 0.0f, 9.0f};



/**
 * Create one figure holding the five authored test segments.
 *
 * @param scene the scene
 * @param out_visual output segment visual
 * @return the figure
 */
static DvzFigure* _test_segment_pulled_figure(DvzScene* scene, DvzVisual** out_visual)
{
    ANN(scene);
    ANN(out_visual);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_segment(scene, 0);
    ANN(visual);
    dvz_visual_set_data(visual, "position_start", TEST_SEGMENT_START, 5);
    dvz_visual_set_data(visual, "position_end", TEST_SEGMENT_END, 5);
    dvz_visual_set_data(visual, "color", TEST_SEGMENT_COLORS, 5);
    dvz_visual_set_data(visual, "stroke_width_px", TEST_SEGMENT_WIDTHS, 5);
    dvz_segment_set_caps(visual, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_SQUARE);
    dvz_panel_add_visual(panel, visual, NULL);
    *out_visual = visual;
    return figure;
}



/**
 * Verify pulled segment quads keep per-item identity, ranges and updates.
 *
 * Covers first/last items, a zero-length and a zero-width item, both shader formats, ranged and
 * replacement updates, and the unchanged public item-range policy. The expected rows are the
 * authored rows: one storage row per item in source order, never a per-corner replica. A ranged
 * update uploads only the payloads it changed; the GPU contents still match every authored row.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_segment_pulled_quads(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t window = DVZ_SCENE_STORAGE_WINDOW_ITEMS;

    // Both shader formats share the pulled layout and draw; each gets a fresh first frame.
    const DvzSceneShaderFormat formats[2] = {
        DVZ_SCENE_SHADER_FORMAT_GLSL, DVZ_SCENE_SHADER_FORMAT_WGSL};
    const char* prefixes[2] = {"_pipe_segmentg", "_pipe_segmentw"};
    for (uint32_t f = 0; f < 2; f++)
    {
        DvzScene* scene = dvz_scene();
        DvzVisual* visual = NULL;
        DvzFigure* figure = _test_segment_pulled_figure(scene, &visual);
        DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, formats[f]);
        ANN(stream);
        TestStrokePullStream facts = {0};
        TestStrokePullShadow shadow = {0};
        _test_stroke_pull_scan(stream, prefixes[f], &facts);
        AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
        AT(_test_stroke_pull_check_draws(&facts, 5, window, true) == 0);
        AT(_test_stroke_pull_check_rows(
               &shadow, TEST_SEGMENT_START, TEST_SEGMENT_END, TEST_SEGMENT_COLORS,
               TEST_SEGMENT_WIDTHS, 5, window) == 0);
        _test_stroke_pull_shadow_destroy(&shadow);
        _test_scene_stream_destroy(stream);
        // Caps stay material state, not geometry.
        AT(_visual_family_state(visual)->material_params.params[0] ==
           (float)DVZ_SEGMENT_CAP_ROUND);
        AT(_visual_family_state(visual)->material_params.params[1] ==
           (float)DVZ_SEGMENT_CAP_SQUARE);
        dvz_scene_destroy(scene);
    }

    DvzScene* scene = dvz_scene();
    DvzVisual* visual = NULL;
    DvzFigure* figure = _test_segment_pulled_figure(scene, &visual);
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    _test_scene_stream_destroy(stream);

    // A ranged update of the last item uploads its color and end rows only, in source order.
    float start[15] = {0};
    float end[15] = {0};
    DvzColor colors[5] = {0};
    float widths[5] = {0};
    dvz_memcpy(start, sizeof(start), TEST_SEGMENT_START, sizeof(start));
    dvz_memcpy(end, sizeof(end), TEST_SEGMENT_END, sizeof(end));
    dvz_memcpy(colors, sizeof(colors), TEST_SEGMENT_COLORS, sizeof(colors));
    dvz_memcpy(widths, sizeof(widths), TEST_SEGMENT_WIDTHS, sizeof(widths));
    DvzColor last_color = {10, 20, 30, 255};
    float last_end[3] = {-0.7f, 0.95f, 0.0f};
    AT(dvz_visual_set_data_range(visual, "color", 4, &last_color, 1) == DVZ_OK);
    AT(dvz_visual_set_data_range(visual, "position_end", 4, last_end, 1) == DVZ_OK);
    colors[4] = last_color;
    end[12] = last_end[0];
    end[13] = last_end[1];
    end[14] = last_end[2];
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == 2);
    AT(facts.writes[TEST_STROKE_PULL_COLOR] != NULL);
    AT(facts.writes[TEST_STROKE_PULL_END] != NULL);
    AT(_test_stroke_pull_check_draws(&facts, 5, window, false) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, 5, window) == 0);
    _test_scene_stream_destroy(stream);

    // A ranged update of the first item uploads its width row only.
    float first_width = 6.0f;
    AT(dvz_visual_set_data_range(visual, "stroke_width_px", 0, &first_width, 1) == DVZ_OK);
    widths[0] = first_width;
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == 1 && facts.writes[TEST_STROKE_PULL_WIDTH] != NULL);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, 5, window) == 0);
    _test_scene_stream_destroy(stream);

    // Replacement data with fewer items shrinks the draw and every row upload.
    float small_start[6] = {-0.5f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f};
    float small_end[6] = {0.5f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f};
    DvzColor small_colors[2] = {{1, 2, 3, 255}, {4, 5, 6, 255}};
    float small_widths[2] = {4.0f, 5.0f};
    DvzVisualDataUpdate shrink[4] = {
        {.attr_name = "position_start", .data = small_start, .item_count = 2},
        {.attr_name = "position_end", .data = small_end, .item_count = 2},
        {.attr_name = "color", .data = small_colors, .item_count = 2},
        {.attr_name = "stroke_width_px", .data = small_widths, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(visual, shrink, 4) == DVZ_OK);
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_GLSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentg", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.write_count == TEST_STROKE_PULL_PAYLOADS);
    AT(_test_stroke_pull_check_draws(&facts, 2, window, false) == 0);
    AT(_test_stroke_pull_check_rows(
           &shadow, small_start, small_end, small_colors, small_widths, 2, window) == 0);
    _test_scene_stream_destroy(stream);
    _test_stroke_pull_shadow_destroy(&shadow);
    AT(_visual_family_state(visual)->segment.gpu.item_count == 2);
    AT(_visual_family_state(visual)->segment.gpu.index_count == 2 * DVZ_SCENE_STORAGE_QUAD_INDICES);

    // Segment item ranges remain unsupported publicly, and the refusal leaves the draw intact.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_item_range(visual, 0, 1) != DVZ_OK);
    AT(!visual->has_item_range);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify the storage-pulled stroke-quad draw descriptor contract.
 *
 * The draw describes one storage window: four corners and six window-local indices per window
 * item, one instance, every offset zero. Item ranges, vertex buffers, a missing storage extent,
 * an invalid window size and stale per-item or instanced index counts are refused.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_pull_draw_desc(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    const uint64_t window = DVZ_SCENE_STORAGE_WINDOW_ITEMS;
    DvzSceneVisualDesc desc = {0};
    desc.kind = DVZ_SCENE_VISUAL_DESC_SEGMENT;
    desc.visual_type = DVZ_VISUAL_TYPE_SEGMENT;
    desc.vertex_count = 0x10001u;
    desc.instance_count = 1;
    desc.index_buffer_id = 7;
    desc.index_format = "uint32";
    desc.storage_input_count = DVZ_STROKE_PULL_INPUT_COUNT;
    for (uint32_t i = 0; i < DVZ_STROKE_PULL_INPUT_COUNT; i++)
    {
        desc.storage_buffer_ids[i] = 10 + i;
        desc.storage_strides[i] = i == 2 ? 4 : (i == 3 ? 4 : 12);
    }
    desc.storage_item_count = 0x10001u;
    desc.storage_window_items = (uint32_t)window;
    desc.index_count = 0x10001u * DVZ_SCENE_STORAGE_QUAD_INDICES;

    // Below one window: the window is the whole visual.
    DvzSceneVisualDrawDesc draw = {0};
    AT(_scene_visual_draw_desc(&desc, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    AT(draw.indexed);
    AT(draw.index_buffer_id == 7);
    AT(draw.index_count == 0x10001u * DVZ_SCENE_STORAGE_QUAD_INDICES);
    AT(draw.first_index == 0);
    AT(draw.base_vertex == 0);
    AT(draw.first_vertex == 0);
    AT(draw.vertex_count == 0x10001u * DVZ_SCENE_STORAGE_QUAD_CORNERS);
    AT(draw.first_instance == 0);
    AT(draw.instance_count == 1);

    // Above one window: the draw is one full window; its largest index stays 0xFFFFFF.
    desc.storage_item_count = (uint32_t)window + 1u;
    desc.vertex_count = desc.storage_item_count;
    desc.index_count = (uint32_t)(window * DVZ_SCENE_STORAGE_QUAD_INDICES);
    AT(_scene_visual_draw_desc(&desc, DVZ_SCENE_SHADER_FORMAT_WGSL, &draw));
    AT(draw.index_count == window * DVZ_SCENE_STORAGE_QUAD_INDICES);
    AT(draw.vertex_count == window * DVZ_SCENE_STORAGE_QUAD_CORNERS);
    AT(draw.vertex_count - 1u == DVZ_SCENE_STORAGE_MAX_INDEX_VALUE);
    AT(draw.instance_count == 1 && draw.first_instance == 0);

    // Straight vectors share the contract; curved vectors keep the path draw.
    desc.visual_type = DVZ_VISUAL_TYPE_VECTOR;
    AT(_scene_visual_draw_desc(&desc, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    AT(draw.index_count == window * DVZ_SCENE_STORAGE_QUAD_INDICES && draw.instance_count == 1);
    DvzSceneVisualDesc path_desc = {0};
    path_desc.kind = DVZ_SCENE_VISUAL_DESC_PATH;
    path_desc.visual_type = DVZ_VISUAL_TYPE_VECTOR;
    path_desc.vertex_count = 12;
    path_desc.instance_count = 1;
    path_desc.index_buffer_id = 7;
    path_desc.index_format = "uint32";
    path_desc.index_count = 18;
    AT(_scene_visual_draw_desc(&path_desc, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    AT(draw.index_count == 18 && draw.instance_count == 1 && draw.first_instance == 0);

    // Refusals: item range, vertex buffers, no storage, bad window, stale index counts, no index.
    desc.visual_type = DVZ_VISUAL_TYPE_SEGMENT;
    DvzSceneVisualDesc bad = desc;
    bad.has_item_range = true;
    bad.item_range_first = 0;
    bad.item_range_count = 1;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.vbuf_count = 1;
    bad.vbuf_ids[0] = 10;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.storage_input_count = 0;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.storage_item_count = 0;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.storage_window_items = (uint32_t)window + DVZ_SCENE_STORAGE_ITEM_GRANULE;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.storage_window_items = 100; // not a multiple of the granule
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.index_count = DVZ_SCENE_STORAGE_QUAD_INDICES; // former instanced quad
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.index_count = (uint32_t)((window + 1u) * DVZ_SCENE_STORAGE_QUAD_INDICES); // global list
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    bad = desc;
    bad.index_buffer_id = 0;
    AT(!_scene_visual_draw_desc(&bad, DVZ_SCENE_SHADER_FORMAT_GLSL, &draw));
    return 0;
}



/**
 * Verify straight vectors honour anchor and scale on pulled rows while curved vectors keep their
 * path payload.
 *
 * A parameter-only style change rebuilds both endpoint rows from the retained anchors.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_pulled_anchor_scale(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t window = DVZ_SCENE_STORAGE_WINDOW_ITEMS;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    AT(visual != NULL);

    float positions[9] = {-0.5f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, 0.3f, 0.1f};
    float vectors[9] = {0.2f, 0.0f, 0.0f, 0.0f, 0.1f, 0.0f, -0.1f, 0.2f, 0.0f};
    DvzColor colors[3] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
    float widths[3] = {2.0f, 3.0f, 4.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 3) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "vector", vectors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 3) == DVZ_OK);
    DvzVectorStyle style = dvz_vector_style();
    style.anchor = DVZ_VECTOR_ANCHOR_CENTER;
    style.scale = 2.0f;
    AT(dvz_vector_set_style(visual, &style) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);

    // Centre anchor, scale 2: start = p - v, end = p + v, computed independently here.
    float start[9] = {0};
    float end[9] = {0};
    for (uint32_t k = 0; k < 9; k++)
    {
        start[k] = positions[k] - vectors[k];
        end[k] = positions[k] + vectors[k];
    }
    DvzDrp2CommandStream* stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_WGSL);
    ANN(stream);
    TestStrokePullStream facts = {0};
    TestStrokePullShadow shadow = {0};
    _test_stroke_pull_scan(stream, "_pipe_segmentw", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(_test_stroke_pull_check_draws(&facts, 3, window, true) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, 3, window) == 0);
    _test_scene_stream_destroy(stream);

    // Head anchor, unit scale: start = p - v, end = p. No attribute changed.
    style.anchor = DVZ_VECTOR_ANCHOR_HEAD;
    style.scale = 1.0f;
    AT(dvz_vector_set_style(visual, &style) == DVZ_OK);
    for (uint32_t k = 0; k < 9; k++)
    {
        start[k] = positions[k] - vectors[k];
        end[k] = positions[k];
    }
    stream = _test_stroke_pull_emit(figure, DVZ_SCENE_SHADER_FORMAT_WGSL);
    ANN(stream);
    _test_stroke_pull_scan(stream, "_pipe_segmentw", &facts);
    AT(_test_stroke_pull_shadow_apply(&shadow, &facts));
    AT(facts.writes[TEST_STROKE_PULL_START] != NULL && facts.writes[TEST_STROKE_PULL_END] != NULL);
    AT(_test_stroke_pull_check_draws(&facts, 3, window, false) == 0);
    AT(_test_stroke_pull_check_rows(&shadow, start, end, colors, widths, 3, window) == 0);
    _test_scene_stream_destroy(stream);
    _test_stroke_pull_shadow_destroy(&shadow);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Return whether a path pipeline feeds the packed segment and neighbour widths.
 *
 * The path stages read the segment's own widths at location 5 (vec4) and the next segment's
 * widths at location 10 (vec2) from one binding of DVZ_PATH_VERTEX_WIDTH_FLOATS floats, as
 * tools/check_scene_shader_abi.py requires. Layout check only; rendering tests own coverage.
 *
 * @param cmd create-render-pipeline command
 * @return true when both width attributes share the packed width binding
 */
static bool _test_path_width_layout(const DvzDrp2Command* cmd)
{
    const uint32_t attr_count = cmd->u.create_render_pipeline.attr_count;
    int32_t own = -1;
    int32_t next = -1;
    for (uint32_t i = 0; i < attr_count && i < 16; i++)
    {
        if (cmd->u.create_render_pipeline.attr_locations[i] == 5)
            own = (int32_t)i;
        else if (cmd->u.create_render_pipeline.attr_locations[i] == 10)
            next = (int32_t)i;
    }
    if (own < 0 || next < 0)
        return false;
    const uint32_t binding = cmd->u.create_render_pipeline.attr_bindings[own];
    return attr_count <= 16 && cmd->u.create_render_pipeline.attr_bindings[next] == binding &&
           cmd->u.create_render_pipeline.binding_strides[binding] ==
               DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float) &&
           cmd->u.create_render_pipeline.attr_formats[own] == DVZ_FORMAT_R32G32B32A32_SFLOAT &&
           cmd->u.create_render_pipeline.attr_offsets[own] == 0 &&
           cmd->u.create_render_pipeline.attr_formats[next] == DVZ_FORMAT_R32G32_SFLOAT &&
           cmd->u.create_render_pipeline.attr_offsets[next] == 4 * sizeof(float);
}



/**
 * Verify curved vector visuals lower to the path stroke pipeline.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_curved_emit_glsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* visual = dvz_vector(scene, 0);
    AT(visual != NULL);

    vec3 positions[5] = {
        {-0.75f, -0.25f, 0.0f},
        {-0.35f,  0.25f, 0.0f},
        { 0.00f, -0.10f, 0.0f},
        { 0.35f,  0.35f, 0.0f},
        { 0.75f, -0.25f, 0.0f},
    };
    DvzColor colors[5] = {
        {255, 0, 0, 255},
        {255, 255, 0, 255},
        {0, 255, 255, 255},
        {0, 128, 255, 255},
        {255, 255, 255, 255},
    };
    float stroke_widths[5] = {3.0f, 6.0f, 9.0f, 5.0f, 2.0f};
    uint32_t subpaths[2] = {3, 2};

    AT(dvz_visual_set_data(visual, "position", positions, 5) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 5) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", stroke_widths, 5) == 0);
    AT(dvz_vector_set_subpaths(visual, 2, subpaths) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    AT(_visual_family_state(visual)->segment.gpu.vertex_count == 0);
    AT(_visual_family_state(visual)->segment.gpu.index_count == 0);
    AT(_visual_family_state(visual)->path.gpu.vertex_count == 0);
    AT(_visual_family_state(visual)->path.gpu.index_count == 0);
    AT(_visual_family_state(visual)->vector.subpath_count == 2);
    AT(_visual_family_state(visual)->vector.subpath_lengths != NULL);
    AT(_visual_family_state(visual)->vector.path_gpu.vertex_count == 12);
    AT(_visual_family_state(visual)->vector.path_gpu.index_count == 18);

    bool found_pipeline = false;
    bool found_set_index = false;
    bool found_draw_indexed = false;
    bool found_path_distance_buffer = false;
    uint32_t set_vertex_buffer_count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label != NULL && strstr(label, "_pipe_pathg") == label)
            {
                found_pipeline = true;
                AT(cmd->u.create_render_pipeline.binding_count == 8);
                AT(_test_path_width_layout(cmd));
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_CREATE_BUFFER)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_buffer.id);
            if (label != NULL && strstr(label, "path_distance") != NULL)
            {
                found_path_distance_buffer = true;
                AT(cmd->u.create_buffer.size == 12 * 9 * sizeof(float));
                AT((cmd->u.create_buffer.usage & DVZ_DRP2_BUFFER_USAGE_VERTEX) != 0);
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER)
            set_vertex_buffer_count++;
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_INDEX_BUFFER)
            found_set_index = strcmp(cmd->u.set_index_buffer.index_format, "uint32") == 0;
        else if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
            found_draw_indexed = cmd->u.draw_indexed.index_count == 18;
    }

    AT(found_pipeline);
    AT(found_path_distance_buffer);
    AT(found_set_index);
    AT(found_draw_indexed);
    AT(set_vertex_buffer_count == 8);
    AT(_stream_write_buffer_range_count(stream, 0, sizeof(DvzSceneMaterialParams)) >= 1);

    _test_scene_stream_destroy(stream);
    caps.shader_format_wgsl = true;
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    ANN(stream);
    AT(dvz_diagnostic_report_count(&report) == 0);
    bool found_wgsl_path_pipeline = false;
    bool found_wgsl_gap_shader = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE && _test_path_width_layout(cmd))
        {
            AT(cmd->u.create_render_pipeline.binding_count == 8);
            AT(cmd->u.create_render_pipeline.binding_strides[7] == 9 * sizeof(float));
            AT(cmd->u.create_render_pipeline.attr_bindings[8] == 7);
            AT(cmd->u.create_render_pipeline.attr_bindings[9] == 7);
            AT(cmd->u.create_render_pipeline.attr_offsets[8] == sizeof(float));
            AT(cmd->u.create_render_pipeline.attr_offsets[9] == 5 * sizeof(float));
            found_wgsl_path_pipeline = true;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE &&
            strcmp(cmd->u.create_shader_module.format, "wgsl") == 0 &&
            cmd->u.create_shader_module.code != NULL &&
            strstr(cmd->u.create_shader_module.code, "endpoint_delta") != NULL)
            found_wgsl_gap_shader = true;
    }
    AT(found_wgsl_path_pipeline);
    AT(found_wgsl_gap_shader);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Shader-module and pipeline facts collected from one WGSL stroke query stream.
 */
typedef struct
{
    uint32_t module_count;
    bool all_wgsl;
    bool any_include;
    const char* vertex_code;
    const char* fragment_code;
    bool found_gap_pipeline;
} TestStrokeQueryWgsl;



/**
 * Build one stroke-family item query plan and emit it as a WGSL r32uint stream.
 *
 * @param figure figure owner
 * @param panel queried panel
 * @param visual stroke visual with item queries enabled
 * @param plan output query plan, destroyed by the caller
 * @return the emitted stream, or NULL on failure
 */
static DvzDrp2CommandStream* _test_stroke_query_emit_wgsl(
    DvzFigure* figure, DvzPanel* panel, DvzVisual* visual, DvzSceneQueryPlan* plan)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_readback = true;
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    DvzPendingQueryRequest pending = {
        .panel = panel,
        .x = 32.0,
        .y = 32.0,
        .request =
            {DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1,
             .target = DVZ_SCENE_TARGET_ITEM},
    };
    const DvzSceneQueryFamilyOps* ops =
        _dvz_scene_query_family_ops_for_visual(panel, visual, &pending.request);
    if (ops == NULL || ops->build == NULL)
        return NULL;

    DvzSceneQueryBuildContext ctx = {
        .figure = figure,
        .panel = panel,
        .visual = visual,
        .executor = &figure->scene->query_executor,
        .pending = &pending,
        .caps = &caps,
        .profile = DVZ_QUERY_PROFILE_U32_R32,
    };
    if (!_scene_query_request_ndc(figure, panel, pending.x, pending.y, ctx.request_ndc) ||
        !ops->build(&ctx, plan) || plan->scratch.plan == NULL)
        return NULL;

    DvzFramePlanEmitter* emitter = dvz_frame_plan_emitter();
    if (emitter == NULL)
        return NULL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    cfg.target_width = plan->target_width;
    cfg.target_height = plan->target_height;
    cfg.color_target_format = DVZ_FORMAT_R32_UINT;
    DvzDrp2CommandStream* stream =
        dvz_frame_plan_emitter_emit_drp2(emitter, plan->scratch.plan, &caps, &report, &cfg);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        log_warn("stroke wgsl query diagnostic: %s", dvz_diagnostic_report_get(&report, i));
    uint32_t diagnostics = dvz_diagnostic_report_count(&report);
    dvz_frame_plan_emitter_destroy(emitter);
    if (diagnostics != 0)
    {
        _test_scene_stream_destroy(stream);
        return NULL;
    }
    return stream;
}



/**
 * Collect WGSL shader modules and the path endpoint-data pipeline layout from one stream.
 *
 * @param stream emitted query stream
 * @param family builtin shader family marker, such as "scene.path query_u32"
 * @param out collected facts
 */
static void _test_stroke_query_scan(
    const DvzDrp2CommandStream* stream, const char* family, TestStrokeQueryWgsl* out)
{
    char vertex_marker[64] = {0};
    char fragment_marker[64] = {0};
    dvz_snprintf(vertex_marker, sizeof(vertex_marker), "%s vertex", family);
    dvz_snprintf(fragment_marker, sizeof(fragment_marker), "%s fragment", family);
    *out = (TestStrokeQueryWgsl){.all_wgsl = true};
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE && _test_path_width_layout(cmd) &&
            cmd->u.create_render_pipeline.binding_count == 8 &&
            cmd->u.create_render_pipeline.binding_strides[7] == 9 * sizeof(float) &&
            cmd->u.create_render_pipeline.attr_bindings[8] == 7 &&
            cmd->u.create_render_pipeline.attr_bindings[9] == 7 &&
            cmd->u.create_render_pipeline.attr_offsets[8] == sizeof(float) &&
            cmd->u.create_render_pipeline.attr_offsets[9] == 5 * sizeof(float) &&
            cmd->u.create_render_pipeline.attr_formats[4] == DVZ_FORMAT_R32_UINT)
            out->found_gap_pipeline = true;
        if (cmd->type != DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE)
            continue;
        const char* code = cmd->u.create_shader_module.code;
        out->module_count++;
        out->all_wgsl = out->all_wgsl && code != NULL &&
                        strcmp(cmd->u.create_shader_module.format, "wgsl") == 0;
        if (code == NULL)
            continue;
        out->any_include = out->any_include || strstr(code, "#include") != NULL;
        if (strstr(code, vertex_marker) != NULL)
            out->vertex_code = code;
        if (strstr(code, fragment_marker) != NULL)
            out->fragment_code = code;
    }
}



/**
 * Verify path and segment item queries emit complete WGSL stages with endpoint gaps wired.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_stroke_query_emit_wgsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});

    DvzVisual* path = dvz_path(scene, 0);
    AT(path != NULL);
    vec3 path_position[3] = {{-0.8f, 0.0f, 0.0f}, {0.0f, 0.2f, 0.0f}, {0.8f, 0.0f, 0.0f}};
    DvzColor colors[3] = {{255, 64, 32, 255}, {255, 64, 32, 255}, {255, 64, 32, 255}};
    float path_width[3] = {8.0f, 8.0f, 8.0f};
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(path, "position", path_position, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", path_width, 3) == DVZ_OK);
    AT(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 6.0f, 4.0f) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzVisual* segment = dvz_segment(scene, 0);
    AT(segment != NULL);
    vec3 start[1] = {{-0.6f, -0.4f, 0.0f}};
    vec3 end[1] = {{0.6f, -0.4f, 0.0f}};
    float segment_width[1] = {6.0f};
    dvz_visual_set_query_capabilities(segment, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(segment, "position_start", start, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "position_end", end, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "color", colors, 1) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "line_width", segment_width, 1) == DVZ_OK);
    AT(dvz_segment_set_caps(segment, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);

    // Path: the query must feed the gap radii to the WGSL stages, which must consume them.
    DvzSceneQueryPlan path_plan = {0};
    DvzDrp2CommandStream* stream = _test_stroke_query_emit_wgsl(figure, panel, path, &path_plan);
    ANN(stream);
    AT(path_plan.format == DVZ_FORMAT_R32_UINT);
    ANN(path_plan.scratch.query_path_distance);
    AC(path_plan.scratch.query_path_distance[4], 6.0f, 1e-6);
    AC(path_plan.scratch.query_path_distance[8], 4.0f, 1e-6);
    TestStrokeQueryWgsl facts = {0};
    _test_stroke_query_scan(stream, "scene.path query_u32", &facts);
    AT(facts.module_count >= 2);
    AT(facts.all_wgsl);
    AT(!facts.any_include);
    AT(facts.found_gap_pipeline);
    ANN(facts.vertex_code);
    ANN(facts.fragment_code);
    AT(strstr(facts.vertex_code, "@location(8) endpoint_start: vec4f") != NULL);
    AT(strstr(facts.vertex_code, "@location(9) endpoint_end: vec4f") != NULL);
    AT(strstr(facts.vertex_code, "dvz_path_endpoint_delta(pixel, input.endpoint_start)") != NULL);
    AT(strstr(facts.vertex_code, "fn dvz_stroke_clip_to_view") != NULL);
    AT(strstr(facts.fragment_code, "@location(8) @interpolate(linear) gap_start: vec3f") != NULL);
    AT(strstr(facts.fragment_code, "@location(9) @interpolate(linear) gap_end: vec3f") != NULL);
    AT(strstr(
           facts.fragment_code,
           "dvz_path_endpoint_coverage(input.gap_start, input.gap_end)") != NULL);
    AT(strstr(facts.fragment_code, "-> @location(0) u32") != NULL);
    _test_scene_stream_destroy(stream);
    _scene_query_scratch_destroy(&path_plan.scratch);

    // Segment: both stages are WGSL and write the r32uint identity.
    DvzSceneQueryPlan segment_plan = {0};
    stream = _test_stroke_query_emit_wgsl(figure, panel, segment, &segment_plan);
    ANN(stream);
    AT(segment_plan.format == DVZ_FORMAT_R32_UINT);
    _test_stroke_query_scan(stream, "scene.segment query_u32", &facts);
    AT(facts.module_count >= 2);
    AT(facts.all_wgsl);
    AT(!facts.any_include);
    ANN(facts.vertex_code);
    ANN(facts.fragment_code);
    AT(strstr(facts.vertex_code, "@group(1) @binding(7) var<storage, read> segment_id_rows") != NULL);
    AT(strstr(facts.vertex_code, "fn dvz_stroke_clip_to_view") != NULL);
    AT(strstr(facts.fragment_code, "dvz_stroke_cap_alpha(") != NULL);
    AT(strstr(facts.fragment_code, "-> @location(0) u32") != NULL);
    _test_scene_stream_destroy(stream);
    _scene_query_scratch_destroy(&segment_plan.scratch);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify segment item queries pull one identity row per item through storage windows.
 *
 * The query IDs are the one-based authored rows, so the first, middle and last items decode to
 * item IDs 0, 1 and 2. An item whose color alpha is zero draws nothing in rendering, so its ID is
 * zero and it never covers another identity. Identity-pass tokens are assigned per item,
 * including above the 31st bit, and skip zero IDs.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_segment_query_pulled_rows(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* segment = dvz_segment(scene, 0);
    AT(segment != NULL);
    float start[9] = {-0.6f, -0.5f, 0.0f, -0.6f, 0.0f, 0.0f, -0.6f, 0.5f, 0.0f};
    float end[9] = {0.6f, -0.5f, 0.0f, 0.6f, 0.0f, 0.0f, 0.6f, 0.5f, 0.0f};
    DvzColor colors[3] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
    float widths[3] = {3.0f, 6.0f, 9.0f};
    dvz_visual_set_query_capabilities(segment, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(segment, "position_start", start, 3) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "position_end", end, 3) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "color", colors, 3) == DVZ_OK);
    AT(dvz_visual_set_data(segment, "line_width", widths, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);

    DvzSceneQueryPlan plan = {0};
    DvzDrp2CommandStream* stream = _test_stroke_query_emit_wgsl(figure, panel, segment, &plan);
    ANN(stream);
    ANN(plan.scratch.query_ids);
    ANN(plan.scratch.query_indices);
    // The window-local index list of three items.
    const uint32_t quad[DVZ_SCENE_STORAGE_QUAD_INDICES] = {0, 1, 2, 0, 2, 3};
    for (uint32_t j = 0; j < 3; j++)
        for (uint32_t k = 0; k < DVZ_SCENE_STORAGE_QUAD_INDICES; k++)
            AT(plan.scratch.query_indices[DVZ_SCENE_STORAGE_QUAD_INDICES * j + k] ==
               4u * j + quad[k]);
    for (uint32_t i = 0; i < 3; i++)
    {
        AT(plan.scratch.query_ids[i] == i + 1u);
        AC(plan.scratch.query_line_width[i], widths[i], 1e-6f);
        for (uint32_t k = 0; k < 3; k++)
        {
            AC(plan.scratch.query_position_start[3 * i + k], start[3 * i + k], 1e-6f);
            AC(plan.scratch.query_position_end[3 * i + k], end[3 * i + k], 1e-6f);
        }
    }

    uint32_t query_pipelines = 0;
    uint32_t draws = 0;
    uint32_t vertex_buffers = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label != NULL && strstr(label, "_pipe_segment") == label &&
                strstr(label, "_query_u32") != NULL)
            {
                query_pipelines++;
                AT(_test_stroke_pull_layout(cmd));
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            draws++;
            AT(cmd->u.draw_indexed.index_count == 3 * DVZ_SCENE_STORAGE_QUAD_INDICES);
            AT(cmd->u.draw_indexed.instance_count == 1);
            AT(cmd->u.draw_indexed.first_instance == 0);
            AT(cmd->u.draw_indexed.first_index == 0);
            AT(cmd->u.draw_indexed.base_vertex == 0);
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER)
            vertex_buffers++;
    }
    AT(query_pipelines == 1);
    AT(draws == 1);
    AT(vertex_buffers == 0);
    _test_scene_stream_destroy(stream);

    // Identity-pass tokens are one per item row and keep high bits.
    uint32_t ids[3] = {0};
    dvz_memcpy(ids, sizeof(ids), plan.scratch.query_ids, sizeof(ids));
    DvzSceneQueryIdentity identity = {0};
    identity.token_base = 0xFFFFFFF0u;
    DvzSceneQueryBuildContext ctx = {.figure = figure, .panel = panel, .visual = segment};
    ctx.identity = &identity;
    AT(_dvz_scene_query_encode_ids(&ctx, ids, 3));
    AT(identity.token_count == 3);
    AT(ids[0] == 0xFFFFFFF0u && ids[1] == 0xFFFFFFF1u && ids[2] == 0xFFFFFFF2u);
    _scene_query_scratch_destroy(&plan.scratch);

    // A fully transparent middle item keeps no identity; its neighbours keep theirs.
    DvzColor hidden = {0, 255, 0, 0};
    AT(dvz_visual_set_data_range(segment, "color", 1, &hidden, 1) == DVZ_OK);
    DvzSceneQueryPlan hidden_plan = {0};
    stream = _test_stroke_query_emit_wgsl(figure, panel, segment, &hidden_plan);
    ANN(stream);
    _test_scene_stream_destroy(stream);
    ANN(hidden_plan.scratch.query_ids);
    AT(hidden_plan.scratch.query_ids[0] == 1u);
    AT(hidden_plan.scratch.query_ids[1] == 0u);
    AT(hidden_plan.scratch.query_ids[2] == 3u);
    dvz_memcpy(ids, sizeof(ids), hidden_plan.scratch.query_ids, sizeof(ids));
    identity = (DvzSceneQueryIdentity){0};
    identity.token_base = 0xFFFFFFF0u;
    AT(_dvz_scene_query_encode_ids(&ctx, ids, 3));
    AT(ids[0] == 0xFFFFFFF0u && ids[1] == 0u && ids[2] == 0xFFFFFFF2u);
    _scene_query_scratch_destroy(&hidden_plan.scratch);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify the scene point visual backend lowering decision.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_point_like_lowering_policy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScenePointLikeLoweringDesc lowering = {0};
    AT(_scene_point_like_lowering_desc(
        DVZ_SCENE_POINT_LIKE_POINT, DVZ_SCENE_SHADER_FORMAT_GLSL, 3, &lowering));
    AT(lowering.kind == DVZ_SCENE_POINT_LIKE_POINT);
    AT(lowering.lowering == DVZ_SCENE_POINT_LIKE_LOWERING_NATIVE_POINTS);
    AT(lowering.topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST);
    AT(lowering.vertex_step_mode == DVZ_DRP2_VERTEX_STEP_MODE_VERTEX);
    AT(lowering.draw_vertex_count == 3);
    AT(lowering.draw_instance_count == 1);

    AT(_scene_point_like_lowering_desc(
        DVZ_SCENE_POINT_LIKE_PIXEL, DVZ_SCENE_SHADER_FORMAT_WGSL, 3, &lowering));
    AT(lowering.kind == DVZ_SCENE_POINT_LIKE_PIXEL);
    AT(lowering.lowering == DVZ_SCENE_POINT_LIKE_LOWERING_INSTANCED_QUADS);
    AT(lowering.topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AT(lowering.vertex_step_mode == DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
    AT(lowering.draw_vertex_count == 6);
    AT(lowering.draw_instance_count == 3);

    // Spheres lower to quads on GLSL too: a native point sprite is clamped by
    // pointSizeRange and clipped by its centre vertex, which crops large spheres.
    AT(_scene_point_like_lowering_desc(
        DVZ_SCENE_POINT_LIKE_SPHERE, DVZ_SCENE_SHADER_FORMAT_GLSL, 3, &lowering));
    AT(lowering.kind == DVZ_SCENE_POINT_LIKE_SPHERE);
    AT(lowering.lowering == DVZ_SCENE_POINT_LIKE_LOWERING_INSTANCED_QUADS);
    AT(lowering.topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AT(lowering.vertex_step_mode == DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
    AT(lowering.draw_vertex_count == 6);
    AT(lowering.draw_instance_count == 3);

    return 0;
}



/**
 * Verify retained splat visual attributes and value validation.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_splat_api_and_attrs(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* visual = dvz_splat(scene, 0);
    ANN(visual);

    AT(visual->type == DVZ_VISUAL_TYPE_SPLAT);
    AT(visual->alpha_mode == DVZ_ALPHA_BLENDED);
    AT(visual->depth_test_enabled);

    vec3 positions[2] = {{-0.25f, 0.0f, 0.0f}, {+0.25f, 0.0f, 0.0f}};
    DvzColor colors[2] = {{255, 0, 0, 128}, {0, 255, 0, 192}};
    vec2 sigma[2] = {{4.0f, 8.0f}, {6.0f, 3.0f}};
    float angles[2] = {0.0f, 0.5f};
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 2},
        {.attr_name = "color", .data = colors, .item_count = 2},
        {.attr_name = "sigma", .data = sigma, .item_count = 2},
        {.attr_name = "angle", .data = angles, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(visual, updates, 4) == 0);

    DvzVisualDataView view = {0};
    AT(dvz_visual_data(visual, "sigma", &view) == 0);
    AT(view.item_count == 2);
    AT(view.item_size == 2 * sizeof(float));
    AT(dvz_visual_data(visual, "angle", &view) == 0);
    AT(view.item_count == 2);
    AT(view.item_size == sizeof(float));

    vec2 bad_sigma[2] = {{4.0f, 0.0f}, {6.0f, 3.0f}};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_data(visual, "sigma", bad_sigma, 2) == -1);
    float bad_angles[2] = {0.0f, NAN};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_data(visual, "angle", bad_angles, 2) == -1);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify splat visuals lower to instanced Gaussian screen-space quads.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_splat_emit_instanced_quads(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    vec3 positions[3] = {
        {-0.5f, -0.4f, 0.0f},
        { 0.0f,  0.4f, 0.0f},
        { 0.5f, -0.4f, 0.0f},
    };
    DvzColor colors[3] = {{255, 0, 0, 192}, {0, 180, 255, 192}, {255, 255, 255, 192}};
    vec2 sigma[3] = {{5.0f, 5.0f}, {8.0f, 4.0f}, {3.0f, 9.0f}};
    float angles[3] = {0.0f, 0.6f, -0.4f};

    for (uint32_t pass = 0; pass < 2; pass++)
    {
        bool wgsl = pass == 1;
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        DvzVisual* visual = dvz_splat(scene, 0);
        AT(visual != NULL);

        AT(dvz_visual_set_data(visual, "position", positions, 3) == 0);
        AT(dvz_visual_set_data(visual, "color", colors, 3) == 0);
        AT(dvz_visual_set_data(visual, "sigma", sigma, 3) == 0);
        AT(dvz_visual_set_data(visual, "angle", angles, 3) == 0);
        AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.supports_color_blending = true;
        if (wgsl)
        {
            caps.shader_format_wgsl = true;
            caps.shader_format_glsl = false;
            caps.max_vertex_buffers = 16;
            caps.max_bind_groups = 4;
            caps.max_buffer_size = 256 * 1024 * 1024;
        }

        DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
        emit_cfg.shader_format =
            wgsl ? DVZ_SCENE_SHADER_FORMAT_WGSL : DVZ_SCENE_SHADER_FORMAT_GLSL;

        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        ANN(stream);

        bool found_pipeline = false;
        bool found_draw = false;
        bool found_sigma_buffer = false;
        bool found_angle_buffer = false;
        const uint32_t count = dvz_drp2_stream_count(stream);
        for (uint32_t i = 0; i < count; i++)
        {
            const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
            ANN(command);
            if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
            {
                if (command->u.create_render_pipeline.binding_count != 4)
                    continue;
                found_pipeline = true;
                AT(command->u.create_render_pipeline.topology ==
                   DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                AT(command->u.create_render_pipeline.binding_count == 4);
                AT(command->u.create_render_pipeline.binding_strides[0] == 3 * sizeof(float));
                AT(command->u.create_render_pipeline.binding_strides[1] == 4 * sizeof(uint8_t));
                AT(command->u.create_render_pipeline.binding_strides[2] == 2 * sizeof(float));
                AT(command->u.create_render_pipeline.binding_strides[3] == sizeof(float));
                AT(command->u.create_render_pipeline.binding_step_modes[0] ==
                   DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
                AT(command->u.create_render_pipeline.binding_step_modes[1] ==
                   DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
                AT(command->u.create_render_pipeline.binding_step_modes[2] ==
                   DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
                AT(command->u.create_render_pipeline.binding_step_modes[3] ==
                   DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE);
            }
            else if (command->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER &&
                     command->u.set_vertex_buffer.slot == 2)
            {
                found_sigma_buffer = true;
            }
            else if (command->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER &&
                     command->u.set_vertex_buffer.slot == 3)
            {
                found_angle_buffer = true;
            }
            else if (command->type == DVZ_DRP2_COMMAND_DRAW)
            {
                found_draw = found_draw ||
                             (command->u.draw.vertex_count == 6 &&
                              command->u.draw.instance_count == 3);
            }
        }
        AT(found_pipeline);
        AT(found_sigma_buffer);
        AT(found_angle_buffer);
        AT(found_draw);

        char* json = dvz_drp2_stream_json(stream, wgsl ? "scene_splat_wgsl" : "scene_splat_glsl");
        ANN(json);
        if (wgsl)
            AT(strstr(json, "\"format\": \"wgsl\"") != NULL);
        AT(strstr(json, "\"topology\": \"triangle-list\"") != NULL);
        AT(strstr(json, "\"step_mode\": \"instance\"") != NULL);
        AT(strstr(json, "\"vertex_count\": 6") != NULL);
        AT(strstr(json, "\"instance_count\": 3") != NULL);
        dvz_drp2_stream_json_destroy(json);

        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }

    return 0;
}



/**
 * Verify GLSL point visuals keep native point-list draw semantics.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_point_emit_glsl_native_points(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    vec3 positions[3] = {
        {-0.5f, -0.4f, 0.0f},
        { 0.0f,  0.4f, 0.0f},
        { 0.5f, -0.4f, 0.0f},
    };
    DvzColor colors[3] = {{255, 0, 0, 255}, {0, 180, 255, 255}, {255, 255, 255, 255}};
    float sizes[3] = {8.0f, 14.0f, 20.0f};

    AT(dvz_visual_set_data(visual, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 3) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();

    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_pipeline = false;
    bool found_draw = false;
    const uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        ANN(command);
        if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            found_pipeline = true;
            AT(command->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST);
            AT(command->u.create_render_pipeline.binding_count == 3);
            AT(command->u.create_render_pipeline.binding_step_modes[0] ==
               DVZ_DRP2_VERTEX_STEP_MODE_VERTEX);
            AT(command->u.create_render_pipeline.binding_step_modes[1] ==
               DVZ_DRP2_VERTEX_STEP_MODE_VERTEX);
            AT(command->u.create_render_pipeline.binding_step_modes[2] ==
               DVZ_DRP2_VERTEX_STEP_MODE_VERTEX);
        }
        else if (command->type == DVZ_DRP2_COMMAND_DRAW)
        {
            found_draw = true;
            AT(command->u.draw.vertex_count == 3);
            AT(command->u.draw.instance_count == 1);
        }
    }
    AT(found_pipeline);
    AT(found_draw);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify styled point visuals select the circular stroke shader and material bind group.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_point_style_emits_glsl_and_wgsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    vec3 positions[2] = {{-0.25f, 0.0f, 0.0f}, {+0.25f, 0.0f, 0.0f}};
    DvzColor colors[2] = {{255, 80, 40, 255}, {80, 160, 255, 255}};
    float sizes[2] = {18.0f, 22.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 2) == 0);
    AT(dvz_point_set_style(
           visual,
           &(DvzPointStyleDesc){DVZ_STRUCT_INIT_FIELDS(DvzPointStyleDesc),
               .edge_color = {0, 0, 0, 255},
               .stroke_width_px = 3.0f,
               .aspect = DVZ_SHAPE_ASPECT_OUTLINE,
           }) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    DvzDrp2CommandStream* glsl_stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(glsl_stream);
    AT(_stream_has_render_pipeline_label_part(
        glsl_stream, "_pipe_point_styleg_coverage_blend_depth"));

    bool found_material_bg = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(glsl_stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(glsl_stream, i);
        ANN(command);
        if (command->type == DVZ_DRP2_COMMAND_SET_BIND_GROUP)
            found_material_bg = found_material_bg || command->u.set_bind_group.slot == 1;
    }
    AT(found_material_bg);
    _test_scene_stream_destroy(glsl_stream);

    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    caps.max_vertex_buffers = 16;
    caps.max_bind_groups = 4;
    caps.max_buffer_size = 256 * 1024 * 1024;
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* wgsl_stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(wgsl_stream);
    AT(_stream_has_render_pipeline_label_part(
        wgsl_stream, "_pipe_point_stylew_coverage_blend_depth"));
    char* json = dvz_drp2_stream_json(wgsl_stream, "scene_point_style_wgsl_from_c");
    ANN(json);
    AT(strstr(json, "\"format\": \"wgsl\"") != NULL);
    AT(strstr(json, "line_width") != NULL);
    AT(strstr(json, "line_width > 0.0") != NULL);
    dvz_drp2_stream_json_destroy(json);
    _test_scene_stream_destroy(wgsl_stream);
    dvz_scene_destroy(scene);
    return 0;
}


int test_scene_point_filled_no_stroke_uses_fill_shader(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 80, 40, 255}};
    float diameter_px[1] = {24.0f};
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", color, 1) == 0);
    AT(dvz_visual_set_data(visual, "diameter_px", diameter_px, 1) == 0);

    DvzPointStyleDesc style = dvz_point_style_desc();
    style.stroke_width_px = 0.0f;
    style.aspect = DVZ_SHAPE_ASPECT_FILLED;
    AT(dvz_point_set_style(visual, &style) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    AT(_stream_has_render_pipeline_label_part(stream, "_pipe_pointg_coverage_blend_depth"));
    AT(!_stream_has_render_pipeline_label_part(stream, "_pipe_point_styleg_coverage_blend_depth"));

    bool found_material_bg = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        ANN(command);
        if (command->type == DVZ_DRP2_COMMAND_SET_BIND_GROUP)
            found_material_bg = found_material_bg || command->u.set_bind_group.slot == 1;
    }
    AT(found_material_bg);
    bool found_identity = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size == sizeof(DvzSceneMaterialParams))
        {
            const DvzSceneMaterialParams* params = cmd->u.write_buffer.data_raw;
            AT(params != NULL && params->point_size_scale[0] == 1.0f);
            found_identity = true;
        }
    }
    AT(found_identity);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify marker dense attributes, style validation, and GLSL pipeline emission.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_marker_api_and_emit_glsl(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_marker(scene, 0);
    AT(visual != NULL);
    AT(visual->type == DVZ_VISUAL_TYPE_MARKER);
    AT(DVZ_MARKER_SHAPE_ROUNDED_RECT == 20);
    AT(DVZ_MARKER_SHAPE_THIN_DIAMOND == 21);
    AT(dvz_marker_opaque_inset_supported(DVZ_MARKER_SHAPE_DISC));
    AT(!dvz_marker_opaque_inset_supported(DVZ_MARKER_SHAPE_DIAMOND));
    AT(!dvz_marker_opaque_inset_supported((DvzMarkerShape)UINT32_MAX));
    AT(dvz_symbol_builtin_supported(DVZ_SYMBOL_DISC));
    AT(dvz_symbol_builtin_supported(DVZ_SYMBOL_THIN_DIAMOND));
    AT(!dvz_symbol_builtin_supported((DvzSymbolBuiltin)DVZ_SYMBOL_ID_INVALID));
    AT((uint32_t)DVZ_SYMBOL_ROUNDED_RECT == (uint32_t)DVZ_MARKER_SHAPE_ROUNDED_RECT);

    DvzSymbolSet* symbol_set = dvz_symbol_set(scene, 0);
    AT(symbol_set != NULL);
    AT(dvz_marker_set_symbols(visual, symbol_set) == 0);
    uint8_t bitmap_rgba[2 * 2 * 4] = {
        255, 0, 0, 255,
        0, 255, 0, 255,
        0, 0, 255, 255,
        255, 255, 255, 255,
    };
    uint8_t sdf[2 * 2] = {0, 96, 160, 255};
    uint8_t msdf[2 * 2 * 3] = {
        0, 0, 0,
        96, 96, 96,
        160, 160, 160,
        255, 255, 255,
    };
    DvzSymbolImageDesc symbol_desc = dvz_symbol_image_desc();
    symbol_desc.distance_range_px = 4.0f;
    const DvzSymbolId bitmap_symbol =
        dvz_symbol_bitmap(symbol_set, "bitmap", bitmap_rgba, 2, 2, NULL);
    const DvzSymbolId sdf_symbol = dvz_symbol_sdf(symbol_set, "sdf", sdf, 2, 2, &symbol_desc);
    const DvzSymbolId msdf_symbol = dvz_symbol_msdf(symbol_set, "msdf", msdf, 2, 2, &symbol_desc);
    AT(bitmap_symbol != DVZ_SYMBOL_ID_INVALID);
    AT(bitmap_symbol > (DvzSymbolId)DVZ_SYMBOL_THIN_DIAMOND);
    AT(dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_THIN_DIAMOND) == 21u);
    AT(sdf_symbol == bitmap_symbol + 1);
    AT(msdf_symbol == sdf_symbol + 1);
    AT(symbol_set->source_count == 3);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP].width == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP].height == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP].channels == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_BITMAP].data[20] == 255);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_SDF].width == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_SDF].height == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_SDF].channels == 1);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_SDF].data[9] == 160);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_MSDF].width == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_MSDF].height == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_MSDF].channels == 4);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_MSDF].data[36] == 160);
    AT(symbol_set->atlas_pages[DVZ_SYMBOL_SOURCE_MSDF].data[43] == 255);

    vec3 positions[5] = {
        {-0.50f, 0.0f, 0.0f},
        {-0.25f, 0.0f, 0.0f},
        {0.00f, 0.0f, 0.0f},
        {+0.25f, 0.0f, 0.0f},
        {+0.50f, 0.0f, 0.0f},
    };
    DvzColor colors[5] = {
        {255, 80, 40, 255},
        {80, 255, 120, 255},
        {80, 120, 255, 255},
        {255, 210, 64, 255},
        {210, 96, 255, 255},
    };
    float sizes[5] = {18.0f, 22.0f, 26.0f, 30.0f, 34.0f};
    float angles[5] = {0.0f, 0.25f, 0.5f, 0.0f, 0.75f};
    DvzSymbolId symbols[5] = {
        dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_DISC),
        dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_DIAMOND),
        dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_ARROW),
        dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_HEART),
        dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_THIN_DIAMOND),
    };
    for (uint32_t i = 0; i < 5; i++)
        AT(symbols[i] != DVZ_SYMBOL_ID_INVALID);
    AT(dvz_visual_set_data(visual, "position", positions, 5) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 5) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 5) == 0);
    AT(dvz_visual_set_data(visual, "angle", angles, 5) == 0);
    AT(dvz_visual_set_data(visual, "symbol", symbols, 5) == 0);
    AT(visual->attr_count == 5);
    const int shape_idx = _attr_index(visual, "shape");
    AT(shape_idx >= 0);
    const uint32_t* stored_symbols = (const uint32_t*)visual->attrs[shape_idx].data;
    ANN(stored_symbols);
    AT(stored_symbols[2] == DVZ_SYMBOL_ARROW);
    AT(stored_symbols[4] == DVZ_MARKER_SHAPE_THIN_DIAMOND);
    AT(dvz_symbol_builtin(symbol_set, DVZ_SYMBOL_ROUNDED_RECT) == 20u);
    uint32_t unavailable_symbols[5] = {
        DVZ_SYMBOL_RING,
        DVZ_SYMBOL_RING,
        DVZ_SYMBOL_RING,
        DVZ_SYMBOL_RING,
        DVZ_SYMBOL_RING,
    };
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_visual_set_data(visual, "symbol", unavailable_symbols, 5) == -1);
    unavailable_symbols[0] = bitmap_symbol;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_visual_set_data(visual, "symbol", unavailable_symbols, 5) == -1);
    AT(dvz_marker_set_symbol(visual, DVZ_SYMBOL_RING) == 0);
    stored_symbols = (const uint32_t*)visual->attrs[shape_idx].data;
    ANN(stored_symbols);
    AT(stored_symbols[0] == DVZ_SYMBOL_RING);
    AT(dvz_marker_set_style(
           visual,
           &(DvzMarkerStyle){DVZ_STRUCT_INIT_FIELDS(DvzMarkerStyle),
               .edge_color = {0, 0, 0, 255},
               .stroke_width_px = 2.0f,
               .aspect = DVZ_SHAPE_ASPECT_OUTLINE,
           }) == 0);
    tst_log_capture_begin(suite);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_visual_set_data(visual, "symbol", symbols, 2) == -1);
    AT(_captured_log_contains(suite, "item_count"));
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzVisual* bitmap_visual = dvz_marker(scene, 0);
    AT(bitmap_visual != NULL);
    AT(dvz_marker_set_symbols(bitmap_visual, symbol_set) == 0);
    vec3 bitmap_positions[2] = {{-0.30f, -0.35f, 0.0f}, {+0.30f, -0.35f, 0.0f}};
    DvzColor bitmap_colors[2] = {{255, 255, 255, 255}, {128, 255, 255, 200}};
    float bitmap_sizes[2] = {20.0f, 28.0f};
    float bitmap_angles[2] = {0.0f, 0.5f};
    DvzSymbolId bitmap_symbols[2] = {bitmap_symbol, bitmap_symbol};
    AT(dvz_visual_set_data(bitmap_visual, "position", bitmap_positions, 2) == 0);
    AT(dvz_visual_set_data(bitmap_visual, "color", bitmap_colors, 2) == 0);
    AT(dvz_visual_set_data(bitmap_visual, "size", bitmap_sizes, 2) == 0);
    AT(dvz_visual_set_data(bitmap_visual, "angle", bitmap_angles, 2) == 0);
    AT(dvz_visual_set_data(bitmap_visual, "symbol", bitmap_symbols, 2) == 0);
    const int tex_rect_idx = _attr_index(bitmap_visual, "tex_rect");
    AT(tex_rect_idx >= 0);
    const float* stored_tex_rects = (const float*)bitmap_visual->attrs[tex_rect_idx].data;
    ANN(stored_tex_rects);
    AT(bitmap_visual->attrs[tex_rect_idx].item_count == 2);
    AC(stored_tex_rects[0], 0.375, 1e-6);
    AC(stored_tex_rects[1], 0.375, 1e-6);
    AC(stored_tex_rects[2], 0.625, 1e-6);
    AC(stored_tex_rects[3], 0.625, 1e-6);
    AC(stored_tex_rects[4], 0.375, 1e-6);
    AC(stored_tex_rects[5], 0.375, 1e-6);
    AC(stored_tex_rects[6], 0.625, 1e-6);
    AC(stored_tex_rects[7], 0.625, 1e-6);
    AT(dvz_panel_add_visual(panel, bitmap_visual, NULL) == 0);

    DvzVisual* sdf_visual = dvz_marker(scene, 0);
    AT(sdf_visual != NULL);
    AT(dvz_marker_set_symbols(sdf_visual, symbol_set) == 0);
    vec3 sdf_positions[2] = {{-0.30f, +0.35f, 0.0f}, {+0.30f, +0.35f, 0.0f}};
    DvzColor sdf_colors[2] = {{255, 255, 255, 255}, {255, 128, 255, 200}};
    float sdf_sizes[2] = {20.0f, 28.0f};
    float sdf_angles[2] = {0.0f, 0.25f};
    DvzSymbolId sdf_symbols[2] = {sdf_symbol, sdf_symbol};
    AT(dvz_visual_set_data(sdf_visual, "position", sdf_positions, 2) == 0);
    AT(dvz_visual_set_data(sdf_visual, "color", sdf_colors, 2) == 0);
    AT(dvz_visual_set_data(sdf_visual, "size", sdf_sizes, 2) == 0);
    AT(dvz_visual_set_data(sdf_visual, "angle", sdf_angles, 2) == 0);
    AT(dvz_visual_set_data(sdf_visual, "symbol", sdf_symbols, 2) == 0);
    AT(_visual_family_state(sdf_visual)->symbol_source_kind == DVZ_SYMBOL_SOURCE_SDF);
    AT(_visual_family_state(sdf_visual)->glyph_atlas_encoding == DVZ_TEXT_ATLAS_ENCODING_SDF_ALPHA);
    AC(_visual_family_state(sdf_visual)->glyph_distance_range_px, 4.0, 1e-6);
    AT(dvz_panel_add_visual(panel, sdf_visual, NULL) == 0);

    DvzVisual* msdf_visual = dvz_marker(scene, 0);
    AT(msdf_visual != NULL);
    AT(dvz_marker_set_symbols(msdf_visual, symbol_set) == 0);
    vec3 msdf_positions[2] = {{-0.30f, +0.10f, 0.0f}, {+0.30f, +0.10f, 0.0f}};
    DvzColor msdf_colors[2] = {{255, 255, 255, 255}, {255, 255, 128, 200}};
    float msdf_sizes[2] = {20.0f, 28.0f};
    float msdf_angles[2] = {0.0f, 0.75f};
    DvzSymbolId msdf_symbols[2] = {msdf_symbol, msdf_symbol};
    AT(dvz_visual_set_data(msdf_visual, "position", msdf_positions, 2) == 0);
    AT(dvz_visual_set_data(msdf_visual, "color", msdf_colors, 2) == 0);
    AT(dvz_visual_set_data(msdf_visual, "size", msdf_sizes, 2) == 0);
    AT(dvz_visual_set_data(msdf_visual, "angle", msdf_angles, 2) == 0);
    AT(dvz_visual_set_data(msdf_visual, "symbol", msdf_symbols, 2) == 0);
    AT(_visual_family_state(msdf_visual)->symbol_source_kind == DVZ_SYMBOL_SOURCE_MSDF);
    AT(_visual_family_state(msdf_visual)->glyph_atlas_encoding == DVZ_TEXT_ATLAS_ENCODING_MSDF_RGB);
    AC(_visual_family_state(msdf_visual)->glyph_distance_range_px, 4.0, 1e-6);
    AT(dvz_panel_add_visual(panel, msdf_visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);
    AT(_stream_has_render_pipeline_label_part(stream, "_pipe_markerg_coverage_blend_depth"));
    AT(_stream_has_render_pipeline_label_part(
        stream, "_pipe_marker_bitmapg_coverage_blend_depth"));
    AT(_stream_has_render_pipeline_label_part(
        stream, "_pipe_marker_distanceg_coverage_blend_depth"));

    bool found_pipeline = false;
    bool found_bitmap_pipeline = false;
    bool found_bitmap_image_layout = false;
    bool found_distance_glyph_layout = false;
    bool found_distance_draw = false;
    bool found_material_bg = false;
    bool found_set1_bg = false;
    bool found_draw = false;
    bool found_bitmap_draw = false;
    bool found_texture = false;
    bool found_texture_upload = false;
    bool found_sdf_texture = false;
    bool found_sdf_texture_upload = false;
    bool found_msdf_texture = false;
    bool found_msdf_texture_upload = false;
    uint32_t rgba_srgb_texture_count = 0;
    uint32_t rgba_data_texture_count = 0;
    uint32_t r8_data_texture_count = 0;
    bool found_vertex_slots[6] = {false};
    uint32_t set_vertex_buffer_count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        ANN(command);
        if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE &&
            command->u.create_render_pipeline.binding_count == 5)
        {
            found_pipeline = true;
            AT(command->u.create_render_pipeline.attr_count == 5);
            AT(command->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST);
            AT(command->u.create_render_pipeline.attr_locations[4] == 4);
            AT(command->u.create_render_pipeline.attr_formats[4] == DVZ_FORMAT_R32_UINT);
        }
        else if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE &&
                 command->u.create_render_pipeline.binding_count == 6)
        {
            const char* pipeline_label =
                dvz_drp2_stream_label(stream, command->u.create_render_pipeline.id);
            ANN(pipeline_label);
            const char* set1_label = dvz_drp2_stream_label(
                stream, command->u.create_render_pipeline.bind_group_layout_ids[1]);
            ANN(set1_label);
            found_bitmap_pipeline = true;
            AT(command->u.create_render_pipeline.attr_count == 6);
            AT(command->u.create_render_pipeline.attr_locations[5] == 6);
            AT(command->u.create_render_pipeline.attr_formats[5] ==
               DVZ_FORMAT_R32G32B32A32_SFLOAT);
            AT(command->u.create_render_pipeline.bind_group_layout_count == 2);
            if (strstr(pipeline_label, "_pipe_marker_bitmapg") == pipeline_label)
            {
                AT(strcmp(set1_label, "_bgl_img") == 0);
                AT(command->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST);
                found_bitmap_image_layout = true;
            }
            else if (strstr(pipeline_label, "_pipe_marker_distanceg") == pipeline_label)
            {
                AT(strcmp(set1_label, "_bgl_glyph") == 0);
                AT(command->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                found_distance_glyph_layout = true;
            }
        }
        else if (command->type == DVZ_DRP2_COMMAND_SET_BIND_GROUP)
        {
            found_material_bg = found_material_bg || command->u.set_bind_group.slot == 1;
            found_set1_bg = found_set1_bg || command->u.set_bind_group.slot == 1;
        }
        else if (command->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER)
        {
            set_vertex_buffer_count++;
            AT(command->u.set_vertex_buffer.buffer_id != 0);
            AT(command->u.set_vertex_buffer.offset == 0);
            AT(command->u.set_vertex_buffer.slot < 6);
            found_vertex_slots[command->u.set_vertex_buffer.slot] = true;
        }
        else if (command->type == DVZ_DRP2_COMMAND_DRAW)
        {
            found_draw = found_draw || command->u.draw.vertex_count == 5;
            found_bitmap_draw = found_bitmap_draw || command->u.draw.vertex_count == 2;
            if (command->u.draw.vertex_count == 6)
            {
                AT(command->u.draw.instance_count == 2);
                found_distance_draw = true;
            }
            else
                AT(command->u.draw.instance_count == 1);
        }
        else if (command->type == DVZ_DRP2_COMMAND_CREATE_TEXTURE)
        {
            if (command->u.create_texture.format == DVZ_FORMAT_R8G8B8A8_UNORM &&
                command->u.create_texture.width == 4 && command->u.create_texture.height == 4 &&
                command->u.create_texture.depth == 1)
            {
                if (command->u.create_texture.color_role == DVZ_DRP2_COLOR_ROLE_SRGB_COLOR)
                    rgba_srgb_texture_count++;
                if (command->u.create_texture.color_role == DVZ_DRP2_COLOR_ROLE_DATA)
                    rgba_data_texture_count++;
            }
            if (command->u.create_texture.format == DVZ_FORMAT_R8_UNORM &&
                command->u.create_texture.width == 4 && command->u.create_texture.height == 4 &&
                command->u.create_texture.depth == 1 &&
                command->u.create_texture.color_role == DVZ_DRP2_COLOR_ROLE_DATA)
            {
                r8_data_texture_count++;
            }
            found_texture =
                found_texture || (command->u.create_texture.format == DVZ_FORMAT_R8G8B8A8_UNORM &&
                                  command->u.create_texture.width == 4 &&
                                  command->u.create_texture.height == 4 &&
                                  command->u.create_texture.depth == 1);
            found_sdf_texture =
                found_sdf_texture || (command->u.create_texture.format == DVZ_FORMAT_R8_UNORM &&
                                      command->u.create_texture.width == 4 &&
                                      command->u.create_texture.height == 4 &&
                                      command->u.create_texture.depth == 1);
            found_msdf_texture =
                found_msdf_texture || (command->u.create_texture.format == DVZ_FORMAT_R8G8B8A8_UNORM &&
                                       command->u.create_texture.width == 4 &&
                                       command->u.create_texture.height == 4 &&
                                       command->u.create_texture.depth == 1);
        }
        else if (command->type == DVZ_DRP2_COMMAND_WRITE_TEXTURE)
        {
            found_texture_upload =
                found_texture_upload || (command->u.write_texture.width == 4 &&
                                         command->u.write_texture.height == 4 &&
                                         command->u.write_texture.depth == 1 &&
                                         command->u.write_texture.bytes_per_row == 4 * 4);
            found_sdf_texture_upload =
                found_sdf_texture_upload || (command->u.write_texture.width == 4 &&
                                             command->u.write_texture.height == 4 &&
                                             command->u.write_texture.depth == 1 &&
                                             command->u.write_texture.bytes_per_row == 4);
            found_msdf_texture_upload =
                found_msdf_texture_upload || (command->u.write_texture.width == 4 &&
                                              command->u.write_texture.height == 4 &&
                                              command->u.write_texture.depth == 1 &&
                                              command->u.write_texture.bytes_per_row == 4 * 4);
        }
    }
    AT(found_pipeline);
    AT(found_bitmap_pipeline);
    AT(found_bitmap_image_layout);
    AT(found_distance_glyph_layout);
    AT(found_material_bg);
    AT(found_set1_bg);
    AT(set_vertex_buffer_count == 23);
    for (uint32_t slot = 0; slot < 6; slot++)
        AT(found_vertex_slots[slot]);
    AT(found_draw);
    AT(found_distance_draw);
    AT(found_bitmap_draw);
    AT(found_texture);
    AT(found_texture_upload);
    AT(found_sdf_texture);
    AT(found_sdf_texture_upload);
    AT(found_msdf_texture);
    AT(found_msdf_texture_upload);
    AT(rgba_srgb_texture_count >= 1);
    AT(rgba_data_texture_count >= 1);
    AT(r8_data_texture_count >= 1);

#if defined(DVZ_HAS_MSDF_SVG) && DVZ_HAS_MSDF_SVG
    const char* star_path =
        "M50,10 L61.8,35.5 L90,42 L69,61 L75,90 L50,75 L25,90 L31,61 L10,42 L38.2,35.5 Z";
    const DvzSymbolId svg_symbol =
        dvz_symbol_svg_path(symbol_set, "svg-star", star_path, 32, 32, &symbol_desc);
    AT(svg_symbol != DVZ_SYMBOL_ID_INVALID);
    AT(symbol_set->source_count == 4);
    AT(symbol_set->sources[symbol_set->source_count - 1].kind == DVZ_SYMBOL_SOURCE_MSDF);
    AT(symbol_set->sources[symbol_set->source_count - 1].width == 32);
    AT(symbol_set->sources[symbol_set->source_count - 1].height == 32);
    AT(symbol_set->sources[symbol_set->source_count - 1].channels == 3);
    AC(symbol_set->sources[symbol_set->source_count - 1].distance_range_px, 4.0, 1e-6);
#endif

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Verify GLSL pixel visuals keep native square point-list draw semantics.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_pixel_emit_glsl_native_square_points(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_pixel(scene, 0);
    AT(visual != NULL);

    vec3 positions[2] = {{-0.25f, 0.0f, 0.0f}, {+0.25f, 0.0f, 0.0f}};
    DvzColor colors[2] = {{255, 0, 0, 255}, {0, 255, 0, 255}};
    float sizes[2] = {8.0f, 12.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 2) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    ANN(stream);

    bool found_pipeline = false;
    bool found_draw = false;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        ANN(command);
        if (command->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            found_pipeline = true;
            AT(command->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_POINT_LIST);
        }
        else if (command->type == DVZ_DRP2_COMMAND_DRAW)
        {
            found_draw = true;
            AT(command->u.draw.vertex_count == 2);
            AT(command->u.draw.instance_count == 1);
        }
    }
    AT(found_pipeline);
    AT(found_draw);

    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}
