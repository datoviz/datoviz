/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WebGPU GTAO semantic parity scenes and WGSL emission tests */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_shader_registry.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/fileio/fileio.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Parity cases                                                                                 */
/*************************************************************************************************/

// Each case is rendered natively and replayed in WebGPU by tools/webgpu_gtao_check.mjs.
static const DvzGtaoParityCase GTAO_PARITY_CASES[] = {
    {"ambient_off", DVZ_GTAO_PARITY_LIGHTS_AMBIENT, DVZ_GTAO_PARITY_AO_OFF, -1},
    {"ambient_on", DVZ_GTAO_PARITY_LIGHTS_AMBIENT, DVZ_GTAO_PARITY_AO_ON, -1},
    {"directional_off", DVZ_GTAO_PARITY_LIGHTS_DIRECTIONAL, DVZ_GTAO_PARITY_AO_OFF, -1},
    {"directional_on", DVZ_GTAO_PARITY_LIGHTS_DIRECTIONAL, DVZ_GTAO_PARITY_AO_ON, -1},
    {"mixed_off", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_OFF, -1},
    {"mixed_on", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_ON, -1},
    {"mixed_debug", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_DEBUG, -1},
    {"mixed_disabled", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_DISABLED, -1},
    {"panels_off_off", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_OFF,
     DVZ_GTAO_PARITY_AO_OFF},
    {"panels_on_off", DVZ_GTAO_PARITY_LIGHTS_MIXED, DVZ_GTAO_PARITY_AO_ON, DVZ_GTAO_PARITY_AO_OFF},
};



/*************************************************************************************************/
/*  Scene construction                                                                           */
/*************************************************************************************************/

static DvzVisual* _gtao_quad(
    DvzScene* scene, DvzPanel* panel, float xmin, float xmax, float ymin, float ymax, float z,
    DvzColor color, const DvzMaterialDesc* material)
{
    DvzVisual* visual = dvz_mesh(scene, 0);
    if (visual == NULL)
        return NULL;
    vec3 positions[4] = {{xmin, ymin, z}, {xmax, ymin, z}, {xmin, ymax, z}, {xmax, ymax, z}};
    vec3 normals[4] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    DvzColor colors[4] = {color, color, color, color};
    DvzIndex indices[6] = {0, 1, 2, 2, 1, 3};
    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    if (index_buffer == NULL ||
        dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) != DVZ_OK ||
        dvz_visual_set_data(visual, "position", positions, 4) != 0 ||
        dvz_visual_set_data(visual, "color", colors, 4) != 0 ||
        dvz_visual_set_data(visual, "normal", normals, 4) != 0 ||
        dvz_visual_set_buffer(visual, "index", index_buffer) != DVZ_OK)
        return NULL;
    DvzMaterialDesc desc = *material;
    desc.alpha_mode = dvz_visual_alpha_mode(visual);
    if (dvz_visual_set_material(visual, &desc) != DVZ_OK ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
        return NULL;
    return visual;
}



/*
 * Phong and Standard lit quads, an unlit quad and an emissive-only Standard quad. The unlit and
 * emissive quads sit next to the raised front quad, where GTAO occludes the surface strongly.
 */
