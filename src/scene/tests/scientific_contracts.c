/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D shared contract tests                                                      */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "datoviz/scene.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Pin the visual-level alpha-mask cutoff API (decision D02).
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_alpha_cutoff_api(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);

    AT(dvz_visual_alpha_cutoff(mesh) == 0.5f);
    AT(dvz_visual_set_alpha_cutoff(mesh, 0.25f) == DVZ_OK);
    AT(dvz_visual_alpha_cutoff(mesh) == 0.25f);
    AT(dvz_visual_set_alpha_cutoff(mesh, 0.0f) == DVZ_OK);
    AT(dvz_visual_set_alpha_cutoff(mesh, 1.0f) == DVZ_OK);
    AT(dvz_visual_alpha_cutoff(mesh) == 1.0f);

    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_alpha_cutoff(mesh, -0.01f) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_alpha_cutoff(mesh, 1.01f) != DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_visual_set_alpha_cutoff(mesh, NAN) != DVZ_OK);
    AT(dvz_visual_alpha_cutoff(mesh) == 1.0f);

    /* Changing the alpha mode keeps the authored cutoff. */
    AT(dvz_visual_set_alpha_mode(mesh, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_alpha_cutoff(mesh) == 1.0f);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A bound index buffer whose payload becomes empty has no faces until restored (audit G07).
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_empty_index_face_identity(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    vec3 positions[4] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {.5f, .5f, 0}, {-.5f, .5f, 0}};
    AT(dvz_visual_set_data(mesh, "position", positions, 4) == DVZ_OK);

    uint32_t indices[12] = {0, 1, 2, 0, 2, 3, 0, 1, 3, 1, 2, 3};
    DvzSceneBufferDesc desc = dvz_scene_buffer_desc();
    desc.usage = DVZ_SCENE_BUFFER_USAGE_INDEX;
    desc.stride = sizeof(uint32_t);
    desc.byte_size = sizeof(indices);
    DvzSceneBuffer* buffer = dvz_scene_buffer(scene, &desc);
    ANN(buffer);
    AT(dvz_scene_buffer_set_data(buffer, indices, sizeof(indices)) == DVZ_OK);
    AT(dvz_visual_set_buffer(mesh, "index", buffer) == DVZ_OK);

    DvzLinkChannel* channel = dvz_link_channel(scene, "faces");
    ANN(channel);
    /* Signed and high-bit semantic keys are stored as uint64 bit patterns. */
    uint64_t keys[4] = {(uint64_t)(int64_t)-315, (uint64_t)INT64_MIN, (uint64_t)INT64_MAX,
                        0xFFFFFFFFFFFFFEC5ull};

    /* Four faces, then one face, then none, then four again. */
    AT(dvz_visual_set_target_link_keys(mesh, DVZ_SCENE_TARGET_FACE, channel, keys, 4) == DVZ_OK);
    AT(dvz_scene_buffer_set_data(buffer, indices, 3 * sizeof(uint32_t)) == DVZ_OK);
    AT(dvz_visual_set_target_link_keys(mesh, DVZ_SCENE_TARGET_FACE, channel, keys, 1) == DVZ_OK);
    AT_EXPECTED_ERROR(
        suite, dvz_visual_set_target_link_keys(
                   mesh, DVZ_SCENE_TARGET_FACE, channel, keys, 4) != DVZ_OK);

    AT(dvz_scene_buffer_set_data(buffer, NULL, 0) == DVZ_OK);
    DvzSceneBufferDesc cleared = {0};
    dvz_scene_buffer_info(buffer, &cleared);
    AT(cleared.byte_size == 0);
    AT_EXPECTED_ERROR(
        suite, dvz_visual_set_target_link_keys(
                   mesh, DVZ_SCENE_TARGET_FACE, channel, keys, 1) != DVZ_OK);

    AT(dvz_scene_buffer_set_data(buffer, indices, sizeof(indices)) == DVZ_OK);
    AT(dvz_visual_set_target_link_keys(mesh, DVZ_SCENE_TARGET_FACE, channel, keys, 4) == DVZ_OK);

    dvz_scene_destroy(scene);
    return 0;
}