static bool _gtao_panel_geometry(DvzScene* scene, DvzPanel* panel)
{
    DvzMaterialDesc phong = dvz_phong_material_desc();
    phong.phong.ambient = 1.0f;
    phong.phong.diffuse = 1.0f;
    phong.phong.specular = 0.0f;
    phong.phong.shininess = 16.0f;

    DvzMaterialDesc standard = dvz_material_desc();
    standard.model = DVZ_MATERIAL_MODEL_STANDARD;
    standard.standard.roughness = 0.8f;
    standard.standard.specular = 0.0f;
    standard.standard.metallic = 0.0f;
    standard.standard.rim_strength = 0.0f;

    DvzMaterialDesc unlit = dvz_material_desc();
    unlit.model = DVZ_MATERIAL_MODEL_UNLIT;

    DvzMaterialDesc emissive = standard;
    emissive.base_color_factor[0] = 0.0f;
    emissive.base_color_factor[1] = 0.0f;
    emissive.base_color_factor[2] = 0.0f;
    emissive.standard.emissive[0] = 0.0f;
    emissive.standard.emissive[1] = 1.0f;
    emissive.standard.emissive[2] = 1.0f;

    return _gtao_quad(
               scene, panel, -0.85f, 0.15f, -0.75f, 0.75f, 0.05f, (DvzColor){150, 160, 175, 255},
               &phong) != NULL &&
           _gtao_quad(
               scene, panel, 0.15f, 0.85f, -0.75f, 0.75f, 0.05f, (DvzColor){140, 170, 150, 255},
               &standard) != NULL &&
           _gtao_quad(
               scene, panel, -0.30f, 0.45f, -0.30f, 0.40f, 0.55f, (DvzColor){190, 130, 85, 255},
               &phong) != NULL &&
           _gtao_quad(
               scene, panel, -0.55f, -0.33f, -0.20f, 0.20f, 0.10f, (DvzColor){255, 0, 255, 255},
               &unlit) != NULL &&
           _gtao_quad(
               scene, panel, 0.48f, 0.70f, -0.20f, 0.20f, 0.10f, (DvzColor){255, 255, 255, 255},
               &emissive) != NULL;
}



static bool _gtao_panel_lights(DvzScene* scene, DvzPanel* panel, DvzGtaoParityLights lights)
{
    DvzLightDesc ambient_desc = dvz_light_desc(DVZ_LIGHT_AMBIENT);
    ambient_desc.color[0] = ambient_desc.color[1] = ambient_desc.color[2] = 1.0f;
    ambient_desc.intensity = 0.45f;
    DvzLightDesc directional_desc = dvz_light_desc(DVZ_LIGHT_DIRECTIONAL);
    directional_desc.color[0] = directional_desc.color[1] = directional_desc.color[2] = 1.0f;
    directional_desc.intensity = 0.5f;
    directional_desc.direction[0] = 0.3f;
    directional_desc.direction[1] = 0.4f;
    directional_desc.direction[2] = 0.866f;

    DvzLight* set[2] = {0};
    uint32_t count = 0;
    if (lights != DVZ_GTAO_PARITY_LIGHTS_DIRECTIONAL)
        set[count++] = dvz_light(scene, &ambient_desc);
    if (lights != DVZ_GTAO_PARITY_LIGHTS_AMBIENT)
        set[count++] = dvz_light(scene, &directional_desc);
    for (uint32_t i = 0; i < count; i++)
        if (set[i] == NULL)
            return false;
    return dvz_panel_set_lights(panel, set, count) == DVZ_OK;
}



static bool _gtao_panel_ao(DvzPanel* panel, DvzGtaoParityAo mode)
{
    if (mode == DVZ_GTAO_PARITY_AO_OFF)
        return true;
    DvzAoDesc desc = dvz_ao_desc();
    desc.radius = 0.75f;
    desc.intensity = 2.0f;
    desc.thickness = 0.12f;
    desc.min_visibility = 0.15f;
    desc.quality = DVZ_AO_QUALITY_MEDIUM;
    desc.debug_mode =
        mode == DVZ_GTAO_PARITY_AO_DEBUG ? DVZ_AO_DEBUG_VISIBILITY : DVZ_AO_DEBUG_NONE;
    if (dvz_panel_set_ao(panel, &desc) != DVZ_OK)
        return false;
    // Disabling GTAO after enabling it must remove the ambient-visibility dependency.
    return mode != DVZ_GTAO_PARITY_AO_DISABLED || dvz_panel_set_ao(panel, NULL) == DVZ_OK;
}