#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/*************************************************************************************************/
/*  T04 mixed main-depth composition                                                            */
/*************************************************************************************************/

typedef struct
{
    bool skipped;
    bool ok;
    uint8_t front_sphere[4];
    uint8_t back_sphere[4];
    uint8_t front_path[4];
    uint8_t back_path[4];
    uint8_t wboit_only[4];
} ScientificMixCapture;

/* Setup checks in non-int helpers: an unexpected error log fails the calling case. */
#define MIX_OK(x)                                                                                 \
    do                                                                                            \
    {                                                                                             \
        if (!(x))                                                                                 \
            log_error("scientific mix setup failed: %s", #x);                                    \
    } while (0)



static DvzVisual* _mix_wboit_quad(DvzScene* scene, float z)
{
    DvzVisual* quad = dvz_mesh(scene, 0);
    ANN(quad);
    vec3 positions[6] = {
        {-0.9f, -0.9f, z}, {0.9f, -0.9f, z}, {0.9f, 0.9f, z},
        {-0.9f, -0.9f, z}, {0.9f, 0.9f, z},  {-0.9f, 0.9f, z},
    };
    DvzColor colors[6];
    for (uint32_t i = 0; i < 6; i++)
        colors[i] = dvz_color_rgba(40, 90, 255, 128);
    MIX_OK(dvz_visual_set_data(quad, "position", positions, 6) == DVZ_OK);
    MIX_OK(dvz_visual_set_data(quad, "color", colors, 6) == DVZ_OK);
    MIX_OK(dvz_visual_set_alpha_mode(quad, DVZ_ALPHA_WBOIT) == DVZ_OK);
    return quad;
}



static DvzVisual* _mix_spheres(DvzScene* scene)
{
    DvzVisual* spheres = dvz_sphere(scene, 0);
    ANN(spheres);
    MIX_OK(dvz_sphere_set_mode(spheres, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == DVZ_OK);
    /* Left sphere in front of the WBOIT quad (z = 0.5), right sphere behind it. */
    vec3 positions[2] = {{-0.5f, 0.4f, 0.2f}, {0.5f, 0.4f, 0.8f}};
    float radii[2] = {0.15f, 0.15f};
    DvzColor colors[2] = {{255, 40, 40, 255}, {255, 40, 40, 255}};
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 2},
        {.attr_name = "radius", .data = radii, .item_count = 2},
        {.attr_name = "color", .data = colors, .item_count = 2},
    };
    MIX_OK(dvz_visual_set_data_many(spheres, updates, 3) == DVZ_OK);
    return spheres;
}