static DvzPanel* _gtao_parity_panel(
    DvzScene* scene, DvzFigure* figure, float x, float w, DvzGtaoParityLights lights,
    DvzGtaoParityAo ao)
{
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){x, 0.0f, w, 1.0f});
    if (panel == NULL)
        return NULL;
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.03f, 0.035f, 0.045f, 1.0f));
    if (dvz_panel_set_camera_desc(panel, &camera) != DVZ_OK ||
        !_gtao_panel_geometry(scene, panel) || !_gtao_panel_lights(scene, panel, lights) ||
        !_gtao_panel_ao(panel, ao))
        return NULL;
    return panel;
}



/**
 * Return the number of WebGPU GTAO parity cases.
 *
 * @return case count
 */
uint32_t _test_gtao_parity_case_count(void)
{
    return (uint32_t)(sizeof(GTAO_PARITY_CASES) / sizeof(GTAO_PARITY_CASES[0]));
}



/**
 * Return one WebGPU GTAO parity case.
 *
 * @param index case index
 * @return case description
 */
const DvzGtaoParityCase* _test_gtao_parity_case(uint32_t index)
{
    return index < _test_gtao_parity_case_count() ? &GTAO_PARITY_CASES[index] : NULL;
}



/**
 * Build one WebGPU GTAO parity scene.
 *
 * Panel-pair cases give the right panel ambient-only lights, so the two panels use distinct light
 * sets as well as distinct GTAO state.
 *
 * @param scene scene owner
 * @param item parity case
 * @return figure of DVZ_GTAO_PARITY_SIZE square pixels, or NULL on failure
 */
DvzFigure* _test_gtao_parity_figure(DvzScene* scene, const DvzGtaoParityCase* item)
{
    ANN(scene);
    ANN(item);
    DvzFigure* figure = dvz_figure(scene, DVZ_GTAO_PARITY_SIZE, DVZ_GTAO_PARITY_SIZE, 0);
    if (figure == NULL)
        return NULL;
    if (item->right_ao < 0)
        return _gtao_parity_panel(scene, figure, 0.0f, 1.0f, item->lights, item->left_ao) != NULL
                   ? figure
                   : NULL;
    if (_gtao_parity_panel(scene, figure, 0.0f, 0.5f, item->lights, item->left_ao) == NULL ||
        _gtao_parity_panel(
            scene, figure, 0.5f, 0.5f, DVZ_GTAO_PARITY_LIGHTS_AMBIENT,
            (DvzGtaoParityAo)item->right_ao) == NULL)
        return NULL;
    return figure;
}



/**
 * Emit a parity figure as a WebGPU frame artifact JSON, with the WASM bridge configuration.
 *
 * @param figure source figure
 * @param name artifact name
 * @return owned JSON (release with dvz_drp2_stream_json_destroy()), or NULL on failure
 */
char* _test_gtao_parity_wgsl_json(DvzFigure* figure, const char* name)
{
    ANN(figure);
    // Mirror src/wasm: core WebGPU limits and the linear rgba16float browser presentation target.
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.flags = 0;
    caps.max_buffer_size = 256 * 1024 * 1024;
    caps.max_texture_dimension_2d = 4096;
    caps.max_bind_groups = 4;
    caps.max_vertex_buffers = 8;
    caps.max_color_attachments = 8;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    caps.supports_color_blending = true;
    caps.max_color_sample_count = 16;
    caps.max_depth_sample_count = 16;
    caps.shader_format_wgsl = true;
    caps.shader_format_glsl = false;
    caps.supports_readback = true;
    caps.min_texture_copy_bytes_per_row_alignment = 4;
    caps.max_readback_size = caps.max_buffer_size;

    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    cfg.external_color_target = true;
    cfg.color_target_id = 0;
    cfg.color_target_format = DVZ_FORMAT_R16G16B16A16_SFLOAT;
    cfg.target_width = DVZ_GTAO_PARITY_SIZE;
    cfg.target_height = DVZ_GTAO_PARITY_SIZE;
    cfg.device_scale_x = 1.0f;
    cfg.device_scale_y = 1.0f;

    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, &caps, &report, &cfg);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        log_error("GTAO WGSL diagnostic: %s", dvz_diagnostic_report_get(&report, i));
    char* json = NULL;
    if (artifact != NULL && dvz_diagnostic_report_count(&report) == 0)
        json = dvz_scene_frame_artifact_json(artifact, name);
    if (artifact != NULL)
        dvz_scene_frame_artifact_destroy(artifact);
    return json;
}