static DvzVisual* _mix_path(DvzScene* scene, float z)
{
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    float x = z < 0.5f ? -0.5f : 0.5f;
    vec3 positions[3] = {{x - 0.2f, -0.5f, z}, {x, -0.35f, z}, {x + 0.2f, -0.5f, z}};
    DvzColor colors[3] = {{40, 220, 40, 255}, {40, 220, 40, 255}, {40, 220, 40, 255}};
    float widths[3] = {10.0f, 10.0f, 10.0f};
    MIX_OK(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
    MIX_OK(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
    MIX_OK(dvz_visual_set_data(path, "stroke_width_px", widths, 3) == DVZ_OK);
    MIX_OK(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND) == DVZ_OK);
    MIX_OK(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK);
    return path;
}



static uint32_t _mix_pixel_x(float ndc_x, uint32_t width)
{
    return (uint32_t)((ndc_x * 0.5f + 0.5f) * (float)width);
}



static uint32_t _mix_pixel_y(float ndc_y, uint32_t height)
{
    return (uint32_t)((0.5f - ndc_y * 0.5f) * (float)height);
}



static ScientificMixCapture _mix_capture(TstContext* suite, bool reverse)
{
    ScientificMixCapture out = {0};
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    dvz_panel_set_background_color(panel, dvz_color_rgb(0, 0, 0));

    DvzVisual* visuals[4] = {
        _mix_wboit_quad(scene, 0.5f), _mix_spheres(scene), _mix_path(scene, 0.2f),
        _mix_path(scene, 0.8f)};
    for (uint32_t i = 0; i < 4; i++)
        MIX_OK(dvz_panel_add_visual(panel, visuals[reverse ? 3 - i : i], NULL) == DVZ_OK);

    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, 96, 96, 2);
    out.skipped = capture.skipped;
    if (capture.rgba != NULL)
    {
        out.ok = true;
        uint32_t w = capture.width, h = capture.height;
        memcpy(out.front_sphere,
               _test_scientific_pixel(&capture, _mix_pixel_x(-0.5f, w), _mix_pixel_y(0.4f, h)), 4);
        memcpy(out.back_sphere,
               _test_scientific_pixel(&capture, _mix_pixel_x(0.5f, w), _mix_pixel_y(0.4f, h)), 4);
        memcpy(out.front_path,
               _test_scientific_pixel(&capture, _mix_pixel_x(-0.5f, w), _mix_pixel_y(-0.35f, h)),
               4);
        memcpy(out.back_path,
               _test_scientific_pixel(&capture, _mix_pixel_x(0.5f, w), _mix_pixel_y(-0.35f, h)),
               4);
        memcpy(out.wboit_only,
               _test_scientific_pixel(&capture, _mix_pixel_x(0.0f, w), _mix_pixel_y(0.0f, h)), 4);
    }
    _test_scientific_capture_release(&capture);
    dvz_scene_destroy(scene);
    return out;
}



static int _rgb_diff(const uint8_t* a, const uint8_t* b)
{
    int d = 0;
    for (uint32_t i = 0; i < 3; i++)
        d += abs((int)a[i] - (int)b[i]);
    return d;
}



/**
 * Opaque spheres and paths compose with a WBOIT surface through the shared forward depth (T04).
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
static int test_scientific_mixed_opaque_wboit_depth(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    ScientificMixCapture forward = _mix_capture(suite, false);
    if (forward.skipped)
        return 0;
    AT(forward.ok);
    ScientificMixCapture reverse = _mix_capture(suite, true);
    AT(reverse.ok);

    /* In front: the lit opaque color is not tinted by the WBOIT surface behind it. */
    AT(forward.front_sphere[0] > forward.front_sphere[1] + 20);
    AT(forward.front_sphere[2] < 20);
    AT(forward.front_path[1] > 150 && forward.front_path[2] < 80);
    /* WBOIT-only region shows the translucent surface over the black background. */
    AT(forward.wboit_only[2] > 100 && forward.wboit_only[0] < 60);
    /* Behind: the opaque color still contributes through the translucent surface. */
    AT(forward.back_sphere[2] > 100);
    AT(forward.back_sphere[0] > forward.wboit_only[0] + 10);
    AT(forward.back_path[2] > 100);
    AT(forward.back_path[1] > forward.wboit_only[1] + 40);
    AT(forward.back_path[1] < forward.front_path[1]);

    /* Reversed attachment order does not change depth-defined composition. */
    AT(_rgb_diff(forward.front_sphere, reverse.front_sphere) <= 6);
    AT(_rgb_diff(forward.back_sphere, reverse.back_sphere) <= 6);
    AT(_rgb_diff(forward.front_path, reverse.front_path) <= 6);
    AT(_rgb_diff(forward.back_path, reverse.back_path) <= 6);
    AT(_rgb_diff(forward.wboit_only, reverse.wboit_only) <= 6);
    return 0;
}

#endif


/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

void _test_scientific_contracts_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc desc =
        tst_case_desc("scientific_alpha_cutoff_api", "test_scientific_alpha_cutoff_api",
                      test_scientific_alpha_cutoff_api);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "test_scientific_mixed_opaque_wboit_depth", test_scientific_mixed_opaque_wboit_depth,
        tags);
#endif

    desc = tst_case_desc(
        "scientific_empty_index_face_identity", "test_scientific_empty_index_face_identity",
        test_scientific_empty_index_face_identity);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);
}