/*************************************************************************************************/
/*  Native render and browser export                                                             */
/*************************************************************************************************/

static DvzApp* _gtao_parity_app(DvzScene* scene)
{
    // Headless app with the same instance setup as the shared app-test fixture.
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    return dvz_app_with_config(scene, &config);
}



static bool _gtao_parity_render(DvzView* view, uint8_t** out_rgba)
{
    for (uint32_t i = 0; i < 2; i++)
        if (dvz_view_render_once(view) != DVZ_CANVAS_FRAME_READY)
            return false;
    uint32_t width = 0, height = 0;
    return dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, out_rgba) == DVZ_OK &&
           *out_rgba != NULL && width == DVZ_GTAO_PARITY_SIZE && height == DVZ_GTAO_PARITY_SIZE;
}



// Number of pixels in columns [x0, x1) whose largest channel delta exceeds 2.
static uint32_t _gtao_parity_changed(const uint8_t* a, const uint8_t* b, uint32_t x0, uint32_t x1)
{
    uint32_t changed = 0;
    for (uint32_t y = 0; y < DVZ_GTAO_PARITY_SIZE; y++)
        for (uint32_t x = x0; x < x1; x++)
            for (uint32_t c = 0; c < 3; c++)
                if (abs((int)a[4 * (y * DVZ_GTAO_PARITY_SIZE + x) + c] -
                        (int)b[4 * (y * DVZ_GTAO_PARITY_SIZE + x) + c]) > 2)
                {
                    changed++;
                    break;
                }
    return changed;
}



static uint64_t _gtao_parity_rgb_sum(const uint8_t* rgba)
{
    uint64_t sum = 0;
    for (uint32_t i = 0; i < DVZ_GTAO_PARITY_SIZE * DVZ_GTAO_PARITY_SIZE; i++)
        sum += (uint64_t)rgba[4 * i] + rgba[4 * i + 1] + rgba[4 * i + 2];
    return sum;
}



static uint32_t _gtao_parity_index(const char* name)
{
    for (uint32_t i = 0; i < _test_gtao_parity_case_count(); i++)
        if (strcmp(_test_gtao_parity_case(i)->name, name) == 0)
            return i;
    return UINT32_MAX;
}



/* Largest channel delta over pixels whose reference color is near `key` (or all when NULL),
 * restricted to columns [x0, x1). Returns the number of matched pixels in out_count. */
static int _gtao_parity_max_delta(
    const uint8_t* ref, const uint8_t* other, const uint8_t* key, uint32_t x0, uint32_t x1,
    uint32_t* out_count)
{
    int max_delta = 0;
    uint32_t count = 0;
    for (uint32_t y = 0; y < DVZ_GTAO_PARITY_SIZE; y++)
    {
        for (uint32_t x = x0; x < x1; x++)
        {
            const uint8_t* a = &ref[4 * (y * DVZ_GTAO_PARITY_SIZE + x)];
            const uint8_t* b = &other[4 * (y * DVZ_GTAO_PARITY_SIZE + x)];
            if (key != NULL && (abs((int)a[0] - key[0]) > 2 || abs((int)a[1] - key[1]) > 2 ||
                                abs((int)a[2] - key[2]) > 2))
                continue;
            count++;
            for (uint32_t c = 0; c < 3; c++)
            {
                int delta = abs((int)a[c] - (int)b[c]);
                max_delta = delta > max_delta ? delta : max_delta;
            }
        }
    }
    if (out_count != NULL)
        *out_count = count;
    return max_delta;
}



/**
 * Render the WebGPU GTAO parity cases natively and check the indirect-only contract.
 *
 * With DVZ_GTAO_WGSL_EXPORT_DIR set, also write each case's WGSL frame artifact and native RGBA
 * capture for tools/webgpu_gtao_check.mjs, which replays the same cases in a browser.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_scene_gtao_wgsl_parity(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    if (!_scene_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }

    const char* export_dir = getenv("DVZ_GTAO_WGSL_EXPORT_DIR");
    const uint32_t case_count = _test_gtao_parity_case_count();
    const uint32_t size = DVZ_GTAO_PARITY_SIZE;
    uint8_t* captures[16] = {0};
    AT(case_count <= 16);
    char path[1024];

    for (uint32_t i = 0; i < case_count; i++)
    {
        const DvzGtaoParityCase* parity = _test_gtao_parity_case(i);
        if (export_dir != NULL)
        {
            // Emit from a separate scene so the native render sees a fresh scene.
            DvzScene* wgsl_scene = dvz_scene();
            ANN(wgsl_scene);
            DvzFigure* wgsl_figure = _test_gtao_parity_figure(wgsl_scene, parity);
            ANN(wgsl_figure);
            char* json = _test_gtao_parity_wgsl_json(wgsl_figure, parity->name);
            ANN(json);
            dvz_snprintf(path, sizeof(path), "%s/%s.json", export_dir, parity->name);
            AT(dvz_write_bytes(path, "wb", (DvzSize)strlen(json), (const uint8_t*)json) == 0);
            dvz_drp2_stream_json_destroy(json);
            dvz_scene_destroy(wgsl_scene);
        }

        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = _test_gtao_parity_figure(scene, parity);
        ANN(figure);
        DvzApp* app = _gtao_parity_app(scene);
        if (app == NULL)
        {
            tst_skip(suite, "GPU app creation failed");
            dvz_scene_destroy(scene);
            for (uint32_t j = 0; j < i; j++)
                dvz_free(captures[j]);
            return 0;
        }
        DvzView* view = dvz_view_offscreen(app, figure, size, size);
        ANN(view);
        AT(_gtao_parity_render(view, &captures[i]));
        if (export_dir != NULL)
        {
            dvz_snprintf(path, sizeof(path), "%s/%s.native.rgba", export_dir, parity->name);
            AT(dvz_write_bytes(path, "wb", (DvzSize)(4 * size * size), captures[i]) == 0);
        }
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }

#define CAPTURE(name) captures[_gtao_parity_index(name)]
    const uint8_t magenta[3] = {255, 0, 255};
    const uint8_t cyan[3] = {0, 255, 255};
    uint32_t count = 0;
    // 1. Ambient-only lighting changes visibly with GTAO.
    AT(_gtao_parity_max_delta(CAPTURE("ambient_off"), CAPTURE("ambient_on"), NULL, 0, size, NULL) >
       4);
    AT(_gtao_parity_changed(CAPTURE("ambient_off"), CAPTURE("ambient_on"), 0, size) > 200);
    AT(_gtao_parity_rgb_sum(CAPTURE("ambient_on")) < _gtao_parity_rgb_sum(CAPTURE("ambient_off")));
    // 2. Directional-only lighting is unchanged.
    AT(_gtao_parity_max_delta(
           CAPTURE("directional_off"), CAPTURE("directional_on"), NULL, 0, size, NULL) <= 1);
    // 3. Mixed lighting changes (its indirect part); 4. unlit and emissive output do not.
    AT(_gtao_parity_max_delta(CAPTURE("mixed_off"), CAPTURE("mixed_on"), NULL, 0, size, NULL) > 4);
    AT(_gtao_parity_changed(CAPTURE("mixed_off"), CAPTURE("mixed_on"), 0, size) > 200);
    AT(_gtao_parity_max_delta(
           CAPTURE("mixed_off"), CAPTURE("mixed_on"), magenta, 0, size, &count) <= 1);
    AT(count > 100);
    AT(_gtao_parity_max_delta(CAPTURE("mixed_off"), CAPTURE("mixed_on"), cyan, 0, size, &count) <=
       1);
    AT(count > 100);
    // 6. GTAO stays in its panel: the right panel is unchanged, the left one changes.
    AT(_gtao_parity_max_delta(
           CAPTURE("panels_off_off"), CAPTURE("panels_on_off"), NULL, size / 2 + 1, size, NULL) <=
       1);
    AT(_gtao_parity_max_delta(
           CAPTURE("panels_off_off"), CAPTURE("panels_on_off"), NULL, 0, size / 2 - 1, NULL) > 4);
    AT(_gtao_parity_changed(CAPTURE("panels_off_off"), CAPTURE("panels_on_off"), 0, size / 2 - 1) >
       100);
    // 10. Disabling GTAO restores the plain rendering.
    AT(_gtao_parity_max_delta(
           CAPTURE("mixed_off"), CAPTURE("mixed_disabled"), NULL, 0, size, NULL) <= 1);
#undef CAPTURE

    if (export_dir != NULL)
    {
        char manifest[2048];
        int n =
            dvz_snprintf(manifest, sizeof(manifest), "{\n  \"size\": %u,\n  \"cases\": [", size);
        for (uint32_t i = 0; i < case_count && n > 0 && (size_t)n < sizeof(manifest); i++)
            n += dvz_snprintf(
                manifest + n, sizeof(manifest) - (size_t)n, "%s\"%s\"", i == 0 ? "" : ", ",
                _test_gtao_parity_case(i)->name);
        AT(n > 0 && (size_t)n < sizeof(manifest) - 8);
        n += dvz_snprintf(manifest + n, sizeof(manifest) - (size_t)n, "]\n}\n");
        dvz_snprintf(path, sizeof(path), "%s/manifest.json", export_dir);
        AT(dvz_write_bytes(path, "wb", (DvzSize)strlen(manifest), (const uint8_t*)manifest) == 0);
    }
    for (uint32_t i = 0; i < case_count; i++)
        dvz_free(captures[i]);
    return 0;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

static bool _contains(const char* text, const char* needle)
{
    return text != NULL && strstr(text, needle) != NULL;
}



static uint32_t _count(const char* text, const char* needle)
{
    uint32_t count = 0;
    for (const char* p = text != NULL ? strstr(text, needle) : NULL; p != NULL;
         p = strstr(p + 1, needle))
        count++;
    return count;
}



static char* _case_json(const char* name)
{
    for (uint32_t i = 0; i < _test_gtao_parity_case_count(); i++)
    {
        const DvzGtaoParityCase* item = _test_gtao_parity_case(i);
        if (strcmp(item->name, name) != 0)
            continue;
        DvzScene* scene = dvz_scene();
        if (scene == NULL)
            return NULL;
        DvzFigure* figure = _test_gtao_parity_figure(scene, item);
        // One artifact name, so streams of different cases compare byte for byte.
        char* json = figure != NULL ? _test_gtao_parity_wgsl_json(figure, "gtao_parity") : NULL;
        dvz_scene_destroy(scene);
        return json;
    }
    return NULL;
}



/**
 * Lower GTAO to WGSL: G-buffer capture, raw/denoised visibility, ambient consumers, and removal.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_gtao_wgsl_emission(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    char* off = _case_json("mixed_off");
    char* on = _case_json("mixed_on");
    char* debug = _case_json("mixed_debug");
    char* disabled = _case_json("mixed_disabled");
    char* panels = _case_json("panels_on_off");
    AT(off != NULL && on != NULL && debug != NULL && disabled != NULL && panels != NULL);

    // Every shader module in a WebGPU stream is WGSL; GTAO must not fall back to SPIR-V/GLSL.
    char* streams[5] = {off, on, debug, disabled, panels};
    for (uint32_t i = 0; i < 5; i++)
    {
        AT(!_contains(streams[i], "\"spirv"));
        AT(!_contains(streams[i], "#version"));
    }

    // GTAO lowers to the WGSL G-buffer capture, raw pass, both denoise axes and r32float products.
    AT(_contains(on, "scene.gbuffer normal capture fragment"));
    AT(_contains(on, "scene.gtao raw visibility fragment"));
    AT(_contains(on, "const DVZ_GTAO_DENOISE_AXIS: i32 = 1;"));
    AT(_contains(on, "const DVZ_GTAO_DENOISE_AXIS: i32 = 2;"));
    AT(_contains(on, "r32float"));
    // Lit consumers read visibility through group 3; the default lookup is replaced.
    AT(_contains(on, "dvz_ambient_visibility_tex"));
    AT(_contains(on, "dvz-ambient-visibility-default-begin"));
    AT(!_contains(on, "scene.gtao visibility presentation fragment"));

    // The debug view presents the visibility product.
    AT(_contains(debug, "scene.gtao visibility presentation fragment"));

    // Without GTAO, and after disabling it, nothing depends on ambient visibility.
    const char* plain[2] = {off, disabled};
    for (uint32_t i = 0; i < 2; i++)
    {
        AT(!_contains(plain[i], "dvz_ambient_visibility_tex"));
        AT(!_contains(plain[i], "GtaoFragmentIn"));
        AT(!_contains(plain[i], "gbuffer normal capture"));
        AT(!_contains(plain[i], "r32float"));
    }
    AT(strcmp(off, disabled) == 0);

    // Only the left panel enables GTAO: one raw-visibility shader and pass set.
    AT(_count(panels, "scene.gtao raw visibility fragment") == 1);
    AT(_contains(panels, "dvz_ambient_visibility_tex"));

    for (uint32_t i = 0; i < 5; i++)
        dvz_drp2_stream_json_destroy(streams[i]);
    return 0;
}



/**
 * Fail closed when a material shader would read visibility without its fragment position.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_gtao_wgsl_consumer_variant(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    const char* recorded = "// dvz-ambient-visibility-default-begin\n"
                           "fn scene_ambient_visibility() -> f32 { return 1.0; }\n"
                           "// dvz-ambient-visibility-default-end\n"
                           "var<private> dvz_scene_fragment_position: vec4f;\n"
                           "fn main() { dvz_scene_fragment_position = vec4f(0.0); }\n";
    bool applied = false;
    char* out = _shader_wgsl_ambient_visibility_variant(recorded, &applied);
    AT(out != NULL && applied);
    AT(_contains(out, "@group(3) @binding(0) var dvz_ambient_visibility_tex"));
    AT(!_contains(out, "return 1.0;"));
    _shader_glsl_variant_destroy(out);

    // Ambient visibility resolves includes before the final draw selects polar clipping.
    const char* lit = _builtin_shader_wgsl(DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE_LIT, true);
    out = _shader_wgsl_ambient_visibility_variant(lit, &applied);
    AT(out != NULL && applied);
    char* polar = _shader_wgsl_variant(out, true, true, true);
    AT(polar != NULL && _contains(polar, "!dvz_polar_inside("));
    AT(_contains(polar, "dvz_ambient_visibility_tex"));
    AT(_contains(polar, "DVZ_LEGACY_SRGB_BLEND: bool = true"));
    _shader_glsl_variant_destroy(polar);
    char* plain = _shader_wgsl_variant(out, false, false, false);
    AT(plain != NULL && !_contains(plain, "dvz_polar"));
    _shader_glsl_variant_destroy(plain);
    _shader_glsl_variant_destroy(out);

    const char* unrecorded = "// dvz-ambient-visibility-default-begin\n"
                             "fn scene_ambient_visibility() -> f32 { return 1.0; }\n"
                             "// dvz-ambient-visibility-default-end\n";
    AT(_shader_wgsl_ambient_visibility_variant(unrecorded, &applied) == NULL);
    AT(!applied);

    // Shaders without a material evaluator keep their source and their layout.
    const char* unrelated = "fn main() {}\n";
    out = _shader_wgsl_ambient_visibility_variant(unrelated, &applied);
    AT(out != NULL && !applied && strcmp(out, unrelated) == 0);
    _shader_glsl_variant_destroy(out);
    return 0;
}
